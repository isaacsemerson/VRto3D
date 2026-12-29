# SPDX-License-Identifier: LGPL-3.0-or-later
"""Test the exporter and build both x64 drivers without installing them."""

import argparse
from pathlib import Path
import shutil
import subprocess
import sys
import time

import direct_stereo

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "output"


def smoke():
    import numpy as np

    OUT.mkdir(exist_ok=True)
    subprocess.run(["cl", "/nologo", "/std:c++17", "/EHsc",
                    str(ROOT / "tools" / "stereo_smoke.cpp"), "/Festereo_smoke.exe",
                    "d3d11.lib"], cwd=OUT, check=True)
    expected = np.zeros((2, 6, 3), dtype=np.uint8)
    expected[:, :3, 0] = 255
    expected[:, 3:, 2] = 255
    count = 0
    with direct_stereo.reader() as poll:
        with subprocess.Popen([str(OUT / "stereo_smoke.exe")]) as process:
            while process.poll() is None:
                result = poll()
                if result is None:
                    time.sleep(.002)
                    continue
                if not np.array_equal(direct_stereo.rgb(result[0]), expected):
                    raise SystemExit("Unexpected colors, size or eye order in the test pair")
                count += 1
            if process.returncode or count < 2:
                raise SystemExit(f"Stereo test failed (exit {process.returncode}, {count} pairs)")
    print(f"Stereo test passed with {count} red-left, blue-right pairs")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--smoke-only", action="store_true")
    args = parser.parse_args()
    if sys.platform != "win32" or not shutil.which("cl"):
        parser.error("Run from the VS 2022 x64 Native Tools Command Prompt on Windows")
    smoke()
    if args.smoke_only:
        return
    subprocess.run(["git", "submodule", "update", "--init", "--recursive", "--", "external"],
                   cwd=ROOT, check=True)
    # Both upstream post-build steps copy to STEAM_PATH. Stage outside output/drivers.
    subprocess.run(["msbuild", "vrto3d.sln", "/t:vrto3d;vrto3d_ctrl",
                    "/p:Configuration=Release", "/p:Platform=x64",
                    f"/p:STEAM_PATH={OUT / 'staged'}"], cwd=ROOT, check=True)
    for name in ("vrto3d", "vrto3d_ctrl"):
        dll = OUT / "drivers" / name / "bin" / "win64" / f"driver_{name}.dll"
        if not dll.is_file():
            raise SystemExit(f"Missing expected build output {dll}")
        print("Built", dll)
    print("SteamVR was left unchanged. See DIRECT_STEREO.md for installation.")


if __name__ == "__main__":
    main()
