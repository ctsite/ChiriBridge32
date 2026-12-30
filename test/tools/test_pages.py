#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What the website offers on each channel (tools/pages.py), and the order of
versions (tools/release.py), without GitHub and without images.

    python3 test/tools/test_pages.py
"""

import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import pages  # noqa: E402
import release  # noqa: E402


def releases(*tags):
    return json.dumps([{"tag_name": t.strip("!"), "draft": t.endswith("!"), "prerelease": "-" in t} for t in tags])


class Pages(unittest.TestCase):
    def test_order(self):
        inorder = ["0.3.1-dev.6", "0.4.0-beta.1", "0.4.0-beta.2", "0.4.0-beta.10", "0.4.0-rc.1", "0.4.0", "0.4.1-beta.1", "0.4.1", "0.10.0"]
        self.assertEqual(sorted(reversed(inorder), key=release.order), inorder)

    def test_newest(self):
        for tags, want in (((), (None, None)),
                           (("0.4.0-beta.1",), (None, "0.4.0-beta.1")),
                           (("0.4.0", "0.4.0-beta.2"), ("0.4.0", None)),
                           (("0.4.0-beta.9", "0.4.0-beta.10", "0.3.0"), ("0.3.0", "0.4.0-beta.10")),
                           (("0.5.0-beta.1!", "0.4.0", "0.4.0-beta.1"), ("0.4.0", None)),
                           (("0.4.0", "0.4.1-beta.1", "0.3.9"), ("0.4.0", "0.4.1-beta.1"))):
            with self.subTest(tags), mock.patch.object(pages, "gh", return_value=releases(*tags)):
                self.assertEqual(pages.newest("o/n"), want)

    # Which lists each version is on, and whose files the installer writes.
    def laid_out(self, *tags):
        done = []
        with tempfile.TemporaryDirectory() as d, mock.patch.object(pages, "gh", return_value=releases(*tags)), \
             mock.patch.object(pages, "fetched", side_effect=lambda repo, version, folder: version), \
             mock.patch.object(pages.build_site, "build"), \
             mock.patch.object(release, "lay_out", side_effect=lambda assets, out, base, lists, installer=True: done.append((assets, lists, installer))):
            pages.lay_out("o/n", Path(d, "site"))
        return done

    def test_channels(self):
        self.assertEqual(self.laid_out(), [])
        self.assertEqual(self.laid_out("0.4.0-beta.1"), [("0.4.0-beta.1", ["beta.json"], True)])
        self.assertEqual(self.laid_out("0.4.0", "0.4.0-beta.1"), [("0.4.0", ["release.json", "beta.json"], True)])
        self.assertEqual(self.laid_out("0.4.0", "0.5.0-beta.1"), [("0.4.0", ["release.json"], True), ("0.5.0-beta.1", ["beta.json"], False)])

    def test_sums(self):
        with tempfile.TemporaryDirectory() as d:
            name = "chiribridge32-1.0.0-esp32s3.bin"
            Path(d, name).write_bytes(b"one")
            release.write_sums(d, "1.0.0")
            release.check_sums(d, "1.0.0")
            Path(d, name).write_bytes(b"two")
            self.assertRaises(release.Error, release.check_sums, d, "1.0.0")
            Path(d, name).unlink()
            self.assertRaises(release.Error, release.check_sums, d, "1.0.0")
        for bad in ("x  ../../evil", "x  chiribridge32-1.0.0-../a", "x  chiribridge32-1.0.1-esp32s3.bin"):
            self.assertRaises(release.Error, release.read_sums, bad, "1.0.0")


if __name__ == "__main__":
    unittest.main()
