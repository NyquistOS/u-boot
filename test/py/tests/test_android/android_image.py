# SPDX-License-Identifier: GPL-2.0
"""Helpers to create Android disk images for sandbox testing."""

import collections
import os
import struct

import utils
from test_android import test_abootimg

def create_gpt_image(ubman, mmc_dev, required_parts, images):
    """Create a 20MB GPT disk image and write it to mmc{mmc_dev}.img

    Args:
        ubman: U-Boot console fixture
        mmc_dev (int): MMC device number, used to name the output image
            file mmc{mmc_dev}.img in the source directory
        required_parts (list of dict): Partitions to create, each with
            'num' (int) partition number, 'label' (str) partition name,
            and 'size' (str) either a sector count or 'NM' for N
            megabytes (e.g. '4M')
        images (list of tuple): Data to write into partitions, each a
            (partnum, filename, data) tuple where partnum (int) is the
            target partition, filename (str) the image file name, and data
            the image content, as a gzipped hex str or as bytes
    """
    Partition = collections.namedtuple('part', 'start,size,name')
    parts = {}
    fname = os.path.join(ubman.config.source_dir, f'mmc{mmc_dev}.img')
    utils.run_and_log(ubman, f'qemu-img create {fname} 20M')
    utils.run_and_log(ubman, f'cgpt create {fname}')

    ptr = 40

    # Number of sectors in 1MB
    sect_size = 512
    sect_1mb = (1 << 20) // sect_size

    for part in required_parts:
        size_str = part['size']
        if 'M' in size_str:
            size = int(size_str[:-1]) * sect_1mb
        else:
            size = int(size_str)
        utils.run_and_log(
            ubman,
            f"cgpt add -i {part['num']} -b {ptr} -s {size} -l {part['label']} -t basicdata {fname}")
        ptr += size

    utils.run_and_log(ubman, f'cgpt boot -p {fname}')
    out = utils.run_and_log(ubman, f'cgpt show -q {fname}')

    # Create a dict (indexed by partition number) containing the above info
    for line in out.splitlines():
        start, size, num, name = line.split(maxsplit=3)
        parts[int(num)] = Partition(int(start), int(size), name)

    with open(fname, 'rb') as inf:
        disk_data = inf.read()

    for partnum, img_name, img_data in images:
        if isinstance(img_data, bytes):
            data = img_data
        else:
            test_abootimg.AbootimgTestDiskImage(ubman, img_name, img_data)
            img_path = os.path.join(ubman.config.result_dir, img_name)
            with open(img_path, 'rb') as inf:
                data = inf.read()
        start = parts[partnum].start * sect_size
        disk_data = disk_data[:start] + data + disk_data[start + len(data):]

    with open(fname, 'wb') as outf:
        outf.write(disk_data)

# Ramdisk of the init_boot image created by make_init_boot_img()
INIT_BOOT_RAMDISK = b'init_boot ramdisk'

# (id, value of the dtbo-entry property) of the DTBO image entries
DTBO_ENTRIES = [(0x10, 0), (0x20, 1)]

def make_init_boot_img():
    """Create an init_boot image: a version 4 boot image without a kernel

    Returns:
        bytes: The image
    """
    page_size = 4096
    hdr = struct.pack('<8s4I4II1536sI', b'ANDROID!', 0, len(INIT_BOOT_RAMDISK),
                      0, 1584, 0, 0, 0, 0, 4, b'', 0)
    return (hdr.ljust(page_size, b'\0') +
            INIT_BOOT_RAMDISK.ljust(page_size, b'\0'))

