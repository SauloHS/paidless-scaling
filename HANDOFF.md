# Paidless Scaling — Handoff

A free low-res upscaler for **native Linux**, written in C. Captures a game window at
low resolution, upscales it on the GPU (FSR1), and presents it fullscreen — without the
game supporting scaling. Working dir: `/home/paulo/c/scaling`.

## Decisions already made (do not re-litigate)
- **Target: native Linux** (user chose it over Windows). The Windows/llvm-mingw work in
  `third_party/` and `.toolchain/` is dead — ignore it.
- **Language: C** (user prefers C > C++ > Rust).
- **Upscaler: AMD FSR1** (MIT), embedded. Fallbacks: nearest, bilinear, bicubic.
- User's Tavily key is saved at `~/.config/secrets/tavily.key` (mode 600). Use it via
  `curl api.tavily.com` — NOT the WebSearch tool.
- User's global rules: caveman-ultra style for code comments only; no unnecessary
  docstrings; ask before git commits; run build/tests before declaring done.

## Environment facts (verified)
- GPU: **Intel Iris Xe (TGL GT2)**, Mesa 26.2.4, GL/GLX **4.6** core+compat.
- Session: **Wayland (GNOME) with Xwayland on `DISPLAY=:0`**. Physical X root is
  **3072x1728**; GNOME/PipeWire stream is **1536x864** logical (scale 2.0; Mutter
  DisplayConfig reports 1920x1080 @ 1.25 -> 1536x864 logical).
- Present: X11, XComposite, XFixes, RandR, XShm, XTest, XInput2, GLX_EXT_texture_from_pixmap,
  DRI3 (protocol 1.2), Present, SYNC. `xwd`, `gdbus`, `busctl`, `pw-*`, `gst-launch-1.0`,
  `gst-inspect-1.0`, `xrandr`, `xwininfo` present; no ImageMagick/ffmpeg/xdotool.
- libpipewire-0.3.so.0 present (no headers). GLib/GIO 2.88 + headers present. libEGL/libgbm/libdrm
  present (no gbm.h). GStreamer **1.28.2** runtime + plugins (`pipewiresrc`, `videoconvert`,
  `videoscale`, `fdsink`) present, but **no GStreamer dev headers** and no GstApp/GstVideo GI.
- `xdg-desktop-portal` GNOME backend running; `org.freedesktop.portal.ScreenCast` v5,
  `AvailableSourceTypes = 7` (MONITOR|WINDOW|VIRTUAL), `AvailableCursorModes = 7`.
- No sudo. Do not expect `apt install` to work.
- **Shell quirk:** long-lived detached processes (`&`, nohup, setsid) get killed and Bash
  returns exit 144. Keep the parent shell alive for the whole command instead
  (`cmd & pid=$!; ...; kill $pid`).

## What is BUILT and VERIFIED WORKING
Build: `make` -> `build/paidless` (~249 KB). Run:
`./build/paidless -w <title|0xID> -s nearest|bilinear|bicubic|fsr -o N -p sharp
 -O WxH -n N -d out.pam -b auto|x11|portal` and `./build/paidless --list`.

### Backend A: XComposite (X11-core apps)
- Works for windows painted by X11 core (emulators, older/non-GL apps).
- `glXBindTexImageEXT` zero-copy; verified via `glGetTexImage` and render dump.
- Black for GLX/Xwayland windows (documented rootless-Xwayland limitation).

### Backend B: XDG Portal ScreenCast -> PipeWire (GLX/Proton)
Implemented in `src/portal.c`. Flow:
1. GIO D-Bus: `CreateSession` -> `SelectSources` -> `Start` -> `OpenPipeWireRemote`.
   Correctly handles the dynamic Request object path by subscribing to
   `org.freedesktop.portal.Request::Response` with a NULL path and matching the
   `handle_token` suffix. `persist_mode=2` + restore token per source type.
2. Opens the PipeWire remote fd; spawns `gst-launch-1.0` as a child with the fd dup'ed
   to 3: `pipewiresrc fd=3 path=<node> ! queue ! videoconvert ! videoscale !
   video/x-raw,format=RGBA,width=SW,height=SH ! fdsink fd=1 sync=false`.
3. Parent reads raw frames from the child's stdout (non-blocking, drop-to-latest),
   flips rows (PipeWire is top-down), uploads with `glTexSubImage2D` (optionally
   `GL_UNPACK_ROW_LENGTH` + offset to crop the game rect out of a monitor stream).
4. `tex_src` feeds the existing flip/FSR/letterbox pipeline unchanged.

