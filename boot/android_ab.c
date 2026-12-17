// SPDX-License-Identifier: BSD-2-Clause
/*
 * Copyright (C) 2017 The Android Open Source Project
 */
#include <android_ab.h>
#include <android_bootloader_message.h>
#include <blk.h>
#include <log.h>
#include <malloc.h>
#include <part.h>
#include <memalign.h>
#include <linux/err.h>
#include <linux/kernel.h>
#include <u-boot/crc.h>

/**
 * ab_control_compute_crc() - Compute the CRC32 of the bootloader control.
 *
 * @abc: Bootloader control block
 *
 * Only the bytes up to the crc32_le field are considered for the CRC-32
 * calculation.
 *
 * Return: crc32 sum
 */
/* What Android's boot control gives the slot it makes active */
#define AB_ACTIVE_PRIORITY	15
#define AB_ACTIVE_TRIES		6

static uint32_t ab_control_compute_crc(struct bootloader_control *abc)
{
	return crc32(0, (void *)abc, offsetof(typeof(*abc), crc32_le));
}

/**
 * ab_control_default() - Initialize bootloader_control to the default value.
 *
 * @abc: Bootloader control block
 *
 * It allows us to boot all slots in order from the first one. This value
 * should be used when the bootloader message is corrupted, but not when
 * a valid message indicates that all slots are unbootable.
 *
 * Return: 0 on success and a negative on error
 */
static int ab_control_default(struct bootloader_control *abc)
{
	int i;
	const struct slot_metadata metadata = {
		.priority = 15,
		.tries_remaining = 7,
		.successful_boot = 0,
		.verity_corrupted = 0,
		.reserved = 0
	};

	if (!abc)
		return -EFAULT;

	memcpy(abc->slot_suffix, "_a\0\0", 4);
	abc->magic = BOOT_CTRL_MAGIC;
	abc->version = BOOT_CTRL_VERSION;
	abc->nb_slot = NUM_SLOTS;
	memset(abc->reserved0, 0, sizeof(abc->reserved0));
	for (i = 0; i < abc->nb_slot; ++i)
		abc->slot_info[i] = metadata;

	memset(abc->reserved1, 0, sizeof(abc->reserved1));
	abc->crc32_le = ab_control_compute_crc(abc);

	return 0;
}

/**
 * ab_control_create_from_disk() - Load the boot_control from disk into memory.
 *
 * @dev_desc: Device where to read the boot_control struct from
 * @part_info: Partition in 'dev_desc' where to read from, normally
 *             the "misc" partition should be used
 * @abc: pointer to pointer to bootloader_control data
 * @offset: boot_control struct offset
 *
 * This function allocates and returns an integer number of disk blocks,
 * based on the block size of the passed device to help performing a
 * read-modify-write operation on the boot_control struct.
 * The boot_control struct offset (2 KiB) must be a multiple of the device
 * block size, for simplicity.
 *
 * Return: 0 on success and a negative on error
 */
static int ab_control_create_from_disk(struct blk_desc *dev_desc,
				       const struct disk_partition *part_info,
				       struct bootloader_control **abc,
				       ulong offset)
{
	ulong abc_offset, abc_blocks, ret;

	abc_offset = offset +
		     offsetof(struct bootloader_message_ab, slot_suffix);
	if (abc_offset % part_info->blksz) {
		log_err("ANDROID: Boot control block not block aligned.\n");
		return -EINVAL;
	}
	abc_offset /= part_info->blksz;

	abc_blocks = DIV_ROUND_UP(sizeof(struct bootloader_control),
				  part_info->blksz);
	if (abc_offset + abc_blocks > part_info->size) {
		log_err("ANDROID: boot control partition too small. Need at least %lu blocks but have " LBAF " blocks.\n",
			abc_offset + abc_blocks, part_info->size);
		return -EINVAL;
	}
	*abc = malloc_cache_aligned(abc_blocks * part_info->blksz);
	if (!*abc)
		return -ENOMEM;

	ret = blk_dread(dev_desc, part_info->start + abc_offset, abc_blocks,
			*abc);
	if (IS_ERR_VALUE(ret)) {
		log_err("ANDROID: Could not read from boot ctrl partition\n");
		free(*abc);
		return -EIO;
	}

	log_debug("ANDROID: Loaded ABC, %lu blocks\n", abc_blocks);

	return 0;
}

