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
 * The preloader programs the watchdog before U-Boot runs, which clears the
 * status register. It keeps what the register said in its RAM console in
 * SRAM, decoded: whether the watchdog timed out or software reset the
 * system, and which other sources (SPM, thermal, debug) took part.
 *
 * The preloader also passes its boot mode and the reason for a power-on to
 * BL31, which adds them to /chosen of its handoff devicetree. They tell
 * what started a cold boot (power key, charger, RTC alarm) and whether the
 * preloader itself asked for recovery (e.g. after an A/B rollback) or
 * fastboot.
 *
 * Export all of this as the "reboot_mode" and "bootreason" environment
 * variables; the latter uses the names Android expects in
 * androidboot.bootreason.
 */

#include <env.h>
#include <fdtdec.h>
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

/* The preloader's RAM console, and its record of the reset */
#define PL_RAM_CONSOLE_BASE	0x0010ea00
#define PL_RAM_CONSOLE_SIZE	0x540
#define PL_RAM_CONSOLE_SIG	0x43474244	/* "DBGC" */
#define PL_RAM_CONSOLE_OFF_PL	0x04		/* offset of the record */
#define PL_RESET_WDT_HW		BIT(0)		/* the watchdog timed out */
#define PL_RESET_WDT_SW		BIT(1)		/* software reset the system */
#define PL_RESET_WDT_IRQ	BIT(2)		/* ... after its interrupt */
#define PL_RESET_OTHERS		GENMASK(31, 3)	/* SPM, thermal, debug, ... */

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

/* Values of BOOT_TAG_BOOT_MODE (mediatek,boot-mode) */
#define PL_BOOT_MODE_RECOVERY	2
#define PL_BOOT_MODE_FASTBOOT	99

/* Values of BOOT_TAG_BOOT_REASON (mediatek,boot-reason) for a cold boot */
static const char *const mt6765_power_on_reasons[] = {
	[0] = "cold,powerkey",
	[1] = "cold,charger",
	[2] = "cold,rtc",
};

/* BOOT_TAG_BOOT_REASON values for a reset by the watchdog */
#define PL_BOOT_REASON_WDT		3
#define PL_BOOT_REASON_WDT_BYPASS_PWK	4

/*
 * The cause of the last reset that the preloader read from the status
 * register, or a negative value if its RAM console holds none.
 */
static long mt6765_pl_reset_status(void)
{
	void __iomem *rc;
	u32 sig, off;
	long status = -1;

	rc = map_sysmem(PL_RAM_CONSOLE_BASE, PL_RAM_CONSOLE_SIZE);
	sig = readl(rc);
	off = readl(rc + PL_RAM_CONSOLE_OFF_PL);
	if (sig == PL_RAM_CONSOLE_SIG && off >= 8 &&
	    off <= PL_RAM_CONSOLE_SIZE - sizeof(u32) && IS_ALIGNED(off, 4))
		status = readl(rc + off);
	unmap_sysmem(rc);

	return status;
}

void mt6765_read_reset_status(const void *blob)
{
	const char *mode = NULL;
	char reason[32];
	u32 status, nonrst2, val;
	long pl_status;
	int chosen = -1, pl_mode = -1, pl_reason = -1;
	fdt_addr_t addr;
	void __iomem *base;
	ofnode node;

	if (blob)
		chosen = fdt_path_offset(blob, "/chosen");
	if (chosen >= 0) {
		pl_mode = fdtdec_get_int(blob, chosen, "mediatek,boot-mode", -1);
		pl_reason = fdtdec_get_int(blob, chosen, "mediatek,boot-reason",
					   -1);
	}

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

	if (!mode && pl_mode == PL_BOOT_MODE_RECOVERY)
		mode = "recovery";
	else if (!mode && pl_mode == PL_BOOT_MODE_FASTBOOT)
		mode = "bootloader";

	/*
	 * The register only still holds the cause if nothing has programmed
	 * the watchdog since the reset; the preloader has, so take the cause
	 * it recorded.
	 */
	pl_status = status ? -1 : mt6765_pl_reset_status();
	if (pl_status > 0 && !(pl_status & PL_RESET_OTHERS)) {
		/* As the preloader does, a software reset wins */
		if (pl_status & PL_RESET_WDT_SW)
			status = RGU_STATUS_SW_WDT;
		else
			status = RGU_STATUS_HW_WDT;
	}

	if (pl_status > 0 && pl_status & PL_RESET_OTHERS)
		/* Another unit reset the system through the TOPRGU */
		strlcpy(reason, "hard", sizeof(reason));
	else if (status & RGU_STATUS_HW_WDT)
		strlcpy(reason, "watchdog", sizeof(reason));
	else if (status & RGU_STATUS_SW_WDT && mode)
		snprintf(reason, sizeof(reason), "reboot,%s", mode);
	else if (status & RGU_STATUS_SW_WDT)
		strlcpy(reason, "reboot", sizeof(reason));
	else if (!status && pl_status < 0 &&
		 (pl_reason == PL_BOOT_REASON_WDT ||
		  pl_reason == PL_BOOT_REASON_WDT_BYPASS_PWK))
		/* The watchdog reset the system, without telling why */
		strlcpy(reason, "warm", sizeof(reason));
	else if (!status && pl_reason >= 0 &&
		 pl_reason < ARRAY_SIZE(mt6765_power_on_reasons) &&
		 mt6765_power_on_reasons[pl_reason])
		strlcpy(reason, mt6765_power_on_reasons[pl_reason],
			sizeof(reason));
	else if (!status)
		strlcpy(reason, "cold", sizeof(reason));
	else
		strlcpy(reason, "hard", sizeof(reason));

	log_debug("RGU status %#x (preloader %#lx), reboot mode %u, preloader mode %d reason %d: %s\n",
		  status, pl_status, val, pl_mode, pl_reason, reason);

	if (mode)
		env_set("reboot_mode", mode);
	env_set("bootreason", reason);
}
