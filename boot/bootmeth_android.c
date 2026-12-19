// SPDX-License-Identifier: GPL-2.0+
/*
 * Bootmeth for Android
 *
 * Copyright (C) 2024 BayLibre, SAS
 * Written by Mattijs Korpershoek <mkorpershoek@baylibre.com>
 */
#define LOG_CATEGORY UCLASS_BOOTSTD

#include <android_ab.h>
#include <android_image.h>
#if CONFIG_IS_ENABLED(AVB_VERIFY)
#include <avb_verify.h>
#endif
#include <bcb.h>
#include <blk.h>
#include <bootflow.h>
#include <bootm.h>
#include <bootmeth.h>
#include <dm.h>
#include <dt_table.h>
#include <env.h>
#include <fdt_support.h>
#include <image.h>
#include <image-android-dt.h>
#include <lmb.h>
#include <malloc.h>
#include <mapmem.h>
#include <part.h>
#include <version.h>
#include <linux/libfdt.h>
#include <linux/sizes.h>
#include "bootmeth_android.h"

#define BCB_FIELD_COMMAND_SZ 32
#define BOOT_PART_NAME "boot"
#define VENDOR_BOOT_PART_NAME "vendor_boot"
#define INIT_BOOT_PART_NAME "init_boot"
#define DTBO_PART_NAME "dtbo"
#define SLOT_LEN 2

/**
 * struct android_priv - Private data
 *
 * This is read from the disk and recorded for use when the full Android
 * kernel must be loaded and booted
 *
 * @boot_mode: Requested boot mode (normal, recovery, bootloader)
 * @slot: Nul-terminated partition slot suffix read from BCB ("a\0" or "b\0")
 * @header_version: Android boot image header version
 */
struct android_priv {
	enum android_boot_mode boot_mode;
	char *slot;
	u32 header_version;
	u32 boot_img_size;
	u32 vendor_boot_img_size;
	/* 0 if there is no init_boot image */
	u32 init_boot_img_size;
	/* 0 if there is no DTBO image to apply */
	u32 dtbo_img_size;
	/* Where the images were loaded, and the partition sizes */
	ulong boot_addr;
	ulong boot_part_size;
	ulong vendor_boot_addr;
	ulong vendor_boot_part_size;
	ulong init_boot_addr;
	ulong init_boot_part_size;
	ulong dtbo_addr;
	ulong dtbo_part_size;
};

static int android_check(struct udevice *dev, struct bootflow_iter *iter)
{
	/* This only works on mmc devices */
	if (bootflow_iter_check_mmc(iter))
		return log_msg_ret("mmc", -ENOTSUPP);

	/*
	 * This only works on whole devices, as multiple
	 * partitions are needed to boot Android
	 */
	if (iter->part != 0)
		return log_msg_ret("mmc part", -ENOTSUPP);

	return 0;
}

/**
 * scan_boot_img_part() - Read the header of a boot or init_boot image
 *
 * @blk: Block device to read
 * @name: Partition name, without the slot suffix
 * @slot: Nul-terminated slot suffix ("a\0" or "b\0"), or NULL
 * @img_size: Returns the size of the image
 * @header_version: Returns the version of the image header
 * Return: 0 if OK, -ENOENT if the partition holds no image, other negative
 *	   errno on failure.
 */
static int scan_boot_img_part(struct udevice *blk, const char *name,
			      const char *slot, u32 *img_size,
			      u32 *header_version)
{
	struct blk_desc *desc = dev_get_uclass_plat(blk);
	struct disk_partition partition;
	char partname[PART_NAME_LEN];
	ulong num_blks, bufsz;
	char *buf;
	int ret;

	if (slot)
		snprintf(partname, sizeof(partname), "%s_%s", name, slot);
	else
		snprintf(partname, sizeof(partname), "%s", name);

	ret = part_get_info_by_name(desc, partname, &partition);
	if (ret < 0)
		return log_msg_ret("part info", ret);

	num_blks = DIV_ROUND_UP(sizeof(struct andr_boot_img_hdr_v0), desc->blksz);
	bufsz = num_blks * desc->blksz;
	buf = malloc(bufsz);
	if (!buf)
		return log_msg_ret("buf", -ENOMEM);

	ret = blk_read(blk, partition.start, num_blks, buf);
	if (ret != num_blks) {
		free(buf);
		return log_msg_ret("part read", -EIO);
	}

	if (!is_android_boot_image_header(buf)) {
		free(buf);
		return log_msg_ret("header", -ENOENT);
	}

	if (!android_image_get_bootimg_size(buf, img_size)) {
		free(buf);
		return log_msg_ret("get bootimg size", -EINVAL);
	}

	*header_version = ((struct andr_boot_img_hdr_v0 *)buf)->header_version;

	free(buf);

	return 0;
}

