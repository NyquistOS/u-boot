/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Copyright (C) 2017 The Android Open Source Project
 */

#ifndef __ANDROID_AB_H
#define __ANDROID_AB_H

#include <stdbool.h>

struct blk_desc;
struct disk_partition;
struct slot_metadata;

/* Android standard boot slot names are 'a', 'b', 'c', ... */
#define BOOT_SLOT_NAME(slot_num) ('a' + (slot_num))

/* Number of slots */
#define NUM_SLOTS 2

/**
 * ab_select_slot() - Select the slot where to boot from.
 *
 * @dev_desc: Place to store the device description pointer
 * @part_info: Place to store the partition information
 *
 * On Android devices with more than one boot slot (multiple copies of the
 * kernel and system images) selects which slot should be used to boot from and
 * registers the boot attempt. This is used in by the new A/B update model where
 * one slot is updated in the background while running from the other slot. If
 * the selected slot did not successfully boot in the past, a boot attempt is
 * registered before returning from this function so it isn't selected
 * indefinitely.
 *
 * Return: The slot number (>= 0) on success, or a negative on error
 */
int ab_select_slot(struct blk_desc *dev_desc, struct disk_partition *part_info,
                   bool dec_tries);

/**
 * ab_get_active_slot() - Find the slot that the next boot will start
 * @dev_desc: Device description pointer
 * @part_info: Partition information
 *
 * The slot ab_select_slot() would select, but the metadata is only read: no
 * boot attempt is registered and nothing is repaired.
 *
 * Return: The slot number (>= 0) on success, -ENODATA if the A/B metadata is
 * not valid, or another negative on error
 */
int ab_get_active_slot(struct blk_desc *dev_desc,
		       struct disk_partition *part_info);

/**
 * ab_get_slot_metadata() - Read the A/B metadata of a slot
 * @dev_desc: Device description pointer
 * @part_info: Partition information
 * @slot: Slot number
 * @metadata: Place to store the metadata of the slot
 *
 * Return: 0 on success, -ENODATA if the A/B metadata is not valid, or another
 * negative on error
 */
int ab_get_slot_metadata(struct blk_desc *dev_desc,
			 struct disk_partition *part_info, int slot,
			 struct slot_metadata *metadata);

/**
 * ab_set_active_slot() - Make a slot the one to boot from
 * @dev_desc: Device description pointer
 * @part_info: Partition information
 * @slot: Slot number
 *
 * Updates the A/B metadata as Android's boot control does when it sets the
 * active slot. Metadata that is not valid is first re-initialized.
 *
 * Return: 0 on success, or a negative on error
 */
int ab_set_active_slot(struct blk_desc *dev_desc,
		       struct disk_partition *part_info, int slot);

/**
 * ab_slot_is_bootable() - Check whether a slot can be booted
 * @slot: The slot metadata
 *
 * Return: true if ab_select_slot() may select the slot
 */
bool ab_slot_is_bootable(const struct slot_metadata *slot);

/**
 * ab_dump_abc() - Dump ABC information for specific partition.
 *
 * @dev_desc: Device description pointer
 * @part_info: Partition information
 *
 * Return: 0 on success, or a negative on error
 */
int ab_dump_abc(struct blk_desc *dev_desc, struct disk_partition *part_info);

#endif /* __ANDROID_AB_H */
