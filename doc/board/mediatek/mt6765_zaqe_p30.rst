.. SPDX-License-Identifier: GPL-2.0+

ZAQE P30 (MediaTek MT6765)
==========================

The ZAQE P30 is a portable audio player built around the MediaTek MT6765
(Helio P35) SoC, with 3 or 4 GiB of LPDDR4X and an eMMC. It runs Android
with A/B slots (boot image header version 4 with ``vendor_boot`` and
``init_boot``).

Boot chain
----------

.. code-block:: none

    BootROM -> MediaTek preloader (stock, AArch32)
            -> TF-A BL31 (tee_a / tee_b partition)
            -> U-Boot (lk_a / lk_b partition, AArch64 EL2)
            -> Linux

U-Boot replaces MediaTek's LK. The stock preloader loads it at 0x48000000 and
TF-A BL31 enters it at EL2 with the MMU off. BL31 passes, in ``x0``, the
address of a small devicetree holding

* ``/memory``: the DRAM detected by the preloader (3 or 4 GiB),
* ``/reserved-memory``: every region reserved by the preloader and BL31.

U-Boot sizes DRAM from it, relocates itself below 4 GiB and clear of those
regions, reserves them in LMB and copies them into the devicetree passed to
the OS. If no such devicetree is found, the ``/memory`` node of the U-Boot
devicetree (3 GiB) is used instead.

Supported hardware
------------------

* Clocks (apmixedsys, topckgen, infracfg), pin controller and GPIOs
* eMMC (MSDC0) in HS200 mode
* microSD card slot (MSDC1) with card detect on GPIO1
* MT6357 PMIC regulators, through the PMIC wrapper set up by the preloader
* USB 2.0 device mode (MUSB with T-PHY) for fastboot
* TOPRGU watchdog, reset through PSCI
* UART0 at 921600 baud
* Play/Pause button (GPIO9), Previous and Next buttons (keypad KPCOL0 and
  KPCOL1) and the volume wheel (rotary encoder on GPIO11 and GPIO10)
* The 480x854 display: ILI9806E panel on a 2-lane MIPI-DSI link (reset on
  GPIO45), with its backlight dimmed by the display PWM (GPIO43)

Do not change the configuration of GPIO145 to GPIO147: they connect the PMIC
wrapper (PWRAP_SPI0) to the PMIC, and the board no longer boots if they are
reconfigured.

Building
--------

U-Boot needs GCC 10 or newer, or clang. With a GNU cross toolchain:

.. code-block:: bash

    export CROSS_COMPILE=aarch64-linux-gnu-
    make mt6765_zaqe_p30_defconfig
    make

The GCC 9.2 bundled with MediaTek's Android tree is too old, but its clang
works without any GNU tools (see :doc:`../../build/clang`):

.. code-block:: bash

    export PATH=<android>/prebuilts/clang/host/linux-x86/clang-<version>/bin:$PATH
    make LLVM=1 CROSS_COMPILE=aarch64-linux-gnu- mt6765_zaqe_p30_defconfig
    make LLVM=1 CROSS_COMPILE=aarch64-linux-gnu-

The host tools need the usual build dependencies (see
:doc:`../../build/gcc`). Without ``swig``, ``NO_PYTHON=1`` uses an installed
pylibfdt instead of building it. Without the OpenSSL engine header
(``openssl/engine.h``, a separate package on some distributions), disable
signing support in the host tools before building:

.. code-block:: bash

    scripts/config -d TOOLS_LIBCRYPTO -d TOOLS_KWBIMAGE
    make LLVM=1 CROSS_COMPILE=aarch64-linux-gnu- olddefconfig

This produces ``u-boot-lk.img``: ``u-boot.bin`` behind the 512-byte MediaTek
partition header that the preloader expects, built by binman with
``mkimage -T mtk_image -a 0xffffffff -n "lk=1;lkname=lk"``. The load address
in the header must be 0xffffffff: the preloader then loads the payload at its
default address (0x48000000), while an explicit address in that area trips
its overlap check.