/**
 * ab_control_store() - Store the loaded boot_control block.
 *
 * @dev_desc: Device where we should write the boot_control struct
 * @part_info: Partition on the 'dev_desc' where to write
 * @abc Pointer to the boot control struct and the extra bytes after
 *      it up to the nearest block boundary
 * @offset: boot_control struct offset
 *
 * Store back to the same location it was read from with
 * ab_control_create_from_misc().
 *
 * Return: 0 on success and a negative on error
 */
static int ab_control_store(struct blk_desc *dev_desc,
			    const struct disk_partition *part_info,
			    struct bootloader_control *abc, ulong offset)
{
	ulong abc_offset, abc_blocks, ret;

	if (offset % part_info->blksz) {
		log_err("ANDROID: offset not block aligned\n");
		return -EINVAL;
	}

	abc_offset = (offset +
		      offsetof(struct bootloader_message_ab, slot_suffix)) /
		     part_info->blksz;
	abc_blocks = DIV_ROUND_UP(sizeof(struct bootloader_control),
				  part_info->blksz);
	ret = blk_dwrite(dev_desc, part_info->start + abc_offset, abc_blocks,
			 abc);
	if (IS_ERR_VALUE(ret)) {
		log_err("ANDROID: Could not write back the misc partition\n");
		return -EIO;
	}

	return 0;
}

/**
 * ab_compare_slots() - Compare two slots.
 *
 * @a: The first bootable slot metadata
 * @b: The second bootable slot metadata
 *
 * The function determines slot which is should we boot from among the two.
 *
 * Return: Negative if the slot "a" is better, positive of the slot "b" is
 *         better or 0 if they are equally good.
 */
static int ab_compare_slots(const struct slot_metadata *a,
			    const struct slot_metadata *b)
{
	/* Higher priority is better */
	if (a->priority != b->priority)
		return b->priority - a->priority;

	/* An earlier boot stage picks the first one of equal priority */
	if (IS_ENABLED(CONFIG_ANDROID_AB_TRIES_BY_PREV_STAGE))
		return 0;

	/* Higher successful_boot value is better, in case of same priority */
	if (a->successful_boot != b->successful_boot)
		return b->successful_boot - a->successful_boot;

	/* Higher tries_remaining is better to ensure round-robin */
	if (a->tries_remaining != b->tries_remaining)
		return b->tries_remaining - a->tries_remaining;

	return 0;
}

/**
 * ab_slot_is_bootable() - Check whether a slot can be booted
 *
 * @slot: The slot metadata
 *
 * Return: true if the slot can be booted
 */
bool ab_slot_is_bootable(const struct slot_metadata *slot)
{
	if (slot->verity_corrupted)
		return false;

	/*
	 * The earlier boot stage has already taken this boot's try off the
	 * counter and zeroes the priority of the slots it gives up on.
	 */
	if (IS_ENABLED(CONFIG_ANDROID_AB_TRIES_BY_PREV_STAGE))
		return slot->priority > 0;

	return slot->tries_remaining || slot->successful_boot;
}

/**
 * ab_pick_slot() - Find the slot to boot from
 *
 * @abc: Valid bootloader control block
 *
 * Return: the bootable slot with the highest priority, or -1 if there is none
 */
static int ab_pick_slot(const struct bootloader_control *abc)
{
	int slot = -1;
	int i;

	for (i = 0; i < min_t(int, abc->nb_slot, ARRAY_SIZE(abc->slot_info));
	     ++i) {
		if (!ab_slot_is_bootable(&abc->slot_info[i])) {
			log_debug("ANDROID: unbootable slot %d tries: %d, ",
				  i, abc->slot_info[i].tries_remaining);
			log_debug("corrupt: %d, ",
				  abc->slot_info[i].verity_corrupted);
			log_debug("successful: %d\n",
				  abc->slot_info[i].successful_boot);
			continue;
		}
		log_debug("ANDROID: bootable slot %d pri: %d, tries: %d, ",
			  i, abc->slot_info[i].priority,
			  abc->slot_info[i].tries_remaining);
		log_debug("corrupt: %d, successful: %d\n",
			  abc->slot_info[i].verity_corrupted,
			  abc->slot_info[i].successful_boot);

		if (slot < 0 ||
		    ab_compare_slots(&abc->slot_info[i],
				     &abc->slot_info[slot]) < 0) {
			slot = i;
		}
	}

	return slot;
}

