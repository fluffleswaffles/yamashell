// SPDX-License-Identifier: LGPL-2.1-or-later
#ifndef LIBRYUI_H
#define LIBRYUI_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#pragma GCC visibility push(default)

#define RYUI_API_VERSION 1
int ryui_api_version(void);

typedef struct ryui_node ryui_node;
typedef void (*ryui_fn)(ryui_node *n,void *data);

/* the app */
/* shows first (a page built with ryui_page) and returns when the app quits: 0, or 1 when it could not run. once per process.
 * more pages over the first one: ryui_push from a ryui_post before the call */
int ryui_run(const char *title,const char *app_id,ryui_node *first);
void ryui_quit(void);
/* what the keys mean: a backend turns its keycodes (E6 KEY_OK 352, E5 softkeys, ...) into these */
enum ryui_action{
	RYUI_ACT_NONE=0,RYUI_ACT_UP=1,RYUI_ACT_DOWN=2,RYUI_ACT_LEFT=3,RYUI_ACT_RIGHT=4,RYUI_ACT_ACTIVATE=5,RYUI_ACT_BACK=6,
	RYUI_ACT_NEXT=7,RYUI_ACT_PAGE_UP=8,RYUI_ACT_PAGE_DOWN=9,RYUI_ACT_ERASE=10,RYUI_ACT_SPACE=11,RYUI_ACT_MENU=12,
	RYUI_ACT_CALL=13,RYUI_ACT_HANGUP=14,RYUI_ACT_CAMERA=15,RYUI_ACT_ZOOM_IN=16,RYUI_ACT_ZOOM_OUT=17,
};
/* seen before ryui: true keeps it from ryui (the phone's call key, the camera's zoom) */
void ryui_on_action(bool (*fn)(int action));
/* as if the action's key was pressed, ryui_on_action not asked */
void ryui_act(int action);
/* typed text nothing on the page took: digits that open the dial pad */
void ryui_on_text(bool (*fn)(const char *utf8));
/* the next frame's step in ms at the latest, also when nothing moves: a clock's next second */
void ryui_wake(uint32_t ms);
uint32_t ryui_ms(void);
/* the app's work behind every page: before each frame, and at least once a second while nothing moves. true asks for another frame */
void ryui_on_step(bool (*fn)(float dt));
/* AWAY: another app has the screen, soon this one may be frozen: let go of the camera and the like. BEHIND: the system's own
 * screens (the shade, the lock screen, a call) are over the app */
enum ryui_presence{RYUI_AWAY=0,RYUI_BEHIND=1,RYUI_FRONT=2};
int ryui_presence(void);
/* the app changed the system's settings (theme, font, language, vibration): the library reads them again */
void ryui_settings_changed(void);
/* from any thread, also before ryui_run: fn runs once on the ryui thread, in order. ryui_refresh in it shows what it changed */
void ryui_post(void (*fn)(void *data),void *data);

/* translation: gettext catalogs (.mo) read by the C library, the English text is the key and shows when a catalog
 * or an entry is missing. Every string the user reads goes through _(), counted ones through P_(); N_() marks a string
 * in a static table that _() looks up where it is shown. The language is the system's (the backend knows where it is set) */
/* the app's own catalogs: dir/LANG/LC_MESSAGES/domain.mo, dir NULL the backend's locale directory. Call it before the first
 * _(), usually the title given to ryui_run; without the call the domain is the app id, from ryui_run on */
void ryui_translations(const char *domain,const char *dir);
const char *ryui_tr(const char *text) __attribute__((format_arg(1)));
/* one or many by n, as the language counts: P_("%d contact","%d contacts",n) */
const char *ryui_tr_n(const char *one,const char *many,unsigned long n) __attribute__((format_arg(1),format_arg(2)));
/* 0 Sunday, 0 January as in struct tm; the month as it reads after the day in a date */
const char *ryui_weekday(int wday,bool short_name);
const char *ryui_month(int mon);
const char *ryui_month_short(int mon);
#ifndef _
#define _(s) ryui_tr(s)
#define N_(s) (s)
#define P_(one,many,n) ryui_tr_n(one,many,n)
#endif

