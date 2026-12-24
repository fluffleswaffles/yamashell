// SPDX-License-Identifier: GPL-2.0-only
/* retained widgets: an app builds pages of nodes, ryui lays them out from their content, draws them
 * with widgets.h, scrolls them, slides pages in and out, walks the focus with the keys and routes touches.
 * every page with a build function is rebuilt after an activation, a typed character, a modal closing,
 * a poll and ryui_refresh: the build reads the app's state, so nodes never go stale. the rebuild waits for
 * a safe moment, so a build's node pointers stay valid until the callbacks return. what moves survives it
 * (focus, press, scroll, springs, wheels, a field's cursor), a node that is new fades in and a button whose
 * role changed fades over.
 * apps say what, never how it looks: icons, roles, sizes, bar kinds and input kinds are names a backend
 * without this GPU (an LVGL one) can honour too; pixels only reach the app through ryui_caps and ryui_picture_px.
 * an app that uses ryui leaves app_draw, app_step, app_touch, app_key and app_text to it,
 * or defines them and calls the ryui_ ones */
#ifndef RYUI_H
#define RYUI_H
#include <stdbool.h>
#include <stdint.h>
#include "widgets.h"

typedef struct ryui_node ryui_node;
typedef void (*ryui_fn)(ryui_node *n,void *data);

/* icons by meaning; here the values are Material Icons codepoints */
enum ryui_icon{
	RYUI_I_NONE=0,
	RYUI_I_ADD=0xe145,RYUI_I_ALARM=0xe855,RYUI_I_APPS=0xe5c3,RYUI_I_BACKSPACE=0xe14a,RYUI_I_BATTERY=0xe1a4,RYUI_I_BATTERY_CHARGING=0xe1a3,
	RYUI_I_BLUETOOTH=0xe1a7,RYUI_I_BRIGHTNESS=0xe1ac,RYUI_I_CALL=0xe0b0,RYUI_I_CALL_END=0xe0b1,RYUI_I_CAMERA=0xe412,RYUI_I_CHAT=0xe0b7,
	RYUI_I_CHECK=0xe5ca,RYUI_I_CLOSE=0xe5cd,RYUI_I_CODE=0xe86f,RYUI_I_COMPOSE=0xe150,RYUI_I_CONTACTS=0xe0ba,RYUI_I_DELETE=0xe872,
	RYUI_I_DEVELOPER=0xe868,RYUI_I_DIALPAD=0xe0bc,RYUI_I_DISK=0xe1c2,RYUI_I_DONE=0xe877,RYUI_I_DOWN=0xe5cf,RYUI_I_ERROR=0xe001,
	RYUI_I_FILE=0xe873,RYUI_I_FLASH=0xe3e7,RYUI_I_FLASH_OFF=0xe3e6,RYUI_I_FOLDER=0xe2c7,RYUI_I_FONT=0xe167,RYUI_I_GRAPHICS=0xe30d,RYUI_I_HISTORY=0xe889,
	RYUI_I_INFO=0xe88e,RYUI_I_KEYBOARD=0xe312,RYUI_I_LANGUAGE=0xe894,RYUI_I_LAP=0xe55f,RYUI_I_LOCK=0xe897,RYUI_I_MEMORY=0xe1af,
	RYUI_I_MORE=0xe5d3,RYUI_I_NIGHT=0xef44,RYUI_I_NOTIFICATIONS=0xe7f4,RYUI_I_OPEN=0xe89e,RYUI_I_PALETTE=0xe40a,RYUI_I_PARENT=0xe5d8,
	RYUI_I_PAUSE=0xe034,RYUI_I_PENDING=0xe8b5,RYUI_I_PERSON=0xe7fd,RYUI_I_PERSON_ADD=0xe7fe,RYUI_I_PLAY=0xe037,RYUI_I_PROCESSOR=0xe322,
	RYUI_I_RECORD=0xe061,RYUI_I_RESET=0xe042,RYUI_I_RINGTONE=0xe0d1,RYUI_I_SAVE=0xe161,RYUI_I_SECURITY=0xe32a,RYUI_I_SEND=0xe163,
	RYUI_I_SIM=0xe32b,RYUI_I_STOP=0xe047,RYUI_I_STOPWATCH=0xe01b,RYUI_I_STORAGE=0xe1db,RYUI_I_SWAP=0xe8d4,RYUI_I_SWITCH_CAMERA=0xe41e,
	RYUI_I_SYSTEM=0xe875,RYUI_I_TIMER=0xe425,RYUI_I_TORCH=0xe25f,RYUI_I_UP=0xe5ce,RYUI_I_VIBRATION=0xe62d,RYUI_I_VIDEO=0xe04b,
	RYUI_I_VOLUME=0xe050,RYUI_I_WALLPAPER=0xe1bc,RYUI_I_WIFI=0xe63e,
};
/* what a button or a tint means: the backend picks the colours */
enum ryui_role{RYUI_NORMAL,RYUI_PRIMARY,RYUI_DANGER,RYUI_GOOD,RYUI_PLAIN};
enum ryui_size{RYUI_MEDIUM,RYUI_SMALL,RYUI_LARGE};
/* a bar's buttons: share the width, as wide as their labels in the middle, small toggles and presets,
 * one big action as wide as a keypad (compact ones beside it) */
