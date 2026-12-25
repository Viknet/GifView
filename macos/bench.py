#!/usr/bin/env python3
"""Measures launch time, memory and CPU of build/GifView.app.

usage: bench.py launch FILE... | play SECONDS FILE...
"""
import ctypes, os, re, statistics, subprocess, sys, time

APP = os.path.join(os.path.dirname(__file__), "../build/GifView.app/Contents/MacOS/gifview")


libc = ctypes.CDLL(None)
timebase = (ctypes.c_uint32 * 2)()
libc.mach_timebase_info(timebase)
TICK = timebase[0] / timebase[1] / 1e9


def start(path, **env):
    env = dict(os.environ, GIFVIEW_TRACE="1", **env)
    return subprocess.Popen([APP, path], env=env, stderr=subprocess.PIPE, text=True)


def launch(paths, rounds=20):
    times = {p: [] for p in paths}
    # Interleaved, so that load changes affect every file; round 0 warms up.
    for i in range(rounds + 1):
        for path in paths:
            err = start(path, GIFVIEW_EXIT="1").communicate(timeout=20)[1]
            if i:
                times[path].append(float(re.search(r"([\d.]+) first frame committed", err)[1]))
    for path, t in times.items():
        t.sort()
        p95 = t[round(0.95 * (len(t) - 1))]
        print(f"first frame: median {statistics.median(t):6.1f} ms, p95 {p95:6.1f}, min {t[0]:6.1f}  {os.path.basename(path)}")


def usage(pid):
    """Returns (CPU seconds, footprint in MB) of a child process."""
    info = (ctypes.c_uint64 * 64)()
    if libc.proc_pid_rusage(pid, 4, info):
        raise OSError("proc_pid_rusage")
    # After a 16-byte UUID: user, system, 2 wakeup counts, pageins, wired,
    # resident, footprint. Times are in Mach ticks.
    return (info[2] + info[3]) * TICK, info[9] / 1e6


def play(seconds, paths):
    for path in paths:
        p = start(path)
        try:
            time.sleep(1.5)
            c0, m0 = usage(p.pid)
            t0, memory = time.time(), [m0]
            for _ in range(3):
                time.sleep(seconds / 3)
                c1, m = usage(p.pid)
                memory.append(m)
            cpu = (c1 - c0) / (time.time() - t0) * 100
        finally:
            p.kill()
            p.wait()
        print(f"CPU {cpu:5.1f}%, footprint MB: {', '.join(f'{m:.1f}' for m in memory)}  {os.path.basename(path)}")


if sys.argv[1] == "launch":
    launch(sys.argv[2:])
else:
    play(float(sys.argv[2]), sys.argv[3:])
