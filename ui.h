// SPDX-License-Identifier: GPL-2.0-only
/* shared by the shell ui: ui.c home, app menu, gestures, keys; draw.c atlas, text, shapes, wallpaper;
 * status.c system state and the status bar; shade.c shade, toast, notifications; tasks.c running apps */
#ifndef UI_H
#define UI_H
#include <math.h>
#include "font.h"
#include "yamashell.h"
#include "config.h"
#include "i18n.h"
#include "level.h"
#include "motion.h"
#include "apps/common/widgets.h"

#define STATUS 30
#define EDGE 24 /* back zone at the left/right edge */
#define BOTTOM 36 /* home / app menu zone at the bottom edge */
#define BACK_DIST 110 /* finger travel that arms back / home */
#define TASKS_DEAD 90 /* past home, travel that does nothing before running apps */
#define FLICK 700 /* px/s: a quick short swipe counts as a full one */
#define HOLD 500
#define PARK_MS 3000
#define ATLAS_W 1024
#define ATLAS_H 512
#define CELL 96 /* an icon slot in the atlas, in screen pixels: ICON at the largest scale fits */
#define PAGE_H (2*CELL)
#define PAGE_CELLS (ATLAS_W/CELL*(PAGE_H/CELL))
#define PAGES 16
#define EMO_CELL 42 /* the symbols window's keys and tabs first, then the emojis in texts */
#define EMO_COLS 12
#define EMO_PX 33 /* the largest that fits a cell */
#define EMO_W 512
#define EMO_H 256
#define EMO_SLOTS 72
#define EMO_TEXT 36
#define TEX_EMOJI (PAGES+1)
#define NOTE_SLOTS 8 /* the last icon slots: notification icons, 40 + 20 side by side */
#define ASSETS "/usr/share/yamashell/"
#define SEARCH_H 40
#define MENU_TOP (STATUS+70) /* the app list starts under the search field */
#define TOAST_H 64
#define TOAST_MS 4000
#define OSD_MS 1500 /* the volume plate */
#define JACK_OSD_MS 2500 /* headphones connected pop-out */
#define MAX_TASKS 16
#define DOCK_N 5 /* quick launch slots */
#define DOCK_H (ICON+44)
#define PM_ENTRIES 2 /* power menu actions */

/* L_APPS and L_NOTES scroll; their items belong to the app menu and the shade */
enum{L_HOME,L_DOCK,L_MENU,L_APPS,L_SHADE,L_NOTES,L_SHADE_TOP,L_TILES,L_TOAST,L_PIN,L_LOCK,L_STATUS,L_COUNT};
enum{A_NONE,A_LAUNCH,A_MENU,A_TOGGLE,A_CLOSE,A_NOTE,A_SLIDER,A_CLEAR,A_EDIT};
enum{G_NONE,G_SHADE_OPEN,G_SHADE,G_MENU_OPEN,G_MENU,G_HOME,G_BACK_L,G_BACK_R,G_TAP,G_HELD,G_TASKS,G_TOAST,G_NOTE,G_MENU_SCROLL,G_SHADE_SCROLL,G_SLIDER,G_LOCK,G_PAGE,G_DRAG,G_TILES};
struct col{float r,g,b,a;};
struct vtx{float x,y,u,v,r,g,b,a,hw,hh,rad,mode;};
struct run{int tex,start;float x0,y0,x1,y1;};
struct layer{GLuint vbo;struct vtx *v;struct run *r;int n,cap,nr,rcap,drawn;uint64_t hash;bool valid;};