static int scan_boot_part(struct udevice *blk, struct android_priv *priv)
{
	return scan_boot_img_part(blk, BOOT_PART_NAME, priv->slot,
				  &priv->boot_img_size, &priv->header_version);
}

/*
 * From boot image header version 4 on, the generic ramdisk may be in an
 * init_boot partition instead of the boot partition. It is optional.
 */
static int scan_init_boot_part(struct udevice *blk, struct android_priv *priv)
{
	struct blk_desc *desc = dev_get_uclass_plat(blk);
	struct disk_partition partition;
	char partname[PART_NAME_LEN];
	u32 version;
	int ret;

	priv->init_boot_img_size = 0;

	if (priv->slot)
		snprintf(partname, sizeof(partname), INIT_BOOT_PART_NAME "_%s",
			 priv->slot);
	else
		snprintf(partname, sizeof(partname), INIT_BOOT_PART_NAME);

	if (part_get_info_by_name(desc, partname, &partition) < 0)
		return 0;

	ret = scan_boot_img_part(blk, INIT_BOOT_PART_NAME, priv->slot,
				 &priv->init_boot_img_size, &version);
	if (ret == -ENOENT) {
		log_debug("%s holds no image\n", partname);
		priv->init_boot_img_size = 0;
		return 0;
	}

	return ret;
}

static int scan_vendor_boot_part(struct udevice *blk, struct android_priv *priv)
{
	struct blk_desc *desc = dev_get_uclass_plat(blk);
	struct disk_partition partition;
	char partname[PART_NAME_LEN];
	ulong num_blks, bufsz;
	char *buf;
	int ret;

	if (priv->slot)
		sprintf(partname, VENDOR_BOOT_PART_NAME "_%s", priv->slot);
	else
		sprintf(partname, VENDOR_BOOT_PART_NAME);

	ret = part_get_info_by_name(desc, partname, &partition);
	if (ret < 0)
		return log_msg_ret("part info", ret);

	num_blks = DIV_ROUND_UP(sizeof(struct andr_vnd_boot_img_hdr), desc->blksz);
	bufsz = num_blks * desc->blksz;
	buf = malloc(bufsz);
	if (!buf)
		return log_msg_ret("buf", -ENOMEM);

	ret = blk_read(blk, partition.start, num_blks, buf);
	if (ret != num_blks) {
		free(buf);
		return log_msg_ret("part read", -EIO);
	}

	if (!is_android_vendor_boot_image_header(buf)) {
		free(buf);
		return log_msg_ret("header", -ENOENT);
	}

	if (!android_image_get_vendor_bootimg_size(buf, &priv->vendor_boot_img_size)) {
		free(buf);
		return log_msg_ret("get vendor bootimg size", -EINVAL);
	}

	free(buf);

	return 0;
}

/*
 * Device-specific overlays for the devicetree of the boot images are kept in
 * a dtbo partition, in the Android DTBO image format. It is optional.
 */
static int scan_dtbo_part(struct udevice *blk, struct android_priv *priv)
{
	struct blk_desc *desc = dev_get_uclass_plat(blk);
	struct disk_partition partition;
	char partname[PART_NAME_LEN];
	struct dt_table_header *hdr;
	ulong num_blks;
	int ret = 0;

	priv->dtbo_img_size = 0;

	if (!CONFIG_IS_ENABLED(OF_LIBFDT_OVERLAY))
		return 0;

	if (priv->slot)
		snprintf(partname, sizeof(partname), DTBO_PART_NAME "_%s",
			 priv->slot);
	else
		snprintf(partname, sizeof(partname), DTBO_PART_NAME);

	if (part_get_info_by_name(desc, partname, &partition) < 0)
		return 0;

	num_blks = DIV_ROUND_UP(sizeof(*hdr), desc->blksz);
	hdr = malloc(num_blks * desc->blksz);
	if (!hdr)
		return log_msg_ret("buf", -ENOMEM);

	if (blk_read(blk, partition.start, num_blks, hdr) != num_blks) {
		ret = log_msg_ret("part read", -EIO);
		goto out;
	}

	if (fdt32_to_cpu(hdr->magic) != DT_TABLE_MAGIC) {
		log_debug("%s holds no DTBO image\n", partname);
		goto out;
	}

	priv->dtbo_img_size = fdt32_to_cpu(hdr->total_size);

out:
	free(hdr);

	return ret;
}

