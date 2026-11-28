//! The MicroTS apps this library can mount, one module each. build.rs turns
//! every app named in NANO7G_SAMPLES into `crate::gen_<key>` and lists the
//! enabled ones in `crate::SPECS`; only those modules are compiled.

use alloc::boxed::Box;
use microts::{Input, Ui};

/// What the panel shows around an app whose viewport is not 240 x 432.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Pad {
    /// The app fills the panel and is driven by touch alone.
    None,
    /// Touch alone, with the launcher's menu key at the top right instead of
    /// the bottom right (apps whose on-screen keyboard docks at the bottom).
    TopMenu,
    /// An on-screen pad: D-pad, Circle, Cross, Start, Select, and (when
    /// `wheel`) two buttons that turn the primary relative axis.
    Buttons { wheel: bool },
    /// Touch alone on the iPod held on its side (Home on the right): the app
    /// fills the 432 x 240 view, the menu key sits at the top right.
    Landscape,
}

/// The heap for measuring a new sample's ARM peak in the dry run
/// (pocketjs/emu.py); give it a measured figure before shipping.
#[allow(dead_code)]
pub const HEAP_PROBE: usize = 2816 << 10;

pub struct Spec {
    pub key: &'static str,
    pub title: &'static str,
    pub logical: [u32; 2],
    pub tick_hz: u32,
    pub pad: Pad,
    /// Mount with the first focusable node focused (button-driven apps).
    pub focus: bool,
    /// Feed accelerometer motion into Input.
    pub motion: bool,
    /// Bytes of Rust heap the app is given on the device: its measured ARM
    /// peak plus a margin (docs: POCKETJS.md). The shim allocates exactly
    /// this plus the private stack, so the OS keeps the rest.
    pub heap: usize,
    pub mount: fn(Ui) -> Box<dyn Sample>,
}

/// One mounted generated app, whatever its host and model types are.
pub trait Sample {
    fn frame(&mut self, input: &Input);
    fn ui(&self) -> &Ui;
    fn ui_mut(&mut self) -> &mut Ui;
}

/// Loads a generated app's styles, fonts and images into a fresh Ui.
macro_rules! load {
    ($gen:ident, $ui:ident) => {{
        assert!($ui.load_styles(crate::$gen::STYLES));
        // The software raster samples a mask of any size, so bake it at its
        // own size, and keep the masks of a sweeping animation under a cap.
        $ui.core_mut().set_tight_masks(true);
        $ui.core_mut().set_shape_cache_budget(
            crate::SHAPE_BUDGET.load(core::sync::atomic::Ordering::Relaxed),
        );
        // Atlases are read from the image, not copied to the heap.
        crate::$gen::load_fonts_in_place(&mut $ui);
        crate::$gen::load_images(&mut $ui);
    }};
}

/// The common case: CoreHost, no props, the compiled model.
macro_rules! plain_sample {
    ($gen:ident) => {
        use alloc::boxed::Box;
        use microts::{Input, Ui};
        type App = crate::$gen::generated::AppApp<crate::$gen::generated::AppModel>;
        pub struct Mounted(App);
        impl super::Sample for Mounted {
            fn frame(&mut self, input: &Input) {
                self.0.frame(input);
            }
            fn ui(&self) -> &Ui {
                self.0.ui()
            }
            fn ui_mut(&mut self) -> &mut Ui {
                self.0.ui_mut()
            }
        }
        #[inline(never)]
        pub fn mount(mut ui: Ui) -> Box<dyn super::Sample> {
            load!($gen, ui);
            Box::new(Mounted(App::new(
                ui,
                crate::$gen::generated::AppProps {},
                crate::$gen::generated::AppModel::default(),
            )))
        }
    };
}

#[cfg(sample_jshero)]
pub mod jshero {
    plain_sample!(gen_jshero);
    pub const SPEC: super::Spec = super::Spec {
        key: "jshero",
        title: "JS Hero",
        logical: [240, 432],
        tick_hz: crate::gen_jshero::TICK_HZ,
        pad: super::Pad::None,
        focus: false,
        motion: false,
        heap: 512 << 10, // ARM peak 241,960 x 1.5 + 128 KiB
        mount,
    };
}

#[cfg(sample_gbahero)]
pub mod gbahero {
    plain_sample!(gen_gbahero);
    pub const SPEC: super::Spec = super::Spec {
        key: "gbahero",
        title: "GBA Hero",
        logical: [240, 160],
        tick_hz: crate::gen_gbahero::TICK_HZ,
        pad: super::Pad::Buttons { wheel: false },
        focus: true,
        motion: false,
        heap: 704 << 10, // ARM peak 375,680 x 1.5 + 128 KiB
        mount,
    };
}

