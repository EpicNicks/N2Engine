#!/usr/bin/env python3
"""Remote Play measurements (frontend issue #105; item 6 of orchestrator/CONTINUE.md): what it costs to play a game on a
headless Linux host and show it in an editor on another machine.

The measurement workflow (.github/workflows/remote-play-measure.yml) runs it on a GitHub Linux runner with a Release
N2EditorHost. Standard library only, plus ffmpeg (the encoders) and OpenSSH (the forward) when those parts run.

What it measures, for three scenes at 960x540 and 1280x720:
  Still    lua_project's viewport_check: four unlit objects that never move (the best case)
  Busy     160 unlit cubes and spheres that a Lua script turns and bobs: a few percent of the pixels change a frame
  Flyover  lit, checker-textured blocks on a textured ground with the camera flying round them: nearly every pixel
           changes every frame (the worst case for a video encoder, and the usual one in a 3D game)


  render   a play host (N2EditorHost --play, with each of --renderers: software; vulkan on Mesa's lavapipe, a CPU driver) asked for RenderFrame back to back: frames a second,
           the time per answer (median, p95), the host's CPU (all its threads, as a share of one core) and the game's own
           frame rate meanwhile (GetPlayState). Also the host's CPU and the game's frame rate with no client drawing.
  paced    the same at 30 frames a second (what a remote pane would ask for): the host's CPU. The frames are kept.
  encode   the kept frames through each encoder ffmpeg has here, pinned to one core (taskset): bytes a second at 30 fps,
           encode frames a second, CPU per frame, and SSIM against the raw frames. Each codec runs at constant
           quality and again capped at 3 Mbit/s, which compares their pictures at one size. x264 is GPL and only a reference: the
           engine is MIT. MJPEG stands for "JPEG frames".
  audio    GetAudio polled every 100 ms: the PCM format and its bytes a second (raw, as the play pane gets it now).
  ssh      with --ssh-port: an ssh -L forward to the play host over a local sshd: the round trip of a small request
           (GetPlayState) direct and forwarded, and a raw frame's transfer rate direct and forwarded. Loopback has no
           network delay: this is ssh's own cost (encryption, the extra hops), not a LAN's or a WAN's.

The runner is a virtual machine with no GPU (the software renderer is the only one a headless host has anyway). Its CPU
is a shared cloud core: the numbers show the order of magnitude and how the options compare, not a given host's speed.

Writes one JSON record (--out) and Markdown tables (--summary, the run's job summary when given).
"""

import argparse
import json
import math
import os
import re
import resource
import shutil
import socket
import statistics
import struct
import subprocess
import sys
import time
import uuid
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_ROOT / "tests" / "smoke"))
import n2_frames as f  # noqa: E402

READY_LINE = re.compile(r"^N2EditorHost ready (?:.* )?port=(\d+)(?: |$)")
GET_PLAY_STATE = 0xB3
PLAY_STATE = 0xB1
TOKEN_ENV = "N2_MEASURE_TOKEN"
SIZES = [(960, 540), (1280, 720)]
PACED_FPS = 30
CLOCK_TICKS = os.sysconf("SC_CLK_TCK") if hasattr(os, "sysconf") else 100

SPIN_SCRIPT = """-- Turns and bobs its object, each at its own phase, so every frame of the measured scene differs
local MeasureSpin = {}
MeasureSpin.__index = MeasureSpin

function MeasureSpin:OnAttach()
    local positionable = self.gameObject:GetPositionable()
    self.startRotation = positionable and positionable:GetRotation() or Quaternion.FromEulerAngles(0.0, 0.0, 0.0)
    self.base = positionable and positionable:GetPosition() or Vector3(0.0, 0.0, 0.0)
    self.angle = self.base.x * 0.7 + self.base.y * 1.3
end

function MeasureSpin:OnUpdate()
    local positionable = self.gameObject:GetPositionable()
    if positionable == nil then
        return
    end
    self.angle = self.angle + 1.5 * Time.deltaTime
    positionable:SetRotation(Quaternion.FromAxisAngle(Vector3.Up, self.angle) * self.startRotation)
    positionable:SetPosition(Vector3(self.base.x, self.base.y + 0.25 * math.sin(self.angle * 2.0), self.base.z))
end

return MeasureSpin
"""


