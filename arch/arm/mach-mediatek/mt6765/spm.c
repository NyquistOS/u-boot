// SPDX-License-Identifier: GPL-2.0
/*
 * MT6765 SPM firmware handoff
 *
 * System suspend and the SoC idle states are run by the SPM, whose firmware
 * is kept in the spmfw partition of the eMMC (spmfw_a / spmfw_b on A/B
 * devices). BL31 starts the SPM, but cannot read the eMMC: the bootloader
 * loads the firmware and hands it over with a SiP call, once, before the
 * OS is started. Without it BL31 refuses to suspend the system.
 *
 * The call also closes the window in which the firmware can be provided,
 * so it is made even if there is no firmware.
 */

#include <android_ab.h>
#include <bcb.h>
#include <blk.h>
#include <bootm.h>
#include <cpu_func.h>
#include <log.h>
#include <malloc.h>
#include <mapmem.h>
#include <memalign.h>
#include <part.h>
#include <linux/arm-smccc.h>
#include <linux/sizes.h>
#include "mt6765.h"

#define MTK_SIP_KERNEL_SPM_ARGS		0xc200022a
#define SPM_ARGS_SPMFW_INIT		1

/* Header of the MediaTek partition image holding the firmware */
#define SPMFW_MAGIC			0x58881688
#define SPMFW_HDR_SIZE			0x200
#define SPMFW_MAX_SIZE			SZ_64K

struct spmfw_hdr {
	__le32 magic;
	__le32 dsz;
	char name[32];
};

static int spmfw_find(struct blk_desc *desc, struct disk_partition *part)
{
	struct disk_partition misc;
	char name[16];
	int slot;

	if (part_get_info_by_name(desc, "spmfw", part) > 0)
		return 0;

	/* Use the slot the preloader booted, like the other images */
	if (!IS_ENABLED(CONFIG_ANDROID_AB) ||
	    part_get_info_by_name(desc, BCB_PART_NAME, &misc) < 0)
		return -ENOENT;

	slot = ab_select_slot(desc, &misc, false);
	if (slot < 0)
		return slot;

	snprintf(name, sizeof(name), "spmfw_%c", BOOT_SLOT_NAME(slot));
	if (part_get_info_by_name(desc, name, part) < 0)
		return -ENOENT;

	return 0;
}

/**
 * spmfw_load() - Load the SPM firmware from the eMMC
 *
 * @sizep: Returns the size of the firmware
 * Return: buffer holding the firmware, to be freed, or NULL on error
 */
static void *spmfw_load(u32 *sizep)
{
	ALLOC_CACHE_ALIGN_BUFFER(u8, hdr_buf, SPMFW_HDR_SIZE);
	struct spmfw_hdr *hdr = (void *)hdr_buf;
	struct disk_partition part;
	struct blk_desc *desc;
	lbaint_t start, count;
	void *buf;
	u32 size;

	desc = blk_get_devnum_by_uclass_id(UCLASS_MMC, 0);
	if (!desc || desc->blksz > SPMFW_HDR_SIZE || spmfw_find(desc, &part)) {
		log_err("SPM: no spmfw partition\n");
		return NULL;
	}

	start = part.start;
	count = SPMFW_HDR_SIZE / desc->blksz;
	if (blk_dread(desc, start, count, hdr_buf) != count)
		return NULL;

	size = le32_to_cpu(hdr->dsz);
	if (le32_to_cpu(hdr->magic) != SPMFW_MAGIC || !size ||
	    size > SPMFW_MAX_SIZE ||
	    SPMFW_HDR_SIZE + size > (u64)part.size * desc->blksz) {
		log_err("SPM: invalid firmware image in %s\n", part.name);
		return NULL;
	}

	start += count;
	count = DIV_ROUND_UP(size, desc->blksz);
	buf = memalign(ARCH_DMA_MINALIGN, ALIGN(count * desc->blksz,
						ARCH_DMA_MINALIGN));
	if (!buf)
		return NULL;

	if (blk_dread(desc, start, count, buf) != count) {
		free(buf);
		return NULL;
	}

	*sizep = size;

	return buf;
}

void mt6765_spm_fw_handoff(void)
{
	struct arm_smccc_res res;
	ulong addr = 0;
	u32 size = 0;
	void *buf;

	buf = spmfw_load(&size);
	if (buf) {
		addr = map_to_sysmem(buf);
		/* The SPM reads the firmware from DRAM */
		flush_dcache_range(addr, addr + ALIGN(size, ARCH_DMA_MINALIGN));
	}

	arm_smccc_smc(MTK_SIP_KERNEL_SPM_ARGS, SPM_ARGS_SPMFW_INIT, addr, size,
		      0, 0, 0, 0, &res);
	if (!buf)
		printf("SPM:   no firmware, no system suspend\n");
	else if (res.a0)
		printf("SPM:   firmware not accepted (%ld), no system suspend\n",
		       (long)res.a0);
	else
		printf("SPM:   firmware loaded (%u bytes)\n", size);

	free(buf);
}
