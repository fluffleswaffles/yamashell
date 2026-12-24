// SPDX-License-Identifier: GPL-2.0-only
#ifndef FONT_H
#define FONT_H
#include <stdbool.h>
#include <stdint.h>
#include <ft2build.h>
#include FT_FREETYPE_H

enum{F_TEXT,F_LIGHT,F_ICON,F_COUNT};
#define FONT_PATH 480
struct fonts{
	FT_Library ft;
	FT_Face face[F_COUNT],spare[F_COUNT];
	float fit[F_COUNT];
	char conf[F_COUNT][FONT_PATH];
};
/* also after a change of the settings */
bool fonts_load(struct fonts *f);
/* rendered, px tall; NULL without any face */
FT_GlyphSlot fonts_glyph(struct fonts *f,int face,uint32_t cp,int px);
void fonts_free(struct fonts *f);

struct font_entry{char *path,*family,*style;};
int fonts_scan(struct font_entry **out);
void fonts_scan_free(struct font_entry *list,int n);
#endif
