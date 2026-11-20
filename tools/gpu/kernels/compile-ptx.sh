#!/bin/bash
# Compile every kernel of the GPU kernel list to 32-bit PTX for sm_70 with the
# local clang (no NVIDIA SDK), and list the PTX instruction forms each uses.
#   tools/gpu/kernels/compile-ptx.sh OUT_DIR
# Writes OUT_DIR/<kernel>.ptx, OUT_DIR/<kernel>.forms, OUT_DIR/all.forms.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=${1:?usage: compile-ptx.sh OUT_DIR}
mkdir -p "$out"
clang=${CLANG:-clang-18}
for src in "$here"/*.cu; do
    name=$(basename "$src" .cu)
    "$clang" -target i386-pc-linux-gnu -x cuda --cuda-device-only -nocudainc -nocudalib \
        --cuda-gpu-arch=sm_70 -Xclang -target-feature -Xclang +ptx61 -O2 -S \
        "$src" -o "$out/$name.ptx"
    # An instruction line: optional predicate guard, then the opcode with its modifiers.
    grep -E '^\s+(@%?!?[a-z0-9]+\s+)?[a-z][a-z0-9_.]*' "$out/$name.ptx" \
        | sed -E 's/^\s+(@%?!?[a-z0-9]+\s+)?//; s/[ \t].*$//; s/;$//' \
        | grep -v -E '^\.' | sort -u > "$out/$name.forms"
done
cat "$out"/*.forms | sort -u > "$out/all.forms"
wc -l "$out"/*.forms