int ab_select_slot(struct blk_desc *dev_desc, struct disk_partition *part_info,
		   bool dec_tries)
{
	struct bootloader_control *abc = NULL;
	struct bootloader_control *backup_abc = NULL;
	u32 crc32_le;
	int slot, ret;
	bool store_needed = false;
	bool valid_backup = false;
	char slot_suffix[4];

	ret = ab_control_create_from_disk(dev_desc, part_info, &abc, 0);
	if (ret < 0) {
		/*
		 * This condition represents an actual problem with the code or
		 * the board setup, like an invalid partition information.
		 * Signal a repair mode and do not try to boot from either slot.
		 */
		return ret;
	}

	if (CONFIG_ANDROID_AB_BACKUP_OFFSET) {
		ret = ab_control_create_from_disk(dev_desc, part_info, &backup_abc,
						  CONFIG_ANDROID_AB_BACKUP_OFFSET);
		if (ret < 0) {
			free(abc);
			return ret;
		}
	}

	crc32_le = ab_control_compute_crc(abc);
	if (abc->crc32_le != crc32_le) {
		log_err("ANDROID: Invalid CRC-32 (expected %.8x, found %.8x),",
			crc32_le, abc->crc32_le);
		if (CONFIG_ANDROID_AB_BACKUP_OFFSET) {
			crc32_le = ab_control_compute_crc(backup_abc);
			if (backup_abc->crc32_le != crc32_le) {
				log_err(" ANDROID: Invalid backup CRC-32 ");
				log_err("(expected %.8x, found %.8x),",
					crc32_le, backup_abc->crc32_le);
			} else {
				valid_backup = true;
				log_info(" copying A/B metadata from backup.\n");
				memcpy(abc, backup_abc, sizeof(*abc));
			}
		}

		if (!valid_backup) {
			log_err(" re-initializing A/B metadata.\n");
			ret = ab_control_default(abc);
			if (ret < 0) {
				if (CONFIG_ANDROID_AB_BACKUP_OFFSET)
					free(backup_abc);
				free(abc);
				return -ENODATA;
			}
		}
		store_needed = true;
	}

	if (abc->magic != BOOT_CTRL_MAGIC) {
		log_err("ANDROID: Unknown A/B metadata: %.8x\n", abc->magic);
		if (CONFIG_ANDROID_AB_BACKUP_OFFSET)
			free(backup_abc);
		free(abc);
		return -ENODATA;
	}

	if (abc->version > BOOT_CTRL_VERSION) {
		log_err("ANDROID: Unsupported A/B metadata version: %.8x\n",
			abc->version);
		if (CONFIG_ANDROID_AB_BACKUP_OFFSET)
			free(backup_abc);
		free(abc);
		return -ENODATA;
	}

	/*
	 * At this point a valid boot control metadata is stored in abc,
	 * followed by other reserved data in the same block. We select a with
	 * the higher priority slot that
	 *  - is not marked as corrupted and
	 *  - either has tries_remaining > 0 or successful_boot is true
	 *    (with ANDROID_AB_TRIES_BY_PREV_STAGE: has a non-zero priority).
	 * If the selected slot has a false successful_boot, we also decrement
	 * the tries_remaining until it eventually becomes unbootable because
	 * tries_remaining reaches 0. This mechanism produces a bootloader
	 * induced rollback, typically right after a failed update.
	 */

	/* Safety check: limit the number of slots. */
	if (abc->nb_slot > ARRAY_SIZE(abc->slot_info)) {
		abc->nb_slot = ARRAY_SIZE(abc->slot_info);
		store_needed = true;
	}

	slot = ab_pick_slot(abc);

	if (slot >= 0 && !abc->slot_info[slot].successful_boot) {
		log_err("ANDROID: Attempting slot %c, tries remaining %d\n",
			BOOT_SLOT_NAME(slot),
			abc->slot_info[slot].tries_remaining);
		if (dec_tries &&
		    !IS_ENABLED(CONFIG_ANDROID_AB_TRIES_BY_PREV_STAGE)) {
			abc->slot_info[slot].tries_remaining--;
			store_needed = true;
		}
	}

	if (slot >= 0) {
		/*
		 * Legacy user-space requires this field to be set in the BCB.
		 * Newer releases load this slot suffix from the command line
		 * or the device tree.
		 */
		memset(slot_suffix, 0, sizeof(slot_suffix));
		slot_suffix[0] = '_';
		slot_suffix[1] = BOOT_SLOT_NAME(slot);
		if (memcmp(abc->slot_suffix, slot_suffix,
			   sizeof(slot_suffix))) {
			memcpy(abc->slot_suffix, slot_suffix,
			       sizeof(slot_suffix));
			store_needed = true;
		}
	}

	if (store_needed) {
		abc->crc32_le = ab_control_compute_crc(abc);
		ret = ab_control_store(dev_desc, part_info, abc, 0);
		if (ret < 0) {
			if (CONFIG_ANDROID_AB_BACKUP_OFFSET)
				free(backup_abc);
			free(abc);
			return ret;
		}
	}

	if (CONFIG_ANDROID_AB_BACKUP_OFFSET) {
		/*
		 * If the backup doesn't match the primary, write the primary
		 * to the backup offset
		 */
		if (memcmp(backup_abc, abc, sizeof(*abc)) != 0) {
			ret = ab_control_store(dev_desc, part_info, abc,
					       CONFIG_ANDROID_AB_BACKUP_OFFSET);
			if (ret < 0) {
				free(backup_abc);
				free(abc);
				return ret;
			}
		}
		free(backup_abc);
	}

	free(abc);

	if (slot < 0)
		return -EINVAL;

	return slot;
}