Verified:
- Portal probe returns session, PipeWire node (93) and remote fd reliably.
- **Monitor capture sees GLX content** (checkerboard from `probe/game_glx` appears in
  the dump; `/tmp/mon.png` evidence).
- Live loop: **60.2 fps** for a 400x225 crop -> 1280x720 FSR (`-n 120`, vsync on).
- Crop math: X root 3072x1728 -> stream 1536x864 (0.5), game centered -> crop 568,314
  400x225; works when the game is visible.
- FSR1 EASU + RCAS compile/link (GLSL 450) and are genuinely edge-adaptive.

### Flags / env
- `-b, --capture auto|x11|portal` (default auto). Auto uses XComposite, probes the
  pixmap for all-black, then falls back to portal.
- `PAIDLESS_PORTAL_TYPES` = 1 monitor (default), 2 window, 4 virtual.
- `PAIDLESS_NO_CROP=1` disables cropping to the X target rect.
- `PAIDLESS_MAP_DUMP=1` maps the overlay even in `-d` mode (used to test feedback).
- `PAIDLESS_NOVSYNC=1` disables swap interval (existing).
- Restore tokens: `~/.config/paidless/portal-<types>.token` (per source type).

## THE REAL BLOCKER NOW (presentation, not capture)
Two independent findings:
1. **Window capture is black for Xwayland/GLX.** Selecting the game *window* yields
   the mutter title bar and a black client area (same rootless-Xwayland buffer issue as
   XComposite). `source_type=2`, stream padded to monitor size. So per-window capture
   cannot replace monitor capture for our target.
2. **Monitor capture includes our overlay.** With the overlay mapped (fullscreen) the
   monitor stream shows the overlay; a cropped dump goes black. `PAIDLESS_MAP_DUMP=1`
   test confirms it. So on a single display, "capture monitor + present fullscreen
   overlay" is a feedback loop.

Also checked: **VIRTUAL** sources work as a portal stream (`source_type=4`, node 93),
but Xwayland's randr/root does **not** span the virtual monitor (still 3072x1728), and
Mutter's `DisplayConfig.GetCurrentState` lists only `eDP-1`. The virtual monitor is not
user-addressable, so a Proton/Xwayland game cannot be placed on it. Dead end for now
(no gamescope/wlroots installed either).

### Consequences
For a single-monitor Xwayland/GLX game, a fullscreen capture+overlay upscaler cannot be
built on portal monitor capture alone. Options (needs a product decision):
- **A. Nested compositor (gamescope-style):** run the game inside a compositor we own,
  capture its output buffer directly, upscale, present on the physical output. Correct
  and feedback-free, but a large new subsystem (Wayland/Xwayland server, input,
  scanout). Closest existing OSS: gamescope.
- **B. Non-fullscreen mirror mode:** capture monitor crop, present in a window that does
  not overlap the source (second monitor or split screen). Works today, but not the
  intended fullscreen experience.
- **C. Two-display/virtual-output setup:** needs a second physical/leased output; not
  available here.
- Optionally revisit per-window capture if Mutter starts exposing the composited actor
  buffer to xdg-desktop-portal-gnome (it currently does not for Xwayland GLX).

## Suggested next steps
1. Decide A vs B (and whether wrapping/porting gamescope is acceptable). This is the
   only unresolved architectural issue.
2. If B: finalize a `--mirror` mode (no overlay over the source), plus a small config
   file and clean CLI.
3. If A: scaffold a nested compositor (wlroots/gamescope) and reuse the FSR pipeline.
4. Input forwarding (Magpie-style): clip cursor, map coordinates from overlay to the
   source, keep pointer over the source (`XTest` for X11/Xwayland targets). Still TODO.
5. Performance polish: replace the gst-launch child with a direct PipeWire consumer +
   EGL dmabuf import (`EGL_EXT_image_dma_buf_import` / `GL_EXT_EGL_image_storage`) to
   remove the CPU copies and the GStreamer dependency.
6. `-p` sharpness mapping, vsync/tearing, multi-monitor, small config file.

## File map (source of truth)
- `src/paidless.h` — `app` struct, `sc_settings`, public API. New fields:
  `cap_request`, `cap_backend`, `portal`, `headless`.
- `src/gl.c` — XOpenDisplay, fbconfig (needs `GLX_BIND_TO_TEXTURE_RGBA_EXT` +
  `GLX_TEXTURE_2D_BIT_EXT`), core 3.3 context, embedded shaders, VAO/VBO, samplers.
