// SPDX-License-Identifier: GPL-2.0
/*
 * Board support for MT6765 based Android devices
 */

#include <blk.h>
#include <memalign.h>
#include <env.h>
#include <init.h>
#include <mmc.h>
#include <part.h>
#include <stdio.h>
#include <asm/gpio.h>
#include <dm/ofnode.h>
#include <linux/ctype.h>

/*
 * The factory stores the serial number in the proinfo partition of the
 * eMMC, after the barcode (64 bytes), two IMEIs (40 bytes) and the
 * Bluetooth and WiFi MAC addresses (6 bytes each), as MediaTek's LK
 * expects it.
 */
#define PROINFO_SERIALNO_OFFSET		116
#define PROINFO_SERIALNO_LEN		19

static int serialno_from_proinfo(struct blk_desc *desc, char *serialno)
{
	ALLOC_CACHE_ALIGN_BUFFER(u8, buf, 512);
	struct disk_partition part;
	int i;

	if (desc->blksz != 512 ||
	    part_get_info_by_name(desc, "proinfo", &part) < 0)
		return -ENOENT;

	if (blk_dread(desc, part.start, 1, buf) != 1)
		return -EIO;

	for (i = 0; i < PROINFO_SERIALNO_LEN; i++) {
		if (!isalnum(buf[PROINFO_SERIALNO_OFFSET + i]))
			break;
		serialno[i] = buf[PROINFO_SERIALNO_OFFSET + i];
	}
	serialno[i] = '\0';

	return i ? 0 : -ENODATA;
}

/* Fall back to the manufacturer ID and serial number of the eMMC */
static void serialno_from_cid(struct mmc *mmc, char *serialno)
{
	sprintf(serialno, "%02x%08x", mmc->cid[0] >> 24,
		(mmc->cid[2] << 16) | (mmc->cid[3] >> 16));
}

/*
 * Read the board ID from the straps listed in the board-id-gpios property
 * of /config, most significant bit first, and select the DTBO entry with
 * that id, as MediaTek's LK does.
 */
static void board_id_setup(void)
{
	struct gpio_desc gpios[4];
	int i, count, id = 0;

	if (env_get("adtbo_id"))
		return;

	count = gpio_request_list_by_name_nodev(ofnode_path("/config"),
						"board-id-gpios", gpios,
						ARRAY_SIZE(gpios), GPIOD_IS_IN);
	if (count <= 0)
		return;

	for (i = 0; i < count; i++)
		id = id << 1 | (dm_gpio_get_value(&gpios[i]) > 0);
	gpio_free_list_nodev(gpios, count);

	env_set_hex("adtbo_id", id);
}

int misc_init_r(void)
{
	char serialno[PROINFO_SERIALNO_LEN + 1];
	struct mmc *mmc;

	board_id_setup();

	if (env_get("serial#"))
		return 0;

	mmc = find_mmc_device(0);
	if (!mmc || mmc_init(mmc))
		return 0;

	if (serialno_from_proinfo(mmc_get_blk_desc(mmc), serialno))
		serialno_from_cid(mmc, serialno);

	env_set("serial#", serialno);

	return 0;
}
