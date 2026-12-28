# yamashell

The shell and system apps of [rapuyama-linux](https://github.com/fluffleswaffles/rapuyama-linux), for phones with a VideoCore. It is a small Wayland compositor that draws everything with GLES 2.

Tested on the Nokia E6 (640x480). The portrait layout (360x640) has only been tested on a computer.

## What is in it

| Part | What it does |
| --- | --- |
| Shell | Home screen with widgets, app menu, shade, notifications, lock screen, running apps, calls and an on-screen keyboard with word suggestions |
| Phone, Messages | Calls, contacts and SMS |
| Camera, Gallery | Photos and video |
| Clock | Alarms, timer and stopwatch |
| Settings | Everything else, including Wi-Fi and Bluetooth |
| libryui | The toolkit for apps |

Other Wayland apps run too. The [graphics doc](https://github.com/fluffleswaffles/rapuyama-linux/blob/main/docs/wayland-gpu.md) explains which ones are fast.

## Controls

| Do this | To |
| --- | --- |
| Pull from the left or right edge, or End | Go back |
| Push the bottom handle up, or Home | Go home |
| Push it further, or hold Home | See running apps. Swipe a card up to close the app |
| Drag the status bar down, or hold Messages | Open the shade |
| Messages | Open the app menu |
| Hold End | Close the app |
| D-pad and OK | Use everything without touch |

## Write an app

Use only [`libryui.h`](docs/libryui.h). The same program then also runs on [JigokuMaster's userland](https://github.com/JigokuMaster/e5-rapuyama-linux-userland) for phones without a GPU. The API is a draft and can still change.

## Build

```sh
./build.sh <out dir> host   # for your computer
./build.sh <out dir>        # for the phone, inside rapuyama-linux
```

The computer build needs `wayland-scanner` and the development packages of wayland, xkbcommon, EGL, GLES 2, freetype2, libpng, libjpeg and libsystemd. `SANITIZE=1` adds the memory checks.

For the phone, `megabuild.sh` in rapuyama-linux builds and installs everything.

## Settings

Settings are in `~/.config/yamashell/settings.conf`, one `key=value` per line. Vibrations can be changed in `haptics.conf` next to it.

To translate yamashell, see [po/README.md](po/README.md).

## License

GPL-2.0-only, see [LICENSE](LICENSE). Fonts, icons and wallpapers have [their own licenses](assets/README.md). nanosvg uses the [zlib license](third_party/nanosvg/LICENSE.txt).