enum ryui_bar{RYUI_FILL,RYUI_CENTER,RYUI_CHIPS,RYUI_MAIN};
enum ryui_input{RYUI_TEXT,RYUI_NUMBER,RYUI_PHONE,RYUI_PASSWORD,RYUI_MULTILINE};

/* text in the system language. Every string the user reads goes through _(), counted ones through P_();
 * N_() marks a string in a static table that _() looks up where it is shown. The English text is the key:
 * untranslated text shows as written. ryui shows what it is given: the app passes text already translated */
const char *ryui_tr(const char *text) __attribute__((format_arg(1)));
/* one or many by n, as the language counts: P_("%d contact","%d contacts",n) */
const char *ryui_tr_n(const char *one,const char *many,unsigned long n) __attribute__((format_arg(1),format_arg(2)));
/* 0 Sunday, 0 January as in struct tm; the month as it reads after the day in a date, or shortened for a narrow one */
const char *ryui_weekday(int wday,bool short_name);
const char *ryui_month(int mon);
const char *ryui_month_short(int mon);
#ifndef _
#define _(s) ryui_tr(s)
#define N_(s) (s)
#define P_(one,many,n) ryui_tr_n(one,many,n)
#endif

/* the screen and the device the app runs on, in the units the app lays out in */
struct ryui_caps{int width,height;bool portrait,touch,keys,gpu;};
void ryui_caps(struct ryui_caps *caps);
/* the pixel size to load a picture with: a row's icon (RYUI_MEDIUM) or a hero's */
int ryui_picture_px(int size);

/* a page: a header with the back bubble and the title, or big is a top level page's large title; NULL title no header */
ryui_node *ryui_page(const char *title,bool big);
void ryui_page_build(ryui_node *page,ryui_fn build,void *data);
/* after the page is gone */
void ryui_page_closed(ryui_node *page,ryui_fn closed,void *data);
/* rebuilt every ms while in front, for state outside the app */
void ryui_page_poll(ryui_node *page,uint32_t ms);
/* the page's own animation and work, every frame while it is in front */
void ryui_page_step(ryui_node *page,bool (*step)(float dt));
/* black, no header and no scrolling: a viewfinder */
void ryui_page_bare(ryui_node *page);
/* a button at the right of the header, a round one without a label */
ryui_node *ryui_page_action(ryui_node *page,int icon,const char *label,int role);
/* the first page shows at once, the next ones slide in */
void ryui_push(ryui_node *page);
/* the front page slides out, the app quits from the first one */
void ryui_back(void);
ryui_node *ryui_top(void);
/* every page's build runs again */
void ryui_refresh(void);
/* a view back at y (0 the top) */
void ryui_scroll_to(ryui_node *view,float y);
/* a page that browses folders from dir for files ending in one of exts (".vcf"), all files when nexts is 0;
 * the page closes and picked gets the chosen file's path */
void ryui_pick_file(const char *title,const char *dir,const char *const *exts,int nexts,void (*picked)(const char *path));
/* the keys focus n, n NULL drops the focus */
void ryui_focus(ryui_node *n);
ryui_node *ryui_parent(ryui_node *n);

/* tabs: panes side by side under a tab bar, swiped or picked; a page's nodes then go into its panes */
ryui_node *ryui_tab(ryui_node *page,int icon,const char *name);
int ryui_tab_index(ryui_node *page);
void ryui_tab_show(ryui_node *page,int i);

/* a view is a page or a pane: its nodes added before ryui_scroll_here stay at the top, the ones after ryui_dock
 * sit at the bottom (over the on-screen keyboard), the ones between scroll */
void ryui_scroll_here(ryui_node *view);
void ryui_dock(ryui_node *view);
/* a conversation: the nodes sit at the bottom and the view follows new ones at the end */
void ryui_follow(ryui_node *view);
/* takes the height left in its view, shared with the other stretched nodes */
void ryui_stretch(ryui_node *n);
/* focused when the page opens, and typing goes to it while nothing else takes the text */
void ryui_autofocus(ryui_node *n);
/* what OK and Space do while nothing, or a wheel, has the focus */
void ryui_default(ryui_node *n);

