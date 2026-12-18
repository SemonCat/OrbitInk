"""Digest reuse is allowed only for stable filesystem identity and metadata."""
import hashlib
import json
import os
import tempfile
import time
import unittest
from pathlib import Path
from unittest.mock import patch

import release_sdk as sdk

HOUR_NS = 3600 * 10**9
MODIFIED = hashlib.sha256(b"modified").hexdigest()


def settled_clock():
    """Mock clock for cache-hit tests: every input written by a test is settled."""
    return time.time_ns() + HOUR_NS


class DigestInventoryTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.inputs = self.root / "inputs"
        self.inputs.mkdir()
        self.file = self.inputs / "archive.a"
        self.file.write_bytes(b"original")
        self.cache = sdk.DigestCache(self.root / "digests.json", clock=settled_clock)

    def fresh_cache(self, now):
        """Cache whose clock reads `now[0]`, starting at the input's own ctime (unsettled)."""
        now.append(self.file.stat().st_ctime_ns)
        return sdk.DigestCache(self.root / "fresh.json", clock=lambda: now[0])

    def rewrite_with_identical_tuple(self):
        """Same-size rewrite with restored mtime inside one coarse ctime tick."""
        signature = sdk.DigestCache.signature(self.file)
        stat = self.file.stat()
        self.file.write_bytes(b"modified")
        os.utime(self.file, ns=(stat.st_atime_ns, stat.st_mtime_ns))
        return patch.object(sdk.DigestCache, "signature", return_value=signature)

    def test_unchanged_inventory_reuses_sha_in_memory_and_across_runs(self):
        with patch.object(sdk, "sha", wraps=sdk.sha) as hash_file:
            baseline = sdk.inventory(self.inputs, self.cache)
            self.assertEqual(hash_file.call_count, 1)
            self.assertEqual(sdk.inventory(self.inputs, self.cache), baseline)
            self.assertEqual(hash_file.call_count, 1)
            self.cache.save()
            reloaded = sdk.DigestCache(self.cache.path, clock=settled_clock)
            self.assertEqual(sdk.inventory(self.inputs, reloaded), baseline)
            self.assertEqual(hash_file.call_count, 1)

    def test_same_length_change_with_restored_mtime_rehashes(self):
        cache = self.fresh_cache([])
        before = sdk.inventory(self.inputs, cache)
        stat = self.file.stat()
        self.file.write_bytes(b"modified")
        os.utime(self.file, ns=(stat.st_atime_ns, stat.st_mtime_ns))
        with patch.object(sdk, "sha", wraps=sdk.sha) as hash_file:
            self.assertNotEqual(sdk.inventory(self.inputs, cache), before)
            self.assertEqual(hash_file.call_count, 1)

    def test_identical_tuple_rewrite_rehashes_fresh_entry_immediately(self):
        cache = self.fresh_cache([])
        cache.hash(self.file)
        with self.rewrite_with_identical_tuple():
            self.assertEqual(cache.hash(self.file), MODIFIED)

    def test_identical_tuple_rewrite_rehashes_fresh_entry_after_reload_and_time_passing(self):
        now = []
        cache = self.fresh_cache(now)
        cache.hash(self.file)
        cache.save()
        with self.rewrite_with_identical_tuple():
            now[0] += HOUR_NS
            reloaded = sdk.DigestCache(cache.path, clock=lambda: now[0])
            self.assertEqual(reloaded.hash(self.file), MODIFIED)
            # The re-measurement happened after settling, so it is now reusable.
            with patch.object(sdk, "sha", wraps=sdk.sha) as hash_file:
                self.assertEqual(reloaded.hash(self.file), MODIFIED)
                self.assertEqual(hash_file.call_count, 0)

    def test_future_timestamp_is_never_settled(self):
        cache = sdk.DigestCache(self.root / "future.json",
                                clock=lambda: self.file.stat().st_ctime_ns - HOUR_NS)
        cache.hash(self.file)
        with patch.object(sdk, "sha", wraps=sdk.sha) as hash_file:
            cache.hash(self.file)
            self.assertEqual(hash_file.call_count, 1)

    def test_legacy_entry_without_settled_marker_rehashes(self):
        self.cache.hash(self.file)
        self.cache.save()
        record = json.loads(self.cache.path.read_text())
        del record["entries"][str(self.file.absolute())]["settled"]
        record["checksum"] = sdk.digest(record["entries"])
        self.cache.path.write_text(json.dumps(record))
        with patch.object(sdk, "sha", wraps=sdk.sha) as hash_file:
            sdk.DigestCache(self.cache.path, clock=settled_clock).hash(self.file)
            self.assertEqual(hash_file.call_count, 1)

    def test_every_stat_tuple_field_participates_in_invalidation(self):
        for field in range(5):
            with self.subTest(field=field):
                self.cache.hash(self.file)
                changed = sdk.DigestCache.signature(self.file)
                changed[field] += 1
                with patch.object(self.cache, "signature", return_value=changed):
                    with patch.object(sdk, "sha", wraps=sdk.sha) as hash_file:
                        self.cache.hash(self.file)
                        self.assertEqual(hash_file.call_count, 1)

    def test_new_deleted_and_renamed_files_change_inventory(self):
        baseline = sdk.inventory(self.inputs, self.cache)
        added = self.inputs / "new.a"
        added.write_bytes(b"new")
        with patch.object(sdk, "sha", wraps=sdk.sha) as hash_file:
            expanded = sdk.inventory(self.inputs, self.cache)
            self.assertEqual(hash_file.call_count, 1)
        self.assertNotEqual(expanded, baseline)
        added.unlink()
        self.assertEqual(sdk.inventory(self.inputs, self.cache), baseline)
        self.file.rename(self.inputs / "renamed.a")
        self.assertNotEqual(sdk.inventory(self.inputs, self.cache), baseline)

    def test_link_target_change_invalidates_even_with_same_contents(self):
        alternate = self.inputs / "alternate.a"
        alternate.write_bytes(self.file.read_bytes())
        link = self.inputs / "linked.a"
        link.symlink_to(self.file.name)
        before = sdk.inventory(self.inputs, self.cache)
        link.unlink()
        link.symlink_to(alternate.name)
        self.assertNotEqual(sdk.inventory(self.inputs, self.cache), before)

    def test_corrupt_persisted_cache_rehashes(self):
        self.cache.hash(self.file)
        self.cache.save()
        record = json.loads(self.cache.path.read_text())
        record["entries"][str(self.file)]["sha256"] = "0" * 64
        self.cache.path.write_text(json.dumps(record))
        with patch.object(sdk, "sha", wraps=sdk.sha) as hash_file:
            sdk.inventory(self.inputs, sdk.DigestCache(self.cache.path, clock=settled_clock))
            self.assertEqual(hash_file.call_count, 1)

    def test_change_while_hashing_fails_closed(self):
        original = sdk.sha
        def mutate(path):
            value = original(path)
            self.file.write_bytes(b"changed during hashing")
            return value
        with patch.object(sdk, "sha", side_effect=mutate):
            with self.assertRaisesRegex(RuntimeError, "changed while"):
                self.cache.hash(self.file)


if __name__ == "__main__":
    unittest.main()