struct item{int layer,act,arg;float x,y,w,h;int ref;};
struct glyph{uint32_t cp;int face,size,x,y,w,h,left,top,adv;};
struct toggle{const char *name;uint32_t icon;bool on,na;};
struct status{int pct;bool charging,charger,usb,data,wlan,bt;int signal,rat,charge_mode;};
struct emo{uint32_t cp;int px;struct emoji e;};
struct nicon{char name[160];bool ok;uint32_t used;};
struct desk;
struct ui{
	GLuint program,atlas,wall,frost;
	uint16_t *wall_px;unsigned char *frost_px; /* to upload again after the VC was off */
	GLint off,px,sc;
	struct fonts fonts;
	unsigned char *pixels;
	GLuint emoji;struct emo emo[EMO_SLOTS];uint32_t emo_retry,emo_reset;unsigned char *emo_px;int emo_y0,emo_y1;
	GLuint pages[PAGES];int ncells;uint32_t page_retry; /* the VC had no memory for a page then */
	int ax,ay,arow,dirty_y0,dirty_y1;
	struct glyph glyphs[640];int nglyphs;bool glyphs_full;
	int16_t glyph_map[1024];
	struct layer layers[L_COUNT],dynamic,taskl;
	struct item items[256];int nitems;
	struct app *apps;int napps,terminal;
	struct status st;
	uint32_t toast_id;
	struct nicon nicons[NOTE_SLOTS];uint32_t nicon_tick;
	uint32_t swipe_id;float swipe_y;bool swipe_out; /* a shade note being swiped away, drawn on its own */
	bool dirty,status_dirty,home,keys,armed,pull_home,task_hint;
	struct spring shade,menu,pull,tasks,task_pos,hint,app,fly,toast,swipe;
	float zoom_x,zoom_y;bool zoom_from; /* where the next app opens from */
	int fly_i;pid_t fly_pid; /* a task card flying off before its app is closed */
	pid_t closing[MAX_TASKS];uint32_t closing_at[MAX_TASKS];
	int task_focus,task_lift,task_drag,gap_i,task_detent;
	struct spring lift,gap,dim;
	float dock[4]; /* the home bar: x, y, w, h; dragging it pulls the app menu */
	struct scroll apps_scroll,notes_scroll;float scroll_from,list_top,list_bottom; /* list_* = the shade's notes window */
	int focus,gesture,last_minute,held_key,uevent_fd,udc_fd,conf_fd;
	double x0,y0,x,y,vel;
	uint32_t anim_time,move_time;
	struct wl_event_source *clock,*hold,*press,*child,*poll,*uevent,*udc,*toast_hide,*conf,*osd_hide,*jack_hide,*torch_off;
	char lang[12];bool lang_shown;
	struct spring sym;struct symbols *symbols;struct suggest *suggest;
	struct spring osd,osd_more,jack_osd;int osd_levels[4],osd_drag,shade_levels[2],slider_pending[2];bool slider_unsaved[2];uint64_t conf_hash; /* the volume plate, osd_more opens all four sound levels */
	bool locked,aod;struct spring lock,charge;
	struct pin *pin;struct spring auth; /* the PIN pane under the lock screen while a screen lock is set */
	struct wl_event_source *call_poll;
	pid_t call_pid,ring_pid;bool call_shown,call_answered;unsigned modem_failed;
	unsigned call_id,call_state,call_started;bool call_incoming;int call_focus;
	struct spring call_show,call_ring,call_press;
	double call_touch_x,call_touch_y;
	bool call_pad,call_speaker;char call_digits[40];int call_pressed;
	struct wl_event_source *park;uint32_t home_at;bool parking; /* parking: suspended windows still hold their buffers */
	struct wl_event_source *alarm_timer;time_t alarm_checked;pid_t alarm_pid;uint32_t alarm_since;
	bool alarm_shown,alarm_is_timer;char alarm_label[48];int alarm_focus,alarm_pressed;double alarm_touch_x,alarm_touch_y;
	struct spring alarm_show,alarm_pulse;
	char caller[24];
	char query[64]; /* the app menu's search */
	struct tiles *tiles;struct spring tile_page,tile_edit;struct layer editl;
	struct desk *desk;struct spring page;float page_from;uint32_t press_at; /* home screen pages, page in pages */
	char wall_conf[300]; /* the config wallpaper line the texture was made from */
	struct spring pmenu,pmenu_knob[PM_ENTRIES];int pmenu_focus,pmenu_busy,pmenu_drag;float pmenu_grab,pmenu_vel;uint32_t pmenu_time;struct wl_event_source *pmenu_go;
};

enum{T_WLAN,T_BT,T_SILENT,T_TORCH,T_DATA,T_VIBRA,T_AOD,T_LOCK,T_CAMERA,T_SETTINGS,NTOGGLES};
extern struct toggle toggles[NTOGGLES];
/* Material Icons code points, system pictograms only: apps bring their own icons */
#define I_USB 0xe1e0
#define I_DATA 0xe8d5 /* swap_vert, mobile data up */
#define I_WLAN 0xe63e
#define I_BT 0xe1a7
#define I_BATTERY 0xe1a5
#define I_CHARGING 0xe1a3
#define I_NOTE 0xe7f4
#define I_BACK 0xe5c4
#define I_HOME 0xe88a
#define I_TASKS 0xe8eb
#define I_BRIGHTNESS 0xe1ac
#define I_VOLUME 0xe050
#define I_VOLUME_OFF 0xe04f
#define I_RING 0xe0d1
#define I_NOTE 0xe7f4 /* notifications */
#define I_SILENT 0xe7f6 /* notifications_off */
#define I_VIBRATE 0xe62d /* vibration */
#define I_DND 0xe644 /* do_not_disturb_on */
#define I_HEADSET 0xe310 /* headset */
#define I_ALARM 0xe855
#define I_MORE 0xe5d3
#define I_UP 0xe5ce
#define I_SEARCH 0xe8b6
#define I_CLEAR 0xe5cd

