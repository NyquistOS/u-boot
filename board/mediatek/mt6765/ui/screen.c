// SPDX-License-Identifier: GPL-2.0
/*
 * Layout of the boot screens: the logo, a title, a status, details and a menu
 */

#include <linux/kernel.h>
#include "screen.h"

#define MARGIN			44
#define INNER_WIDTH		(UI_WIDTH - 2 * MARGIN)

#define WAVE_CY			96
#define WORDMARK_Y		152
#define TITLE_Y			224
#define STATUS_Y		274
#define PROGRESS_Y		318
#define PROGRESS_HEIGHT		6
#define ROWS_Y			352
#define ROW_HEIGHT		36
#define ITEM_HEIGHT		52
#define ITEM_GAP		4
#define ITEMS_BOTTOM		792
#define HINT_Y			808

int ui_screen_item_count(const struct ui_screen *s)
{
	int n = 0;

	while (n < UI_MAX_ITEMS && s->items[n])
		n++;

	return n;
}

void ui_screen_draw_wave(const struct ui_canvas *c, u32 phase)
{
	ui_draw_wave(c, WAVE_CY, phase);
}

void ui_screen_draw_status(const struct ui_canvas *c, const struct ui_screen *s)
{
	ui_draw_background(c, 0, STATUS_Y, UI_WIDTH,
			   ui_text_height(UI_FONT_MEDIUM));
	ui_draw_text(c, UI_FONT_MEDIUM, UI_WIDTH / 2, STATUS_Y, UI_CENTER,
		     INNER_WIDTH, s->status_rgb, s->status);
}

void ui_screen_draw_progress(const struct ui_canvas *c,
			     const struct ui_screen *s)
{
	int done;

	ui_draw_background(c, MARGIN, PROGRESS_Y, INNER_WIDTH, PROGRESS_HEIGHT);
	if (s->progress < 0)
		return;

	ui_draw_box(c, MARGIN, PROGRESS_Y, INNER_WIDTH, PROGRESS_HEIGHT,
		    PROGRESS_HEIGHT / 2, UI_LINE, 255);
	done = min(s->progress, 1000) * INNER_WIDTH / 1000;
	ui_draw_box(c, MARGIN, PROGRESS_Y, max(done, PROGRESS_HEIGHT),
		    PROGRESS_HEIGHT, PROGRESS_HEIGHT / 2, UI_TEAL, 255);
}

void ui_screen_draw_rows(const struct ui_canvas *c, const struct ui_screen *s)
{
	int i, y = ROWS_Y;
	int pad = (ROW_HEIGHT - ui_text_height(UI_FONT_SMALL)) / 2;

	for (i = 0; i < UI_MAX_ROWS && s->rows[i].label; i++) {
		const struct ui_row *row = &s->rows[i];
		int left = ui_text_width(UI_FONT_SMALL, row->label) + 24;

		ui_draw_background(c, MARGIN, y, INNER_WIDTH, ROW_HEIGHT);
		if (i)
			ui_draw_box(c, MARGIN, y, INNER_WIDTH, 1, 0, UI_LINE,
				    255);
		ui_draw_text(c, UI_FONT_SMALL, MARGIN, y + pad, UI_LEFT,
			     INNER_WIDTH, UI_GREY, row->label);
		ui_draw_text(c, UI_FONT_SMALL, UI_WIDTH - MARGIN, y + pad,
			     UI_RIGHT, INNER_WIDTH - left, row->rgb,
			     row->value);
		y += ROW_HEIGHT;
	}
}

void ui_screen_draw_items(const struct ui_canvas *c, const struct ui_screen *s)
{
	int i, n = ui_screen_item_count(s);
	int y = ITEMS_BOTTOM - n * ITEM_HEIGHT - (n - 1) * ITEM_GAP;
	int pad = (ITEM_HEIGHT - ui_text_height(UI_FONT_MEDIUM)) / 2;

	for (i = 0; i < n; i++) {
		bool selected = i == s->selected;

		ui_draw_background(c, MARGIN, y, INNER_WIDTH, ITEM_HEIGHT);
		if (selected)
			ui_draw_box(c, MARGIN, y, INNER_WIDTH, ITEM_HEIGHT, 14,
				    UI_TEAL, 40);
		ui_draw_text(c, UI_FONT_MEDIUM, UI_WIDTH / 2, y + pad,
			     UI_CENTER, INNER_WIDTH - 32,
			     selected ? UI_TEAL : UI_WHITE, s->items[i]);
		y += ITEM_HEIGHT + ITEM_GAP;
	}
}

void ui_screen_draw(const struct ui_canvas *c, const struct ui_screen *s,
		    u32 phase)
{
	ui_draw_background(c, 0, 0, UI_WIDTH, UI_HEIGHT);
	ui_screen_draw_wave(c, phase);
	ui_draw_wordmark(c, WORDMARK_Y);
	ui_draw_text(c, UI_FONT_LARGE, UI_WIDTH / 2, TITLE_Y, UI_CENTER,
		     INNER_WIDTH, UI_WHITE, s->title);
	ui_screen_draw_status(c, s);
	ui_screen_draw_progress(c, s);
	ui_screen_draw_rows(c, s);
	ui_screen_draw_items(c, s);
	if (s->hint)
		ui_draw_text(c, UI_FONT_SMALL, UI_WIDTH / 2, HINT_Y, UI_CENTER,
			     INNER_WIDTH, UI_GREY, s->hint);
}
