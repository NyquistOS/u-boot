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

#endif /* __MT6765_H */
