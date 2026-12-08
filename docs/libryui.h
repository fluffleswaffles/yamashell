// SPDX-License-Identifier: LGPL-2.1-or-later
/* libryui.so.1 — DRAFT 1 (2026-12-10), for review with JigokuMaster before anything links against it.
 * one app binary, two backends: yamashell's (GLES on the VideoCore, apps/common/ryui.c) and JM userland's (LVGL).
 *
 * the model, proven on yamashell's settings, clock, phone, messages and camera:
 * an app builds pages of nodes in a build function. ryui lays them out, draws them, scrolls them, walks the focus
 * with the keys and routes touches. after an activation, a typed character, a dialog closing, a poll or
 * ryui_refresh every open page is built again from the app's state; ryui matches the new nodes to the old ones,
 * so focus, scroll, a field's cursor and animations carry over, and a backend can update its widgets in place.
 *
 * rules of the ABI:
 * - everything is opaque or an int enum with explicit values; structs cross only with their size first
 * - apps name meanings (icons, roles, sizes, bar and input kinds, actions), never pixels, colours or keycodes;
 *   pixels only reach an app through ryui_caps and ryui_picture_px
 * - strings are UTF-8, copied by ryui, already translated by the app (with _(), see below)
 * - one thread: every call on the thread that called ryui_run, except ryui_post
 * - a node pointer is valid until the build after the callback that got it returns; never free nodes
 * - at most 4096 nodes on a page
 * - ryui_api_version() >= RYUI_API_VERSION at run time, or the app refuses to start */
#ifndef LIBRYUI_H
#define LIBRYUI_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RYUI_API_VERSION 1
int ryui_api_version(void);

typedef struct ryui_node ryui_node;
typedef void (*ryui_fn)(ryui_node *n,void *data);

/* the app */
/* shows first (a page built with ryui_page) and returns when the app quits: 0, or why it could not run */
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
/* typed text nothing on the page took: digits that open the dial pad */
void ryui_on_text(bool (*fn)(const char *utf8));
/* the next frame's step in ms at the latest, also when nothing moves: a clock's next second */
void ryui_wake(uint32_t ms);
uint32_t ryui_ms(void);
/* from any thread: fn runs on the ryui thread before the next frame */
void ryui_post(void (*fn)(void *data),void *data);

/* translation: gettext catalogs (.mo) read by the C library, the English text is the key and shows when a catalog
 * or an entry is missing. Every string the user reads goes through _(), counted ones through P_(); N_() marks a string
 * in a static table that _() looks up where it is shown. The language is the system's (the backend knows where it is set) */
/* the app's own catalogs: dir/LANG/LC_MESSAGES/domain.mo. Without the call the domain is ryui_run's app id and dir the
 * backend's locale directory */
void ryui_translations(const char *domain,const char *dir);
const char *ryui_tr(const char *text) __attribute__((format_arg(1)));
/* one or many by n, as the language counts: P_("%d contact","%d contacts",n) */
const char *ryui_tr_n(const char *one,const char *many,unsigned long n) __attribute__((format_arg(1),format_arg(2)));
/* 0 Sunday, 0 January as in struct tm; the month as it reads after the day in a date */
const char *ryui_weekday(int wday,bool short_name);
const char *ryui_month(int mon);
#ifndef _
#define _(s) ryui_tr(s)
#define N_(s) (s)
#define P_(one,many,n) ryui_tr_n(one,many,n)
#endif

/* the device */
struct ryui_caps{size_t size;int width,height;bool portrait,touch,keys,animations,canvas;};
/* caps->size set by the caller, fields past it are left alone */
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
void ryui_stretch(ryui_node *n);
void ryui_autofocus(ryui_node *n);
/* what Activate does while nothing, or a wheel, has the focus */
void ryui_default(ryui_node *n);
void ryui_focus(ryui_node *n);
ryui_node *ryui_parent(ryui_node *n);
void ryui_on(ryui_node *n,ryui_fn fn,void *data);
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
void ryui_mark(ryui_node *n,bool on);
void ryui_chevron(ryui_node *n);
void ryui_switch(ryui_node *n,bool on,ryui_fn fn,void *data);
void ryui_time(ryui_node *n);
void ryui_tint(ryui_node *n,int role);
void ryui_meter(ryui_node *n,float f);
ryui_node *ryui_section(ryui_node *view,const char *label);
void ryui_aside(ryui_node *n,const char *text);
ryui_node *ryui_note(ryui_node *view,const char *text);
ryui_node *ryui_hint(ryui_node *view,const char *text);
/* text on its own, wrapped: body size, ryui_size for smaller or larger, ryui_tint for its colour */
ryui_node *ryui_label(ryui_node *view,const char *text);
void ryui_center(ryui_node *n);
ryui_node *ryui_space(ryui_node *view);
ryui_node *ryui_empty(ryui_node *view,int icon,const char *label);
ryui_node *ryui_hero(ryui_node *view,int size,const unsigned char *rgba,int icon,const char *title,const char *line1,const char *line2);
/* cols across, w:h like the screen; RGB, ryui_thumb_size pixels */
ryui_node *ryui_grid(ryui_node *view,int cols);
ryui_node *ryui_thumb(ryui_node *grid,const unsigned char *rgb,bool failed,bool picked);
void ryui_thumb_size(ryui_node *grid,int *pw,int *ph);
ryui_node *ryui_cells(ryui_node *view,const char *left,const char *mid,const char *right);
ryui_node *ryui_bubble(ryui_node *view,const char *text,const char *status,int icon,bool outgoing);

