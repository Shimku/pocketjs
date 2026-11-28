//! Host preview of nano7g apps: runs the device crate's `Stage` over a
//! scripted touch session, checks every frame against a full-tree layout
//! solve, counts heap use, and writes the framebuffer as PNG at named frames.
//! Usage: pocketjs-nano7g-preview <output-directory> [script]
//! A script is lines of `frames x y` (touch held at x,y for that many
//! frames; x < 0 means no touch), `shot NAME`, `sample KEY` (stop the app,
//! check what it left on the heap, mount another) and `accel X Y Z` (raw
//! accelerometer counts, 65536 per g).

use pocketjs_nano7g::{specs, Stage, Touch, HEIGHT, WIDTH};
use std::{
    alloc::{GlobalAlloc, Layout, System},
    fs::File,
    io::BufWriter,
    path::Path,
    sync::atomic::{AtomicUsize, Ordering},
};

struct Counting;
static LIVE: AtomicUsize = AtomicUsize::new(0);
static PEAK: AtomicUsize = AtomicUsize::new(0);
/// NANO7G_ALLOC_LOG=<bytes>: print every allocation at least that big (where the heap goes).
static BIG: AtomicUsize = AtomicUsize::new(usize::MAX);
unsafe impl GlobalAlloc for Counting {
    unsafe fn alloc(&self, layout: Layout) -> *mut u8 {
        let now = LIVE.fetch_add(layout.size(), Ordering::Relaxed) + layout.size();
        PEAK.fetch_max(now, Ordering::Relaxed);
        if layout.size() >= BIG.load(Ordering::Relaxed) {
            // eprintln allocates nothing for plain integers.
            eprintln!("alloc {} (live {})", layout.size(), now);
        }
        System.alloc(layout)
    }
    unsafe fn dealloc(&self, ptr: *mut u8, layout: Layout) {
        LIVE.fetch_sub(layout.size(), Ordering::Relaxed);
        System.dealloc(ptr, layout)
    }
}
#[global_allocator]
static ALLOCATOR: Counting = Counting;

fn write_png(path: &Path, pixels: &[u32]) {
    let mut rgb = Vec::with_capacity(pixels.len() * 3);
    for &p in pixels {
        rgb.extend_from_slice(&[(p >> 16) as u8, (p >> 8) as u8, p as u8]);
    }
    let mut encoder = png::Encoder::new(
        BufWriter::new(File::create(path).unwrap()),
        WIDTH as u32,
        HEIGHT as u32,
    );
    encoder.set_color(png::ColorType::Rgb);
    encoder.set_depth(png::BitDepth::Eight);
    encoder
        .write_header()
        .unwrap()
        .write_image_data(&rgb)
        .unwrap();
}

enum Step {
    Hold(usize, Touch),
    Shot(String),
    Sample(String),
    Accel([i32; 3]),
}

fn parse(script: &str) -> Vec<Step> {
    let mut steps = Vec::new();
    for line in script
        .lines()
        .map(str::trim)
        .filter(|l| !l.is_empty() && !l.starts_with('#'))
    {
        let words: Vec<&str> = line.split_whitespace().collect();
        match words[0] {
            "shot" => steps.push(Step::Shot(words[1].to_string())),
            "sample" => steps.push(Step::Sample(words[1].to_string())),
            "accel" => steps.push(Step::Accel([1, 2, 3].map(|i| words[i].parse().unwrap()))),
            _ => {
                let frames: usize = words[0].parse().expect("frame count");
                let x: i32 = words.get(1).map_or(-1, |w| w.parse().unwrap());
                let y: i32 = words.get(2).map_or(-1, |w| w.parse().unwrap());
                steps.push(Step::Hold(frames, Touch { x, y, down: x >= 0 }));
            }
        }
    }
    steps
}

const DEFAULT_SCRIPT: &str = "60\nshot 00-settled\n";

