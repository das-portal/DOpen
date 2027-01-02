#!/usr/bin/env python3
"""Repeat Dot's two exact-package X11 gestures on the installed elementary app.

The source-matched dev8_drag harness supplies exhaustive geometry/scroll and
filter coverage. This independent test drives /usr/bin/dopen itself with the
same default geometry and fixture as the reported dev7 failures.
"""
import os
from pathlib import Path
import subprocess
import tempfile
import time

def x(*args):
    return subprocess.check_output(["xdotool", *map(str, args)], text=True).strip()

def wait(predicate, seconds=8):
    stop = time.monotonic() + seconds
    while time.monotonic() < stop:
        result = predicate()
        if result:
            return result
        time.sleep(.12)
    return None

def run_case(root, name, move, onto_drawer):
    case = root / name
    source, dest = case / "Source", case / "Dest"
    (source / "Sub" / "Nested").mkdir(parents=True)
    (dest / "Target").mkdir(parents=True)
    for filename in ("alpha", "beta", "delta", "gamma"):
        (source / (filename + ".txt")).write_bytes((filename + " fixture\n").encode())
    (dest / "dest.txt").write_bytes(b"dest")
    config = case / "config" / "dopen"
    config.mkdir(parents=True)
    (config / "drives.ini").write_text(
        f"[General]\nCount=2\n[Drive 0]\nName=Left\nPath={source}\nKind=Drive\n"
        f"[Drive 1]\nName=Right\nPath={dest}\nKind=Drive\n"
    )
    env = dict(os.environ, HOME=str(case), XDG_CONFIG_HOME=str(case / "config"),
               XDG_CACHE_HOME=str(case / "cache"), XDG_DATA_HOME=str(case / "data"),
               GDK_BACKEND="x11", GTK_A11Y="none", GSK_RENDERER="cairo",
               GSETTINGS_BACKEND="memory", GTK_THEME="Adwaita", GDK_SCALE="1")
    log_path = case / "app.log"
    with log_path.open("wb") as log:
        app = subprocess.Popen(["/usr/bin/dopen"], env=env, stdout=log, stderr=log)
        try:
            def find_window():
                if app.poll() is not None:
                    raise RuntimeError("DOpen exited")
                result = subprocess.run(["xdotool", "search", "--onlyvisible", "--name", "^Directory Open 2.0$"],
                                        capture_output=True, text=True)
                return result.stdout.splitlines()[0] if result.returncode == 0 and result.stdout.strip() else None
            window = wait(find_window)
            assert window, "DOpen window did not appear"
            x("windowfocus", window)
            time.sleep(.8)
            # Default window 1280x790, GNOME Adwaita, first drawer row then alpha.
            # These are Dot's published dev7 reproduction positions relative to
            # the DOpen client window, not hard-coded screen positions.
            x1, y1 = 250, 169
            x2, y2 = (850, 137) if onto_drawer else (1000, 290)
            x("mousemove", "--window", window, x1, y1, "click", 1)
            time.sleep(.6)
            modifiers = ["Control_L"] + (["Shift_L"] if move else [])
            x("keydown", *modifiers)
            try:
                x("mousemove", "--window", window, x1, y1, "mousedown", 1, "sleep", ".20")
                for i in range(1, 11):
                    x("mousemove", "--window", window, round(x1+(x2-x1)*i/10),
                      round(y1+(y2-y1)*i/10), "sleep", ".035")
                x("mouseup", 1)
            finally:
                x("keyup", *reversed(modifiers))
            expected = dest / ("Target/alpha.txt" if onto_drawer else "alpha.txt")
            original = source / "alpha.txt"
            assert wait(lambda: expected.is_file() and (not move or not original.exists())), (
                f"{name}: no expected transfer; actual dest={list(dest.rglob('*'))}; "
                f"source={list(source.iterdir())}; log={log_path.read_text(errors='replace')}"
            )
            assert expected.read_bytes() == b"alpha fixture\n"
            if onto_drawer:
                assert not (dest / "alpha.txt").exists(), "Wrong parent destination"
            if not move:
                assert original.read_bytes() == b"alpha fixture\n"
            else:
                assert not original.exists()
            print(f"PASS installed elementary /usr/bin/dopen: {name}", flush=True)
        finally:
            app.terminate()
            try:
                app.wait(timeout=3)
            except subprocess.TimeoutExpired:
                app.kill()
                app.wait()
            time.sleep(.3)

with tempfile.TemporaryDirectory(prefix="dopen-installed-drag-") as directory:
    root = Path(directory)
    run_case(root, "Ctrl Copy to drawer", False, True)
    run_case(root, "Ctrl+Shift Move to blank", True, False)
    run_case(root, "Ctrl+Shift Move to drawer", True, True)
