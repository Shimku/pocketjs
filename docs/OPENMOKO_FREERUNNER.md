# Openmoko Neo FreeRunner

**`programs/linux-kms` builds for the Openmoko Neo FreeRunner (GTA02) as a static ARMv4T executable that draws to `/dev/fb0` and reads touch from evdev.** The executable needs no X server, GTK, tslib or shared libc on the phone, so the same file can run on any distribution with a kernel of 2.6.12 or later. Its software rasterizer draws into RAM; the fbdev driver converts only the damaged pixels to RGB565 and writes them to the Glamo framebuffer.

See [Linux components](../platforms/linux/README.md) for the drivers and [the Linux KMS program](../programs/linux-kms/README.md) for its options.

## Device facts

| Fact | Value |
|---|---|
| SoC | Samsung S3C2442, ARM920T at 400 MHz, ARMv4T, no FPU |
| Memory | 128 MB |
| Display | 480 × 640 RGB565 through the Glamo 3362, `/dev/fb0` |
| Touch | resistive, single contact, evdev `BTN_TOUCH`, `ABS_X`, `ABS_Y` with raw readings from 0 to 1023 |
| Buttons | evdev, AUX and POWER |

The ARM920T implements ARMv4T. **ARMv5 instructions (`blx`, `clz`, `ldrd`, `strd`, `ldrex`, `movw`) fault on it, so the build has to take every instruction from an ARMv4T code generator, including the C library and the compiler runtime.** The Rust standard library and musl are built for `arm920t` in the recipe below, so no prebuilt ARMv5 code enters the executable.

## Host contract

`programs/linux-kms/examples/openmoko-freerunner.host.json` promises a 480 × 640 display at density 1, 30 Hz and the capabilities `input.touch` and `text.glyphs.baked`. It describes the physical panel, so the fbdev driver accepts the Glamo framebuffer. Applications compile against it:

```sh
bun tools/pocket.ts compile --config /product/pocket.host.config.ts --output dist/app.pkb
```

The `host` field of the product's `pocket.host.config.ts` names the example contract or a copy of it. **A product that wants a 240 × 320 layout at twice the density sets `logicalViewports` to `[[240, 320]]` and `rasterDensity` to `2`.** The panel stays 480 × 640 and the program scales touch coordinates to the logical viewport. The contract is compiled into the executable, so each contract needs its own build.

The program does not compose `data.fs`, text input, motion or audio, so the contract cannot promise those capabilities. The panel reports one contact, so pinch gestures do not arrive.

## Build

`tools/packaging/linux-armv4t/build.sh` builds `pocket-linux-kms` for the target `armv4t-unknown-linux-musleabi`. Rust has no such target, so the recipe carries a target specification (`armv4t-unknown-linux-musleabi.json`: `arm920t`, soft float, strict alignment, static musl) and builds the standard library from source with `-Zbuild-std`. Zig is the C compiler and linker; it builds musl for `arm920t` on demand.

Requirements:

- bun, to export the host contract
- rustup with a nightly toolchain and its `rust-src` component
- Zig 0.13 or later (`pip install ziglang` provides one; set `ZIG="python3 -m ziglang"`)
- libclang, because the QuickJS bindings are generated for the target

```sh
bun install --frozen-lockfile
rustup toolchain install nightly --component rust-src
tools/packaging/linux-armv4t/build.sh
```

The executable is `.pocket-build/linux-armv4t/cargo/armv4t-unknown-linux-musleabi/release/pocket-linux-kms`, about 2.3 MB. `HOST_CONFIG` selects another host contract and `OUT` another work directory.

**ARMv4T has no `ldrex` and `strex`, so Rust and LLVM implement 32-bit atomics with the kernel's user helper at `0xffff0fc0`.** Kernel 2.6.12 and later provide it. QuickJS names the 8-byte `__sync_*` functions for `Atomics` on BigInt arrays; the kernel has no 64-bit helper before 3.1. `sync8.c` defines single-thread versions so the link succeeds. PocketJS creates no shared memory, so they never run.

## Run

The program must own the framebuffer, so the display server of the phone's distribution has to be stopped first.

```sh
pocket-linux-kms --package app.pkb --fb /dev/fb0 \
  --input /dev/input/event1 --pointercal /etc/pointercal --graphics-console
```

`--pointercal` maps the raw touch readings through the tslib calibration file that the phone's distribution keeps in `/etc/pointercal`. The Om 2007.2 image (20080424) ships `557 38667 -4654632 -51172 121 46965312 65536`, which swaps the axes. `--graphics-console` stops the kernel console from drawing its cursor over the framebuffer. Without `--input`, the program opens every `/dev/input/event*` device.

## Validation

Checked on the build host with the executable this recipe produces:

- `readelf -A` reports `Tag_CPU_arch: v4T`. A disassembly of the executable contains none of the ARMv5 and later instructions listed above.
- `pocket-linux-kms --check` admits a 480 × 640 bundle against the contract.
- `--headless --frames 5` runs the bundle under `qemu-arm`.
- The `Pointercal` unit tests cover the matrix of the Om 2007.2 image.

QEMU has no ARM920T model, so the runs use an ARM926 core, which also executes ARMv4T code. The instruction scan carries the ARMv4T claim.

Not yet validated: a FreeRunner. Touch calibration, the framebuffer driver on the Glamo, frame times and the kernel's behavior with the build need a phone.