static int android_read_slot_from_bcb(struct bootflow *bflow, bool decrement)
{
	struct blk_desc *desc = dev_get_uclass_plat(bflow->blk);
	struct android_priv *priv = bflow->bootmeth_priv;
	struct disk_partition misc;
	char slot_suffix[3];
	int ret;

	if (!CONFIG_IS_ENABLED(ANDROID_AB)) {
		priv->slot = NULL;
		return 0;
	}

	ret = part_get_info_by_name(desc, BCB_PART_NAME, &misc);
	if (ret < 0)
		return log_msg_ret("part", ret);

	ret = ab_select_slot(desc, &misc, decrement);
	if (ret < 0)
		return log_msg_ret("slot", ret);

	priv->slot = malloc(SLOT_LEN);
	priv->slot[0] = BOOT_SLOT_NAME(ret);
	priv->slot[1] = '\0';

	sprintf(slot_suffix, "_%s", priv->slot);
	ret = bootflow_cmdline_set_arg(bflow, "androidboot.slot_suffix",
				       slot_suffix, false);
	if (ret < 0)
		return log_msg_ret("cmdl", ret);

	return 0;
}

static int configure_serialno(struct bootflow *bflow)
{
	char *serialno = env_get("serial#");

	if (!serialno)
		return log_msg_ret("serial", -ENOENT);

	return bootflow_cmdline_set_arg(bflow, "androidboot.serialno", serialno, false);
}

static int configure_bootloader_version(struct bootflow *bflow)
{
	return bootflow_cmdline_set_arg(bflow, "androidboot.bootloader",
					PLAIN_VERSION, false);
}

/* Check whether the user already passes @arg in the "bootargs" variable */
static bool android_bootargs_has(const char *arg)
{
	const char *bootargs = env_get("bootargs");
	int pos;

	return bootargs && cmdline_get_arg(bootargs, arg, &pos) >= 0;
}

static int configure_bootreason(struct bootflow *bflow)
{
	char *bootreason = env_get("bootreason");

	if (!bootreason || android_bootargs_has("androidboot.bootreason"))
		return log_msg_ret("bootreason", -ENOENT);

	return bootflow_cmdline_set_arg(bflow, "androidboot.bootreason",
					bootreason, false);
}

/*
 * Android's init creates the /dev/block/by-name links for the devices listed
 * in androidboot.boot_devices, given as paths of platform devices. Linux names
 * those after their devicetree node, "<address>.<name>" or just "<name>" for a
 * node without "reg", below the device of the parent bus; build that path for
 * the controller of the boot device.
 */
static int configure_boot_devices(struct bootflow *bflow)
{
	char path[128] = "", tmp[128];
	ofnode node;

	if (android_bootargs_has("androidboot.boot_devices"))
		return log_msg_ret("boot_devices", -EEXIST);

	node = dev_ofnode(dev_get_parent(bflow->blk));
	if (!ofnode_valid(node))
		return log_msg_ret("node", -ENOENT);

	for (; ofnode_valid(node) && !ofnode_equal(node, ofnode_root());
	     node = ofnode_get_parent(node)) {
		const char *name = ofnode_get_name(node);
		int len = strchrnul(name, '@') - name;
		fdt_addr_t addr = ofnode_get_addr(node);

		if (addr != FDT_ADDR_T_NONE)
			snprintf(tmp, sizeof(tmp), "%llx.%.*s%s%s",
				 (unsigned long long)addr, len, name,
				 *path ? "/" : "", path);
		else
			snprintf(tmp, sizeof(tmp), "%.*s%s%s", len, name,
				 *path ? "/" : "", path);
		strlcpy(path, tmp, sizeof(path));
	}

	return bootflow_cmdline_set_arg(bflow, "androidboot.boot_devices",
					path, false);
}

