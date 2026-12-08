# Migration Plan: Component Library & `ryui-lib` (`libryui`)

This document defines the step-by-step plan to unify the UI architecture across **yamashell** (VideoCore III/IV phones: Nokia E6, N8, E7, C7, 603/700/701/808) and **JigokuMaster's userland** (non-GPU phones: Nokia E5, E72, 500 etc.) without sacrificing native look, feel, or performance on either platform.

---

## 0. Why bottom-up (and not a thin wrapper first)

An early prototype of `libryui` proved that a single ~18–34 KB ARMv6 `musleabihf` binary can dynamically swap `libryui.so.1` between `yamashell` (GLES 2 via `libvcgl`) and JM userland (LVGL 9.6 on `/dev/fb0`). However, attempting to port `yamashell-clock` onto a barebones list/slider API exposed the real limitation:

- Existing `yamashell` apps (`settings`, `clock`, `messages`, `phone`, `contacts`) draw directly with low-level primitives (`fill`, `text`, `icon`, `picture`) and hand-roll their own hitboxes, springs, wheels, bubbles, and layouts.
- Forcing bespoke apps onto a minimal generic widget set strips away their identity and UX (e.g. rolling time wheels, circular countdown rings, chat bubbles, dialpads).
- Therefore, **the component library must be extracted from real apps first**, proven by rewriting existing `yamashell` apps onto it with zero regressions, mirrored with native S60/LVGL equivalents in JM's userland, and only then frozen as the public `libryui.so.1` ABI.

### Target Order of Work

```text
Phase 1: Build yamashell's shared component library
Phase 2: Rewrite existing yamashell apps on those components
Phase 3: Implement the complete component set in JM's userland
Phase 4: Build & freeze the real libryui (ryui-lib, SONAME libryui.so.1) with all edge cases solved
```

---

## 1. Complete Component Inventory

Every UI element actually used across `yamashell` (`settings`, `clock`, `messages`, `phone`, `contacts`, `camera`) and JM userland (`e5-launcher`, `e5-network`, `e5-keymap`, `e5-recorder`, `e5-tasks`) needs:

### 1.1 Navigation & Layout Containers
| Component | Used in | yamashell realization | JM userland (`lvui`) realization |
|---|---|---|---|
| **Page Stack / Sheet** | `settings`, `clock`, `messages`, `phone` | Spring-animated sliding pane (`slide`, `sub`, `sheet`) | Instant S60 screen switch (no heavy full-screen blit) |
| **Header Bar** | All apps | Large `F_LIGHT` title, back icon, optional top-right action pill/icon | Gradient S60 header (`ui_head`) + status text; actions mapped to bottom softkeys |
| **Tab Bar** | `clock`, `phone`, `settings`, Store | Animated sliding indicator / pill tabs (touch + Left/Right/Tab) | Compact S60 tab strip (`ui.tab_h`) |
| **Scrollable List** | All apps | Thrown spring scroll (`motion.c`), rubber-band ends, D-pad focus follow | LVGL scrollable column (`ui_col_t`), instant snap on D-pad, drag on touch |
| **Grid View** | `settings` (wallpapers, accents), `e5-launcher` | Responsive multi-column card/thumbnail grid | `lvui` grid with configurable `cols` & `grid_icon` |
| **Action Bar / Softkeys** | All apps | Header buttons / floating action button / bottom bar | Native S60 2-softkey bar (`ui_bar`: Left = primary/menu, Right = Back/Exit) |
| **Modal / Dialog** | All apps | Dimmed spring card (`modal.c`): alert, confirm (up to 3 buttons), validation shake | `ui_message`, `ui_confirm`, centered card with softkeys |
| **Popup Menu / Picker** | `settings`, `clock`, `e5-launcher` | Dimmed spring sheet / option list | `ui_menu` popup card |
| **File Picker** | `contacts` (`.vcf`), `e5-launcher` | Directory browser sheet with extension filter | `ui_pick` file/folder browser |