FLYOVER_SCRIPT = """-- Builds a field of lit, checker-textured cubes on a textured ground, then flies the main camera round it, so nearly
-- every pixel of every frame changes (the worst case for a video encoder: a game whose camera moves)
local MeasureFlyover = {}
MeasureFlyover.__index = MeasureFlyover

local MATERIAL = "res://materials/checker_lit.mat"

local function MeshObject(name, position, scale)
    local gameObject = GameObject.Create(name)
    local renderer = gameObject:AddComponent("MeshRenderer")
    renderer:SetMesh("Cube")
    renderer:SetMaterial(1, MATERIAL)
    gameObject:CreatePositionable()
    gameObject:GetPositionable():SetPosition(position)
    gameObject:GetPositionable():SetScale(scale)
    return gameObject
end

function MeasureFlyover:OnAttach()
    local scene = SceneManager.GetCurrentScene()
    local sun = GameObject.Create("Sun")
    local light = sun:AddComponent("Light")
    light:SetType("Directional")
    light:SetDirection(Vector3(0.4, -0.6, -0.7))
    light:SetIntensity(0.9)
    scene:AddRootGameObject(sun)
    scene:AddRootGameObject(MeshObject("Ground", Vector3(0.0, -0.6, 0.0), Vector3(60.0, 0.2, 60.0)))
    for row = 0, 9 do
        for column = 0, 9 do
            local height = 0.5 + ((row * 7 + column * 3) % 5) * 0.6
            local position = Vector3(-13.5 + column * 3.0, height * 0.5 - 0.5, -13.5 + row * 3.0)
            scene:AddRootGameObject(MeshObject("Block " .. row .. "," .. column, position, Vector3(1.4, height, 1.4)))
        end
    end
    self.angle = 0.0
end

function MeasureFlyover:OnUpdate()
    local camera = Camera.Main()
    if camera == nil then
        return
    end
    self.angle = self.angle + 0.35 * Time.deltaTime
    local radius = 16.0
    local x = radius * math.sin(self.angle)
    local z = radius * math.cos(self.angle)
    camera:SetPosition(Vector3(x, 6.0, z))
    camera:SetRotation(Quaternion.FromEulerAngles(-0.36, math.atan(x, z), 0.0))
end

return MeasureFlyover
"""


def say(text):
    print(text, flush=True)


class Failure(Exception):
    pass


# ---- The project and its scenes ----

def game_object(name, position, components):
    return {
        "uuid": str(uuid.uuid4()),
        "name": name,
        "tag": "Untagged",
        "layer": 0,
        "isActive": True,
        "positionable": {
            "localPosition": {"x": position[0], "y": position[1], "z": position[2]},
            "localRotation": {"w": 1.0, "x": 0.0, "y": 0.0, "z": 0.0},
            "localScale": {"x": 1.0, "y": 1.0, "z": 1.0},
        },
        "components": components,
        "children": [],
    }


def hue(h):
    """An RGB colour of full saturation for a hue in [0, 1)"""
    k = [(n + h * 6.0) % 6.0 for n in (5.0, 3.0, 1.0)]
    r, g, b = (1.0 - max(0.0, min(x, 4.0 - x, 1.0)) for x in k)
    return {"r": r, "g": g, "b": b, "a": 1.0}


def busy_scene(columns=16, rows=10):
    """columns x rows cubes and spheres in a grid in front of the default camera, each turned by MeasureSpin"""
    objects = []
    for row in range(rows):
        for column in range(columns):
            i = row * columns + column
            x = -6.0 + 12.0 * column / (columns - 1)
            y = -3.3 + 6.6 * row / (rows - 1)
            z = -1.5 * ((column + row) % 3)
            kind = "CubeRenderer" if i % 2 == 0 else "SphereRenderer"
            renderer = {"type": kind, "data": {"uuid": str(uuid.uuid4()), "isActive": True,
                                               "_color": hue((i * 0.618) % 1.0),
                                               "_size": {"x": 0.6, "y": 0.6, "z": 0.6}}}
            script = {"type": "LuaComponent", "data": {"uuid": str(uuid.uuid4()), "isActive": True,
                                                        "scriptPath": "res://scripts/MeasureSpin.lua", "scriptData": {}}}
            objects.append(game_object("Item %d" % i, (x, y, z), [renderer, script]))
    backdrop = {"type": "CubeRenderer", "data": {"uuid": str(uuid.uuid4()), "isActive": True,
                                                   "_color": {"r": 0.15, "g": 0.18, "b": 0.24, "a": 1.0},
                                                   "_size": {"x": 30.0, "y": 18.0, "z": 0.2}}}
    objects.append(game_object("Backdrop", (0.0, 0.0, -6.0), [backdrop]))
    text = {"type": "TextRenderer", "data": {"uuid": str(uuid.uuid4()), "isActive": True,
                                              "_text": "Remote Play measurement", "_fontSize": 0.4,
                                              "_color": {"r": 1.0, "g": 1.0, "b": 1.0, "a": 1.0}}}
    objects.append(game_object("Caption", (-3.0, 3.9, 0.5), [text]))
    return {"name": "Busy", "rootGameObjects": objects}


