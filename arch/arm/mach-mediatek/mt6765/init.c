// SPDX-License-Identifier: GPL-2.0
/*
 * MediaTek MT6765 SoC support
 *
 * U-Boot runs as BL33 after TF-A BL31 on this SoC. DRAM is sized and secure
 * memory is carved out by the MediaTek preloader, so only the earlier boot
 * stages know the memory layout. BL31 passes it on in a small devicetree
 * whose address is in x0 at entry: a /memory node with the DRAM banks and a
 * /reserved-memory node with the regions the OS must not use. Use it to size
 * DRAM, to keep U-Boot clear of the reserved regions and to forward them to
 * the OS devicetree. The blob itself is not reserved, so everything needed
 * from it is copied before U-Boot starts loading images.
 */

#include <bootm.h>
#include <dm.h>
#include <fdt_support.h>
#include <fdtdec.h>
#include <init.h>
#include <lmb.h>
#include <log.h>
#include <malloc.h>
#include <memtop.h>
#include <stdio.h>
#include <video.h>
#include <asm/global_data.h>
#include <asm/io.h>
#include <asm/system.h>
#include <dm/uclass-internal.h>
#include <linux/bitops.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/libfdt.h>
#include <linux/sizes.h>
#include <linux/string.h>
#include "mt6765.h"

DECLARE_GLOBAL_DATA_PTR;

/*
 * Room needed below the relocation address: U-Boot itself, the malloc arena
 * and the board info, global data, devicetree and stack reserved below it.
 * The frame buffers, reserved above U-Boot, come on top of this.
 */
#define MT6765_RELOC_SIZE(mon_len)					\
	(ALIGN((mon_len), SZ_1M) + CONFIG_SYS_MALLOC_LEN + SZ_16M)

struct mt6765_rsv_region {
	char name[32];
	char compatible[64];
	struct fdt_memory mem;
	bool no_map;
};

static struct mt6765_rsv_region *rsv_regions;
static int num_rsv_regions;

/* Hand BL31 what it needs from the bootloader, right before the OS starts */
void arch_preboot_os(void)
{
	mt6765_spm_fw_handoff();
	mt6765_boot_info_handoff();
}

static const void *mt6765_handoff_fdt(void)
{
	phys_addr_t addr = get_prev_bl_fdt_addr();

	if (addr < CONFIG_MTK_MEM_MAP_DDR_BASE_PHY ||
	    addr >= CONFIG_MTK_MEM_MAP_DDR_BASE_PHY + CONFIG_MTK_MEM_MAP_DDR_SIZE)
		return NULL;

	if (fdt_check_header((void *)addr))
		return NULL;

	return (const void *)addr;
}

static int mt6765_memory_node(const void *blob)
{
	return fdt_node_offset_by_prop_value(blob, -1, "device_type",
					     "memory", sizeof("memory"));
}

int dram_init(void)
{
	const void *blob = mt6765_handoff_fdt();
	struct fdt_resource res;
	phys_addr_t start = -1, end = 0;
	int i, node;

	if (!blob) {
		log_warning("No memory layout from BL31, using the U-Boot devicetree\n");
		return fdtdec_setup_mem_size_base();
	}

	node = mt6765_memory_node(blob);
	if (node < 0)
		return -EINVAL;

	/* One entry per DRAM rank; the ranks are contiguous */
	for (i = 0; !fdt_get_resource(blob, node, "reg", i, &res); i++) {
		start = min_t(phys_addr_t, start, res.start);
		end = max_t(phys_addr_t, end, res.end + 1);
	}
	if (!i)
		return -EINVAL;

	gd->ram_base = start;
	gd->ram_size = end - start;

	return 0;
}

int dram_init_banksize(void)
{
	const void *blob = mt6765_handoff_fdt();
	struct fdt_resource res;
	int bank, node;

	if (!blob)
		return fdtdec_setup_memory_banksize();

	node = mt6765_memory_node(blob);
	if (node < 0)
		return -EINVAL;

	for (bank = 0; bank < CONFIG_NR_DRAM_BANKS; bank++) {
		if (fdt_get_resource(blob, node, "reg", bank, &res))
			break;

		gd->dram[bank].start = res.start;
		gd->dram[bank].size = fdt_resource_size(&res);
	}

	return 0;
}

