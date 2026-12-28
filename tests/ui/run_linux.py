#!/usr/bin/env python3
"""Checks windows, toolbar and navigation of the Linux version. Takes ~20 s.

Runs in headless KWin compositors with their own D-Bus session, so nothing
appears on screen and settings are not touched. The groups of checks run at
the same time, each in a compositor of its own.

usage: run_linux.py [--shots DIR] [GROUP...]
Needs kwin_wayland, dbus-run-session, python-gobject and python-pillow.
$GIFVIEW is the program to check; the default is target/release/gifview. To
find memory errors, build and check it with GIFVIEW_SANITIZE=1 set:
    cargo build --target-dir target/sanitize
    GIFVIEW=target/sanitize/debug/gifview tests/ui/run_linux.py
"""
import os, re, signal, subprocess, sys, tempfile, threading, time
import samples

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, "../..")
APP = os.path.abspath(os.environ.get("GIFVIEW", os.path.join(ROOT, "target/release/gifview")))
LEFT, RIGHT, SPACE, ESC, F11, CTRL = 105, 106, 57, 1, 87, 29
BAR, BAR_LIGHT = (18, 52, 86), (210, 220, 200)  # From linux/portal.py.
ORDERS = [  # As in the menu.
    ("Name", ["1.gif", "2.gif", "10.gif", "B.GIF"]),
    ("Date Modified", ["B.GIF", "1.gif", "2.gif", "10.gif"]),
    ("Date Created", ["1.gif", "2.gif", "B.GIF", "10.gif"]),
    ("Size", ["1.gif", "10.gif", "B.GIF", "2.gif"]),
]
failures = 0


def check(ok, what):
    global failures
    print("ok  " if ok else "FAIL", what, flush=True)
    failures += not ok


def equal(got, expected, what):
    check(got == expected, what if got == expected else f"{what}: got {got}, expected {expected}")


class Viewer:
    """A running viewer and the events it printed."""

    def __init__(self, *files, **env):
        env = dict(os.environ, GIFVIEW_TRACE="1", **env)
        if "GIFVIEW_SANITIZE" in env:
            env["LD_PRELOAD"] = subprocess.check_output(["cc", "-print-file-name=libasan.so"], text=True).strip()
            env["ASAN_OPTIONS"] = "detect_leaks=0"  # Exiting frees nothing on purpose.
        self.lines, self.seen = [], 0
        self.process = subprocess.Popen([APP, *files], env=env, stderr=subprocess.PIPE, text=True)
        self.reader = threading.Thread(target=self.read, daemon=True)
        self.reader.start()

    def read(self):
        for line in self.process.stderr:
            self.lines.append((time.monotonic(), line.strip()))
            if "AddressSanitizer" in line or "runtime error" in line or "protocol error" in line:
                check(False, line.strip())

    def wait(self, pattern, seconds=5):
        """Waits for an event after the last one that was waited for."""
        end = time.monotonic() + seconds
        while True:
            for i in range(self.seen, len(self.lines)):
                if found := re.search(pattern, self.lines[i][1]):
                    self.seen = i + 1
                    return found
            if time.monotonic() > end:
                return None
            time.sleep(0.005)

    def ready(self):
        for event in ("toolbar ready", "theme bar", "focused"):  # In any order.
            self.seen = 0
            if not self.wait(event):
                print(*(line for _, line in self.lines), sep="\n")
                raise SystemExit(f"FAIL viewer does not start, no '{event}'")
        self.seen = len(self.lines)
        time.sleep(0.2)

    def last(self, pattern):
        found = [m for _, line in self.lines for m in [re.search(pattern, line)] if m]
        return found[-1] if found else None

    def file(self):
        return self.last(r"^\S+ file (.*)")[1]

    def button(self, name):
        return tuple(map(int, self.last(rf"button {name} (\d+) (\d+)").groups()))

    def frames(self, seconds):
        start = len(self.lines)
        time.sleep(seconds)
        return sum(line.endswith(" frame") for _, line in self.lines[start:])

    def close(self):
        self.process.terminate()
        self.process.wait()


