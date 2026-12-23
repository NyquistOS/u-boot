/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Layout of the boot screens: the logo, a title, a status, details and a menu
 */

#ifndef _MT6765_UI_SCREEN_H
#define _MT6765_UI_SCREEN_H

#include "draw.h"

#define UI_MAX_ROWS		6
#define UI_MAX_ITEMS		5
#define UI_TEXT_LEN		64

/**
 * struct ui_screen - contents of a screen
 * @title: what the screen is
 * @status: what is going on, one line
 * @status_rgb: colour of @status
 * @progress: 0 to 1000, or -1 for no progress bar
 * @rows: details, from the top; none if the label is NULL
 * @items: menu, from the top; none if NULL
 * @selected: item under the cursor
 * @hint: how to use the menu
 */
struct ui_screen {
	const char *title;
	char status[UI_TEXT_LEN];
	u32 status_rgb;
	int progress;
	struct ui_row {
		const char *label;
		char value[UI_TEXT_LEN];
		u32 rgb;
	} rows[UI_MAX_ROWS];
	const char *items[UI_MAX_ITEMS];
	int selected;
	const char *hint;
};

/* Draw everything */
void ui_screen_draw(const struct ui_canvas *c, const struct ui_screen *s,
		    u32 phase);

/* Draw a part again after a change */
void ui_screen_draw_wave(const struct ui_canvas *c, u32 phase);
void ui_screen_draw_status(const struct ui_canvas *c, const struct ui_screen *s);
void ui_screen_draw_progress(const struct ui_canvas *c,
			     const struct ui_screen *s);
void ui_screen_draw_rows(const struct ui_canvas *c, const struct ui_screen *s);
void ui_screen_draw_items(const struct ui_canvas *c, const struct ui_screen *s);

/* Number of items in the menu */
int ui_screen_item_count(const struct ui_screen *s);

#endif
