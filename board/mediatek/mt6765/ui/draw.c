// SPDX-License-Identifier: GPL-2.0
/*
 * Drawing of the boot screens into an XRGB8888 frame buffer
 *
 * Everything is integer arithmetic on pictures, tables and glyphs that
 * mkassets.py prepares.
 */

#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include "draw.h"

#define ASSETS_MAGIC		0x53415055	/* "UPAS" */

#define GLYPH_FIRST		0x20
#define GLYPH_LAST		0x7e
#define GLYPH_COUNT		(GLYPH_LAST - GLYPH_FIRST + 1)

/* the curve of the logo, in 1/256 pixels */
#define WAVE_AMPLITUDE		7782		/* 30.4 */
#define WAVE_PERIOD		22477		/* 87.8 */
#define WAVE_HALF_WIDTH		240		/* 0.94 */
#define WAVE_FADE		30		/* pixels, at both ends */

struct ui_picture {
	u32 palette[256];
	u8 pixels[UI_WIDTH * UI_HEIGHT];
};

struct ui_wave_step {
	s16 sine;	/* Q14 */
	u16 distance;	/* to the curve, per vertical distance: Q14 */
};

struct ui_bitmap {
	u32 width;
	u32 height;
	u8 data[];
};

struct ui_glyph {
	u32 offset;	/* of the coverage, one byte per pixel */
	u16 advance;	/* in 1/64 pixels */
	u8 width;
	u8 height;
	s8 x;		/* of the bitmap from the pen */
	s8 y;		/* of the bitmap from the top of the line */
	u16 reserved;
};

struct ui_font_data {
	u32 size;
	u32 ascent;
	u32 height;
	u32 bitmaps_size;
	struct ui_glyph glyphs[GLYPH_COUNT];
	u8 bitmaps[];
};

/* parts of the assets, in order */
struct ui_assets {
	u32 magic;
	u32 count;
	u32 splash;
	u32 background;
	u32 wave;
	u32 wordmark;
	u32 fonts[UI_FONT_COUNT];
};

static const struct ui_picture *splash, *background;
static const struct ui_wave_step *wave;
static const struct ui_bitmap *wordmark;
static const struct ui_font_data *fonts[UI_FONT_COUNT];

int ui_assets_init(const void *data, size_t size)
{
	const struct ui_assets *assets = data;
	int i;

	if (size < sizeof(*assets) || assets->magic != ASSETS_MAGIC ||
	    assets->count != 4 + UI_FONT_COUNT ||
	    assets->fonts[UI_FONT_COUNT - 1] + sizeof(**fonts) > size)
		return -EINVAL;

	splash = data + assets->splash;
	background = data + assets->background;
	wave = data + assets->wave;
	wordmark = data + assets->wordmark;
	for (i = 0; i < UI_FONT_COUNT; i++)
		fonts[i] = data + assets->fonts[i];

	return 0;
}

static u32 blend(u32 bg, u32 fg, u32 alpha)
{
	u32 rb, g;

	alpha += alpha >> 7;	/* 0..255 to 0..256 */
	rb = ((bg & 0xff00ff) * (256 - alpha) + (fg & 0xff00ff) * alpha) >> 8;
	g = ((bg & 0x00ff00) * (256 - alpha) + (fg & 0x00ff00) * alpha) >> 8;

	return (rb & 0xff00ff) | (g & 0x00ff00);
}

static void draw_picture(const struct ui_canvas *c, const struct ui_picture *pic,
			 int x, int y, int w, int h)
{
	int x1 = min(x + w, UI_WIDTH), y1 = min(y + h, UI_HEIGHT);
	int px, py;

	x = max(x, 0);
	for (py = max(y, 0); py < y1; py++) {
		const u8 *src = pic->pixels + py * UI_WIDTH;
		u32 *dst = c->fb + py * c->stride;

		for (px = x; px < x1; px++)
			dst[px] = pic->palette[src[px]];
	}
}

/* Blend a pixel, if it is on the screen */
static void draw_pixel(const struct ui_canvas *c, int x, int y, u32 rgb,
		       u32 alpha)
{
	u32 *dst = c->fb + y * c->stride + x;

	if (alpha && x >= 0 && x < UI_WIDTH && y >= 0 && y < UI_HEIGHT)
		*dst = blend(*dst, rgb, alpha);
}

void ui_draw_splash(const struct ui_canvas *c)
{
	draw_picture(c, splash, 0, 0, UI_WIDTH, UI_HEIGHT);
}

void ui_draw_background(const struct ui_canvas *c, int x, int y, int w, int h)
{
	draw_picture(c, background, x, y, w, h);
}

