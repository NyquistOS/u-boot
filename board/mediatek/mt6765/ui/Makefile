# SPDX-License-Identifier: GPL-2.0

obj-y	+= assets.o draw.o screen.o ui.o

$(obj)/assets.o: $(src)/assets.bin.gz
AFLAGS_assets.o := -DUI_ASSETS_FILE=\"$(srctree)/$(src)/assets.bin.gz\"
