"""Release identity and admission checks must survive packager consolidation."""
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import release_prerelease as release


class ReleaseTests(unittest.TestCase):
    def test_prototypes_cannot_share_build_or_package_identity(self):
        a, b = release.Release(27), release.Release(28)
        self.assertNotEqual(a.app, b.app)
        self.assertNotEqual(a.tree("console"), b.tree("console"))
        self.assertNotEqual(a.tree("console"), a.tree("emu"))
        self.assertEqual(a.version, "3.0.0 Timewarp PR27")
        for number in (-1, 0, 26, 10000):
            with self.assertRaises(ValueError):
                release.Release(number)
        with self.assertRaises(ValueError):
            a.tree("../console")

    def test_public_profile_rejects_private_or_incomplete_cache(self):
        spec = release.Release(79)
        with tempfile.TemporaryDirectory() as directory, patch.object(release, "ROOT", Path(directory)):
            for target in ("console", "emu"):
                with self.subTest(target=target):
                    tree = spec.tree(target)
                    tree.mkdir(parents=True)
                    flags = release.profile(spec, target)
                    for name in ("MOONSHINE_GHOST_TRACE", "TIMEWARP_QF_MEMORY", "TIMEWARP_UPPER_MENU_CODE"):
                        self.assertEqual(flags[name], "ON")
                    for name in ("MOONSHINE_MEMORY_TELEMETRY", "MOONSHINE_MEMORY_CAPTURE",
                                 "MOONSHINE_GHOST_TRACE_CONTROL"):
                        self.assertEqual(flags[name], "OFF")
                    cache = tree / "CMakeCache.txt"
                    cache.write_text("".join(f"{k}:STRING={v}\n" for k, v in flags.items()))
                    self.assertEqual(release.verified_profile(spec, target), flags)
                    flags["MOONSHINE_GHOST_TRACE_CONTROL"] = "ON"
                    del flags["MOONSHINE_GHOST_TRACE"]
                    cache.write_text("".join(f"{k}:STRING={v}\n" for k, v in flags.items()))
                    with self.assertRaisesRegex(ValueError, "MOONSHINE_GHOST_TRACE.*MOONSHINE_GHOST_TRACE_CONTROL"):
                        release.verified_profile(spec, target)

    def test_existing_package_is_never_replaced(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory)
            sentinel = output / "original.zip"
            sentinel.write_bytes(b"preserve")
            with self.assertRaises(FileExistsError):
                release.package(release.Release(27), output)
            self.assertEqual(sentinel.read_bytes(), b"preserve")

    def test_stale_sources_fail_before_packaging(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            spec = release.Release(27)
            tree = root / "build/pr27-console"
            tree.mkdir(parents=True)
            release.save(tree / "pr27-build-receipt.json", dict(passed=True, sources={"x": "old"}))
            output = root / "package"
            with patch.object(release, "ROOT", root), patch.object(release, "sources", return_value={"x": "new"}):
                with self.assertRaisesRegex(ValueError, "stale"):
                    release.package(spec, output)
            self.assertFalse(output.exists())


if __name__ == "__main__":
    unittest.main()