void ui_draw_wave(const struct ui_canvas *c, int cy, u32 phase)
{
	int x, y, top = cy - UI_WAVE_HEIGHT / 2;

	ui_draw_background(c, UI_WAVE_X, top, UI_WAVE_WIDTH, UI_WAVE_HEIGHT);

	for (x = 0; x < UI_WAVE_WIDTH; x++) {
		u32 step = phase + x * 256 * UI_WAVE_STEPS / WAVE_PERIOD;
		const struct ui_wave_step *s = &wave[step % UI_WAVE_STEPS];
		int curve = cy * 256 - WAVE_AMPLITUDE * s->sine / 16384;
		int edge = min(x + 1, UI_WAVE_WIDTH - x);
		u32 fade = min(edge * 256 / WAVE_FADE, 256);

		for (y = top; y < top + UI_WAVE_HEIGHT; y++) {
			int distance = abs(y * 256 - curve) * s->distance >> 14;
			int cover = WAVE_HALF_WIDTH + 128 - distance;

			cover = clamp(cover, 0, 255);
			draw_pixel(c, UI_WAVE_X + x, y, UI_TEAL,
				   cover * fade >> 8);
		}
	}
}

static void draw_coverage(const struct ui_canvas *c, int x, int y, int w, int h,
			  const u8 *cover, u32 rgb)
{
	int px, py;

	for (py = 0; py < h; py++)
		for (px = 0; px < w; px++)
			draw_pixel(c, x + px, y + py, rgb, *cover++);
}

void ui_draw_wordmark(const struct ui_canvas *c, int y)
{
	int x = (UI_WIDTH - (int)wordmark->width) / 2;

	draw_coverage(c, x, y, wordmark->width, wordmark->height,
		      wordmark->data, UI_WHITE);
}

/* Coverage of a pixel at a distance of dx, dy from the centre of a circle */
static u32 circle_cover(int dx, int dy, int r)
{
	int sx, sy, in = 0;

	/* 4 x 4 samples per pixel, in 1/8 pixels */
	for (sy = 1; sy < 8; sy += 2)
		for (sx = 1; sx < 8; sx += 2) {
			int px = dx * 8 + sx, py = dy * 8 + sy;

			in += px * px + py * py <= r * r * 64;
		}

	return in * 255 / 16;
}

void ui_draw_box(const struct ui_canvas *c, int x, int y, int w, int h, int r,
		 u32 rgb, u32 alpha)
{
	int px, py;

	r = min(r, min(w, h) / 2);
	for (py = 0; py < h; py++) {
		int ey = min(py, h - 1 - py);

		for (px = 0; px < w; px++) {
			int ex = min(px, w - 1 - px);
			u32 cover = 255;

			if (ex < r && ey < r)
				cover = circle_cover(r - 1 - ex, r - 1 - ey, r);
			draw_pixel(c, x + px, y + py, rgb, cover * alpha / 255);
		}
	}
}

static const struct ui_glyph *get_glyph(enum ui_font font, char ch)
{
	unsigned int code = (unsigned char)ch;

	if (code < GLYPH_FIRST || code > GLYPH_LAST)
		code = '?';

	return &fonts[font]->glyphs[code - GLYPH_FIRST];
}

/* Width of the first @len characters, in 1/64 pixels */
static int text_advance(enum ui_font font, const char *text, int len)
{
	int width = 0;

	while (len-- > 0 && *text)
		width += get_glyph(font, *text++)->advance;

	return width;
}

int ui_text_width(enum ui_font font, const char *text)
{
	return DIV_ROUND_UP(text_advance(font, text, strlen(text)), 64);
}

int ui_text_height(enum ui_font font)
{
	return fonts[font]->height;
}

static int draw_glyphs(const struct ui_canvas *c, enum ui_font font, int pen,
		       int y, u32 rgb, const char *text, int len)
{
	while (len-- > 0) {
		const struct ui_glyph *g = get_glyph(font, *text++);

		draw_coverage(c, (pen + 32) / 64 + g->x, y + g->y, g->width,
			      g->height, fonts[font]->bitmaps + g->offset, rgb);
		pen += g->advance;
	}

	return pen;
}

void ui_draw_text(const struct ui_canvas *c, enum ui_font font, int x, int y,
		  enum ui_align align, int max_width, u32 rgb,
		  const char *text)
{
	static const char dots[] = "...";
	int len = strlen(text), full = len, width = ui_text_width(font, text);

	if (width > max_width) {
		int room = max_width - ui_text_width(font, dots);

		while (len && text_advance(font, text, len) > room * 64)
			len--;
		width = DIV_ROUND_UP(text_advance(font, text, len), 64) +
			ui_text_width(font, dots);
	}

	if (align == UI_CENTER)
		x -= width / 2;
	else if (align == UI_RIGHT)
		x -= width;

	x = draw_glyphs(c, font, x * 64, y, rgb, text, len);
	if (len < full)
		draw_glyphs(c, font, x, y, rgb, dots, sizeof(dots) - 1);
}
