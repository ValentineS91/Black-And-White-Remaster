"""Stream an already filtered player-owned payload to independent ZIP files.

The caller must remove retail files and produce required-game-files first.
The writer neither traverses the game folder nor infers redistribution rights.
"""
from contextlib import ExitStack
import hashlib
import os
from pathlib import Path
import re
import stat
import zipfile


DOWNLOAD = "BW-RTX-Remaster.zip"  # The one public file: Setup at the top, the remaster's files under FOLDER.
FOLDER = "Files/"
MAX_LIMIT = 20_000_000_000
DEFAULT_LIMIT = 19_900_000_000
_CHUNK = 2 * 1024 * 1024
_INVALID = re.compile(r'[\x00-\x1f<>:"\\|?*]')
_DEVICE = re.compile(r"(?:con|prn|aux|nul|conin\$|conout\$|(?:com|lpt)[0-9¹²³])", re.I)
_ARCHIVES = (".zip", ".7z", ".rar", ".tar", ".gz", ".bz2", ".xz", ".iso")


def _check_name(rel, source, files, directories):
    if not isinstance(rel, str) or len(rel.encode("utf-8")) > 65535 or _INVALID.search(rel):
        raise ValueError(f"Unsafe archive path: {rel!r}")
    components = rel.split("/")
    for component in components:
        if (not component or component.endswith((" ", ".")) or
                len(component.encode("utf-16-le")) > 510 or
                _DEVICE.fullmatch(component.partition(".")[0].rstrip(" "))):
            raise ValueError(f"Unsafe archive path: {rel!r}")
    for leaf in (components[-1].casefold(), source.name.casefold()):
        if leaf == "runblack.exe" or leaf.endswith(_ARCHIVES):
            raise ValueError(f"Whole game executable or nested archive: {rel}")
    key = rel.casefold()
    parents = {parent.as_posix().casefold() for parent in Path(rel).parents}
    if key in files or key in directories or not files.isdisjoint(parents):
        raise ValueError(f"Duplicate or conflicting archive path: {rel}")
    files.add(key)
    directories.update(parents)


def _direct(path):
    info = path.lstat()
    if stat.S_ISLNK(info.st_mode) or getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT:
        raise ValueError(f"Link or reparse point: {path}")
    return info


def _bound(size, name_bytes, wide):
    # Round above zlib's default-window deflateBound, including the final block.
    # Seekable output has no data descriptor. Account for both copies of the
    # name, local/central headers and all possible ZIP64 size/offset fields.
    compressed = size + (size + 99) // 100 + 16
    local = 30 + name_bytes + (20 if wide else 0)
    central = 46 + name_bytes + (28 if wide else 0)
    return compressed + local, central


def _write_entry(archive, rel, source, info):
    digest = hashlib.sha256()
    size = 0
    with source.open("rb") as stream:
        if not os.path.samestat(info, os.fstat(stream.fileno())):
            raise ValueError(f"Replaced source: {rel}")
        with archive.open(rel, "w", force_zip64=info.st_size * 1.05 > zipfile.ZIP64_LIMIT) as out:
            while block := stream.read(_CHUNK):
                size += len(block)
                if size > info.st_size:
                    raise ValueError(f"Growing source: {rel}")
                digest.update(block)
                out.write(block)
        if size != info.st_size or os.fstat(stream.fileno()).st_mtime_ns != info.st_mtime_ns:
            raise ValueError(f"Changed source: {rel}")
    return size, digest.hexdigest(), rel


def write_parts(files, dest, *, limit=DEFAULT_LIMIT, compresslevel=1):
    """Return (entries, parts), both lists of (bytes, SHA-256 hex, relative name)."""
    if type(limit) is not int or not 0 < limit <= MAX_LIMIT:
        raise ValueError(f"Invalid archive size limit: {limit!r}")
    if type(compresslevel) is not int or not 1 <= compresslevel <= 9:
        raise ValueError(f"Invalid DEFLATE compression level: {compresslevel!r}")
    dest = Path(dest)
    if not stat.S_ISDIR(_direct(dest).st_mode) or any(dest.iterdir()):
        raise ValueError("Expected an empty destination directory")

    pending = []
    names, directories = set(), set()
    wide = limit > zipfile.ZIP64_LIMIT
    for rel, source in files:
        source = Path(source)
        _check_name(rel, source, names, directories)
        info = _direct(source)
        if not stat.S_ISREG(info.st_mode):
            raise ValueError(f"Expected regular source file: {source}")
        local, central = _bound(info.st_size, len(rel.encode("utf-8")), wide)
        if local + central + 22 + (76 if wide else 0) > limit:
            raise ValueError(f"Single file exceeds archive limit with overhead: {rel}")
        pending.append((rel, source, info, local, central))
    if not pending:
        raise ValueError("Empty payload")

    entries, parts = [], []
    # Roll back only files created exclusively by this call on failure.
    with ExitStack() as cleanup:
        while len(entries) < len(pending):
            path = dest / f"BW-Remaster-Data-{len(parts) + 1:03d}.zip"
            with path.open("xb") as stream:
                cleanup.callback(path.unlink, missing_ok=True)
                with zipfile.ZipFile(stream, "w", zipfile.ZIP_DEFLATED,
                                     allowZip64=True, compresslevel=compresslevel) as archive:
                    directory = 0
                    while len(entries) < len(pending):
                        rel, source, info, local, central = pending[len(entries)]
                        # Reuse actual compressed bytes so compressible files
                        # leave room for more entries. Reserve the complete tail.
                        end = 22 + (76 if wide or len(archive.filelist) >= zipfile.ZIP_FILECOUNT_LIMIT else 0)
                        if stream.tell() + local + directory + central + end > limit:
                            break
                        entries.append(_write_entry(archive, rel, source, info))
                        directory += central
            size = path.stat().st_size
            if size > limit:
                raise ValueError(f"Finished archive exceeds size limit: {path.name}")
            with path.open("rb") as stream:
                digest = hashlib.file_digest(stream, "sha256").hexdigest()
            parts.append((size, digest, path.name))
        cleanup.pop_all()
    return entries, parts