def make_project(exe, work):
    project = work / "project"
    if project.exists():
        shutil.rmtree(project)
    created = subprocess.run([exe, "--create", str(project), "--name", "Remote Play Measure"],
                             stdin=subprocess.DEVNULL, capture_output=True, timeout=120)
    if created.returncode != 0:
        raise Failure("--create exited with %d: %s" % (created.returncode, created.stderr.decode("utf-8", "replace")))
    scenes = project / "assets" / "scenes"
    scripts = project / "assets" / "scripts"
    scenes.mkdir(parents=True, exist_ok=True)
    scripts.mkdir(parents=True, exist_ok=True)
    (scripts / "MeasureSpin.lua").write_text(SPIN_SCRIPT, encoding="utf-8")
    shutil.copyfile(REPO_ROOT / "lua_project" / "scenes" / "viewport_check.scene", scenes / "Still.scene")
    (scenes / "Busy.scene").write_text(json.dumps(busy_scene(), indent=2), encoding="utf-8")
    (scripts / "MeasureFlyover.lua").write_text(FLYOVER_SCRIPT, encoding="utf-8")
    for folder, name in (("textures", "checker.png"), ("materials", "checker_lit.mat")):
        (project / "assets" / folder).mkdir(parents=True, exist_ok=True)
        shutil.copyfile(REPO_ROOT / "lua_project" / "assets" / folder / name, project / "assets" / folder / name)
    flyer = {"type": "LuaComponent", "data": {"uuid": str(uuid.uuid4()), "isActive": True,
                                               "scriptPath": "res://scripts/MeasureFlyover.lua", "scriptData": {}}}
    flyover = {"name": "Flyover", "rootGameObjects": [game_object("Flyover", (0.0, 0.0, 0.0), [flyer])]}
    (scenes / "Flyover.scene").write_text(json.dumps(flyover, indent=2), encoding="utf-8")
    return project


# ---- The play host ----

class PlayHost:
    def __init__(self, exe, project, scene, work, token, renderer):
        self.out = work / ("play-%s-%s.out" % (renderer, scene))
        self.err = work / ("play-%s-%s.err" % (renderer, scene))
        env = dict(os.environ, **{TOKEN_ENV: token})
        with open(self.out, "wb") as out, open(self.err, "wb") as err:
            self.proc = subprocess.Popen(
                [exe, "--project", str(project), "--renderer", renderer, "--play", "res://scenes/%s.scene" % scene,
                 "--port", "0", "--token-env", TOKEN_ENV],
                stdin=subprocess.DEVNULL, stdout=out, stderr=err, env=env)
        self.port = self._wait_ready()

    def _wait_ready(self):
        for _ in range(240):
            text = self.out.read_bytes().decode("utf-8", "replace")
            for line in text.split("\n")[:-1]:
                match = READY_LINE.match(line.rstrip("\r"))
                if match:
                    return int(match.group(1))
            if self.proc.poll() is not None:
                raise Failure("The play host exited (code %s) before its ready line: %s" % (self.proc.returncode, self.logs()))
            time.sleep(0.5)
        raise Failure("The play host never printed its ready line: %s" % self.logs())

    def logs(self):
        def tail(path):
            try:
                return path.read_bytes().decode("utf-8", "replace")[-3000:]
            except OSError:
                return ""
        return "stdout: %r stderr: %r" % (tail(self.out), tail(self.err))

    def cpu_seconds(self):
        """User and system time of the host process, all its threads"""
        fields = Path("/proc/%d/stat" % self.proc.pid).read_text().rsplit(")", 1)[1].split()
        return (int(fields[11]) + int(fields[12])) / CLOCK_TICKS

    def stop(self):
        if self.proc.poll() is None:
            self.proc.kill()
            self.proc.wait(timeout=10)


def session(port, token, version):
    conn = f.connect(port)
    conn.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    conn.expect(f.HELLO, f.hello_payload("remote play measure", version, token), f.SERVER_INFO, "Hello")
    return conn


def play_state(conn):
    payload = conn.expect(GET_PLAY_STATE, b"", PLAY_STATE, "GetPlayState")
    reader = f.Reader(payload)
    state = reader.string()
    frame = reader.u32()
    (game_time,) = struct.unpack_from("<f", payload, reader.offset)
    return state, frame, game_time