Secure boot is disabled in the efuses, but while the device's ``seccfg`` is
locked the preloader still verifies the ``lk`` and ``tee`` images, against the
certificates of MediaTek's verified-boot format: a key certificate signed with
the board's root key, then a certificate over the image header and payload
signed with that key (like the BSP's ``lk-verified.img``). On such a device
``u-boot-lk.img`` and the BL31 image must be wrapped and signed that way, with
the board's keys; the preloader refuses an unsigned image and the device does
not boot. With ``seccfg`` unlocked, the plain ``u-boot-lk.img`` boots.

Flashing
--------

Write the image to the ``lk_a`` and ``lk_b`` partitions (1 MiB each), or at
least to the one of the active slot, for example from the stock LK's or
U-Boot's fastboot or with a MediaTek download tool. Android A/B updates can
carry both images, so that each slot has the bootloaders of its system.

Booting
-------

U-Boot boots right away (``bootdelay`` is 0) with the Android bootmeth:

* The ``misc`` partition is called ``para`` on this device
  (``CONFIG_BCB_PART_NAME``). Its bootloader message selects normal boot,
  recovery or fastboot mode.
* The preloader already selects the slot and counts the boot attempts, so
  U-Boot boots the slot with the highest priority without touching the retry
  counters (``CONFIG_ANDROID_AB_TRIES_BY_PREV_STAGE``). This keeps the
  bootloader and the OS on the same slot.
* ``boot``, ``vendor_boot``, ``init_boot`` and ``dtbo`` of that slot are
  loaded and verified with AVB. There is no storage for the lock state, so the
  device is treated as unlocked (``androidboot.verifiedbootstate=orange``) and
  verification errors are reported but not fatal. U-Boot does not add a delay
  in the orange state.
* The devicetree is taken from ``vendor_boot`` and an entry of the DTBO image
  is applied to it. Like stock LK, U-Boot reads the board ID straps
  (GPIO163 and GPIO164, ``board-id-gpios`` in ``/config``) and sets
  ``adtbo_id`` to the board ID (0 to 3): the entry with that id is used, or
  the first entry if there is none (see ``adtb_idx`` and ``adtbo_idx``). The
  ``androidboot.*`` arguments are passed in the bootconfig section.

* ``reboot bootloader`` and ``reboot recovery`` from Linux are honoured: the
  reboot mode that Linux leaves in the TOPRGU is read and cleared at start-up
  (``reboot_mode`` variable). So is a recovery or fastboot boot mode chosen
  by the preloader (``mediatek,boot-mode`` in the BL31 devicetree), for
  example after an A/B rollback. Recovery is entered by writing
  ``boot-recovery`` to the bootloader message, as Android itself does.
  The ``bootonce-bootloader`` request that Android writes to the bootloader
  message for ``reboot bootloader`` is followed too, before the fastboot
  window at start-up (a kernel without a reboot-mode node leaves only that
  request), and fastboot mode clears it, so that the next boot starts
  Android again.
* The kernel gets ``androidboot.serialno`` (from the ``proinfo`` partition
  like stock LK, or from the eMMC CID if that holds none; the same number is
  the USB serial number), ``androidboot.bootreason`` (from the TOPRGU reset
  status: ``reboot``, ``reboot,<mode>``, ``watchdog`` or ``hard``; for a
  cold boot, ``cold,powerkey``, ``cold,charger`` or ``cold,rtc`` from the
  preloader's ``mediatek,boot-reason``, or ``cold``),
  ``androidboot.boot_devices=soc/11230000.mmc`` and the
  ``androidboot.vbmeta.*`` and ``androidboot.verifiedbootstate`` arguments
  from AVB.
* A ``kaslr-seed`` is added to ``/chosen`` if BL31 implements the Arm SMCCC
  TRNG interface; the MT6765 TRNG is only accessible from the secure world.
  Without it, U-Boot prints ``No RNG device`` and boots without a seed.

* Right before the kernel is started, the SPM firmware is read from the
  ``spmfw`` partition of the booted slot and handed to BL31, which needs it
  for system suspend (SiP call ``MTK_SIP_KERNEL_SPM_ARGS``). The call is made
  even without firmware, so that the OS cannot provide one later.

The kernel may be an uncompressed ``Image``, gzip compressed (``Image.gz``,
as on stock firmware) or in the LZ4 frame format; the legacy LZ4 format of
the kernel build's ``Image.lz4`` is not supported. It is decompressed to
``kernel_addr_r``, up to 64 MiB (``CONFIG_SYS_BOOTM_LEN``). The load
addresses in the boot image headers are ignored in favour of
``kernel_addr_r`` and ``ramdisk_addr_r``. The range 0x50000000 - 0x51ffffff
is kept free for a future Trusty carveout.

What the kernel gets, for an Android Common Kernel (GKI):

* It is entered in EL2, so that KVM, including protected KVM
  (``kvm-arm.mode=protected``), can be used.
* The ramdisk is the vendor ramdisk (all its fragments), then the
  ``init_boot`` ramdisk (or the ``boot`` one if there is no ``init_boot``),
  then the bootconfig: the ``vendor_boot`` bootconfig section and the
  ``androidboot.*`` arguments of U-Boot, with the bootconfig trailer. The
  bootconfig is created even if ``vendor_boot`` has no bootconfig section.
  The kernel finds it if ``bootconfig`` is on its command line, which the
  GKI configuration builds in.
* The command line is U-Boot's own arguments, then those of ``boot`` and
  ``vendor_boot``. It replaces ``/chosen/bootargs`` of the devicetree, so
  arguments that the devicetree sets there are lost.
* ``/memory`` lists the DRAM that BL31 found, and ``/reserved-memory`` gets
  the preloader and BL31 reservations (see the BL31 documentation): a node
  of the kernel devicetree with exactly the same range is kept, so a driver
  can find a reservation by its compatible (for example ``ramoops`` on the
  preloader's ``pstore`` region, 0x47c90000, 0xe0000 bytes); other ranges
  get a new node. ``/chosen`` gets ``linux,initrd-start`` and
  ``linux,initrd-end``, and ``kaslr-seed`` (see above).
* The eMMC pins (MSDC0) have two pinouts, selected by a pin trap that the
  SoC latches at reset; the P30 uses the one in GPIO mode 2. As MediaTek's
  LK does, U-Boot then swaps the first and second halves of the six
  ``pinctrl-names`` of the eMMC node (``mmc@11230000``), so that
  ``default`` names the mode 2 pinout. The kernel devicetree lists the
  mode 1 states first and the mode 2 states last.

Display
-------

The console is on the UART only, whose pads are inside the device. The display
shows the logo from the moment U-Boot starts it until the OS draws its first
frame, or one of the screens of the ``bootui`` command
(``board/mediatek/mt6765/ui``): fastboot, the boot menu, and a menu for when
Android does not start. ``mkassets.py`` there makes ``assets.bin.gz``, the
pictures and glyphs that are linked into U-Boot.

The frame buffer is scanned out by the overlay (OVL0), and goes through the
engines that the Linux driver uses as well (OVL0 2L, RDMA0, COLOR0, CCORR0,
AAL0, GAMMA0 and DITHER0) to DSI0, so that Linux can take over the running
pipeline. The panel is set up with the command table of the stock boot loader.

If the devicetree of the OS has a ``simple-framebuffer`` node in ``/chosen``
with a ``display`` phandle to an enabled node, U-Boot takes it for a promise
that the driver takes over the display: it leaves the pipeline, the panel and
the backlight on, fills in the node and enables it, and reserves the frame
buffer. The reservation, ``/reserved-memory/framebuffer@...``, has an
``iommu-addresses`` property and is the ``memory-region`` of OVL0, so that the
IOMMU driver keeps the frame buffer mapped where the overlay reads it. For any
other OS, the DSI driver shuts the pipeline down.

The backlight is driven by the display PWM, as in the stock kernel
devicetree. The stock LK, however, also programs the backlight driver of a
MediaTek MT6370 PMU over I2C; if that chip is fitted and its LED driver is
off at reset, the backlight stays dark even though the panel is running.

Boot menu
---------

Hold Next while powering on to get the boot menu: start Android, recovery
mode, fastboot mode, restart or power off. Previous, Next and the volume wheel
move the cursor (turning the wheel clockwise moves down), Play/Pause selects.
On the UART, the arrow keys and Enter do the same. After five minutes without
any key the device turns off, so that a menu does not empty the battery.

Charging
--------

When the charger turned the device on (``cold,charger``), or Linux restarted
with the ``charger`` reboot mode, Android is started with
``androidboot.mode=charger`` and only shows its charging screen. A key held at
power-on, a fastboot command or a recovery request in the BCB comes first.

Fastboot
--------

To enter fastboot mode, hold Play/Pause while powering on, or run
``fastboot reboot bootloader``. The display shows the state of the device and
what the host does, with a menu to leave fastboot. The fastboot buffer is 256 MiB at
0x58000000. AVB uses a separate 16 MiB bounce buffer at 0x68000000: it must
not overlap ``loadaddr``, where the boot image is preloaded before it is
verified. The preloader and BL31 decide at run time where some of their
reservations go, so the fastboot and AVB buffers and every image load are
checked against the reserved regions in LMB; U-Boot refuses to use a buffer
that overlaps one rather than overwrite it.

Downloads are received with the DMA controller of the MUSB
(``CONFIG_USB_INVENTRA_DMA``): it fills the 4 KiB USB requests of the
fastboot gadget, which are then copied to the download buffer. Short packets,
the control requests and the replies to the host are still copied out of or
into the endpoint FIFOs by the CPU.

The watchdog started by the preloader keeps running. U-Boot services it with
a 15 second timeout and, right before it starts the kernel, restarts it with
the timeout set by ``CONFIG_WATCHDOG_OS_TIMEOUT_MSECS`` (30 seconds, as stock
LK did; the hardware allows up to 31.98 seconds). The kernel must start
servicing it within that time; with a GKI kernel the MediaTek watchdog driver
is a module, so it has to be loaded from the first stage ramdisk.

What the MediaTek BSP kernel expects from LK
--------------------------------------------

U-Boot boots kernels that use upstream-style devicetrees. The MediaTek BSP
6.6 kernel used by the stock firmware additionally depends on data and
hardware state that LK provides and U-Boot deliberately does not. For
reference, LK:

* passes ``androidboot.dtb_idx``, ``root=/dev/ram`` and ``gpt=1``, and
  moves the vbmeta digest to ``/firmware/android`` (with
  ``hardware = "mt6762"``); U-Boot passes the standard arguments listed
  above instead,
* adds ``/chosen`` properties: ``atag,boot`` (boot mode, read by the charger,
  battery, MMC, RTC and modem drivers), ``atag,devinfo`` (efuse data for the
  nvmem driver), ``atag,videolfb`` (the framebuffer left on by LK),
  ``ccci,modem_info_v2``, the ``atag,fg_*`` and ``atag,shutdown_time`` fuel
  gauge data, ``ram_console``, ``log_store`` and ``mrdump,*``,
* rewrites ``/memory`` to span all of DRAM and adds one ``/reserved-memory``
  node per preloader / LK reservation (framebuffer, SCP, SPM, modem, ...);
  U-Boot covers this through the BL31 devicetree, but only for the
  reservations the preloader and BL31 make,
* fills in ``/soc/emicen``, ``/emimpu``, ``/dramc``, the
  ``armpll_ll_enable`` property of ``/apmixed`` and the SCP status, and
  reorders the MSDC0 pinctrl states depending on a GPIO strap,
* verifies the DTBO image with MediaTek's image signature instead of AVB,
* leaves the display panel lit, loads the SCP loader and firmware and the
  modem images,
* issues the DEVAPC, crypto engine and root-of-trust (lock state, vbmeta
  digest) SMCs,
* enters a 32-bit-built kernel image through the MediaTek SMC 0x82000115.

None of this is needed to boot a kernel with upstream drivers.

Status
------

Nothing has been tested on hardware yet.
