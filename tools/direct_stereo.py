# SPDX-License-Identifier: LGPL-3.0-or-later
"""Read stereo pairs from the local Windows VRto3D fork without starting OpenVR."""

import argparse
from contextlib import contextmanager
import ctypes as c
from datetime import datetime
import json
import mmap
from pathlib import Path
import secrets
import struct
import sys
import time

LOCK = r"Local\AlyxStereoLock1"
PAIR = r"Local\AlyxStereoPair1"
HEADER = struct.Struct("<QQQIIII")  # session, sequence, QPC, packed width, height, DXGI, HRESULT
CAPACITY = 2048 * 1024 * 4
OUTPUT = Path(__file__).resolve().parents[1] / "output" / "direct-stereo"


def snapshot(buffer, session, previous):
    """Called under the mutex. Own a tight copy before releasing the writer."""
    token, sequence, ticks, width, height, fmt, error = HEADER.unpack_from(buffer)
    if session != token:
        raise RuntimeError("Stereo reader session changed")
    if error:
        raise RuntimeError(f"VRto3D stereo export failed (HRESULT 0x{error:08X})")
    if sequence <= previous:
        return None
    size = width * height * 4
    if (not ticks or not size or width % 2 or fmt not in (28, 87, 88)
            or size > CAPACITY or HEADER.size + size > len(buffer)):
        raise ValueError("Invalid stereo frame header")
    return sequence, ticks, width, height, fmt, buffer[HEADER.size:HEADER.size + size]


def rgb(frame):
    import numpy as np

    _, _, width, height, fmt, pixels = frame
    rgba = np.frombuffer(pixels, np.uint8).reshape(height, width, 4)
    return rgba[:, :, :3] if fmt == 28 else rgba[:, :, 2::-1]


@contextmanager
def reader():
    """Yield a nonblocking poll function returning (frame, age in seconds) or None."""
    if sys.platform != "win32":
        raise RuntimeError("Run the reader on the Windows PC with the patched driver")
    win = c.WinDLL("kernel32", use_last_error=True)
    win.CreateMutexW.argtypes = [c.c_void_p, c.c_int, c.c_wchar_p]
    win.CreateMutexW.restype = c.c_void_p
    win.WaitForSingleObject.argtypes = [c.c_void_p, c.c_uint32]
    win.WaitForSingleObject.restype = c.c_uint32
    win.CloseHandle.argtypes = win.ReleaseMutex.argtypes = [c.c_void_p]
    freq, now = c.c_longlong(), c.c_longlong()
    if not win.QueryPerformanceFrequency(c.byref(freq)):
        raise c.WinError(c.get_last_error())
    session = secrets.randbits(64) or 1
    c.set_last_error(0)
    mutex = win.CreateMutexW(None, True, LOCK)
    error = c.get_last_error()
    if not mutex:
        raise c.WinError(error)
    try:
        if error == 183:  # ERROR_ALREADY_EXISTS
            raise RuntimeError("Another stereo reader is active")
        with mmap.mmap(-1, HEADER.size + CAPACITY, tagname=PAIR) as buffer:
            try:
                HEADER.pack_into(buffer, 0, session, 0, 0, 0, 0, 0, 0)
            finally:
                win.ReleaseMutex(mutex)
            previous = 0

            def poll():
                nonlocal previous
                status = win.WaitForSingleObject(mutex, 0)
                if status == 258:  # WAIT_TIMEOUT
                    return None
                if status == 128:  # WAIT_ABANDONED
                    win.ReleaseMutex(mutex)
                    raise RuntimeError("Stereo writer stopped during a frame")
                if status:
                    raise c.WinError(c.get_last_error())
                try:
                    frame = snapshot(buffer, session, previous)
                finally:
                    win.ReleaseMutex(mutex)
                if frame is None:
                    return None
                previous = frame[0]
                win.QueryPerformanceCounter(c.byref(now))
                return frame, (now.value - frame[1]) / freq.value

            yield poll
    finally:
        win.CloseHandle(mutex)


def p95_ms(values):
    return round(1000 * sorted(values)[-1 - len(values) // 20], 3) if values else None


def timing(arrivals, seconds):
    counts = [0] * seconds
    for offset in arrivals:
        counts[int(offset)] += 1
    gaps = [end - start for start, end in zip([0, *arrivals], [*arrivals, seconds])]
    return {
        "per_second": round(len(arrivals) / seconds, 2),
        "counts": counts,
        "longest_gap_including_edges_ms": round(max(gaps) * 1000, 2),
    }


def measure(poll, seconds, clock=time):
    import numpy as np

    start = clock.perf_counter()
    arrivals, ages, previews = [], [], {}
    stale = changed = different = skipped = 0
    previous, last_id = None, 0
    while clock.perf_counter() - start < seconds:
        result = poll()
        if result is None:
            clock.sleep(.001)
            continue
        elapsed = clock.perf_counter() - start
        if elapsed >= seconds:
            break
        frame, age = result
        skipped += frame[0] - last_id - 1
        last_id = frame[0]
        if not 0 <= age <= .100:
            stale += 1
            continue
        image = rgb(frame)
        half = image.shape[1] // 2
        eyes = image[:, :half], image[:, half:]
        different += int(not np.array_equal(*eyes))
        if previous is not None:
            changed += int(all(not np.array_equal(a, b) for a, b in zip(eyes, previous)))
        previous = eyes
        arrivals.append(elapsed)
        ages.append(age)
        previews.setdefault("first", image)
        previews["last"] = image
    return {
        "seconds": seconds, "pairs_read": len(arrivals), "stale": stale,
        "overwritten": skipped, "arrival_timing": timing(arrivals, seconds),
        "capture_to_reader_p95_ms": p95_ms(ages),
        "different_left_right": different, "both_changed": changed,
        "transitions": max(0, len(arrivals) - 1),
        "last_eye_size": list(previous[0].shape[1::-1]) if previous else None,
    }, previews


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--seconds", type=int, default=60)
    args = parser.parse_args()
    if args.seconds < 1:
        parser.error("--seconds must be positive")
    from PIL import Image
    folder = OUTPUT / datetime.now().strftime("%Y%m%d-%H%M%S-%f")
    folder.mkdir(parents=True)
    print("Switch to the game. Recording starts in five seconds. No poses will be sent.")
    time.sleep(5)
    with reader() as poll:
        report, previews = measure(poll, args.seconds)
    for name, image in previews.items():
        Image.fromarray(image).save(folder / f"{name}.png")
    summary = json.dumps(report, indent=2)
    (folder / "summary.json").write_text(summary + "\n", encoding="utf-8")
    print(summary, folder, sep="\n")
    if not report["pairs_read"]:
        raise SystemExit("No fresh pairs. Check the driver build, active scene and stale count.")


if __name__ == "__main__":
    main()
