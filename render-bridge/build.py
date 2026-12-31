"""Build the x86 neutral bridge with separately supplied terrain headers and temple map marks."""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
BRIDGE = HERE / "src/render-bridge"
TERRAIN = HERE / "src/terrain-primary-material-v1"
GENERATED = ("CanonicalInlandBlock15PairPayloadV2.h", "CanonicalInlandBlock16DryDataV1.h",
             "CanonicalInlandBlock64AtlasV1.h", "CanonicalInlandTerrainDataV1.h")
MAIN = ("asi-build-v1/RenderBridge.cpp", "asi-build-v1/CanonicalInlandBlock64D3D9V1.cpp")
HOST = ("terrain-boundary-experiment/TerrainBoundaryAdapter.cpp",
        "terrain-routing-experiment/TerrainOriginalRouter.cpp",
        "terrain-startup-experiment/ReadOnlyStartupPins.cpp",
        "terrain-live-metadata-v6/CellDispatch.cpp", "terrain-live-metadata-v6/CloneArena.cpp",
        "terrain-live-metadata-v6/EntryAdmission.cpp", "terrain-live-metadata-v6/LiveHost.cpp",
        "capture/CaptureHook.cpp", "capture/MovieHook.cpp")
LIBS = "dxguid psapi bcrypt user32 gdi32 d3d11 dxgi ole32 oleaut32 mfplat mfuuid wmcodecdspuuid winmm"


def compile_sources(headers, maps, out, syntax_only):
    # A generated header can include a sibling. Only the four data headers may
    # come from outside this tree, even when a larger include folder was supplied.
    with tempfile.TemporaryDirectory(prefix="bw-headers-") as directory:
        for name in GENERATED:
            shutil.copyfile(headers / name, Path(directory) / name)
        compile_units(Path(directory), maps, out, syntax_only)


def compile_units(headers, maps, out, syntax_only):
    includes = ["/I" + str(p) for p in (BRIDGE / "include", BRIDGE / "terrain-routing-experiment",
                                        TERRAIN / "generation", TERRAIN / "transport", headers)]
    common = ["/nologo", "/W4", "/WX", "/O2", "/Oy-", "/MT", "/std:c++17", "/Zs" if syntax_only else "/c"]
    main_flags = ["/EHsc", "/DBW_WORLD_ADAPTER", "/DBW_LABEL_TRACE", "/DWIN32_LEAN_AND_MEAN", "/DNOMINMAX"]
    objects = []
    for unit in (*MAIN, *HOST):
        flags = main_flags if unit in MAIN else ["/EHa", "/arch:IA32"]
        obj = Path(unit).stem + ".obj"
        objects.append(obj)
        subprocess.run(["cl.exe", *common, *flags, *includes, "/Fo" + obj, BRIDGE / unit], cwd=out, check=True)
    if syntax_only:
        print("PASS bridge syntax")
        return
    subprocess.run(["rc.exe", "/nologo", "/i", maps, "/fo", "TableMaps.res", BRIDGE / "TableMarks.rc"],
                   cwd=out, check=True)
    exports = BRIDGE / "terrain-live-metadata-v6/TerrainMetadata.def"
    subprocess.run(["link.exe", "/nologo", "/DLL", "/WX", "/DEF:" + str(exports), "/OUT:RenderBridge.asi",
                    "/MAP:RenderBridge.map", *objects, "TableMaps.res", *(lib + ".lib" for lib in LIBS.split())],
                   cwd=out, check=True)
    print(out / "RenderBridge.asi")


def external(folder):
    path = folder.resolve()
    if path == HERE.parent or HERE.parent in path.parents:
        raise SystemExit("Keep all inputs and output outside the source repository.")
    return path


def require(folder, names):
    for name in names:
        if not (folder / name).is_file():
            raise SystemExit(f"Missing external input {name}")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--headers", type=Path, required=True)
    p.add_argument("--maps", type=Path)
    p.add_argument("--output", type=Path)
    p.add_argument("--syntax-only", action="store_true")
    args = p.parse_args()
    headers = external(args.headers)
    require(headers, GENERATED)
    if os.environ.get("VSCMD_ARG_TGT_ARCH") != "x86" or not shutil.which("cl.exe"):
        raise SystemExit("Run from a Visual Studio x86 developer command prompt.")
    if args.syntax_only:
        if args.maps or args.output:
            p.error("Syntax checking uses only --headers")
        with tempfile.TemporaryDirectory(prefix="bw-syntax-") as folder:
            compile_sources(headers, None, Path(folder), True)
        return
    if not args.output or not args.maps:
        p.error("A full build needs --maps and --output")
    maps, out = external(args.maps), external(args.output)
    resources = (BRIDGE / "TableMarks.rc").read_text(encoding="utf-8")
    require(maps, re.findall(r'RCDATA\s+"([^"]+)"', resources))
    out.mkdir()
    compile_sources(headers, maps, out, False)


if __name__ == "__main__":
    main()
