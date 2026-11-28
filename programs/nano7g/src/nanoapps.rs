//! The C ABI the NanoApps shim calls, plus the allocator and panic path.
//!
//! A cached relaunch re-enters the app without reloading its image: the
//! shim zeroes .bss, but .data keeps the last run's values. Every static
//! here lives in .bss (zero is its idle state) and `pocketnano_start`
//! rebuilds the allocator before anything allocates.
use super::{Stage, Touch, MAX_REGIONS};
use core::{
    alloc::{GlobalAlloc, Layout},
    cell::UnsafeCell,
    mem::MaybeUninit,
};
use linked_list_allocator::Heap;

extern "C" {
    /// Logs the failure, shows it on screen and parks the app.
    fn pocketnano_fail(code: u32, line: u32) -> !;
    fn pocketnano_fail_msg(code: u32, line: u32, text: *const u8, length: u32) -> !;
}
// NanoApps code runs on the OS heartbeat; no interrupt handler touches
// the app, so a critical section has nothing to exclude.
struct AppCriticalSection;
critical_section::set_impl!(AppCriticalSection);
unsafe impl critical_section::Impl for AppCriticalSection {
    unsafe fn acquire() -> bool {
        false
    }
    unsafe fn release(_: bool) {}
}

struct Allocator(UnsafeCell<MaybeUninit<Heap>>);
unsafe impl Sync for Allocator {}
unsafe impl GlobalAlloc for Allocator {
    unsafe fn alloc(&self, layout: Layout) -> *mut u8 {
        if !READY {
            return core::ptr::null_mut();
        }
        {
            let heap = (*self.0.get()).assume_init_mut();
            let result = heap
                .allocate_first_fit(layout)
                .map_or(core::ptr::null_mut(), |p| p.as_ptr());
            if heap.used() > PEAK {
                PEAK = heap.used();
            }
            result
        }
    }
    unsafe fn dealloc(&self, ptr: *mut u8, layout: Layout) {
        if READY {
            (*self.0.get())
                .assume_init_mut()
                .deallocate(core::ptr::NonNull::new_unchecked(ptr), layout);
        }
    }
}
#[global_allocator]
static ALLOCATOR: Allocator = Allocator(UnsafeCell::new(MaybeUninit::zeroed()));
static mut READY: bool = false;
static mut PEAK: usize = 0;
static mut LIVE: bool = false;
static mut STAGE: MaybeUninit<Stage> = MaybeUninit::zeroed();
static mut TITLE: [u8; 40] = [0; 40];

/// Fixed-size text for the panic message: no allocation (the heap may be
/// what ran out).
struct PanicText {
    buf: [u8; 120],
    len: usize,
}

impl core::fmt::Write for PanicText {
    fn write_str(&mut self, s: &str) -> core::fmt::Result {
        for &b in s.as_bytes() {
            if self.len < self.buf.len() {
                self.buf[self.len] = b;
                self.len += 1;
            }
        }
        Ok(())
    }
}

static mut PANIC_TEXT: PanicText = PanicText {
    buf: [0; 120],
    len: 0,
};

/// The red screen and the log say what panicked and where, not
/// only a line number. An allocation failure (alloc.rs, "memory allocation
/// of N bytes failed") reads OUT OF MEMORY with the size.
fn panic_text(out: &mut PanicText, info: &core::panic::PanicInfo) {
    use core::fmt::Write;
    out.len = 0;
    let message = info.message();
    let mut probe = PanicText {
        buf: [0; 120],
        len: 0,
    };
    let _ = write!(probe, "{}", message);
    let text = &probe.buf[..probe.len];
    const OOM: &[u8] = b"memory allocation of ";
    if text.starts_with(OOM) {
        let _ = out.write_str("OUT OF MEMORY: ");
        let rest = &text[OOM.len()..];
        let n = rest.iter().position(|&b| b == b' ').unwrap_or(rest.len());
        let _ = out.write_str(core::str::from_utf8(&rest[..n]).unwrap_or("?"));
        let _ = out.write_str(" BYTES MORE");
    } else {
        let _ = out.write_str(core::str::from_utf8(text).unwrap_or("panic"));
    }
    if let Some(location) = info.location() {
        let file = location.file();
        let file = file.rsplit('/').next().unwrap_or(file);
        let _ = write!(out, " ({}:{})", file, location.line());
    }
}

#[panic_handler]
fn panic(info: &core::panic::PanicInfo) -> ! {
    let line = info.location().map_or(0, |location| location.line());
    // SAFETY: one thread; a panic inside the panic handler never returns
    // here (the shim's longjmp), so the buffer is not reentered.
    unsafe {
        let out = &mut *core::ptr::addr_of_mut!(PANIC_TEXT);
        panic_text(out, info);
        if out.len == 0 {
            pocketnano_fail(1, line)
        }
        pocketnano_fail_msg(1, line, out.buf.as_ptr(), out.len as u32)
    }
}

/// How many apps this library holds (more than one: the shim shows a menu).
#[no_mangle]
pub extern "C" fn pocketnano_count() -> u32 {
    super::app_count() as u32
}

/// Rust heap bytes app `index` needs (0: no such app).
#[no_mangle]
pub extern "C" fn pocketnano_heap_need(index: u32) -> u32 {
    super::heap_need(index as usize) as u32
}

