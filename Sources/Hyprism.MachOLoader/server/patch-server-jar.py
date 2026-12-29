#!/usr/bin/env python3
# Copyright (C) 2026 Hyprism Launcher
# SPDX-License-Identifier: GPL-3.0-only
"""Makes a copy of HytaleServer.jar that loads its native libraries on Android arm64.

ZstdNative and QuicheNative accept Linux only on amd64 and then extract
native/linux-x64/*.so from the jar. This rewrites their "amd64" constant to
"aarch64" and replaces those two entries with Android arm64 builds.
RocksDbNative needs no patch: it honours -Drocksdb.lib.path.
HytaleServer's constructor calls Netty's Quic.ensureAvailability(), whose
native library exists only for glibc; with the QUICHE transport Netty QUIC is
not used, so that call becomes three NOPs. From 0.8 the constructor no longer
makes that call and the quiche constant is in QuichePlatform. From 0.8.3 the
jar supports Linux arm64, so only the two libraries in native/linux-arm64 change.

    patch-server-jar.py <in.jar> <out.jar> <libzstd.so> <libquiche.so>
"""
import struct
import sys
import zipfile

ZSTD_CLASS = "com/hypixel/hytale/protocol/io/ZstdNative.class"
QUICHE_CLASS = "com/hypixel/hytale/lib/quiche/QuicheNative.class"
# From 0.8 the platform check lives here; an unsupported one falls back to Netty QUIC.
QUICHE_PLATFORM_CLASS = "com/hypixel/hytale/lib/quiche/QuichePlatform.class"


def rewrite_utf8(data: bytes, old: str, new: str) -> bytes:
    """Rewrites CONSTANT_Utf8 entries equal to `old` in a class file."""
    out = bytearray(data[:10])
    count = struct.unpack(">H", data[8:10])[0]
    pos, index, hits = 10, 1, 0
    sizes = {3: 4, 4: 4, 5: 8, 6: 8, 7: 2, 8: 2, 9: 4, 10: 4, 11: 4, 12: 4,
             15: 3, 16: 2, 17: 4, 18: 4, 19: 2, 20: 2}
    while index < count:
        tag = data[pos]
        if tag == 1:
            length = struct.unpack(">H", data[pos + 1:pos + 3])[0]
            text = data[pos + 3:pos + 3 + length]
            if text == old.encode():
                text = new.encode()
                hits += 1
            out += bytes([1]) + struct.pack(">H", len(text)) + text
            pos += 3 + length
        else:
            size = sizes[tag]
            out += data[pos:pos + 1 + size]
            pos += 1 + size
        index += 2 if tag in (5, 6) else 1
    if hits == 0:
        raise SystemExit(f"constant {old!r} not found")
    return bytes(out + data[pos:])


def rewrite_long(data: bytes, old: int, new: int) -> bytes:
    """Rewrites the one CONSTANT_Long equal to `old` in a class file."""
    count = struct.unpack(">H", data[8:10])[0]
    pos, index, hits, out = 10, 1, 0, bytearray(data)
    sizes = {3: 4, 4: 4, 5: 8, 6: 8, 7: 2, 8: 2, 9: 4, 10: 4, 11: 4, 12: 4,
             15: 3, 16: 2, 17: 4, 18: 4, 19: 2, 20: 2}
    while index < count:
        tag = data[pos]
        if tag == 1:
            pos += 3 + struct.unpack(">H", data[pos + 1:pos + 3])[0]
        else:
            if tag == 5 and struct.unpack(">q", data[pos + 1:pos + 9])[0] == old:
                out[pos + 1:pos + 9] = struct.pack(">q", new)
                hits += 1
            pos += 1 + sizes[tag]
        index += 2 if tag in (5, 6) else 1
    if hits != 1:
        raise SystemExit(f"long constant {old} found {hits} times")
    return bytes(out)


# Every ECS system keeps a HistoricMetric sampled every 33 333 333 ns (30 a second) over windows of
# 1 s, 1 min and 5 min: 9 000 samples in two long[] each, ~34 MB of heap, read only by /world perf.
# One sample a second keeps the same windows with 300 samples.
STORE_CLASS = "com/hypixel/hytale/component/Store.class"

# putstatic #74 (instance); invokestatic #78 (Quic.ensureAvailability); bipush 25
QUIC_CHECK = bytes.fromhex("b3004a" "b8004e" "1019")
QUIC_CHECK_NOP = bytes.fromhex("b3004a" "000000" "1019")
SERVER_CLASS = "com/hypixel/hytale/server/core/HytaleServer.class"


def main() -> None:
    src, dst, zstd, quiche = sys.argv[1:5]
    done = set()
    with zipfile.ZipFile(src) as zin, zipfile.ZipFile(dst, "w", zipfile.ZIP_DEFLATED) as zout:
        names = set(zin.namelist())
        # The server supports Linux arm64 itself from 0.8.3: only the libraries change.
        arm64 = "native/linux-arm64/libquiche.so" in names
        folder = "native/linux-arm64/" if arm64 else "native/linux-x64/"
        replacements = {
            folder + "libzstd.so": open(zstd, "rb").read(),
            folder + "libquiche.so": open(quiche, "rb").read(),
        }
        split = arm64 or QUICHE_PLATFORM_CLASS in names
        patched = set() if arm64 else {ZSTD_CLASS, QUICHE_PLATFORM_CLASS if split else QUICHE_CLASS}
        for item in zin.infolist():
            data = zin.read(item.filename)
            if item.filename in patched:
                data = rewrite_utf8(data, "amd64", "aarch64")
                done.add(item.filename)
            elif not split and item.filename == SERVER_CLASS:
                if data.count(QUIC_CHECK) != 1:
                    raise SystemExit("Quic.ensureAvailability call not found once")
                data = data.replace(QUIC_CHECK, QUIC_CHECK_NOP)
                done.add(item.filename)
            elif item.filename == STORE_CLASS:
                try:
                    data = rewrite_long(data, 33333333, 1000000000)
                except SystemExit as e:  # only saves memory and CPU
                    print(f"server metrics left as they are: {e}")
            elif item.filename in replacements:
                data = replacements[item.filename]
                done.add(item.filename)
            zout.writestr(item, data)
    missing = (patched | set(replacements) | (set() if split else {SERVER_CLASS})) - done
    if missing:
        raise SystemExit(f"entries not found: {sorted(missing)}")
    print(f"wrote {dst}")


if __name__ == "__main__":
    main()
