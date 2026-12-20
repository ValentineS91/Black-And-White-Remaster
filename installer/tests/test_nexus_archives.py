"""Temporary synthetic payloads only. No installer, game or real assets."""
import hashlib
from pathlib import Path
import random
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import nexus_archives as nexus


def sha(data):
    return hashlib.sha256(data).hexdigest()


class ArchiveTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.dest = self.root / "out"
        self.dest.mkdir()
        self.data = random.Random(73).randbytes(512)
        self.source = self.root / "source"
        self.source.write_bytes(self.data)

    def test_independent_archives_and_manifest(self):
        names = ["game/a.dds", "game/été.dds", "game/runblack.exe.manifest"]
        files = ((name, self.source) for name in names)
        with patch.object(nexus, "_CHUNK", 37), patch.object(Path, "read_bytes", side_effect=AssertionError):
            entries, parts = nexus.write_parts(files, self.dest, limit=750)
        self.assertEqual(entries, [(len(self.data), sha(self.data), name) for name in names])
        self.assertEqual(len(parts), 3)
        for i, (size, digest, name) in enumerate(parts, 1):
            self.assertEqual(name, f"BW-Remaster-Data-{i:03d}.zip")
            path = self.dest / name
            self.assertEqual((size, digest), (path.stat().st_size, sha(path.read_bytes())))
            self.assertLessEqual(size, 750)
            with zipfile.ZipFile(path) as archive:
                self.assertEqual(archive.namelist(), [names[i-1]])
                self.assertEqual(archive.infolist()[0].compress_type, zipfile.ZIP_DEFLATED)
                self.assertEqual(archive.read(names[i-1]), self.data)

    def test_compressed_space_reused_and_empty_file_preserved(self):
        self.source.write_bytes(bytes(1000))
        empty = self.root / "empty"
        empty.touch()
        files = [("a", self.source), ("b", self.source), ("c", empty)]
        entries, parts = nexus.write_parts(files, self.dest, limit=1300)
        self.assertEqual(len(parts), 1)
        self.assertEqual(entries[-1], (0, sha(b""), "c"))
        with zipfile.ZipFile(self.dest / parts[0][2]) as archive:
            self.assertEqual(archive.namelist(), ["a", "b", "c"])
            self.assertIsNone(archive.testzip())

    def test_zip64_offsets_counts_and_sizes(self):
        with patch.object(zipfile, "ZIP64_LIMIT", 200), patch.object(zipfile, "ZIP_FILECOUNT_LIMIT", 1):
            _, parts = nexus.write_parts([("a", self.source), ("b", self.source)], self.dest)
        path = self.dest / parts[0][2]
        self.assertEqual(len(parts), 1)
        self.assertIn(b"PK\x06\x06", path.read_bytes())
        with zipfile.ZipFile(path) as archive:
            self.assertEqual(archive.read("a"), self.data)
            self.assertEqual(archive.read("b"), self.data)

    def test_limits_include_central_directory(self):
        files = [(str(n), self.source) for n in range(4)]
        _, parts = nexus.write_parts(files, self.dest, limit=1190)
        self.assertEqual(len(parts), 4)
        self.assertTrue(all(size <= 1190 for size, _, _ in parts))

    def test_reject_limit_or_oversize_before_writing(self):
        for limit in (True, 0, -1, 20_000_000_001, 500.5, 550):
            with self.subTest(limit=limit), self.assertRaises(ValueError):
                nexus.write_parts([("first", self.source), ("second", self.source)], self.dest, limit=limit)
            self.assertFalse(any(self.dest.iterdir()))

    def test_post_write_size_check_and_rollback(self):
        with patch.object(nexus, "_bound", return_value=(1, 1)), self.assertRaisesRegex(ValueError, "Finished"):
            nexus.write_parts([("file", self.source)], self.dest, limit=500)
        self.assertFalse(any(self.dest.iterdir()))

    def test_invalid_paths_and_whole_executable(self):
        for name in ("", "/", "game/", "/root", "a//b", "a/../b", "a/./b", r"game\foo",
                     "x:y", "C:/absolute", "NUL.txt", "game/aux ", "com1", "foo.", "lpt².txt",
                     "bad?", "ab\nc", "abc\x00", "g\tf", "GAME/RUNBLACK.EXE", "runblack.exe",
                     "payload.7z", "nested/data.ZIP", "x" * 256):
            with self.subTest(name=name), self.assertRaises(ValueError):
                nexus.write_parts([(name, self.source)], self.dest)
        for name in ("runblack.exe", "payload.zip"):
            source = self.root / name
            source.touch()
            with self.assertRaises(ValueError):
                nexus.write_parts([("renamed.bin", source)], self.dest)
        self.assertFalse(any(self.dest.iterdir()))

    def test_duplicates_and_directory_collisions_even_across_parts(self):
        for a, b in (("A", "a"), ("game/a", "GAME/A"), ("a", "A/b"), ("A/b", "a")):
            with self.subTest(a=a, b=b), self.assertRaises(ValueError):
                nexus.write_parts([(a, self.source), (b, self.source)], self.dest, limit=750)
        self.assertFalse(any(self.dest.iterdir()))

    def test_destination_and_input_guards(self):
        with self.assertRaises(ValueError):
            nexus.write_parts([], self.dest)
        with self.assertRaises(ValueError):
            nexus.write_parts([("dir", self.root)], self.dest)
        with self.assertRaises(FileNotFoundError):
            nexus.write_parts([("a", self.source)], self.root / "missing")
        sentinel = self.dest / "keep"
        sentinel.write_bytes(b"original")
        with self.assertRaises(ValueError):
            nexus.write_parts([("a", self.source)], self.dest)
        self.assertEqual(sentinel.read_bytes(), b"original")

    def test_changed_input_rolls_back_all_parts(self):
        second = self.root / "second"
        second.write_bytes(self.data)

        def files():
            yield "first", self.source
            yield "second", second
            second.write_bytes(b"short")

        with self.assertRaisesRegex(ValueError, "Changed source"):
            nexus.write_parts(files(), self.dest, limit=750)
        self.assertFalse(any(self.dest.iterdir()))


if __name__ == "__main__":
    unittest.main()
