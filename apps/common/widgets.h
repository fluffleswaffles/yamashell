// SPDX-License-Identifier: GPL-2.0-only
/* the system's widgets, drawn every frame by the apps and the shell: the caller keeps the state,
 * a widget draws it and registers where it can be touched.
 * apps draw only content themselves (pictures, plots, the viewfinder); every control, surface and label is one of these.
 * text is never measured by the caller: a widget fits or wraps whatever it is given, so translations need no layout changes */
#ifndef WIDGETS_H
#define WIDGETS_H
#include <stdbool.h>
#include <stdint.h>
#include "motion.h"
#include "config.h"

/* colors. surfaces are gradients top to bottom */
#define C_WHITE 0xffffff
#define C_TILE 0x484848
#define C_TILE2 0x1f1f1f
#define C_ACCENT theme_accent
#define C_ACCENT2 theme_accent2
#define C_SELECT theme_select
#define C_SELECT2 theme_select2
#define C_TRACK 0x484848
#define C_BUBBLE 0x1a1a1a
#define C_DANGER 0xb84141
#define C_DANGER2 0x782525
#define C_DOWN 0x5e5e5e
#define C_DOWN2 0x303030
#define C_ERROR 0xff8a80
#define C_GOOD 0x5fd38a
#define C_WARN 0xffb74d

#define RY_HEADER 76
#define RY_ROW 70
#define RY_ROW_SHORT 54
#define RY_LEVEL 80
#define RY_TILE 44
#define RY_BUTTON 44
#define RY_RADIUS 10
#define RY_KEY_W 84
#define RY_KEY_H 56
#define RY_SUB .65f
#define RY_OFF .42f
#define I_BACK 0xe5c4
#define I_CHECK 0xe5ca
#define I_CHEVRON 0xe5cc

/* surfaces: B_FLAT draws nothing, a bare icon */
enum{B_TILE,B_ACCENT,B_DANGER,B_BUBBLE,B_GO,B_SENT,B_CARD,B_GLASS,B_FLAT};

/* text styles: a face, a size and a tone, changed here for every screen */
enum{RY_T_ROW,RY_T_TITLE,RY_T_HEADER,RY_T_NAME,RY_T_TIME,RY_T_CARD,RY_T_ACTION,RY_T_BIG,RY_T_BUTTON,RY_T_TAB,RY_T_BODY,RY_T_HINT,RY_T_LEAD,RY_T_SUB,RY_T_CAPTION,RY_T_SMALL,RY_T_KEY,RY_T_COUNT};
struct ry_style{int face,size;float a;};
/* s, or as much of it as fits in w with an ellipsis, in out */
const char *ry_fit(const struct ry_style *t,const char *s,float w,char *out,size_t n);
extern struct ry_style ry_styles[RY_T_COUNT];

/* drawing: widgets-app.c for the apps (app.h), widgets-shell.c for the shell's layers.
 * the shell cannot cut quads or show pictures, its ry_scissor and ry_picture do nothing; a negative or zero alpha only measures text */
void ry_fill(float x,float y,float w,float h,float rad,uint32_t top,uint32_t bottom,float a);
float ry_text(int face,float x,float y,const char *s,int size,uint32_t c,float a,int align);
void ry_icon(float cx,float cy,uint32_t cp,int size,uint32_t c,float a);
/* black, from a0 at the top to a1 at the bottom: the shell's veils over the wallpaper (an app draws it flat) */
void ry_veil(float x,float y,float w,float h,float rad,float a0,float a1);
void ry_scissor(float x0,float y0,float x1,float y1);
/* rgb pixels pw x ph with rounded corners, rgba (premultiplied) when rad<0 */
void ry_picture(float x,float y,int pw,int ph,const unsigned char *px,float rad,float a);
float ry_width(void);
float ry_height(void);
uint32_t ry_ms(void);