class Desktop:
    def __init__(self, shots):
        from gi.repository import Gio
        self.shots = shots
        self.input = subprocess.Popen([os.environ["UI_INPUT"]], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.portal = subprocess.Popen([sys.executable, os.path.join(HERE, "linux/portal.py")], stdin=subprocess.PIPE,
                                       stdout=subprocess.PIPE, text=True)
        assert self.portal.stdout.readline() == "ready\n"
        self.bus = Gio.bus_get_sync(Gio.BusType.SESSION)
        self.origin = (0, 0)

    def send(self, what, a, b):
        self.input.stdin.write(f"{what} {a} {b}\n")
        self.input.stdin.flush()
        assert self.input.stdout.readline() == "ok\n"

    def key(self, *codes):
        for code in codes:
            self.send("key", code, 1)
        for code in reversed(codes):
            self.send("key", code, 0)

    def move(self, x, y):
        self.send("move", self.origin[0] + x, self.origin[1] + y)

    def click(self, x, y):
        self.move(x, y)
        time.sleep(0.05)
        self.send("button", 272, 1)
        self.send("button", 272, 0)

    def screen(self, name=None):
        from gi.repository import Gio, GLib
        from PIL import Image
        out, into = os.pipe()
        fds = Gio.UnixFDList.new()
        handle = fds.append(into)
        os.close(into)
        data = []
        reader = threading.Thread(target=lambda: data.append(open(out, "rb").read()))
        reader.start()
        reply, _ = self.bus.call_with_unix_fd_list_sync(
            "org.kde.KWin", "/org/kde/KWin/ScreenShot2", "org.kde.KWin.ScreenShot2", "CaptureWorkspace",
            GLib.Variant("(a{sv}h)", ({"include-cursor": GLib.Variant("b", False)}, handle)), None, 0, 5000, fds, None)
        del fds
        reader.join(5)
        info = reply.unpack()[0]
        size = info["width"], info["height"]
        order = "BGRA" if info["format"] < 16 else "RGBA"  # Of QImage.
        image = Image.frombuffer("RGBA", size, data[0], "raw", order, info["stride"], 1).convert("RGB")
        if name and self.shots:
            image.save(os.path.join(self.shots, name + ".png"))
        return image

    def find_window(self, name=None, color=BAR):
        """Sets the origin to the top left corner of the toolbar."""
        image = self.screen(name)
        # Two pixels, because the title bar above may contain a similar pixel.
        pixels = image.load()
        for y in range(image.height - 1):
            for x in range(image.width - 5):
                if pixels[x, y] == color and pixels[x + 5, y + 1] == color:
                    self.origin = (x, y)
                    return
        raise SystemExit("FAIL no window with a toolbar in the theme's color")


# --- Checks ---


def group_toolbar(desktop, files):
    v = Viewer(files + "/1.gif")
    v.ready()
    desktop.find_window("toolbar")
    names = ["previous", "next", "pause", "slideshow", "order", "background", "fullscreen"]
    equal([n for n in names if v.last(f"button {n} ")], names, "toolbar has all buttons")
    check(not v.last("button close"), "no window buttons if the compositor draws a title bar")

    desktop.click(*v.button("next"))
    check(v.wait(r"file 2\.gif"), "next button")
    desktop.click(*v.button("previous"))
    check(v.wait(r"file 1\.gif"), "previous button")
    desktop.move(*v.button("pause"))
    check(v.wait("tooltip Pause"), "tooltip appears")
    time.sleep(0.1)
    desktop.screen("tooltip")

    for i, (name, expected) in enumerate(ORDERS):
        desktop.click(*v.button("order"))
        check(v.wait("menu 1"), f"{name}: menu opens")
        x, y = v.button("order")
        desktop.move(x + 20, 40 + 4 + 30 * i + 15)
        time.sleep(0.1)
        desktop.screen(f"menu{i}")
        desktop.click(x + 20, 40 + 4 + 30 * i + 15)
        check(v.wait(f"order {i}") and v.wait("menu 0"), f"{name}: menu closes after a choice")
        for _ in range(8):
            if v.file() == expected[0]:
                break
            desktop.key(RIGHT)
            time.sleep(0.05)
        v.seen = len(v.lines)
        for key, order in ((RIGHT, expected[1:] + expected[:1]), (LEFT, expected[::-1])):
            got = []
            for _ in range(4):
                desktop.key(key)
                found = v.wait(r"^\S+ file (.*)", 2)
                got.append(found and found[1])
            equal(got, order, f"{name}: {'right' if key == RIGHT else 'left'} arrow")
    # Another window starts with the saved order.
    other = Viewer(files + "/1.gif")
    other.ready()
    desktop.key(RIGHT)
    check(other.wait(r"file 10\.gif"), "order is remembered")
    other.close()

    desktop.click(*v.button("order"))
    v.wait("menu 1")
    desktop.key(ESC)
    check(v.wait("menu 0"), "escape closes the menu")

    desktop.portal.stdin.write("theme\n")
    desktop.portal.stdin.flush()
    check(v.wait("theme bar=d2dcc8"), "theme changes while running")
    time.sleep(0.2)
    desktop.find_window("theme", BAR_LIGHT)
    v.close()


def group_playback(desktop, files):
    v = Viewer(files + "/1.gif")
    v.ready()
    check(v.frames(0.5) > 3, "animation plays")
    desktop.key(SPACE)
    check(v.wait("paused 1"), "space pauses")
    time.sleep(0.1)
    equal(v.frames(0.5), 0, "no frames while paused")
    desktop.key(SPACE)
    check(v.frames(0.5) > 3, "space resumes")

    # 1.gif loops every 0.5 s and 2.gif is a still image.
    desktop.find_window()
    desktop.key(RIGHT)
    desktop.key(LEFT)
    time.sleep(0.2)
    start = time.monotonic()
    desktop.click(*v.button("slideshow"))
    v.wait("slideshow 1")
    moved = v.wait(r"file 2\.gif", 8)
    first = time.monotonic() - start
    check(moved and 4.5 < first < 6, f"slideshow leaves a short loop after 5 s ({first:.1f} s)")
    moved = v.wait(r"file 10\.gif", 8)
    second = time.monotonic() - start - first
    check(moved and 4.8 < second < 6, f"slideshow leaves a still image after 5 s ({second:.1f} s)")
    v.close()


def group_background(desktop, files):
    # A transparent image: its frames only cover the top left quarter.
    data = bytearray(samples.gif(100, 80, 2, 10))
    data[6:10] = (200).to_bytes(2, "little") + (160).to_bytes(2, "little")
    os.remove(files + "/3.gif")
    with open(files + "/3.gif", "wb") as f:
        f.write(data)
    v = Viewer(files + "/3.gif")
    v.ready()

    def corner(name=None):
        """The color of the bottom right part of the image."""
        time.sleep(0.2)
        width, height = map(int, v.last(r"size (\d+) (\d+)").groups())
        return desktop.screen(name).getpixel((desktop.origin[0] + width - 20, desktop.origin[1] + height - 20))

    desktop.find_window()
    equal(corner("background"), (255, 255, 255), "transparent parts are white at first")
    for i, (name, color) in enumerate([("white", (255, 255, 255)), ("black", (0, 0, 0)), ("system", BAR)]):
        x, y = v.button("background")
        desktop.click(x, y)
        v.wait("menu 1")
        time.sleep(0.1)
        if i == 2:
            desktop.screen("background-menu")
        desktop.click(x + 20, 40 + 4 + 30 * i + 15)
        check(v.wait(f"background {i}"), f"{name} can be chosen")
        equal(corner(), color, f"{name} background")
    desktop.key(F11)
    v.wait("size 1280 800")
    time.sleep(0.5)
    image = desktop.screen("background-fullscreen")
    equal(image.getpixel((900, 700)), BAR, "same background in full screen")
    equal(image.getpixel((20, 700)), (0, 0, 0), "black around the image in full screen")
    v.close()
    v = Viewer(files + "/3.gif")
    v.ready()
    desktop.find_window()
    equal(corner(), BAR, "background is remembered")
    v.close()


def group_window(desktop, files):
    v = Viewer(files + "/1.gif")
    v.ready()
    desktop.find_window()
    before = v.last(r"size (\d+ \d+)")[1]
    desktop.click(*v.button("fullscreen"))
    check(v.wait("fullscreen 1") and v.wait("size 1280 800"), "button enters full screen")
    time.sleep(0.5)
    desktop.move(600, 400)
    time.sleep(0.2)
    image = desktop.screen("fullscreen")
    equal(image.getpixel((5, 5)), (0, 0, 0), "full screen hides the toolbar")
    desktop.origin = (0, 0)
    desktop.move(600, 1)
    time.sleep(0.3)
    equal(desktop.screen("fullscreen-bar").getpixel((3, 3)), BAR, "toolbar appears at the top edge")
    desktop.key(ESC)
    check(v.wait("fullscreen 0") and v.wait(f"size {before}"), "escape leaves full screen")
    time.sleep(0.3)
    desktop.key(F11)
    check(v.wait("fullscreen 1"), "F11 enters full screen")
    desktop.key(F11)
    check(v.wait("fullscreen 0"), "F11 leaves full screen")
    time.sleep(0.3)

    # The dialog of portal.py returns two files; each opens in a new process.
    desktop.key(CTRL, 24)
    check(v.wait("file dialog returned 2 files"), "Ctrl+O asks for files")
    end = time.monotonic() + 5
    opened = []
    while len(opened) < 2 and time.monotonic() < end:
        time.sleep(0.05)
        opened = children(v.process.pid)
    equal(len(opened), 2, "two more windows open")
    time.sleep(0.5)
    for pid in opened:
        os.kill(pid, signal.SIGTERM)
    time.sleep(0.3)
    check(v.process.poll() is None, "closing them leaves the first one open")
    desktop.find_window()
    desktop.click(300, 20)  # Takes the focus back.
    desktop.key(CTRL, 17)
    try:
        equal(v.process.wait(3), 0, "Ctrl+W closes the window")
    except subprocess.TimeoutExpired:
        check(False, "Ctrl+W closes the window")
        v.close()

    v = Viewer(files + "/3.gif")
    v.ready()
    desktop.find_window("unreadable")
    desktop.key(RIGHT)
    check(v.wait(r"file 10\.gif"), "and it moves on to the next file")
    os.remove(files + "/10.gif")
    desktop.key(RIGHT)
    check(v.wait(r"file B\.GIF"), "a deleted file keeps its place")
    v.close()


def group_title(desktop, files):
    """Without title bars from the compositor, as on GNOME."""
    v = Viewer(files + "/1.gif", GIFVIEW_OWN_TITLE="1")
    v.ready()
    desktop.find_window("title")
    # The mocked layout is "close:minimize,maximize".
    order = ["close", "previous", "fullscreen", "minimize", "maximize"]
    positions = [v.button(n)[0] for n in order]
    equal(positions, sorted(positions), "window buttons follow the desktop's layout")
    desktop.click(*v.button("maximize"))
    check(v.wait("size 1280 800"), "maximize button")
    time.sleep(0.4)
    desktop.origin = (0, 0)
    desktop.screen("title-maximized")
    desktop.click(*v.button("maximize"))
    check(v.wait("size 400 "), "maximize button again")
    time.sleep(0.4)
    desktop.find_window()

    width, height = map(int, v.last(r"size (\d+) (\d+)").groups())
    desktop.move(width - 2, height - 2)
    time.sleep(0.1)
    desktop.send("button", 272, 1)
    for i in range(1, 11):
        desktop.move(width - 2 + 10 * i, height - 2 + 5 * i)
        time.sleep(0.01)
    desktop.send("button", 272, 0)
    time.sleep(0.2)
    width2, height2 = map(int, v.last(r"size (\d+) (\d+)").groups())
    check(width2 > width + 50 and height2 > height + 20, f"dragging a corner resizes ({width2}x{height2})")

    check(v.frames(0.4) > 3, "animation plays")
    desktop.click(*v.button("minimize"))
    check(v.wait("suspended 1|not visible", 4), "minimized window notices that it is hidden")
    time.sleep(0.1)
    equal(v.frames(0.5), 0, "nothing is decoded while minimized")
    v.close()

    v = Viewer(files + "/1.gif", GIFVIEW_OWN_TITLE="1")
    v.ready()
    desktop.find_window()
    old = desktop.origin
    desktop.move(277, 20)  # Between two buttons.
    time.sleep(0.05)
    desktop.send("button", 272, 1)
    for i in range(1, 11):
        desktop.move(277 + 10 * i, 20 + 5 * i)
        time.sleep(0.01)
    desktop.send("button", 272, 0)
    time.sleep(0.3)
    desktop.find_window("title-moved")
    check(desktop.origin[0] > old[0] + 50, "dragging the toolbar moves the window")
    desktop.click(*v.button("close"))
    try:
        equal(v.process.wait(3), 0, "close button")
    except subprocess.TimeoutExpired:
        check(False, "close button")
        v.close()


def group_launch(desktop, files):
    """Launching without a file, and without the rest of the desktop."""
    v = Viewer(GIFVIEW_EXIT="1")
    equal(v.process.wait(5), 0, "launching without a file asks for one and exits")
    v.reader.join(5)  # Until the windows close.
    check(sum("first frame committed" in line for _, line in v.lines) == 2, "both chosen files open")

    for what, env in (("D-Bus", {"DBUS_SESSION_BUS_ADDRESS": "unix:path=/nonexistent"}),
                      ("a home folder", {"HOME": "/nonexistent", "XDG_STATE_HOME": ""})):
        v = Viewer(files + "/1.gif", **env)
        check(v.wait("toolbar ready") and v.wait("focused", 1) or v.last("focused"), f"opens without {what}")
        time.sleep(0.2)
        desktop.key(RIGHT)
        check(v.wait(r"file 2\.gif"), f"moves on without {what}")
        v.close()


GROUPS = {name[6:]: f for name, f in list(globals().items()) if name.startswith("group_")}


def children(pid):
    with open(f"/proc/{pid}/task/{pid}/children") as f:
        return list(map(int, f.read().split()))


# --- Running ---


def run_group(name, shots):
    """In a D-Bus session of its own: starts KWin and runs the checks."""
    runtime = os.environ["XDG_RUNTIME_DIR"]
    with open(os.path.join(runtime, "kwin.log"), "w") as log:
        kwin = subprocess.Popen(["kwin_wayland", "--virtual", "--width", "1280", "--height", "800", "--no-lockscreen",
                                 "--no-global-shortcuts", "--no-kactivities", "--socket", "ui"], stdout=log, stderr=log)
    try:
        while not os.path.exists(os.path.join(runtime, "ui")):
            assert kwin.poll() is None, "KWin does not start"
            time.sleep(0.05)
        time.sleep(1)
        os.environ["WAYLAND_DISPLAY"] = "ui"
        files = os.path.join(runtime, "files")
        os.mkdir(files)
        samples.write_files(files, 0.02)
        os.environ["PORTAL_FILES"] = f"{files}/10.gif:{files}/B.GIF"
        GROUPS[name](Desktop(shots), files)
    finally:
        kwin.terminate()
        kwin.wait()
    return failures


def main():
    args = sys.argv[1:]
    shots = None
    if args[:1] == ["--shots"]:
        shots, args = os.path.abspath(args[1]), args[2:]
        os.makedirs(shots, exist_ok=True)
    if args[:1] == ["--inside"]:
        sys.exit(run_group(args[1], args[2] or None) != 0)
    with tempfile.TemporaryDirectory(prefix="gifview-ui") as temp:
        xml, header, code = (os.path.join(HERE, "linux/fake-input.xml"), temp + "/fake-input.h", temp + "/fake-input.c")
        subprocess.run(["wayland-scanner", "client-header", xml, header], check=True)
        subprocess.run(["wayland-scanner", "private-code", xml, code], check=True)
        subprocess.run(["cc", "-Wall", "-I", temp, os.path.join(HERE, "linux/input.c"), code, "-lwayland-client", "-o",
                        temp + "/input"], check=True)
        running = {}
        for name in args or GROUPS:
            folder = os.path.join(temp, name)
            os.makedirs(folder + "/config", 0o700)
            os.chmod(folder, 0o700)
            with open(folder + "/config/kwinrc", "w") as f:
                f.write("[Windows]\nPlacement=Centered\nFocusStealingPreventionLevel=0\n[Plugins]\n")
            env = dict(os.environ, XDG_RUNTIME_DIR=folder, XDG_CONFIG_HOME=folder + "/config",
                       XDG_STATE_HOME=folder + "/state", XDG_CACHE_HOME=folder + "/cache", UI_INPUT=temp + "/input",
                       XKB_DEFAULT_LAYOUT="us", XKB_DEFAULT_VARIANT="", KWIN_WAYLAND_NO_PERMISSION_CHECKS="1",
                       KWIN_SCREENSHOT_NO_PERMISSION_CHECKS="1")
            for unwanted in ("DISPLAY", "WAYLAND_DISPLAY", "XDG_ACTIVATION_TOKEN"):
                env.pop(unwanted, None)
            running[name] = subprocess.Popen(
                ["dbus-run-session", "--", sys.executable, os.path.abspath(__file__), "--inside", name, shots or ""],
                env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, start_new_session=True)
        failed = []
        for name, process in running.items():
            try:
                output, _ = process.communicate(timeout=90)
            except subprocess.TimeoutExpired:
                os.killpg(process.pid, signal.SIGKILL)
                output, _ = process.communicate()
                output += "FAIL timeout\n"
            print(f"--- {name} ---\n" + "".join(l + "\n" for l in output.splitlines() if "dbus-daemon" not in l))
            if process.returncode:
                failed.append(name)
    if failed:
        sys.exit(f"UI checks failed: {', '.join(failed)}")
    print("UI checks passed")


main()