def set_size(conn, width, height):
    conn.expect(f.SET_VIEWPORT_SIZE, f.i32(width) + f.i32(height), f.OK, "SetViewportSize %dx%d" % (width, height))


def render(conn, width, height):
    payload = conn.expect(f.RENDER_FRAME, b"", f.FRAME_DATA, "RenderFrame")
    got_w, got_h = struct.unpack_from("<II", payload, 0)
    if (got_w, got_h) != (width, height) or len(payload) != 8 + width * height * 4:
        raise Failure("RenderFrame answered %dx%d with %d bytes, expected %dx%d" % (got_w, got_h, len(payload), width, height))
    return payload[8:]


def percentile(values, p):
    ordered = sorted(values)
    return ordered[min(len(ordered) - 1, int(math.ceil(p / 100.0 * len(ordered))) - 1)]


def changed_share(a, b):
    """The share of pixels (sampled every 97th) that differ between two frames"""
    total = changed = 0
    for i in range(0, min(len(a), len(b)) - 3, 4 * 97):
        total += 1
        if a[i:i + 3] != b[i:i + 3]:
            changed += 1
    return changed / total if total else 0.0


def distinct_colours(frame):
    return len({frame[i:i + 3] for i in range(0, len(frame) - 3, 4 * 97)})


def measure_idle(host, conn, seconds):
    _, frame0, _ = play_state(conn)
    cpu0, t0 = host.cpu_seconds(), time.monotonic()
    time.sleep(seconds)
    _, frame1, _ = play_state(conn)
    cpu1, t1 = host.cpu_seconds(), time.monotonic()
    return {"hostCpuCores": round((cpu1 - cpu0) / (t1 - t0), 3), "gameFps": round((frame1 - frame0) / (t1 - t0), 1)}


def measure_back_to_back(host, conn, width, height, seconds):
    _, frame0, _ = play_state(conn)
    cpu0, t0 = host.cpu_seconds(), time.monotonic()
    times = []
    while time.monotonic() - t0 < seconds:
        start = time.monotonic()
        render(conn, width, height)
        times.append(time.monotonic() - start)
    elapsed = time.monotonic() - t0
    cpu1 = host.cpu_seconds()
    _, frame1, _ = play_state(conn)
    return {
        "framesPerSecond": round(len(times) / elapsed, 1),
        "answerMsMedian": round(statistics.median(times) * 1000.0, 1),
        "answerMsP95": round(percentile(times, 95) * 1000.0, 1),
        "hostCpuCores": round((cpu1 - cpu0) / elapsed, 3),
        "gameFps": round((frame1 - frame0) / elapsed, 1),
    }


def measure_paced(host, conn, width, height, frames, raw_path):
    """Asks for a frame every 1/PACED_FPS s and keeps them in raw_path (RGBA, one after another)"""
    interval = 1.0 / PACED_FPS
    late = 0
    first = last = None
    shares = []
    cpu0, t0 = host.cpu_seconds(), time.monotonic()
    with open(raw_path, "wb") as raw:
        for i in range(frames):
            due = t0 + i * interval
            wait = due - time.monotonic()
            if wait > 0:
                time.sleep(wait)
            elif wait < -interval / 2:
                late += 1
            pixels = render(conn, width, height)
            raw.write(pixels)
            if first is None:
                first = pixels
            elif last is not None and i % 10 == 0:
                shares.append(changed_share(last, pixels))
            last = pixels
    elapsed = time.monotonic() - t0
    cpu1 = host.cpu_seconds()
    return {
        "frames": frames,
        "late": late,
        "hostCpuCores": round((cpu1 - cpu0) / elapsed, 3),
        "changedPixelShare": round(statistics.mean(shares), 4) if shares else 0.0,
        "distinctColours": distinct_colours(first),
    }


def measure_audio(conn, seconds):
    """GetAudio every 100 ms; AudioSamples: sampleRate, channels (u32), sampleFormat (string), frameCount, droppedFrames
    (u32), samples (the rest)"""
    total_bytes = total_frames = dropped = 0
    rate = channels = 0
    fmt = ""
    t0 = time.monotonic()
    while time.monotonic() - t0 < seconds:
        payload = conn.expect(f.GET_AUDIO, b"", f.AUDIO_SAMPLES, "GetAudio")
        reader = f.Reader(payload)
        rate = reader.u32()
        channels = reader.u32()
        fmt = reader.string()
        frame_count = reader.u32()
        dropped += reader.u32()
        total_frames += frame_count
        total_bytes += reader.remaining()
        time.sleep(0.1)
    elapsed = time.monotonic() - t0
    return {"sampleRate": rate, "channels": channels, "sampleFormat": fmt,
            "bytesPerSecond": round(total_bytes / elapsed), "framesPerSecond": round(total_frames / elapsed),
            "droppedFrames": dropped}


