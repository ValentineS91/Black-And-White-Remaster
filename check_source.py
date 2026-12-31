"""Check a source-only checkout without building or launching anything."""
import argparse
import ast
from hashlib import sha256
from pathlib import Path
import re
import stat


ROOT = Path(__file__).resolve().parent
DIRECTORIES = {"authoring", "configuration", "installer", "launcher", "licenses", "render-bridge",
               "renderer"}
ROOT_FILES = {".gitattributes", ".gitignore", "README.md", "RIGHTS.md", "check_source.py"}
TEXT = {".md", ".py", ".ps1", ".cs", ".cpp", ".h", ".inc", ".rc", ".def", ".manifest"}
NOTICES = {"configuration/dxwrapper-LICENSE.txt", "renderer/LICENSE", "renderer/LICENSE-MIT",
           "renderer/ThirdPartyLicenses.txt"}
PATCH = "renderer/remaster.patch"
GENERATED = re.compile(r"CanonicalInland(?:Block15PairPayloadV[12]|Block16DryDataV1|Block36DryDataV1|"
                       r"Block64AtlasV1|TerrainDataV1)\.h$", re.I)
PERSONAL = re.compile(r"(?i)\b[a-z]:[\\/]+(?:users|dev)[\\/]+|-----BEGIN [A-Z ]*PRIVATE KEY-----"
                      r"|https?://[^\s/]{1,128}@[^\s/]+/|(?:ghp_|github_pat_)[\w]{30,}")
ENCODED = re.compile(r"[A-Za-z0-9+/]{512,}|(?:0x[0-9A-Fa-f]{2},\s*){128,}")


def inventory(folder):
    for path in sorted(folder.iterdir()):
        if folder == ROOT and path.name == ".git":
            continue
        info = path.lstat()
        if stat.S_ISLNK(info.st_mode) or getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT:
            raise ValueError(f"Linked entry: {path.name}")
        if stat.S_ISDIR(info.st_mode):
            if folder == ROOT and path.name not in DIRECTORIES:
                raise ValueError(f"Unexpected top-level directory: {path.name}")
            yield from inventory(path)
        elif stat.S_ISREG(info.st_mode):
            yield path
        else:
            raise ValueError(f"Unexpected file type: {path.name}")


def check_file(path, retail):
    name = path.relative_to(ROOT).as_posix()
    if path.parent == ROOT:
        permitted = name in ROOT_FILES
    else:
        permitted = (path.suffix in TEXT or name in NOTICES or name == PATCH or
                     (name.startswith("licenses/") and path.suffix == ".txt") or
                     (name.startswith("configuration/") and path.suffix in {".ini", ".conf"}))
    if not permitted or GENERATED.fullmatch(path.name):
        raise ValueError(f"Unexpected source path: {name}")
    blob = path.read_bytes()
    if sha256(blob).hexdigest() in retail:
        raise ValueError(f"Exact reference file match: {name}")
    text = blob.decode("utf-8")
    # The reviewed xxHash source contains a fixed public test table.
    known_xxhash = (name == "render-bridge/src/render-bridge/asi-build-v1/xxhash.h" and
                    sha256(blob).hexdigest() == "fdbf70c5f5ccffed18a1cf82b635799ca5128743db8746076aa136a5aa4bc467")
    if not text or "\x00" in text or PERSONAL.search(text) or (ENCODED.search(text) and not known_xxhash):
        raise ValueError(f"Review content: {name}")
    if path.suffix == ".py":
        ast.parse(text, filename=name)
    if name == PATCH:
        edits = re.findall(r"^diff --git a/(\S+) b/(\S+)$", text, re.M)
        if not edits or "GIT binary patch" in text or "Binary files " in text:
            raise ValueError("Unexpected binary or empty patch")
        for old, new in edits:
            if (old != new or ".." in Path(new).parts or new.startswith("/") or
                    GENERATED.fullmatch(Path(new).name) or
                    not (new.startswith(("src/", "public/include/")) or new == "meson.build")):
                raise ValueError(f"Unexpected renderer patch target: {new}")
    if name == "configuration/render-bridge.ini":
        if re.findall(r"(?im)^save_root(?:_for)?=(.*)$", text) != ["", ""]:
            raise ValueError("Expected two empty local profile path settings")
    return len(blob)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--reference", type=Path, help="Optional external TSV with SHA-256 in column three")
    args = p.parse_args()
    retail = set()
    if args.reference:
        for line in args.reference.read_text(encoding="utf-8-sig").splitlines():
            if line.strip() and not line.startswith("#"):
                value = line.split("\t")[2].lower()
                if not re.fullmatch("[0-9a-f]{64}", value):
                    raise ValueError("Invalid reference digest")
                retail.add(value)
        if not retail:
            raise ValueError("No reference digests found")
    sizes = [check_file(path, retail) for path in inventory(ROOT)]
    print(f"PASS {len(sizes)} source files, {sum(sizes):,} bytes")
    if retail:
        print(f"No exact matches against {len(retail):,} distinct reference digests")


if __name__ == "__main__":
    main()
