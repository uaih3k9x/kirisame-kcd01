#!/usr/bin/env python3
"""KCD-01 host bridge. Standard library on Windows/macOS/Linux, Python 3.9+."""
import argparse
from http.client import HTTPException
import bisect
from dataclasses import dataclass
import json
import os
from pathlib import Path
import random
import re
import select
import subprocess
import sys
import time
if sys.platform != "win32":
    import termios
    import tty
from urllib.request import Request, urlopen

MAX = 449999
MODES = ("ALL", "ONE", "RND")


def crc8(data):
    v = 0
    for b in data:
        v ^= b
        for _ in range(8):
            v = ((v << 1) ^ (7 if v & 128 else 0)) & 255
    return v


def frame(payload):
    data = payload.encode("ascii")
    if len(data) > 192 or set(data).intersection(b"@*\r\n"):
        raise ValueError("bad payload")
    return b"@" + data + b"*%02X\n" % crc8(data)


def key(line):
    m = re.fullmatch(rb"@(K,([0-9]{1,3}),([A-Z_]+))\*([0-9A-F]{2})\r?\n", line)
    if m and len(m[1]) <= 192 and int(m[2]) <= 255 and crc8(m[1]) == int(m[4], 16):
        return int(m[2]), m[3].decode()


def text_hex(s):
    return (
        s.replace("\x00", "")
        .encode()[:90]
        .decode("utf8", "ignore")
        .encode()
        .hex()
        .upper()
    )