# ---- Encoders ----

# name, the ffmpeg encoder it needs, its arguments (constant quality where the encoder has it, a real-time preset)
ENCODERS = [
    ("H.264 (x264, veryfast, zerolatency, CRF 23; GPL, reference only)", "libx264",
     ["-c:v", "libx264", "-preset", "veryfast", "-tune", "zerolatency", "-crf", "23", "-g", "60", "-pix_fmt", "yuv420p"]),
    ("H.264 (OpenH264, 4 Mbit/s)", "libopenh264",
     ["-c:v", "libopenh264", "-b:v", "4M", "-g", "60", "-pix_fmt", "yuv420p"]),
    ("VP8 (libvpx, realtime, cpu-used 8, CRF 10)", "libvpx",
     ["-c:v", "libvpx", "-deadline", "realtime", "-cpu-used", "8", "-crf", "10", "-b:v", "8M", "-g", "60", "-pix_fmt", "yuv420p"]),
    ("VP9 (libvpx-vp9, realtime, cpu-used 8, CRF 32)", "libvpx-vp9",
     ["-c:v", "libvpx-vp9", "-deadline", "realtime", "-cpu-used", "8", "-row-mt", "1", "-crf", "32", "-b:v", "0", "-g", "60", "-pix_fmt", "yuv420p"]),
    ("AV1 (SVT-AV1, preset 12, CRF 35)", "libsvtav1",
     ["-c:v", "libsvtav1", "-preset", "12", "-crf", "35", "-g", "60", "-svtav1-params", "lp=1", "-pix_fmt", "yuv420p"]),
    ("AV1 (libaom, realtime, cpu-used 8, CRF 35)", "libaom-av1",
     ["-c:v", "libaom-av1", "-usage", "realtime", "-cpu-used", "8", "-crf", "35", "-b:v", "0", "-g", "60", "-pix_fmt", "yuv420p"]),
    # The same at one bit rate, 3 Mbit/s (about what a home upload or a busy LAN spares), so SSIM compares them at one size
    ("H.264 (x264) at 3 Mbit/s; reference only", "libx264",
     ["-c:v", "libx264", "-preset", "veryfast", "-tune", "zerolatency", "-b:v", "3M", "-maxrate", "3M", "-bufsize", "1M", "-g", "60", "-pix_fmt", "yuv420p"]),
    ("VP8 (libvpx) at 3 Mbit/s", "libvpx",
     ["-c:v", "libvpx", "-deadline", "realtime", "-cpu-used", "8", "-b:v", "3M", "-maxrate", "3M", "-bufsize", "1M", "-g", "60", "-pix_fmt", "yuv420p"]),
    ("VP9 (libvpx-vp9) at 3 Mbit/s", "libvpx-vp9",
     ["-c:v", "libvpx-vp9", "-deadline", "realtime", "-cpu-used", "8", "-row-mt", "1", "-b:v", "3M", "-maxrate", "3M", "-bufsize", "1M", "-g", "60", "-pix_fmt", "yuv420p"]),
    ("AV1 (SVT-AV1, preset 12) at 3 Mbit/s", "libsvtav1",
     ["-c:v", "libsvtav1", "-preset", "12", "-b:v", "3M", "-g", "60", "-svtav1-params", "lp=1:rc=1", "-pix_fmt", "yuv420p"]),
    ("MJPEG (JPEG frames, q 5)", "mjpeg",
     ["-c:v", "mjpeg", "-q:v", "5", "-pix_fmt", "yuvj420p"]),
]


def available_encoders():
    try:
        out = subprocess.run(["ffmpeg", "-hide_banner", "-encoders"], capture_output=True, text=True, timeout=60).stdout
    except (OSError, subprocess.TimeoutExpired):
        return set()
    names = set()
    for line in out.splitlines():
        parts = line.split()
        if len(parts) >= 2 and len(parts[0]) == 6 and parts[0][0] == "V":
            names.add(parts[1])
    return names


def children_cpu():
    usage = resource.getrusage(resource.RUSAGE_CHILDREN)
    return usage.ru_utime + usage.ru_stime


