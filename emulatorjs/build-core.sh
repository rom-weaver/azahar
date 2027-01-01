#!/usr/bin/env bash
# Builds the Azahar libretro core, links it with EmulatorJS/RetroArch and writes the release files.
# Usage: build-core.sh <release-dir>
#   WORK_DIR  where RetroArch is checked out and linked (default: <repository>/build-emulatorjs)
# Needs Emscripten 3.1.74 (emmake on PATH), CMake 3.31, git, node and 7z.
set -euo pipefail

[ $# -eq 1 ] || { echo "usage: $0 <release-dir>" >&2; exit 2; }
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
repo=$(cd "$here/.." && pwd)
mkdir -p "$1"
release=$(cd "$1" && pwd)
[ -z "$(ls -A "$release")" ] || { echo "error: $release is not empty" >&2; exit 1; }
work=${WORK_DIR:-$repo/build-emulatorjs}
mkdir -p "$work"
work=$(cd "$work" && pwd)

retroarch_url=https://github.com/EmulatorJS/RetroArch.git
retroarch_commit=d907a125ee76e02a21d89003c140fd0b72886e90
started=$(date -u +%Y-%m-%dT%H:%M:%S+00:00)

(cd "$repo" && emmake bash ./build-emscripten.sh)

retroarch=$work/RetroArch
if [ ! -d "$retroarch/.git" ]; then
  git init -q "$retroarch"
  git -C "$retroarch" remote add origin "$retroarch_url"
fi
git -C "$retroarch" fetch -q --depth 1 origin "$retroarch_commit"
git -C "$retroarch" checkout -q --force --detach "$retroarch_commit"
git -C "$retroarch" apply "$here/retroarch-azahar-link.patch"

# The values match the azahar entries in RetroArch's emulatorjs/build-emulatorjs.sh after the patch.
cp "$repo/build-emscripten/azahar_libretro_emscripten.a" "$retroarch/libretro_emscripten.a"
(
  cd "$retroarch"
  emmake make -f Makefile.emulatorjs clean >/dev/null
  rm -f libretro_emscripten.bc
  emmake make -f Makefile.emulatorjs -j"$(nproc)" platform=emscripten \
    HAVE_7ZIP=1 HAVE_CHD=0 HAVE_THREADS=1 PTHREAD_POOL_SIZE=8 ASYNC=0 HAVE_OPENGLES3=1 \
    STACK_SIZE=134217728 INITIAL_HEAP=805306368 HAVE_AL=0 HAVE_RWEBAUDIO=1 TARGET=azahar_libretro.js
)

pack=$work/pack
rm -rf "$pack"
mkdir -p "$pack"
cp "$retroarch/azahar_libretro.js" "$retroarch/azahar_libretro.wasm" "$here/core.json" "$here/build.json" "$pack/"
cp "$repo/LICENSE.txt" "$pack/license.txt"
(cd "$pack" && 7z a "$release/azahar-thread-wasm.data" ./* >/dev/null)

STARTED=$started node -e '
  const { options } = JSON.parse(require("node:fs").readFileSync(process.argv[1], "utf8"));
  const buildEnd = new Date().toISOString().replace(/\.\d+Z$/, "+00:00");
  console.log(JSON.stringify({ core: "azahar", buildStart: process.env.STARTED, buildEnd, options }));
' "$here/core.json" >"$release/azahar.json"
cp "$here/retroarch-azahar-link.patch" "$release/"
(cd "$release" && sha256sum azahar-thread-wasm.data azahar.json retroarch-azahar-link.patch >SHA256SUMS && cat SHA256SUMS)