/* values */
/* 0..100, -1 not available */
ryui_node *ryui_level(ryui_node *view,int icon,const char *title,int v);
int ryui_value(ryui_node *n);
void ryui_level_set(ryui_node *n,int v);
enum{RYUI_SHIFT=1,RYUI_ARROWS=2};
ryui_node *ryui_wheels(ryui_node *view,const char *sep,unsigned flags);
ryui_node *ryui_wheel(ryui_node *wheels,int n,int v,const char *unit);
ryui_node *ryui_dial(ryui_node *view,float f,const char *text,const char *caption);
ryui_node *ryui_display(ryui_node *view,const char *text);

/* buttons */
enum ryui_bar{RYUI_FILL=0,RYUI_CENTER=1,RYUI_CHIPS=2,RYUI_MAIN=3};
ryui_node *ryui_buttons(ryui_node *view);
void ryui_bar(ryui_node *bar,int kind);
ryui_node *ryui_button(ryui_node *parent,int icon,const char *label,int role);
void ryui_compact(ryui_node *n);
void ryui_alt(ryui_node *n,const char *label);
/* keys one character each, alts[i] typed by a long press; ryui_typed() what the last press typed */
ryui_node *ryui_pad(ryui_node *view,const char *keys,const char *const *alts);
const char *ryui_typed(ryui_node *pad);
ryui_node *ryui_tools(ryui_node *page);
ryui_node *ryui_tool(ryui_node *tools,int icon,const char *label,bool lit);
void ryui_spare(ryui_node *tool);

/* text */
enum ryui_input{RYUI_TEXT=0,RYUI_NUMBER=1,RYUI_PHONE=2,RYUI_PASSWORD=3,RYUI_MULTILINE=4};
/* value is the app's buffer, edited in place; it outlives the page */
ryui_node *ryui_field(ryui_node *view,const char *label,char *value,unsigned capacity,const char *placeholder,bool (*accept)(const char *utf8));
void ryui_input(ryui_node *field,int kind);
void ryui_size(ryui_node *n,int size);
void ryui_submit(ryui_node *field,ryui_fn fn,void *data);
void ryui_erase(ryui_node *field);
bool ryui_text(const char *utf8);

/* dialogs over the front page: done gets the button, -1 when dismissed */
#define RYUI_BUTTONS 3
void ryui_alert(const char *title,const char *body,const char *const *buttons,int n,void (*done)(int button));
/* a text entry: done returns true to keep the dialog up for another step (a PIN asked twice) */
void ryui_ask(const char *title,const char *body,const char *const *buttons,int n,int kind,int max,bool (*done)(int button,const char *text));
/* under the entry: the text cleared and shaken */
void ryui_ask_error(const char *error);
void ryui_pick_file(const char *title,const char *dir,const char *const *exts,int nexts,void (*picked)(const char *path));

/* the escape hatch, where caps.canvas: the app paints a node itself, in the units of ryui_caps */
ryui_node *ryui_canvas(ryui_node *view,float h,void (*paint)(float x,float y,float w,float h));
void ryui_canvas_touch(ryui_node *n,bool (*touch)(int state,double x,double y));
enum{RYUI_DOWN=0,RYUI_MOVE=1,RYUI_UP=2,RYUI_CANCEL=3};
void ryui_paint_fill(float x,float y,float w,float h,float radius,uint32_t rgb,float alpha);
void ryui_paint_text(float x,float y,float w,const char *text,int size,int align,uint32_t rgb,float alpha);
void ryui_paint_icon(float cx,float cy,int icon,int size,uint32_t rgb,float alpha);
void ryui_paint_picture(float x,float y,int pw,int ph,const unsigned char *rgba,float alpha);
#endif