struct Stats {
    frames: usize,
    regions: usize,
    pixels: u64,
    full: usize,
}

fn mount(index: usize, framebuffer: &mut [u32], menu: bool) -> (Stage, usize) {
    let before = LIVE.load(Ordering::Relaxed);
    let stage = unsafe { Stage::new(index, framebuffer.as_mut_ptr(), menu) };
    (stage, LIVE.load(Ordering::Relaxed) - before)
}

fn finish(stage: Stage, stats: &Stats, mounted: usize, base: usize) {
    let key = stage.spec().key;
    let live = LIVE.load(Ordering::Relaxed) - base;
    drop(stage);
    let leaked = LIVE.load(Ordering::Relaxed) - base;
    println!(
        "{key}: {} frames, {} damage regions, {} px/frame average, {} full redraws, layout oracle clean",
        stats.frames,
        stats.regions,
        stats.pixels / stats.frames.max(1) as u64,
        stats.full
    );
    println!(
        "{key}: heap mounted {mounted} bytes, live at end {live} bytes, peak {} bytes, after drop {leaked} bytes",
        PEAK.swap(0, Ordering::Relaxed).saturating_sub(base)
    );
}

fn main() {
    if let Some(n) = std::env::var("NANO7G_ALLOC_LOG")
        .ok()
        .and_then(|v| v.parse().ok())
    {
        BIG.store(n, Ordering::Relaxed);
    }
    let mut args = std::env::args().skip(1);
    let out = args
        .next()
        .expect("usage: pocketjs-nano7g-preview <output-directory> [script]");
    let out = Path::new(&out);
    std::fs::create_dir_all(out).unwrap();
    let script = args
        .next()
        .map(|path| std::fs::read_to_string(path).unwrap())
        .unwrap_or_else(|| DEFAULT_SCRIPT.to_string());
    let menu = specs().len() > 1;
    let mut framebuffer = vec![0u32; WIDTH * HEIGHT];
    let base = LIVE.load(Ordering::Relaxed);
    PEAK.store(base, Ordering::Relaxed);
    let (mut stage, mut mounted) = mount(0, &mut framebuffer, menu);
    let mut stats = Stats {
        frames: 0,
        regions: 0,
        pixels: 0,
        full: 0,
    };
    let mut accel = [0, 0, 0];
    let mut clock = 0u64;
    for step in parse(&script) {
        match step {
            Step::Shot(name) => {
                write_png(&out.join(format!("{name}.png")), stage.pixels());
                println!("{name}: frame {}", stats.frames);
            }
            Step::Accel(sample) => accel = sample,
            Step::Sample(key) => {
                let index = specs()
                    .iter()
                    .position(|s| s.key == key)
                    .unwrap_or_else(|| panic!("no sample {key}"));
                finish(stage, &stats, mounted, base);
                framebuffer.fill(0);
                PEAK.store(LIVE.load(Ordering::Relaxed), Ordering::Relaxed);
                (stage, mounted) = mount(index, &mut framebuffer, menu);
                stats = Stats {
                    frames: 0,
                    regions: 0,
                    pixels: 0,
                    full: 0,
                };
            }
            Step::Hold(count, touch) => {
                for _ in 0..count {
                    clock += 33_333;
                    let damage = stage.frame(0, touch, accel, clock);
                    let n = damage.len();
                    stats.regions += n;
                    let area: u64 = damage.iter().map(|r| r.area()).sum();
                    if area == (WIDTH * HEIGHT) as u64 {
                        stats.full += 1;
                    }
                    stats.pixels += area;
                    if std::env::var_os("NANO7G_DAMAGE_LOG").is_some() {
                        let (asked, composed) = stage.compose_stats();
                        println!("damage frame {} rects {n} reported {area} asked {asked} composed {composed}", stats.frames);
                    }
                    stage.assert_layout();
                    stats.frames += 1;
                }
            }
        }
    }
    finish(stage, &stats, mounted, base);
}
