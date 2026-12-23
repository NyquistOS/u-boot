/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * MediaTek DSI video device
 */

#ifndef _MTK_DSI_H
#define _MTK_DSI_H

struct udevice;

/**
 * mtk_dsi_keep_running() - leave the display on for the OS
 * @dev: the active DSI video device
 *
 * By default the display is turned off when the device is removed before the OS
 * starts. Call this if the OS takes over the running display instead, and knows
 * not to use the memory of the frame buffer.
 */
void mtk_dsi_keep_running(struct udevice *dev);

#endif
