#!/usr/bin/env bash
# host = mesa surfaceless, arm = the phone's libvcgl
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
TOP="$HERE/../.."
OUT="${1:?usage: build.sh <out dir> [host]}"
mkdir -p "$OUT"
wayland-scanner server-header "$HERE/protocol/xdg-shell.xml" "$OUT/xdg-shell-server.h"
wayland-scanner client-header "$HERE/protocol/xdg-shell.xml" "$OUT/xdg-shell-client.h"
wayland-scanner private-code "$HERE/protocol/xdg-shell.xml" "$OUT/xdg-shell.c"
wayland-scanner server-header "$HERE/protocol/xdg-decoration-unstable-v1.xml" "$OUT/xdg-decoration-server.h"
wayland-scanner private-code "$HERE/protocol/xdg-decoration-unstable-v1.xml" "$OUT/xdg-decoration.c"
wayland-scanner server-header "$HERE/protocol/idle-inhibit-unstable-v1.xml" "$OUT/idle-inhibit-server.h"
wayland-scanner client-header "$HERE/protocol/idle-inhibit-unstable-v1.xml" "$OUT/idle-inhibit-client.h"
wayland-scanner private-code "$HERE/protocol/idle-inhibit-unstable-v1.xml" "$OUT/idle-inhibit.c"
T="$HERE/protocol/text-input-unstable-v3.xml"
wayland-scanner server-header "$T" "$OUT/text-input-server.h"
wayland-scanner client-header "$T" "$OUT/text-input-client.h"
wayland-scanner private-code "$T" "$OUT/text-input.c"
wayland-scanner server-header "$TOP/linux/vc-khrn/protocol/e6-vc-image.xml" "$OUT/e6-vc-image-server.h"
wayland-scanner private-code "$TOP/linux/vc-khrn/protocol/e6-vc-image.xml" "$OUT/e6-vc-image.c"
FF=host
if [ "${2:-}" = host ]; then
	CC=("${HOST_CC:-cc}" -DYAMASHELL_HOST)
	if [ -n "${SANITIZE:-}" ]; then
		CC=("${HOST_CC:-clang}" -DYAMASHELL_HOST -fsanitize=address,undefined -fno-omit-frame-pointer)
	fi
	read -ra FLAGS <<< "$(pkg-config --cflags --libs wayland-server xkbcommon egl glesv2 freetype2 libpng libjpeg libsystemd) -lm -lcrypt"
	read -ra APP_FLAGS <<< "$(pkg-config --cflags --libs wayland-client wayland-egl xkbcommon egl glesv2 freetype2 libpng libjpeg) -lm -lcrypt"
	SDBUS=(-lsystemd)
else
	SYSROOT="$TOP/work/sysroot-alpine"
	"$TOP/linux/initramfs/sysroot.sh" "$SYSROOT"
	CC=(clang --target=armv6-alpine-linux-musleabihf -march=armv6kz -mfloat-abi=hard -mfpu=vfp
		--sysroot="$SYSROOT" --ld-path=/usr/bin/arm-linux-gnu-ld -static-libgcc)
	[ -z "${TEST_INPUT:-}" ] || CC+=(-DYAMASHELL_TEST)
	FLAGS=(-I"$SYSROOT/usr/include/freetype2" -I"$SYSROOT/usr/include/elogind" -L"$OUT/../vc-khrn" -lvcgl -lwayland-server -lxkbcommon -lfreetype -lpng16 -ljpeg -lelogind -lm)
	FF=arm
	SDBUS=(-I"$SYSROOT/usr/include/elogind" -lelogind)
	APP_FLAGS=(-I"$SYSROOT/usr/include/freetype2" -L"$OUT/../vc-khrn" -lvcgl -lwayland-client -lwayland-egl -lxkbcommon -lfreetype -lpng16 -ljpeg -lm)
