#!/usr/bin/env python3
"""A desktop portal for the UI checks: fixed colors, and a file dialog that
returns the file named in $PORTAL_FILES at once. "theme" on standard input
switches to other colors."""
import os, sys
from gi.repository import Gio, GLib

XML = """<node><interface name="org.freedesktop.portal.Settings">
<method name="ReadAll"><arg type="as" direction="in"/><arg type="a{sa{sv}}" direction="out"/></method>
<signal name="SettingChanged"><arg type="s"/><arg type="s"/><arg type="v"/></signal></interface>
<interface name="org.freedesktop.portal.FileChooser">
<method name="OpenFile"><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="a{sv}" direction="in"/>
<arg type="o" direction="out"/></method></interface></node>"""
PATH = "/org/freedesktop/portal/desktop"
colors = {"BackgroundNormal": "18,52,86", "ForegroundNormal": "250,240,230", "DecorationFocus": "200,30,40"}


def call(bus, sender, path, interface, method, args, invocation):
    if method == "ReadAll":
        kde = {k: GLib.Variant("s", v) for k, v in colors.items()}
        invocation.return_value(GLib.Variant("(a{sa{sv}})", ({
            "org.freedesktop.appearance": {"color-scheme": GLib.Variant("u", 1)},
            "org.gnome.desktop.interface": {"font-name": GLib.Variant("s", "Noto Sans 10")},
            "org.gnome.desktop.wm.preferences": {"button-layout": GLib.Variant("s", "close:minimize,maximize")},
            "org.kde.kdeglobals.Colors:Window": kde},)))
        return
    options = args.unpack()[2]
    request = f"{PATH}/request/{sender[1:].replace('.', '_')}/{options['handle_token']}"
    invocation.return_value(GLib.Variant("(o)", (request,)))
    uris = [Gio.File.new_for_path(f).get_uri() for f in os.environ["PORTAL_FILES"].split(":")]
    bus.emit_signal(sender, request, "org.freedesktop.portal.Request", "Response",
                    GLib.Variant("(ua{sv})", (0, {"uris": GLib.Variant("as", uris)})))


def command(channel, _):
    if not sys.stdin.readline():
        loop.quit()
        return False
    colors["BackgroundNormal"] = "210,220,200"
    for key in ("a", "b", "c"):
        bus.emit_signal(None, PATH, "org.freedesktop.portal.Settings", "SettingChanged",
                        GLib.Variant("(ssv)", ("org.kde.kdeglobals.Colors:Window", key, GLib.Variant("s", ""))))
    return True


bus = Gio.bus_get_sync(Gio.BusType.SESSION)
for interface in Gio.DBusNodeInfo.new_for_xml(XML).interfaces:
    bus.register_object(PATH, interface, call, None, None)
loop = GLib.MainLoop()
Gio.bus_own_name_on_connection(bus, "org.freedesktop.portal.Desktop", 0, lambda *a: print("ready", flush=True), None)
GLib.io_add_watch(sys.stdin.fileno(), GLib.IO_IN | GLib.IO_HUP, command)
loop.run()
