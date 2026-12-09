// SPDX-License-Identifier: GPL-2.0
/*
 * MT6765 reset status
 *
 * The top reset generation unit (TOPRGU, which also holds the watchdog)
 * latches the cause of the last reset in its status register. Linux leaves
 * the requested reboot mode ("reboot bootloader", "reboot recovery", ...) in
 * the low bits of the non-resettable register NONRST2, through the
 * syscon-reboot-mode node of the vendor devicetree. The bootloader is
 * expected to consume and clear that value, as LK did.
 *
 * Export both as the "reboot_mode" and "bootreason" environment variables;
 * the latter uses the names Android expects in androidboot.bootreason.
 */

#include <env.h>
#include <log.h>
#include <mapmem.h>
#include <asm/io.h>
#include <dm/ofnode.h>
#include <linux/bitfield.h>
#include <linux/bitops.h>
#include <linux/kernel.h>
#include "mt6765.h"

#define RGU_STATUS		0x0c
#define  RGU_STATUS_HW_WDT	BIT(31)
#define  RGU_STATUS_SW_WDT	BIT(30)
#define RGU_NONRST2		0x24
#define  RGU_NONRST2_BOOT_MODE	GENMASK(3, 0)

/* Same names as the mode-* properties of the vendor reboot-mode node */
static const char *const mt6765_reboot_modes[] = {
	[1] = "charger",
	[2] = "recovery",
	[3] = "bootloader",
	[4] = "dm-verity-dev-corrupt",
	[5] = "kpoc",
	[6] = "ddr-reserve",
	[7] = "meta",
	[8] = "rpmbpk",
};

void mt6765_read_reset_status(void)
{
	const char *mode = NULL;
	char reason[32];
	u32 status, nonrst2, val;
	fdt_addr_t addr;
	void __iomem *base;
	ofnode node;

	node = ofnode_by_compatible(ofnode_null(), "mediatek,mt6765-wdt");
	addr = ofnode_get_addr(node);
	if (addr == FDT_ADDR_T_NONE)
		return;

	base = map_sysmem(addr, 0);
	status = readl(base + RGU_STATUS);
	nonrst2 = readl(base + RGU_NONRST2);

	val = FIELD_GET(RGU_NONRST2_BOOT_MODE, nonrst2);
	if (val) {
		/* Consume the request, so that it only applies once */
		writel(nonrst2 & ~RGU_NONRST2_BOOT_MODE, base + RGU_NONRST2);
		if (val < ARRAY_SIZE(mt6765_reboot_modes))
			mode = mt6765_reboot_modes[val];
	}
	unmap_sysmem(base);

	if (status & RGU_STATUS_HW_WDT)
		strlcpy(reason, "watchdog", sizeof(reason));
	else if (status & RGU_STATUS_SW_WDT && mode)
		snprintf(reason, sizeof(reason), "reboot,%s", mode);
	else if (status & RGU_STATUS_SW_WDT)
		strlcpy(reason, "reboot", sizeof(reason));
	else if (!status)
		strlcpy(reason, "cold", sizeof(reason));
	else
		strlcpy(reason, "hard", sizeof(reason));

	log_debug("RGU status %#x, reboot mode %u: %s\n", status, val, reason);

	if (mode)
		env_set("reboot_mode", mode);
	env_set("bootreason", reason);
}
