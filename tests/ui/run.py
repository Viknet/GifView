#!/usr/bin/env python3
"""Checks windows, toolbar and navigation of build/GifView.app. Takes ~30 s.

Windows appear on screen meanwhile. Uses a copy of the app with its own ID, so
settings are not touched.
"""
import os, plistlib, shutil, subprocess, sys, tempfile
from samples import write_files

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../..")
TEST_ID = "io.github.viknet.GifView.uitest"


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
        write_files(files, 1.1)  # "Date added" has a resolution of one second.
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