extern float ui_scale;
extern int ui_w,ui_h;
static inline int phys(float v){return (int)lroundf(v*ui_scale);}
static inline int cell_x(int i){return i%(ATLAS_W/CELL)*CELL;}
static inline int cell_y(int i){return i/(ATLAS_W/CELL)*CELL;}

static inline struct col rgb(uint32_t c,float a){return (struct col){(c>>16&255)/255.f*a,(c>>8&255)/255.f*a,(c&255)/255.f*a,a};}
static inline struct col white(float a){return (struct col){a,a,a,a};}
static inline int owner(int l){return l==L_APPS ? L_MENU : l==L_NOTES || l==L_TILES ? L_SHADE : l==L_DOCK ? L_HOME : l;}

/* draw.c */
uint32_t utf8(const char **p);
void dirty_rows(struct ui *u,int y0,int y1);
void rect(struct layer *l,float x,float y,float w,float h,float rad,struct col a,struct col b);
void quad_icon(struct layer *l,int page,int cell,int dx,int size,float x,float y,float a);
float text(struct ui *u,struct layer *l,int face,float x,float y,const char *s,int size,struct col c,int align);

void text_fold(struct ui *u,struct layer *l,int face,float x,float y,const char *s,int size,struct col c,float hinge,int half,float k);
float text_width(struct ui *u,int face,const char *s,int size);
void fit_text(struct ui *u,int face,const char *s,int size,float max,char *out,size_t n);
bool emo_set(struct ui *u,int slot,uint32_t cp,int px);
void emo_draw(struct ui *u,struct layer *l,int slot,float cx,float cy,float a);
void emo_drop(struct ui *u);
void icon(struct ui *u,struct layer *l,float cx,float cy,uint32_t cp,int size,struct col c);
void item(struct ui *u,int layer,int act,int arg,float x,float y,float w,float h);
void wallpaper(struct ui *u);
void wallpaper_upload(struct ui *u);
void layer_boxes(struct layer *l);
void draw_layer(struct ui *u,int l,float x,float y);
void draw_dynamic(struct ui *u,struct layer *l);
void ui_atlas_upload(struct ui *u);
void ui_atlas_create(struct ui *u);
bool icon_cell(struct ui *u,struct app *a,int *page,int *cell);
bool page_ready(struct ui *u,int page);
void page_put(struct ui *u,int page,int cell,int dx,int size,const unsigned char *rgba);
void pages_trim(struct ui *u);
void pages_drop(struct ui *u);
void layer_free(struct layer *l);
void ui_glyphs_reset(struct ui *u);
void begin(struct server *s);
void end(struct server *s);
/* status.c */
struct status read_status(void);
void status_bar(struct ui *u,const char *hm);
void status_init(struct server *s);
void status_finish(struct ui *u);
void call_init(struct server *s);
bool call_key(struct server *s,uint32_t key,uint32_t state);
bool call_touch(struct server *s,double x,double y,int state);
void call_draw(struct server *s,struct layer *l);
/* alarm.c */
void alarm_init(struct server *s);
void alarm_reload(struct server *s);
bool alarm_moving(struct ui *u);
void alarm_step(struct ui *u,float dt);
bool alarm_key(struct server *s,uint32_t key,uint32_t state);
bool alarm_touch(struct server *s,double x,double y,int state);
void alarm_draw(struct server *s,struct layer *l);
/* shade.c */
int note_slot(struct ui *u,const struct note *n);
void note_icon(struct ui *u,struct layer *l,float cx,float cy,int slot,uint32_t ic,int size,float a);
void shade_build(struct ui *u);
/* a slider item
* set from the finger at x, or moved by step percent from the keys */
void slider_set(struct server *s,const struct item *it,double x);
void slider_step(struct server *s,const struct item *it,int step);
bool toast_shown(struct ui *u);
void open_shade(struct server *s,bool on);
void swipe_start(struct ui *u,uint32_t id);
void swipe_away(struct ui *u,float dir);
void shade_step(struct ui *u,float dt);
void shade_draw_swipe(struct ui *u,struct layer *dyn);
/* the sliders move without a rebuild: drawn every frame */
void shade_draw_sliders(struct ui *u,struct layer *dyn);
void osd_show(struct server *s);
void osd_draw(struct ui *u,struct layer *dyn);
bool osd_touch(struct server *s,double x,double y,int state);
void jack_osd_draw(struct ui *u,struct layer *dyn);

