/* SPDX-License-Identifier: GPL-2.0 */

#ifndef __MT6765_H
#define __MT6765_H

/**
 * mt6765_read_reset_status() - Export the reset cause and reboot mode
 *
 * Sets the "bootreason" and, if Linux requested one, "reboot_mode"
 * environment variables from the TOPRGU registers.
 */
void mt6765_read_reset_status(void);

#endif /* __MT6765_H */
