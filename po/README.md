# Translations

yamashell and its apps are written in English and translated with gettext catalogs. The phone's C library (musl) reads them; no gettext package is needed on the phone or on the build machine.

## For translators

1. Copy `yamashell.pot` to `LANG.po`, where `LANG` is the language code: `ru.po`, `fi.po`, `pt_BR.po`.
2. Set the header's `Plural-Forms` line for the language. The template has the English one. For Russian, for example:
   `"Plural-Forms: nplurals=3; plural=(n%10==1 && n%100!=11 ? 0 : n%10>=2 && n%10<=4 && (n%100<10 || n%100>=20) ? 1 : 2);\n"`
3. Translate the `msgstr` lines. Any `.po` editor works (Poedit, Lokalize, Weblate).
   - `#.` lines are notes from the developers: where the text shows and what it means.
   - Keep the printf parts: `%d`, `%s`, `%.1f`. To change their order, number them: `%2$d %1$s`. A translation with different ones is left out of the build, with a warning, and the English shows.
   - Text has to fit on a 640x480 screen. Short is better than complete.
   - Entries marked `fuzzy` and empty ones are left out; the English shows.
4. When the program's text changes, `python3 po/po.py update LANG.po` brings the file up to date: translations are kept, new text is added empty, and text that is no longer used moves to the end as `#~` lines. Don't edit `msgid` lines: a changed `msgid` no longer matches the program, and the English shows.
5. Send the `.po` file. A developer adds the language to the list in Settings (`langs[]` in `apps/settings/settings.c`), with its name written in that language.

## For developers

- Every string the user reads goes through `_("...")`. Counted ones use `P_("%d contact", "%d contacts", n)`. A string in a static table is marked with `N_("...")` and looked up with `_(table[i].name)` where it is shown.
- A `/* TRANSLATORS: ... */` comment right before the string (in the same statement) becomes a note in the template.
- Day and month names come from `i18n_weekday()` / `i18n_month()` (`ryui_weekday()` / `ryui_month()` in apps). A narrow date uses `i18n_month_short()` (`ryui_month_short()` in apps). Put dates together with a translated format with numbered arguments: `_("%1$s, %2$d %3$s")`.
- App names come from the `.desktop` files. Ours carry `X-GNOME-Gettext-Domain=yamashell`, so `po.py pot` puts their `Name=` in the template and the shell looks it up in this catalog. Other apps are shown with their own `Name[ru]=` / `Name[pt_BR]=` keys. The shell renames apps when the language changes, but keeps their order until it restarts.
- `po/po.py pot` updates `yamashell.pot` from the sources. Run it after changing text.
- `build.sh` compiles every `LANG.po` into `OUT/locale/LANG/LC_MESSAGES/yamashell.mo`, and megabuild installs them to `/usr/share/locale`.
- `po/po.py pseudo OUT/locale` makes the test language `qps` from the template: accented text in brackets, a third longer. Set `language=qps` in `settings.conf`, or `LANGUAGE_CONF=qps` for `work/tools/ysh-regress.sh`. Plain English left on screen is not translated yet; cut text will be cut in real translations too.
- `YAMASHELL_LOCALEDIR` points at another catalog directory (`preview.py` and the screenshot tools use the build's).
