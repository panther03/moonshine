"""Dolphin GCI and Wii MSGT sharing use immutable, validated source data."""
from pathlib import Path
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools/dolphin_online"))
import manage_data as m
import msgt_card as c

GAME, NONCE, SHARE, SESSION, CAPS = 0x474d534a, 0x12345678, 0x40000005, 0x80000005, 0x20002


def trace(run=SHARE, duration=120, parent=False):
    header = bytearray(64)
    struct.pack_into(">4s8I", header, 0, c.TRACE_MAGIC, 3, 64, GAME, NONCE, run, 0x201, CAPS, 0x80000)
    if run == SHARE:
        c.put(header, 40, c.PROVENANCE_TAG)
    if parent:
        c.put(header, 28, CAPS | (1 << 21))
        struct.pack_into(">6I", header, 36, 0x23, c.PROVENANCE_TAG, 0x42524348, NONCE, run ^ 1, 1)
    c.put(header, 60, c._inspector.checksum(header[:60]))
    # Exercise both packed framing and a raw chunk, without external assets.
    packed = bytearray()
    for n, codec in ((1, 1), (2, 0)):
        payload = struct.pack(">HH10I", 2, 32, n, n, 0x201, 0, 0, 0, 0, n, 4, 0)
        packed.extend(struct.pack(">8I", run, n, len(payload), c._inspector.checksum(payload), n, n,
                                  codec, 0x4000 if codec else 0))
        if codec:
            packed.extend(struct.pack(">2I", len(payload), len(payload)))
        packed.extend(payload)
    footer = struct.pack(">4s7I", c.FOOTER_MAGIC, run, 2, 64 + len(packed), c.word(header, 28),
                         c.TIMING_TAG if duration else 0, duration, 0)
    return bytes(header + packed + footer)


class TraceSharingTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory(prefix="moonshine-sharing-")
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.data = self.root / "data"

    def file(self, filename, content):
        p = self.root / filename
        p.write_bytes(content)
        return p

    def make_local_gci(self, body):
        shared = trace()
        info = c.inspect_body(shared)
        _, payload = c.imported_payload(shared, info, 0, 0, "Test.mSgt")
        manifest = bytearray(payload[:256])
        c.put(manifest, 20, SESSION)
        c.put(manifest, 88, SESSION)
        c.put(manifest, 224, len(body))
        c.put(manifest, 232, c.word(body, 60))
        c.put(manifest, 236, c._inspector.checksum(body[-32:]))
        c.put(manifest, 12, c.manifest_crc(manifest))
        return m.wrap("jp", c.name_for(0, NONCE, SESSION), bytes(manifest) + body)

    def test_current_wii_export_round_trips(self):
        body = trace()
        source = self.file("Wii recording.msgt", body)
        archive = m.import_ghost(self.data, "jp", source, 5)
        self.assertEqual(archive, m.import_ghost(self.data, "jp", source, 5))
        owner, name, kind, stored = m.read_gci(archive)
        self.assertEqual((owner, name, kind), (b"GMSJSU", c.name_for(5, NONCE, SHARE), "ghosts"))
        self.assertEqual(stored[64 + 256:64 + 256 + len(body)], body)
        output = self.root / "portable.msgt"
        m.export_ghost(archive, output)
        self.assertEqual(output.read_bytes(), body)

    def test_local_archive_exports_portable_identity_without_reencoding_records(self):
        local = trace(run=SESSION, duration=0)
        original = self.make_local_gci(local)
        source = self.file("local.gci", original)
        output = self.root / "portable.msgt"
        m.export_ghost(source, output)
        body = output.read_bytes()
        self.assertEqual(source.read_bytes(), original)
        self.assertTrue(c.shared_identity(body))
        self.assertEqual(c.timed_duration(body[-32:]), 120)
        self.assertEqual(c.inspect_body(body)["records"], c.inspect_body(local)["records"])
        second = self.root / "portable-2.msgt"
        m.export_ghost(source, second)
        self.assertEqual(second.read_bytes(), body)
        m.import_ghost(self.data, "jp", output)

    def test_legacy_wii_export_can_use_suggested_duration(self):
        source = self.file("old_01234[ff001234].MSGT", trace(duration=0))
        archive = m.import_ghost(self.data, "jp", source)
        output = self.root / "timed.msgt"
        m.export_ghost(archive, output)
        self.assertEqual(c.timed_duration(output.read_bytes()[-32:]), 148)

    def test_wrong_region_and_parent_required_traces_are_refused(self):
        source = self.file("jp.msgt", trace())
        with self.assertRaisesRegex(ValueError, "same game region"):
            m.import_ghost(self.data, "pal", source)
        source = self.file("continued.msgt", trace(parent=True))
        with self.assertRaisesRegex(ValueError, "self-contained"):
            m.import_ghost(self.data, "jp", source)
        self.assertFalse(self.data.exists())

    def test_corrupt_record_never_writes_output(self):
        body = bytearray(trace(run=SESSION, duration=0))
        body[110] ^= 1
        source = self.file("bad.gci", self.make_local_gci(bytes(body)))
        output = self.root / "portable.msgt"
        with self.assertRaisesRegex(ValueError, "checksum mismatch"):
            m.export_ghost(source, output)
        self.assertFalse(output.exists())

    def test_import_refuses_a_body_larger_than_the_replay_buffer(self):
        source = self.root / "oversized.msgt"
        with source.open("wb") as stream:
            stream.truncate(c.WATCH_BYTES + 1)
        with self.assertRaisesRegex(ValueError, "replay buffer"):
            m.import_ghost(self.data, "jp", source)
        self.assertFalse(self.data.exists())

    def test_unrelated_or_too_small_format_never_writes_output(self):
        with self.assertRaisesRegex(ValueError, "cannot fit"):
            m.import_ghost(self.data, "jp", self.file("truncated.msgt", b"MSTR"))
        source = self.file("local.gci", self.make_local_gci(trace(run=SESSION, duration=0)))
        with self.assertRaisesRegex(ValueError, "extension"):
            m.export_ghost(source, self.root / "legacy.smsghost")
        self.assertFalse(self.data.exists())


if __name__ == "__main__":
    unittest.main()