/* labels: align 0 left of x, 1 centred, 2 right; w>0 cuts the text with an ellipsis to fit; c 0 is the style's white */
float ry_label(int style,float x,float y,const char *s,int align,float a);
float ry_label_fit(int style,float x,float y,float w,const char *s,int align,float a);
float ry_label_tint(int style,float x,float y,float w,const char *s,int align,uint32_t c,float a);
float ry_label_width(int style,const char *s);
/* light numerals at any size: clocks, countdowns */
float ry_display(float x,float y,const char *s,int size,int align,float a);
/* whole words per line, returns the y under the last line; draw false only measures */
float ry_wrap(float x,float y,float w,const char *s,int size,float line,uint32_t c,float a,bool draw);
float ry_paragraph(int style,float x,float y,float w,const char *s,float a);
float ry_paragraph_height(int style,float w,const char *s);
/* wrapped and each line centred between x and x+w */
float ry_paragraph_centred(int style,float x,float y,float w,const char *s,float a);
/* in colour c (0 white), align 1 centres each line */
float ry_paragraph_tint(int style,float x,float y,float w,const char *s,uint32_t c,int align,float a);

struct ry_hit{int act,arg;float x,y,w,h;};
void ry_hits_clear(void);
struct ry_hit *ry_hit(int act,int arg,float x,float y,float w,float h);
/* the last one registered is on top */
struct ry_hit *ry_find(double x,double y);
struct ry_hit *ry_hits(int *n);

/* a page sliding over another is drawn in its strip: ry_clip stays inside x0..x1 */
void ry_pane(float x0,float x1);
void ry_clip(float x0,float y0,float x1,float y1);
/* inside the current clip, and back to it */
void ry_clip_in(float x0,float y0,float x1,float y1);
void ry_clip_save(float out[4]);
void ry_clip_restore(const float in[4]);

/* a finger on a list: it scrolls once it went 10 px up or down */
struct ry_drag{double x0,y0,last;float from,vel;uint32_t at;bool on;};
void ry_drag_down(struct ry_drag *d,double x,double y,struct scroll *s);
bool ry_drag_move(struct ry_drag *d,double x,double y,struct scroll *s,bool may);
/* true when the finger scrolled: s is thrown */
bool ry_drag_up(struct ry_drag *d,struct scroll *s);
bool ry_tap(const struct ry_drag *d,double x,double y);

