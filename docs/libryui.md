# libryui.so.1 — draft 1 (2026-12-10)

`libryui.h` next to this file is the proposed public header for Phase 4 of [migration.md](migration.md).
Nothing links against it yet. It is written from `apps/common/ryui.h`, the retained layer that
yamashell's Settings, Clock, Phone, Messages and Camera already run on, so every call in it has a working
implementation behind it on the VideoCore backend. It is meant to be reviewed with JigokuMaster before
Phase 3 extends `lvui`.

## The model in one paragraph

An app builds pages of nodes in a build function and never draws, lays out, scrolls or hit-tests itself.
After anything that can change state (an activation, typed text, a dialog closing, a poll, `ryui_refresh`)
every open page is built again from the app's state. ryui matches the new nodes to the old ones (by kind and
title, then by position under the same parent), so focus, scroll position, a field's cursor and running
animations survive, new nodes fade in, and a button whose role changed cross-fades. Rebuilds only happen at
safe moments (end of an input event, start of a frame), so node pointers stay valid inside callbacks.

That last point is what makes an LVGL backend practical: the matching tells the backend which `lv_obj_t`
each new node corresponds to, so it updates objects in place instead of deleting widgets inside an event
handler (the use-after-free trap in migration.md §3.4).

## Decisions taken in the draft

| Area | Decision |
|---|---|
| Handles | `ryui_node` is opaque; the only struct (`ryui_caps`) carries its size first |
| Versioning | `RYUI_API_VERSION` + `ryui_api_version()`; enums have explicit values, icons are only appended |
| Look | apps name meanings: `ryui_icon`, `ryui_role`, `ryui_size`, `ryui_bar`, `ryui_input`, `ryui_feel` |
| Pixels | only through `ryui_caps` (screen) and `ryui_picture_px` (what size to load pictures at) |
| Keys | the backend maps keycodes to `ryui_action`; apps never see evdev codes |
| Entry | `ryui_run(title, app_id, first_page)` replaces the `app_*` callbacks; hooks for actions and stray text |
| Threads | one ryui thread; `ryui_post` is the only call allowed from others (camera workers) |
| Text | UTF-8, copied, already translated by the app with `_()`/`P_()` (gettext catalogs through the C library); field buffers belong to the app |
| Limits | 4096 nodes per page, 3 dialog buttons, 8 tabs |
| Escape hatch | `ryui_canvas` with a four-call paint API, only where `caps.canvas` |

## Where the draft differs from today's internal `ryui.h`

These are the changes yamashell's own layer needs before it can be built as `libryui.so.1`:

1. **Icon values**: internal values are Material Icons codepoints; public ones are 1…N, and yamashell maps them with a table.
2. **App runtime**: `ryui_run`, `ryui_quit`, `ryui_on_action`, `ryui_on_text`, `ryui_wake`, `ryui_ms` and `ryui_post` replace `app_run`, the weak `app_*` callbacks, `app_quit`, `app_wake` and `app_ms`.
3. **Dialogs**: `ryui_alert`, `ryui_ask` and `ryui_ask_error` wrap today's `modal`, `modal_entry` and `modal_error`.
4. **Feedback**: `ryui_feel` wraps `haptics_play`. Today apps include `haptics.h` directly.
5. **Pictures**: `ryui_forget` is `app_forget`. `ryui_thumb` loses its pixel size arguments, which `ryui_thumb_size` already gives.
6. **Canvas**: the canvases today (camera viewfinder, developer menu) draw with yamashell's `ry_*` widgets. Public canvases get `ryui_paint_*`.
7. **Caps**: `ryui_caps` gains `size`, `animations` (false where springs should snap, like on an E5 framebuffer) and `canvas`.
8. **Not public**: `ryui_draw`, `ryui_step`, `ryui_touch` and `ryui_key` become backend internals.
9. **Translations**: today every system app shares the `yamashell` catalog; the public API adds `ryui_translations` so other apps bring their own.

## How an LVGL backend would map it (for discussion)

| ryui | lvui / LVGL |
|---|---|
| page, `ryui_push`/`ryui_back` | `ui_head` screen, instant switch (no slide when `animations` is false) |
| `ryui_page_action`, Back | left / right softkey via `ui_bar` |
| tabs | `ui_tabs` strip |
| row, section, note, check, switch | `ui_col_t` rows, `ON`/`OFF` badge for switches |
| level | `lv_slider` row, Left/Right steps of 10 |
| wheels | `lv_roller` per wheel |
| bar (`RYUI_CHIPS`) | row of S60 pills |
| dial, display | big `ui.f_big` readout + `lv_arc` |
| bubble, docked field | left/right cards + bottom composer bar |
| pad | numeric bar on QWERTY phones, touch grid when `caps.touch` |
| tools | softkey menu |
| field | `lv_textarea`, mode from `ryui_input` |
| dialogs | `ui_message` / `ui_confirm` |
| file picker | `ui_pick` |
| canvas | `lv_canvas`, or `caps.canvas = false` |

## Open questions for JM

1. **Softkeys**: is "header action = left softkey, Back = right softkey" right for every JM screen, or do pages need a separate softkey menu?
2. **Rebuild cost**: the yamashell backend rebuilds whole pages, matched against the previous build. For LVGL, is in-place update through the matching enough at 10 Hz (stopwatch), or should the API also offer setters such as `ryui_set_text`?
3. **320x240**: which sizes should `RYUI_SMALL`/`RYUI_MEDIUM`/`RYUI_LARGE` map to on the E5? Should `ryui_picture_px` ever be below 24?
4. **Icons**: which of the 69 icons have no `LV_SYMBOL_*`, and does JM want them shipped as PNGs?
5. **Lifecycle**: should `e5-taskd`'s SIGUSR1 suspend be visible to apps (a hook that stops polls), or stay inside the backend?
6. **Packaging**: one `libryui.so.1` per userland at `/usr/lib`, or `/sd/system/lib` on FAT32?
7. **Translations**: the draft reads gettext catalogs through the C library (musl and glibc both have it; yamashell compiles `.po` with `po/po.py`, no gettext tools). Does JM userland set the language the same way, and should third-party apps ship their `.mo` next to the binary (`ryui_translations`) or in `/usr/share/locale`?