/* list rows: separators between them, sections and notes in between */
ryui_node *ryui_row(ryui_node *view,const char *title,const char *sub);
void ryui_icon(ryui_node *n,int icon);
/* an app's own picture instead, ryui_picture_px(RYUI_MEDIUM) square, premultiplied rgba */
void ryui_bitmap(ryui_node *n,const unsigned char *rgba);
void ryui_swatch(ryui_node *n,uint32_t top,uint32_t bottom);
void ryui_check(ryui_node *n,bool on);
/* a check only while on: a pick among many */
void ryui_mark(ryui_node *n,bool on);
void ryui_chevron(ryui_node *n);
/* a switch at the right with its own action (also Space); the row fades while it is off */
void ryui_switch(ryui_node *n,bool on,ryui_fn fn,void *data);
void ryui_dim(ryui_node *n);
/* the sub line wraps instead of being cut: a value worth reading whole */
void ryui_wrap(ryui_node *n);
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
/* an icon, a title with the value and a slider: v 0..100, -1 not available. fn gets ryui_value() as it moves */
ryui_node *ryui_level(ryui_node *view,int icon,const char *title,int v);
/* a level's or a wheel's value */
int ryui_value(ryui_node *n);
/* what the value became: a level that clamps it */
void ryui_level_set(ryui_node *n,int v);
/* a picture (ryui_picture_px(size) square rgba, or the icon without one) with a title and two lines */
ryui_node *ryui_hero(ryui_node *view,int size,const unsigned char *rgba,int icon,const char *title,const char *line1,const char *line2);
/* a row of buttons, RYUI_FILL unless ryui_bar says otherwise */
ryui_node *ryui_buttons(ryui_node *view);
void ryui_bar(ryui_node *bar,int kind);
/* in a bar or beside a field: no label is an icon button */
ryui_node *ryui_button(ryui_node *parent,int icon,const char *label,int role);
/* as wide as its label (square without), not sharing the bar */
void ryui_compact(ryui_node *n);
/* the label used when the button is too narrow for its own */
void ryui_alt(ryui_node *n,const char *label);
/* pictures cols across, each w:h like the screen */
ryui_node *ryui_grid(ryui_node *view,int cols);
ryui_node *ryui_thumb(ryui_node *grid,const unsigned char *rgb,int pw,int ph,bool failed,bool picked);
void ryui_thumb_size(ryui_node *grid,int *pw,int *ph);
/* on screen since the last frame: what is worth loading */
bool ryui_visible(ryui_node *n);

/* wheels side by side with sep between them; RYUI_SHIFT: typed digits shift in from the right across all of them
 * like a keypad, else each takes two and the focus moves on; RYUI_ARROWS: up and down buttons at both ends */
enum{RYUI_SHIFT=1,RYUI_ARROWS=2};
ryui_node *ryui_wheels(ryui_node *view,const char *sep,unsigned flags);
/* n values, v the app's: a different v turns the wheel there, fn gets ryui_value() as the wheel turns */
ryui_node *ryui_wheel(ryui_node *wheels,int n,int v,const char *unit);
/* a ring of dots, f 0..1 lit, with rolling digits and a caption: a countdown */
ryui_node *ryui_dial(ryui_node *view,float f,const char *text,const char *caption);
/* big light numerals: a stopwatch */
ryui_node *ryui_display(ryui_node *view,const char *text);
/* three columns: a lap */
ryui_node *ryui_cells(ryui_node *view,const char *left,const char *mid,const char *right);
/* a phone keypad of keys (one character each), alts[i] typed by a long press; fn per key, ryui_typed() what it typed.
 * the fields beside a pad need no on-screen keyboard */
ryui_node *ryui_pad(ryui_node *view,const char *keys,const char *const *alts);
const char *ryui_typed(ryui_node *pad);
/* a chat bubble, outgoing at the right */
ryui_node *ryui_bubble(ryui_node *view,const char *text,const char *status,int icon,bool outgoing);

/* a text box over the app's buffer, with label above it when not NULL; buttons beside it with ryui_button.
 * fn when the text is done (OK, or the focus leaves), every change rebuilds the page */
ryui_node *ryui_field(ryui_node *view,const char *label,char *value,unsigned capacity,const char *placeholder,bool (*accept)(const char *utf8));
/* what is typed: the keyboard's mode, the mask, the lines */
void ryui_input(ryui_node *field,int kind);
/* a field's text and box: RYUI_SMALL beside a header, RYUI_LARGE a number to dial */
void ryui_size(ryui_node *n,int size);
/* OK sends instead of moving on */
void ryui_submit(ryui_node *field,ryui_fn fn,void *data);
/* the character before the cursor */
void ryui_erase(ryui_node *field);

/* the app's drawing in logical pixels: h<0 stretches from -h up (the view scrolls when it has less); touch gets the fingers on it and returns false to let go */
ryui_node *ryui_canvas(ryui_node *view,float h,void (*draw)(float x,float y,float w,float h));
void ryui_canvas_touch(ryui_node *n,bool (*touch)(int state,double x,double y));
ryui_node *ryui_empty(ryui_node *view,int icon,const char *label);

/* round tools along the bottom, the right when wide; spare ones go behind a more button when crowded */
ryui_node *ryui_tools(ryui_node *page);
ryui_node *ryui_tool(ryui_node *tools,int icon,const char *label,bool lit);
void ryui_spare(ryui_node *tool);
/* a big tool drawn by the app: the shutter */
void ryui_tool_draw(ryui_node *tool,void (*draw)(float cx,float cy,float r,float press,float a));
/* the spare tools' card is up */
bool ryui_tools_open(void);

/* tap or OK */
void ryui_on(ryui_node *n,ryui_fn fn,void *data);
void ryui_disable(ryui_node *n);

void ryui_draw(void);
bool ryui_step(float dt);
void ryui_touch(int state,double x,double y);
void ryui_key(uint32_t key);
/* false when nothing took the text */
bool ryui_text(const char *utf8);
#endif