/* the device */
/* width and height in the units pages are laid out in, scale pixels each */
struct ryui_caps{size_t size;int width,height;float scale;bool portrait,touch,keys,animations,canvas;};
/* caps->size set by the caller, fields past it are left alone. the screen is known once the first page has shown;
 * every page is built again when it changes */
void ryui_caps(struct ryui_caps *caps);
enum ryui_size{RYUI_MEDIUM=0,RYUI_SMALL=1,RYUI_LARGE=2};
/* the side in pixels to load a picture at: a row's icon (RYUI_MEDIUM) or a hero's */
int ryui_picture_px(int size);
/* before the app frees pixels it gave ryui */
void ryui_forget(const void *pixels);

/* meanings, mapped by each backend (Material Icons on yamashell, LV_SYMBOL_* and PNGs on LVGL) */
enum ryui_icon{
	RYUI_I_NONE=0,RYUI_I_ADD,RYUI_I_ALARM,RYUI_I_APPS,RYUI_I_BACKSPACE,RYUI_I_BATTERY,RYUI_I_BATTERY_CHARGING,RYUI_I_BLUETOOTH,
	RYUI_I_BRIGHTNESS,RYUI_I_CALL,RYUI_I_CALL_END,RYUI_I_CAMERA,RYUI_I_CHAT,RYUI_I_CHECK,RYUI_I_CLOSE,RYUI_I_CODE,RYUI_I_COMPOSE,
	RYUI_I_CONTACTS,RYUI_I_DELETE,RYUI_I_DEVELOPER,RYUI_I_DIALPAD,RYUI_I_DISK,RYUI_I_DONE,RYUI_I_DOWN,RYUI_I_ERROR,RYUI_I_FILE,
	RYUI_I_FLASH,RYUI_I_FLASH_OFF,RYUI_I_FOLDER,RYUI_I_GRAPHICS,RYUI_I_HISTORY,RYUI_I_INFO,RYUI_I_KEYBOARD,RYUI_I_LANGUAGE,RYUI_I_LAP,
	RYUI_I_LOCK,RYUI_I_MEMORY,RYUI_I_MORE,RYUI_I_NIGHT,RYUI_I_NOTIFICATIONS,RYUI_I_OPEN,RYUI_I_PALETTE,RYUI_I_PARENT,RYUI_I_PAUSE,
	RYUI_I_PENDING,RYUI_I_PERSON,RYUI_I_PERSON_ADD,RYUI_I_PLAY,RYUI_I_PROCESSOR,RYUI_I_RECORD,RYUI_I_RESET,RYUI_I_RINGTONE,
	RYUI_I_SAVE,RYUI_I_SECURITY,RYUI_I_SEND,RYUI_I_SIM,RYUI_I_STOP,RYUI_I_STOPWATCH,RYUI_I_STORAGE,RYUI_I_SWAP,RYUI_I_SWITCH_CAMERA,
	RYUI_I_SYSTEM,RYUI_I_TIMER,RYUI_I_TORCH,RYUI_I_UP,RYUI_I_VIBRATION,RYUI_I_VIDEO,RYUI_I_VOLUME,RYUI_I_WALLPAPER,RYUI_I_WIFI,
	RYUI_I_FONT,RYUI_I_ROTATION,RYUI_I_PROXIMITY,RYUI_I_LIGHT,RYUI_I_COMPASS,RYUI_I_ZOOM,
	/* new icons are only ever appended; an unknown one draws as nothing */
};
/* what a button or a tint means: the backend picks the colours (yamashell's accent, JM's theme.conf) */
enum ryui_role{RYUI_NORMAL=0,RYUI_PRIMARY=1,RYUI_DANGER=2,RYUI_GOOD=3,RYUI_PLAIN=4};
/* a haptic or a sound where the device has them, nothing where it has not */
enum ryui_feel{RYUI_FEEL_TICK=0,RYUI_FEEL_CLICK=1,RYUI_FEEL_ON=2,RYUI_FEEL_OFF=3,RYUI_FEEL_CONFIRM=4,RYUI_FEEL_REJECT=5,RYUI_FEEL_NOTE=6};
void ryui_feel(int kind);

