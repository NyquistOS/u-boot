// SPDX-License-Identifier: GPL-2.0
/*
 * MT6765 display handover
 *
 * The OS can take over the running display, so that the picture stays on the
 * screen from the bootloader to the first frame of the OS. An OS that can has
 * a disabled simple-framebuffer node in /chosen, with a "display" phandle to
 * the DSI that shows it. Describe the frame buffer there, and reserve its
 * memory for the first overlay, which reads it: the OS then maps it at the same
 * address before it turns on the translation of the overlay's accesses.
 *
 * For any other OS, the display is turned off before it starts.
 */

#include <dm.h>
#include <fdt_support.h>
#include <log.h>
#include <mtk_dsi.h>
#include <stdio.h>
#include <video.h>
#include <dm/uclass-internal.h>
#include <linux/kernel.h>
#include <linux/libfdt.h>
#include <linux/sizes.h>
#include "mt6765.h"

static struct udevice *active_dsi(void)
{
	struct udevice *dev;

	for (uclass_find_first_device(UCLASS_VIDEO, &dev); dev;
	     uclass_find_next_device(&dev))
		if (device_active(dev) &&
		    dev->driver == DM_DRIVER_GET(mtk_dsi))
			return dev;

	return NULL;
}

/* Find the framebuffer node of an OS that takes over the display */
static int handover_node(const void *blob)
{
	int node, dsi;

	fdt_for_each_node_by_compatible(node, blob, -1, "simple-framebuffer") {
		dsi = fdtdec_lookup_phandle(blob, node, "display");
		if (dsi >= 0 && fdtdec_get_is_enabled(blob, dsi))
			return node;
	}

	return -FDT_ERR_NOTFOUND;
}

static int reserve_framebuffer(void *blob, u64 base, u64 size)
{
	u32 overlay, region;
	int parent, node, ret;
	fdt32_t cells[5];
	char name[40];

	node = fdt_node_offset_by_compatible(blob, -1,
					     "mediatek,mt6765-disp-ovl");
	if (node < 0)
		return node;
	overlay = fdt_create_phandle(blob, node);
	if (!overlay)
		return -FDT_ERR_NOPHANDLES;

	parent = fdt_path_offset(blob, "/reserved-memory");
	if (parent < 0)
		return parent;
	if (fdt_address_cells(blob, parent) != 2 ||
	    fdt_size_cells(blob, parent) != 2)
		return -FDT_ERR_BADNCELLS;

	snprintf(name, sizeof(name), "framebuffer@%llx", base);
	node = fdt_add_subnode(blob, parent, name);
	if (node < 0)
		return node;

	cells[0] = cpu_to_fdt32(overlay);
	cells[1] = cpu_to_fdt32(upper_32_bits(base));
	cells[2] = cpu_to_fdt32(lower_32_bits(base));
	cells[3] = cpu_to_fdt32(upper_32_bits(size));
	cells[4] = cpu_to_fdt32(lower_32_bits(size));
	ret = fdt_setprop(blob, node, "reg", &cells[1], 4 * sizeof(*cells));
	if (ret)
		return ret;
	ret = fdt_setprop(blob, node, "iommu-addresses", cells, sizeof(cells));
	if (ret)
		return ret;
	region = fdt_create_phandle(blob, node);
	if (!region)
		return -FDT_ERR_NOPHANDLES;

	node = fdt_node_offset_by_phandle(blob, overlay);
	if (node < 0)
		return node;

	return fdt_setprop_u32(blob, node, "memory-region", region);
}

void mt6765_display_handover(void *blob)
{
	struct udevice *dev = active_dsi();
	struct video_uc_plat *plat;
	struct video_priv *priv;
	int node, ret;

	if (!dev || handover_node(blob) < 0)
		return;

	plat = dev_get_uclass_plat(dev);
	priv = dev_get_uclass_priv(dev);
	if (priv->bpix != VIDEO_BPP32)
		return;

	ret = reserve_framebuffer(blob, plat->base,
				  ALIGN(priv->line_length * priv->ysize, SZ_4K));
	if (ret) {
		log_err("Cannot reserve the frame buffer: %s\n",
			fdt_strerror(ret));
		return;
	}

	/* enable the node last: without it, the OS starts from scratch */
	node = handover_node(blob);
	ret = node < 0 ? node :
	      fdt_setup_simplefb_node(blob, node, plat->base, priv->xsize,
				      priv->ysize, priv->line_length,
				      "x8r8g8b8");
	if (ret) {
		log_err("Cannot describe the frame buffer: %s\n",
			fdt_strerror(ret));
		return;
	}

	mtk_dsi_keep_running(dev);
}
