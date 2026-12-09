.. SPDX-License-Identifier: GPL-2.0+:

Android Bootmeth
================

Android provides a mechanism for booting its Operating System from eMMC storage,
described on `source.android.com <https://source.android.com/docs/core/architecture/bootloader>`_.

Android has strong requirements about partitioning layout which are described
`here <https://source.android.com/docs/core/architecture/partitions>`_.
Because multiple partitions are required, this bootmeth only operates on whole mmc
devices which have a valid partition table.

When invoked on a bootdev, this bootmeth searches for the ``misc`` partition in order
to read the *boot mode*, which can be one of following (on devices where the
partition has another name, set ``CONFIG_BCB_PART_NAME`` accordingly):

Normal
  Boot the regular Android Operating System.

Recovery
  Boot a slimmed down Recovery Operating System. Can be used
  to factory reset the device or to apply system updates.

Bootloader
  Stay in U-Boot and wait for fastboot commands from the host.

After the *boot mode* has been determined, this bootmeth will read the *slot suffix*
from the ``misc`` partition. For details about slots, see
`the AOSP documentation <https://source.android.com/docs/core/ota/ab#slots>`_.

When both the *boot mode* and the *slot suffix* are known, the bootflow is created.
Besides ``androidboot.slot_suffix``, the bootmeth adds these arguments for
Android:

``androidboot.serialno``
    the ``serial#`` environment variable, if set
``androidboot.bootloader``
    the U-Boot version
``androidboot.bootreason``
    the ``bootreason`` environment variable, if set (boards fill it in from
    their reset status, e.g. ``reboot,bootloader`` or ``watchdog``)
``androidboot.boot_devices``
    the path of the platform device holding the partitions, as Linux names it
    from the devicetree, e.g. ``soc/11230000.mmc``; init creates the
    ``/dev/block/by-name`` links from it

The last two are not added if they are already given in ``bootargs``.

When the bootflow is booted, the bootmeth reads the kernel, the boot arguments and
the vendor ramdisk.
The ``boot`` image is loaded at ``loadaddr`` and the ``vendor_boot`` image at
``vendor_boot_comp_addr_r``. From boot image header version 4 on, the generic
ramdisk may be in an ``init_boot`` partition instead: if that partition holds an
image, it is loaded at ``init_boot_addr_r`` and its ramdisk is used.
It then boots the kernel using bootm. The relevant devicetree blob is extracted
from the ``boot`` partition based on the ``adtb_idx`` environment variable.

If ``CONFIG_OF_LIBFDT_OVERLAY`` is enabled and a ``dtbo`` partition holds an
Android DTBO image, that image is loaded at ``dtbo_addr_r`` and verified along
with the boot images. The devicetree blob is then copied to ``fdt_addr_r``, a
DTBO entry is applied to it, and ``androidboot.dtbo_idx`` tells Android which
entry that was. If the ``adtbo_id`` environment variable is set (in hex, for
example by the board from its hardware revision), the first entry whose ``id``
field has that value is used. Otherwise, or if there is no such entry, the entry
selected by the ``adtbo_idx`` environment variable (0 by default) is used.

The compatible string "u-boot,android" is used for the driver. It is present
if `CONFIG_BOOTMETH_ANDROID` is enabled.
