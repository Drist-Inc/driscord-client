import struct
import unittest

from scripts import brand_windows_bootstrap as branding


def resource_record(kind, name, payload, language=1033):
    header = struct.pack("<IIHHHHIHHII", len(payload), 32, 0xFFFF, kind, 0xFFFF, name, 0, 0x30, language, 0, 0)
    return header + payload + bytes(branding.align(len(payload), 4) - len(payload))


def resources():
    return b"".join(
        [
            resource_record(0, 0, b"", 0),
            resource_record(3, 17, b"brand-icon"),
            resource_record(14, 1, b"brand-group"),
            resource_record(16, 1, b"brand-version"),
        ]
    )


def image():
    directory = branding.Directory(
        children={
            10: branding.Directory(children={"custom": branding.Directory(children={1049: branding.Resource(b"custom-data", 1251)})}),
            14: branding.Directory(children={101: branding.Directory(children={1033: branding.Resource(b"original-group")})}),
            16: branding.Directory(children={1: branding.Directory(children={1033: branding.Resource(b"original-version")})}),
            24: branding.Directory(children={1: branding.Directory(children={1033: branding.Resource(b"<assembly>original manifest</assembly>")})}),
        }
    )
    tree = branding.serialize(directory, 0x2000)
    resource_size = branding.align(len(tree), 0x200)
    result = bytearray(0x400 + resource_size)
    result[:2] = b"MZ"
    struct.pack_into("<I", result, 60, 0x80)
    result[0x80:0x84] = b"PE\0\0"
    struct.pack_into("<HHIIIHH", result, 0x84, 0x8664, 2, 0, 0, 0, 240, 0x22)
    optional = 0x98
    struct.pack_into("<H", result, optional, 0x20B)
    struct.pack_into("<I", result, optional + 8, resource_size)
    struct.pack_into("<II", result, optional + 32, 0x1000, 0x200)
    struct.pack_into("<II", result, optional + 56, 0x3000, 0x200)
    struct.pack_into("<I", result, optional + 108, 16)
    struct.pack_into("<II", result, optional + 112 + 2 * 8, 0x2000, len(tree))
    table = optional + 240
    struct.pack_into("<8sIIIIIIHHI", result, table, b".text\0\0\0", 0x200, 0x1000, 0x200, 0x200, 0, 0, 0, 0, 0x60000020)
    struct.pack_into("<8sIIIIIIHHI", result, table + 40, b".rsrc\0\0\0", len(tree), 0x2000, resource_size, 0x400, 0, 0, 0, 0, 0x40000040)
    result[0x200:0x400] = bytes(range(256)) * 2
    result[0x400:0x400 + len(tree)] = tree
    return bytes(result)


class BrandingTest(unittest.TestCase):
    def test_preserves_loader_sections_manifest_and_unknown_resources(self):
        original = image()
        before = branding.Image(original)
        result = branding.brand(original, resources())
        after = branding.Image(result)
        self.assertEqual(after.count, before.count + 1)
        for _, _, size, offset in before.sections:
            self.assertEqual(result[offset:offset + size], original[offset:offset + size])
        old = before.resources()
        new = after.resources()
        self.assertEqual(new.children[24], old.children[24])
        self.assertEqual(new.children[10], old.children[10])
        self.assertEqual(set(new.children[14].children), {101})
        self.assertEqual(new.children[14].children[101].children[1033].data, b"brand-group")
        self.assertEqual(new.children[16].children[1].children[1033].data, b"brand-version")
        self.assertEqual(new.children[3].children[17].children[1033].data, b"brand-icon")

    def test_rejects_signed_input(self):
        original = bytearray(image())
        parsed = branding.Image(original)
        struct.pack_into("<II", original, parsed.directories + 4 * 8, len(original), 8)
        with self.assertRaisesRegex(ValueError, "Authenticode"):
            branding.brand(original, resources())

    def test_rejects_occupied_header_padding(self):
        original = bytearray(image())
        parsed = branding.Image(original)
        original[parsed.table + parsed.count * 40] = 1
        with self.assertRaisesRegex(ValueError, "unused space"):
            branding.brand(original, resources())

    def test_rejects_resource_directory_cycle(self):
        original = bytearray(image())
        struct.pack_into("<I", original, 0x400 + 20, 0x80000000)
        with self.assertRaisesRegex(ValueError, "Cyclic"):
            branding.Image(original).resources()

    def test_requires_complete_brand_resource(self):
        with self.assertRaisesRegex(ValueError, "ICON, GROUP_ICON and VERSION"):
            branding.brand(image(), resource_record(16, 1, b"version"))


if __name__ == "__main__":
    unittest.main()
