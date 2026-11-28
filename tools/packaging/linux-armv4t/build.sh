#!/bin/sh
# Builds pocket-linux-kms as a static ARMv4T (ARM920T), soft-float musl
# executable with Zig as the C compiler and linker.
#
#   tools/packaging/linux-armv4t/build.sh [--features F] [cargo args...]
#
# Environment:
#   HOST_CONFIG  host config whose host contract is compiled in
#                (default: programs/linux-kms/examples/openmoko-freerunner.host.config.ts)
#   ZIG          Zig command (default: zig; "python3 -m ziglang" works)
#   NIGHTLY      Rust toolchain that builds the standard library (default: nightly)
#   OUT          work directory (default: .pocket-build/linux-armv4t)
#
# Needs bun, rustup with the NIGHTLY toolchain and its rust-src component,
# Zig 0.13 or later and libclang (the QuickJS bindings are generated for the
# target). The result is $OUT/cargo/armv4t-unknown-linux-musleabi/release/pocket-linux-kms.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
zig=${ZIG:-zig}
nightly=${NIGHTLY:-nightly}
out=${OUT:-$root/.pocket-build/linux-armv4t}
config=${HOST_CONFIG:-$root/programs/linux-kms/examples/openmoko-freerunner.host.config.ts}
target=armv4t-unknown-linux-musleabi
var=$(printf %s "$target" | tr 'a-z-' 'A-Z_')
mkdir -p "$out/bin" "$out/profile"

# Zig drops the flags it does not take and targets ARM920T.
cat > "$out/bin/cc" <<EOF
#!/bin/sh
for a in "\$@"; do
  shift
  case "\$a" in -fuse-ld=*|--target=*) ;; *) set -- "\$@" "\$a" ;; esac
done
exec $zig cc -target arm-linux-musleabi -mcpu=arm920t -marm "\$@"
EOF
printf '#!/bin/sh\nexec %s ar "$@"\n' "$zig" > "$out/bin/ar"
chmod +x "$out/bin/cc" "$out/bin/ar"
"$out/bin/cc" -O2 -c "$here/sync8.c" -o "$out/sync8.o"

(cd "$root" && bun tools/pocket.ts host export --config "$config" --out "$out/profile")

# Clang headers for bindgen come from Zig's bundled musl.
lib=$($zig env | sed -n 's/.*lib_dir"\{0,1\} *[=:] *"\([^"]*\)".*/\1/p')
export BINDGEN_EXTRA_CLANG_ARGS_$(printf %s "$target" | tr - _)="--target=arm-linux-musleabi -nostdinc -isystem $lib/include -isystem $lib/libc/include/arm-linux-musl -isystem $lib/libc/include/generic-musl -isystem $lib/libc/include/arm-linux-any -isystem $lib/libc/include/any-linux-any"
export POCKETJS_PROFILE_RS="$out/profile/pocket_profile.rs"
export "CC_$(printf %s "$target" | tr - _)=$out/bin/cc"
export "AR_$(printf %s "$target" | tr - _)=$out/bin/ar"
export "CARGO_TARGET_${var}_LINKER=$out/bin/cc"
export RUSTFLAGS="${RUSTFLAGS:-} -C link-arg=$out/sync8.o"

cd "$root"
exec cargo "+$nightly" build --release -p pocket-linux-kms \
  -Zjson-target-spec -Zbuild-std=std,panic_abort \
  --features pocket-guest-rquickjs/bindgen \
  --target "$here/$target.json" --target-dir "$out/cargo" "$@"
