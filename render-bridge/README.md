# RenderBridge

The bridge is an x86 ASI plug-in for the matching 32-bit game and neutral wrapper. It translates Direct3D 7 draws, coordinates terrain and object replacement and supplies scene information to the renderer. The renderer runs in a separate 64-bit process.

## Offline tests

Use an x86 Visual Studio developer command prompt with the C++17 tools and Windows SDK. The reference toolchain uses the 10.0.26100.0 SDK. From the repository root, run

```powershell
python -B render-bridge/check.py
```

The fixtures cover distant tree ownership and removal, camera sweeps in both directions, creature blend arithmetic, invalid skin tables, eye ownership across pose changes and the executable signature helper. All inputs are synthetic. The tests use a temporary folder.

## Build with external inputs

Four generated headers are deliberately absent from the checkout.

- `CanonicalInlandBlock15PairPayloadV2.h`
- `CanonicalInlandBlock16DryDataV1.h`
- `CanonicalInlandBlock64AtlasV1.h`
- `CanonicalInlandTerrainDataV1.h`

Full linking also needs the five island DDS maps referenced by [TableMaps.rc](src/render-bridge/TableMaps.rc). Keep all inputs in separate folders outside this checkout. Only use trusted headers because the compiler treats them as code. The repository contains no generator for the omitted data.

With locally supplied inputs, the following commands check syntax and then build into a new external directory. Run the second command only when the corresponding five maps are available.

```powershell
python -B render-bridge/build.py --headers ../terrain-inputs --syntax-only
python -B render-bridge/build.py --headers ../terrain-inputs --maps ../table-maps --output ../bridge-output
```

The build selects the neutral wrapper checks. The script temporarily isolates the four generated headers so a neighbouring checkout cannot override this source tree. A full build embeds the supplied maps and data in the output. Keep that output out of Git. The helper does not install the ASI, alter preferences or launch any application under test.

## Differences from production

The public source has only the neutral wrapper branch. To avoid shipping executable fragments, the fixed comparisons used by landscape diagnostics, skinning, weather and camera checks use [SHA-256 fingerprints](src/render-bridge/include/SignatureCheck.h). The snow toggle computes its relative call operand from the expected addresses. Version-specific identifiers, memory layouts and compatibility checks remain in the source. The resulting hook requires independent qualification before use. Existing release certificates cannot be reused for it.

The portable bridge sources have been syntax-checked against the matching external headers. The standalone tests do not qualify a linked plug-in, game saves, rendering correctness or hardware performance.
