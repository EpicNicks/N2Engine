# Remote Play for native targets (frontend #105): measured, and a recommendation

Item 6 of `orchestrator/CONTINUE.md`. What it costs to play a game on a headless Linux host and show it in an editor on
another machine, measured by `.github/workflows/remote-play-measure.yml` (`scripts/remote-play-measure.py`), then the
design it points to. The user decided earlier: an efficient video codec, not JPEG frames; native Build and Run stays
not offered (remote Play instead).

## How it was measured

GitHub `ubuntu-24.04` runners: 4 vCPUs, no GPU, two CPU models across runs (Xeon 6975P-C, EPYC 7763; the numbers below
say which). A Release `N2EditorHost --play res://scenes/<scene>.scene` per scene and renderer; the client asks for
`RenderFrame` back to back, then paced at 30 fps (150 frames kept), and reads the host's CPU from `/proc`.

- **Still**: lua_project's viewport_check, four unlit objects that never move (best case).
- **Busy**: 160 unlit cubes and spheres a Lua script turns; about 2.4% of the pixels change a frame.
- **Flyover**: lit, checker-textured blocks on a textured ground, the camera flying round them; 25-40% of the sampled
  pixels change from one kept frame to the next. The worst case for an encoder, and the usual one in a 3D game.

The kept frames go through ffmpeg's encoders, each pinned to one core, at constant quality and again capped at 3 Mbit/s
(SSIM on RGB against the raw frames). ssh: an `ssh -L` through a local sshd on loopback (ssh's own cost, no network
delay). These are cloud cores: the numbers compare options and give orders of magnitude, not a given host's speed.

## Rendering: the software renderer cannot carry a 3D game; lavapipe can