### 1.2 Standard Interactive & Display Components
| Component | Used in | Notes |
|---|---|---|
| **List Row** | All apps | Optional leading icon tile/avatar, title, subtitle, trailing badge/value/chevron |
| **Key-Value Info Row** | `settings/sysinfo`, `e5-launcher` | Compact label + right-aligned value (non-interactive or copyable) |
| **Toggle / Switch Row** | `settings`, `clock`, `e5-network` | Animated spring pill switch (`yamashell`) / `ON`/`OFF` badge (JM) |
| **Slider Row** | `settings` (brightness, volume) | Live value readout, haptics ticks, touch drag + Left/Right stepping |
| **Button** | All apps | Variants: `primary` (accent), `secondary`, `destructive`, `icon-only` |
| **Inline Text Field** | `messages`, `phone`, `contacts`, `clock`, `settings` | Single-line, multiline, numeric/PIN, secret/password; integrates with `keyboard.c` (touch) and hardware keypad |
| **Section Header & Divider** | `settings`, `clock`, Store | Accent/muted heading separating logical groups |
| **Wrapped Text & Empty State** | `messages`, `phone`, `clock`, Store | Multi-line UTF-8 text block; centered icon + hint text when a list is empty |
| **Progress Bar** | Store downloads, `e5-recorder` | Determinate (`0..100%`) and indeterminate/busy state |
| **Image / Thumbnail** | `settings`, Store, `contacts` | Rounded RGB24/RGBA32 image with async/lazy swap support (`app_forget`) |

### 1.3 Specialized Mobile Components (Must Not Be Dumbed Down)
| Component | Used in | yamashell realization | JM userland (`lvui`) realization |
|---|---|---|---|
| **Wheel / Drum Picker** | `clock` (alarm & timer HH:MM:SS) | Cyclic flingable spring wheel (`struct wheel`) + haptics ticks | Native LVGL `lv_roller` (cyclic, D-pad up/down + touch flick) |
| **Chip / Pill Group** | `clock` (Mon–Sun day toggles, timer presets), `settings` (accent color swatches) | Horizontal wrap/row of toggleable pills or color circles | Compact row of selectable S60 pills / swatches |
| **Circular Progress / Big Readout** | `clock` (countdown ring, rolling digits, stopwatch) | Smooth animated ring / large rolling tabular digits | Crisp high-contrast large font (`ui.f_big`) + progress bar / LVGL `lv_arc` |
| **Chat Thread + Composer** | `messages` | Incoming/outgoing aligned bubbles with delivery status + sticky bottom composer (`field` + Send + Contacts button) | S60 conversation bubbles (left/right colored cards) + sticky bottom input/Send bar |
| **Dialpad** | `phone` | Touch `0-9 * #` grid + large number field + Call/Backspace buttons | Compact keypad-first number bar (on E5/E72 physical digits type straight in; touch grid on Nokia 500) |
| **Lap / Tabular List** | `clock` (stopwatch laps) | Compact multi-column monospace rows | Compact 2/3-column LVGL rows |

### 1.4 Explicitly Out of Scope (Escape Hatch)
Apps with direct hardware or pixel-level rendering pipelines do **not** use `ryui` widgets:
- **`yamashell-camera`**: VideoCore hardware viewfinder display element (`/dev/vc-camera`, layer 20) stays native (`app.h`), optionally using `ryui` only for settings popups.
- **Games / Emulators / Terminals** (`SuperTux`, `Hextris`, `X-plore`, `yaft`, `alacritty`, `EKA2L1`): use **SDL2 / SDL 1.2** (`libSDL` dynamic runtime: `wayland` on `yamashell`, `fbcon` + `e5-taskd` on JM) or direct Wayland/fbdev.

---

## 2. Phase-by-Phase Migration Plan

### Phase 1: Shared Component Library inside `yamashell`
**Location:** `linux/yamashell/apps/ui/` (or `apps/components/`) built directly on top of `apps/common/app.h`, `motion.h`, `haptics.h`, `field.h`, `config.h`.

