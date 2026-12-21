#!/usr/bin/env python3
"""Repack the two HFS+ ULMO payloads around the ARM64 instruction boundary."""

import base64
import lzma
from pathlib import Path
import plistlib
import re
import struct
import subprocess
import sys
import zlib

ENTRY = struct.Struct('>IIQQQQ')
ULMO = 0x80000008


def disk_bytes(image, table):
    sector, count, base = struct.unpack_from('>QQQ', table, 8)
    disk = bytearray(count * 512)
    for offset in range(204, len(table), ENTRY.size):
        kind, _, start, sectors, data_offset, length = ENTRY.unpack_from(table, offset)
        if kind == ULMO:
            payload = lzma.decompress(image[base + data_offset:base + data_offset + length])
        elif kind == 1:
            payload = image[base + data_offset:base + data_offset + length]
        elif kind in (0, 2, 0xffffffff):
            continue
        else:
            raise ValueError(f'Unsupported UDIF block: {kind:#x}')
        if len(payload) != sectors * 512:
            raise ValueError('UDIF payload sector length mismatch')
        disk[start * 512:(start + sectors) * 512] = payload
    return bytes(disk)


def instruction_end(binary):
    magic, cpu, _, _, commands = struct.unpack_from('<IIIII', binary)
    if magic != 0xfeedfacf or cpu != 0x100000c:
        raise ValueError('Expected an ARM64 Mach-O executable')
    offset = 32
    for _ in range(commands):
        kind, size = struct.unpack_from('<II', binary, offset)
        if kind == 0x19:
            count = struct.unpack_from('<I', binary, offset + 64)[0]
            for section in range(offset + 72, offset + 72 + count * 80, 80):
                name, segment, _, length, file_offset = struct.unpack_from('<16s16sQQI', binary, section)
                if name.rstrip(b'\0') == b'__objc_stubs' and segment.rstrip(b'\0') == b'__TEXT':
                    return file_offset + length
        offset += size
    raise ValueError('__TEXT,__objc_stubs section not found')


def compress(payload, code):
    options = ['--arm64', '--lzma2=preset=6e,dict=2MiB,lc=2,lp=2,pb=2'] if code else [
        '--lzma2=preset=6,dict=1MiB']
    result = subprocess.run(['xz', '--check=none', '--threads=+1', '--block-size=4MiB',
                             *options, '-c'], input=payload, capture_output=True, check=True).stdout
    if lzma.decompress(result) != payload:
        raise ValueError('Recompressed payload differs')
    return result


def repack(path, executable):
    image = path.read_bytes()
    trailer = bytearray(image[-512:])
    if trailer[:4] != b'koly' or struct.unpack_from('>Q', trailer, 24)[0] != 0:
        raise ValueError('Expected a UDIF image with data fork at offset zero')
    xml_offset, xml_length = struct.unpack_from('>QQ', trailer, 216)
    xml = image[xml_offset:xml_offset + xml_length]
    tables = plistlib.loads(xml)['resource-fork']['blkx']
    if len(tables) != 1:
        raise ValueError('Expected one whole-disk HFS+ blkx table')
    old_table = tables[0]['Data']
    table = bytearray(old_table)
    disk = disk_bytes(image, table)
    binary = executable.read_bytes()
    binary_offset = disk.find(binary)
    if binary_offset < 0 or disk.find(binary, binary_offset + 1) >= 0:
        raise ValueError('Expected one contiguous TailRemote executable in HFS+')
    boundary = (binary_offset + instruction_end(binary) + 511) // 512
    entries = [list(ENTRY.unpack_from(table, offset)) for offset in range(204, len(table), 40)]
    main = sorted((i for i, e in enumerate(entries) if e[0] == ULMO),
                  key=lambda i: entries[i][5], reverse=True)[:2]
    first, second = sorted(main, key=lambda i: entries[i][2])
    a, b = entries[first], entries[second]
    end = b[2] + b[3]
    if a[2] + a[3] != b[2] or not a[2] < boundary < end:
        raise ValueError('Expected two adjacent main payloads containing the instruction boundary')
    replacements = {
        first: compress(disk[a[2] * 512:boundary * 512], True),
        second: compress(disk[boundary * 512:end * 512], False),
    }
    fork_length = struct.unpack_from('>Q', trailer, 32)[0]
    fork = bytearray()
    cursor = 0
    shifts = []
    for i in sorted((i for i, e in enumerate(entries) if e[5]), key=lambda i: entries[i][4]):
        e = entries[i]
        offset, length = e[4:6]
        fork.extend(image[cursor:offset])
        new_offset = len(fork)
        payload = replacements.get(i, image[offset:offset + length])
        fork.extend(payload)
        shifts.append((offset, offset + length, new_offset, len(payload)))
        e[4:6] = new_offset, len(payload)
        cursor = offset + length
    fork.extend(image[cursor:fork_length])
    for e in entries:
        if not e[5] and e[4]:
            for start, stop, new_start, length in reversed(shifts):
                if e[4] >= stop:
                    e[4] += new_start + length - stop
                    break
    a[3] = boundary - a[2]
    b[2], b[3] = boundary, end - boundary
    for i, e in enumerate(entries):
        ENTRY.pack_into(table, 204 + i * 40, *e)
    if disk_bytes(fork, table) != disk:
        raise ValueError('Repacked HFS+ disk differs from the original')

    def replace_data(match):
        body = match.group(1)
        if base64.b64decode(body) != old_table:
            return match.group(0)
        encoded = iter(base64.b64encode(table))
        patched = bytes(c if chr(c).isspace() else next(encoded) for c in body)
        return b'<data>' + patched + b'</data>'

    patched_xml = re.sub(rb'<data>(.*?)</data>', replace_data, xml, flags=re.S)
    if len(patched_xml) != len(xml) or plistlib.loads(patched_xml)['resource-fork']['blkx'][0]['Data'] != table:
        raise ValueError('blkx XML replacement failed')
    struct.pack_into('>III', trailer, 80, 2, 32, zlib.crc32(fork))
    struct.pack_into('>Q', trailer, 32, len(fork))
    struct.pack_into('>Q', trailer, 216, len(fork))
    output = bytes(fork) + patched_xml + image[xml_offset + xml_length:-512] + trailer
    temporary = path.with_suffix('.repack.dmg')
    temporary.write_bytes(output)
    try:
        subprocess.run(['hdiutil', 'verify', str(temporary)], check=True)
        temporary.replace(path)
    finally:
        temporary.unlink(missing_ok=True)
    print(f'Repacked DMG: {len(image)} -> {len(output)} bytes; HFS+ bytes identical')


if __name__ == '__main__':
    repack(Path(sys.argv[1]), Path(sys.argv[2]))
