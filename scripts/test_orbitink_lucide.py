"""Lucide icons + LICENSE companion asset: Git-object binding to the SDK gitlink, offline checks."""

import base64
import gzip
import io
import json
import subprocess
import sys
import tarfile
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import lucide_assets as lucide  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
LICENSE = b"ISC License\n\nCopyright (c) fixture Lucide Icons and Contributors\n"


def git(cwd, *args):
    return subprocess.check_output(["git", "-c", "user.name=Test", "-c", "user.email=test@example.invalid",
                                    "-c", "protocol.file.allow=always", *args], cwd=cwd, text=True).strip()


def commit_all(cwd, message="fixture"):
    git(cwd, "add", "-A")
    git(cwd, "commit", "-qm", message)
    return git(cwd, "rev-parse", "HEAD")


def write(root, files):
    for name, data in files.items():
        path = Path(root) / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)


def lucide_checkout(base, sdks=("freeink-sdk", "freeink-sdk-x4c")):
    """Root repo -> SDK gitlink(s) -> nested Lucide gitlink, all checked out like `submodules: recursive`.

    Returns (root, {sdk path: sdk commit}, lucide commit)."""
    upstream = base / "lucide-upstream"
    upstream.mkdir()
    git(upstream, "init", "-q")
    write(upstream, {"LICENSE": LICENSE, "icons/book.svg": b"<svg>book</svg>\n",
                     "icons/book.json": b'{"tags": []}\n', "icons/sub/x.svg": b"<svg>x</svg>\n",
                     "README.md": b"not shipped\n", "packages/lucide/index.js": b"not shipped\n"})
    lucide_commit = commit_all(upstream)
    root = base / "root"
    root.mkdir()
    git(root, "init", "-q")
    write(root, {"README.md": b"root\n"})
    pins = {}
    for sdk in sdks:
        path = root / sdk
        path.mkdir()
        git(path, "init", "-q")
        write(path, {"LICENSE": b"sdk\n", "libs/assets/Icons/library.json": b"{}\n"})
        nested = path / lucide.LUCIDE_PATH
        git(path.parent, "clone", "-q", str(upstream), str(nested))
        git(path, "update-index", "--add", "--cacheinfo", f"160000,{lucide_commit},{lucide.LUCIDE_PATH}")
        git(path, "add", "LICENSE", "libs/assets/Icons/library.json")
        git(path, "commit", "-qm", "sdk")
        pins[sdk] = git(path, "rev-parse", "HEAD")
        git(root, "update-index", "--add", "--cacheinfo", f"160000,{pins[sdk]},{sdk}")
    git(root, "add", "README.md")
    git(root, "commit", "-qm", "root")
    return root, pins, lucide_commit


def rewrite(path, change):
    """Rewrite an archive's members through change(members: dict) -> dict."""
    with tarfile.open(path, "r:gz") as archive:
        members = {m.name: archive.extractfile(m).read() for m in archive.getmembers()}
    members = change(members)
    data = io.BytesIO()
    with gzip.GzipFile(fileobj=data, mode="wb", mtime=0) as compressed, \
            tarfile.open(fileobj=compressed, mode="w") as archive:
        for name, body in members.items():
            info = tarfile.TarInfo(name)
            info.size = len(body)
            archive.addfile(info, io.BytesIO(body))
    path.write_bytes(data.getvalue())


