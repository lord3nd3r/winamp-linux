#!/usr/bin/env bash
# Build the optional x86 Linux AVS helper next to an existing Winamp build.
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
out=$(realpath "${1:-build}")
src="$out/_deps/vis_avs"
rev=1cee1f3d4f783b830538c3e4d2082a2c59521dee
if [[ ! -d "$src/.git" ]]; then
    git clone https://github.com/grandchild/vis_avs.git "$src"
fi
git -C "$src" checkout --detach "$rev"
# The upstream NO_PIPEWIRE stubs need the input type declarations too.
stub="$src/avs/vis_avs/audio_in_linux_pipewire.cpp"
if ! grep -A1 '^#else  // NO_PIPEWIRE' "$stub" | grep -q audio_in.h; then
    sed -i '/^#else  \/\/ NO_PIPEWIRE/a #include "audio_in.h"' "$stub"
fi
toolchain="$src/CMake-Linux32cross-toolchain.txt"
if [[ -f /usr/lib/i386-linux-gnu/pkgconfig/uuid.pc ]]; then
    sed 's@/usr/lib32@/usr/lib/i386-linux-gnu@' "$toolchain" > "$src/ubuntu.cmake"
    toolchain="$src/ubuntu.cmake"
fi
cmake -S "$src" -B "$src/build32" -G Ninja --toolchain "$toolchain" \
      -DNO_PIPEWIRE=ON -DCMAKE_BUILD_TYPE=Release
cmake --build "$src/build32" --target libavs -j "${JOBS:-4}"
dest="$out/avs"
mkdir -p "$dest"
cp "$src/build32/libavs.so" "$src/LICENSE.TXT" "$dest/"
strip --strip-unneeded "$dest/libavs.so"
presets="$src/avs/vis_avs/presets"
cp "$presets/Tag - Bitter Paper.avs" "$dest/default.avs"
cp "$presets/yay mk ii.avs" "$dest/waves.avs"
cp "$presets/justin - superscope love.avs" "$dest/scope.avs"
cp "$presets/justin - joy.avs" "$dest/joy.avs"
g++ -m32 -O2 -std=c++17 -I"$src/avs/vis_avs" "$root/src/avs_helper.cpp" \
    -L"$dest" -Wl,-rpath,'$ORIGIN' -lavs -o "$dest/winamp-avs"