void ry_shape(float x,float y,float w,float h,float rad,int style,bool down,float a);
/* the page under a sliding one darkens by k */
void ry_scrim(float x0,float x1,float k);
/* the dark full screen under the shell's own screens: calls, alarms */
void ry_backdrop(float a);
/* a glyph in a soft accent disc: who calls, what rings */
void ry_avatar(float cx,float cy,float r,uint32_t cp,float a);
void ry_card(float x,float y,float w,float h,float a);
/* a small menu floating over the screen: n rows rh high, off ones dimmed, focus -1 none */
void ry_menu(float x,float y,float w,float rh,const char *const *labels,const bool *off,int n,int focus,float a);
float ry_menu_width(const char *const *labels,int n);
void ry_select(float x,float y,float w,float h,float k);
void ry_ring(float x,float y,float w,float h,float rad,float a);
/* an icon and a label side by side, or one above the other in a tall button; the label is cut to fit, bigger in a big button */
void ry_button(float x,float y,float w,float h,uint32_t cp,const char *label,int style,bool down,bool focused,float a);
/* the width a button h high needs for its content, at least min */
float ry_button_width(uint32_t cp,const char *label,float h,float min);
/* slide to act: the knob (h-12 across) at t 0..1 drags a trail of its color; lit brightens the track, label_a fades the label */
void ry_slide(float x,float y,float w,float h,uint32_t cp,const char *label,uint32_t color,float t,float lit,float label_a,float a);
void ry_round(float x,float y,float d,uint32_t cp,int style,bool down,bool focused,float a);
void ry_tile(float x,float y,float size,uint32_t cp,float a);
/* a quick setting: lit when on, its name under it in style (0: none) */
void ry_toggle(float x,float y,float w,float h,uint32_t cp,int size,const char *name,int style,bool on,float a);
/* a small disc with a glyph on a corner: add, remove */
void ry_badge(float cx,float cy,float d,uint32_t cp,int style,float a);
void ry_title(float x,float y,const char *title);
/* the back bubble and the page's title, cut before right (0: the page's width) */
void ry_header(float x,float top,const char *title,float right,int act,bool front);
void ry_section(float x,float y,const char *label);
/* a list row's two lines, cut at x+w */
void ry_row_text(float x,float y,float w,float h,const char *title,const char *sub,float a);
/* a row with an icon tile, or the text alone when cp is 0 */
void ry_row(float x,float y,float w,float h,uint32_t cp,const char *title,const char *sub,float a);
void ry_separator(float x0,float y,float x1,float a);
/* the bar to grab a sheet by, centred on cx */
void ry_handle(float cx,float y,float w,float a);
void ry_check(float cx,float cy,bool on,float a);
void ry_switch(float x,float y,float k,float a);
void ry_chevron(float cx,float cy,float a);
/* f 0..1 along the track, k 0..1 grows the knob while it is dragged, f<0 an empty track */
void ry_slider(float x,float cy,float w,float f,float k,float a);
/* a 0..1 meter with a mark at m (m<0 none) */
void ry_meter(float x,float y,float w,float f,float m,float a);
void ry_empty(float cx,float cy,uint32_t cp,const char *label);
void ry_indicator(const struct scroll *s,float top,float bottom,float right,bool moving);
/* pill tabs: pos is the sliding accent, hot a pressed tab that is not the current one, or -1 */
void ry_tabs(float x,float y,float w,const char *const *names,const uint32_t *icons,int n,float pos,int hot,int act,bool front);
/* page dots size high, the current one (pos, sliding) stretched */
void ry_dots(float cx,float cy,int n,float pos,float size,float a);

/* a list: rows top to bottom, separators between them, sections and notes in between */
enum{RY_TAIL_NONE,RY_TAIL_CHECK,RY_TAIL_SWITCH,RY_TAIL_CHEVRON,RY_TAIL_VALUE};
struct ry_item{
	const char *title,*sub,*value; /* value: the right column, RY_TAIL_VALUE */
	uint32_t icon,swatch,swatch2,sub_tint; /* swatch: a color tile instead of the icon */
	const unsigned char *bitmap; /* an app icon instead, RY_TILE square, bitmap_px pixels */
	int bitmap_px,tail,title_style,act,arg;
	float h,a,k,press; /* h 0: RY_ROW, a 0: 1, k: the switch's position, press: the finger's highlight */
	bool on,focused,tap,lead,wrap; /* tap: registers act/arg, lead: text indented as if there were an icon, wrap: the sub line wraps */
};
struct ry_list{float x,y,w;int n,total;bool front,line;};
/* line: a separator above the first row as well */
void ry_list_begin(struct ry_list *l,float x,float y,float w,bool front,bool line);
/* returns the row's top */
float ry_list_row(struct ry_list *l,const struct ry_item *it);
/* RY_ROW, or taller for a wrapped sub line */
float ry_list_row_height(const struct ry_item *it,float w);
void ry_list_section(struct ry_list *l,const char *label);
/* a line of small print under the rows, wrapped */
void ry_list_note(struct ry_list *l,const char *text,float a);
void ry_list_gap(struct ry_list *l,float h);

