# DXVK-Remix changes

[remaster.patch](remaster.patch) contains the modified renderer and shaders together. It covers 175 source files, including the native draw integration, terrain materials, asset streaming, sky, weather, lighting, transparency, compositing and frame-generation controls.

Use a clean checkout of NVIDIA's DXVK-Remix 1.5.2 code at commit `b81a7b566b1eeb9edb4dc2b3c9d3972e0f253ad4`. The patch is against that exact revision. It includes neither the full upstream tree nor upstream dependencies. The target is the remaster renderer revision `a5a850c84a6717d32490c0e48c5a5cb119bd450c`, with the generated headers listed below excluded.

## Check the patch

Run from this repository root in PowerShell with Git installed. Use a separate disposable checkout named `dxvk-remix` beside this repository. The example only checks applicability.

```powershell
$tree = (Resolve-Path ../dxvk-remix).Path
$patch = (Resolve-Path renderer/remaster.patch).Path
if ((git -C $tree rev-parse HEAD) -ne 'b81a7b566b1eeb9edb4dc2b3c9d3972e0f253ad4') { throw 'Wrong renderer revision' }
if (git -C $tree status --porcelain) { throw 'Use a clean checkout' }
git -C $tree apply --check $patch
if ($LASTEXITCODE) { throw 'Patch did not apply' }
```

To apply the changes to that checkout, use `git -C $tree apply $patch`. The exported patch was applied to clean base files and all 175 resulting source files were compared byte for byte against the corresponding target Git blobs with automatic line-ending conversion disabled.

## Inputs omitted from the patch

The following generated headers belong in `src/d3d9/` of the separate renderer checkout. They contain terrain data and must come from an appropriate external generation process. The repository does not provide that process or those inputs.

- `CanonicalInlandBlock15PairPayloadV1.h`
- `CanonicalInlandBlock15PairPayloadV2.h`
- `CanonicalInlandBlock16DryDataV1.h`
- `CanonicalInlandBlock36DryDataV1.h`
- `CanonicalInlandBlock64AtlasV1.h`
- `CanonicalInlandTerrainDataV1.h`

## Build context

The remaster uses Visual Studio C++ x64 tools, the Windows SDK, Git submodules, Meson 1.8.2, Ninja and the upstream Packman-managed dependencies. Follow the upstream setup for the pinned tree. Keep this build separate from the x86 bridge. Once the generated headers and dependencies are available, the release configuration uses Ninja, a release build and `-Denable_tracy=false`. Build the `d3d9` target twice after changing shaders. The renderer and the matching Remix particle system plug-in are a pair. Any changed output must be checked and certified together with the bridge, wrapper and settings.

Patch application is the verified boundary here. A complete renderer rebuild needs the excluded inputs. See [the third-party notices](ThirdPartyLicenses.txt).
