# Direct stereo capture on Windows

This experimental branch targets VRto3D **V5.1.0**. The headset driver exports the two views from one composed frame before display correction and the VRto3D menu. The controller and headset drivers ignore Python client connections when deciding which game profile to use. This applies to python.exe, pythonw.exe and their Python 3 and 3.x variants, including scripts outside this test.

## Build on the PC

Use Git, 64-bit Python 3.10+ with the Windows Python launcher, and Visual Studio 2026 with Desktop development with C++ and a Windows SDK. Close SteamVR and any other readers. Use the **x64 Developer Command Prompt**.

The helper selects v145 with MSBuild 18 (VS 2026) and v143 with MSBuild 17 (VS 2022). It also passes that choice to NV3DLib. VS 2026 needs no v143 installation. The dependency filename `VRto3DLib.v143.vcxproj` stays the same with either compiler.

For an existing checkout on `direct-stereo` with the Python environment set up, run only these commands.

```bat
git pull --ff-only origin direct-stereo
.venv\Scripts\python.exe tools\build_stereo.py
```

For a fresh checkout, run the following.

```bat
git clone --branch direct-stereo --single-branch https://github.com/isaacsemerson/VRto3D.git VRto3D-stereo
cd VRto3D-stereo
py -3 -m venv .venv
.venv\Scripts\python.exe -m pip install numpy Pillow
.venv\Scripts\python.exe tools\build_stereo.py
```

The helper first compiles a tiny software Direct3D 11 writer and checks repeated red-left, blue-right pairs with the Python reader. Use `--smoke-only` to stop there. The full build fetches external submodules and builds both drivers. It redirects the automatic Steam copy into `output\staged`. A manual solution build can overwrite a live installation if STEAM_PATH points to Steam.

## Install and revert

With SteamVR closed, back up these two files from a working V5.1.0 install outside the SteamVR directory. Copy the corresponding two DLLs from `output\drivers` into `SteamVR\drivers`, keeping the matching subfolders.

- `vrto3d\bin\win64\driver_vrto3d.dll`
- `vrto3d_ctrl\bin\win64\driver_vrto3d_ctrl.dll`

Leave profiles and other binaries alone. For rollback, close SteamVR and restore the two originals. Keep your backups through testing.

## Measure capture

Launch SteamVR and the game. Check normal movement first. Choose a view with something close against a distant background and close overlays. Mono output is fine. Run the reader, switch back to the game within five seconds and move the view during the test.

```bat
.venv\Scripts\python.exe tools\direct_stereo.py --seconds 60
```

Check the newest folder under `output\direct-stereo`. Inspect `first.png` and `last.png` for left/right parallax and changes. Inspect `summary.json` for arrivals per second, longest gap and stale pairs. The target is 30 pairs/s. Each eye is resized to a quarter of its input width and height. Accepted pairs are at most 100 ms old, measured from the driver's copy request until Python owns the bytes. That interval excludes game rendering. Pixel changes alone cannot prove unique frames. Watch for game stutter and check movement again after the reader exits.

Capture uses a named shared-memory mapping in the current Windows session. The reader can capture any active VR game. It sends no inputs or network traffic and opens no OpenVR connection. The reader alone therefore cannot test the Python OpenVR disconnect fix.

## Check the disconnect fix separately

Save the game first. With the patched drivers loaded and the reader closed, connect a Python background client briefly and then let it disconnect.

```bat
.venv\Scripts\python.exe -m pip install openvr==2.18.401
.venv\Scripts\python.exe -c "import openvr, time; openvr.init(openvr.VRApplication_Background); time.sleep(8); openvr.shutdown()"
```

Confirm the game still responds after Python exits. Look for `connect ignored: name='python.exe'` in the current Steam logs in `vrto3d.txt`. Python should never become the tracked game or trigger a renderer pause on exit. Repeat without restarting the game. The upstream V5.1.0 installer does not have this fix.
