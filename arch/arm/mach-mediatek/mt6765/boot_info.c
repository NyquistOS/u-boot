// SPDX-License-Identifier: GPL-2.0
/*
 * MT6765 root of trust handoff
 *
 * Trusty's KeyMint binds its keys to the root of trust verified boot
 * established: the verified boot state, the lock state, the vbmeta key and
 * digest and the boot patch level. Trusty runs before the bootloader, so the
 * bootloader hands the root of trust of the slot it boots to BL31 right before
 * it starts the OS, and commits it there; KeyMint reads it from BL31, which
 * neither the OS can change nor read back.
 *
 * The record is committed whatever is booted: if no slot went through
 * verified boot, it says the OS is unverified. Otherwise the OS could
 * commit one of its own.
 */

#include <avb_verify.h>
#include <log.h>
#include <stdio.h>
#include <asm/byteorder.h>
#include <linux/arm-smccc.h>
#include <linux/build_bug.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include <linux/types.h>
#include "mt6765.h"

#define MT6765_SIP_BOOT_INFO_SET	0xc2000601
#define MT6765_SIP_BOOT_INFO_COMMIT	0xc2000602

#define BOOT_INFO_VERSION		1
#define BOOT_INFO_WORDS_PER_CALL	3

/* The BL31 record (struct mt6765_boot_info), little endian */
struct mt6765_boot_info {
	__le32 version;
	__le32 verified_boot_state;	/* enum avb_boot_state */
	__le32 device_locked;
	__le32 boot_patchlevel;		/* YYYYMMDD, 0 if not known */
	u8 verified_boot_key[32];
	u8 verified_boot_hash[32];
} __packed;

static struct avb_root_of_trust boot_rot;
static bool boot_rot_valid;

void board_avb_root_of_trust(const struct avb_root_of_trust *rot)
{
	boot_rot = *rot;
	boot_rot_valid = true;
}

static const char *const boot_state_names[] = {
	[AVB_GREEN]	= "green",
	[AVB_YELLOW]	= "yellow",
	[AVB_ORANGE]	= "orange",
	[AVB_RED]	= "red",
};

void mt6765_boot_info_handoff(void)
{
	union {
		struct mt6765_boot_info info;
		__le64 words[sizeof(struct mt6765_boot_info) / sizeof(u64)];
	} rec;
	struct arm_smccc_res res;
	size_t i;

	BUILD_BUG_ON(sizeof(rec.info) != 80);
	BUILD_BUG_ON(sizeof(rec.info.verified_boot_key) !=
		     sizeof(boot_rot.key_digest));
	BUILD_BUG_ON(sizeof(rec.info.verified_boot_hash) !=
		     sizeof(boot_rot.vbmeta_digest));

	if (!boot_rot_valid) {
		/* Nothing was verified: this bootloader is always unlocked */
		memset(&boot_rot, 0, sizeof(boot_rot));
		boot_rot.boot_state = AVB_ORANGE;
		boot_rot.unlocked = true;
	}

	memset(&rec, 0, sizeof(rec));
	rec.info.version = cpu_to_le32(BOOT_INFO_VERSION);
	rec.info.verified_boot_state = cpu_to_le32(boot_rot.boot_state);
	rec.info.device_locked = cpu_to_le32(!boot_rot.unlocked);
	rec.info.boot_patchlevel = cpu_to_le32(boot_rot.boot_patchlevel);
	memcpy(rec.info.verified_boot_key, boot_rot.key_digest,
	       sizeof(rec.info.verified_boot_key));
	memcpy(rec.info.verified_boot_hash, boot_rot.vbmeta_digest,
	       sizeof(rec.info.verified_boot_hash));

	for (i = 0; i < ARRAY_SIZE(rec.words); i += BOOT_INFO_WORDS_PER_CALL) {
		u64 w[BOOT_INFO_WORDS_PER_CALL] = { 0 };
		size_t n;

		for (n = 0; n < BOOT_INFO_WORDS_PER_CALL &&
		     i + n < ARRAY_SIZE(rec.words); n++)
			w[n] = le64_to_cpu(rec.words[i + n]);

		arm_smccc_smc(MT6765_SIP_BOOT_INFO_SET, i * sizeof(u64),
			      w[0], w[1], w[2], 0, 0, 0, &res);
		if (res.a0) {
			printf("TEE:   root of trust not accepted (%ld)\n",
			       (long)res.a0);
			return;
		}
	}

	arm_smccc_smc(MT6765_SIP_BOOT_INFO_COMMIT, sizeof(rec.info), 0, 0, 0,
		      0, 0, 0, &res);
	if (res.a0)
		printf("TEE:   root of trust not committed (%ld)\n",
		       (long)res.a0);
	else
		printf("TEE:   root of trust: %s%s, %slocked, patch level %u\n",
		       boot_state_names[boot_rot.boot_state],
		       boot_rot_valid ? "" : " (not verified)",
		       boot_rot.unlocked ? "un" : "", boot_rot.boot_patchlevel);
}
