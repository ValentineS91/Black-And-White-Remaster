# Black & White RTX

Black & White RTX brings ray-traced lighting, material replacement and modern display controls to Lionhead's 2001 game. This repository contains developer source for the Compact RC3 player-owned edition. It includes the Windows launcher, the rendering bridge, a DXVK-Remix patch, procedural art tools and installer components.

**Players need their own copy of the game and a separately distributed mod package.** This source tree cannot produce a playable installation by itself. It contains no game executable, retail data, art library, movie, save or release payload. If you're here to work on the code, the first checks run without the game.

## Start here

Use Python 3.11 or later from the repository root. These checks use the standard library.

```powershell
python -B check_source.py
python -B installer/tests/test_nexus_archives.py
```

On Windows, build the public launcher and run its synthetic save, startup and display checks with PowerShell 7 and the .NET Framework 4.x compiler. The output must be a new folder outside the checkout. A short path helps with nested test files.

```powershell
$out = Join-Path $env:TEMP ("bw-launcher-" + [guid]::NewGuid().ToString("N"))
pwsh -NoProfile -File launcher/build.ps1 -OutputDirectory $out
python -B installer/check.py
```

The launcher build writes a test executable, a generated day/night icon and disposable fixtures. The installer checks build temporary programs, exercise synthetic setup and removal, then discard their working folder. Neither command starts the game. The launcher and Setup binaries produced here are for development only.

## What's included

| Component | What you can work on | Separate inputs for a full build |
| --- | --- | --- |
| [Launcher](launcher/) | WinForms settings, display handling, profiles, backup and restore, local weather and advanced graphics | Compatible edition certificate, runtime, installed assets and matching binaries |
| [Bridge](render-bridge/) | x86 Direct3D 7 integration, terrain, distant trees, animated eyes, skies and lighting | Four generated terrain headers and five island maps |
| [Renderer](renderer/) | C++ and shader changes to NVIDIA's DXVK-Remix 1.5.2 base | Upstream source, submodules, toolchain, SDK dependencies and six generated headers |
| [Authoring](authoring/) | Mesh generation, crop density, animal coats, irises, temple colours, normal maps and texture encoding | Your own surfaces, geometry and art direction |
| [Configuration](configuration/) | Bridge settings, renderer defaults, wrapper configuration and five graphics presets | A compatible installed runtime and refreshed integrity records |
| [Installer](installer/) | Player-owned Setup and removal logic, Explorer path selection, independent ZIP volumes and ownership checks | Approved mod files, retail classifications, manifest digests and notices |

The launcher uses a separate settings directory for the remaster. Campaign saves and player selection still belong to the Windows account. A second in-game profile shares those locations.

The optional local-weather service sends place lookups and forecast requests to Open-Meteo. Automatic location detection can contact ipwho.is and GeoJS to infer the approximate location of the public IP address. The offline tests use synthetic inputs.

## Which version is this?

The source follows Compact RC3's neutral wrapper, High graphics preset, standard terrain default and enabled distant trees. The five preset layers are Lite RT, Performance, Balanced, High and Ultra. The launcher combines those layers with user choices, so one file alone does not describe every live setting. Machine-specific save paths are blank. Configuration comments were trimmed, which changes file hashes. Keep these files separate from installed and certified packages.

This is a curated source snapshot. Generated terrain data, hand-authored assets, original media, packaging inventories, local build history, screenshots and personal editions are excluded. The public source uses digest comparisons for fixed executable signatures. See [the bridge notes](render-bridge/README.md) for details. The renderer patch follows the upstream revision linked in [its build notes](renderer/README.md). Selected art routines have small portable interfaces in place of workstation-specific scripts.

## Before sharing changes

Keep local inputs, test data and outputs outside this repository. Run `python -B check_source.py` from a clean checkout and inspect the staged diff. This checks file types and common accidental inclusions. It cannot establish ownership or detect every embedded asset. When you have a separate retail reference inventory, use `--reference` with a tab-separated file containing a SHA-256 digest in column three to check exact file matches.

Read [rights and acknowledgements](RIGHTS.md) before reusing or distributing work.