#[cfg(sample_nanohero)]
pub mod nanohero {
    plain_sample!(gen_nanohero);
    pub const SPEC: super::Spec = super::Spec {
        key: "nanohero",
        title: "Nano 2G Hero",
        logical: [176, 132],
        tick_hz: crate::gen_nanohero::TICK_HZ,
        pad: super::Pad::Buttons { wheel: false },
        focus: true,
        motion: false,
        heap: 640 << 10, // ARM peak 314,668 x 1.5 + 128 KiB
        mount,
    };
}

#[cfg(sample_hero)]
pub mod hero {
    //! The PSP-class Hero (480 x 272) with the props apps/hero/main.tsx
    //! passes, adjusted for this device.
    use crate::gen_hero::generated as g;
    use alloc::boxed::Box;
    use microts::{Input, Ui};
    type App = g::AppApp<'static, g::AppModel>;
    pub struct Mounted(App);
    impl super::Sample for Mounted {
        fn frame(&mut self, input: &Input) {
            self.0.frame(input);
        }
        fn ui(&self) -> &Ui {
            self.0.ui()
        }
        fn ui_mut(&mut self) -> &mut Ui {
            self.0.ui_mut()
        }
    }
    #[inline(never)]
    pub fn mount(mut ui: Ui) -> Box<dyn super::Sample> {
        load!(gen_hero, ui);
        let props = g::AppProps {
            actionLabel: "Press Circle",
            compact: false,
            deviceLabel: "running on a 2012 iPod nano.",
            headline: "",
            largeLayout: false,
            presentationHz: 30,
            runtimeLabel: "RUST + NANOAPPS",
            spinnerFrameStep: 0,
            has_on_action: false,
        };
        Box::new(Mounted(App::new(ui, props, g::AppModel::default())))
    }
    pub const SPEC: super::Spec = super::Spec {
        key: "hero",
        title: "Hero",
        logical: [480, 272],
        tick_hz: crate::gen_hero::TICK_HZ,
        pad: super::Pad::Buttons { wheel: false },
        focus: true,
        motion: false,
        heap: 1344 << 10, // ARM peak 814,908 x 1.5 + 128 KiB
        mount,
    };
}

/// A host that delivers buttons and the primary relative axis (the lab apps).
#[cfg(any(sample_solidlab, sample_vuelab))]
pub struct LabHost(pub Ui);
#[cfg(any(sample_solidlab, sample_vuelab))]
impl microts::Host for LabHost {
    fn ui(&self) -> &Ui {
        &self.0
    }
    fn ui_mut(&mut self) -> &mut Ui {
        &mut self.0
    }
    fn into_ui(self) -> Ui {
        self.0
    }
}
#[cfg(any(sample_solidlab, sample_vuelab))]
impl<const MASK: u32> microts::HasButton<MASK> for LabHost {}
#[cfg(any(sample_solidlab, sample_vuelab))]
impl microts::HasRelativeAxis<0> for LabHost {}

#[cfg(sample_solidlab)]
pub mod solidlab {
    use super::LabHost;
    use crate::gen_solidlab::generated as g;
    use alloc::boxed::Box;
    use microts::{Input, Ui};
    type App = g::AppApp<g::AppModel, LabHost>;
    pub struct Mounted(App);
    impl super::Sample for Mounted {
        fn frame(&mut self, input: &Input) {
            self.0.frame(input);
        }
        fn ui(&self) -> &Ui {
            microts::Host::ui(&self.0.host)
        }
        fn ui_mut(&mut self) -> &mut Ui {
            microts::Host::ui_mut(&mut self.0.host)
        }
    }
    #[inline(never)]
    pub fn mount(mut ui: Ui) -> Box<dyn super::Sample> {
        load!(gen_solidlab, ui);
        Box::new(Mounted(App::new(
            LabHost(ui),
            g::AppProps {},
            g::AppModel::default(),
        )))
    }
    pub const SPEC: super::Spec = super::Spec {
        key: "solidlab",
        title: "Solid AOT Lab",
        logical: [480, 272],
        tick_hz: crate::gen_solidlab::TICK_HZ,
        pad: super::Pad::Buttons { wheel: true },
        focus: true,
        motion: false,
        heap: 1152 << 10, // ARM peak 674,892 x 1.5 + 128 KiB
        mount,
    };
}

#[cfg(sample_vuelab)]
pub mod vuelab {
    //! Vue SFC Feature Lab. Its view model is native code upstream
    //! (apps/vue-sfc-lab/src/lib.rs); this is the same model.
    use super::LabHost;
    use crate::gen_vuelab::generated as g;
    use alloc::{boxed::Box, string::String, vec, vec::Vec};
    use microts::{Input, Ui};