static int android_read_bootflow(struct udevice *dev, struct bootflow *bflow)
{
	struct blk_desc *desc = dev_get_uclass_plat(bflow->blk);
	struct disk_partition misc;
	struct android_priv *priv;
	char command[BCB_FIELD_COMMAND_SZ];
	int ret;

	bflow->state = BOOTFLOWST_MEDIA;

	/*
	 * bcb_find_partition_and_load() will print errors to stdout
	 * if BCB_PART_NAME is not found. To avoid that, check if the
	 * partition exists first.
	 */
	ret = part_get_info_by_name(desc, BCB_PART_NAME, &misc);
	if (ret < 0)
		return log_msg_ret("part", ret);

	ret = bcb_find_partition_and_load("mmc", desc->devnum, BCB_PART_NAME);
	if (ret < 0)
		return log_msg_ret("bcb load", ret);

	ret = bcb_get(BCB_FIELD_COMMAND, command, sizeof(command));
	if (ret < 0)
		return log_msg_ret("bcb read", ret);

	priv = calloc(1, sizeof(struct android_priv));
	if (!priv)
		return log_msg_ret("buf", -ENOMEM);

	if (!strcmp("bootonce-bootloader", command)) {
		priv->boot_mode = ANDROID_BOOT_MODE_BOOTLOADER;
		bflow->os_name = strdup("Android (bootloader)");
	} else if (!strcmp("boot-fastboot", command)) {
		priv->boot_mode = ANDROID_BOOT_MODE_RECOVERY;
		bflow->os_name = strdup("Android (fastbootd)");
	} else if (!strcmp("boot-recovery", command)) {
		priv->boot_mode = ANDROID_BOOT_MODE_RECOVERY;
		bflow->os_name = strdup("Android (recovery)");
	} else {
		priv->boot_mode = ANDROID_BOOT_MODE_NORMAL;
		bflow->os_name = strdup("Android");
	}
	if (!bflow->os_name) {
		free(priv);
		return log_msg_ret("os", -ENOMEM);
	}

	if (priv->boot_mode == ANDROID_BOOT_MODE_BOOTLOADER) {
		/* Clear BCB */
		memset(command, 0, sizeof(command));
		ret = bcb_set(BCB_FIELD_COMMAND, command);
		if (ret < 0) {
			free(priv);
			return log_msg_ret("bcb set", ret);
		}
		ret = bcb_store();
		if (ret < 0) {
			free(priv);
			return log_msg_ret("bcb store", ret);
		}

		bflow->bootmeth_priv = priv;
		bflow->state = BOOTFLOWST_READY;
		return 0;
	}

	bflow->bootmeth_priv = priv;

	/* For recovery and normal boot, we need to scan the partitions */
	ret = android_read_slot_from_bcb(bflow, false);
	if (ret < 0) {
		log_err("read slot: %d", ret);
		goto free_priv;
	}

	ret = scan_boot_part(bflow->blk, priv);
	if (ret < 0) {
		log_debug("scan boot failed: err=%d\n", ret);
		goto free_priv;
	}

	if (priv->header_version >= 3) {
		ret = scan_vendor_boot_part(bflow->blk, priv);
		if (ret < 0) {
			log_debug("scan vendor_boot failed: err=%d\n", ret);
			goto free_priv;
		}
	}

	if (priv->header_version >= 4) {
		ret = scan_init_boot_part(bflow->blk, priv);
		if (ret < 0) {
			log_debug("scan init_boot failed: err=%d\n", ret);
			goto free_priv;
		}
	}

	ret = scan_dtbo_part(bflow->blk, priv);
	if (ret < 0) {
		log_debug("scan dtbo failed: err=%d\n", ret);
		goto free_priv;
	}

	/*
	 * Ignoring return code for the following configurations:
	 * these are not mandatory for booting.
	 */
	configure_serialno(bflow);
	configure_bootloader_version(bflow);
	configure_bootreason(bflow);
	configure_boot_devices(bflow);

	if (priv->boot_mode == ANDROID_BOOT_MODE_NORMAL && priv->slot) {
		ret = bootflow_cmdline_set_arg(bflow, "androidboot.force_normal_boot",
					       "1", false);
		if (ret < 0) {
			log_debug("normal_boot %d", ret);
			goto free_priv;
		}
	}

	bflow->state = BOOTFLOWST_READY;

	return 0;

 free_priv:
	free(priv);
	bflow->bootmeth_priv = NULL;
	return ret;
}

static int android_read_file(struct udevice *dev, struct bootflow *bflow,
			     const char *file_path, ulong addr,
			     enum bootflow_img_t type, ulong *sizep)
{
	/*
	 * Reading individual files is not supported since we only
	 * operate on whole mmc devices (because we require multiple partitions)
	 */
	return log_msg_ret("Unsupported", -ENOSYS);
}

/**
 * read_slotted_partition() - Read a partition by appending a slot suffix
 *
 * Most modern Android devices use Seamless Updates, where each partition
 * is duplicated. For example, the boot partition has boot_a and boot_b.
 * For more information, see:
 * https://source.android.com/docs/core/ota/ab
 * https://source.android.com/docs/core/ota/ab/ab_implement
 *
 * @blk: Block device to read
 * @name: Partition name to read
 * @slot: Nul-terminated slot suffixed to partition name ("a\0" or "b\0")
 * @image_size: Image size in bytes used when reading the partition
 * @addr: Address where the partition content is loaded into
 * Return: 0 if OK, negative errno on failure.
 */
