#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Extract the BCM4360 microcode from a vendor driver file.

The bcm4360 driver needs microcode and tables of initial register values that
cannot be distributed with it. This tool copies them out of a vendor driver
file that the user already has, and writes the firmware file for the driver.

Only one version of the vendor file is supported. It is recognised by its
SHA-256 checksum.

Format of the firmware file, version 1. All numbers are little endian.

  offset  size  contents
  0       8     magic, "BCM4360" and a zero byte
  8       4     CRC-32 (as in zlib) of everything from offset 12 to the end
  12      4     size of the file in bytes
  16      2     format version
  18      2     revision of the 802.11 core
  20      4     number of sections, n
  24      12*n  one entry for each section: type, offset from the start of the
                file, and size in bytes, 4 bytes each

  type    contents of the section, aligned to 4 bytes
  0       microcode, 32 bit words
  1       initial values for all bands
  2       initial values to write after a change of band

Initial values are records of 8 bytes: register (2 bytes), width of the
register in bytes, 2 or 4 (2 bytes), and value (4 bytes). A record with the
register 0xffff ends the table.

driver/fw.h describes the same format for the driver.
"""

import argparse
import hashlib
import os
import struct
import sys
import zlib

MAGIC = b"BCM4360\0"
FORMAT_VERSION = 1
CORE_REV = 42

HEADER = struct.Struct("<8sIIHHI")
CRC_END = 12
SECTION = struct.Struct("<III")
RECORD = struct.Struct("<HHI")

SECTION_UCODE = 0
SECTION_INITVALS = 1
SECTION_BAND_INITVALS = 2

END_OF_TABLE = 0xffff
FIRST_REG = 0x100
REG_SPACE = 0x1000

INPUT_SIZE = 10586840
INPUT_SHA256 = \
    "da11849970054773cdeffbf4de4bc396e41c1833b68c5e3addbf706711e08c62"

UCODE_OFFSET = 0x42ab20
UCODE_SIZE = 65536
UCODE_SHA256 = \
    "bc132a6bc9fd8fb8e41f3fb513808245c9916e214ab948279f746fe6d35473e0"
INITVALS_OFFSET = 0x3fb4d0
INITVALS_SIZE = 4992
BAND_INITVALS_OFFSET = 0x427f80
BAND_INITVALS_SIZE = 592

DEFAULT_OUTPUT = "core42.fw"


class FwcutError(Exception):
    """The input or the output cannot be used."""


def check_sha256(data, expected, what):
    """Raise FwcutError unless data has the expected SHA-256 checksum."""
    actual = hashlib.sha256(data).hexdigest()
    if actual != expected:
        raise FwcutError(f"{what}: SHA-256 is {actual}, expected {expected}")


def check_initvals(data, what):
    """Raise FwcutError unless data is a well-formed table."""
    if not data or len(data) % RECORD.size:
        raise FwcutError(f"{what}: wrong size")

    *records, end = RECORD.iter_unpack(data)
    if end[0] != END_OF_TABLE:
        raise FwcutError(f"{what}: no end marker")
    for index, (reg, width, _) in enumerate(records):
        if width not in (2, 4) or reg % width or \
           not FIRST_REG <= reg <= REG_SPACE - width:
            raise FwcutError(f"{what}: record {index} is not valid")


def extract(vendor):
    """Return the list of (type, contents) found in the vendor file."""
    if len(vendor) != INPUT_SIZE:
        raise FwcutError(f"size is {len(vendor)} bytes, expected {INPUT_SIZE}")
    check_sha256(vendor, INPUT_SHA256, "file")

    def part(offset, size):
        return vendor[offset:offset + size]

    ucode = part(UCODE_OFFSET, UCODE_SIZE)
    check_sha256(ucode, UCODE_SHA256, "microcode")
    initvals = part(INITVALS_OFFSET, INITVALS_SIZE)
    check_initvals(initvals, "initial values")
    band_initvals = part(BAND_INITVALS_OFFSET, BAND_INITVALS_SIZE)
    check_initvals(band_initvals, "initial values for a band")

    return [
        (SECTION_UCODE, ucode),
        (SECTION_INITVALS, initvals),
        (SECTION_BAND_INITVALS, band_initvals),
    ]


def build(sections):
    """Return the firmware file with the given (type, contents) sections."""
    offset = HEADER.size + len(sections) * SECTION.size
    table = b""
    contents = b""
    for section_type, data in sections:
        table += SECTION.pack(section_type, offset + len(contents), len(data))
        contents += data + bytes(-len(data) % 4)

    size = offset + len(contents)
    header = HEADER.pack(MAGIC, 0, size, FORMAT_VERSION, CORE_REV,
                         len(sections))
    checked = header[CRC_END:] + table + contents

    return MAGIC + struct.pack("<I", zlib.crc32(checked)) + checked


def check_output(path, vendor_path):
    """Raise FwcutError if writing to path would destroy something else."""
    if not os.path.exists(path):
        return
    if os.path.samefile(path, vendor_path):
        raise FwcutError("is the input file")
    if not os.path.isfile(path):
        raise FwcutError("is not a regular file")


def write_file(path, data):
    """Write data to path so that path is never incomplete."""
    # Replace the file that a symbolic link points to, not the link
    target = os.path.realpath(path)
    temp = f"{target}.{os.getpid()}.tmp"

    # Unlike a file from the tempfile module, this one respects the umask
    with open(temp, "xb") as output:
        try:
            output.write(data)
            output.close()
            os.replace(temp, target)
        except BaseException:
            os.unlink(temp)
            raise


def main():
    """Run the tool and return its exit status."""
    parser = argparse.ArgumentParser(
        description="Extract the BCM4360 microcode from a vendor driver file.")
    parser.add_argument("input", help="vendor driver file")
    parser.add_argument("-o", "--output", default=DEFAULT_OUTPUT,
                        help="firmware file to write (default: %(default)s)")
    args = parser.parse_args()

    # The path that the user has given and that an error belongs to
    path = args.input
    try:
        with open(path, "rb") as vendor:
            # One byte more is enough to see that a file is too large
            data = vendor.read(INPUT_SIZE + 1)
        firmware = build(extract(data))

        path = args.output
        check_output(path, args.input)
        write_file(path, firmware)
    except FwcutError as err:
        print(f"{path}: {err}", file=sys.stderr)
        return 1
    except OSError as err:
        print(f"{path}: {err.strerror}", file=sys.stderr)
        return 1

    return 0


if __name__ == "__main__":
    sys.exit(main())
