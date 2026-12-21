#!/bin/sh
# Android regression: a program that draws raster text links the raster
# service on Android, its C provider compiles for each ABI with the Android
# text entry point, and the Java rasterizer compiles against the platform.
set -eu
cd "$(dirname "$0")/../../.."
root=$PWD
export ZIRAN_ROOT=$root
compiler=${BUILD_DIR:-build}/ziran-compile
case "$compiler" in /*) ;; *) compiler=$root/$compiler ;; esac
sdk=${ANDROID_SDK_ROOT:-${ANDROID_HOME:-$HOME/Android/Sdk}}
ndk=${ANDROID_NDK_HOME:-$(ls -d "$sdk"/ndk/* 2>/dev/null | sort -V | tail -1)}
toolchain=$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin
platform=$(ls -d "$sdk"/platforms/android-* 2>/dev/null | sort -V | tail -1)
test -d "$toolchain" || { echo "Android NDK not found under $sdk/ndk" >&2; exit 1; }
test -f "$platform/android.jar" || { echo "Android platform jar not found under $sdk" >&2; exit 1; }
work=$(mktemp -d "${TMPDIR:-/tmp}/raster-android.XXXXXX")
trap 'rm -rf "$work"' EXIT
fail() { echo "raster Android regression: $*" >&2; exit 1; }

./ziran build modules/raster/tests/android-consumer.ts -o "$work/consumer.zx" >/dev/null
"$compiler" services "$work/consumer.zx" --sdk-from modules/raster/tests/android-consumer.ts \
    --target android -o "$work/services"
for file in native.c android.c; do
    grep -qx "$root/modules/raster/$file" "$work/services/services.sources" ||
        fail "the Android provider does not list $file"
done
grep -q 'modules/raster/java/RasterText.java' "$work/services/services.java" ||
    fail "the Android provider does not list its Java rasterizer"

for abi in ${ZIRAN_ANDROID_ABIS:-armeabi-v7a arm64-v8a}; do
    case "$abi" in
        armeabi-v7a) cc=armv7a-linux-androideabi21-clang ;;
        arm64-v8a) cc=aarch64-linux-android21-clang ;;
        x86) cc=i686-linux-android21-clang ;;
        x86_64) cc=x86_64-linux-android21-clang ;;
        *) fail "unsupported ABI $abi" ;;
    esac
    for file in native.c android.c; do
        "$toolchain/$cc" -std=gnu11 -O2 -fPIC -Wall -Wextra -Wno-unused-parameter -Werror -c \
            -I"$root/src" -I"$root/modules/host" -include "$work/services/services.h" \
            "modules/raster/$file" -o "$work/$abi-$file.o"
    done
    # native.c takes its glyph coverage from android.c on Android.
    "$toolchain/llvm-nm" "$work/$abi-native.c.o" | grep -q ' U zx_raster_text$' ||
        fail "$abi native.c does not use the Android text provider"
    "$toolchain/llvm-nm" "$work/$abi-android.c.o" | grep -q ' T zx_raster_text$' ||
        fail "$abi android.c does not define zx_raster_text"
    echo "raster Android $abi: provider compiles with Android text"
done
mkdir -p "$work/classes"
javac -nowarn -source 8 -target 8 -bootclasspath "$platform/android.jar" \
    -d "$work/classes" modules/raster/java/RasterText.java 2>"$work/javac.txt" ||
    { cat "$work/javac.txt" >&2; fail "RasterText.java does not compile"; }
echo "raster Android: RasterText.java compiles against $(basename "$platform")"