Flyover, `RenderFrame` back to back (the game's own frame rate meanwhile), and the host's CPU at a steady 30 fps:

| Renderer | Runner | 960x540 | 1280x720 | CPU at 30 fps, 540p / 720p |
|---|---|---|---|---|
| software | Xeon 6975P-C | 22 fps (game 22) | 12 fps (game 12) | 1 core, its limit: it falls behind |
| software | EPYC 7763 | 17 fps (game 17) | 9 fps (game 9) | 1 core, its limit |
| Vulkan on Mesa lavapipe | Xeon 6975P-C | 108 fps (game 54) | 59 fps (game 59) | 0.9 / 1.4 cores |
| Vulkan on Mesa lavapipe | EPYC 7763 | 63 fps (game 40) | 35 fps (game 35) | 1.5 / 2.2 cores |

- The software renderer draws on one thread and `RenderFrame` waits for it on the game's thread, so a slow frame slows
  the game itself. It is fine for flat, unlit scenes (Busy: 50-112 fps; Still: 120-300 fps) and nothing more.
- lavapipe (a Vulkan driver that draws on the CPU on several threads; `--renderer vulkan` already runs without a
  window) keeps 30 fps at 720p on both runners, and its picture is the real one (lit, smooth-shaded: three times the
  colours of the software renderer's frame).
- Idle (no client drawing), every host costs under 0.06 of a core and the game runs at 60 fps.

## Encoding: VP9

lavapipe's Flyover frames (the run on the EPYC 7763), one core each. SSIM is on RGB, so chroma subsampling counts against
every codec; compare the rows, not the absolute values.

| Codec, 3 Mbit/s cap | SSIM 540p | SSIM 720p | CPU ms a frame, 720p | Licence, patents |
|---|---|---|---|---|
| H.264, x264 veryfast | 0.846 | 0.852 | 16 | GPL: cannot ship in an MIT engine (reference only) |
| AV1, SVT-AV1 preset 12 | 0.837 | 0.836 | 44 | BSD-3 + AOM patent licence; too slow on one core |
| VP9, libvpx realtime cpu-used 8 | 0.824 | 0.835 | 20 | BSD-3, royalty-free |
| VP8, libvpx realtime cpu-used 8 | 0.824 | 0.725 | 20 | BSD-3, royalty-free; falls apart at 720p |
| MJPEG q 5 (for scale) | 0.847 at 18 Mbit/s | 0.859 at 25 Mbit/s | 10 | |

At constant quality (no cap), the Flyover at 720p needed about 5.0 Mbit/s (x264), 7.7 (VP9), 7.9 (VP8), 4.4-4.9 (AV1).
OpenH264 (BSD, but its patent licence covers only Cisco's prebuilt binaries) is not in Ubuntu's ffmpeg and was not
measured. libaom realtime: 30-46 ms a frame, slower than SVT-AV1.

**VP9 via libvpx**: royalty-free and BSD, within about 0.02 SSIM of x264 at the same bit rate at 720p, at under half
of AV1's CPU, decoded by Chromium's WebCodecs `VideoDecoder` (so in the Electron renderer, with hardware decode where
the GPU has it). A 3-4 Mbit/s cap is a reasonable default; libvpx can use more than one thread when the host has cores.

## Audio: Opus

`GetAudio` is raw 48 kHz stereo float32: 403 KB/s, about 3.2 Mbit/s, as much as the video. Opus (libopus, BSD) at
64-128 kbit/s; WebCodecs `AudioDecoder` decodes it.

## ssh

Over loopback a forward added about 0.08-0.14 ms to a small request's round trip (0.05 direct, 0.14-0.20 forwarded) and
carried raw frames at about 100-220 MB/s, against 175-330 direct. Raw frames (498 Mbit/s at 540p, 885 at 720p, 30 fps)
cannot cross a real link; 3-8 Mbit/s of VP9 plus 0.1 of Opus crosses a home connection. A real network's own delay adds
to this; it was not simulated.

## What one 720p session costs a host

About 1.4-2.2 cores for lavapipe, 0.6 of a core for VP9 (20 ms x 30), a little for Opus: **2-3 cores at 1280x720 and
30 fps, 1.5-2 at 960x540**. On a 4-core host that is one session at a time, which is the rule anyway (one build, one
play at a time).

## Recommended design (the steps after this one)

1. **Renderer**: the remote play child runs `--renderer vulkan` (lavapipe or a real GPU). A host with no Vulkan device
   falls back to the software renderer and says so (fine for 2D and unlit scenes only). The host reports which.
2. **Encoder in the play host**: libvpx (VP9, realtime) and libopus vendored behind a CMake option, Linux and Windows
   hosts; a stream mode on the play child that encodes the frames it draws at a paced rate (30 fps default, a size and a
   bit-rate cap) instead of answering raw `RenderFrame`. Rendering paced inside the host also stops a client from
   slowing the game by asking too fast.
3. **Transport**: the play child listens on loopback on its own port with a one-time token; a host command (protocol
   minor 1.44.0: start and stop remote play, gated like builds) starts it from the edit host's play snapshot and returns
   the port and token. The editor reaches it through a second `ssh -L` (GameForward) or Through the editor (#106's
   `PortOpen`/`PortData`, already capped at 16 MiB/s, enough for this).
4. **Editor**: a remote play pane that decodes with WebCodecs (VP9 video, Opus audio), sends input with the existing
   `SendInput`, and has Stop; the game ends with the session, as a served web build does.
5. **Default size 960x540**, 1280x720 offered.

## Decisions (the user, 2026-12-06)

- **Codecs: all three, as the user's choice per session**: VP9 (libvpx), H.264 (OpenH264) and AV1 (SVT-AV1). VP9 is
  the default (royalty-free, BSD, measured best for its CPU); the play pane says what each costs.
- **Default size 960x540**; 1280x720 offered.
- **Audio**: Opus.
- **Dependencies are fetched, pinned** (FetchContent from each project's release tarball by URL and SHA-256, as OpenAL
  is), and only when the host's remote-play CMake option is ON; nothing is committed to `external/` (all four together
  would be about 70 MB of source against 29 MB for everything there now). libvpx (configure/make) and OpenH264
  (make/meson) have no CMake build: they are built with their own build systems as external projects, or ported; nasm
  becomes a build dependency of their SIMD code.