/// App `index`'s title as a NUL-terminated string (valid until the next call).
#[no_mangle]
pub unsafe extern "C" fn pocketnano_title(index: u32) -> *const u8 {
    let title = (*core::ptr::addr_of_mut!(TITLE)).as_mut_ptr();
    let text = if (index as usize) < super::app_count() {
        super::spec_at(index as usize).title
    } else {
        ""
    }
    .as_bytes();
    let n = text.len().min(39);
    core::ptr::copy_nonoverlapping(text.as_ptr(), title, n);
    *title.add(n) = 0;
    title
}

/// Mounts app `index` over `heap` (an OS heap block the shim owns) and
/// renders into `framebuffer` (240 x 432 XRGB8888). `menu` draws a key that
/// asks the shim to go back to its menu.
#[no_mangle]
pub unsafe extern "C" fn pocketnano_start(
    heap: *mut u8,
    length: usize,
    framebuffer: *mut u32,
    index: u32,
    menu: i32,
) {
    PEAK = 0;
    LIVE = false;
    {
        (*ALLOCATOR.0.get()).write(Heap::empty());
        (*ALLOCATOR.0.get()).assume_init_mut().init(heap, length);
    }
    READY = true;
    // Baked rounded-corner and border masks: at most 1/16 of the block
    // (156 KB of the full 2.5 MB, 128 KB in lean mode). Unbounded, an
    // animation that sweeps radii or box sizes keeps every mask it passes
    // through. The samples apply it to their Ui when they mount.
    super::SHAPE_BUDGET.store(
        (length / 16).min(192 << 10),
        core::sync::atomic::Ordering::Relaxed,
    );
    let index = (index as usize).min(super::app_count() - 1);
    (*core::ptr::addr_of_mut!(STAGE)).write(Stage::new(index, framebuffer, menu != 0));
    LIVE = true;
}

/// Runs one tick and writes up to `MAX_REGIONS` damage rectangles as
/// `x, y, width, height`. Returns the rectangle count.
#[no_mangle]
pub unsafe extern "C" fn pocketnano_frame(
    buttons: u32,
    x: i32,
    y: i32,
    down: i32,
    accel: *const i32,
    now_us: u32,
    rects: *mut i32,
) -> i32 {
    if !LIVE {
        return 0;
    }
    let stage = (*core::ptr::addr_of_mut!(STAGE)).assume_init_mut();
    let accel = [*accel, *accel.add(1), *accel.add(2)];
    let damage = stage.frame(
        buttons,
        Touch {
            x,
            y,
            down: down != 0,
        },
        accel,
        now_us as u64,
    );
    let rects = core::slice::from_raw_parts_mut(rects, MAX_REGIONS * 4);
    for (index, rect) in damage.iter().enumerate() {
        rects[index * 4..index * 4 + 4].copy_from_slice(&[
            rect.x0,
            rect.y0,
            rect.x1 - rect.x0,
            rect.y1 - rect.y0,
        ]);
    }
    damage.len() as i32
}

/// The other fingers on the panel for the next frame, from the OS's
/// per-finger lists: `n` triples of (slot, x, y) in panel pixels.
#[no_mangle]
pub unsafe extern "C" fn pocketnano_fingers(fingers: *const i32, n: i32) {
    if !LIVE {
        return;
    }
    let stage = (*core::ptr::addr_of_mut!(STAGE)).assume_init_mut();
    let mut list = [super::Finger::default(); super::MAX_FINGERS];
    let n = (n.max(0) as usize).min(super::MAX_FINGERS);
    for (i, f) in list.iter_mut().enumerate().take(n) {
        let t = core::slice::from_raw_parts(fingers.add(i * 3), 3);
        *f = super::Finger {
            slot: t[0] as u8,
            x: t[1],
            y: t[2],
        };
    }
    stage.set_fingers(&list[..n]);
}

/// The running app reads motion (the shim then samples the accelerometer).
#[no_mangle]
pub unsafe extern "C" fn pocketnano_motion() -> i32 {
    (LIVE
        && (*core::ptr::addr_of!(STAGE))
            .assume_init_ref()
            .spec()
            .motion) as i32
}

/// The running app's menu key was pressed.
#[no_mangle]
pub unsafe extern "C" fn pocketnano_wants_menu() -> i32 {
    (LIVE && (*core::ptr::addr_of!(STAGE)).assume_init_ref().wants_menu()) as i32
}

/// Bytes the baked shape masks (corner discs, border masks) hold now.
#[no_mangle]
pub unsafe extern "C" fn pocketnano_shape_bytes() -> u32 {
    if !LIVE {
        return 0;
    }
    (*core::ptr::addr_of!(STAGE))
        .assume_init_ref()
        .shape_bytes()
}

#[no_mangle]
pub unsafe extern "C" fn pocketnano_heap_peak() -> u32 {
    PEAK as u32
}

#[no_mangle]
pub unsafe extern "C" fn pocketnano_heap_used() -> u32 {
    if READY {
        (*ALLOCATOR.0.get()).assume_init_ref().used() as u32
    } else {
        0
    }
}

/// Stop the guest and drop Runtime while the heap block is still valid.
/// Returns the bytes still allocated after the drop (0 when nothing leaked).
/// After this the shim may free the block or start another app in it.
#[no_mangle]
pub unsafe extern "C" fn pocketnano_stop() -> u32 {
    if LIVE {
        LIVE = false;
        (*core::ptr::addr_of_mut!(STAGE)).assume_init_drop();
    }
    let left = pocketnano_heap_used();
    READY = false;
    left
}
