#!/usr/bin/env python3
"""Checks windows, toolbar and navigation of build/GifView.app. Takes ~30 s.

Windows appear on screen meanwhile. Uses a copy of the app with its own ID, so
settings are not touched.
"""
import os, plistlib, shutil, subprocess, sys, tempfile, time

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../..")
TEST_ID = "io.github.viknet.GifView.uitest"


def gif(width, height, frames, delay_cs):
    """A GIF of solid frames, uncompressed: a clear code precedes each pixel."""
    out = b"GIF89a" + width.to_bytes(2, "little") + height.to_bytes(2, "little") + b"\x81\0\0"
    out += bytes([200, 60, 60, 60, 160, 60, 60, 90, 200, 230, 200, 60])
    for i in range(frames):
        # Codes are 3 bits: clear (4), color. 8 codes fill 3 bytes.
        group = sum((4 | (i % 4) << 3) << (6 * n) for n in range(4)).to_bytes(3, "little")
        data = group * (width * height // 4)
        out += b"\x21\xf9\x04\x04" + delay_cs.to_bytes(2, "little") + b"\0\0"
        out += b"\x2c\0\0\0\0" + width.to_bytes(2, "little") + height.to_bytes(2, "little") + b"\0\x02"
        for at in range(0, len(data), 255):
            chunk = data[at:at + 255]
            out += bytes([len(chunk)]) + chunk
        out += b"\0"
    return out + b"\x3b"


def write_files(folder):
    # In the order of being added. The creation year follows; an earlier
    # modification time also moves the creation time back.
    for name, data, year in [
        ("10.gif", gif(100, 80, 2, 50), 2021),
        ("B.GIF", gif(60, 40, 5, 10), 2024),
        ("2.gif", gif(40, 30, 1, 10), 2022),
        ("1.gif", gif(120, 90, 10, 5), 2023),
    ]:
        path = os.path.join(folder, name)
        with open(path, "wb") as f:
            f.write(data)
        stamp = time.mktime((year, 1, 1, 0, 0, 0, 0, 0, -1))
        os.utime(path, (stamp, stamp))
        time.sleep(1.1)  # "Date added" has a resolution of one second.
    for name in ("3.gif", "notes.txt"):
        with open(os.path.join(folder, name), "w") as f:
            f.write("not an image")


def main():
    with tempfile.TemporaryDirectory() as temp:
        files, app, driver = (os.path.join(temp, n) for n in ("files", "GifView.app", "driver.dylib"))
        os.mkdir(files)
        subprocess.run(["clang", "-dynamiclib", "-fobjc-arc", "-Wall", "-framework", "AppKit",
                        os.path.join(ROOT, "tests/ui/driver.m"), "-o", driver], check=True)
        shutil.copytree(os.path.join(ROOT, "build/GifView.app"), app)
        plist = os.path.join(app, "Contents/Info.plist")
        with open(plist, "rb") as f:
            info = plistlib.load(f)
        info["CFBundleIdentifier"] = TEST_ID
        with open(plist, "wb") as f:
            plistlib.dump(info, f)
        # Ad-hoc, without the hardened runtime, which would block the driver.
        subprocess.run(["codesign", "--force", "--sign", "-", app], check=True, stderr=subprocess.DEVNULL)
        write_files(files)
        env = dict(os.environ, DYLD_INSERT_LIBRARIES=driver, UI_FILES=files)
        try:
            code = subprocess.run([os.path.join(app, "Contents/MacOS/gifview"), os.path.join(files, "1.gif")],
                                  env=env, timeout=60).returncode
        except subprocess.TimeoutExpired:
            code = "timeout"
        finally:
            subprocess.run(["defaults", "delete", TEST_ID], stderr=subprocess.DEVNULL)
            # That leaves an empty file behind.
            leftover = os.path.expanduser(f"~/Library/Preferences/{TEST_ID}.plist")
            if os.path.exists(leftover):
                os.remove(leftover)
    if code:
        sys.exit(f"UI checks failed ({'crash, signal %d' % -code if code != 'timeout' and code < 0 else code})")
    print("UI checks passed")


main()
