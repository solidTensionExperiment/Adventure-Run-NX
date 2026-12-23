#!/usr/bin/env python3
"""Merge GLideN64 shader-storage keys files into one.

Usage: merge-shader-keys.py OUT.keys IN.keys [IN.keys ...]

Format (as written by the Switch port's patched GLideN64): line 1 the storage version
(0x00000005), line 2 the key count in hex, then one 64-bit key per line in hex. Every distinct key
is written once, in order of first appearance across the inputs. Fails on a wrong version, a count
that does not match the lines, or a malformed key.
"""
import sys

VERSION = 0x5


def read_keys(path):
    with open(path, "r", encoding="ascii") as f:
        lines = [l.strip() for l in f.read().splitlines() if l.strip()]
    if len(lines) < 2:
        raise SystemExit(f"{path}: fewer than 2 lines")
    try:
        version = int(lines[0], 16)
        count = int(lines[1], 16)
    except ValueError:
        raise SystemExit(f"{path}: header is not hex: {lines[0]!r} {lines[1]!r}")
    if version != VERSION:
        raise SystemExit(f"{path}: storage version {version:#x}, expected {VERSION:#x}")
    keys = lines[2:]
    if len(keys) != count:
        raise SystemExit(f"{path}: header says {count} keys, file has {len(keys)}")
    out = []
    for k in keys:
        try:
            out.append(int(k, 16))
        except ValueError:
            raise SystemExit(f"{path}: bad key line {k!r}")
        if out[-1] >> 64:
            raise SystemExit(f"{path}: key wider than 64 bits: {k!r}")
    return out


def main(argv):
    if len(argv) < 3:
        raise SystemExit(__doc__)
    out_path, in_paths = argv[1], argv[2:]
    seen, merged = set(), []
    for p in in_paths:
        keys = read_keys(p)
        new = 0
        for k in keys:
            if k not in seen:
                seen.add(k)
                merged.append(k)
                new += 1
        print(f"{p}: {len(keys)} keys, {new} new")
    with open(out_path, "w", encoding="ascii", newline="\n") as f:
        f.write(f"0x{VERSION:08x}\n0x{len(merged):08x}\n")
        for k in merged:
            f.write(f"0x{k:016x}\n")
    print(f"wrote {out_path}: {len(merged)} keys")


if __name__ == "__main__":
    main(sys.argv)
