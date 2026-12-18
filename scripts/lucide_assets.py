"""Pinned Lucide icons + LICENSE for a release, bound to the SDK gitlink by Git object hashes.

`git archive` of an SDK omits its nested `libs/assets/Icons/lucide` submodule, so the generated icon
headers' source and ISC/MIT notice are shipped as a separate `lucide-icons.tar.gz` next to each
binary. capture() runs in a build job with submodules checked out and copies the files from the
pinned Git objects (never the working tree). verify() runs offline anywhere: it rehashes the SDK
commit, the trees down to the Lucide gitlink, the Lucide commit/trees and every file, so the bytes
are proven to be exactly what the tracked SDK revision pins. Never builds, signs or fetches.
"""

import base64
import gzip
import hashlib
import io
import json
import subprocess
import tarfile
from pathlib import PurePosixPath

LUCIDE_PATH = "libs/assets/Icons/lucide"
MEMBERS = ("LICENSE", "icons")
PROVENANCE = "LUCIDE-PROVENANCE.json"
NAME = "lucide-icons.tar.gz"
PREFIX = "lucide"


def object_id(kind, body):
    return hashlib.sha1(f"{kind} {len(body)}\0".encode() + body).hexdigest()


def parse_tree(body):
    entries, i = {}, 0
    while i < len(body):
        space, nul = body.index(b" ", i), body.index(b"\0", i)
        mode, name = body[i:space].decode(), body[space + 1:nul].decode()
        if name in entries or "/" in name or name in ("", ".", ".."):
            raise ValueError("invalid Git tree entry")
        entries[name] = (mode, body[nul + 1:nul + 21].hex())
        i = nul + 21
    return entries


def commit_tree(body):
    first = body.split(b"\n", 1)[0].decode()
    if not first.startswith("tree ") or len(first) != 45:
        raise ValueError("invalid Git commit object")
    return first[5:]


def git(cwd, *args, text=True):
    return subprocess.check_output(["git", *args], cwd=cwd, text=text)


class ObjectReader:
    """One `git cat-file --batch` per repository; every object is rehashed against its id."""

    def __init__(self, cwd):
        self.process = subprocess.Popen(["git", "cat-file", "--batch"], cwd=cwd,
                                        stdin=subprocess.PIPE, stdout=subprocess.PIPE)

    def read(self, kind, ident):
        self.process.stdin.write(ident.encode() + b"\n")
        self.process.stdin.flush()
        header = self.process.stdout.readline().split()
        if len(header) != 3 or header[0].decode() != ident or header[1].decode() != kind:
            raise ValueError(f"Git {kind} {ident} is missing")
        body = self.process.stdout.read(int(header[2]))
        self.process.stdout.read(1)
        if object_id(kind, body) != ident:
            raise ValueError(f"Git {kind} {ident} does not hash to its id")
        return body

    def close(self):
        self.process.stdin.close()
        self.process.stdout.close()
        self.process.wait()


def capture(root, sdk_path, out):
    """Write lucide-icons.tar.gz for root's committed `sdk_path` gitlink. Exclusive, no partial file."""
    sdk = root / sdk_path
    sdk_commit = git(root, "rev-parse", f"HEAD:{sdk_path}").strip()
    lucide_dir = sdk / LUCIDE_PATH
    if git(sdk, "rev-parse", "HEAD").strip() != sdk_commit:
        raise ValueError(f"{sdk_path} checkout differs from the committed gitlink")
    lucide_commit = git(sdk, "rev-parse", f"HEAD:{LUCIDE_PATH}").strip()
    if (git(lucide_dir, "rev-parse", "HEAD").strip() != lucide_commit
            or git(lucide_dir, "status", "--porcelain", "--untracked-files=no")):
        raise ValueError(f"{sdk_path}/{LUCIDE_PATH} checkout differs from the pinned gitlink")
    objects = {}
    readers = {}

    def read(cwd, kind, ident):
        if cwd not in readers:
            readers[cwd] = ObjectReader(cwd)
        body = readers[cwd].read(kind, ident)
        if kind != "blob":
            objects[ident] = [kind, base64.b64encode(body).decode()]
        return body

    try:
        # SDK commit -> trees along LUCIDE_PATH (only the chain; no other SDK content).
        tree = commit_tree(read(sdk, "commit", sdk_commit))
        for part in LUCIDE_PATH.split("/")[:-1]:
            tree = parse_tree(read(sdk, "tree", tree))[part][1]
        read(sdk, "tree", tree)
        files = {}

        def walk(tree_id, prefix):
            for name, (mode, ident) in sorted(parse_tree(read(lucide_dir, "tree", tree_id)).items()):
                if mode == "40000":
                    walk(ident, f"{prefix}{name}/")
                elif mode in ("100644", "100755"):
                    files[f"{prefix}{name}"] = read(lucide_dir, "blob", ident)
                else:
                    raise ValueError(f"unsupported Lucide entry {prefix}{name} ({mode})")

        root_tree = parse_tree(read(lucide_dir, "tree", commit_tree(read(lucide_dir, "commit", lucide_commit))))
        for member in MEMBERS:
            mode, ident = root_tree[member]
            if mode == "40000":
                walk(ident, f"{member}/")
            else:
                files[member] = read(lucide_dir, "blob", ident)
    finally:
        for reader in readers.values():
            reader.close()
    provenance = {"schema": 1, "sdk_path": sdk_path, "sdk_commit": sdk_commit, "lucide_path": LUCIDE_PATH,
                  "lucide_commit": lucide_commit, "members": list(MEMBERS), "git_objects": objects}
    data = io.BytesIO()
    with gzip.GzipFile(fileobj=data, mode="wb", filename="", mtime=0) as compressed:
        with tarfile.open(fileobj=compressed, mode="w", format=tarfile.USTAR_FORMAT) as archive:
            raw = (json.dumps(provenance, sort_keys=True) + "\n").encode()
            for name, body in [(PROVENANCE, raw), *((f"{PREFIX}/{n}", b) for n, b in sorted(files.items()))]:
                info = tarfile.TarInfo(name)
                info.size, info.mode, info.mtime = len(body), 0o644, 0
                archive.addfile(info, io.BytesIO(body))
    out.parent.mkdir(parents=True, exist_ok=True)
    with out.open("xb") as output:
        output.write(data.getvalue())
    verify(out, sdk_path, sdk_commit)
    return out


