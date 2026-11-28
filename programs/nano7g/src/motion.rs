//! Gravity-level motion from the 7G accelerometer.
//!
//! The OS polls the accelerometer and keeps the last sample in RAM (the
//! NanoApps SDK's hb_accel_read_raw, 1/65536 g per count). This is the
//! "native motion driver" the MicroTS motion contract expects: it low-pass
//! filters the samples and publishes gravity direction, inclination, screen
//! rotation and W3C tilt. The axis signs follow the SDK's note (flat on its
//! back reads about +1 g on z) and the W3C device frame (+x right edge, +y top
//! edge, +z out of the screen); they are not yet checked on hardware.

use microts::motion::{MotionPair, MotionScalar, MotionState, MotionVector};
use microts::spec::motion::quality;

#[derive(Default)]
pub struct Filter {
    filtered: Option<[f32; 3]>,
}

const DEG: f32 = 180.0 / core::f32::consts::PI;

impl Filter {
    /// `raw` in 1/65536 g. Returns None until a non-zero sample arrives.
    pub fn update(&mut self, raw: [i32; 3], now_us: u64) -> Option<MotionState> {
        let sample = raw.map(|v| v as f32 / 65536.0);
        let norm = libm::sqrtf(sample.iter().map(|v| v * v).sum());
        if !(0.2..5.0).contains(&norm) {
            return self.filtered.map(|f| state(f, now_us));
        }
        let f = match self.filtered {
            None => sample,
            Some(old) => [0, 1, 2].map(|i| old[i] + 0.25 * (sample[i] - old[i])),
        };
        self.filtered = Some(f);
        Some(state(f, now_us))
    }
}

/// `a` is the measured reaction to gravity (points up), in g.
fn state(a: [f32; 3], timestamp: u64) -> MotionState {
    let norm = libm::sqrtf(a.iter().map(|v| v * v).sum()).max(1e-6);
    let up = a.map(|v| v / norm);
    let down = up.map(|v| -v);
    let inclination = libm::acosf(up[2].clamp(-1.0, 1.0)) * DEG;
    let near_flat = !(25.0..=155.0).contains(&inclination);
    let beta = libm::atan2f(up[1], up[2]) * DEG;
    let gamma = libm::atan2f(-up[0], libm::sqrtf(up[1] * up[1] + up[2] * up[2])) * DEG;
    let rotation = libm::atan2f(-down[0], -down[1]) * DEG;
    MotionState {
        timestamp,
        gravity_direction: MotionVector {
            value: down,
            quality: quality::MEDIUM,
        },
        inclination: MotionScalar {
            value: inclination,
            quality: quality::MEDIUM,
        },
        screen_rotation: MotionScalar {
            value: if rotation <= -180.0 { 180.0 } else { rotation },
            quality: if near_flat {
                quality::UNRELIABLE
            } else {
                quality::MEDIUM
            },
        },
        tilt: MotionPair {
            value: [beta, gamma],
            quality: quality::MEDIUM,
        },
        ..MotionState::default()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn flat_and_upright() {
        let mut f = Filter::default();
        let flat = f.update([0, 0, 65536], 1).unwrap();
        assert!(flat.inclination.value.abs() < 0.5);
        assert!(flat.tilt.value[0].abs() < 0.5 && flat.tilt.value[1].abs() < 0.5);
        let mut f = Filter::default();
        let upright = f.update([0, 65536, 0], 1).unwrap();
        assert!((upright.tilt.value[0] - 90.0).abs() < 0.5);
        assert!(upright.screen_rotation.value.abs() < 0.5);
    }
}

/// The Runtime carries motion in the driver ABI's shape; these convert the
/// gravity-level members both ways.
pub fn to_driver(m: &MotionState) -> pocket_drivers::MotionState {
    use pocket_drivers::abi::*;
    let mut out = pocket_drivers::MotionState::default();
    out.timestamp = m.timestamp;
    let mut g = PocketMotionGravityDirection::empty();
    g.value = m.gravity_direction.value;
    g.quality = m.gravity_direction.quality;
    out.gravity_direction = Some(g);
    let mut i = PocketMotionInclination::empty();
    i.value = [m.inclination.value];
    i.quality = m.inclination.quality;
    out.inclination = Some(i);
    let mut r = PocketMotionScreenRotation::empty();
    r.value = [m.screen_rotation.value];
    r.quality = m.screen_rotation.quality;
    out.screen_rotation = Some(r);
    let mut t = PocketMotionTilt::empty();
    t.value = m.tilt.value;
    t.quality = m.tilt.quality;
    out.tilt = Some(t);
    out
}

pub fn from_driver(m: &pocket_drivers::MotionState) -> MotionState {
    let mut out = MotionState {
        timestamp: m.timestamp,
        ..MotionState::default()
    };
    if let Some(g) = m.gravity_direction {
        out.gravity_direction = MotionVector {
            value: g.value,
            quality: g.quality,
        };
    }
    if let Some(i) = m.inclination {
        out.inclination = MotionScalar {
            value: i.value[0],
            quality: i.quality,
        };
    }
    if let Some(r) = m.screen_rotation {
        out.screen_rotation = MotionScalar {
            value: r.value[0],
            quality: r.quality,
        };
    }
    if let Some(t) = m.tilt {
        out.tilt = MotionPair {
            value: t.value,
            quality: t.quality,
        };
    }
    out
}