static int read_slotted_partition(struct blk_desc *desc, const char *const name,
				  const char slot[2], ulong image_size, ulong addr,
				  ulong *part_size)
{
	struct disk_partition partition;
	char partname[PART_NAME_LEN];
	size_t partname_len;
	ulong num_blks = DIV_ROUND_UP(image_size, desc->blksz);
	int ret;
	u32 n;

	/*
	 * Ensure name fits in partname.
	 * For A/B, it should be <name>_<slot>\0
	 * For non A/B, it should be <name>\0
	 */
	if (CONFIG_IS_ENABLED(ANDROID_AB))
		partname_len = PART_NAME_LEN - 2 - 1;
	else
		partname_len = PART_NAME_LEN - 1;

	if (strlen(name) > partname_len)
		return log_msg_ret("name too long", -EINVAL);

	if (slot)
		sprintf(partname, "%s_%s", name, slot);
	else
		sprintf(partname, "%s", name);

	ret = part_get_info_by_name(desc, partname, &partition);
	if (ret < 0)
		return log_msg_ret("part", ret);

	/*
	 * The image size comes from the (untrusted) boot image header, so bound
	 * the read by the partition size: a valid image cannot be larger than
	 * the partition holding it.
	 */
	if (num_blks > partition.size)
		return log_msg_ret("image larger than partition", -EFBIG);

	if (CONFIG_IS_ENABLED(LMB) &&
	    lmb_read_check(addr, (phys_size_t)num_blks * desc->blksz)) {
		log_err("%s: load address %#lx overlaps reserved memory\n",
			partname, addr);
		return log_msg_ret("lmb", -EFAULT);
	}

	n = blk_dread(desc, partition.start, num_blks, map_sysmem(addr, 0));
	if (n < num_blks)
		return log_msg_ret("part read", -EIO);

	if (part_size)
		*part_size = (ulong)partition.size * desc->blksz;

	return 0;
}

#if CONFIG_IS_ENABLED(AVB_VERIFY)
static int avb_append_commandline_arg(struct bootflow *bflow, const char *arg)
{
	char *key, *value;
	int ret;

	/* arg may be a string constant: split a copy */
	key = strdup(arg);
	if (!key)
		return log_msg_ret("avb arg", -ENOMEM);
	value = key;
	strsep(&value, "=");

	ret = bootflow_cmdline_set_arg(bflow, key, value, false);
	free(key);
	if (ret < 0)
		return log_msg_ret("avb cmdline", ret);

	return 0;
}

static int avb_append_commandline(struct bootflow *bflow, char *cmdline)
{
	char *arg = strsep(&cmdline, " ");
	int ret;

	while (arg) {
		ret = avb_append_commandline_arg(bflow, arg);
		if (ret < 0)
			return ret;

		arg = strsep(&cmdline, " ");
	}

	return 0;
}