def encode(raw_path, width, height, frames, name, args, work):
    out_path = work / ("encoded-%dx%d-%s.mkv" % (width, height, re.sub(r"[^a-z0-9]+", "-", name.lower())[:40]))
    pin = ["taskset", "-c", "0"] if shutil.which("taskset") else []
    command = pin + ["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-f", "rawvideo", "-pix_fmt", "rgba",
                     "-s", "%dx%d" % (width, height), "-r", str(PACED_FPS), "-i", str(raw_path), "-threads", "1"] + args + [str(out_path)]
    cpu0, t0 = children_cpu(), time.monotonic()
    run = subprocess.run(command, capture_output=True, text=True, timeout=1800)
    elapsed = time.monotonic() - t0
    cpu = children_cpu() - cpu0
    if run.returncode != 0:
        return {"encoder": name, "error": run.stderr.strip()[-500:]}
    size = out_path.stat().st_size
    seconds_of_video = frames / PACED_FPS
    ssim = None
    compare = subprocess.run(["ffmpeg", "-hide_banner", "-i", str(out_path), "-f", "rawvideo", "-pix_fmt", "rgba",
                              "-s", "%dx%d" % (width, height), "-r", str(PACED_FPS), "-i", str(raw_path),
                              "-lavfi", "[0:v]format=gbrp[a];[1:v]format=gbrp[b];[a][b]ssim", "-f", "null", "-"],
                             capture_output=True, text=True, timeout=1800)
    match = re.search(r"All:([0-9.]+)", compare.stderr)
    if match:
        ssim = round(float(match.group(1)), 4)
    out_path.unlink()
    return {
        "encoder": name,
        "kbitPerSecond": round(size * 8 / seconds_of_video / 1000.0),
        "bytesPerFrame": round(size / frames),
        "encodeFps": round(frames / elapsed, 1),
        "cpuMsPerFrame": round(cpu / frames * 1000.0, 2),
        "ssim": ssim,
    }


def keep_picture(raw_path, width, height, png_path):
    subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-f", "rawvideo", "-pix_fmt", "rgba",
                    "-s", "%dx%d" % (width, height), "-i", str(raw_path), "-frames:v", "1", str(png_path)],
                   capture_output=True, timeout=120)


# ---- ssh ----

def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def round_trips(conn, count):
    times = []
    for _ in range(count):
        start = time.monotonic()
        play_state(conn)
        times.append(time.monotonic() - start)
    return {"msMedian": round(statistics.median(times) * 1000.0, 3), "msP95": round(percentile(times, 95) * 1000.0, 3)}


def transfer_rate(conn, width, height, count):
    start = time.monotonic()
    for _ in range(count):
        render(conn, width, height)
    elapsed = time.monotonic() - start
    return {"framesPerSecond": round(count / elapsed, 1), "megabytesPerSecond": round(count * width * height * 4 / elapsed / 1e6, 1)}