/* Room the video devices bound so far will reserve for their frame buffers */
static phys_size_t mt6765_video_size(void)
{
	struct video_uc_plat *plat;
	phys_size_t size = 0;
	struct udevice *dev;

	if (!IS_ENABLED(CONFIG_VIDEO))
		return 0;

	for (uclass_find_first_device(UCLASS_VIDEO, &dev); dev;
	     uclass_find_next_device(&dev)) {
		plat = dev_get_uclass_plat(dev);
		size += ALIGN(plat->size, plat->align ?: SZ_1M) +
			(plat->align ?: SZ_1M);
	}

	return size;
}

phys_addr_t board_get_usable_ram_top(phys_size_t total_size)
{
	const void *blob = mt6765_handoff_fdt();
	phys_size_t size = MT6765_RELOC_SIZE(total_size) + mt6765_video_size();
	phys_addr_t ram_top, base;

	/* MSDC and MUSB DMA cannot reach above 4 GiB */
	ram_top = min_t(phys_addr_t, gd->ram_top, SZ_4G);
	if (!blob)
		return ram_top;

	/* Find the highest window clear of /memreserve/ and /reserved-memory */
	base = get_mem_top(gd->ram_base, ram_top - gd->ram_base, size,
			   (void *)blob);
	if (!base)
		panic("No room for U-Boot outside the reserved memory\n");

	return base + size;
}

/*
 * Keep LMB from handing out a reserved region. LMB already reserves all
 * memory above ram_top as no-overwrite (LMB_LIMIT_DMA_BELOW_RAM_TOP), and a
 * no-map reservation cannot overlap that, so only the part below ram_top is
 * reserved here.
 */
static void mt6765_lmb_reserve(const char *name, phys_addr_t start,
			       phys_size_t size)
{
	phys_addr_t addr = start;

	if (start >= gd->ram_top)
		return;
	size = min_t(phys_size_t, size, gd->ram_top - start);

	if (lmb_alloc_mem(LMB_MEM_ALLOC_ADDR, 0, &addr, size, LMB_NOMAP))
		log_warning("Cannot reserve %s at %pap\n", name, &start);
}

/*
 * Copy the reserved regions out of the BL31 devicetree, which nothing
 * protects once U-Boot starts loading images, and reserve them in LMB.
 * /memreserve/ entries only protect the handoff data while U-Boot runs and
 * are not passed on to the OS.
 */
int arch_misc_init(void)
{
	const void *blob = mt6765_handoff_fdt();
	struct mt6765_rsv_region *rgn;
	struct fdt_resource res;
	int i, num, parent, node;
	const char *str;
	u64 base, size;

	mt6765_read_reset_status(blob);

	if (!blob)
		return 0;

	num = fdt_num_mem_rsv(blob);
	for (i = 0; i < num; i++) {
		if (fdt_get_mem_rsv(blob, i, &base, &size) || !size)
			continue;

		mt6765_lmb_reserve("/memreserve/ entry", base, size);
	}

	parent = fdt_path_offset(blob, "/reserved-memory");
	if (parent < 0)
		return 0;

	num = 0;
	fdt_for_each_subnode(node, blob, parent)
		num++;

	rsv_regions = calloc(num, sizeof(*rsv_regions));
	if (!rsv_regions)
		return -ENOMEM;

	fdt_for_each_subnode(node, blob, parent) {
		if (!fdtdec_get_is_enabled(blob, node) ||
		    fdt_get_resource(blob, node, "reg", 0, &res))
			continue;

		rgn = &rsv_regions[num_rsv_regions++];
		rgn->mem.start = res.start;
		rgn->mem.end = res.end;
		rgn->no_map = fdt_getprop(blob, node, "no-map", NULL);

		/* fdtdec_add_reserved_memory() adds the unit address back */
		str = fdt_get_name(blob, node, NULL);
		snprintf(rgn->name, sizeof(rgn->name), "%.*s",
			 (int)strcspn(str, "@"), str);

		str = fdt_getprop(blob, node, "compatible", NULL);
		if (str)
			strlcpy(rgn->compatible, str, sizeof(rgn->compatible));

		mt6765_lmb_reserve(rgn->name, res.start, fdt_resource_size(&res));
	}

	return 0;
}

