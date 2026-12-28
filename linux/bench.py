#!/usr/bin/env python3
"""Measures launch time, memory and CPU of target/release/gifview.

usage: bench.py launch FILE... | play SECONDS FILE...
Windows appear on screen in the current Wayland session.
"""
import os, re, statistics, subprocess, sys, time

APP = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../target/release/gifview")


def start(path, **env):
    env = dict(os.environ, GIFVIEW_TRACE="1", GIFVIEW_START_NS=str(time.monotonic_ns()), **env)
    return subprocess.Popen([APP, path], env=env, stderr=subprocess.PIPE, text=True)


def launch(paths, rounds=20):
    events = ("first frame committed", "first frame presented")
    times = {(p, e): [] for p in paths for e in events}
    # Interleaved, so that load changes affect every file; round 0 warms up.
    for i in range(rounds + 1):
        for path in paths:
            err = start(path, GIFVIEW_EXIT="1").communicate(timeout=5)[1]
            for event in events if i else ():
                times[path, event].append(float(re.search(rf"([\d.]+) {event}", err)[1]))
    for (path, event), t in times.items():
        t.sort()
        p95 = t[round(0.95 * (len(t) - 1))]
        print(f"{event}: median {statistics.median(t):5.1f} ms, p95 {p95:5.1f}, min {t[0]:5.1f}  {os.path.basename(path)}")


def usage(pid):
    """Returns (CPU seconds, proportional memory in MB) of a process."""
    with open(f"/proc/{pid}/stat") as f:
        fields = f.read().rsplit(") ", 1)[1].split()
    with open(f"/proc/{pid}/smaps_rollup") as f:
        memory = int(re.search(r"^Pss:\s+(\d+)", f.read(), re.M)[1]) / 1e3
    return (int(fields[11]) + int(fields[12])) / os.sysconf("SC_CLK_TCK"), memory


def play(seconds, paths):
    for path in paths:
        p = start(path)
        try:
            time.sleep(1.5)
            (c0, m0), t0 = usage(p.pid), time.monotonic()
            time.sleep(seconds)
            c1, m1 = usage(p.pid)
            cpu = (c1 - c0) / (time.monotonic() - t0) * 100
        finally:
            p.kill()
            p.communicate()
        print(f"CPU {cpu:5.1f}%, memory {m0:.1f} then {m1:.1f} MB  {os.path.basename(path)}")


if sys.argv[1] == "launch":
    launch(sys.argv[2:])
else:
    play(float(sys.argv[2]), sys.argv[3:])
