// SPDX-License-Identifier: GPL-2.0-only
/* shared system apps: one window in the shell's app area drawn with GLES on the VC,
 * in the shell's look, touch, keys and the shell's springs.
 * an app defines the app_* callbacks and calls app_run */
#ifndef APP_H
#define APP_H
#include <stdbool.h>
#include "font.h"
#include <stdint.h>
#include <math.h>
#include "motion.h"
#include "config.h"
#include "widgets.h"

enum{T_DOWN,T_MOVE,T_UP,T_CANCEL};

/* logical pixels, app_scale physical pixels each */
extern int app_w,app_h;
extern float app_scale;
/* logical size -> pixels to load a picture or icon with */
#define PX(v) ((int)lroundf((v)*app_scale))

void app_draw(void);
/* advance the animations by dt seconds */
bool app_step(float dt);
/* the first finger only */
void app_touch(int state,double x,double y);
/* evdev code of a pressed key */
void app_key(uint32_t key);
void app_text(const char *utf8);

int app_run(const char *title,const char *id);
void app_redraw(void);
/* an app_step in ms, also when nothing moves: a clock's next second */
void app_wake(uint32_t ms);
void app_watch(int fd,void (*ready)(void));
/* the hardware keyboard's letter keys type their Fn digits, like a PIN field */
void app_numeric(bool on);
bool app_caret(void);
bool app_edit(const char **text,unsigned *cursor,bool *lines);
void app_edited(unsigned back,const char *s);
void app_offset(float x,float y);
void app_view(float x0,float y0,float x1,float y1);
void app_quit(void);
bool app_focused(void);
bool app_activated(void);
void app_awake(bool on);
bool app_hardware_keyboard(void);
bool app_touchscreen(void);
float keyboard_height(void);
void keyboard_draw(bool numeric);
bool keyboard_touch(int state,double x,double y,bool numeric);
uint32_t app_ms(void);

/* drawing 
* inside the clip rectangle only */
void clip(float x0,float y0,float x1,float y1);
void fill(float x,float y,float w,float h,float rad,uint32_t top,uint32_t bottom,float a);
void shade(float x,float y,float w,float h,float top,float bottom);
/* utf-8
* align 0 left, 1 centre, 2 right of x; returns the width */
float text(int face,float x,float y,const char *s,int size,uint32_t c,float a,int align);
void icon(float cx,float cy,uint32_t cp,int size,uint32_t c,float a);
/* w*h rgb pixels at (x, y), w/app_scale logical wide,
* with rounded corners; the texture is kept until app_forget */
void picture(float x,float y,int w,int h,const unsigned char *rgb,float rad,float a);
/* w*h premultiplied rgba pixels at (x, y) like the shell's app icons, sized like picture */
void bitmap(float x,float y,int w,int h,const unsigned char *rgba,float a);
/* w*h rgb565 pixels (w even) over dw x dh logical ones, sent again when serial changes */
void image565(float x,float y,float dw,float dh,int w,int h,const uint16_t *px,uint32_t serial);
/* drop the texture of pixels about to be freed */
void app_forget(const unsigned char *px);
/* the font settings again, before the next frame */
void app_fonts(void);
/* the shade's background */
void background(void);

#define MODAL_BUTTONS 3
void modal(const char *title,const char *body,const char *const *buttons,int n,void (*done)(int));
bool modal_shown(void);
bool modal_step(float dt);
void modal_draw(void);
bool modal_touch(int state,double x,double y);
bool modal_key(uint32_t key);
/* a modal with a field, masked unless MODAL_PLAIN: done gets the button and the text, and returns true to keep the card up for another step */
enum{MODAL_DIGITS=1,MODAL_DIAL=2,MODAL_PLAIN=4}; /* MODAL_DIAL: digits, + * and # */
void modal_entry(const char *title,const char *body,const char *const *buttons,int n,unsigned flags,int max,bool (*done)(int,const char *));
/* under the field: red text, the field cleared and shaken */
void modal_error(const char *error);
void modal_text(const char *value);
bool modal_numeric(void);
/* the caret blink for a field inside a modal */
bool app_modal_caret(void);
#endif