1. **Unify core interaction plumbing** (eliminating copy-paste across all 5 apps):
   - Single hitbox/focus registry (`ui_hit`), unified touch-vs-keys mode tracking, unified gesture recognizer (tap, scroll fling, slider drag, wheel fling, edge-back swipe).
   - Single page-stack & sliding-sheet manager (replacing ad-hoc `slide`, `sub`, `sheet`, `picker`, `editor` springs in every app).
   - Unified semantic icon table (`enum ry_icon`: `RY_ICON_BACK`, `RY_ICON_ADD`, `RY_ICON_DELETE`, `RY_ICON_SEARCH`, `RY_ICON_SETTINGS`, `RY_ICON_PHONE`, `RY_ICON_CHAT`, `RY_ICON_CLOCK`, `RY_ICON_CHECK`, `RY_ICON_PERSON`, `RY_ICON_DOWNLOAD`, etc.) mapped internally to Material Icons codepoints.
2. **Extract every component from Section 1** into clean, self-contained C modules:
   - `ui_page.c` (stack, header, tabs, actions, slide transitions)
   - `ui_list.c` (rows, key-value, sections, empty state, scroll, grid)
   - `ui_controls.c` (toggles, sliders, buttons, chips/pills, progress)
   - `ui_wheel.c` (cyclic flingable wheel picker + rolling readout + arc/ring)
   - `ui_input.c` (inline `field` integration, on-screen keyboard, modal dialogs, popup menu, file picker)
   - `ui_comms.c` (chat bubble thread + composer bar, dialpad)
3. **Host test harness:** verify every component visually using `preview.py` at **both** `640x480` (E6 landscape) and `360x640` (N8/E7/C7 portrait), with both mouse/touch and keyboard navigation.

### Phase 2: Rewrite Existing `yamashell` Apps on the Component Library
Migrate apps one by one from simplest to most complex, verifying on real E6 hardware after each migration:

1. **`contacts`** (172 lines) — list, inline form (`Name`/`Number`), `.vcf` file picker, confirm dialog.
2. **`messages`** (328 lines) — thread list, chat bubble view + composer bar, contact picker sheet, send confirm modal.
3. **`phone`** (509 lines) — 3 tabs (`Recent`, `Contacts`, `Dialpad`), dialpad component, contact editor sheet, USSD modal/output.
4. **`settings`** (967 lines) — nested page stack, icon-tile rows, sliders (brightness/volume), switches, tabs, wallpaper image grid, color accent chips, key-value `sysinfo`, picker sheets, APN/PIN modals.
5. **`clock`** (706 lines) — 3 tabs (`Alarms`, `Timer`, `Stopwatch`), wheel pickers, Mon–Sun day chips, alarm toggles, circular countdown / rolling digits, stopwatch + lap list.
6. **`camera`** (388 lines) — keeps its VideoCore viewfinder surface untouched; only reuses shared menu/popup helpers if helpful.

**Phase 2 Exit Criteria:**
- Zero visual or UX regressions vs `main` on Nokia E6 (60 fps on VideoCore, identical animations, haptics, touch gestures, and keypad shortcuts).
- App codebases shrink significantly because layout, scrolling, hit-testing, and spring plumbing live in one place.

### Phase 3: Bring the Full Component Set to JM's Userland (`lvui`)
**Location:** `e5-rapuyama-linux-userland/src/lvui/` (LVGL 9.6.0).

1. **Extend `lvui.h` (or split into `lvui_*.h`)** to cover every missing component from Section 1 in authentic S60/GMenu2X style, respecting `theme.conf`:
   - `ui_tabs` (tab strip with Left/Right/Tab + touch)
   - `ui_toggle` & `ui_slider` (keyboard Left/Right + touch)
   - `ui_chips` (horizontal day/preset/color pill selectors)
   - `ui_wheel` (wrapping LVGL `lv_roller` with cyclic wrap and D-pad/touch support)
   - `ui_progress` & `ui_readout` (big tabular clock/timer/stopwatch + progress bar / `lv_arc`)
   - `ui_chat` (left/right colored bubbles + bottom composer bar)
   - `ui_dialpad` (compact numeric bar for QWERTY phones; optional touch grid when `has_touch == 1`)
   - `ui_grid` (generalized from `e5-launcher` so apps like Store/Settings can reuse it)
