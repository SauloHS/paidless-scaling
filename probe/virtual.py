#!/usr/bin/env python3
"""Probe a VIRTUAL ScreenCast source: create it, report the X layout while it
lives, then close it."""
import os, subprocess, time
import gi
gi.require_version("Gio", "2.0")
from gi.repository import Gio, GLib

W = int(os.environ.get("VW", "1280"))
H = int(os.environ.get("VH", "720"))

bus = Gio.bus_get_sync(Gio.BusType.SESSION)
loop = GLib.MainLoop()
st = {"n": 0, "session": None}
DEST = "org.freedesktop.portal.Desktop"
PATH = "/org/freedesktop/portal/desktop"
IFACE = "org.freedesktop.portal.ScreenCast"


def call(method, params):
    return bus.call_sync(DEST, PATH, IFACE, method, params, None,
                         Gio.DBusCallFlags.NONE, 30000, None)


def run(cmd):
    p = subprocess.run(cmd, capture_output=True, text=True)
    return (p.stdout + p.stderr).strip()


def on_response(conn, sender, obj, iface, sig, params, ud):
    code, results = params.unpack()
    print(f"[{obj}] code={code}")
    if code != 0:
        loop.quit(); return
    if st["n"] == 0:
        st["session"] = results["session_handle"]
        st["n"] = 1
        opts = {
            "handle_token": GLib.Variant("s", "pv1"),
            "types": GLib.Variant("u", 4),  # VIRTUAL
            "multiple": GLib.Variant("b", False),
            "cursor_mode": GLib.Variant("u", 2),
            "size": GLib.Variant("(ii)", (W, H)),
            "persist_mode": GLib.Variant("u", 2),
        }
        call("SelectSources", GLib.Variant("(oa{sv})", (st["session"], opts)))
    elif st["n"] == 1:
        st["n"] = 2
        call("Start", GLib.Variant("(osa{sv})", (st["session"], "",
             {"handle_token": GLib.Variant("s", "pv2")})))
    elif st["n"] == 2:
        print("streams:", results.get("streams"))
        print("restore_token:", results.get("restore_token"))
        st["n"] = 3
        def report():
            print("---- xrandr while virtual monitor alive ----")
            print(run(["xrandr", "--query"]))
            print("---- mutter DisplayConfig GetCurrentState ----")
            out = run(["gdbus", "call", "--session",
                       "--dest", "org.gnome.Mutter.DisplayConfig",
                       "--object-path", "/org/gnome/Mutter/DisplayConfig",
                       "--method", "org.gnome.Mutter.DisplayConfig.GetCurrentState"])
            print(out[:3000])
            loop.quit()
            return False
        GLib.timeout_add_seconds(1, report)


bus.signal_subscribe("org.freedesktop.portal.Desktop",
                     "org.freedesktop.portal.Request", "Response",
                     None, None, Gio.DBusSignalFlags.NONE, on_response, None)
call("CreateSession", GLib.Variant("(a{sv})", ({
    "handle_token": GLib.Variant("s", "pv0"),
    "session_handle_token": GLib.Variant("s", "pvsess"),
},)))
GLib.timeout_add_seconds(60, lambda: (loop.quit(), False)[1])
loop.run()
print("done")