def lyrics(text):
    offset = re.search(r"\[offset:([+-]?\d+)\]", text, re.I)
    delta = int(offset[1]) if offset else 0
    stamps = re.compile(r"\[(\d+):([0-5]\d)(?:[.:](\d{1,3}))?\]")
    out = []
    for line in text.splitlines():
        for m in stamps.finditer(line):
            ms = (
                (int(m[1]) * 60 + int(m[2])) * 1000
                + int((m[3] or "").ljust(3, "0"))
                - delta
            )
            out.append(
                ((ms * 75 + 999) // 1000, stamps.sub("", line).lstrip("\ufeff").strip())
            )
    return sorted(out, key=lambda item: item[0])


def rows(title, lines, pos):
    i = bisect.bisect_right([t for t, _ in lines], pos)
    return (title, lines[i - 1][1] if i else "", lines[i][1] if i < len(lines) else "")


@dataclass
class Track:
    title: str
    total: int
    lines: list
    path: str = ""


def local_track(path):
    path = str(Path(path).resolve(strict=True))
    sec = float(
        subprocess.check_output(
            [
                "ffprobe",
                "-v",
                "error",
                "-show_entries",
                "format=duration",
                "-of",
                "csv=p=0",
                path,
            ]
        )
    )
    if not 1 <= round(sec * 75) <= MAX:
        raise ValueError("track outside display range")
    side = Path(path).with_suffix(".lrc")
    return Track(
        Path(path).stem,
        round(sec * 75),
        lyrics(side.read_text(encoding="utf-8-sig")) if side.exists() else [],
        path,
    )


class Deck:
    def __init__(self, tracks, clock=time.monotonic):
        self.tracks, self.clock = tracks, clock
        self.index = self.pos = self.cue = 0
        self.state, self.mode = "CUE", "ALL"
        self.child = None

    def close(self):
        if self.child:
            if self.child.poll() is None:
                self.child.terminate()
                try:
                    self.child.wait(0.12)
                except subprocess.TimeoutExpired:
                    self.child.kill()
                    self.child.wait()
            self.child = None

    def start(self):
        current = self.tracks[self.index]
        if self.pos >= current.total:
            self.pos = 0
        self.state = "PAUSE"
        if current.path:
            self.child = subprocess.Popen(
                [
                    "ffplay",
                    "-nodisp",
                    "-autoexit",
                    "-loglevel",
                    "error",
                    "-ss",
                    str(self.pos / 75),
                    current.path,
                ],
                stdin=subprocess.DEVNULL,
                stdout=subprocess.DEVNULL,
            )
        self.base, self.since, self.state = self.pos, self.clock(), "PLAY"

    def change(self, step, play):
        self.close()
        self.index = (self.index + step) % len(self.tracks)
        self.pos = self.cue = 0
        self.state = "CUE"
        if play:
            self.start()

    def tick(self):
        if self.state != "PLAY":
            return
        total = self.tracks[self.index].total
        self.pos = min(total, self.base + int((self.clock() - self.since) * 75))
        if self.child:
            code = self.child.poll()
            if code is None:
                return
            if code:
                self.close()
                self.state = "STOP"
                return
        elif self.pos < total:
            return
        step = {"ALL": 1, "ONE": 0, "RND": random.randrange(len(self.tracks))}[
            self.mode
        ]
        if not step:
            self.close()
            self.pos = 0
            self.start()
        else:
            self.change(step, True)

    def command(self, action):
        self.tick()
        play = self.state == "PLAY"
        if action == "PLAY_PAUSE":
            if play:
                self.close()
                self.state = "PAUSE"
            else:
                self.start()
        elif action == "STOP":
            self.close()
            self.pos, self.state = 0, "STOP"
        elif action == "CUE":
            self.close()
            self.pos, self.state = self.cue, "CUE"
        elif action == "SET_CUE":
            self.cue = self.pos
        elif action in ("PREV", "NEXT"):
            self.change(1 if action == "NEXT" else -1, play)
        elif action == "MODE":
            self.mode = MODES[(MODES.index(self.mode) + 1) % 3]
        elif action in ("FRAME_PLUS", "FRAME_MINUS") and not play:
            self.pos = max(
                0,
                min(
                    self.tracks[self.index].total - 1,
                    self.pos + (1 if action == "FRAME_PLUS" else -1),
                ),
            )
            self.state = "PAUSE"
        else:
            return False
        return True

    def snapshot(self):
        self.tick()
        tr = self.tracks[self.index]
        return (self.index + 1, self.pos, tr.total, self.state, self.mode), rows(
            tr.title, tr.lines, self.pos
        )


class CD:
    def __init__(self, url, lines=None):
        self.url, self.lines = url.rstrip("/"), lines or []

    def request(self, op="state"):
        req = Request(
            self.url + "/api/" + op,
            data=None if op == "state" else b"{}",
            headers={"Content-Type": "application/json"},
        )
        with urlopen(req, timeout=0.18) as r:
            return json.loads(r.read(262144))

    def command(self, action):
        op = {
            "NEXT": "next",
            "PREV": "previous",
            "MODE": "mode",
            "PLAY_PAUSE": "play",
            "STOP": "stop",
        }.get(action)
        if not op:
            return False
        if op == "play" and self.request()["playback_state"] != "stopped":
            return False  # POST /play restarts a track. No pause endpoint.
        data = self.request(op)
        if op == "stop":
            return data.get("playback_state") == "stopped"
        return (
            bool(data.get("play_mode"))
            if op == "mode"
            else data.get("playback_state") == "playing"
        )

    def snapshot(self):
        data = self.request()
        if not data["has_disc"] or not data["tracks"]:
            return (0, 0, 0, "EMPTY", "ALL"), ("", "", "")
        n = data.get("current_track") or data["tracks"][0]["number"]
        track = next((t for t in data["tracks"] if t["number"] == n), None)
        if not track or not 1 <= n <= 99:
            raise ValueError("invalid track")
        state = {
            "stopped": "STOP",
            "playing": "PLAY",
            "paused": "PAUSE",
            "error": "STOP",
        }[data["playback_state"]]
        mode = {
            "sequential": "ALL",
            "repeat_all": "ALL",
            "repeat_one": "ONE",
            "shuffle": "RND",
        }[data["play_mode"]]
        pos = max(0, min(MAX, int(data["position"] * 75)))
        total = max(0, min(MAX, int((data["duration"] or track["duration"]) * 75)))
        return (n, pos, total, state, mode), rows(
            track["title"] or f"Track {n}", self.lines if n == 1 else [], pos
        )

    def close(self):
        pass


class Bridge:
    def __init__(self, deck):
        self.deck, self.buf, self.seq = deck, b"", 0
        self.prev, self.refresh, self.cache = (), 0, {}

    def ingest(self, chunk):
        for c in chunk:
            if c == 64:
                self.buf = b"@"
                continue
            if not self.buf:
                continue
            self.buf += bytes([c])
            if c == 10:
                parsed = key(self.buf)
                self.buf = b""
                if not parsed:
                    continue
                seq, action = parsed
                now = time.monotonic()
                old = self.cache.get(seq)
                if old and old[0] == action and now - old[1] < 2:
                    yield old[2]
                    continue
                try:
                    ok = action in ("TIME", "TEXT") or self.deck.command(action)
                except (
                    OSError,
                    HTTPException,
                    ValueError,
                    KeyError,
                    TypeError,
                    AttributeError,
                    OverflowError,
                ) as err:
                    print(err, file=sys.stderr)
                    ok = False
                ack = frame(f"A,{seq}," + ("OK" if ok else "ERR"))
                self.cache[seq] = (action, now, ack)
                yield ack
            elif len(self.buf) > 197:
                self.buf = b""

    def report(self):
        status, texts = self.deck.snapshot()
        yield frame("S," + str(self.seq) + "," + ",".join(map(str, status)))
        self.seq = (self.seq + 1) % 256
        now = time.monotonic()
        for i, text in enumerate(texts):
            if now >= self.refresh or not self.prev or self.prev[i] != text:
                yield frame(f"L,{i},{text_hex(text)}")
        self.prev = texts
        if now >= self.refresh:
            self.refresh = now + 2


def uart(path):
    fd = os.open(path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    tty.setraw(fd)
    attrs = termios.tcgetattr(fd)
    attrs[2] |= termios.CLOCAL | termios.CREAD
    attrs[2] &= ~getattr(termios, "CRTSCTS", 0)
    attrs[4] = attrs[5] = termios.B115200
    termios.tcsetattr(fd, termios.TCSANOW, attrs)
    return fd


def send(fd, data):
    if sys.platform == "win32":
        if fd.write(data) != len(data):
            raise OSError("Short serial write")
        return
    while data:
        if not select.select([], [fd], [], 0.3)[1]:
            raise TimeoutError("serial write blocked")
        data = data[os.write(fd, data) :]


def report_interval(cd, serial, playing):
    """Best-effort snapshot interval; timestamps are still measured at 75 Hz."""
    if cd:
        return 0.3
    return 0.01 if serial and playing else 0.1


def open_disc(path, swap):
    from cdda import LinuxDisc, MountedDisc
    if sys.platform == "win32" and re.fullmatch(r"[A-Za-z]:[\\/]?",path):
        from win_disc import WindowsDisc
        return WindowsDisc(path[:2], swap)
    return MountedDisc(path) if Path(path).is_dir() else LinuxDisc(path, swap)


def receive(source, wait):
    if sys.platform == "win32":
        source.timeout = wait
        return source.read(min(4096, source.in_waiting or 1)) or None
    if select.select([source], [], [], wait)[0]:
        return os.read(source, 4096)
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", help="serial path, otherwise stdin/stdout")
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--cd-url")
    group.add_argument("--disc", help="Linux /dev/sr0, Windows D: or mounted Audio CD directory")
    parser.add_argument(
        "--swap-cdda",
        action="store_true",
        help="swap PCM byte order on drives that need it",
    )
    group.add_argument("--audio", nargs="+")
    parser.add_argument("--lrc")
    parser.add_argument("--disc-b", help="second drive, hold MODE to switch")
    parser.add_argument("--relay", action="store_true", help="alternate at end of disc in ALL mode")
    parser.add_argument("--autoplay", action="store_true", help="start playback")
    args = parser.parse_args()
    if args.disc_b and not args.disc or args.relay and not args.disc_b:
        parser.error("--relay requires --disc-b, --disc-b requires --disc")
    if args.disc_b and Path(args.disc_b).resolve() == Path(args.disc).resolve():
        parser.error("Use different drives for A and B")
    if sys.platform == "win32" and not args.port:
        parser.error("Windows requires --port COMn")
    custom = (
        lyrics(Path(args.lrc).read_text(encoding="utf-8-sig")) if args.lrc else None
    )
    if args.disc:
        from cdda import Transport, Twin

        disc = open_disc(args.disc, args.swap_cdda)
        if custom is not None:
            disc.songs[0].lines = custom
        if args.disc_b:
            try:
                other = open_disc(args.disc_b, args.swap_cdda)
            except BaseException:
                disc.close()
                raise
            deck = Twin(disc, other, rows, args.relay)
        else:
            deck = Transport(disc, rows)
    elif args.cd_url:
        if args.autoplay:
            parser.error("CD control requires a key")
        deck = CD(args.cd_url, custom)
    else:
        tracks = (
            [local_track(p) for p in args.audio]
            if args.audio
            else [
                Track(
                    "KCD-01 · Signal Test",
                    75 * 90,
                    lyrics("[00:00]夜航\n[00:04.50]信号灯亮起\n[00:10]下一站"),
                ),
                Track("KCD-01 · Track 02", 75 * 120, []),
            ]
        )
        if len(tracks) > 99:
            parser.error("99 tracks max")
        if custom is not None:
            tracks[0].lines = custom
        deck = Deck(tracks)
    bridge = Bridge(deck)
    source, sink = (0, 1)
    try:
        if args.port:
            if sys.platform == "win32":
                import serial
                source = sink = serial.Serial(args.port, 115200, timeout=0, write_timeout=.3)
            else:
                source = sink = uart(args.port)
        if args.autoplay:
            deck.start()
        due = 0
        while True:
            data = receive(source, max(0, due - time.monotonic()))
            if data is not None:
                if not data:
                    break
                for msg in bridge.ingest(data):
                    send(sink, msg)
            if time.monotonic() >= due:
                try:
                    packets = list(bridge.report())
                except (
                    OSError,
                    HTTPException,
                    ValueError,
                    KeyError,
                    TypeError,
                    AttributeError,
                    OverflowError,
                ) as err:
                    if not args.cd_url:
                        raise
                    print("CD offline:", err, file=sys.stderr)
                    due = time.monotonic() + 1
                    continue
                for msg in packets:
                    send(sink, msg)
                period = report_interval(
                    args.cd_url, args.port, getattr(deck, "state", None) == "PLAY"
                )
                now = time.monotonic()
                # Anchor 100 Hz to monotonic deadlines; never burst to catch up.
                due = (
                    due + period
                    if period == 0.01 and due + period > now
                    else now + period
                )
    except KeyboardInterrupt:
        pass
    finally:
        deck.close()
        if args.port and source != 0:
            if sys.platform == "win32":
                source.close()
            else:
                os.close(source)


if __name__ == "__main__":
    main()
