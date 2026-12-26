#!/usr/bin/env python3
"""Brand the unsigned CEF bootstrap without changing its loader or manifest."""

import argparse
import copy
import struct
from dataclasses import dataclass, field
from pathlib import Path


def align(value, boundary):
    if boundary <= 0 or boundary & (boundary - 1):
        raise ValueError("PE alignment must be a positive power of two")
    return (value + boundary - 1) & -boundary


def span(data, offset, size):
    if offset < 0 or size < 0 or offset + size > len(data):
        raise ValueError("Resource or PE field is outside the file")
    return data[offset : offset + size]


@dataclass
class Directory:
    metadata: bytes = bytes(12)
    children: dict = field(default_factory=dict)


@dataclass
class Resource:
    data: bytes
    code_page: int = 0


class Image:
    def __init__(self, data):
        self.data = data
        if span(data, 0, 2) != b"MZ":
            raise ValueError("Input is not a DOS/PE image")
        self.pe = struct.unpack("<I", span(data, 60, 4))[0]
        if span(data, self.pe, 4) != b"PE\0\0":
            raise ValueError("Input is not a PE image")
        self.coff = self.pe + 4
        self.count = struct.unpack("<H", span(data, self.coff + 2, 2))[0]
        optional_size = struct.unpack("<H", span(data, self.coff + 16, 2))[0]
        self.optional = self.coff + 20
        magic = struct.unpack("<H", span(data, self.optional, 2))[0]
        if magic not in (0x10B, 0x20B):
            raise ValueError("Unsupported PE optional header")
        directory_offset = 112 if magic == 0x20B else 96
        if optional_size < directory_offset + 5 * 8:
            raise ValueError("PE data directories are missing")
        span(data, self.optional, optional_size)
        directory_count = struct.unpack(
            "<I", span(data, self.optional + directory_offset - 4, 4)
        )[0]
        if not 5 <= directory_count <= (optional_size - directory_offset) // 8:
            raise ValueError("PE data directory count is invalid")
        self.directories = self.optional + directory_offset
        if any(struct.unpack("<II", span(data, self.directories + 4 * 8, 8))):
            raise ValueError("Refusing to modify a bootstrap with an Authenticode certificate")
        self.section_alignment, self.file_alignment = struct.unpack(
            "<II", span(data, self.optional + 32, 8)
        )
        self.header_size = struct.unpack("<I", span(data, self.optional + 60, 4))[0]
        self.table = self.optional + optional_size
        self.sections = []
        for index in range(self.count):
            header = span(data, self.table + index * 40, 40)
            virtual_size, address, raw_size, raw = struct.unpack_from("<IIII", header, 8)
            span(data, raw, raw_size)
            self.sections.append((virtual_size, address, raw_size, raw))

    def file_offset(self, address, size):
        for _, virtual, raw_size, raw in self.sections:
            if virtual <= address and address + size <= virtual + raw_size:
                return raw + address - virtual
        raise ValueError("Resource RVA is outside a mapped file section")

    def resources(self):
        address, size = struct.unpack("<II", span(self.data, self.directories + 2 * 8, 8))
        if not address or not size:
            return Directory()
        base = self.file_offset(address, size)

        def take(offset, length):
            if offset < 0 or offset + length > size:
                raise ValueError("Resource directory offset is out of bounds")
            return span(self.data, base + offset, length)

        def read(offset, ancestors):
            if offset in ancestors or len(ancestors) >= 8:
                raise ValueError("Cyclic or excessively deep resource directory")
            header = take(offset, 16)
            named, numbered = struct.unpack_from("<HH", header, 12)
            node = Directory(header[:12])
            for index in range(named + numbered):
                name, target = struct.unpack("<II", take(offset + 16 + index * 8, 8))
                if name & 0x80000000:
                    at = name & 0x7FFFFFFF
                    length = struct.unpack("<H", take(at, 2))[0]
                    name = take(at + 2, length * 2).decode("utf-16le")
                if name in node.children:
                    raise ValueError("Duplicate resource name")
                if target & 0x80000000:
                    child = read(target & 0x7FFFFFFF, ancestors + (offset,))
                else:
                    rva, length, page, reserved = struct.unpack("<IIII", take(target, 16))
                    if reserved:
                        raise ValueError("Resource data entry has a nonzero reserved field")
                    child = Resource(span(self.data, self.file_offset(rva, length), length), page)
                node.children[name] = child
            return node

        return read(0, ())


def compiled_resources(data):
    root = Directory()
    offset = 0
    while offset < len(data):
        size, header_size = struct.unpack("<II", span(data, offset, 8))
        if header_size < 24:
            raise ValueError("Invalid compiled resource header")
        end = offset + header_size
        cursor = offset + 8

        def identifier():
            nonlocal cursor
            value = struct.unpack("<H", span(data, cursor, 2))[0]
            cursor += 2
            if value == 0xFFFF:
                value = struct.unpack("<H", span(data, cursor, 2))[0]
                cursor += 2
                return value
            units = []
            while value:
                units.append(value)
                value = struct.unpack("<H", span(data, cursor, 2))[0]
                cursor += 2
            return struct.pack(f"<{len(units)}H", *units).decode("utf-16le")

        kind, name = identifier(), identifier()
        cursor = align(cursor, 4)
        if cursor + 16 != end:
            raise ValueError("Invalid compiled resource metadata size")
        language = struct.unpack("<H", span(data, cursor + 6, 2))[0]
        payload = span(data, end, size)
        if size:
            if kind not in (3, 14, 16):
                raise ValueError("Brand resources may contain only icons and version information")
            names = root.children.setdefault(kind, Directory())
            languages = names.children.setdefault(name, Directory())
            if language in languages.children:
                raise ValueError("Duplicate compiled resource")
            languages.children[language] = Resource(payload)
        offset = align(end + size, 4)
    if set(root.children) != {3, 14, 16}:
        raise ValueError("Brand resource must include ICON, GROUP_ICON and VERSION")
    return root