def make_dtbo_img(ubman):
    """Create an Android DTBO image with the overlays in DTBO_ENTRIES

    Each overlay sets the dtbo-entry property of the root node to its own
    value.

    Args:
        ubman: U-Boot console fixture

    Returns:
        bytes: The image
    """
    hdr_size = 32
    entry_size = 32
    dtbos = []
    for _, val in DTBO_ENTRIES:
        dts = f'/dts-v1/;\n/plugin/;\n&{{/}} {{ dtbo-entry = <{val}>; }};\n'
        fname = os.path.join(ubman.config.result_dir, f'dtbo{val}.dtbo')
        utils.run_and_log(ubman, f'dtc -@ -I dts -O dtb -o {fname}',
                          stdin=dts.encode())
        with open(fname, 'rb') as inf:
            dtbos.append(inf.read())

    # Make sure that the second entry is not 8-byte aligned
    offset = hdr_size + entry_size * len(dtbos)
    pad = 4 if (offset + len(dtbos[0])) % 8 == 0 else 0
    offset += pad
    entries = b''
    for (dt_id, _), dtbo in zip(DTBO_ENTRIES, dtbos):
        entries += struct.pack('>8I', len(dtbo), offset, dt_id, 0, 0, 0, 0, 0)
        offset += len(dtbo)
    hdr = struct.pack('>8I', 0xd7b7ab1e, offset, hdr_size, entry_size,
                      len(dtbos), hdr_size, 2048, 0)
    return hdr + entries + b'\0' * pad + b''.join(dtbos)

def make_vbmeta_img():
    """Create an unsigned vbmeta image with verification disabled

    This is what 'avbtool make_vbmeta_image --flags 2' produces. It lets the
    Android bootmeth boot an unlocked device without hash descriptors for
    the boot images.

    Returns:
        bytes: The image
    """
    flags_verification_disabled = 2
    # Header with no authentication or auxiliary data block
    return struct.pack('>4s2I2QI11Q2I48s80s', b'AVB0', 1, 0, 0, 0, 0,
                       *[0] * 11, flags_verification_disabled, 0, b'', b'')

def setup_android_v4_image(ubman):
    """Create mmc7.img: boot image v4 with vendor_boot, init_boot and dtbo

    Slot a also has a vbmeta image with verification disabled.
    """
    required_parts = [
        {'num': 1, 'label':'misc', 'size': '1M'},
        {'num': 2, 'label':'boot_a', 'size': '4M'},
        {'num': 3, 'label':'boot_b', 'size': '4M'},
        {'num': 4, 'label':'vendor_boot_a', 'size': '4M'},
        {'num': 5, 'label':'vendor_boot_b', 'size': '4M'},
        {'num': 6, 'label':'init_boot_a', 'size': '256'},
        {'num': 7, 'label':'init_boot_b', 'size': '256'},
        {'num': 8, 'label':'dtbo_a', 'size': '256'},
        {'num': 9, 'label':'dtbo_b', 'size': '256'},
        {'num': 10, 'label':'vbmeta_a', 'size': '128'},
        {'num': 11, 'label':'vbmeta_b', 'size': '128'},
    ]
    images = [
        (2, 'bootv4.img', test_abootimg.boot_img_hex),
        (4, 'vendor_boot.img', test_abootimg.vboot_img_hex),
        (6, 'init_boot.img', make_init_boot_img()),
        (8, 'dtbo.img', make_dtbo_img(ubman)),
        (10, 'vbmeta.img', make_vbmeta_img()),
    ]
    create_gpt_image(ubman, 7, required_parts, images)

def setup_android_v2_image(ubman):
    """Create mmc8.img: boot image v2 without vendor_boot."""
    required_parts = [
        {'num': 1, 'label':'misc', 'size': '1M'},
        {'num': 2, 'label':'boot_a', 'size': '4M'},
        {'num': 3, 'label':'boot_b', 'size': '4M'},
    ]
    images = [
        (2, 'boot.img', test_abootimg.img_hex),
    ]
    create_gpt_image(ubman, 8, required_parts, images)

def setup_android_avb_image(ubman):
    """Create mmc12.img: boot image v2 with vbmeta.img."""

    required_parts = [
        {'num': 1, 'label':'boot', 'size': '4M'},
        {'num': 2, 'label':'system', 'size': '4M'},
        {'num': 3, 'label':'vbmeta', 'size': '4M'},
    ]
    images = [
        (1, 'boot.img', test_abootimg.img_hex),
        (3, 'vbmeta.img', test_abootimg.vbmeta_img_hex),
    ]
    create_gpt_image(ubman, 12, required_parts, images)

def setup_android_image(ubman):
    """Create disk images with Android partitions."""
    setup_android_v4_image(ubman)
    setup_android_v2_image(ubman)
    setup_android_avb_image(ubman)
