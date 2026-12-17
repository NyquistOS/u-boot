/* SPDX-License-Identifier: GPL-2.0+ */

#ifndef _FASTBOOT_INTERNAL_H_
#define _FASTBOOT_INTERNAL_H_

/**
 * fastboot_buf_addr - base address of the fastboot download buffer
 */
extern void *fastboot_buf_addr;

/**
 * fastboot_buf_size - size of the fastboot download buffer
 */
extern u32 fastboot_buf_size;

/**
 * fastboot_progress_callback - callback executed during long operations
 */
extern void (*fastboot_progress_callback)(const char *msg);

struct blk_desc;
struct disk_partition;

/**
 * fastboot_slot_number() - Parse a slot name
 *
 * @slot: Slot name, such as "a" or "_a"
 *
 * Return: the slot number, or -EINVAL if @slot does not name a slot
 */
int fastboot_slot_number(const char *slot);

/**
 * fastboot_ab_get_part_info() - Look up the partition with the A/B metadata
 *
 * @dev_desc: Pointer to returned blk_desc pointer
 * @part_info: Pointer to returned struct disk_partition
 * @response: Pointer to fastboot response buffer, filled on failure
 *
 * Return: 0 on success, or a negative on error
 */
int fastboot_ab_get_part_info(struct blk_desc **dev_desc,
			      struct disk_partition *part_info, char *response);

/**
 * fastboot_merge_status() - Read the state of a snapshot-based update
 *
 * @response: Pointer to fastboot response buffer, filled on failure
 *
 * Return: the merge status (enum ab_merge_status), or a negative on error
 */
int fastboot_merge_status(char *response);

/**
 * fastboot_merge_status_name() - Name a merge status as fastboot reports it
 *
 * @status: The merge status (enum ab_merge_status)
 *
 * Return: "snapshotted", "merging" or "none"
 */
const char *fastboot_merge_status_name(int status);

/**
 * fastboot_getvar_all() - Writes current variable being listed from "all" to response.
 *
 * @response: Pointer to fastboot response buffer
 */
void fastboot_getvar_all(char *response);

/**
 * fastboot_getvar() - Writes variable indicated by cmd_parameter to response.
 *
 * @cmd_parameter: Pointer to command parameter
 * @response: Pointer to fastboot response buffer
 *
 * Look up cmd_parameter first as an environment variable of the form
 * fastboot.<cmd_parameter>, if that exists return use its value to set
 * response.
 *
 * Otherwise lookup the name of variable and execute the appropriate
 * function to return the requested value.
 */
void fastboot_getvar(char *cmd_parameter, char *response);

#endif