fi
"${CC[@]}" -std=gnu11 -O2 -g -Wall -Wextra -Werror -I"$OUT" -I"$HERE" \
	"$HERE/server.c" "$HERE/render.c" "$HERE/shell.c" "$HERE/input.c" "$HERE/data.c" "$HERE/console.c" "$HERE/ui.c" "$HERE/call.c" "$HERE/alarm.c" "$HERE/draw.c" "$HERE/status.c" "$HERE/shade.c" "$HERE/symbols.c" "$HERE/suggest.c" "$HERE/words.c" "$HERE/tasks.c" "$HERE/home.c" "$HERE/tiles.c" "$HERE/apps.c" "$HERE/notify.c" "$HERE/power.c" "$HERE/powermenu.c" "$HERE/proximity.c" "$HERE/lock.c" "$HERE/level.c" "$HERE/motion.c" "$HERE/config.c" "$HERE/config-dir.c" "$HERE/font.c" "$HERE/i18n.c" "$HERE/image.c" "$OUT/xdg-shell.c" "$OUT/xdg-decoration.c" "$OUT/idle-inhibit.c" "$OUT/text-input.c" "$OUT/e6-vc-image.c" \
	"$HERE/sound.c" "$HERE/haptics.c" "$HERE/apps/common/messages.c" "$HERE/apps/common/modem.c" "$HERE/apps/common/contacts.c" "$HERE/apps/common/sensors.c" "$HERE/apps/common/alarms.c" "$HERE/apps/common/widgets.c" "$HERE/widgets-shell.c" -DRY_SHELL -o "$OUT/yamashell" "${FLAGS[@]}"
mkdir -p "$OUT/lib" "$OUT/include"
cp "$HERE/docs/libryui.h" "$OUT/include/"
strict=(-Wl,--no-undefined)
[ -z "${SANITIZE:-}" ] || strict=()
common=("$HERE"/apps/common/{app,ryui,widgets,widgets-app,modal,field,keyboard,picker}.c)
"${CC[@]}" -std=gnu11 -O2 -g -Wall -Wextra -Werror -fPIC -fvisibility=hidden -shared -Wl,-soname,libryui.so.1 "${strict[@]}" -I"$OUT" -I"$HERE" -I"$HERE/apps/common" \
	"$HERE/ryui/libryui.c" "${common[@]}" "$HERE/motion.c" "$HERE/config.c" "$HERE/config-dir.c" "$HERE/font.c" "$HERE/i18n.c" "$HERE/haptics.c" "$OUT/xdg-shell.c" "$OUT/idle-inhibit.c" "$OUT/text-input.c" -o "$OUT/lib/libryui.so.1" "${APP_FLAGS[@]}"
ln -sf libryui.so.1 "$OUT/lib/libryui.so"
RYUI=(-I"$OUT/include" -L"$OUT/lib" -lryui -lpthread -Wl,-rpath-link,"$OUT/../vc-khrn")
[ "${2:-}" != host ] || RYUI+=(-Wl,-rpath,'$ORIGIN/lib')
TRIM=-Wl,--gc-sections,--as-needed
[ -z "${SANITIZE:-}" ] || TRIM=-Wl,--gc-sections
app(){
	local out=$1;shift
	"${CC[@]}" -std=gnu11 -O2 -g -Wall -Wextra -Werror -ffunction-sections -fdata-sections "$TRIM" -I"$HERE" -I"$HERE/apps/common" "$@" -o "$OUT/$out" "${RYUI[@]}"
}
C="$HERE/apps/common"
app ryui-demo "$HERE/ryui/demo.c"
app yamashell-clock "$HERE/apps/clock/clock.c" "$C/alarms.c" "$HERE/config-dir.c"
app yamashell-messages "$HERE/apps/messages/messages.c" "$C"/{messages,modem,contacts,i18n-app}.c
app yamashell-phone "$HERE/apps/phone/phone.c" "$C"/{modem,contacts,calls,i18n-app}.c
app yamashell-camera "$HERE"/apps/camera/*.c "${APP_FLAGS[@]}"
"$HERE/apps/gallery/ffmpeg.sh" "$FF"
F="$TOP/work/ffmpeg"
app yamashell-gallery "$HERE"/apps/gallery/*.c "$HERE/image.c" -I"$F/src" -I"$F/$FF" "$F/$FF/libavcodec/libavcodec.a" "$F/$FF/libavutil/libavutil.a" "${APP_FLAGS[@]}"
app yamashell-settings "$HERE"/apps/settings/*.c "$C"/{sensors,i18n-app}.c "$HERE"/{config,config-dir,level,font,image,apps}.c "${APP_FLAGS[@]}" "${SDBUS[@]}"
"${CC[@]}" -std=gnu11 -O2 -g -Wall -Wextra -Werror -I"$HERE" "$HERE/modem-state.c" "$HERE/apps/common/calls.c" -o "$OUT/yamashell-modem-state"
rm -rf "$OUT/locale"
python3 "$HERE/po/po.py" mo "$OUT/locale"