2. **Hardware/Input readiness in `lvapp.h` & `lvkeys.h`:**
   - Auto-detect touchscreen (`EV_ABS`) alongside keypad (`EV_KEY`) for **Nokia 500** (`no-gpu`, touch-only, 360×640) and E6 testing.
   - Support high evdev keycodes (`KEY_OK`, `KEY_MESSENGER`, `KEY_HANGUP_PHONE`, etc.) cleanly via a device keymap table rather than hardcoding E5-only codes `< 256`.
   - Remove remaining `320x240` layout assumptions so `lvui` adapts cleanly to `320x240` (E5/E72), `360x640` (Nokia 500), and `640x480` (E6).
3. **Standardize ABI & launcher integration:**
   - Support `TARGET=rapuyama` (`armv6-alpine-linux-musleabihf`, hard-float VFP — matching `yamashell` and Alpine rootfs).
   - Add freedesktop `.desktop` support in `e5-launcher` alongside `.lnk`.

### Phase 4: Real `ryui-lib` (`libryui.so.1`)
Once Phases 1–3 are battle-tested, expose the unified dynamic C ABI:

1. **Single canonical header (`ryui.h`)** containing the full validated component set (navigation, lists, grids, controls, wheels, chips, chat, dialpad, readouts, modals, timers, semantic icons, capability queries).
2. **Two drop-in implementations of `libryui.so.1`** (`-Wl,-soname,libryui.so.1`):
   - `yamashell` ships `/usr/lib/libryui.so.1` backed by Phase 1's GLES 2 `libvcgl` component library.
   - JM userland ships `/usr/lib/libryui.so.1` (or `/sd/system/lib/libryui.so.1`) backed by Phase 3's LVGL `lvui` component library.
3. **App migration & Wunderland Store integration:**
   - Port `yamashell` apps (`settings`, `clock`, `messages`, `phone`, `contacts`) and JM utilities (`e5-network`, `e5-keymap`) to link against `libryui.so.1` directly where appropriate.
   - Build the native **Wunderland Store** client on `libryui.so.1` — one binary runs natively across every RapuYama phone (E5, E72, 500, E6, N8, E7, C7, 603/700/701/808).

---

## 3. Edge Cases, Traps & Platform Quirks ("Gotchas" to Solve Upfront)

Every issue below was either already encountered in testing or is a known structural divergence between the device tiers. `ryui-lib` must address all of them by design:

### 3.1 ABI & Dynamic Linking
- **Hard-float vs Softfp mismatch:** `yamashell` / Alpine uses `armv6-alpine-linux-musleabihf` (`-march=armv6kz -mfloat-abi=hard -mfpu=vfp`), whereas JM's original `TARGET=e5` uses `arm-linux-gnueabi` (`softfp`, static). All ARM1176JZF-S phones (E5, E72, 500, E6, N8, E7, C7+) have VFPv2. `libryui` apps **must** standardize on `armv6-alpine-linux-musleabihf`.
- **Static vs Dynamic:** Apps using `libryui` **must** link dynamically (`NEEDED: libryui.so.1, libc.musl-armhf.so.1`) so the host shell supplies the right backend at runtime. Keep `e5-taskd` itself static for crash resilience.
- **No transitive GPU deps in apps:** Apps must never need `-lvcgl`, `-lwayland-client`, or `-llvgl` in their `NEEDED` list; use `-Wl,-rpath-link` only at link time when building against `yamashell`'s `libryui.so`.
- **ABI stability:** All handles (`ry_page *`, `ry_item *`, etc.) are opaque pointers; never pass C structs by value across the `.so` boundary without a size/version header; check `ry_api_version()` / `RYUI_API_VERSION`.

