"""Run the bridge fixtures from a Visual Studio x86 developer command prompt."""
from pathlib import Path
import shutil
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
CHECKS = ("creature_blend", "skinned_blend_table", "skinned_check", "distant_trees", "distant_forests",
          "iris_pair", "signature")


def main():
    compiler = shutil.which("cl.exe")
    if not compiler:
        raise SystemExit("Run this from a Visual Studio x86 developer command prompt.")
    with tempfile.TemporaryDirectory(prefix="bw-bridge-") as temp:
        for check in CHECKS:
            source = HERE / f"tools/tests/test_{check}.cpp"
            exe = Path(temp) / f"{check}.exe"
            subprocess.run([compiler, "/nologo", "/O2", "/Oy-", "/W4", "/WX", "/MT", "/std:c++17",
                            "/EHsc", "/DWIN32_LEAN_AND_MEAN", "/DNOMINMAX", "/Fe:" + str(exe), source, "dxguid.lib"],
                           cwd=temp, check=True)
            subprocess.run([exe], cwd=temp, check=True, timeout=60)
            print(f"PASS {check}", flush=True)


if __name__ == "__main__":
    main()