class LucideAsset(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.base = Path(self.temp.name)
        self.root, self.pins, self.lucide_commit = lucide_checkout(self.base)
        self.out = self.base / "out" / lucide.NAME

    def capture(self, sdk="freeink-sdk", out=None):
        return lucide.capture(self.root, sdk, out or self.out)

    def test_ships_only_pinned_icons_and_license_and_verifies_offline(self):
        self.capture()
        files = lucide.verify(self.out, "freeink-sdk", self.pins["freeink-sdk"])
        self.assertEqual(sorted(files), ["LICENSE", "icons/book.json", "icons/book.svg", "icons/sub/x.svg"])
        self.assertEqual(files["LICENSE"], LICENSE)
        with tarfile.open(self.out) as archive:
            provenance = json.load(archive.extractfile(lucide.PROVENANCE))
        self.assertEqual((provenance["sdk_commit"], provenance["lucide_commit"]),
                         (self.pins["freeink-sdk"], self.lucide_commit))
        # Deterministic: the same pin yields the same bytes; never overwrites an earlier file.
        again = self.base / "again" / lucide.NAME
        self.capture(out=again)
        self.assertEqual(again.read_bytes(), self.out.read_bytes())
        with self.assertRaises(FileExistsError):
            self.capture()

    def test_each_board_binds_to_its_own_sdk_gitlink(self):
        x4c = self.base / "x4c" / lucide.NAME
        self.capture("freeink-sdk-x4c", x4c)
        lucide.verify(x4c, "freeink-sdk-x4c", self.pins["freeink-sdk-x4c"])
        with self.assertRaisesRegex(ValueError, "not for freeink-sdk"):
            lucide.verify(x4c, "freeink-sdk", self.pins["freeink-sdk"])
        with self.assertRaisesRegex(ValueError, "not for"):
            lucide.verify(x4c, "freeink-sdk-x4c", "f" * 40)

    def test_checkout_drift_is_refused_at_capture(self):
        nested = self.root / "freeink-sdk" / lucide.LUCIDE_PATH
        (nested / "icons/book.svg").write_bytes(b"<svg>edited</svg>\n")
        with self.assertRaisesRegex(ValueError, "differs from the pinned gitlink"):
            self.capture()
        git(nested, "checkout", "-q", "--", ".")
        write(nested, {"icons/new.svg": b"<svg/>"})
        commit_all(nested, "drift")
        with self.assertRaisesRegex(ValueError, "differs from the pinned gitlink"):
            self.capture()
        self.assertFalse(self.out.exists())

    def test_tampered_extra_missing_or_relinked_files_are_refused(self):
        self.capture()
        pristine = self.out.read_bytes()

        def relink(members):
            provenance = json.loads(members[lucide.PROVENANCE])
            provenance["lucide_commit"] = "e" * 40
            return {**members, lucide.PROVENANCE: json.dumps(provenance).encode()}

        def forged_tree(members):
            provenance = json.loads(members[lucide.PROVENANCE])
            ident, (kind, body) = next(iter(provenance["git_objects"].items()))
            provenance["git_objects"][ident] = [kind, base64.b64encode(base64.b64decode(body) + b"x").decode()]
            return {**members, lucide.PROVENANCE: json.dumps(provenance).encode()}

        cases = {
            "edited icon": lambda m: {**m, "lucide/icons/book.svg": b"<svg>evil</svg>\n"},
            "edited license": lambda m: {**m, "lucide/LICENSE": b"other terms\n"},
            "extra file": lambda m: {**m, "lucide/icons/extra.svg": b"<svg/>"},
            "missing icon": lambda m: {k: v for k, v in m.items() if k != "lucide/icons/sub/x.svg"},
            "unpinned README": lambda m: {**m, "lucide/README.md": b"not shipped\n"},
            "other Lucide commit": relink,
            "forged Git object": forged_tree,
            "unsafe path": lambda m: {**m, "../x": b"x"},
        }
        for name, change in cases.items():
            self.out.write_bytes(pristine)
            rewrite(self.out, change)
            with self.subTest(name), self.assertRaises(ValueError):
                lucide.verify(self.out, "freeink-sdk", self.pins["freeink-sdk"])

    def test_real_pinned_sdks_when_checked_out(self):
        for sdk in ("freeink-sdk", "freeink-sdk-x4c"):
            if not (ROOT / sdk / lucide.LUCIDE_PATH / "LICENSE").is_file():
                self.skipTest(f"{sdk} Lucide submodule not checked out (git submodule update --init --recursive)")
            out = self.base / sdk / lucide.NAME
            lucide.capture(ROOT, sdk, out)
            pin = subprocess.check_output(["git", "rev-parse", f"HEAD:{sdk}"], cwd=ROOT, text=True).strip()
            files = lucide.verify(out, sdk, pin)
            self.assertTrue(files["LICENSE"].startswith(b"ISC License"))
            self.assertTrue(any(name.endswith(".svg") for name in files))


if __name__ == "__main__":
    unittest.main()
