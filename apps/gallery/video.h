// SPDX-License-Identifier: GPL-2.0-only
#ifndef VIDEO_H
#define VIDEO_H
#include <stdbool.h>
#include <stdint.h>

/* w*h rgb of the first picture, cropped to cover; seconds its length */
unsigned char *video_still(const char *path,int w,int h,double *seconds);

struct player;
struct player_state{
	bool ready,failed,playing,ended;
	int width,height,shown;		/* shown: pictures in the last second */
	double at,length,fps;
	bool hardware;
};
/* a thread that decodes; wake is called on it when there is something new. it shows the first picture and waits */
struct player *player_open(const char *path,void (*wake)(void));
void player_close(struct player *p);
void player_play(struct player *p,bool on);
void player_seek(struct player *p,double seconds);
/* every picture, however slow, instead of keeping the time */
void player_all(struct player *p,bool on);
void player_state(struct player *p,struct player_state *s);
/* where the hardware puts its picture, above the page: x, y, width, height in pixels, NULL hides it.
 * false: there is none on the screen, player_picture is what to paint */
bool player_show(struct player *p,const int px[4]);
/* the decoder goes back (the camera needs it); the next play takes it again */
void player_release(struct player *p);
/* the newest picture, RGB565, the same buffer until close; NULL before the first. serial changes with it */
const uint16_t *player_picture(struct player *p,int *w,int *h,uint32_t *serial);
#endif
