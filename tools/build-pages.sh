#!/usr/bin/env bash

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPOSITORY_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
BUILD_DIR="${1:-$HOME/build/reinventing-the-wheel/wasm}"
SITE_DIR="$BUILD_DIR/site"

# Use this host's Emscripten and documentation environment when they are not
# already active.
EMSDK_ENV="${EMSDK:-$HOME/.local/share/emsdk}/emsdk_env.sh"
if ! command -v emcmake >/dev/null 2>&1 && [[ -f "$EMSDK_ENV" ]]; then
    # shellcheck source=/dev/null
    source "$EMSDK_ENV" >/dev/null 2>&1
fi
DOCS_VENV="$HOME/.venvs/reinventing-the-wheel"
if ! python3 -m mkdocs --version >/dev/null 2>&1 && [[ -x "$DOCS_VENV/bin/mkdocs" ]]; then
    PATH="$DOCS_VENV/bin:$PATH"
fi

if ! command -v emcmake >/dev/null 2>&1; then
    echo "emcmake was not found. Install and activate Emscripten first." >&2
    exit 1
fi

if ! python3 -m mkdocs --version >/dev/null 2>&1; then
    echo "MkDocs was not found. Run: python3 -m pip install -r requirements-docs.txt" >&2
    exit 1
fi

cd "$REPOSITORY_DIR"
emcmake cmake --preset wasm \
    -B "$BUILD_DIR" \
    -DCIRCUITSIM_WASM_LINK_OPTIMIZATION="${CIRCUITSIM_WASM_LINK_OPTIMIZATION:-3}"
cmake --build "$BUILD_DIR" --target circuitsim_wasm --parallel "${CIRCUITSIM_BUILD_JOBS:-1}"

# Refresh the full package even after an interrupted post-link packaging step,
# or when only JavaScript, JSON, or documentation changed.
cmake -E copy_directory "$REPOSITORY_DIR/visualizer-v2/static" "$BUILD_DIR/pages/simulator"
for artifact in circuitsim_wasm.js circuitsim_wasm.wasm; do
    cmake -E copy "$BUILD_DIR/$artifact" "$BUILD_DIR/pages/simulator/$artifact"
done
for asset in layout.json palette.json; do
    cmake -E copy "$REPOSITORY_DIR/visualizer-v2/$asset" "$BUILD_DIR/pages/simulator/$asset"
done
# Runtime profiles are local state and are intentionally ignored by Git.
cmake -E copy "$REPOSITORY_DIR/visualizer-v2/profiles.defaults.json" "$BUILD_DIR/pages/simulator/profiles.json"
cmake -E copy "$REPOSITORY_DIR/visualizer-v2/static/runtime-config.pages.js" "$BUILD_DIR/pages/simulator/runtime-config.js"

node "$REPOSITORY_DIR/tools/validate-pages-memory-layouts.mjs" \
    "$BUILD_DIR/pages/simulator/circuitsim_wasm.js" "$BUILD_DIR/pages/simulator/circuitsim_wasm.wasm" \
    "$BUILD_DIR/pages/simulator/layout.json"

EXAMPLE_FILTER_ARGS=()
if [[ -n "${CIRCUITSIM_EXAMPLE_FILTER:-}" ]]; then
    # Local focused rebuilds keep previously verified unrelated examples.
    # The generator rejects a missing previous bundle; CI defaults to all rows.
    EXAMPLE_FILTER_ARGS=("$CIRCUITSIM_EXAMPLE_FILTER" "${CIRCUITSIM_PREVIOUS_EXAMPLES:-$SITE_DIR/simulator/example-rows.json}")
fi
node "$REPOSITORY_DIR/tools/generate-example-rows.mjs" \
    "$BUILD_DIR/pages/simulator/circuitsim_wasm.js" "$BUILD_DIR/pages/simulator/circuitsim_wasm.wasm" \
    "$REPOSITORY_DIR/site-docs" "$BUILD_DIR/pages/simulator/example-rows.json" "${EXAMPLE_FILTER_ARGS[@]}"

CIRCUITSIM_EXAMPLE_ROWS="$BUILD_DIR/pages/simulator/example-rows.json" python3 -m mkdocs build \
    --config-file "$REPOSITORY_DIR/mkdocs.yml" \
    --strict \
    --site-dir "$SITE_DIR"

cmake -E rm -rf "$SITE_DIR/simulator"
cmake -E copy_directory "$BUILD_DIR/pages/simulator" "$SITE_DIR/simulator"
cmake -E touch "$SITE_DIR/.nojekyll"

echo "GitHub Pages site built at $SITE_DIR"
