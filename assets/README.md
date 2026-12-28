# yamashell assets

Installed to `/usr/share/yamashell/` by `megabuild.sh`. The fonts and the wallpaper can be replaced at runtime with an environment variable.

| File | Variable | Source | License |
| --- | --- | --- | --- |
| `wallpaper.jpg` | `YAMASHELL_WALLPAPER` (JPEG or PNG, any size, cropped to cover the screen) | GNOME `adwaita-d.jpg` from [gnome-backgrounds 42.0](https://gitlab.gnome.org/GNOME/gnome-backgrounds/-/tree/42.0/backgrounds), scaled down to 640x480 | CC BY-SA 3.0, GNOME Foundation |
| `Ubuntu-Regular.ttf`, `Ubuntu-Light.ttf` | `YAMASHELL_FONT`, `YAMASHELL_FONT_LIGHT` | [google/fonts](https://github.com/google/fonts/tree/bed55e0de5cfa8f5fb94f9a1f49409b5ec504469/ufl/ubuntu) | Ubuntu Font Licence 1.0, see `UFL.txt` |
| `MaterialIcons-Regular.ttf` | `YAMASHELL_ICONS` | [material-design-icons 4.0.0](https://github.com/google/material-design-icons/tree/4.0.0/font) | Apache License 2.0, see `LICENSE-material-icons.txt` |
| `NotoColorEmoji-small.ttf`, `emoji.list` | `YAMASHELL_EMOJI`, `YAMASHELL_EMOJI_LIST` | [Noto Color Emoji 2.047](https://github.com/googlefonts/noto-emoji), only the emojis made of one code point, scaled down by `emoji.py` | SIL OFL 1.1, see `OFL-noto.txt` |
| `NotoSans-currency.ttf` | `YAMASHELL_FONT_CURRENCY` | [Noto Sans 2.015](https://github.com/notofonts/latin-greek-cyrillic), only U+20A0 to U+20C0, for the signs Ubuntu lacks | SIL OFL 1.1, see `OFL-noto.txt` |
| `words/en`, `words/ru` | `YAMASHELL_WORDS` (the directory) | made by `words.py` from the [AOSP LatinIME word lists](https://android.googlesource.com/platform/packages/inputmethods/LatinIME/+/refs/heads/main/dictionaries/) and the sentences of [Tatoeba](https://tatoeba.org/en/downloads) | Apache License 2.0 (AOSP), CC BY 2.0 FR (Tatoeba and its contributors) |

Icons are looked up by Unicode code point (the font has no glyph names); the code points in `ui.c` come from the font's `codepoints` file and were checked against this exact font.

`applications/Alacritty.desktop` overrides the stock entry: alacritty shows as "Terminal" (the app marked `TerminalEmulator` goes on the home screen). Its icon is the stock scalable one from the alacritty package. The font size and the renderer come from `/etc/alacritty/alacritty.toml` (`linux/initramfs/alacritty.toml` in the e6-linux tree).

`wallpapers/` is listed by the settings app next to whichever file is the default wallpaper (`wallpaper.jpg`, or `YAMASHELL_WALLPAPER`'s directory); any JPEG or PNG put there shows up in Settings > Style > Wallpapers.