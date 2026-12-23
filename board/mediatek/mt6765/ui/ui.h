/* SPDX-License-Identifier: GPL-2.0 */

#ifndef _MT6765_UI_H
#define _MT6765_UI_H

#include <linux/kconfig.h>

/**
 * mt6765_ui_init() - turn the display on with the logo
 *
 * Fastboot shows its screen from then on, and the "bootui" command works.
 */
#if IS_ENABLED(CONFIG_VIDEO)
void mt6765_ui_init(void);
#else
static inline void mt6765_ui_init(void) {}
#endif

#endif
