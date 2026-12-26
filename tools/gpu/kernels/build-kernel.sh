#!/bin/bash
# CUDA source to the GPU's machine code (Part III stage 7c):
#   tools/gpu/kernels/build-kernel.sh KERNEL.cu OUT_DIR [BUILD_DIR]
# clang (no NVIDIA SDK) emits 32-bit PTX for sm_70; gpu_translate (from
# BUILD_DIR, default the release build) writes both binaries' assembly:
# OUT_DIR/NAME.ptx, OUT_DIR/NAME.pascal.s, OUT_DIR/NAME.volta.s.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
src=${1:?usage: build-kernel.sh KERNEL.cu OUT_DIR [BUILD_DIR]}
out=${2:?usage: build-kernel.sh KERNEL.cu OUT_DIR [BUILD_DIR]}
build=${3:-$HOME/build/reinventing-the-wheel/release}
name=$(basename "$src" .cu)
mkdir -p "$out"
"${CLANG:-clang-18}" -target i386-pc-linux-gnu -x cuda --cuda-device-only -nocudainc -nocudalib \
    --cuda-gpu-arch=sm_70 -Xclang -target-feature -Xclang +ptx61 -O2 -S -I "$here" \
    "$src" -o "$out/$name.ptx"
"$build/gpu_translate" "$out/$name.ptx" > "$out/$name.pascal.s"
"$build/gpu_translate" --volta "$out/$name.ptx" > "$out/$name.volta.s"
echo "$out/$name.ptx $out/$name.pascal.s $out/$name.volta.s"