static int run_avb_verification(struct bootflow *bflow)
{
	struct blk_desc *desc = dev_get_uclass_plat(bflow->blk);
	struct android_priv *priv = bflow->bootmeth_priv;
	const char *requested_partitions[5] = {"boot", "vendor_boot"};
	int num_requested = 2;
	struct AvbOps *avb_ops;
	AvbSlotVerifyResult result;
	AvbSlotVerifyData *out_data = NULL;
	struct avb_root_of_trust rot;
	enum avb_boot_state boot_state;
	char *extra_args;
	char slot_suffix[3] = "";
	char partname[PART_NAME_LEN];
	bool unlocked = false;
	int ret;

	avb_ops = avb_ops_alloc(desc->uclass_id, desc->devnum);
	if (!avb_ops)
		return log_msg_ret("avb ops", -ENOMEM);

	if (priv->slot)
		sprintf(slot_suffix, "_%s", priv->slot);

	/*
	 * Hand libavb the buffers boot and vendor_boot were loaded into by
	 * boot_android_normal(), so the bytes it hashes are the bytes that get
	 * booted and the partitions are read only once. vendor_boot exists from
	 * boot image header version 3 on.
	 */
	snprintf(partname, sizeof(partname), "boot%s", slot_suffix);
	ret = avb_ops_add_preloaded(avb_ops, partname,
				    map_sysmem(priv->boot_addr, 0),
				    priv->boot_img_size, priv->boot_part_size);
	if (ret) {
		ret = log_msg_ret("avb preload boot", ret);
		goto out;
	}
	if (priv->header_version >= 3) {
		snprintf(partname, sizeof(partname), "vendor_boot%s",
			 slot_suffix);
		ret = avb_ops_add_preloaded(avb_ops, partname,
					    map_sysmem(priv->vendor_boot_addr, 0),
					    priv->vendor_boot_img_size,
					    priv->vendor_boot_part_size);
		if (ret) {
			ret = log_msg_ret("avb preload vendor_boot", ret);
			goto out;
		}
	}
	if (priv->init_boot_img_size) {
		snprintf(partname, sizeof(partname), INIT_BOOT_PART_NAME "%s",
			 slot_suffix);
		ret = avb_ops_add_preloaded(avb_ops, partname,
					    map_sysmem(priv->init_boot_addr, 0),
					    priv->init_boot_img_size,
					    priv->init_boot_part_size);
		if (ret) {
			ret = log_msg_ret("avb preload init_boot", ret);
			goto out;
		}
		requested_partitions[num_requested++] = INIT_BOOT_PART_NAME;
	}
	if (priv->dtbo_img_size) {
		snprintf(partname, sizeof(partname), DTBO_PART_NAME "%s",
			 slot_suffix);
		ret = avb_ops_add_preloaded(avb_ops, partname,
					    map_sysmem(priv->dtbo_addr, 0),
					    priv->dtbo_img_size,
					    priv->dtbo_part_size);
		if (ret) {
			ret = log_msg_ret("avb preload dtbo", ret);
			goto out;
		}
		requested_partitions[num_requested++] = DTBO_PART_NAME;
	}

	ret = avb_ops->read_is_device_unlocked(avb_ops, &unlocked);
	if (ret != AVB_IO_RESULT_OK) {
		ret = log_msg_ret("avb lock", -EIO);
		goto out;
	}

	result = avb_slot_verify(avb_ops,
				 requested_partitions,
				 slot_suffix,
				 unlocked,
				 AVB_HASHTREE_ERROR_MODE_RESTART_AND_INVALIDATE,
				 &out_data);

	if (!unlocked) {
		/* When device is locked, we only accept AVB_SLOT_VERIFY_RESULT_OK */
		if (result != AVB_SLOT_VERIFY_RESULT_OK) {
			printf("Verification failed, reason: %s\n",
			       str_avb_slot_error(result));
			ret = log_msg_ret("avb verify", -EIO);
			goto out;
		}
		boot_state = AVB_GREEN;
	} else {
		/*
		 * When the device is unlocked, boot the slot despite the
		 * errors for which libavb returns its data: a failed
		 * verification, a rollback index below the stored one, or
		 * a vbmeta key other than the trusted one
		 */
		if (result != AVB_SLOT_VERIFY_RESULT_OK &&
		    result != AVB_SLOT_VERIFY_RESULT_ERROR_VERIFICATION &&
		    result != AVB_SLOT_VERIFY_RESULT_ERROR_ROLLBACK_INDEX &&
		    result != AVB_SLOT_VERIFY_RESULT_ERROR_PUBLIC_KEY_REJECTED) {
			printf("Unlocked verification failed, reason: %s\n",
			       str_avb_slot_error(result));
			ret = log_msg_ret("avb verify unlocked", -EIO);
			goto out;
		}
		boot_state = AVB_ORANGE;
	}

	avb_get_root_of_trust(out_data, boot_state, unlocked, &rot);
	board_avb_root_of_trust(&rot);

	extra_args = avb_set_state(avb_ops, boot_state);
	if (extra_args) {
		/* extra_args will be modified after this. This is fine */
		ret = avb_append_commandline_arg(bflow, extra_args);
		if (ret < 0) {
			ret = log_msg_ret("avb cmdline", ret);
			goto out;
		}
	}

	if (result == AVB_SLOT_VERIFY_RESULT_OK) {
		ret = avb_append_commandline(bflow, out_data->cmdline);
		if (ret < 0) {
			ret = log_msg_ret("avb cmdline", ret);
			goto out;
		}
	}

	ret = 0;

 out:
	if (out_data)
		avb_slot_verify_data_free(out_data);
	avb_ops_free(avb_ops);

	return ret;
}
#else
static int run_avb_verification(struct bootflow *bflow)
{
	int ret;

	/* When AVB is unsupported, pass ORANGE state  */
	ret = bootflow_cmdline_set_arg(bflow,
				       "androidboot.verifiedbootstate",
				       "orange", false);
	if (ret < 0)
		return log_msg_ret("avb cmdline", ret);

	return 0;
}
#endif /* AVB_VERIFY */

/**
 * android_apply_dtbo() - Build the devicetree for the kernel
 *
 * Copy the devicetree selected by the adtb_idx environment variable out of
 * the boot images to fdt_addr_r and apply an entry of the DTBO image to it,
 * then tell Android which entry was applied. The entry is the first one
 * whose id field matches the adtbo_id environment variable if that is set,
 * or the one selected by adtbo_idx otherwise.
 *
 * @bflow: Bootflow being booted
 * @fdt_addrp: Returns the address of the devicetree
 * Return: 0 if OK, negative errno on failure
 */
