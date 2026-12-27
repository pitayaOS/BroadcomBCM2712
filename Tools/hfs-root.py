#!/usr/bin/env python3
# Copyright 2026 Alex Garcia
# SPDX-License-Identifier: Apache-2.0
"""hfs-root.py <raw HFS+ image>: every file and folder in it belongs to root:wheel afterwards. kmutil takes only kexts that do, and so nobody has to be root to make a collection.

An image as `hdiutil create -fs HFS+ -layout NONE -format UDRW` makes it, not mounted. Names and offsets as in Apple's Technical Note TN1150: the volume header is at 1024, in it the size of a block at 40 and the
catalog file's extents at 272 + 16; the catalog is a tree of nodes, and each leaf has a record for a folder (kind 1) or a file (kind 2), with owner and group at 32."""
import struct
import sys


def main(path):
    with open(path, "rb") as f:
        image = bytearray(f.read())
    if image[1024:1026] not in (b"H+", b"HX"):
        sys.exit(f"{path}: not a plain HFS+ volume")
    block, = struct.unpack_from(">I", image, 1024 + 40)
    pieces = [struct.unpack_from(">2I", image, 1024 + 272 + 16 + 8 * n) for n in range(8)]
    places = [(first + n) * block for first, count in pieces for n in range(count)]             # of each of the catalog's blocks in the image
    if any(b - a != block for a, b in zip(places, places[1:])):
        sys.exit(f"{path}: its catalog is in more than one piece")                              # a new image's never is
    start, length = places[0], len(places) * block
    node, = struct.unpack_from(">H", image, start + 14 + 18)
    changed = 0
    for at in range(start, start + length, node):
        kind, _, records = struct.unpack_from(">bBH", image, at + 8)
        if kind != -1:                                                                          # a leaf
            continue
        for n in range(records):
            record = at + struct.unpack_from(">H", image, at + node - 2 * (n + 1))[0]
            data = record + 2 + struct.unpack_from(">H", image, record)[0]
            data += data - at & 1
            if struct.unpack_from(">h", image, data)[0] in (1, 2):
                struct.pack_into(">2I", image, data + 32, 0, 0)
                changed += 1
    if changed == 0:
        sys.exit(f"{path}: nothing found in its catalog")
    with open(path, "wb") as f:
        f.write(image)


main(sys.argv[1])
