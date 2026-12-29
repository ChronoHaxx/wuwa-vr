"""Count stale pictures in a recording: moving frames that repeat the picture from two frames ago.

A panel image shown before its copy finished puts an older picture back on screen (A, B, A). With the
camera turning, that reads as jitter or ghosting on the stereo screen and in the mono theatre. A camera
that really turns back never gives an exact repeat, so repeats separate the two.

    python launcher/dev/wuwa_stale_frames.py <recording folder>      # per view, from motion.jsonl
    python launcher/dev/wuwa_stale_frames.py <video.mp4> --start 5 --seconds 20

Needs ffmpeg and numpy. Turn the camera with the right stick while recording: still pictures do not count.
"""
from __future__ import annotations

import argparse
import json
import subprocess
from pathlib import Path

import numpy as np

W, H = 250, 125
MOVING = 4.0    # mean grey-level change from the previous frame that counts as movement
REPEAT = 0.35   # a repeat differs from two frames ago by less than this share of that change


def frames(video: Path, start: float, seconds: float) -> np.ndarray:
    # The middle of the left eye: inside the panel on the screens, the world in full VR.
    crop = "crop=iw/2*0.49:ih*0.24:iw/2*0.29:ih*0.36"
    raw = subprocess.run(["ffmpeg", "-v", "error", "-ss", str(start), "-t", str(seconds), "-i", str(video),
                          "-vf", f"{crop},scale={W}:{H},format=gray", "-f", "rawvideo", "-"],
                         capture_output=True, check=True).stdout
    return np.frombuffer(raw, np.uint8).reshape(-1, H, W).astype(np.int16)


def count(pictures: np.ndarray) -> tuple[int, int]:
    moving = stale = 0
    for i in range(2, len(pictures)):
        step = np.abs(pictures[i] - pictures[i - 1]).mean()
        if step < MOVING:
            continue
        moving += 1
        stale += np.abs(pictures[i] - pictures[i - 2]).mean() < REPEAT * step
    return moving, stale


def views(folder: Path) -> list[tuple[str, float, float]]:
    """(view, start, seconds) from the motion log, a second trimmed from each end of a switch."""
    first = json.loads((folder / "frames.jsonl").open(encoding="utf-8").readline())
    zero = first["clock_ms"] - first["video_seconds"] * 1000
    out: list[list] = []
    for line in (folder / "motion.jsonl").open(encoding="utf-8"):
        if '"camera"' not in line:
            continue
        row = json.loads(line)
        at, view = (row["clock_ms"] - zero) / 1000, row["camera"].get("view") or "unknown"
        if not out or out[-1][0] != view:
            out.append([view, at, at])
        out[-1][2] = at
    return [(v, max(a, 0) + 1, b - max(a, 0) - 2) for v, a, b in out if b - max(a, 0) > 4]


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("recording", type=Path)
    p.add_argument("--start", type=float, default=0)
    p.add_argument("--seconds", type=float, default=30)
    a = p.parse_args()
    folder = a.recording.is_dir()
    video = a.recording / "clean-sbs.mp4" if folder else a.recording
    total: dict[str, list[int]] = {}
    for view, start, seconds in views(a.recording) if folder else [("video", a.start, a.seconds)]:
        moving, stale = count(frames(video, start, seconds))
        t = total.setdefault(view, [0, 0])
        t[0] += moving
        t[1] += stale
    for view, (moving, stale) in total.items():
        print(f"{view:14} {moving:5d} moving frames, {stale:4d} stale ({100 * stale / max(moving, 1):.1f}%)")


if __name__ == "__main__":
    main()
