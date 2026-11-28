//! With `quiet-frames`, a frame that changed nothing the DrawList is built
//! from keeps the frame on screen. These tests check that no frame that did
//! change something is skipped.
#![cfg(feature = "quiet-frames")]
use pocket_drivers::*;
use pocket_package::source::MemorySource;
use pocket_runtime::*;
use std::{cell::Cell, cell::RefCell, rc::Rc};

fn config() -> RuntimeConfig {
    RuntimeConfig {
        profile_hash: [0x5a; 32],
        host_abi: pocket_spec::BINDING_GENERATION,
        heap_limit: 64 * 1024,
        frame_buffer_budget: 64,
        profile: Profile {
            id: Cow::Borrowed("fixture"),
            cadences: Cow::Borrowed(&[60]),
            viewport: [4, 4],
            logical_viewports: Cow::Borrowed(&[[4, 4]]),
            dynamic_viewport: None,
            presentations: Cow::Borrowed(&[Cow::Borrowed("native")]),
            auxiliary: None,
            auxiliary_logical: Cow::Borrowed(&[]),
            density: 1,
            animation: Cow::Borrowed("composited"),
            capabilities: Cow::Borrowed(&[]),
            required_inputs: InputClasses::NONE,
        },
    }
}

fn package() -> Vec<u8> {
    let identity = pocket_package::embedded::identity("app", "test.app", "App").unwrap();
    pocket_package::embedded::encode(pocket_package::embedded::EmbeddedPackage {
        host_abi: pocket_spec::BINDING_GENERATION,
        profile_hash: config().profile_hash,
        identity: &identity,
        plan: br#"{"animation":"composited","profile":{"tickHz":60},"viewport":{"logical":[4,4],"presentation":"native","rasterDensity":1},"features":{}}"#,
        code: b"test",
        pak: &[],
    })
    .unwrap()
}

/// A guest that paints a box the frame `paint_at` says, and does nothing on
/// every other frame.
struct Painter {
    ops: Option<OpContext>,
    frames: Rc<Cell<u32>>,
    paint_at: Rc<Cell<u32>>,
}
impl Guest for Painter {
    fn initialize(&mut self, ops: OpContext, _: &GuestEnvironment<'_>) -> Result<(), RuntimeError> {
        self.ops = Some(ops);
        Ok(())
    }
    fn evaluate(&mut self, _: &[u8]) -> Result<(), RuntimeError> {
        Ok(())
    }
    fn frame(&mut self, _: &GuestFrame<'_>) -> Result<(), RuntimeError> {
        self.frames.set(self.frames.get() + 1);
        if self.frames.get() == self.paint_at.get() {
            let mut state = self.ops.as_ref().unwrap().core_mut()?;
            let node = state.ui.create_node(0);
            for (prop, value) in [
                (pocket_spec::prop::WIDTH, 2.0),
                (pocket_spec::prop::HEIGHT, 2.0),
                (pocket_spec::prop::BG_COLOR, 0xff00_00ffu32 as f64),
            ] {
                state.ui.set_prop(node, prop, value);
            }
            state.ui.insert_before(pocket_spec::ROOT_ID, node, 0);
            state.mutated();
        }
        Ok(())
    }
    fn shutdown(&mut self) {}
}

struct Screen {
    pixels: [u8; 64],
    shown: Rc<RefCell<Vec<u8>>>,
}
impl DisplayOutput for Screen {
    type Token = ();
    fn descriptor(&self) -> DisplayDescriptor {
        DisplayDescriptor::new(
            DisplayRole::Primary,
            4,
            4,
            PixelFormat::Rgba8888,
            16,
            TargetOwnership::CpuVisible,
        )
    }
    fn acquire(&mut self, region: Rect) -> Result<Target<'_>, DisplayError> {
        Ok(Target::CpuVisible(Surface::new(
            &mut self.pixels,
            region,
            16,
            PixelFormat::Rgba8888,
        )?))
    }
    fn flush(&mut self, _: &[Rect]) -> Result<(), DisplayError> {
        *self.shown.borrow_mut() = self.pixels.to_vec();
        Ok(())
    }
    fn wait(&mut self, _: ()) -> Result<(), DisplayError> {
        Ok(())
    }
    fn vsync(&mut self) -> VsyncSource {
        VsyncSource::None
    }
}

fn runtime(paint_at: u32) -> (Runtime, Rc<RefCell<Vec<u8>>>, Rc<Cell<u32>>) {
    let shown = Rc::new(RefCell::new(Vec::new()));
    let frames = Rc::new(Cell::new(0));
    let mut runtime = Runtime::new(config()).unwrap();
    runtime
        .set_package_source(Box::new(MemorySource(package())))
        .unwrap();
    runtime
        .set_guest(Box::new(Painter {
            ops: None,
            frames: frames.clone(),
            paint_at: Rc::new(Cell::new(paint_at)),
        }))
        .unwrap();
    runtime
        .set_software_renderer(
            pocket_raster::RasterRenderer::new(1).unwrap(),
            pocket_raster::RasterRenderer::new,
        )
        .unwrap();
    runtime
        .add_display(
            Screen {
                pixels: [0; 64],
                shown: shown.clone(),
            },
            RendererId::SOFTWARE,
        )
        .unwrap();
    runtime.boot().unwrap();
    (runtime, shown, frames)
}

/// The pixel at (0, 0) of the last flushed frame.
fn corner(shown: &Rc<RefCell<Vec<u8>>>) -> [u8; 4] {
    shown.borrow()[..4].try_into().unwrap()
}

#[test]
fn a_change_after_idle_frames_is_drawn() {
    // After the first frame, after a few idle ones, after many.
    for paint_at in [1, 6, 40] {
        let (mut rt, shown, frames) = runtime(paint_at);
        while frames.get() + 1 < paint_at {
            rt.tick().unwrap();
            assert_ne!(corner(&shown), [255, 0, 0, 255]);
        }
        // This frame paints a red box at the corner: it must reach the
        // display, however many idle frames came before it.
        rt.tick().unwrap();
        assert_eq!(frames.get(), paint_at);
        assert_eq!(
            corner(&shown),
            [255, 0, 0, 255],
            "painted at frame {paint_at}"
        );
        // And it stays on screen over further idle frames.
        for _ in 0..3 {
            rt.tick().unwrap();
            assert_eq!(corner(&shown), [255, 0, 0, 255]);
        }
    }
}