/* pages */
/* a header with Back and the title; big: a top level page's large title; NULL: no header (E5: Back is the right softkey) */
ryui_node *ryui_page(const char *title,bool big);
void ryui_page_build(ryui_node *page,ryui_fn build,void *data);
void ryui_page_closed(ryui_node *page,ryui_fn closed,void *data);
/* built again every ms while in front, for state outside the app */
void ryui_page_poll(ryui_node *page,uint32_t ms);
/* the page's own work every frame while it is in front; true while it animates */
void ryui_page_step(ryui_node *page,bool (*step)(float dt));
/* black, no header, no scrolling: a viewfinder */
void ryui_page_bare(ryui_node *page);
/* at the header's right (E5: the left softkey), a round one without a label */
ryui_node *ryui_page_action(ryui_node *page,int icon,const char *label,int role);
void ryui_push(ryui_node *page);
/* the front page closes; the app quits from the first one */
void ryui_back(void);
ryui_node *ryui_top(void);
void ryui_refresh(void);

/* tabs: panes side by side; a page with tabs gets its nodes in the panes */
ryui_node *ryui_tab(ryui_node *page,int icon,const char *name);
int ryui_tab_index(ryui_node *page);
void ryui_tab_show(ryui_node *page,int i);

/* a view (a page or a pane): the nodes before ryui_scroll_here stay at the top, the ones after ryui_dock at the bottom */
void ryui_scroll_here(ryui_node *view);
void ryui_dock(ryui_node *view);
void ryui_scroll_to(ryui_node *view,float y);
/* a conversation: nodes at the bottom, following new ones */
void ryui_follow(ryui_node *view);
/* takes the height left in its view, shared with the other stretched nodes */
void ryui_stretch(ryui_node *n);
/* focused when the page opens, and typing goes to it while nothing else takes the text */
void ryui_autofocus(ryui_node *n);
/* what Activate does while nothing, or a wheel, has the focus */
void ryui_default(ryui_node *n);
/* NULL drops the focus */
void ryui_focus(ryui_node *n);
ryui_node *ryui_parent(ryui_node *n);
/* a tap or Activate; a level and a wheel as they move, a pad per key, a field when its text is done (OK, or the focus leaves) */
void ryui_on(ryui_node *n,ryui_fn fn,void *data);
/* a button that cannot be pressed, a field that keeps its look but takes no typing (it goes to ryui_on_text) */
void ryui_disable(ryui_node *n);
void ryui_dim(ryui_node *n);
/* the sub line wraps instead of being cut */
void ryui_wrap(ryui_node *n);
/* on screen since the last frame: what is worth loading */
bool ryui_visible(ryui_node *n);

/* lists */
ryui_node *ryui_row(ryui_node *view,const char *title,const char *sub);
void ryui_icon(ryui_node *n,int icon);
/* ryui_picture_px(RYUI_MEDIUM) square, premultiplied RGBA */
void ryui_bitmap(ryui_node *n,const unsigned char *rgba);
void ryui_swatch(ryui_node *n,uint32_t top_rgb,uint32_t bottom_rgb);
void ryui_check(ryui_node *n,bool on);
/* a check only while on: a pick among many */
void ryui_mark(ryui_node *n,bool on);
void ryui_chevron(ryui_node *n);
/* a switch with its own action (also Space); the row fades while it is off */
void ryui_switch(ryui_node *n,bool on,ryui_fn fn,void *data);
/* the title as a time: big light numerals */
void ryui_time(ryui_node *n);
/* the role of a row's sub line, of a cells row, of a label */
void ryui_tint(ryui_node *n,int role);
/* a 0..1 meter along the row's bottom */
void ryui_meter(ryui_node *n,float f);
ryui_node *ryui_section(ryui_node *view,const char *label);
/* a section's text at the right */
void ryui_aside(ryui_node *n,const char *text);
ryui_node *ryui_note(ryui_node *view,const char *text);
/* one centred line */
ryui_node *ryui_hint(ryui_node *view,const char *text);
/* text on its own, wrapped: body size, ryui_size for smaller or larger, ryui_tint for its colour */
ryui_node *ryui_label(ryui_node *view,const char *text);
/* a label's lines centred */
void ryui_center(ryui_node *n);
/* a gap between groups */
ryui_node *ryui_space(ryui_node *view);
ryui_node *ryui_empty(ryui_node *view,int icon,const char *label);
/* a picture (ryui_picture_px(size) square premultiplied RGBA, or the icon without one) with a title and two lines */
ryui_node *ryui_hero(ryui_node *view,int size,const unsigned char *rgba,int icon,const char *title,const char *line1,const char *line2);
/* cols across, w:h like the screen; pw x ph RGB pixels, loaded at ryui_thumb_size */
ryui_node *ryui_grid(ryui_node *view,int cols);
ryui_node *ryui_thumb(ryui_node *grid,const unsigned char *rgb,int pw,int ph,bool failed,bool picked);
void ryui_thumb_size(ryui_node *grid,int *pw,int *ph);
/* square pictures from edge to edge, close together; before ryui_thumb_size */
void ryui_grid_full(ryui_node *grid);
/* in a corner of the picture: a video's length */
void ryui_thumb_label(ryui_node *thumb,int icon,const char *text);
/* three columns: a lap */
ryui_node *ryui_cells(ryui_node *view,const char *left,const char *mid,const char *right);
/* a chat bubble, outgoing at the right */
ryui_node *ryui_bubble(ryui_node *view,const char *text,const char *status,int icon,bool outgoing);