/*
 * The MSDC0 pins have two pinouts, selected by a pin trap that the SoC latches
 * at reset: with trap bits 14:13 clear the pads carry MSDC0 in GPIO mode 2,
 * with the data lines in a different order than in mode 1. The preloader
 * reads the trap to pick the mode, but Linux cannot, so MediaTek's LK
 * rewrites the pinctrl-names of the first MT6765 MMC node for it: a node with
 * six states lists the mode 1 pinout in states 0-2 and the mode 2 pinout in
 * states 3-5, and LK swaps the two halves of the names when the trap selects
 * mode 2. Do the same, so "default" always names the pinout in use. Unlike
 * LK, leave a node with any other number of states alone.
 */
#define MT6765_MSDC0_TRAP		0x100056f0
#define MT6765_MSDC0_TRAP_MODE1		GENMASK(14, 13)
#define MT6765_MSDC0_BASE		0x11230000
#define MT6765_MSDC0_PINCTRL_STATES	6

static int mt6765_fixup_msdc0_pinctrl(void *blob)
{
	const int half = MT6765_MSDC0_PINCTRL_STATES / 2;
	struct fdt_resource res;
	const char *names;
	char *swapped, *p;
	int node, len, ret, i;

	if (readl(MT6765_MSDC0_TRAP) & MT6765_MSDC0_TRAP_MODE1)
		return 0;

	fdt_for_each_node_by_compatible(node, blob, -1, "mediatek,mt6765-mmc") {
		if (!fdt_get_resource(blob, node, "reg", 0, &res) &&
		    res.start == MT6765_MSDC0_BASE)
			break;
	}
	if (node < 0)
		return 0;

	names = fdt_getprop(blob, node, "pinctrl-names", &len);
	if (!names ||
	    fdt_stringlist_count(blob, node, "pinctrl-names") !=
	    MT6765_MSDC0_PINCTRL_STATES) {
		log_warning("MSDC0 pins in mode 2, but the OS devicetree has no mode 2 pinctrl states\n");
		return 0;
	}

	swapped = malloc(len);
	if (!swapped)
		return -ENOMEM;

	p = swapped;
	for (i = 0; i < MT6765_MSDC0_PINCTRL_STATES; i++) {
		const char *name = fdt_stringlist_get(blob, node,
						      "pinctrl-names",
						      (i + half) %
						      MT6765_MSDC0_PINCTRL_STATES,
						      NULL);

		strcpy(p, name);
		p += strlen(name) + 1;
	}

	ret = fdt_setprop(blob, node, "pinctrl-names", swapped, len);
	free(swapped);
	if (ret) {
		log_err("Cannot set the MSDC0 pinctrl-names: %s\n",
			fdt_strerror(ret));
		return -EINVAL;
	}

	return 0;
}

int ft_system_setup(void *blob, struct bd_info *bd)
{
	const struct mt6765_rsv_region *rgn;
	const char *compatible;
	int i, ret;

	ret = mt6765_fixup_msdc0_pinctrl(blob);
	if (ret)
		return ret;

	for (i = 0; i < num_rsv_regions; i++) {
		rgn = &rsv_regions[i];
		compatible = rgn->compatible;

		ret = fdtdec_add_reserved_memory(blob, rgn->name, &rgn->mem,
						 &compatible,
						 compatible[0] ? 1 : 0, NULL,
						 rgn->no_map ?
						 FDTDEC_RESERVED_MEMORY_NO_MAP : 0);
		if (ret < 0) {
			log_err("Cannot add reserved-memory %s: %s\n",
				rgn->name, fdt_strerror(ret));
			return ret;
		}
	}

	mt6765_display_handover(blob);

	return 0;
}

void reset_cpu(void)
{
	psci_system_reset();
}

int print_cpuinfo(void)
{
	printf("CPU:   MediaTek MT6765\n");

	return 0;
}
