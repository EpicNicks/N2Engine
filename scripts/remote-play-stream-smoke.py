#!/usr/bin/env python3
"""Remote Play's stream in a real host (frontend #105): a play host started with --stream-token-env, one viewer.

Usage: remote-play-stream-smoke.py <path to N2EditorHost built with N2ENGINE_REMOTE_PLAY>

For each codec: a new project's Main scene is played with the software renderer; the viewer says Hello with the token,
then checks the Config packet, a first video packet that is a keyframe, more frames with rising timestamps, a keyframe
when it asks for one, Opus packets when the host has sound, input that is accepted, and that the token works once.
"""

import json
import os
import queue
import secrets
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time

CONFIG, VIDEO, AUDIO, HELLO, INPUT, KEYFRAME = 0x01, 0x02, 0x03, 0x10, 0x11, 0x12


def check(condition, what):
    if not condition:
        raise AssertionError(what)


def send(sock, kind, body=b""):
    sock.sendall(struct.pack("<IB", len(body) + 1, kind) + body)


def read_exactly(sock, size):
    data = b""
    while len(data) < size:
        part = sock.recv(size - len(data))
        check(part, "the host closed the stream")
        data += part
    return data


def receive(sock):
    length, kind = struct.unpack("<IB", read_exactly(sock, 5))
    return kind, read_exactly(sock, length - 1)


def lines_of(pipe):
    out = queue.Queue()

    def pump():
        for line in pipe:
            out.put(line.rstrip("\n"))
        out.put(None)

    threading.Thread(target=pump, daemon=True).start()
    return out


def smoke(host, project, codec):
    token = secrets.token_hex(24)
    with tempfile.TemporaryFile(mode="w+") as log:
        process = subprocess.Popen(
            [host, "--port", "0", "--project", project, "--renderer", "software", "--play", "res://scenes/Main.scene",
             "--stream-token-env", "N2_STREAM_TOKEN", "--stream-codec", codec, "--stream-size", "320x180",
             "--exit-on-stdin-eof"],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log, text=True,
            env=dict(os.environ, N2_STREAM_TOKEN=token))
        try:
            ready = None
            out = lines_of(process.stdout)
            deadline = time.monotonic() + 60
            while ready is None:
                line = out.get(timeout=max(0.1, deadline - time.monotonic()))
                check(line is not None, "the host ended before its ready line")
                if line.startswith("N2EditorHost ready "):
                    ready = dict(field.split("=", 1) for field in line.split()[2:])
            port = int(ready["stream"])
            watch(port, token, codec)
        finally:
            process.stdin.close()
            try:
                process.wait(timeout=30)
            except subprocess.TimeoutExpired:
                process.kill()
            log.seek(0)
            text = log.read()
            print(text)
        check(process.returncode == 0, "the host exited with %s" % process.returncode)
        check("A viewer joined the stream" in text, "the host never saw its viewer")
        check("input was refused" not in text, "the host refused the input")
        check(token not in text, "the token is in the log")


def watch(port, token, codec):
    with socket.create_connection(("127.0.0.1", port), timeout=20) as sock:
        send(sock, HELLO, token.encode())
        kind, body = receive(sock)
        check(kind == CONFIG, "the first packet is not the config")
        config = json.loads(body)
        check(config["codec"] == codec and config["width"] == 320 and config["height"] == 180, "config: %s" % config)

        send(sock, INPUT, json.dumps([{"type": "key", "key": "W", "down": True}, {"type": "releaseAll"}]).encode())
        timestamps, audio, asked, keyframe_again = [], 0, False, False
        deadline = time.monotonic() + 30
        while not (len(timestamps) >= 15 and keyframe_again and (config["audio"] is None or audio >= 10)):
            check(time.monotonic() < deadline,
                  "too slow: %d video, %d audio, keyframe again %s" % (len(timestamps), audio, keyframe_again))
            kind, body = receive(sock)
            if kind == VIDEO:
                flags, timestamp = struct.unpack("<BQ", body[:9])
                check(len(body) > 9, "an empty video packet")
                check(timestamps or flags & 1, "the first frame is not a keyframe")
                check(not timestamps or timestamp > timestamps[-1], "timestamps do not rise")
                keyframe_again = keyframe_again or (asked and bool(flags & 1))
                timestamps.append(timestamp)
                if len(timestamps) == 5:
                    send(sock, KEYFRAME)
                    asked = True
            elif kind == AUDIO:
                check(len(body) > 8, "an empty audio packet")
                audio += 1
            else:
                check(False, "unexpected packet %d" % kind)
        seconds = (timestamps[-1] - timestamps[0]) / 1e6
        print("%s: %d frames in %.2f s, %d audio packets, audio %s"
              % (codec, len(timestamps), seconds, audio, config["audio"]))
        check(seconds > 0.3, "the frames are not paced")

    # The token is spent: the port no longer listens
    try:
        with socket.create_connection(("127.0.0.1", port), timeout=5) as again:
            send(again, HELLO, token.encode())
            check(not again.recv(1), "a second viewer was let in")
    except OSError:
        pass


def main():
    host = os.path.abspath(sys.argv[1])
    with tempfile.TemporaryDirectory() as folder:
        project = os.path.join(folder, "project")
        subprocess.run([host, "--create", project, "--name", "Stream Smoke"], check=True)
        for codec in ("vp9", "h264", "av1"):
            smoke(host, project, codec)
    print("Remote play stream smoke test passed")


if __name__ == "__main__":
    main()
