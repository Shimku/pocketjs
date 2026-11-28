# iPod nano 7th generation (nano7g)

This experimental host runs MicroTS apps on the iPod nano 7th generation as
[NanoApps](https://github.com/nfzerox/NanoApps) `RAW_SURFACE` apps. **MicroTS
compiles the TypeScript model and TSX view into Rust; the app links the
generated code, the retained core and the software rasterizer, with no
JavaScript VM.** Apps:

- [`apps/nano7g-hero`](../../apps/nano7g-hero), a 240 x 432 touch version of
  the Hero scene;
- [`apps/nano7g-tilt`](../../apps/nano7g-tilt), a `MotionHandler` demo on the
  accelerometer;
- [`apps/nano7g-samples`](../../apps/nano7g-samples): nano7g configs for the
  upstream `gba-hero`, `ipodnano-hero` and `hero` samples at their own logical
  size with `presentation: "fit"`;
- `apps/solid-aot-lab/nano7g.host.config.ts` and
  `apps/vue-sfc-lab/nano7g.host.config.ts`, the same for those two labs.

Apps that use QuickJS are not part of this target yet. Several apps can be linked into one library (`build.ts --sample=key:dir`,
repeated); it opens with a menu, and each app's menu key stops it, drops
everything it allocated and returns to the menu.

## Device contract

| Fact | Value |
| --- | --- |
| CPU | ARM Cortex-A5 |
| Code | Thumb-2, soft float (the firmware traps VFP and NEON in app code) |
| Panel | 240 x 432 portrait, XRGB8888 framebuffer composited by the OS |
| Input | one touch point from the NanoApps surface runtime; volume up and down as Up and Down |
| Buttons | apps that want `input.buttons` get an on-screen pad: below the view in portrait, translucent over it in landscape (the panel is turned for apps wider than 240); `-`/`+` keys for a relative axis (click wheel samples) |
| Motion | the accelerometer (3 x int32 at 1/65536 g) as `MotionState` gravity, beta, gamma, inclination; low-pass filtered, quality medium |
| Display | `native` at 240 x 432; other logical sizes render to an offscreen buffer and are scaled to fit (bilinear) |
| Heartbeat | about 60 Hz; one Runtime tick per 1/30 s of wall time, at most one per heartbeat |
| Heap | one OS heap block per app, sized from its measured ARM peak (`Spec.heap`), taken only if the OS keeps 1 MiB in one block and 2 MiB in all |
| Audio, network, files | not used |

The app is loaded by the NanoApps resident into an OS heap arena and relocated
at load time. The relocator rebases absolute words only, so the library is
built with `+no-movt` and the static relocation model.

## Memory and lifecycle

Raw surface apps get no quit callback. The shim allocates the Rust heap as one
OS block and registers it as the app's aux block, which the resident frees when
the app unloads (Home, app switch, relaunch). Nothing else is allocated, so
quitting returns all memory. A cached relaunch re-enters the image without
reloading it: the runtime zeroes `.bss`, and every Rust static the shim uses
lives in `.bss` and is rebuilt on start.

A Rust panic long-jumps back into the shim, which shows the failing line and
the heap peak and stops ticking; Home still exits.

The Rust core (boot and every frame) runs on a private 48 KB stack carved from
the top of the heap block: boot needs about 19 KB and the first layout of a
large sample about 13 KB, more than the app task stack is known to give. The
file `/Apps/Data/PocketJS/no_private_stack.txt` on the iPod turns this off.

## Build

From a checkout with Bun, Rustup (toolchain `nightly-2026-07-02` with
`rust-src`) and Arm GNU `arm-none-eabi-gcc`:

```sh
bun install --frozen-lockfile
bun tools/wasm.ts
bun tools/pocket.ts compile --config apps/nano7g-hero/pocket.host.config.ts --project-root . --target nano7g --aot --out .pocket-build/generated/nano7g
bun tools/build/nano7g/build.ts --aot-dir=.pocket-build/generated/nano7g --outdir=dist/nano7g
# or several apps in one library with a menu:
#   --sample=jshero:.pocket-build/generated/nano7g --sample=tilt:<dir> ...
git clone https://github.com/nfzerox/NanoApps ../NanoApps   # the SDK is not vendored here
make -C programs/nano7g/nanoapps NANOAPPS_SDK=$PWD/../NanoApps/sdk \
  POCKETNANO_LIB=$PWD/dist/nano7g/target/thumbv7a-none-eabi/release/libpocketjs_nano7g.a \
  APP_NAME=nano7g-hero POCKETNANO_TITLE='"PocketJS Hero"' BUILD=$PWD/dist/nano7g/app
```

`build.ts` runs the [host preview](preview/src/main.rs) over a scripted touch
session (PNG frames, a full-tree layout check on every frame, heap counts) and
builds the [crate](src/lib.rs) for `thumbv7a-none-eabi`. The
[NanoApps shim](nanoapps/pocketnano.c) links it into `pjhero.hbapp`.

## Credits

PocketJS (MIT). NanoApps SDK and resident by nfzerox (MIT). The iPod nano 7G
untether and loader work by the wInd3x, ipod_sun and nano7-untethered projects.