/* suggest.c */
bool suggest_key(struct server *s,uint32_t key,uint32_t state);
bool suggest_at(struct server *s,double y);
void suggest_press(struct server *s,double x,int state);
void suggest_draw(struct server *s,struct layer *dyn);
int suggest_height(struct server *s);
void suggest_language(struct server *s);
void suggest_init(struct server *s);
void suggest_finish(struct server *s);
/* symbols.c */
bool symbols_key(struct server *s,uint32_t key,uint32_t state);
bool symbols_touch(struct server *s,double x,double y,int state);
void symbols_draw(struct server *s,struct layer *dyn);
void symbols_init(struct ui *u);
void symbols_step(struct ui *u,float dt);
bool symbols_moving(struct ui *u);
void symbols_finish(struct ui *u);
void shade_init(struct server *s);
void shade_torch(struct server *s,bool on);
void shade_sound_mode(struct server *s,int mode);
void shade_finish(struct ui *u);
/* powermenu.c */
bool pmenu_key(struct server *s,uint32_t key,uint32_t state);
bool pmenu_touch(struct server *s,double x,double y,int state);
void pmenu_draw(struct ui *u,struct layer *dyn);
void pmenu_step(struct ui *u,float dt);
bool pmenu_moving(struct ui *u);
void pmenu_init(struct server *s);
void pmenu_finish(struct ui *u);
/* lock.c */
void lock_build(struct ui *u,const char *hm,const char *date,int minute);
void lock_step(struct ui *u,float dt);
void lock_draw(struct server *s,struct layer *dyn);
void lock_init(struct server *s);
void lock_finish(struct ui *u);
bool lock_touch(struct server *s,double x,double y,int state);
bool lock_key(struct server *s,uint32_t key,uint32_t state);
bool lock_moving(struct ui *u);
/* screen rows the PIN pane covers */
int lock_cover(struct ui *u);
void lock_draw_pane(struct server *s);
/* the frosted wallpaper over screen rows top..bottom */
void ui_glass(struct server *s,int top,int bottom);
/* widgets-shell.c: the layer apps/common/widgets.c draws into */
void ry_target(struct ui *u,struct layer *l);
/* ui.c */
void app_icon(struct ui *u,struct layer *l,float x,float y,int i);
void app_cell(struct ui *u,struct layer *l,int layer,int i,float x,float y,float w);
/* tiles.c */
void tiles_init(struct ui *u);
void tiles_finish(struct ui *u);
int tiles_per_page(void);
int tiles_pages(struct ui *u);
void tiles_build(struct ui *u,struct layer *l);
/* the tiles that are not plain toggles: settings switches, lock, apps */
bool tiles_activate(struct server *s,int id);
void tiles_turn(struct ui *u,int dir);
void tiles_dots(struct ui *u,struct layer *l);
void tiles_edit(struct server *s,bool on);
bool tiles_touch(struct server *s,double x,double y,int state);
bool tiles_key(struct server *s,uint32_t key,uint32_t state);
void tiles_step(struct server *s,float dt);
bool tiles_moving(struct ui *u);
/* screen rows above the edit sheet */
int tiles_split(struct ui *u);
void tiles_draw_edit(struct ui *u,struct layer *l);
void ui_launch(struct server *s,int app,const char *arg);
/* home.c */
void desk_init(struct ui *u);
void desk_finish(struct ui *u);
void desk_build(struct ui *u,struct layer *home,struct layer *dock,const char *hm);
/* a long press: on home it picks the item up, in the app menu and on empty home it opens a small menu */
bool desk_hold(struct server *s,struct item *it,double x,double y);
bool desk_touch(struct server *s,double x,double y,int state);
bool desk_key(struct server *s,uint32_t key,uint32_t state);
void desk_turn(struct ui *u,int dir);
/* drops a drag, the popup and the widgets sheet: the lock screen, a call or an app took over */
void desk_cancel(struct ui *u);
/* OK held */
void desk_key_hold(struct server *s);
void desk_step(struct server *s,float dt);
bool desk_moving(struct ui *u);
void desk_draw_under(struct ui *u,struct layer *l);
void desk_draw_over(struct ui *u,struct layer *l);
/* tasks.c */
struct surface *top_window(struct server *s);
int task_list(struct server *s,struct surface **out);
void card(struct ui *u,int i,float *x,float *y,float *w,float *h);
void open_tasks(struct server *s,bool on);
pid_t window_pid(struct surface *v);
void close_windows(struct server *s,pid_t pid);
void task_dismiss(struct server *s,int i);
void zoom_from_card(struct ui *u,int i);
float card_alpha(struct ui *u,int i);
void tasks_step(struct server *s,float dt);
void draw_tasks(struct server *s);
#endif