/**
 * ab_control_is_valid() - Check a bootloader control block
 *
 * @abc: Bootloader control block
 *
 * Return: true if its CRC-32 matches and it has a known magic and version
 */
static bool ab_control_is_valid(struct bootloader_control *abc)
{
	return abc->crc32_le == ab_control_compute_crc(abc) &&
	       abc->magic == BOOT_CTRL_MAGIC &&
	       abc->version <= BOOT_CTRL_VERSION;
}

/**
 * ab_control_load() - Load a valid boot_control from disk into memory
 *
 * @dev_desc: Device where to read the boot_control struct from
 * @part_info: Partition in 'dev_desc' where to read from
 * @abc: pointer to pointer to bootloader_control data, as
 *       ab_control_create_from_disk() returns it
 *
 * Takes the backup copy (ANDROID_AB_BACKUP_OFFSET) if the primary one is not
 * valid. Unlike ab_select_slot(), writes nothing back.
 *
 * Return: 0 on success, -ENODATA if no copy is valid, or another negative on
 *         error
 */
static int ab_control_load(struct blk_desc *dev_desc,
			   const struct disk_partition *part_info,
			   struct bootloader_control **abc)
{
	struct bootloader_control *backup_abc;
	int ret;

	ret = ab_control_create_from_disk(dev_desc, part_info, abc, 0);
	if (ret < 0)
		return ret;
	if (ab_control_is_valid(*abc))
		return 0;

	if (CONFIG_ANDROID_AB_BACKUP_OFFSET) {
		ret = ab_control_create_from_disk(dev_desc, part_info,
						  &backup_abc,
						  CONFIG_ANDROID_AB_BACKUP_OFFSET);
		if (ret < 0) {
			free(*abc);
			return ret;
		}
		if (ab_control_is_valid(backup_abc)) {
			memcpy(*abc, backup_abc, sizeof(**abc));
			free(backup_abc);
			return 0;
		}
		free(backup_abc);
	}

	free(*abc);
	return -ENODATA;
}

int ab_get_active_slot(struct blk_desc *dev_desc,
		       struct disk_partition *part_info)
{
	struct bootloader_control *abc;
	int slot, ret;

	ret = ab_control_load(dev_desc, part_info, &abc);
	if (ret < 0)
		return ret;

	slot = ab_pick_slot(abc);
	free(abc);

	return slot < 0 ? -EINVAL : slot;
}