    #[derive(Default)]
    pub struct ToggleState {
        presses: i32,
    }
    impl g::FeatureToggleViewModel for ToggleState {
        fn presses(&self) -> i32 {
            self.presses
        }
        fn press(&mut self) -> i32 {
            self.presses = self.presses.wrapping_add(1);
            self.presses
        }
    }
    pub struct Model {
        count: i32,
        features: Vec<g::Feature>,
        theme: g::LabTheme,
        axis_remainder: i32,
    }
    impl Default for Model {
        fn default() -> Self {
            let feature = |id: &str, label: &str| g::Feature {
                id: id.into(),
                label: label.into(),
                enabled: true,
            };
            Self {
                count: 0,
                axis_remainder: 0,
                theme: g::LabTheme {
                    enabledLabel: "ON".into(),
                },
                features: vec![
                    feature("model", "MODEL"),
                    feature("for", "V-FOR"),
                    feature("slots", "SLOTS"),
                ],
            }
        }
    }
    #[allow(non_snake_case)]
    impl g::AppViewModel for Model {
        type FeatureToggle = ToggleState;
        fn count(&self) -> i32 {
            self.count
        }
        fn set_count(&mut self, value: i32) {
            self.count = value;
        }
        fn features(&self) -> &[g::Feature] {
            &self.features
        }
        fn theme(&self) -> &g::LabTheme {
            &self.theme
        }
        fn enabledCount(&self) -> i32 {
            self.features.iter().filter(|f| f.enabled).count() as i32
        }
        fn toggleFeature(&mut self, id: String) {
            if let Some(f) = self.features.iter_mut().find(|f| f.id == id) {
                f.enabled = !f.enabled;
            }
        }
        fn adjustCount(&mut self, delta: i32) {
            let total = i64::from(self.axis_remainder) + i64::from(delta);
            let steps = (total / 15_000) as i32;
            self.axis_remainder = (total % 15_000) as i32;
            self.count = self.count.wrapping_add(steps).max(0);
        }
        fn resetCount(&mut self) {
            self.count = 0;
            self.axis_remainder = 0;
        }
    }
    type App = g::AppApp<Model, LabHost>;
    pub struct Mounted(App);
    impl super::Sample for Mounted {
        fn frame(&mut self, input: &Input) {
            self.0.frame(input);
        }
        fn ui(&self) -> &Ui {
            microts::Host::ui(&self.0.host)
        }
        fn ui_mut(&mut self) -> &mut Ui {
            microts::Host::ui_mut(&mut self.0.host)
        }
    }
    #[inline(never)]
    pub fn mount(mut ui: Ui) -> Box<dyn super::Sample> {
        load!(gen_vuelab, ui);
        Box::new(Mounted(App::new(
            LabHost(ui),
            g::AppProps {},
            Model::default(),
        )))
    }
    pub const SPEC: super::Spec = super::Spec {
        key: "vuelab",
        title: "Vue SFC Lab",
        logical: [480, 272],
        tick_hz: crate::gen_vuelab::TICK_HZ,
        pad: super::Pad::Buttons { wheel: true },
        focus: true,
        motion: false,
        heap: 1152 << 10, // ARM peak 674,168 x 1.5 + 128 KiB
        mount,
    };
}

#[cfg(sample_tilt)]
pub mod tilt {
    use crate::gen_tilt::generated as g;
    use alloc::boxed::Box;
    use microts::{Input, Ui};
    /// Delivers touch and gravity-level motion (the accelerometer).
    pub struct MotionHost(Ui);
    impl microts::Host for MotionHost {
        fn ui(&self) -> &Ui {
            &self.0
        }
        fn ui_mut(&mut self) -> &mut Ui {
            &mut self.0
        }
        fn into_ui(self) -> Ui {
            self.0
        }
    }
    impl microts::HasMotion<{ microts::spec::motion::level::GRAVITY }> for MotionHost {}
    type App = g::AppApp<g::AppModel, MotionHost>;
    pub struct Mounted(App);
    impl super::Sample for Mounted {
        fn frame(&mut self, input: &Input) {
            self.0.frame(input);
        }
        fn ui(&self) -> &Ui {
            microts::Host::ui(&self.0.host)
        }
        fn ui_mut(&mut self) -> &mut Ui {
            microts::Host::ui_mut(&mut self.0.host)
        }
    }
    #[inline(never)]
    pub fn mount(mut ui: Ui) -> Box<dyn super::Sample> {
        load!(gen_tilt, ui);
        Box::new(Mounted(App::new(
            MotionHost(ui),
            g::AppProps {},
            g::AppModel::default(),
        )))
    }
    pub const SPEC: super::Spec = super::Spec {
        key: "tilt",
        title: "Tilt",
        logical: [240, 432],
        tick_hz: crate::gen_tilt::TICK_HZ,
        pad: super::Pad::None,
        focus: false,
        motion: true,
        heap: 256 << 10, // ARM peak 51,076 x 1.5 + 128 KiB
        mount,
    };
}

#[allow(unused_imports)]
pub(crate) use load;
