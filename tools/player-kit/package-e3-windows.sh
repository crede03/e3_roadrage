#!/bin/sh
# Package an existing Release build configured with QILIN_E3_PLAYER_KIT.
# Usage: package-e3-windows.sh <ninja-build> <llvm-mingw-windows> <output-folder>
set -eu
[ "$#" -eq 3 ] || { echo "Usage: $0 <ninja-build> <llvm-mingw-windows> <output-folder>" >&2; exit 2; }
here=$(CDPATH= cd "$(dirname "$0")" && pwd)
root=$(CDPATH= cd "$here/../.." && pwd)
build=$1
compiler=$2
pkg=$3
[ "$(basename "$pkg")" = e3-roadrage ] || { echo "Name the output folder e3-roadrage." >&2; exit 2; }
[ ! -e "$pkg" ] || { echo "Choose a new output folder." >&2; exit 2; }
grep -q '^QILIN_E3_PLAYER_KIT:BOOL=ON' "$build/CMakeCache.txt"
version=$(sed -nE 's/^project\([^ ]+ VERSION ([0-9]+\.[0-9]+\.[0-9]+) .*/\1/p' "$root/CMakeLists.txt")
[ -n "$version" ]

. "$here/games.sh"
PACKAGE=e3-roadrage
REPO=crede03/e3_roadrage
"${CMAKE:-cmake}" --install "$build" --component player --prefix "$pkg"
cp "$build/qilin_launcher.exe" "$pkg/Play E3 Road Rage.exe"
sh "$here/trim-toolchain.sh" "$compiler" "$pkg/kit/toolchain"
common_licenses "$pkg/LICENSES" "$build" "$root"
mv "$pkg/kit/toolchain/licenses" "$pkg/LICENSES/llvm-mingw"
sevenzip=$(sed -n 's/^FETCHCONTENT_SOURCE_DIR_QILIN_7ZIP:PATH=//p' "$build/CMakeCache.txt")
[ -n "$sevenzip" ] || sevenzip="$build/_deps/qilin_7zip-src"
mkdir -p "$pkg/LICENSES/7-Zip"
cp "$sevenzip/DOC/License.txt" "$pkg/LICENSES/7-Zip/"

cat > "$pkg/kit/game.txt" <<'PROFILE'
game=roadrage-e3
title=E3 Road Rage
exe=roadrage_e3.exe
boot=default.xbe
build=roadrage-e3
product=E3 Alpha
release=12 May 2001 Xbox E3 Alpha
package=e3-roadrage
repo=crede03/e3_roadrage
release_tag_prefix=e3-
release_asset_prefix=e3-roadrage-
input=folder
input_inside=default.xbe
input_noun=extracted E3 disc
input_hint=Choose the extracted 12 May 2001 E3 disc folder with default.xbe and its art, gui and sound folders.
identify={qilin} identify {input} --json --build {game:build}
step.1={qilin} lift {input} --any-build --out {gen}
compile_memory_mb=500
build_space_mb=2048
cache_mb=2048
run_args={input}
compiler=toolchain/bin/x86_64-w64-mingw32-clang++.exe
PROFILE

printf '%s\n' "$version" > "$pkg/kit/VERSION"
cat > "$pkg/README.txt" <<'README'
E3 Road Rage for Windows x64

Extract the entire archive, then open Play E3 Road Rage.exe. Select your
extracted 12 May 2001 Xbox E3 Alpha disc folder. The launcher builds the
runner locally using the included compiler. The first build may take
several minutes. Launch again to reuse the built runner.

Use a Vulkan-capable graphics driver. Press F10 in the game for the
session-only cheats.

Game files are supplied by the player. No separate source download or
developer tools are required. Keep the extracted kit together.

Source and release information: https://github.com/crede03/e3_roadrage
README

(cd "$pkg"; { find . -type f; printf './kit/files.txt\n'; } | LC_ALL=C sort -u | sed 's|^\./||') > "$pkg/kit/files.txt"