int ab_get_slot_metadata(struct blk_desc *dev_desc,
			 struct disk_partition *part_info, int slot,
			 struct slot_metadata *metadata)
{
	struct bootloader_control *abc;
	int ret;

	ret = ab_control_load(dev_desc, part_info, &abc);
	if (ret < 0)
		return ret;

	if (slot < 0 ||
	    slot >= min_t(int, abc->nb_slot, ARRAY_SIZE(abc->slot_info))) {
		ret = -EINVAL;
	} else {
		*metadata = abc->slot_info[slot];
		ret = 0;
	}
	free(abc);

	return ret;
}

int ab_set_active_slot(struct blk_desc *dev_desc,
		       struct disk_partition *part_info, int slot)
{
	struct bootloader_control *abc;
	int active, nb_slot, i, ret;

	ret = ab_control_load(dev_desc, part_info, &abc);
	if (ret == -ENODATA) {
		log_err("ANDROID: No valid A/B metadata, re-initializing it.\n");
		ret = ab_control_create_from_disk(dev_desc, part_info, &abc, 0);
		if (ret < 0)
			return ret;
		ab_control_default(abc);
	} else if (ret < 0) {
		return ret;
	}

	nb_slot = min_t(int, abc->nb_slot, ARRAY_SIZE(abc->slot_info));
	if (slot < 0 || slot >= nb_slot) {
		free(abc);
		return -EINVAL;
	}

	/*
	 * As Android's boot control does: the slot gets the highest priority
	 * and a fresh set of tries, any other slot that had the highest
	 * priority one less, and the successful boot flag is left as it is.
	 * The verity corruption flag is cleared for a slot that is not the
	 * active one already, so that making that one active again (to cancel
	 * an update) keeps it.
	 */
	active = ab_pick_slot(abc);
	for (i = 0; i < nb_slot; ++i) {
		if (i != slot &&
		    abc->slot_info[i].priority >= AB_ACTIVE_PRIORITY)
			abc->slot_info[i].priority = AB_ACTIVE_PRIORITY - 1;
	}
	abc->slot_info[slot].priority = AB_ACTIVE_PRIORITY;
	abc->slot_info[slot].tries_remaining = AB_ACTIVE_TRIES;
	if (slot != active)
		abc->slot_info[slot].verity_corrupted = 0;

	memset(abc->slot_suffix, 0, sizeof(abc->slot_suffix));
	abc->slot_suffix[0] = '_';
	abc->slot_suffix[1] = BOOT_SLOT_NAME(slot);
	abc->crc32_le = ab_control_compute_crc(abc);

	ret = ab_control_store(dev_desc, part_info, abc, 0);
	if (!ret && CONFIG_ANDROID_AB_BACKUP_OFFSET)
		ret = ab_control_store(dev_desc, part_info, abc,
				       CONFIG_ANDROID_AB_BACKUP_OFFSET);
	free(abc);

	return ret;
}

/**
 * ab_merge_message_rw() - Read or write the Virtual A/B message
 *
 * @dev_desc: Device of the misc partition
 * @part_info: The misc partition
 * @buf: Cache-aligned buffer of one block, holding the message at its start
 * @write: Write @buf instead of reading it
 *
 * Return: 0 on success, or a negative on error
 */
static int ab_merge_message_rw(struct blk_desc *dev_desc,
			       const struct disk_partition *part_info,
			       void *buf, bool write)
{
	lbaint_t blk;
	ulong ret;

	if (SYSTEM_SPACE_OFFSET_IN_MISC % part_info->blksz ||
	    part_info->blksz < sizeof(struct misc_virtual_ab_message))
		return -EINVAL;
	blk = SYSTEM_SPACE_OFFSET_IN_MISC / part_info->blksz;
	if (blk >= part_info->size)
		return -EINVAL;

	if (write)
		ret = blk_dwrite(dev_desc, part_info->start + blk, 1, buf);
	else
		ret = blk_dread(dev_desc, part_info->start + blk, 1, buf);

	return ret == 1 ? 0 : -EIO;
}

/**
 * ab_merge_message_is_valid() - Check a Virtual A/B message
 *
 * @msg: The message
 *
 * Return: true if Android has initialized it
 */