### 3.2 Display Geometry, Color Depth & Bandwidth
- **Three completely different screen classes:**
  - `320x240` landscape, low DPI (E5, E72 — 40×30 chars, tiny vertical space!)
  - `640x480` landscape, higher DPI (E6 — scaled `1.25x`)
  - `360x640` portrait (N8, E7, C7, Nokia 500)
- **Layout rule:** Apps must NEVER hardcode pixel coordinates or assume landscape/portrait. Components compute sizing from shell scale/metrics; apps can query `ry_caps()` (`width`, `height`, `is_portrait`, `has_touch`, `has_kbd`, `has_gpu`).
- **Bandwidth & animation budget:**
  - E6 ViSSI bus is ~7 MB/s for CPU writes → `yamashell` runs GLES 2 on VideoCore (60+ fps, full springs & transitions).
  - E5/E72 DISPC/RFBI uses 16 bpp RGB565 (`e5_display.rgb565=1`, 10 ms `fbdefio`) → JM backend must avoid full-screen animations/springs and rely on LVGL partial dirty-rect redraws.
- **Framebuffer format differences:** E6 `/dev/fb0` is 32 bpp (`XRGB8888`), E5/E72 can be 16 bpp (`RGB565`) or 32 bpp. Backends must query `FBIOGET_VSCREENINFO` at runtime.

### 3.3 Input Models & Hardware Keycode Chaos
- **Three input classes:**
  - Keypad-only (E5, E72): every single widget, tab, slider, wheel, chip, dialog, and softkey **must** be 100% reachable and operable via D-pad + Enter + softkeys without ever needing touch!
  - Touch-only (N8, C7, Nokia 500): every action (including softkeys, back navigation, menus, tabs, text entry via on-screen keyboard) **must** work via touch alone!
  - Hybrid QWERTY + Touch (E6, E7): touch hides keyboard focus ring; pressing D-pad brings focus ring back and scrolls focused widget into view.
- **Evdev keycode traps:**
  - On E6: D-pad center is `KEY_OK` (`352`), Messages is `KEY_MESSENGER` (`430`), End is `KEY_HANGUP_PHONE` (`446`), Home is `KEY_HOMEPAGE` (`172`). Naive code filtering `code < 256` silently drops them!
  - On E5: Left softkey is `KEY_LEFTMETA` (`125`), Right softkey is `KEY_ESC` (`1`), Menu/taskd trigger is `KEY_LEFTALT` (`56`).
  - **Rule:** Keycode normalization lives strictly inside the shell backend (`libryui`), never inside apps. Apps only receive semantic actions (Back, Primary Action, Activate, Tab Next/Prev, Text UTF-8).
- **Text input & keyboard layouts:**
  - `yamashell` uses Wayland `wl_keyboard` + `libxkbcommon` (plus `keyboard.c` on-screen touch keyboard and numeric/Fn-digit mode for PIN/phone fields).
  - JM uses kernel console keymaps (`KDGKBENT` via `lvkeys.h`) with Shift/Sym/Fn sticky layers.
  - `ryui` text inputs must expose an input-type hint (`RY_INPUT_TEXT`, `RY_INPUT_NUMBER`, `RY_INPUT_PHONE`, `RY_INPUT_PASSWORD`, `RY_INPUT_MULTILINE`) so `yamashell` switches on-screen/Fn numeric mode automatically and JM configures `lv_textarea` appropriately.

### 3.4 Lifecycle, Multitasking & Reentrancy
- **`e5-taskd` cooperative suspend (`SIGUSR1`):**
  - On JM userland, `e5-taskd` freezes the front app with `SIGUSR1` (app calls `raise(SIGSTOP)` between frames, then drains stale `evdev` events and invalidates the full screen on `SIGCONT`).
  - `libryui-jm` must handle `SIGUSR1` transparently so every `ryui` app multitasks cleanly with `e5-taskd`.