def serialize(root, address):
    data = bytearray()

    def reserve(size, boundary=4):
        offset = align(len(data), boundary)
        data.extend(bytes(offset + size - len(data)))
        return offset

    def key(value):
        if isinstance(value, str):
            encoded = value.encode("utf-16le")
            return (0, struct.unpack(f"<{len(encoded) // 2}H", encoded))
        return (1, value)

    def write(node):
        entries = sorted(node.children.items(), key=lambda entry: key(entry[0]))
        offset = reserve(16 + len(entries) * 8)
        data[offset : offset + 12] = node.metadata
        named = sum(isinstance(name, str) for name, _ in entries)
        struct.pack_into("<HH", data, offset + 12, named, len(entries) - named)
        for index, (name, child) in enumerate(entries):
            if isinstance(name, str):
                encoded = name.encode("utf-16le")
                name_offset = reserve(2 + len(encoded), 2)
                struct.pack_into("<H", data, name_offset, len(encoded) // 2)
                data[name_offset + 2 : name_offset + 2 + len(encoded)] = encoded
                name = name_offset | 0x80000000
            if isinstance(child, Directory):
                target = write(child) | 0x80000000
            else:
                target = reserve(16)
                payload = reserve(len(child.data))
                data[payload : payload + len(child.data)] = child.data
                struct.pack_into("<IIII", data, target, address + payload, len(child.data), child.code_page, 0)
            struct.pack_into("<II", data, offset + 16 + index * 8, name, target)
        return offset

    if write(root) != 0:
        raise ValueError("Resource root was not written at offset zero")
    return data


def brand(bootstrap, compiled):
    image = Image(bootstrap)
    root = image.resources()
    replacements = compiled_resources(compiled)
    for kind, replacement in replacements.children.items():
        # Keep the bootstrap's existing group/version IDs for any loader lookups.
        if kind in (14, 16) and kind in root.children:
            original = root.children[kind]
            template = next(iter(replacement.children.values()))
            replacement = Directory(original.metadata, {name: copy.deepcopy(template) for name in original.children})
        root.children[kind] = replacement
    new_header = image.table + image.count * 40
    if new_header + 40 > image.header_size or any(span(bootstrap, new_header, 40)):
        raise ValueError("PE headers have no unused space for the brand resource section")
    if not image.sections or image.count >= 96:
        raise ValueError("PE section count is invalid")
    address = align(
        max(virtual + max(virtual_size, raw_size) for virtual_size, virtual, raw_size, _ in image.sections),
        image.section_alignment,
    )
    resources = serialize(root, address)
    raw = align(len(bootstrap), image.file_alignment)
    raw_size = align(len(resources), image.file_alignment)
    output = bytearray(bootstrap)
    output.extend(bytes(raw + raw_size - len(output)))
    output[raw : raw + len(resources)] = resources
    struct.pack_into("<8sIIIIIIHHI", output, new_header, b".drsres\0", len(resources), address, raw_size, raw, 0, 0, 0, 0, 0x40000040)
    struct.pack_into("<H", output, image.coff + 2, image.count + 1)
    initialized = struct.unpack_from("<I", output, image.optional + 8)[0]
    struct.pack_into("<I", output, image.optional + 8, initialized + raw_size)
    struct.pack_into("<I", output, image.optional + 56, align(address + len(resources), image.section_alignment))
    struct.pack_into("<II", output, image.directories + 2 * 8, address, len(resources))
    checksum_offset = image.optional + 64
    struct.pack_into("<I", output, checksum_offset, 0)
    checksum = 0
    for offset in range(0, len(output), 2):
        value = output[offset] | (output[offset + 1] << 8 if offset + 1 < len(output) else 0)
        checksum += value
        checksum = (checksum & 0xFFFF) + (checksum >> 16)
    checksum = (checksum & 0xFFFF) + (checksum >> 16)
    struct.pack_into("<I", output, checksum_offset, (checksum + len(output)) & 0xFFFFFFFF)
    for _, _, size, offset in image.sections:
        if span(output, offset, size) != span(bootstrap, offset, size):
            raise ValueError("Branding changed an original PE section")
    if Image(output).resources() != root:
        raise ValueError("Branded resource tree did not round-trip")
    return output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bootstrap", required=True, type=Path)
    parser.add_argument("--resources", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    if args.bootstrap.resolve() == args.output.resolve():
        parser.error("The SDK bootstrap must not be overwritten")
    try:
        output = brand(args.bootstrap.read_bytes(), args.resources.read_bytes())
        args.output.parent.mkdir(parents=True, exist_ok=True)
        temporary = args.output.with_name(args.output.name + ".brand-tmp")
        temporary.write_bytes(output)
        temporary.replace(args.output)
    except (OSError, ValueError, struct.error, UnicodeError) as error:
        parser.exit(1, f"Could not brand the CEF bootstrap: {error}\n")


if __name__ == "__main__":
    main()