static int android_apply_dtbo(struct bootflow *bflow, ulong *fdt_addrp)
{
	struct android_priv *priv = bflow->bootmeth_priv;
	ulong fdt_addr = env_get_hex("fdt_addr_r", 0);
	u32 dtb_idx = env_get_ulong("adtb_idx", 10, 0);
	u32 dtbo_idx = env_get_ulong("adtbo_idx", 10, 0);
	ulong vendor_boot_addr = -1;
	ulong dtb_addr, dtbo_addr;
	u32 dtb_size, dtbo_size, size;
	char idx[11];
	void *fdt, *overlay;
	int ret;

	if (!fdt_addr)
		return log_msg_ret("fdt_addr_r", -EINVAL);

	if (priv->header_version >= 3)
		vendor_boot_addr = priv->vendor_boot_addr;

	if (!android_image_get_dtb_by_index(priv->boot_addr, vendor_boot_addr,
					    dtb_idx, &dtb_addr, &dtb_size))
		return log_msg_ret("dtb", -ENOENT);

	if (env_get("adtbo_id")) {
		u32 id = env_get_ulong("adtbo_id", 16, 0);

		if (!android_dt_get_index_by_id(priv->dtbo_addr, id, &dtbo_idx))
			log_warning("No DTBO entry with id %#x, using entry %u\n",
				    id, dtbo_idx);
	}

	if (!android_dt_get_fdt_by_index(priv->dtbo_addr, dtbo_idx,
					 &dtbo_addr, &dtbo_size))
		return log_msg_ret("dtbo entry", -ENOENT);

	/* Leave room for what the overlay adds */
	size = ALIGN(dtb_size + dtbo_size, SZ_4K) + SZ_64K;
	fdt = map_sysmem(fdt_addr, size);
	ret = fdt_open_into(map_sysmem(dtb_addr, 0), fdt, size);
	if (ret)
		return log_msg_ret("fdt open", -EINVAL);

	/*
	 * The entries of a DTBO image are not necessarily 8-byte aligned, as
	 * libfdt needs them to be, and applying an overlay modifies it: apply
	 * a copy
	 */
	overlay = malloc(dtbo_size);
	if (!overlay)
		return log_msg_ret("overlay", -ENOMEM);
	memcpy(overlay, map_sysmem(dtbo_addr, dtbo_size), dtbo_size);
	ret = fdt_overlay_apply_verbose(fdt, overlay);
	free(overlay);
	if (ret)
		return log_msg_ret("fdt overlay", -EINVAL);

	fdt_pack(fdt);

	snprintf(idx, sizeof(idx), "%u", dtbo_idx);
	ret = bootflow_cmdline_set_arg(bflow, "androidboot.dtbo_idx", idx,
				       false);
	if (ret < 0)
		return log_msg_ret("dtbo_idx", ret);

	*fdt_addrp = fdt_addr;

	return 0;
}

static int append_bootargs_to_cmdline(struct bootflow *bflow)
{
	char *bootargs;
	int len = 0;

	/*
	 * Check any additionnal bootargs coming from U-Boot env. If any,
	 * merge them with the current cmdline
	 */
	bootargs = env_get("bootargs");
	if (bootargs) {
		len += strlen(bootargs) + 1; /* Extra space character needed */
		len += strlen(bflow->cmdline);

		char *newcmdline = malloc(len + 1); /* +1 for the '\0' */

		if (!newcmdline)
			return log_msg_ret("newcmdline malloc", -ENOMEM);

		strcpy(newcmdline, bootargs);
		strcat(newcmdline, " ");
		strcat(newcmdline, bflow->cmdline);

		/* Free the previous cmdline and replace it */
		free(bflow->cmdline);
		bflow->cmdline = newcmdline;
	}

	return 0;
}

