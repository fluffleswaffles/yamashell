#!/usr/bin/env bash
# yes, ffmpeg. i swear this'll work good enough.
set -euo pipefail
TOP="$(cd "$(dirname "$0")/../../../.." && pwd)"
W="$TOP/work/ffmpeg";V=8.0;SUM=b2751fccb6cc4c77708113cd78b561059b6fa904b24162fa0be2d60273d27b8e
O="$W/$1"
[ ! -e "$O/.done" ] || exit 0
mkdir -p "$W" "$TOP/work/dl"
exec 9>"$W/.lock";flock 9
[ ! -e "$O/.done" ] || exit 0
T="$TOP/work/dl/ffmpeg-$V.tar.xz"
[ -e "$T" ] || { curl -fL --retry 3 -o "$T.part" "https://ffmpeg.org/releases/ffmpeg-$V.tar.xz";mv "$T.part" "$T"; }
echo "$SUM  $T" | sha256sum -c --quiet
[ -e "$W/src/configure" ] || { rm -rf "$W/src.new";mkdir "$W/src.new";tar xf "$T" -C "$W/src.new" --strip-components=1;mv "$W/src.new" "$W/src"; }
if [ "$1" = arm ]; then
	M="--target=armv6-alpine-linux-musleabihf -march=armv6kz -mfloat-abi=hard -mfpu=vfp --sysroot=$TOP/work/sysroot-alpine"
	C=(--enable-cross-compile --target-os=linux --arch=arm --cpu=arm1176jzf-s --cc=clang --as=clang --ar=llvm-ar --ranlib=llvm-ranlib --nm=llvm-nm
		--extra-cflags="$M -ffunction-sections -fdata-sections" --extra-ldflags="$M --ld-path=/usr/bin/arm-linux-gnu-ld -static-libgcc")
else
	C=(--disable-x86asm)
fi
rm -rf "$O";mkdir "$O";cd "$O"
"$W/src/configure" "${C[@]}" --disable-everything --disable-autodetect --disable-doc --disable-programs --disable-network \
	--disable-avdevice --disable-avfilter --disable-avformat --disable-swresample --disable-swscale --disable-debug \
	--enable-decoder=h264 --enable-pic > configure.log 2>&1 || { tail -20 configure.log;exit 1; }
make -j"$(nproc)" > make.log 2>&1 || { grep -m10 error make.log;exit 1; }
: > .done
