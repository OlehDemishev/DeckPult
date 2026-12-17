#!/usr/bin/env python3
"""Prints the crashed thread of every recent macOS crash report (CI: a crashed test process only says "signal")."""
import json
import pathlib
import sys
import time

REPORTS = pathlib.Path.home() / "Library/Logs/DiagnosticReports"
MAX_FRAMES = 60


def show(path: pathlib.Path) -> None:
    _, _, body = path.read_text(encoding="utf-8", errors="replace").partition("\n")
    report = json.loads(body)
    print(f"== {path.name}: {report.get('exception')} {report.get('termination')} {report.get('asi', '')}")
    images = report.get("usedImages", [])
    threads = report.get("threads", [])
    for i, thread in enumerate(threads):
        if not thread.get("triggered"):
            continue
        print(f"-- thread {i} {thread.get('name', '')} {thread.get('queue', '')}, {len(thread['frames'])} frames")
        for frame in thread["frames"][:MAX_FRAMES]:
            image = images[frame["imageIndex"]].get("name", "?") if frame.get("imageIndex", -1) >= 0 else "?"
            where = f" ({frame['sourceFile']}:{frame.get('sourceLine', '?')})" if "sourceFile" in frame else ""
            print(f"   {image}  {frame.get('symbol', hex(frame.get('imageOffset', 0)))}{where}")


def main() -> int:
    time.sleep(10)  # ReportCrash writes the report a little after the process died
    reports = sorted(REPORTS.glob("*.ips"), key=lambda p: p.stat().st_mtime)[-5:]
    if not reports:
        print(f"no crash reports in {REPORTS}")
    for path in reports:
        try:
            show(path)
        except (ValueError, KeyError, IndexError, OSError) as error:
            print(f"{path.name}: cannot read: {error}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