/* an icon tile, a title with a value on the right and a slider under them, RY_LEVEL high; f<0 not available */
void ry_level(float x,float y,float w,uint32_t cp,const char *title,const char *value,float f,float k,float a);
/* a big picture or icon with up to three lines beside it */
float ry_hero(float x,float y,float w,float size,const unsigned char *bitmap,int px,uint32_t cp,const char *title,const char *line1,const char *line2);
/* the lines go under the picture when they have too little room beside it */
float ry_hero_height(float w,float size,const char *line1,const char *line2);
/* a picture choice: pick 0..1 the accent frame and check, press the finger's shade */
void ry_thumb(float x,float y,float w,float h,const unsigned char *rgb,int pw,int ph,float fade,bool failed,float pick,float press,bool focused);
void ry_square(float x,float y,float w,float h,const unsigned char *rgb,int pw,int ph,float fade,bool failed,uint32_t cp,const char *label,float press,bool focused);
/* a sensor panel: icon and title on top, a big value under them; a tint colors it, the ink follows */
void ry_panel(float x,float y,float w,float h,uint32_t cp,const char *title,const char *value,uint32_t tint);
/* a table row: left and right in the sub tone, mid centred in its tint */
void ry_cells(float x,float y,float w,float h,const char *left,const char *mid,const char *right,uint32_t tint,float a);
/* a text box: the underline shows focus, red with an error */
void ry_field(float x,float y,float w,float h,bool focused,bool error,float a);
void ry_caret(float x,float y,float h,float a);
/* an accent edge: a focused area that has no box of its own */
void ry_edge(float x,float y0,float y1,float a);
/* n dots of a masked entry from x, vertically centred on cy, with the caret after them */
float ry_mask(float x,float cy,int n,float w,bool caret,float a);
/* a chat bubble: ry_bubble_size measures the text for at most maxw */
void ry_bubble_size(const char *text,float maxw,float *w,float *h);
void ry_bubble(float x,float y,float w,float h,const char *text,const char *status,uint32_t cp,bool outgoing,float a);
/* n dots around a circle, the first f of them lit */
void ry_dial(float cx,float cy,float r,int n,float f,float a);
void ry_spinner(float cx,float cy,float r,float phase,float a);
/* a camera's shutter: lit 0..1 the inner disc (pressed smaller), cp its glyph, busy spins */
void ry_shutter(float cx,float cy,float r,bool video,bool armed,float press,bool busy,float phase,uint32_t cp,float a);

/* a key: a label, or an icon when cp is set, with a small alt label beside it */
void ry_key(float x,float y,float w,float h,const char *label,const char *alt,uint32_t cp,int style,bool down,bool focused,float a);
/* 3x4 keys of a fixed size, the block centered in l..r, t..b */
struct ry_pad{float x,y,kw,kh,gap;};
void ry_pad_place(struct ry_pad *p,float l,float t,float r,float b);
void ry_pad_box(const struct ry_pad *p,int k,float *x,float *y,float *w,float *h);
int ry_pad_at(const struct ry_pad *p,double x,double y);
void ry_pad_key(const struct ry_pad *p,int k,const char *label,const char *alt,uint32_t cp,int style,bool down,bool focused,float a);
/* the width of the pad's three columns */
float ry_pad_width(const struct ry_pad *p);

/* a cyclic wheel of n values on a cylinder: thrown, or nudged a value at a time */
struct ry_wheel{struct spring s;float fling;int n,shown;bool flinging;};
int ry_wheel_value(const struct ry_wheel *w);
void ry_wheel_jump(struct ry_wheel *w,int v);
void ry_wheel_to(struct ry_wheel *w,int v);
void ry_wheel_nudge(struct ry_wheel *w,int d);
bool ry_wheel_step(struct ry_wheel *w,float dt,bool held);
void ry_wheel_draw(struct ry_wheel *w,float cx,float cy,float ww,int rows,float rh,int size,const char *unit,bool focused,float a);
/* the band behind wheels side by side: their middle row */
void ry_wheel_band(float cx,float cy,float w,float rh,float a);

/* digits that roll in from above as they change */
struct ry_roll{char now[16],old[16];uint32_t at[16];};
void ry_roll_draw(struct ry_roll *r,float cx,float base,const char *s,int size,float a);
bool ry_rolling(const struct ry_roll *r);
#endif
