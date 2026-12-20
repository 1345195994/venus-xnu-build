#!/usr/bin/env python3
"""Independently inspect Venus bootstrap artifacts; never access a device.

No image/ADT/payload generator is imported. --cmdline-file contains the exact
UTF-8 command bytes, without a terminal newline. --packaging-only permits an
older kernel and explicitly withholds the 0174/0175 kernel identity check.
Nonempty LC_DYLD_CHAINED_FIXUPS are unsupported and fail closed in both modes.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import struct
import sys
import uuid
import zlib

PAGE = 16384
U64_MAX = (1 << 64) - 1
RAW_LIMIT = 64 << 20


class Invalid(ValueError):
    pass


def require(condition, message):
    if not condition:
        raise Invalid(message)


def align(number, boundary):
    return (number + boundary - 1) // boundary * boundary


def bounded(data, offset, size, label):
    require(offset >= 0 and size >= 0 and offset <= len(data) and size <= len(data) - offset,
            f"{label}: range {offset}+{size} exceeds {len(data)} bytes")
    return data[offset:offset + size]


def unpack(fmt, data, offset, label):
    return struct.unpack(fmt, bounded(data, offset, struct.calcsize(fmt), label))


def end64(start, size, label):
    require(0 <= start <= U64_MAX and 0 <= size <= U64_MAX - start, f"{label}: uint64 overflow")
    return start + size


def disjoint(intervals, label):
    ordered = sorted((lo, hi) for lo, hi in intervals if hi > lo)
    require(all(a[1] <= b[0] for a, b in zip(ordered, ordered[1:])), f"{label}: overlapping ranges")


def sha(data):
    return hashlib.sha256(data).hexdigest()


def read_file(path):
    data = path.read_bytes()
    return data, {"path": str(path.resolve()), "bytes": len(data), "sha256": sha(data)}


def boot_layout(data, label):
    require(len(data) >= 4096 and data[:8] == b"ANDROID!", f"{label}: invalid Android boot magic/header")
    kernel_size, ramdisk_size, _, header_size = unpack("<4I", data, 8, label)
    version, = unpack("<I", data, 40, label)
    require(version == 3 and header_size == 1580, f"{label}: expected boot v3, 1580-byte header")
    kernel_off = 4096
    ramdisk_off = align(kernel_off + kernel_size, 4096)
    kernel = bounded(data, kernel_off, kernel_size, label + " kernel")
    ramdisk = bounded(data, ramdisk_off, ramdisk_size, label + " ramdisk")
    return {"header_version": version, "header_size": header_size,
            "kernel_offset": kernel_off, "kernel_size": kernel_size,
            "ramdisk_offset": ramdisk_off, "ramdisk_size": ramdisk_size,
            "ramdisk_end": ramdisk_off + ramdisk_size}, kernel, ramdisk


def vendor_layout(data, label):
    require(len(data) >= 4096 and data[:8] == b"VNDRBOOT", f"{label}: invalid vendor boot magic/header")
    version, page = unpack("<II", data, 8, label)
    ramdisk_size, = unpack("<I", data, 24, label)
    header_size, dtb_size = unpack("<II", data, 2096, label)
    require((version, page, header_size) == (3, 4096, 2112), f"{label}: expected vendor boot v3/4096/2112")
    require(not any(data[header_size:page]), f"{label}: nonzero header-page padding is unsupported")
    ramdisk_off = page
    dtb_off = align(ramdisk_off + ramdisk_size, page)
    ramdisk = bounded(data, ramdisk_off, ramdisk_size, label + " ramdisk")
    dtb = bounded(data, dtb_off, dtb_size, label + " DTB")
    require(dtb_size > 0, f"{label}: empty DTB")
    return {"header_version": version, "header_size": header_size, "page_size": page,
            "ramdisk_offset": ramdisk_off, "ramdisk_size": ramdisk_size,
            "ramdisk_end": ramdisk_off + ramdisk_size,
            "dtb_offset": dtb_off, "dtb_size": dtb_size, "dtb_end": dtb_off + dtb_size}, ramdisk, dtb


def inspect_archive(packed, payload):
    require(packed[:3] == b"\x1f\x8b\x08", "vendor ramdisk: expected gzip/DEFLATE")
    inflater = zlib.decompressobj(16 + zlib.MAX_WBITS)
    raw = inflater.decompress(packed, RAW_LIMIT + 1)
    require(len(raw) <= RAW_LIMIT and not inflater.unconsumed_tail,
            "vendor ramdisk: decompressed archive exceeds the shim's 64 MiB limit")
    require(inflater.eof and not inflater.unused_data,
            "vendor ramdisk: truncated gzip, trailing bytes, or multiple gzip members")
    require(raw, "vendor ramdisk: empty archive")
    entries, offset, payload_offset = [], 0, None
    while True:
        header = bounded(raw, offset, 110, "newc header")
        require(header[:6] == b"070701", "newc: expected unchecksummed newc magic")
        try:
            fields = [int(header[6 + i * 8:14 + i * 8], 16) for i in range(13)]
        except ValueError as error:
            raise Invalid("newc: non-hexadecimal header") from error
        mode, links, file_size, name_size, checksum = fields[1], fields[4], fields[6], fields[11], fields[12]
        require(0 < name_size <= 256 and checksum == 0, "newc: invalid name length/checksum")
        name_raw = bounded(raw, offset + 110, name_size, "newc filename")
        require(name_raw.endswith(b"\0") and b"\0" not in name_raw[:-1], "newc: malformed filename")
        data_off = align(offset + 110 + name_size, 4)
        require(not any(raw[offset + 110 + name_size:data_off]), "newc: nonzero name padding")
        body = bounded(raw, data_off, file_size, "newc member")
        next_off = align(data_off + file_size, 4)
        bounded(raw, data_off + file_size, next_off - data_off - file_size, "newc member padding")
        require(not any(raw[data_off + file_size:next_off]), "newc: nonzero member padding")
        if not entries:
            require(name_raw == b"sweetxnu\0" and mode & 0o170000 == 0o100000 and links == 1,
                    "newc: first member must be the regular file sweetxnu")
            prefix = len(body) - len(payload)
            require(0 <= prefix < 16 and not any(body[:prefix]) and body[prefix:] == payload,
                    "newc: sweetxnu is not the exact expected payload with only alignment padding")
            payload_offset = data_off + prefix
            require(payload_offset % 16 == 0, "newc: embedded payload is not 16-byte aligned")
            entries.append("sweetxnu")
        else:
            require(entries == ["sweetxnu"] and name_raw == b"TRAILER!!!\0" and file_size == 0,
                    "newc: expected only sweetxnu followed by an empty trailer")
            require(not any(raw[next_off:]), "newc: nonzero bytes after trailer")
            entries.append("TRAILER!!!")
            break
        offset = next_off
    return {"gzip_crc_verified": True, "single_gzip_member": True, "raw_bytes": len(raw),
            "raw_limit": RAW_LIMIT, "raw_sha256": sha(raw), "entries": entries,
            "embedded_payload_offset": payload_offset, "payload_matches": True}


def parse_macho(data, packaging_only):
    magic, cpu, subtype, filetype, count, commands_size, _, _ = unpack("<8I", data, 0, "Mach-O header")
    require(magic == 0xfeedfacf and cpu == 0x0100000c and subtype & 0xffffff in (0, 1),
            "kernel: expected little-endian, plain ARM64 Mach-O (ARM64e is unsupported)")
    require(filetype == 2, "kernel: expected MH_EXECUTE")
    require(0 < count <= 65536, "kernel: invalid load-command count")
    bounded(data, 32, commands_size, "Mach-O load commands")
    command_end, offset = 32 + commands_size, 32
    segments, sections, uuids, entries, symtabs, fixups = [], [], [], [], [], []
    for _ in range(count):
        command, size = unpack("<II", data, offset, "Mach-O load command")
        require(size >= 8 and size % 8 == 0 and size <= command_end - offset,
                "kernel: malformed load-command size")
        if command == 0x19:
            require(size >= 72, "kernel: truncated LC_SEGMENT_64")
            name = bounded(data, offset + 8, 16, "segment name").split(b"\0", 1)[0].decode("ascii")
            vmaddr, vmsize, fileoff, filesize, maxprot, initprot, nsects, _ = unpack("<4Q4I", data, offset + 24, "segment")
            end64(vmaddr, vmsize, "Mach-O segment VM")
            bounded(data, fileoff, filesize, "Mach-O segment file")
            # XNU may carry non-loadable __CTF file metadata with vmsize=0.
            # It still has bounded file bytes/sections, but grants no VM range.
            require((vmsize == 0 or filesize <= vmsize) and 72 + 80 * nsects <= size,
                    "kernel: invalid segment/section bounds")
            segment = {"name": name, "vmaddr": vmaddr, "vmsize": vmsize,
                       "fileoff": fileoff, "filesize": filesize, "initprot": initprot, "maxprot": maxprot}
            segments.append(segment)
            for index in range(nsects):
                section_off = offset + 72 + 80 * index
                address, length = unpack("<2Q", data, section_off + 32, "section")
                section_end = end64(address, length, "Mach-O section")
                if vmsize:
                    require(vmaddr <= address and section_end <= vmaddr + vmsize,
                            "kernel: section is outside its segment")
                else:
                    require(address == vmaddr and length <= filesize,
                            "kernel: invalid non-loadable file metadata section")
                sections.append({"address": address, "size": length, "segment": segment})
        elif command == 0x1b:
            require(size == 24, "kernel: malformed LC_UUID")
            identifier = bounded(data, offset + 8, 16, "UUID")
            require(any(identifier), "kernel: zero UUID is not a usable kernel identity")
            uuids.append(str(uuid.UUID(bytes=bytes(identifier))))
        elif command == 5:
            require(size == 288, "kernel: unsupported LC_UNIXTHREAD layout")
            flavor, words = unpack("<II", data, offset + 8, "thread state")
            require((flavor, words) == (6, 68), "kernel: expected ARM_THREAD_STATE64")
            entries.append(unpack("<Q", data, offset + 272, "thread PC")[0])
        elif command == 2:
            require(size == 24, "kernel: malformed LC_SYMTAB")
            symtabs.append(unpack("<4I", data, offset + 8, "symbol table command"))
        elif command == 0x80000034:
            require(size == 16, "kernel: malformed chained-fixup command")
            dataoff, datasize = unpack("<II", data, offset + 8, "chained fixups")
            bounded(data, dataoff, datasize, "chained fixups")
            require(datasize == 0, "kernel: unsupported nonempty LC_DYLD_CHAINED_FIXUPS; no fixups are guessed")
            fixups.append({"offset": dataoff, "bytes": datasize})
        offset += size
    require(offset == command_end and len(uuids) == len(entries) == len(symtabs) == 1,
            "kernel: expected exact command span, one UUID, one UNIXTHREAD, and one SYMTAB")
    require(len({s['name'] for s in segments}) == len(segments), "kernel: duplicate segment names")
    loadable = [s for s in segments if s['vmsize'] and s['name'] not in {"__PAGEZERO", "__LINKEDIT"}]
    require(loadable, "kernel: no loadable segments")
    require(all(s['vmaddr'] % PAGE == s['vmsize'] % PAGE == 0 for s in loadable),
            "kernel: loadable VM segments are not 16 KiB aligned")
    disjoint([(s['vmaddr'], s['vmaddr'] + s['vmsize']) for s in loadable], "kernel VM")
    entry = entries[0]
    require(entry % 4 == 0 and any(s['initprot'] & 4 and s['vmaddr'] <= entry < s['vmaddr'] + s['filesize']
                                  for s in loadable), "kernel: entry is not executable, file-backed ARM64 code")
    symoff, nsyms, stroff, strsize = symtabs[0]
    bounded(data, symoff, nsyms * 16, "Mach-O nlist_64 table")
    strings = bounded(data, stroff, strsize, "Mach-O strings")
    required = ("_venus_bootstrap_init", "_sweet_early_configure", "_sweet_early_enabled")
    definitions = {name: [] for name in required}
    for index in range(nsyms):
        string_index, kind, section_index, _, value = unpack("<IBBHQ", data, symoff + 16 * index, "Mach-O symbol")
        require(string_index < strsize, "kernel: symbol string index exceeds string table")
        terminator = strings.find(b"\0", string_index)
        require(terminator >= 0, "kernel: unterminated symbol name")
        name = strings[string_index:terminator].decode("utf-8", errors="replace")
        if name in required and not kind & 0xe0 and kind & 0xe == 0xe:
            require(1 <= section_index <= len(sections), f"kernel: invalid section for {name}")
            section = sections[section_index - 1]
            require(section['segment']['initprot'] & 4 and section['address'] <= value < section['address'] + section['size'],
                    f"kernel: {name} is not a definition in an executable section")
            definitions[name].append(value)
    markers = [b"VENUS BOOT174: stage=ufs-ready metadata-only=1", b"VENUS USB174:", b"VENUS FB174:"]
    marker_present = {marker.decode(): any(marker in data[s['fileoff']:s['fileoff'] + s['filesize']] for s in loadable)
                      for marker in markers}
    if not packaging_only:
        require(all(len(values) == 1 for values in definitions.values()),
                "kernel: missing or ambiguous 0174/0175 executable symbols; old kernels require --packaging-only")
        require(all(marker_present.values()), "kernel: missing 0174 log markers in loadable file bytes")
    return {"cpu_type": cpu, "cpu_subtype": subtype, "file_type": filetype,
            "uuid": uuids[0], "entry_va": entry, "symbol_count": nsyms,
            "segments": segments, "loadable_segments": loadable,
            "required_symbol_definitions": definitions, "loadable_log_markers": marker_present,
            "chained_fixups": fixups, "kernel_174_175_identity_required": not packaging_only}


def parse_adt(data):
    nodes = 0

    def node(offset, depth):
        nonlocal nodes
        nodes += 1
        require(depth <= 256 and nodes <= 100000, "ADT: excessive tree depth/node count")
        nprops, nchildren = unpack("<II", data, offset, "ADT node")
        require(nprops <= 100000 and nchildren <= 100000, "ADT: excessive property/child count")
        offset += 8
        props = {}
        for _ in range(nprops):
            header = bounded(data, offset, 36, "ADT property")
            key = header[:32].split(b"\0", 1)[0].decode("ascii")
            size, = struct.unpack_from("<I", header, 32)
            require(key and key not in props, "ADT: empty/duplicate property name")
            value = bounded(data, offset + 36, size & 0x7fffffff, "ADT property value")
            props[key] = (size >> 31, value)
            offset += 36 + align(size & 0x7fffffff, 4)
            bounded(data, 0, offset, "ADT property padding")
        children = []
        for _ in range(nchildren):
            child, offset = node(offset, depth + 1)
            children.append(child)
        return {"props": props, "children": children}, offset

    root, consumed = node(0, 0)
    require(consumed == len(data), "ADT: trailing bytes or incomplete parse")

    def named_child(parent, name):
        matches = [child for child in parent['children'] if child['props'].get('name', (0, b''))[1].rstrip(b'\0') == name]
        require(len(matches) == 1, f"ADT: expected one {name.decode()} child")
        return matches[0]

    chosen = named_child(root, b"chosen")
    dram = []
    for key in ["dram-base", "dram-size"]:
        flags, value = chosen['props'].get(key, (1, b""))
        require(flags == 0 and len(value) == 8, f"ADT: invalid chosen/{key}")
        dram.append(struct.unpack("<Q", value)[0])
    maps = [child for child in chosen['children'] if child['props'].get('name', (0, b''))[1].rstrip(b'\0') == b'memory-map']
    require(len(maps) <= 1, "ADT: duplicate memory-map")
    ramdisk = None
    if maps and 'RAMDisk' in maps[0]['props']:
        flags, value = maps[0]['props']['RAMDisk']
        require(flags == 0 and len(value) == 16, "ADT: invalid RAMDisk property")
        ramdisk = list(struct.unpack("<2Q", value))
    return {"nodes": nodes, "dram_base": dram[0], "dram_size": dram[1], "ramdisk": ramdisk}


def inspect_payload(payload, adt, expected_command, kernel, macho):
    require(len(payload) >= 680 and payload[:8] == b"SWEETXNU", "payload: invalid header magic/length")
    version, nsegs = unpack("<II", payload, 8, "payload header")
    require(version == 1 and 1 <= nsegs <= 64, "payload: unsupported version/segment count")
    virtual, entry, adt_off, adt_size, kernel_end, physical, memory_size = unpack("<7Q", payload, 16, "payload memory")
    table_end = 680 + 32 * nsegs
    bounded(payload, 680, 32 * nsegs, "payload segment table")
    command = bounded(payload, 72, 608, "payload command line")
    require(len(expected_command) <= 607 and not any(c in expected_command for c in (b"\0", b"\n", b"\r")),
            "cmdline-file: expected at most 607 exact UTF-8 bytes, without NUL or newline")
    expected_command.decode("utf-8")
    require(command == expected_command + b"\0" * (608 - len(expected_command)),
            "payload: command line differs, is truncated, or has nonzero bytes after its terminator")
    require(physical % PAGE == virtual % PAGE == kernel_end % PAGE == memory_size % PAGE == 0 and memory_size > 0,
            "payload: unaligned/empty memory layout")
    physical_end = end64(physical, memory_size, "payload physical RAM")
    virtual_end = end64(virtual, memory_size, "payload virtual RAM")
    require(virtual <= kernel_end <= virtual_end and entry == macho['entry_va'], "payload: invalid kernel end/entry")
    text = [s for s in macho['segments'] if s['name'] == '__TEXT']
    require(len(text) == 1 and text[0]['fileoff'] == 0 and virtual == text[0]['vmaddr'] & ~((1 << 25) - 1),
            "payload: virtual base does not match the Mach-O __TEXT 32 MiB base")
    require(adt_size > 0 and adt_off % 8 == 0 and adt_off >= table_end, "payload: invalid ADT offset/size")
    require(bounded(payload, adt_off, adt_size, "payload ADT") == adt, "payload: ADT differs from expected file")
    require(not any(payload[adt_off + adt_size:]), "payload: unexpected nonzero bytes after ADT")
    adt_info = parse_adt(adt)
    require((physical, memory_size) == (adt_info['dram_base'], adt_info['dram_size']),
            "payload: RAM differs from ADT chosen/dram-base/size")
    expected_segments = macho['loadable_segments']
    require(nsegs in (len(expected_segments), len(expected_segments) + 1), "payload: unexpected extra/missing segments")
    segments, file_ranges, vm_ranges = [], [], []
    for i in range(nsegs):
        address, size, fileoff, filesize = unpack("<4Q", payload, 680 + 32 * i, "payload segment")
        finish = end64(address, size, "payload segment VM")
        copy_size = align(filesize, 8)
        require(size > 0 and address % 8 == size % 8 == fileoff % 8 == 0 and copy_size <= size,
                f"payload segment {i}: invalid copy alignment/size")
        require(virtual <= address < finish <= kernel_end and finish <= virtual_end,
                f"payload segment {i}: outside kernel/RAM VM bounds")
        require(fileoff >= table_end and fileoff + copy_size <= adt_off,
                f"payload segment {i}: source overlaps header/ADT or exceeds source bounds")
        content = bounded(payload, fileoff, filesize, "payload segment file bytes")
        require(not any(payload[fileoff + filesize:fileoff + copy_size]), "payload: nonzero copy64 source padding")
        name = "RAMDisk"
        if i < len(expected_segments):
            original = expected_segments[i]
            require((address, size, filesize) == (original['vmaddr'], original['vmsize'], original['filesize']),
                    f"payload segment {i}: metadata differs from Mach-O")
            require(content == bounded(kernel, original['fileoff'], original['filesize'], "Mach-O segment data"),
                    f"payload segment {i}: bytes differ from the original Mach-O")
            name = original['name']
        else:
            require(size % PAGE == address % PAGE == 0 and filesize > 0 and size == align(filesize, PAGE),
                    "payload: malformed extra RAMDisk segment")
        pa = end64(physical, address - virtual, "payload segment PA")
        require(end64(pa, size, "payload segment PA range") <= physical_end, "payload: physical segment outside RAM")
        segments.append({"name": name, "vmaddr": address, "vmsize": size, "file_offset": fileoff,
                         "file_size": filesize, "copy_size": copy_size, "physical_start": pa,
                         "physical_end": pa + size, "sha256": sha(content)})
        file_ranges.append((fileoff, fileoff + copy_size))
        vm_ranges.append((address, finish))
    disjoint(file_ranges, "payload source")
    disjoint(vm_ranges, "payload VM")
    cursor = table_end
    for lo, hi in sorted((lo, hi) for lo, hi in file_ranges if hi > lo):
        require(not any(payload[cursor:lo]), "payload: nonzero unreferenced bytes between source segments")
        cursor = hi
    require(not any(payload[cursor:adt_off]), "payload: nonzero unreferenced bytes before ADT")
    expected_kernel_end = align(max(s['vmaddr'] + s['vmsize'] for s in expected_segments), PAGE)
    if nsegs > len(expected_segments):
        extra = segments[-1]
        require(extra['vmaddr'] == expected_kernel_end and adt_info['ramdisk'] == [extra['physical_start'], extra['vmsize']],
                "payload: extra segment is not the ADT-advertised RAMDisk directly after the kernel")
        expected_kernel_end += extra['vmsize']
    else:
        require(adt_info['ramdisk'] is None, "payload: ADT advertises a RAMDisk without its segment")
    require(kernel_end == expected_kernel_end, "payload: kernel_end does not match complete loaded segments")
    adt_pa = end64(physical, kernel_end - virtual, "ADT destination")
    adt_copy_end = end64(adt_pa, align(adt_size, 8), "ADT copy64 destination")
    args_pa = align(end64(adt_pa, adt_size, "ADT destination size"), PAGE)
    top = end64(args_pa, PAGE, "boot_args reservation")
    require(adt_copy_end <= args_pa and top <= physical_end, "payload: ADT/16 KiB boot_args space exceeds RAM")
    bounded(payload, adt_off, align(adt_size, 8), "ADT copy64 source padding")
    return {"version": version, "segment_table_offset": 680, "segment_table_end": table_end,
            "segments": segments, "virt_base": virtual, "entry_va": entry,
            "entry_pa": physical + entry - virtual, "kernel_end_va": kernel_end,
            "phys_base": physical, "mem_size": memory_size, "ram_end": physical_end,
            "adt_offset": adt_off, "adt_size": adt_size, "adt_physical_start": adt_pa,
            "adt_copy_end": adt_copy_end, "boot_args_physical_start": args_pa,
            "boot_args_reserved_bytes": PAGE, "top_of_kernel_data": top,
            "command_line_bytes": len(expected_command), "command_line_sha256": sha(expected_command),
            "command_line_exact": True, "adt": adt_info}


def verify(args):
    names = ["kernel", "shim_image", "boot", "boot_template", "vendor_boot", "vendor_template", "payload", "adt", "cmdline_file"]
    contents, file_info = {}, {}
    for name in names:
        contents[name], file_info[name] = read_file(getattr(args, name))
    boot, boot_kernel, boot_ramdisk = boot_layout(contents['boot'], "candidate boot")
    template_boot, _, template_ramdisk = boot_layout(contents['boot_template'], "template boot")
    require(boot_kernel == contents['shim_image'], "boot: kernel is not the exact supplied shim Image")
    require(boot_ramdisk == template_ramdisk, "boot: original template ramdisk was not preserved")
    changed, original = bytearray(contents['boot'][:4096]), bytearray(contents['boot_template'][:4096])
    changed[8:12] = original[8:12]
    require(changed == original, "boot: header changed beyond kernel_size")
    vendor, ramdisk, dtb = vendor_layout(contents['vendor_boot'], "candidate vendor boot")
    template_vendor, _, original_dtb = vendor_layout(contents['vendor_template'], "template vendor boot")
    changed, original = bytearray(contents['vendor_boot'][:4096]), bytearray(contents['vendor_template'][:4096])
    changed[24:28] = original[24:28]
    require(changed == original, "vendor boot: header changed beyond ramdisk_size")
    require(dtb == original_dtb, "vendor boot: template DTB was not preserved")
    archive = inspect_archive(ramdisk, contents['payload'])
    macho = parse_macho(contents['kernel'], args.packaging_only)
    payload = inspect_payload(contents['payload'], contents['adt'], contents['cmdline_file'], contents['kernel'], macho)
    return {"status": "passed", "host_only": True, "device_operations": [],
            "packaging_only": args.packaging_only,
            "scope": "structural artifact verification; no device boot, driver execution, iOS UI, or performance acceptance",
            "files": file_info, "kernel": macho, "boot": boot, "boot_template": template_boot,
            "vendor_boot": vendor, "vendor_template": template_vendor,
            "preserved_boot_ramdisk_sha256": sha(boot_ramdisk), "preserved_vendor_dtb_sha256": sha(dtb),
            "vendor_archive": archive, "payload": payload}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ["kernel", "shim-image", "boot", "boot-template", "vendor-boot", "vendor-template", "payload", "adt", "cmdline-file", "output"]:
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--packaging-only", action="store_true", help="permit an old kernel; do not establish 0174/0175 kernel identity")
    args = parser.parse_args()
    inputs = [getattr(args, name) for name in ("kernel", "shim_image", "boot", "boot_template",
              "vendor_boot", "vendor_template", "payload", "adt", "cmdline_file")]
    if args.output.resolve() in {path.resolve() for path in inputs}:
        print(json.dumps({"status": "failed", "host_only": True,
                          "error": "output must not replace an input artifact"}))
        return 1
    try:
        report = verify(args)
    except (Invalid, OSError, UnicodeError, struct.error, zlib.error) as error:
        report = {"status": "failed", "host_only": True, "device_operations": [],
                  "packaging_only": args.packaging_only, "error": str(error)}
    encoded = json.dumps(report, ensure_ascii=False, indent=2, sort_keys=True) + "\n"
    try:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(encoded)
    except OSError as error:
        print(f"cannot write verification receipt: {error}", file=sys.stderr)
        return 1
    print(encoded, end="")
    return 0 if report['status'] == 'passed' else 1


if __name__ == "__main__":
    raise SystemExit(main())
