# Player-owned installer components

These sources cover the ZIP writer, setup wizard with typed paths and an Explorer picker, ownership records and uninstaller. The player-owned flow validates a user's existing files separately from the mod payload. Source files and tests reference game paths and manifest formats so the checks remain meaningful.

## Tests

From the repository root, run the platform-independent archive fixtures with Python 3.11 or later.

```powershell
python -B installer/tests/test_nexus_archives.py
```

On Windows, the combined check also uses the .NET Framework 4.x compiler.

```powershell
python -B installer/check.py
```

The combined check builds Setup and its matching uninstaller in a temporary folder. It creates synthetic inputs and shortcut directories, then exercises installation, rollback guards, ownership and removal. The separate 7-Zip fixture reports a skip if it cannot find an installed copy. The production digests are deliberately unset, so this test executable cannot validate a real package.

## Packaging boundary

- [nexus_archives.py](nexus_archives.py) accepts a list of already reviewed payload paths. It writes individual ZIP files with a default limit of 19,900,000,000 bytes and an absolute limit of 20,000,000,000 bytes. It has no retail classification or content licensing logic.
- [Setup.cs](src/Setup.cs) contains the wizard and integrity checks. The public download is one ZIP: Setup and its two lists at the top, the remaster's files in a `Files` folder. A production builder inserts [PinnedLists.cs](src/PinnedLists.cs), which binds both lists by SHA-256. The payload manifest in turn holds the size and SHA-256 of every file in the folder.
- [InstallOwnership.cs](src/InstallOwnership.cs) and [Uninstaller.cs](src/Uninstaller.cs) check ownership before removing managed files and shortcuts.

An actual package needs a separate approved inventory of redistributable files, player-supplied input requirements, matching runtime and launcher certificates, and all applicable notices. The filtering pipeline, inventories, original files, byte deltas, personal upgrades and finished packages are outside this repository. Never pass a game installation or a complete staging directory to an archive writer.
