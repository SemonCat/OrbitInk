#!/usr/bin/env python3
"""Run real firmware images through the production C++ image validator (X4C defaults).

    python3 scripts/check_x4c_images.py --test-bin <host-build>/firmware_update/FirmwareUpdateX4cTest \\
        --x4c .pio/build/x4c_zh_tw_custom/firmware.bin [--upstream crosspoint-2.0.0-x4c.bin] \\
        [--x3 x3-firmware.bin] [--work DIR]

Derives two same-chip negative fixtures from the X4C image and RE-SEALS them (segment XOR checksum
and SHA-256 trailer recomputed) so they stay structurally valid ESP images: one whose board tag names
another board, one with the tag erased. The only difference the validator can then see is the board
tag. Local files only; nothing is flashed, signed or uploaded.
"""

from __future__ import annotations

import argparse
import hashlib
import os
import subprocess
import sys
from pathlib import Path

TAG = b"CROSSPOINT-BOARD-V1:x4c;"


def segment_layout(image: bytes):
    """(checksum_offset, sha_offset or None) of an ESP app image, validating its structure."""
    if len(image) < 24 or image[0] != 0xE9:
        raise ValueError("not an ESP app image")
    count, pos = image[1], 24
    for _ in range(count):
        size = int.from_bytes(image[pos + 4:pos + 8], "little")
        pos += 8 + size
        if pos > len(image):
            raise ValueError("segment runs past EOF")
    checksum_at = ((pos + 16) & ~15) - 1
    return checksum_at, (checksum_at + 1 if image[23] else None)


def reseal(image: bytes) -> bytes:
    """Recompute the XOR checksum and SHA-256 trailer after editing segment data."""
    data = bytearray(image)
    checksum_at, sha_at = segment_layout(data)
    acc, pos = 0xEF, 24
    for _ in range(data[1]):
        size = int.from_bytes(data[pos + 4:pos + 8], "little")
        for byte in data[pos + 8:pos + 8 + size]:
            acc ^= byte
        pos += 8 + size
    data[checksum_at] = acc
    if sha_at is not None:
        data[sha_at:sha_at + 32] = hashlib.sha256(bytes(data[:sha_at])).digest()
    return bytes(data)


def variants(x4c: bytes) -> dict:
    if x4c.count(TAG) != 1:
        raise ValueError(f"X4C image must carry exactly one {TAG!r}, found {x4c.count(TAG)}")
    wrong = reseal(x4c.replace(TAG, b"CROSSPOINT-BOARD-V1:x4p;"))  # same length, another board
    untagged = reseal(x4c.replace(TAG, b"X" * len(TAG)))
    return {"wrong_board": wrong, "untagged": untagged}


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--test-bin", required=True, type=Path)
    parser.add_argument("--x4c", required=True, type=Path)
    parser.add_argument("--upstream", type=Path)
    parser.add_argument("--x3", type=Path)
    parser.add_argument("--work", type=Path, default=Path("/tmp/orbitink-x4c-image-check"))
    args = parser.parse_args(argv)
    args.work.mkdir(parents=True, exist_ok=True)
    built = args.x4c.read_bytes()
    env = dict(os.environ, ORBITINK_REAL_X4C_BIN=str(args.x4c))
    for name, data in variants(built).items():
        path = args.work / f"{name}.bin"
        path.write_bytes(data)
        env[f"ORBITINK_REAL_{name.upper()}_BIN"] = str(path)
    if args.upstream:
        env["ORBITINK_REAL_UPSTREAM_X4C_BIN"] = str(args.upstream)
    if args.x3:
        env["ORBITINK_REAL_X3_BIN"] = str(args.x3)
    for key in sorted(k for k in env if k.startswith("ORBITINK_REAL_")):
        data = Path(env[key]).read_bytes()
        print(f"{key}={env[key]} size={len(data)} sha256={hashlib.sha256(data).hexdigest()} "
              f"chip=0x{int.from_bytes(data[12:14], 'little'):04x} x4c_tags={data.count(TAG)}")
    result = subprocess.run([str(args.test_bin), "--gtest_filter=RealImage.*", "--gtest_also_run_disabled_tests"],
                            env=env)
    return result.returncode


if __name__ == "__main__":
    sys.exit(main())
