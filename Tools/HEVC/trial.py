#!/usr/bin/env python3
# Copyright 2026 Alex Garcia
# SPDX-License-Identifier: Apache-2.0
"""trial.py: makes HEVCHelper/FirstPicture.swift, the decoder's first picture after each start of macOS. The picture is our own drawing, made by the lines below, and nobody else's: 320 x 192, rings,
a slope and a board. It is encoded with ffmpeg and libx265 into one key frame of a Main film. What has to come out is taken from HM, the standard's reference decoder, and ffmpeg's has to agree.
    HM=<folder with TAppDecoder> Tools/HEVC/trial.py
Run it only to change the picture: another version of the encoder makes other bytes of the same drawing."""
import math
import os
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
OUT = ROOT / "build/hevc/trial"
WIDE, TALL = 320, 192


def drawing() -> bytes:
    luma, blue, red = bytearray(), bytearray(), bytearray()
    for y in range(TALL):
        for x in range(WIDE):
            away = math.hypot(x - 110, y - 96)
            value = 128 + 70 * math.sin(away / 7) if away < 80 else 40 + x * 150 // WIDE
            if 200 <= x < 290 and 30 <= y < 160:
                value = 200 if ((x - 200) // 15 + (y - 30) // 13) % 2 else 60
            luma.append(max(16, min(235, int(value))))
    for y in range(TALL // 2):
        for x in range(WIDE // 2):
            blue.append(90 + x * 70 // (WIDE // 2))
            red.append(170 - y * 80 // (TALL // 2))
    return bytes(luma + blue + red)


def run(*words) -> None:
    subprocess.run([str(w) for w in words], check=True, stdout=subprocess.DEVNULL)


def nv12(planar: bytes) -> bytes:
    size = WIDE * TALL
    luma, blue, red = planar[:size], planar[size:size * 5 // 4], planar[size * 5 // 4:]
    return luma + bytes(v for pair in zip(blue, red) for v in pair)


def total(data: bytes) -> int:
    """wireSum() of Wire.h"""
    value = 0xcbf29ce484222325
    for byte in data:
        value = (value ^ byte) * 0x100000001b3 & 0xffffffffffffffff
    return value


def lines(data: bytes) -> str:
    return "\n".join("        " + " ".join(f"{b}," for b in data[i:i + 40]) for i in range(0, len(data), 40))


def main() -> int:
    OUT.mkdir(parents=True, exist_ok=True)
    (OUT / "drawing.yuv").write_bytes(drawing())
    film = OUT / "trial.hevc"
    run("ffmpeg", "-loglevel", "error", "-y", "-f", "rawvideo", "-pix_fmt", "yuv420p", "-s", f"{WIDE}x{TALL}", "-i", OUT / "drawing.yuv", "-frames:v", "1", "-c:v", "libx265", "-preset", "medium",
        "-profile:v", "main", "-x265-params", "crf=40:keyint=250:info=0:log-level=error:repeat-headers=1", "-f", "hevc", film)
    run(pathlib.Path(os.environ["HM"]) / "TAppDecoder", "-b", film, "-o", OUT / "hm.yuv", "-d", "0")
    run("ffmpeg", "-loglevel", "error", "-y", "-i", film, "-pix_fmt", "yuv420p", "-f", "rawvideo", OUT / "ffmpeg.yuv")
    picture = (OUT / "hm.yuv").read_bytes()
    if len(picture) != WIDE * TALL * 3 // 2 or picture != (OUT / "ffmpeg.yuv").read_bytes():
        sys.exit("the two decoders do not agree")
    units = [u.rstrip(b"\0") for u in re.split(b"\0\0\1", film.read_bytes())[1:]]
    sets = [u for u in units if u[0] >> 1 in (32, 33, 34)]
    coded = [u for u in units if u[0] >> 1 < 32]
    if [u[0] >> 1 for u in sets] != [32, 33, 34] or len(coded) != 1:
        sys.exit(f"not the units that there should be: {[u[0] >> 1 for u in units]}")
    plain = sets[1].replace(b"\0\0\3", b"\0\0")      # profile, flags and level stand behind the SPS's header and its first byte
    record = bytes([1]) + plain[3:15] + bytes([0xf0, 0, 0xfc, 0xfd, 0xf8, 0xf8, 0, 0, 0x0f, 3])
    for unit in sets:
        record += bytes([0x80 | unit[0] >> 1, 0, 1]) + len(unit).to_bytes(2, "big") + unit
    frame = len(coded[0]).to_bytes(4, "big") + coded[0]
    (ROOT / "HEVCHelper/FirstPicture.swift").write_text(f"""//
//  FirstPicture.swift
//  The decoder's first picture after each start of macOS, before any film: our own drawing of {WIDE} x {TALL} samples, as one key frame. Made by Tools/HEVC/trial.py
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

enum FirstPicture {{
    /// What it has to come to (wireSum() of Wire.h), as HM, the standard's own decoder, makes it
    static let sum: UInt64 = {total(nv12(picture)):#x}
    /// The film's record, hvcC
    static let record: [UInt8] = [
{lines(record)}
    ]
    /// Its one frame, the unit behind its length
    static let frame: [UInt8] = [
{lines(frame)}
    ]
}}
""")
    print(f"the frame has {len(frame)} bytes, the record {len(record)}; the picture comes to {total(nv12(picture)):#x}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