static bool ab_merge_message_is_valid(const struct misc_virtual_ab_message *msg)
{
	return msg->version == MISC_VIRTUAL_AB_MESSAGE_VERSION &&
	       msg->magic == MISC_VIRTUAL_AB_MAGIC_HEADER;
}

int ab_get_merge_status(struct blk_desc *dev_desc,
			struct disk_partition *part_info)
{
	ALLOC_CACHE_ALIGN_BUFFER_PAD(u8, buf, part_info->blksz, 1);
	struct misc_virtual_ab_message *msg = (void *)buf;
	int active, ret;

	ret = ab_merge_message_rw(dev_desc, part_info, buf, false);
	if (ret)
		return ret;
	if (!ab_merge_message_is_valid(msg))
		return AB_MERGE_NONE;

	if (msg->merge_status == AB_MERGE_SNAPSHOTTED) {
		active = ab_get_active_slot(dev_desc, part_info);
		if (active == msg->source_slot)
			return AB_MERGE_NONE;
	}

	return msg->merge_status;
}

int ab_set_merge_status(struct blk_desc *dev_desc,
			struct disk_partition *part_info,
			enum ab_merge_status status)
{
	ALLOC_CACHE_ALIGN_BUFFER_PAD(u8, buf, part_info->blksz, 1);
	struct misc_virtual_ab_message *msg = (void *)buf;
	int ret;

	ret = ab_merge_message_rw(dev_desc, part_info, buf, false);
	if (ret)
		return ret;
	if (!ab_merge_message_is_valid(msg))
		return -ENODATA;

	msg->merge_status = status;

	return ab_merge_message_rw(dev_desc, part_info, buf, true);
}

int ab_dump_abc(struct blk_desc *dev_desc, struct disk_partition *part_info)
{
	struct bootloader_control *abc;
	u32 crc32_le;
	int i, ret;
	struct slot_metadata *slot;

	if (!dev_desc || !part_info) {
		log_err("ANDROID: Empty device descriptor or partition info\n");
		return -EINVAL;
	}

	ret = ab_control_create_from_disk(dev_desc, part_info, &abc, 0);
	if (ret < 0) {
		log_err("ANDROID: Cannot create bcb from disk %d\n", ret);
		return ret;
	}

	if (abc->magic != BOOT_CTRL_MAGIC) {
		log_err("ANDROID: Unknown A/B metadata: %.8x\n", abc->magic);
		ret = -ENODATA;
		goto error;
	}

	if (abc->version > BOOT_CTRL_VERSION) {
		log_err("ANDROID: Unsupported A/B metadata version: %.8x\n",
			abc->version);
		ret = -ENODATA;
		goto error;
	}

	if (abc->nb_slot > ARRAY_SIZE(abc->slot_info)) {
		log_err("ANDROID: Wrong number of slots %u, expected %zu\n",
			abc->nb_slot, ARRAY_SIZE(abc->slot_info));
		ret = -ENODATA;
		goto error;
	}

	printf("Bootloader Control:       [%s]\n", part_info->name);
	printf("Active Slot:              %s\n", abc->slot_suffix);
	printf("Magic Number:             0x%x\n", abc->magic);
	printf("Version:                  %u\n", abc->version);
	printf("Number of Slots:          %u\n", abc->nb_slot);
	printf("Recovery Tries Remaining: %u\n", abc->recovery_tries_remaining);

	printf("CRC:                      0x%.8x", abc->crc32_le);

	crc32_le = ab_control_compute_crc(abc);
	if (abc->crc32_le != crc32_le)
		printf(" (Invalid, Expected: 0x%.8x)\n", crc32_le);
	else
		printf(" (Valid)\n");

	for (i = 0; i < abc->nb_slot; ++i) {
		slot = &abc->slot_info[i];
		printf("\nSlot[%d] Metadata:\n", i);
		printf("\t- Priority:         %u\n", slot->priority);
		printf("\t- Tries Remaining:  %u\n", slot->tries_remaining);
		printf("\t- Successful Boot:  %u\n", slot->successful_boot);
		printf("\t- Verity Corrupted: %u\n", slot->verity_corrupted);
	}

error:
	free(abc);

	return ret;
}
