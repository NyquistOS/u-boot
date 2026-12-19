// SPDX-License-Identifier: GPL-2.0
/*
 * Trusted AVB root key of the ZAQE P30 builds
 */

#include <avb_verify.h>
#include <string.h>
#include <u-boot/sha256.h>

/*
 * SHA-256 of the AVB public key (avbtool extract_public_key format) that
 * signs vbmeta: the device owner's RSA-2048 key, NYQUIST_AVB_KEY in the
 * Android build. A vbmeta signed with any other key is reported as
 * unverified (orange state on an unlocked device; refused on a locked one).
 */
static const u8 p30_avb_root_key_digest[SHA256_SUM_LEN] = {
	0x92, 0xe7, 0x3f, 0x00, 0xbb, 0xe5, 0x62, 0xae,
	0x59, 0x8a, 0x51, 0x08, 0xa4, 0x5c, 0xb0, 0xd0,
	0x50, 0x26, 0x7b, 0xec, 0xe2, 0x31, 0x3e, 0xd2,
	0x80, 0x1f, 0x03, 0x77, 0x51, 0x8f, 0x90, 0xa9,
};

AvbIOResult avb_read_root_key_digest(AvbOps *ops, uint8_t *digest)
{
	memcpy(digest, p30_avb_root_key_digest, SHA256_SUM_LEN);

	return AVB_IO_RESULT_OK;
}