static int boot_android_normal(struct bootflow *bflow)
{
	struct blk_desc *desc = dev_get_uclass_plat(bflow->blk);
	struct android_priv *priv = bflow->bootmeth_priv;
	int ret;
	ulong loadaddr = env_get_hex("loadaddr", 0);
	ulong vloadaddr = env_get_hex("vendor_boot_comp_addr_r", 0);
	ulong iloadaddr = env_get_hex("init_boot_addr_r", 0);
	ulong dtbo_loadaddr = env_get_hex("dtbo_addr_r", 0);
	ulong fdt_addr = 0;

	/*
	 * Load the images first and verify them in place: libavb hashes these
	 * buffers (see run_avb_verification()), so a storage device that
	 * returns different data on a second read cannot slip past the check.
	 */
	ret = read_slotted_partition(desc, "boot", priv->slot, priv->boot_img_size,
				     loadaddr, &priv->boot_part_size);
	if (ret < 0)
		return log_msg_ret("read boot", ret);
	priv->boot_addr = loadaddr;

	if (priv->header_version >= 3) {
		ret = read_slotted_partition(desc, "vendor_boot", priv->slot,
					     priv->vendor_boot_img_size, vloadaddr,
					     &priv->vendor_boot_part_size);
		if (ret < 0)
			return log_msg_ret("read vendor_boot", ret);
		priv->vendor_boot_addr = vloadaddr;
	}

	if (priv->init_boot_img_size) {
		if (!iloadaddr)
			return log_msg_ret("init_boot_addr_r", -EINVAL);

		ret = read_slotted_partition(desc, INIT_BOOT_PART_NAME,
					     priv->slot,
					     priv->init_boot_img_size,
					     iloadaddr,
					     &priv->init_boot_part_size);
		if (ret < 0)
			return log_msg_ret("read init_boot", ret);
		priv->init_boot_addr = iloadaddr;
	}

	if (priv->dtbo_img_size) {
		if (!dtbo_loadaddr)
			return log_msg_ret("dtbo_addr_r", -EINVAL);

		ret = read_slotted_partition(desc, DTBO_PART_NAME, priv->slot,
					     priv->dtbo_img_size, dtbo_loadaddr,
					     &priv->dtbo_part_size);
		if (ret < 0)
			return log_msg_ret("read dtbo", ret);
		priv->dtbo_addr = dtbo_loadaddr;
	}

	ret = run_avb_verification(bflow);
	if (ret < 0)
		return log_msg_ret("avb", ret);

	/* Read slot once more to decrement counter from BCB */
	ret = android_read_slot_from_bcb(bflow, true);
	if (ret < 0)
		return log_msg_ret("read slot", ret);

	if (priv->header_version >= 3)
		set_avendor_bootimg_addr(vloadaddr);
	set_ainit_bootimg_addr(priv->init_boot_img_size ? iloadaddr : -1);
	set_abootimg_addr(loadaddr);

	if (CONFIG_IS_ENABLED(OF_LIBFDT_OVERLAY) && priv->dtbo_img_size) {
		ret = android_apply_dtbo(bflow, &fdt_addr);
		if (ret < 0)
			return log_msg_ret("apply dtbo", ret);
	}

	if (priv->slot)
		free(priv->slot);

	ret = append_bootargs_to_cmdline(bflow);
	if (ret < 0)
		return log_msg_ret("bootargs append", ret);

	ret = bootm_boot_start(loadaddr, fdt_addr, bflow->cmdline);

	return log_msg_ret("boot", ret);
}

static int boot_android_recovery(struct bootflow *bflow)
{
	int ret;

	ret = boot_android_normal(bflow);

	return log_msg_ret("boot", ret);
}

static int boot_android_bootloader(struct bootflow *bflow)
{
	int ret;

	ret = run_command("fastboot usb 0", 0);
	do_reset(NULL, 0, 0, NULL);

	return log_msg_ret("boot", ret);
}

static int android_boot(struct udevice *dev, struct bootflow *bflow)
{
	struct android_priv *priv = bflow->bootmeth_priv;
	int ret;

	switch (priv->boot_mode) {
	case ANDROID_BOOT_MODE_NORMAL:
		ret = boot_android_normal(bflow);
		break;
	case ANDROID_BOOT_MODE_RECOVERY:
		ret = boot_android_recovery(bflow);
		break;
	case ANDROID_BOOT_MODE_BOOTLOADER:
		ret = boot_android_bootloader(bflow);
		break;
	default:
		printf("ANDROID: Unknown boot mode %d. Running fastboot...\n",
		       priv->boot_mode);
		boot_android_bootloader(bflow);
		/* Tell we failed to boot since boot mode is unknown */
		ret = -EFAULT;
	}

	return ret;
}

static int android_bootmeth_bind(struct udevice *dev)
{
	struct bootmeth_uc_plat *plat = dev_get_uclass_plat(dev);

	plat->desc = "Android boot";
	plat->flags = BOOTMETHF_ANY_PART;

	return 0;
}

static struct bootmeth_ops android_bootmeth_ops = {
	.check		= android_check,
	.read_bootflow	= android_read_bootflow,
	.read_file	= android_read_file,
	.boot		= android_boot,
};

static const struct udevice_id android_bootmeth_ids[] = {
	{ .compatible = "u-boot,android" },
	{ }
};

U_BOOT_DRIVER(bootmeth_android) = {
	.name		= "bootmeth_android",
	.id		= UCLASS_BOOTMETH,
	.of_match	= android_bootmeth_ids,
	.ops		= &android_bootmeth_ops,
	.bind		= android_bootmeth_bind,
};
