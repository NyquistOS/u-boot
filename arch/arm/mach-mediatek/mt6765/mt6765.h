/* SPDX-License-Identifier: GPL-2.0 */

#ifndef __MT6765_H
#define __MT6765_H

/**
 * mt6765_read_reset_status() - Export the reset cause and reboot mode
 *
 * Sets the "bootreason" and, if Linux or the preloader requested one,
 * "reboot_mode" environment variables from the TOPRGU registers and the
 * preloader information in the BL31 handoff devicetree.
 *
 * @blob: BL31 handoff devicetree, or NULL if there is none
 */
void mt6765_read_reset_status(const void *blob);

/**
 * mt6765_spm_fw_handoff() - Hand the SPM firmware to BL31
 *
 * Loads the SPM firmware from the eMMC and hands it to BL31, which needs it
 * to suspend the system. Called once, right before the OS is started.
 */
void mt6765_spm_fw_handoff(void);

/**
 * mt6765_boot_info_handoff() - Hand the root of trust to BL31 and commit it
 *
 * Passes the root of trust of the slot being booted, as board_avb_root_of_trust()
 * recorded it, to BL31 for Trusty's KeyMint and commits it there, or, if no
 * slot was verified, one that says the OS is unverified. Called once, right
 * before the OS is started.
 */
void mt6765_boot_info_handoff(void);

#endif /* __MT6765_H */