- `src/capture.c` — `resolve_window`, XComposite attach/update/detach,
  `glXBindTexImageEXT`/release, `capture_source_black` (XGetImage black probe),
  backend dispatch (`capture_update`/`capture_bind_texture`/`capture_detach`).
- `src/portal.c` — GIO ScreenCast session + restore tokens, gst-launch child, nonblocking
  frame pipe, row flip, crop, GL upload, cleanup. `portal_attach/poll/upload/stop`.
- `src/render.c` — FSR CPU constants (`#define A_CPU`, `FsrEasuCon`/`FsrRcasCon`),
  `flip_source`, `upscale` (per-filter), letterbox compose, `render_frame`/`render_dump`.
- `src/main.c` — CLI (`--list/-w/-s/-o/-p/-O/-n/-d/-b`), window resolve, backend
  selection (auto black-probe -> portal), overlay create (headless option), main loop,
  fps timing.
- `src/glsl/easu.frag`, `src/glsl/rcas.frag` — FSR1 wrappers over `ffx_fsr1.h`.
- `gen_shaders.py` — preprocesses the two frags (`gcc -E -P -x c -Ithird_party`), strips
  `#version`, prepends `#version 450 core`, embeds into `build/gen/shaders_blob.h`.
- `third_party/ffx_fsr1.h`, `third_party/ffx_a.h` — AMD FSR1, MIT.
- `Makefile` — `make`, `make clean`; links `-lX11 -lGL -lXcomposite -lXfixes -lXrandr
  -lm` + `pkg-config gio-2.0`.
- `probe/` — scratch tests (portal probes, python GStreamer/portal, virtual monitor,
  game windows). Safe to delete.
- `HANDOFF.md` — this file.

## Gotchas already solved (don't re-break)
- Portal Response signal object path is dynamic
  (`/org/freedesktop/portal/desktop/request/<sender>/<token>`); subscribe with a NULL
  object path and match the request token yourself. The old probe subscribed to the
  fixed `/org/freedesktop/portal/desktop` path and never saw responses.
- `CreateSession` must be followed by `SelectSources`, then `Start`; the old probe never
  called `Start`. `OpenPipeWireRemote` needs `call_with_unix_fd_list_*`.
- gst-launch must inherit the PipeWire fd pre-exec: dup it to a high fd in the parent,
  `posix_spawn_file_actions_adddup2(rfd, 3)`, and keep pipe fds distinct from 3.
- PipeWire frames are **top-down**; GL upload here is bottom-up -> flip rows on ingest.
- Crop with `glPixelStorei(GL_UNPACK_ROW_LENGTH, full_w)` and a bottom-up row offset.
- First PipeWire frame after `Start` can be stale/pre-mapping; in dump mode poll ~400 ms
  before reading.
- `gcc -E` on ffx headers: must include `<stdlib.h>`/`<math.h>` before `A_CPU`; use
  `varAU4(c0)` not `AU4 c0`; GLSL needs **450** for `textureGather`/`packHalf2x16`.
- `glXCreatePixmap` needs explicit attrs: `GLX_TEXTURE_TARGET_EXT=GLX_TEXTURE_2D_EXT`,
  `GLX_TEXTURE_FORMAT_EXT=GLX_TEXTURE_FORMAT_RGBA_EXT`.
- `render_dump` must read `fbo_final`, not `GL_BACK` after `glXSwapBuffers`.
- Separate uniforms `uCon0..uCon3` need their own locations (`loc_e_con[4]`).
- Hand-declared xcb-dri3 / X11-xcb prototypes: link by full path
  (`libxcb-dri3.so.0`, `libX11-xcb.so.1`); `XGetXCBConnection` lives in libX11-xcb.
- Mutter window tree: frame (`mutter-x11-frames`) -> 1x1 child -> client; `find_window`
  returns the largest visible descendant.
- GIO signal subscription must not outlive its user-data; unsubscribe in `portal_stop`
  (subscription now owned by `portal_state`).
- GStreamer dev headers are absent; use the `gst-launch-1.0` child + raw pipe for now.

## References
- FSR1: `GPUOpen-Effects/FidelityFX-FSR` (`ffx-fsr/ffx-fsr1.h`), MIT.
- XDG Desktop Portal ScreenCast: `org.freedesktop.portal.ScreenCast` v5, PipeWire access.
- Magpie (input forwarding + cursor): `Blinue/Magpie` —
  `src/Magpie.Core/CursorManager.cpp`, `ScalingWindow.cpp`, `SrcTracker.cpp`.
- Memory note: `~/.claude/projects/-home-paulo-c-scaling/memory/paidless-scaling-platform.md`.