def verify(path, sdk_path, sdk_commit):
    """Check an archive against the SDK commit this release pins. Returns {"LICENSE": bytes, ...}."""
    with tarfile.open(path, "r:gz") as archive:
        members = {}
        for member in archive.getmembers():
            name = PurePosixPath(member.name)
            if (not member.isfile() or name.is_absolute() or ".." in name.parts
                    or member.name in members or member.size > 4 * 1024 * 1024):
                raise ValueError(f"invalid Lucide archive member: {member.name}")
            members[member.name] = archive.extractfile(member).read()
    provenance = json.loads(members.pop(PROVENANCE))
    if (provenance.get("schema"), provenance.get("sdk_path"), provenance.get("sdk_commit"),
            provenance.get("lucide_path"), provenance.get("members")) != (
            1, sdk_path, sdk_commit, LUCIDE_PATH, list(MEMBERS)):
        raise ValueError(f"Lucide archive is not for {sdk_path} at {sdk_commit}")
    objects = {}
    for ident, (kind, encoded) in provenance["git_objects"].items():
        body = base64.b64decode(encoded, validate=True)
        if kind not in ("commit", "tree") or object_id(kind, body) != ident:
            raise ValueError("Lucide provenance Git object does not hash to its id")
        objects[ident] = (kind, body)

    def get(kind, ident):
        if objects.get(ident, (None,))[0] != kind:
            raise ValueError(f"Lucide provenance lacks Git {kind} {ident}")
        return objects[ident][1]

    tree = commit_tree(get("commit", sdk_commit))
    parts = LUCIDE_PATH.split("/")
    for part in parts[:-1]:
        mode, tree = parse_tree(get("tree", tree)).get(part, (None, None))
        if mode != "40000":
            raise ValueError(f"{sdk_path} commit has no {LUCIDE_PATH}")
    if parse_tree(get("tree", tree)).get(parts[-1]) != ("160000", provenance["lucide_commit"]):
        raise ValueError(f"Lucide gitlink differs from the one pinned by {sdk_path} {sdk_commit}")
    expected = {}

    def walk(tree_id, prefix):
        for name, (mode, ident) in parse_tree(get("tree", tree_id)).items():
            if mode == "40000":
                walk(ident, f"{prefix}{name}/")
            else:
                expected[f"{prefix}{name}"] = ident

    root_tree = parse_tree(get("tree", commit_tree(get("commit", provenance["lucide_commit"]))))
    for member in MEMBERS:
        mode, ident = root_tree[member]
        if mode == "40000":
            walk(ident, f"{member}/")
        else:
            expected[member] = ident
    files = {name[len(PREFIX) + 1:]: body for name, body in members.items() if name.startswith(PREFIX + "/")}
    if files.keys() != expected.keys() or len(files) != len(members):
        raise ValueError("Lucide archive members differ from the pinned revision")
    for name, body in files.items():
        if object_id("blob", body) != expected[name]:
            raise ValueError(f"Lucide file differs from the pinned revision: {name}")
    return files
