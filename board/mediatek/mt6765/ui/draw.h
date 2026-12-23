/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Drawing of the boot screens into an XRGB8888 frame buffer
 */

#ifndef _MT6765_UI_DRAW_H
#define _MT6765_UI_DRAW_H

#include <linux/types.h>

#define UI_WIDTH		480
#define UI_HEIGHT		854

/* colours of the logo, and tones that go with it */
#define UI_TEAL			0x4fd6c8
#define UI_WHITE		0xf5f3ef
#define UI_GREY			0x8a9499
#define UI_LINE			0x1f282c
#define UI_AMBER		0xf0b45a
#define UI_RED			0xf07167

/* the wave of the logo */
#define UI_WAVE_X		105
#define UI_WAVE_WIDTH		270
#define UI_WAVE_HEIGHT		68
#define UI_WAVE_STEPS		1024

enum ui_font {
	UI_FONT_SMALL,
	UI_FONT_MEDIUM,
	UI_FONT_LARGE,
	UI_FONT_COUNT,
};

enum ui_align {
	UI_LEFT,
	UI_CENTER,
	UI_RIGHT,
};

/**
 * struct ui_canvas - where to draw
 * @fb: frame buffer, UI_WIDTH x UI_HEIGHT pixels or more
 * @stride: pixels from one line to the next
 */
struct ui_canvas {
	u32 *fb;
	u32 stride;
};

/**
 * ui_assets_init() - set the pictures and the glyphs to draw with
 * @data: contents of assets.bin.gz, unpacked and aligned to 4 bytes
 * @size: size of @data
 * Return: 0, or -EINVAL if @data is not valid
 */
int ui_assets_init(const void *data, size_t size);

/* Fill the screen with the logo */
void ui_draw_splash(const struct ui_canvas *c);

/* Fill a rectangle with the background of the logo */
void ui_draw_background(const struct ui_canvas *c, int x, int y, int w, int h);

/**
 * ui_draw_wave() - draw the wave of the logo, and the background around it
 * @c: where to draw
 * @cy: vertical centre
 * @phase: how far it has moved, in UI_WAVE_STEPS per period
 */
void ui_draw_wave(const struct ui_canvas *c, int cy, u32 phase);

/* Draw the name of the product, centred, with its top at @y */
void ui_draw_wordmark(const struct ui_canvas *c, int y);

/* Blend a rectangle with round corners of radius @r onto the screen */
void ui_draw_box(const struct ui_canvas *c, int x, int y, int w, int h, int r,
		 u32 rgb, u32 alpha);

/* Width of a text in pixels */
int ui_text_width(enum ui_font font, const char *text);

/* Height of a line of text in pixels */
int ui_text_height(enum ui_font font);

/**
 * ui_draw_text() - draw a line of text
 * @c: where to draw
 * @font: size of the text
 * @x: left end, centre or right end, depending on @align
 * @y: top of the line
 * @align: what @x is
 * @max_width: cut the text to this width, ending it with "..."
 * @rgb: colour
 * @text: ASCII text
 */
void ui_draw_text(const struct ui_canvas *c, enum ui_font font, int x, int y,
		  enum ui_align align, int max_width, u32 rgb,
		  const char *text);

#endif
