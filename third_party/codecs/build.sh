#!/usr/bin/env bash
# Builds the encoders for recording: x264, x265, access to the hardware ones (NVENC, QSV, AMF, VAAPI) and of FFmpeg only
# what calls them and writes MP4. Prebuilt FFmpeg does not fit: it is under GPL-3.0, which is incompatible with GPL-2.0-only.
# Run by tools/dev.py: build.sh windows|ubuntu DESTINATION. The Windows build works both on Windows and on Ubuntu. The code
# lies in third_party/ and is not changed here.
set -euo pipefail
target=$1 out=$2
here=$(cd "$(dirname "$0")" && pwd)
code=$here/.. tools=${VRX_TOOLS:-$here/../../.tools}
make=make
if command -v cygpath > /dev/null; then   # running on Windows: its programs do not understand /c/... paths
    make=mingw32-make
    here=$(cygpath -m "$here") code=$(cygpath -m "$code") tools=$(cygpath -m "$tools") out=$(cygpath -m "$out")
fi
jobs=$(nproc)
work=$out.work
rm -rf "$work" "$out"
mkdir -p "$work" "$out/include" "$out/lib"

if [ "$target" = windows ]; then
    cross=x86_64-w64-mingw32- cxxlib=-lc++ system=
    export CC=${cross}clang AR=llvm-ar RANLIB=llvm-ranlib STRIP=llvm-strip RC=${cross}windres
    x264=(--host=x86_64-w64-mingw32)
    ffmpeg=(--target-os=mingw64 --arch=x86_64 --cc="$CC" --cxx="${cross}clang++" --ar=llvm-ar --nm=llvm-nm --ranlib=llvm-ranlib
        --strip=llvm-strip --windres="$RC" --enable-w32threads --enable-d3d11va --enable-libvpl --enable-amf)
    hardware=h264_nvenc,hevc_nvenc,h264_qsv,hevc_qsv,h264_amf,hevc_amf
else
    cxxlib=-lstdc++ system="-lm -lpthread -ldl"
    x264=(--enable-pic)
    ffmpeg=(--enable-pic --enable-pthreads --enable-vaapi)
    hardware=h264_nvenc,hevc_nvenc,h264_vaapi,hevc_vaapi
fi
cmake=(cmake -G Ninja -Wno-dev -DCMAKE_TOOLCHAIN_FILE="$code/../cmake/$target.cmake" -DCMAKE_BUILD_TYPE=Release
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DCMAKE_INSTALL_PREFIX="$out" -DCMAKE_INSTALL_LIBDIR=lib)

step() { echo "--- $1"; }
quiet() {   # the log is shown only on failure
    if ! "$@" > "$work/log.txt" 2>&1; then tail -40 "$work/log.txt"; echo "ERROR: $*"; exit 1; fi
}
copy() { mkdir -p "$work/$1"; git -C "$code/$1" archive HEAD | tar x -C "$work/$1"; cd "$work/$1"; }   # configure wants to write next to the code

step x264
copy x264
quiet ./configure "${x264[@]}" --prefix="$out" --enable-static --disable-cli --disable-opencl --disable-interlaced --bit-depth=8 --chroma-format=420
quiet $make -j"$jobs"
quiet $make install-lib-static

step x265
copy x265   # without .git: otherwise cmake looks for a release tag in the history, and we download a single commit
quiet "${cmake[@]}" -S source -B "$work/x265.build" -DENABLE_SHARED=OFF -DENABLE_CLI=OFF -DENABLE_LIBNUMA=OFF -DENABLE_PIC=ON
quiet cmake --build "$work/x265.build" --target install

step "access to hardware encoders"
mkdir -p "$out/include/ffnvcodec"
cp "$code"/nv-codec-headers/include/ffnvcodec/*.h "$out/include/ffnvcodec/"
if [ "$target" = windows ]; then
    mkdir -p "$out/include/AMF"
    cp -r "$tools"/amf/AMF/{core,components} "$out/include/AMF/"
    quiet "${cmake[@]}" -S "$code/libvpl" -B "$work/libvpl" -DBUILD_SHARED_LIBS=OFF -DINSTALL_EXAMPLES=OFF -DBUILD_EXPERIMENTAL=OFF
    quiet cmake --build "$work/libvpl" --target install
else
    mkdir -p "$out/include/va"
    cp "$code"/libva/va/*.h "$code"/libva/va/drm/va_drm.h "$out/include/va/"
    version() { sed -n "s/^va_api_$1_version = \([0-9]*\)$/\1/p" "$code/libva/meson.build"; }
    a=$(version major) b=$(version minor) c=$(version micro)
    sed "s/@VA_API_MAJOR_VERSION@/$a/; s/@VA_API_MINOR_VERSION@/$b/; s/@VA_API_MICRO_VERSION@/$c/; s/@VA_API_VERSION@/$a.$b.$c/" \
        "$code/libva/va/va_version.h.in" > "$out/include/va/va_version.h"
    quiet gcc -O2 -fPIC -fvisibility=hidden -Wall -I"$out/include" -c "$here/libva_late.c" -o "$work/libva_late.o"
    quiet ar rcs "$out/lib/libva_late.a" "$work/libva_late.o"
fi

step FFmpeg
copy ffmpeg
cp "$here/pkg-config.sh" "$work/pkg-config"   # a copy, because in a repository maintained on Windows files have no execute permission
chmod +x "$work/pkg-config"
export VRX_CODECS=$out VRX_CXX_LIB=$cxxlib VRX_SYSTEM_LIBS=$system
if ! ./configure "${ffmpeg[@]}" --prefix="$out" --pkg-config="$work/pkg-config" --extra-cflags="-I$out/include" --extra-ldflags="-L$out/lib" \
    --enable-gpl --enable-static --disable-shared --disable-debug --disable-doc --disable-programs --disable-autodetect --disable-everything \
    --disable-network --disable-avdevice --disable-avfilter --disable-swscale --disable-swresample \
    --enable-libx264 --enable-libx265 --enable-ffnvcodec --enable-nvenc --enable-encoder="libx264,libx265,$hardware" --enable-muxer=mp4 \
    > "$work/log.txt" 2>&1; then
    tail -20 "$work/log.txt"; tail -30 ffbuild/config.log; exit 1
fi
grep -E "^License|^(CONFIG_[A-Z0-9_]*_ENCODER|CONFIG_MP4_MUXER)=yes" "$work/log.txt" ffbuild/config.mak -h
quiet $make -j"$jobs"
quiet $make install-libs install-headers

mkdir -p "$out/licenses"
cp "$code/ffmpeg/COPYING.GPLv2" "$out/licenses/FFmpeg.txt"
cp "$code/x264/COPYING" "$out/licenses/x264.txt"
cp "$code/x265/COPYING" "$out/licenses/x265.txt"
if [ "$target" = windows ]; then cp "$code/libvpl/LICENSE" "$out/licenses/libvpl.txt"; fi
cd "$out"
rm -rf "$work" lib/pkgconfig lib/cmake share etc bin
ls -l lib/*.a lib/*.lib 2>/dev/null || true
