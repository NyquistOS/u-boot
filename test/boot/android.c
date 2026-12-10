// SPDX-License-Identifier: GPL-2.0+
/*
 * Tests for the Android boot image handling
 */

#include <android_image.h>
#include <env.h>
#include <image.h>
#include <mapmem.h>
#include <test/ut.h>
#include "bootstd_common.h"

#define TEST_PAGE_SIZE		4096
#define TEST_BOOT_ADDR		0x1000000
#define TEST_VENDOR_BOOT_ADDR	0x1100000
#define TEST_RAMDISK_ADDR	0x1200000

static const char test_vendor_ramdisk[] = "vendor ramdisk";
static const char test_boot_ramdisk[] = "boot ramdisk";
static const char test_bootconfig[] = "androidboot.hardware=sandbox\n";

/*
 * Create a version 4 boot image and vendor boot image in memory, the vendor
 * boot image with a bootconfig section if @bootconfig is set
 */
static void android_test_setup(bool bootconfig)
{
	struct andr_vnd_boot_img_hdr *vhdr;
	struct andr_boot_img_hdr_v3 *hdr;
	char *vendor_boot, *pos;

	hdr = map_sysmem(TEST_BOOT_ADDR, 2 * TEST_PAGE_SIZE);
	memset(hdr, '\0', 2 * TEST_PAGE_SIZE);
	memcpy(hdr->magic, ANDR_BOOT_MAGIC, ANDR_BOOT_MAGIC_SIZE);
	hdr->ramdisk_size = sizeof(test_boot_ramdisk) - 1;
	hdr->header_size = sizeof(*hdr);
	hdr->header_version = 4;
	memcpy((char *)hdr + TEST_PAGE_SIZE, test_boot_ramdisk,
	       hdr->ramdisk_size);
	unmap_sysmem(hdr);

	vendor_boot = map_sysmem(TEST_VENDOR_BOOT_ADDR, 4 * TEST_PAGE_SIZE);
	memset(vendor_boot, '\0', 4 * TEST_PAGE_SIZE);
	vhdr = (struct andr_vnd_boot_img_hdr *)vendor_boot;
	memcpy(vhdr->magic, VENDOR_BOOT_MAGIC,
	       ANDR_VENDOR_BOOT_MAGIC_SIZE);
	vhdr->header_version = 4;
	vhdr->page_size = TEST_PAGE_SIZE;
	vhdr->ramdisk_addr = TEST_RAMDISK_ADDR;
	vhdr->vendor_ramdisk_size = sizeof(test_vendor_ramdisk) - 1;
	vhdr->header_size = sizeof(*vhdr);

	/* Header, vendor ramdisk, no DTB nor ramdisk table, bootconfig */
	pos = vendor_boot + TEST_PAGE_SIZE;
	memcpy(pos, test_vendor_ramdisk, vhdr->vendor_ramdisk_size);
	pos += TEST_PAGE_SIZE;
	if (bootconfig) {
		vhdr->bootconfig_size = sizeof(test_bootconfig) - 1;
		memcpy(pos, test_bootconfig, vhdr->bootconfig_size);
	}
	unmap_sysmem(vendor_boot);
}

/*
 * Check that the ramdisk holds the vendor ramdisk, the boot ramdisk and a
 * bootconfig with @expect and a valid trailer, and nothing more
 */
static int android_test_check_ramdisk(struct unit_test_state *uts,
				      ulong rd_data, ulong rd_len,
				      const char *expect)
{
	ulong expect_len = strlen(expect);
	const char *rd, *bootconfig;
	u32 size, sum, i;

	ut_asserteq(TEST_RAMDISK_ADDR, rd_data);
	ut_asserteq(sizeof(test_vendor_ramdisk) - 1 +
		    sizeof(test_boot_ramdisk) - 1 + expect_len +
		    BOOTCONFIG_TRAILER_SIZE, rd_len);

	rd = map_sysmem(rd_data, rd_len);
	ut_asserteq_mem(test_vendor_ramdisk, rd,
			sizeof(test_vendor_ramdisk) - 1);
	rd += sizeof(test_vendor_ramdisk) - 1;
	ut_asserteq_mem(test_boot_ramdisk, rd, sizeof(test_boot_ramdisk) - 1);
	rd += sizeof(test_boot_ramdisk) - 1;

	bootconfig = rd;
	ut_asserteq_mem(expect, bootconfig, expect_len);
	rd += expect_len;

	memcpy(&size, rd, sizeof(size));
	ut_asserteq(expect_len, size);
	rd += BOOTCONFIG_SIZE_SIZE;
	for (sum = 0, i = 0; i < expect_len; i++)
		sum += (u8)bootconfig[i];
	memcpy(&size, rd, sizeof(size));
	ut_asserteq(sum, size);
	rd += BOOTCONFIG_CHECKSUM_SIZE;
	ut_asserteq_mem(BOOTCONFIG_MAGIC, rd, BOOTCONFIG_MAGIC_SIZE);

	return 0;
}

/* Test that Android arguments go to the bootconfig of a v4 boot image */
static int android_image_bootconfig(struct unit_test_state *uts)
{
	void *hdr = (void *)TEST_BOOT_ADDR;
	void *vhdr = (void *)TEST_VENDOR_BOOT_ADDR;
	ulong rd_data, rd_len;

	/* Arguments appended to the bootconfig section */
	android_test_setup(true);
	ut_assertok(env_set("bootargs",
			    "console=ttyS0 androidboot.serialno=1234 quiet"));
	ut_assertok(android_image_get_ramdisk(hdr, vhdr, &rd_data, &rd_len));
	ut_asserteq_str("console=ttyS0 quiet", env_get("bootargs"));
	ut_assertok(android_test_check_ramdisk(uts, rd_data, rd_len,
					       "androidboot.hardware=sandbox\n"
					       "androidboot.serialno=1234\n"));

	/* A bootconfig is created without a bootconfig section */
	android_test_setup(false);
	ut_assertok(env_set("bootargs",
			    "androidboot.serialno=1234 console=ttyS0 androidboot.slot_suffix=_a"));
	ut_assertok(android_image_get_ramdisk(hdr, vhdr, &rd_data, &rd_len));
	ut_asserteq_str("console=ttyS0", env_get("bootargs"));
	ut_assertok(android_test_check_ramdisk(uts, rd_data, rd_len,
					       "androidboot.serialno=1234\n"
					       "androidboot.slot_suffix=_a\n"));

	ut_assertok(env_set("bootargs", NULL));

	return 0;
}
BOOTSTD_TEST(android_image_bootconfig, 0);