/* values */
/* 0..100, -1 not available */
ryui_node *ryui_level(ryui_node *view,int icon,const char *title,int v);
/* a level's or a wheel's value */
int ryui_value(ryui_node *n);
/* what the value became: a level that clamps it */
void ryui_level_set(ryui_node *n,int v);
/* wheels side by side with sep between them; RYUI_SHIFT: typed digits shift in from the right across all of them
 * like a keypad, else each takes two and the focus moves on; RYUI_ARROWS: up and down buttons at both ends */
enum{RYUI_SHIFT=1,RYUI_ARROWS=2};
ryui_node *ryui_wheels(ryui_node *view,const char *sep,unsigned flags);
/* n values, v the app's: a different v turns the wheel there */
ryui_node *ryui_wheel(ryui_node *wheels,int n,int v,const char *unit);
/* a ring, f 0..1 lit, with digits and a caption: a countdown */
ryui_node *ryui_dial(ryui_node *view,float f,const char *text,const char *caption);
/* big light numerals: a stopwatch */
ryui_node *ryui_display(ryui_node *view,const char *text);

/* buttons */
/* a bar's buttons: share the width, as wide as their labels in the middle, small toggles and presets,
 * one big action (compact ones beside it) */
enum ryui_bar{RYUI_FILL=0,RYUI_CENTER=1,RYUI_CHIPS=2,RYUI_MAIN=3};
ryui_node *ryui_buttons(ryui_node *view);
void ryui_bar(ryui_node *bar,int kind);
/* in a bar or beside a field: no label is an icon button */
ryui_node *ryui_button(ryui_node *parent,int icon,const char *label,int role);
/* as wide as its label, not sharing the bar */
void ryui_compact(ryui_node *n);
/* the label used when the button is too narrow for its own */
void ryui_alt(ryui_node *n,const char *label);
/* keys one character each, alts[i] typed by a long press; ryui_typed() what the last press typed */
ryui_node *ryui_pad(ryui_node *view,const char *keys,const char *const *alts);
const char *ryui_typed(ryui_node *pad);
/* a page's round tools along its edge; spare ones go behind a more button when crowded */
ryui_node *ryui_tools(ryui_node *page);
ryui_node *ryui_tool(ryui_node *tools,int icon,const char *label,bool lit);
void ryui_spare(ryui_node *tool);
/* over the page's bottom instead of beside it, the page gets the whole screen; returns the height they cover, 0 where tools are a menu */
float ryui_tools_over(ryui_node *tools);
/* the big one: takes a photo, or a video (on: it is recording); busy turns */
void ryui_shutter(ryui_node *tool,bool video,bool on,bool busy);

