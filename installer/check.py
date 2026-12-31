"""Compile the player-owned installer and run its self-tests on synthetic inputs."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


HERE = Path(__file__).resolve().parent
SOURCE = HERE / "src"


def compile_test(folder):
    csc = Path(os.environ["SystemRoot"]) / "Microsoft.NET/Framework/v4.0.30319/csc.exe"
    common = [csc, "/nologo", "/codepage:65001", "/target:winexe", "/platform:anycpu",
              "/optimize+", "/warn:4", "/warnaserror+", "/win32manifest:" + str(SOURCE / "setup.manifest"),
              "/reference:System.dll", "/reference:System.Core.dll", "/reference:System.Windows.Forms.dll"]
    ownership = SOURCE / "InstallOwnership.cs"
    uninstall = folder / "Uninstall Black & White Enhanced.exe"
    subprocess.run([*common, "/out:" + str(uninstall), ownership, SOURCE / "Uninstaller.cs"], cwd=folder, check=True)
    # Keep invalid production manifest digests so a fixture executable cannot install real packages.
    pins = (SOURCE / "PinnedLists.cs").read_text(encoding="utf-8")
    template = (SOURCE / "Setup.cs").read_text(encoding="utf-8")
    if template.count("/* PINNED_LISTS */") != 1:
        raise ValueError("Unexpected installer template")
    setup = folder / "Setup.cs"
    setup.write_text(template.replace("/* PINNED_LISTS */", pins), encoding="utf-8")
    exe = folder / "Setup.exe"
    subprocess.run([*common, "/reference:System.Drawing.dll", "/reference:System.IO.Compression.dll",
                    "/reference:System.IO.Compression.FileSystem.dll", "/out:" + str(exe), ownership, setup],
                   cwd=folder, check=True)
    return exe


def main():
    subprocess.run([sys.executable, "-B", HERE / "tests/test_nexus_archives.py"], check=True)
    if os.name != "nt":
        raise SystemExit("The Setup fixtures require Windows and .NET Framework.")
    with tempfile.TemporaryDirectory(prefix="bw-installer-") as temp:
        root = Path(temp)
        exe = compile_test(root)
        target = root / "fixture"
        p = subprocess.run([exe, "--self-test", target], cwd=root, timeout=180)
        report = (target / "setup-self-test.txt").read_text(encoding="utf-8-sig").splitlines()
        passed = sum(line.startswith("PASS") for line in report)
        for line in report:
            if line.startswith("SKIP"):
                print(line)
        if p.returncode or not passed or any(line.startswith("FAIL") for line in report):
            raise SystemExit("\n".join(report))
        print(f"PASS {passed} Setup checks")


if __name__ == "__main__":
    main()