def measure_ssh(host, token, version, ssh_port, ssh_key):
    local = free_port()
    forward = subprocess.Popen(
        ["ssh", "-N", "-p", str(ssh_port), "-i", ssh_key, "-o", "BatchMode=yes", "-o", "StrictHostKeyChecking=no",
         "-o", "UserKnownHostsFile=/dev/null", "-o", "ExitOnForwardFailure=yes", "-o", "LogLevel=ERROR",
         "-L", "127.0.0.1:%d:127.0.0.1:%d" % (local, host.port), "127.0.0.1"],
        stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    try:
        for _ in range(100):
            try:
                socket.create_connection(("127.0.0.1", local), timeout=1).close()
                break
            except OSError:
                if forward.poll() is not None:
                    raise Failure("ssh -L ended: %s" % forward.stderr.read().decode("utf-8", "replace"))
                time.sleep(0.1)
        cipher = subprocess.run(["ssh", "-G", "-p", str(ssh_port), "127.0.0.1"], capture_output=True, text=True).stdout
        ciphers = re.search(r"^ciphers (.*)$", cipher, re.M)
        result = {"note": "loopback: ssh's own cost, no network delay",
                  "ciphersOffered": ciphers.group(1) if ciphers else None}
        # The host serves one session at a time: direct, then through the forward
        for label, port in (("Direct", host.port), ("Forwarded", local)):
            conn = session(port, token, version)
            result["roundTrip" + label] = round_trips(conn, 500)
            for width, height in SIZES:
                set_size(conn, width, height)
                result["rawFrame%s %dx%d" % (label, width, height)] = transfer_rate(conn, width, height, 30)
            conn.close()
            time.sleep(0.5)
        return result
    finally:
        forward.kill()
        forward.wait(timeout=10)


# ---- Report ----

def markdown(record):
    lines = ["## Remote Play measurements (#105)", "",
             "Runner: %s, %d CPUs, no GPU (a cloud VM); ssh over loopback (no network delay). The encoders ran on the %s renderer's frames." % (
                 record["cpuModel"], record["cpus"], record["encodedWith"]), ""]
    lines += ["### Rendering on the play host", "",
              "| Renderer | Scene | Size | Idle: host CPU, game fps | RenderFrame back to back: fps, answer ms (median/p95), host CPU, game fps | Paced 30 fps: host CPU, late | Changed pixels a frame | Colours |",
              "|---|---|---|---|---|---|---|---|"]
    for scene in record["scenes"]:
        for size in scene["sizes"]:
            b, p = size["backToBack"], size["paced"]
            lines.append("| %s | %s | %s | %.2f cores, %.0f fps | %.1f fps, %.1f/%.1f ms, %.2f cores, %.0f fps | %.2f cores, %d late | %.1f%% | %d |" % (
                scene["renderer"], scene["scene"], size["size"], scene["idle"]["hostCpuCores"], scene["idle"]["gameFps"],
                b["framesPerSecond"], b["answerMsMedian"], b["answerMsP95"], b["hostCpuCores"], b["gameFps"],
                p["hostCpuCores"], p["late"], p["changedPixelShare"] * 100.0, p["distinctColours"]))
    lines += ["", "### Encoding the paced frames (one core, 30 fps)", "",
              "Raw RGBA at 30 fps: 960x540 is %.0f Mbit/s, 1280x720 is %.0f Mbit/s." % (
                  960 * 540 * 4 * 8 * 30 / 1e6, 1280 * 720 * 4 * 8 * 30 / 1e6), "",
              "| Scene | Size | Encoder | kbit/s | Bytes a frame | Encode fps (one core) | CPU ms a frame | SSIM |",
              "|---|---|---|---|---|---|---|---|"]
    for scene in record["scenes"]:
        for size in scene["sizes"]:
            for e in size["encoders"]:
                if "error" in e:
                    lines.append("| %s | %s | %s | failed: %s | | | | |" % (scene["scene"], size["size"], e["encoder"], e["error"].replace("|", "/")[:120]))
                else:
                    lines.append("| %s | %s | %s | %d | %d | %.1f | %.2f | %s |" % (
                        scene["scene"], size["size"], e["encoder"], e["kbitPerSecond"], e["bytesPerFrame"],
                        e["encodeFps"], e["cpuMsPerFrame"], e["ssim"]))
    missing = record.get("encodersMissing")
    if missing:
        lines += ["", "Not in this ffmpeg: " + ", ".join(missing)]
    audio = record.get("audio")
    if audio:
        lines += ["", "### Audio (GetAudio, raw)", "",
                  "%s Hz, %s channels, %s: %d bytes a second (%.0f kbit/s); %d frames dropped." % (
                      audio["sampleRate"], audio["channels"], audio["sampleFormat"], audio["bytesPerSecond"],
                      audio["bytesPerSecond"] * 8 / 1000.0, audio["droppedFrames"])]
    ssh = record.get("ssh")
    if ssh:
        lines += ["", "### ssh -L forward (loopback)", "",
                  "| | Direct | Forwarded |", "|---|---|---|",
                  "| GetPlayState round trip, median / p95 | %.3f / %.3f ms | %.3f / %.3f ms |" % (
                      ssh["roundTripDirect"]["msMedian"], ssh["roundTripDirect"]["msP95"],
                      ssh["roundTripForwarded"]["msMedian"], ssh["roundTripForwarded"]["msP95"])]
        for width, height in SIZES:
            key = "%dx%d" % (width, height)
            d, t = ssh["rawFrameDirect " + key], ssh["rawFrameForwarded " + key]
            lines.append("| Raw frames %s | %.1f fps, %.0f MB/s | %.1f fps, %.0f MB/s |" % (
                key, d["framesPerSecond"], d["megabytesPerSecond"], t["framesPerSecond"], t["megabytesPerSecond"]))
    elif record.get("sshSkipped"):
        lines += ["", "ssh: skipped (%s)" % record["sshSkipped"]]
    return "\n".join(lines) + "\n"


def cpu_model():
    try:
        for line in Path("/proc/cpuinfo").read_text().splitlines():
            if line.startswith("model name"):
                return line.split(":", 1)[1].strip()
    except OSError:
        pass
    return "unknown CPU"


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--exe", required=True, help="N2EditorHost")
    parser.add_argument("--work", required=True, help="a folder for the project, the frames and the logs")
    parser.add_argument("--out", required=True, help="the JSON record")
    parser.add_argument("--summary", default=os.environ.get("GITHUB_STEP_SUMMARY"), help="Markdown is appended here")
    parser.add_argument("--seconds", type=float, default=8.0, help="how long each back-to-back and idle run lasts")
    parser.add_argument("--frames", type=int, default=150, help="paced frames kept for the encoders")
    parser.add_argument("--ssh-port", type=int, help="a local sshd to forward through")
    parser.add_argument("--ssh-key", help="the key for it")
    parser.add_argument("--renderers", default="software",
                        help="comma-separated host renderers; audio and ssh run with the first only")
    parser.add_argument("--encode-with", help="the renderer whose frames go through the encoders (default: the first)")
    args = parser.parse_args()

    exe = str(Path(args.exe).resolve())
    work = Path(args.work).resolve()
    work.mkdir(parents=True, exist_ok=True)
    version = json.loads((REPO_ROOT / "editor-server" / "protocol" / "protocol.json").read_text(encoding="utf-8"))["version"]
    token = uuid.uuid4().hex
    project = make_project(exe, work)
    have = available_encoders()
    say("ffmpeg encoders found: %s" % ", ".join(sorted(n for _, n, _ in ENCODERS if n in have)))
    record = {"encodedWith": args.encode_with or args.renderers.split(",")[0], "cpus": os.cpu_count(), "cpuModel": cpu_model(), "protocol": version, "scenes": [],
              "encodersMissing": [label for label, n, _ in ENCODERS if n not in have]}

    hosts = []
    try:
        renderers = [r for r in args.renderers.split(",") if r]
        for renderer, scene in [(r, s) for r in renderers for s in ("Still", "Busy", "Flyover")]:
            first = renderer == renderers[0]
            encode_here = renderer == (args.encode_with or renderers[0])
            host = PlayHost(exe, project, scene, work, token, renderer)
            hosts.append(host)
            conn = session(host.port, token, version)
            state, _, _ = play_state(conn)
            if state != "Playing":
                raise Failure("The %s play host is %s, not Playing" % (scene, state))
            time.sleep(2.0)  # past the first frames (scripts attaching, the first draws)
            entry = {"scene": scene, "renderer": renderer, "idle": measure_idle(host, conn, min(args.seconds, 5.0)), "sizes": []}
            say("%s: idle %s" % (scene, entry["idle"]))
            for width, height in SIZES:
                set_size(conn, width, height)
                render(conn, width, height)
                size = {"size": "%dx%d" % (width, height)}
                size["backToBack"] = measure_back_to_back(host, conn, width, height, args.seconds)
                say("%s %s back to back: %s" % (scene, size["size"], size["backToBack"]))
                raw_path = work / ("frames-%s-%s-%dx%d.rgba" % (renderer, scene, width, height))
                size["paced"] = measure_paced(host, conn, width, height, args.frames, raw_path)
                say("%s %s paced: %s" % (scene, size["size"], size["paced"]))
                if scene != "Still" and size["paced"]["changedPixelShare"] < 0.005:
                    raise Failure("The %s scene doesn't move (%.4f of the pixels change): its script didn't run. %s" % (
                        scene, size["paced"]["changedPixelShare"], host.logs()))
                if size["paced"]["distinctColours"] < 4:
                    raise Failure("The %s scene's frame is nearly one colour: nothing in view. %s" % (scene, host.logs()))
                keep_picture(raw_path, width, height, work / ("picture-%s-%s-%dx%d.png" % (renderer, scene, width, height)))
                size["encoders"] = []
                for label, needed, encoder_args in ENCODERS:
                    if needed not in have or not encode_here:
                        continue
                    result = encode(raw_path, width, height, args.frames, label, encoder_args, work)
                    say("  %s" % result)
                    size["encoders"].append(result)
                raw_path.unlink()
                entry["sizes"].append(size)
            if scene == "Busy" and first:
                record["audio"] = measure_audio(conn, 3.0)
                say("audio: %s" % record["audio"])
            conn.close()
            if scene == "Busy" and first:
                if args.ssh_port:
                    time.sleep(0.5)
                    record["ssh"] = measure_ssh(host, token, version, args.ssh_port, args.ssh_key)
                    say("ssh: %s" % record["ssh"])
                else:
                    record["sshSkipped"] = "no --ssh-port"
            record["scenes"].append(entry)
            host.stop()
    except Exception:
        for host in hosts:
            say(host.logs())
        raise
    finally:
        for host in hosts:
            host.stop()

    Path(args.out).write_text(json.dumps(record, indent=2), encoding="utf-8")
    text = markdown(record)
    say(text)
    if args.summary:
        with open(args.summary, "a", encoding="utf-8") as summary:
            summary.write(text)


if __name__ == "__main__":
    try:
        main()
    except Failure as error:
        say("FAILED: %s" % error)
        sys.exit(1)
