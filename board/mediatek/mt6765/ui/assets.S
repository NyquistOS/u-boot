/* SPDX-License-Identifier: GPL-2.0 */

.section .rodata.ui_assets, "a"
.balign 16
.global ui_assets_gz
ui_assets_gz:
.incbin UI_ASSETS_FILE
.global ui_assets_gz_end
ui_assets_gz_end:
