#!/usr/bin/env python3
"""Portal ScreenCast -> PipeWire -> GStreamer frames probe.
Creates a portal session, opens the PipeWire remote fd, then renders the
stream into a raw RGBA file for inspection."""
import os, sys, hashlib, struct
import gi
gi.require_version("Gio", "2.0")
gi.require_version("Gst", "1.0")
from gi.repository import Gio, GLib, Gst

W = int(os.environ.get("PW_W", "640"))
H = int(os.environ.get("PW_H", "360"))
OUT = os.environ.get("PW_OUT", "/tmp/portal_gst.raw")
SECS = float(os.environ.get("PW_SECS", "2"))
TYPES = int(os.environ.get("PW_TYPES", "1"))  # 1=monitor, 2=window

bus = Gio.bus_get_sync(Gio.BusType.SESSION)
loop = GLib.MainLoop()
state = {"n": 0, "session": None, "pipeline": None}
DEST = "org.freedesktop.portal.Desktop"
PATH = "/org/freedesktop/portal/desktop"
IFACE = "org.freedesktop.portal.ScreenCast"


def call(method, params, fd_list=None):
    if fd_list is not None:
        return bus.call_with_unix_fd_list_sync(
            DEST, PATH, IFACE, method, params, None,
            Gio.DBusCallFlags.NONE, 30000, fd_list, None)
    return bus.call_sync(DEST, PATH, IFACE, method, params, None,
                         Gio.DBusCallFlags.NONE, 30000, None)


def quit_timeout():
    print("TIMEOUT")
    loop.quit()
    return False


def on_response(conn, sender, obj, iface, sig, params, ud):
    code, results = params.unpack()
    print(f"[{obj}] code={code}")
    if code != 0:
        print("DENIED")
        loop.quit()
        return
    st = state["n"]
    if st == 0:
        sh = results.get("session_handle")
        print("session=", sh)
        state["session"] = sh
        state["n"] = 1
        opts = {
            "handle_token": GLib.Variant("s", "pg1"),
            "types": GLib.Variant("u", TYPES),
            "multiple": GLib.Variant("b", False),
            "cursor_mode": GLib.Variant("u", 2),
        }
        call("SelectSources", GLib.Variant("(oa{sv})", (sh, opts)))
    elif st == 1:
        state["n"] = 2
        opts = {"handle_token": GLib.Variant("s", "pg2")}
        call("Start", GLib.Variant("(osa{sv})", (state["session"], "", opts)))
    elif st == 2:
        streams = results.get("streams", [])
        print("streams=", len(streams))
        if not streams:
            loop.quit()
            return
        node, props = streams[0]
        print("node=", node, "props=", props)
        state["n"] = 3
        ret, fdl = call("OpenPipeWireRemote",
                        GLib.Variant("(oa{sv})", (state["session"], {})),
                        fd_list=Gio.UnixFDList.new())
        idx, = ret.unpack()
        fd = fdl.get(idx)
        print("remote fd=", fd)
        start_pipeline(fd, node)


def start_pipeline(fd, node):
    os.set_inheritable(fd, True)
    desc = (
        f"pipewiresrc fd={fd} path={node} do-timestamp=true "
        f"! videoconvert "
        f"! videoscale "
        f"! video/x-raw,format=RGBA,width={W},height={H} "
        f"! filesink location={OUT}"
    )
    print("pipeline:", desc)
    p = Gst.parse_launch(desc)
    state["pipeline"] = p
    busp = p.get_bus()
    busp.add_signal_watch()
    busp.connect("message", on_bus)
    p.set_state(Gst.State.PLAYING)
    GLib.timeout_add_seconds(int(SECS) + 2, stop_pipeline)


def on_bus(b, msg):
    t = msg.type
    if t == Gst.MessageType.ERROR:
        err, dbg = msg.parse_error()
        print("GST ERROR:", err.message, dbg)
        loop.quit()
    elif t == Gst.MessageType.EOS:
        stop_pipeline()


def stop_pipeline():
    p = state["pipeline"]
    if p:
        p.set_state(Gst.State.NULL)
        state["pipeline"] = None
    loop.quit()
    return False


bus.signal_subscribe("org.freedesktop.portal.Desktop",
                     "org.freedesktop.portal.Request", "Response",
                     None, None, Gio.DBusSignalFlags.NONE, on_response, None)

Gst.init(None)
opts = {
    "handle_token": GLib.Variant("s", "pg0"),
    "session_handle_token": GLib.Variant("s", "pgsess"),
}
call("CreateSession", GLib.Variant("(a{sv})", (opts,)))
GLib.timeout_add_seconds(45, lambda: (print("HARD TIMEOUT"), loop.quit(), False)[2])
loop.run()

if os.path.exists(OUT):
    sz = os.path.getsize(OUT)
    frame = W * H * 4
    print(f"file={OUT} size={sz} frame={frame} frames={sz // frame}")
    with open(OUT, "rb") as f:
        data = f.read(frame)
    if len(data) == frame:
        print("sha256=", hashlib.sha256(data).hexdigest())
        nz = sum(1 for b in data[:4096] if b)
        print("first4k nonzero=", nz)
        vals = struct.unpack("<16I", data[:64])
        print("first16 px=", vals)