- **Wayland focus & async launch:**
  - On `yamashell`, apps must never block the main loop (e.g. `waitpid` on a spawned child app) or `xdg_wm_base.ping` stops being answered; child launches must be detached.
  - `yamashell` removes `XDG_TOPLEVEL_STATE_ACTIVATED` when the shade/lock/call overlay covers the app — `libryui-yamashell` pauses caret blinking and unnecessary redraws while inactive.
- **LVGL event-handler reentrancy (crash trap!):**
  - Rebuilding a page or deleting widgets synchronously inside an LVGL `LV_EVENT_KEY` / `LV_EVENT_CLICKED` callback causes use-after-free crashes.
  - `libryui-jm` **must** defer structural rebuilds (`ry_page_push`, `ry_page_pop`, `ry_page_clear`) via `ui_later()` / `lv_async_call()`, while keeping in-place updates (`ry_item_set_text`, `ry_item_set_value`) lightweight without full screen teardown (critical for 10 Hz stopwatch ticks!).

### 3.5 Assets, Icons, Theme & Packaging
- **Icons across shells:** `yamashell` uses Material Icons TTF + SVG (`nanosvg`) + PNG; JM uses LVGL built-in `LV_SYMBOL_*` + PNG. `ryui.h` must define a **semantic icon enum** (`ry_icon`) mapped natively by each backend, plus raw RGB/RGBA buffers for custom app icons/thumbnails.
- **Theming:** Apps must **never** hardcode raw hex colors for backgrounds/text/selection. Use semantic roles (`primary`, `muted`, `accent`, `danger`, `success`) so `yamashell` applies its accent (`settings.conf`) and JM applies the user's `theme.conf`.
- **FAT32 vs btrfs/ext4 (Wunderland Store):**
  - JM's SD card setup lives on **FAT32** (no symlinks, no POSIX executable bits without mount options).
  - Universal packages (`.rypkg` AppDir) must avoid symlinks inside the package, ship a standard `.desktop` + PNG icon, and let each platform's installer place the entry in `/opt/apps` (Alpine/btrfs) or `/sd/apps` (JM/FAT32).
- **Keep `ryui` focused on UI:** Modem (`modem.c`), alarms storage (`alarms.c`), contacts (`contacts.c`), battery/brightness (`level.c`), and Wi-Fi stay in separate non-UI libraries/services so `libryui` never pulls hardware/modem dependencies into ordinary third-party apps.

---

## 4. Status and Next Steps (2026-12-10)

- **Phases 1 and 2 are done**, in a different shape than first planned: an immediate-mode widget layer (`apps/common/widgets.{h,c}`, `ry_` prefix) shared by the shell and the apps, and on top of it a retained layer (`apps/common/ryui.{h,c}`, plus `picker.c`). Settings, Clock, Phone, Messages and Camera are built entirely on ryui. Visual regressions are checked with `work/tools/ysh-regress.sh` at `640x480` and `360x640`, and on the Nokia E6.
- **`contacts`** was not ported. It had been out of the build since 2026-11-02, and Phone already edits contacts. Its one unique feature, vCard import, moved into Phone's Contacts tab on top of the new reusable file picker (`ryui_pick_file`). The old `apps/contacts/contacts.c` can be deleted.
- **Camera** stayed out of the widget set as planned. Its viewfinder is a ryui canvas, and its controls are a ryui toolbar with spare tools behind a "more" button.
- **Phase 4 draft 1:** [libryui.h](libryui.h) and [libryui.md](libryui.md), with the differences from today's `ryui.h` and the questions for JM.

Next:
1. Review draft 1 with **JigokuMaster** and settle the open questions in libryui.md.
2. Phase 3: extend `lvui` against the agreed header.
3. Close the gaps between `ryui.h` and `libryui.h` listed in libryui.md, then build `libryui.so.1` from yamashell's side.
