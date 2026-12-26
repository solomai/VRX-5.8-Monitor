#!/usr/bin/env sh
# Answers FFmpeg's configure instead of pkg-config: Windows does not have it, and on Ubuntu it would find the system libraries.
# Only what build.sh has built
exists=0 want=
for a in "$@"; do
    case $a in
        --version) echo 0.29; exit 0 ;;
        --exists | --print-errors) exists=1 ;;
        --cflags | --libs | --variable=*) want=$a ;;
        -*) ;;
        *) package="${package-} $a" ;;
    esac
done
set -- $package
case $1 in
    x264) libs="-lx264 $VRX_SYSTEM_LIBS" ;;
    x265) libs="-lx265 $VRX_CXX_LIB $VRX_SYSTEM_LIBS" ;;
    ffnvcodec)   # 11.1.5.3: NVIDIA driver from 470; configure asks for a newer one first
        case $* in *">= 12"*) exit 1 ;; esac
        libs= ;;
    vpl) libs="-lvpl $VRX_CXX_LIB -lole32 -lgdi32 -luuid -ladvapi32" ;;
    libva | libva-drm) libs="-lva_late -ldl" ;;
    *) exit 1 ;;
esac
case $want in
    --cflags) if [ "$1" = vpl ]; then echo "-I$VRX_CODECS/include/vpl"; else echo "-I$VRX_CODECS/include"; fi ;;
    --libs) if [ -n "$libs" ]; then echo "-L$VRX_CODECS/lib $libs"; fi ;;
esac
exit 0
