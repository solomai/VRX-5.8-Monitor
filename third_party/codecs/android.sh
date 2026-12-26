#!/usr/bin/env bash
# Android: of FFmpeg only MP4 writing is needed, since the system itself encodes (core/record/mediacodec.cpp).
# Run by tools/dev.py: android.sh arm64-v8a|x86_64 DESTINATION. The code lies in third_party/ and is not changed here.
set -euo pipefail
abi=$1
code=$(cd "$(dirname "$0")/.." && pwd) out=$2 tools=$VRX_TOOLS
host=linux-x86_64 exe= make=make host_cc=gcc
if command -v cygpath > /dev/null; then   # running on Windows: its programs do not understand /c/... paths
    code=$(cygpath -m "$code") out=$(cygpath -m "$out") tools=$(cygpath -m "$tools")
    host=windows-x86_64 exe=.exe make=mingw32-make host_cc=x86_64-w64-mingw32-clang
fi
bin=$tools/ndk/toolchains/llvm/prebuilt/$host/bin
case $abi in arm64-v8a) arch=aarch64 ;; x86_64) arch=x86_64 ;; *) echo "unknown system: $abi"; exit 1 ;; esac
work=$out.work
rm -rf "$work" "$out"
mkdir -p "$work" "$out"
quiet() {   # the log is shown only on failure
    if ! "$@" > "$work.log" 2>&1; then tail -40 "$work.log"; echo "ERROR: $1"; exit 1; fi
}

git -C "$code/ffmpeg" archive HEAD | tar x -C "$work"   # configure wants to write next to the code
cd "$work"
quiet ./configure --prefix="$out" --enable-cross-compile --target-os=android --arch=$arch --enable-pic --enable-pthreads --disable-x86asm \
    --cc="$bin/clang$exe --target=$arch-linux-android28" --cxx="$bin/clang++$exe --target=$arch-linux-android28" --host-cc=$host_cc \
    --ar="$bin/llvm-ar$exe" --nm="$bin/llvm-nm$exe" --ranlib="$bin/llvm-ranlib$exe" --strip="$bin/llvm-strip$exe" \
    --enable-static --disable-shared --disable-debug --disable-doc --disable-programs --disable-autodetect --disable-everything \
    --disable-network --disable-avdevice --disable-avfilter --disable-swscale --disable-swresample --enable-muxer=mp4
quiet $make -j"$(nproc)"
quiet $make install-libs install-headers
mkdir -p "$out/licenses"
cp COPYING.LGPLv2.1 "$out/licenses/FFmpeg.txt"
cd "$out"
rm -rf "$work" "$work.log" lib/pkgconfig share
ls -l lib/*.a