/* text */
/* RYUI_PASSWORD and RYUI_PIN (digits) are masked */
enum ryui_input{RYUI_TEXT=0,RYUI_NUMBER=1,RYUI_PHONE=2,RYUI_PASSWORD=3,RYUI_MULTILINE=4,RYUI_PIN=5};
/* value is the app's buffer, edited in place; it outlives the page */
ryui_node *ryui_field(ryui_node *view,const char *label,char *value,unsigned capacity,const char *placeholder,bool (*accept)(const char *utf8));
void ryui_input(ryui_node *field,int kind);
void ryui_size(ryui_node *n,int size);
/* OK sends instead of moving on */
void ryui_submit(ryui_node *field,ryui_fn fn,void *data);
/* the character before the cursor */
void ryui_erase(ryui_node *field);
/* types into the front page; false when nothing took it */
bool ryui_text(const char *utf8);

/* dialogs over the front page: done gets the button, -1 when dismissed. no buttons: one OK */
#define RYUI_BUTTONS 3
void ryui_alert(const char *title,const char *body,const char *const *buttons,int n,void (*done)(int button));
/* a line of text, at most max characters: done returns true to keep the dialog up for another step (a PIN asked twice) */
void ryui_ask(const char *title,const char *body,const char *const *buttons,int n,int kind,int max,bool (*done)(int button,const char *text));
/* under the entry: the text cleared and shaken */
void ryui_ask_error(const char *error);
void ryui_pick_file(const char *title,const char *dir,const char *const *exts,int nexts,void (*picked)(const char *path));

/* the escape hatch, where caps.canvas: the app paints a node itself, in the units of ryui_caps. h<0 stretches from -h up.
 * touch gets the fingers on it (RYUI_DOWN ...) and returns false to let go */
ryui_node *ryui_canvas(ryui_node *view,float h,void (*paint)(float x,float y,float w,float h));
void ryui_canvas_touch(ryui_node *n,bool (*touch)(int state,double x,double y));
enum{RYUI_DOWN=0,RYUI_MOVE=1,RYUI_UP=2,RYUI_CANCEL=3};
/* where an area of a canvas is on the screen, px = x, y, width, height in pixels, for a picture the hardware puts over it
 * (a camera's preview). false while it has to hide: the app is not in front, or a dialog or the tools' card is over the page */
bool ryui_overlay(float x,float y,float w,float h,int px[4]);
/* on: the screen neither dims nor turns off by itself while the app is in front (a video that plays),
 * where the shell can do that */
void ryui_awake(bool on);
/* inside a paint function: x left (align 0), centre (1) or right (2) of the text and y its baseline, w>0 cuts it to fit;
 * text and icon sizes are RYUI_SMALL, RYUI_MEDIUM, RYUI_LARGE; pictures are pw x ph premultiplied RGBA pixels */
void ryui_paint_fill(float x,float y,float w,float h,float radius,uint32_t rgb,float alpha);
/* darkens what is under it, from top to bottom (0..1): for text on a picture */
void ryui_paint_shade(float x,float y,float w,float h,float top,float bottom);
void ryui_paint_text(float x,float y,float w,const char *text,int size,int align,uint32_t rgb,float alpha);
/* w wide at most, on as many lines as it takes; returns the height */
float ryui_paint_wrapped(float x,float y,float w,const char *text,int size,int align,uint32_t rgb,float alpha);
void ryui_paint_icon(float cx,float cy,int icon,int size,uint32_t rgb,float alpha);
void ryui_paint_picture(float x,float y,int pw,int ph,const unsigned char *rgba,float alpha);
/* an opaque picture stretched over w x h, for photos and video: pw x ph RGB565 pixels, pw even. The backend keeps what it made
 * of them until ryui_forget and looks at them again only when serial is another number */
void ryui_paint_image(float x,float y,float w,float h,int pw,int ph,const uint16_t *rgb,uint32_t serial);
/* the backend's own look inside a canvas. a role's colour: RYUI_NORMAL text, RYUI_PLAIN quiet text */
uint32_t ryui_color(int role);
/* a card with an icon, a title and maybe a big value; rgb its background, 0 the usual */
void ryui_paint_panel(float x,float y,float w,float h,int icon,const char *title,const char *value,uint32_t rgb);
/* f 0..1 full, a tick at mark or none below 0 */
void ryui_paint_meter(float x,float y,float w,float f,float mark);
/* turns by itself while the canvas is painted */
void ryui_paint_spinner(float cx,float cy,float radius,float alpha);
#pragma GCC visibility pop
#ifdef __cplusplus
}
#endif
#endif
