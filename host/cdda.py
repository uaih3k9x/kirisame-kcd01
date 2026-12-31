"""CD-DA read-only reader and sector transport. No drive play/pause commands."""

from pathlib import Path
from dataclasses import dataclass
from collections import deque
from threading import Condition, Thread
import os, random, re, struct, sys, ctypes

if sys.platform != "win32":
    import fcntl

BYTES = 2352
SAMPLES = 588
FREQUENCY = 44100
MAX = 449999


@dataclass
class Song:
    title: str
    total: int
    lines: list


class LinuxDisc:
    # Linux uapi/linux/cdrom.h, read-only CDROM_LBA addressing.
    def __init__(self, path, swap=False):
        if not sys.platform.startswith("linux") or sys.byteorder != "little":
            raise ValueError("Use an audio CD mount directory on macOS")
        self.fd = os.open(path, os.O_RDONLY | os.O_NONBLOCK)
        self.swap = swap
        try:
            self._toc()
        except BaseException:
            self.close()
            raise

    def _toc(self):
        header = bytearray(2)
        fcntl.ioctl(self.fd, 0x5305, header)
        first, last = header
        if first != 1 or not 1 <= last <= 99:
            raise ValueError(
                "Expected a single standard audio disc starting at track 1"
            )
        self.lba = []
        for n in [*range(1, last + 1), 0xAA]:
            ent = bytearray(12)
            ent[0], ent[2] = n, 1
            fcntl.ioctl(self.fd, 0x5306, ent)
            if n != 0xAA and ent[1] & 0x40:
                raise ValueError("Mixed/data disc not supported")
            self.lba.append(struct.unpack_from("<i", ent, 4)[0])
        self.songs = [
            Song(f"TRACK {i+1:02}", b - a, [])
            for i, (a, b) in enumerate(zip(self.lba, self.lba[1:]))
        ]
        if self.lba[0] < 0 or any(not 1 <= s.total <= MAX for s in self.songs):
            raise ValueError("Invalid audio track lengths")

    def read(self, i, start, count):
        if not (1 <= count <= 16 and 0 <= start <= self.songs[i].total - count):
            raise ValueError("sector outside track")
        buf = ctypes.create_string_buffer(count * BYTES)
        request = struct.pack(
            "@iBiP", self.lba[i] + start, 1, count, ctypes.addressof(buf)
        )
        fcntl.ioctl(self.fd, 0x530E, request)
        if self.swap:
            from array import array

            a = array("h", buf.raw)
            a.byteswap()
            return a.tobytes()
        return buf.raw

    def close(self):
        os.close(self.fd)


class MountedDisc:
    """macOS audio-CD volume or a test directory of lossless CD-format tracks."""

    def __init__(self, path):
        import soundfile as sf

        def order(p):
            return [
                int(x) if x.isdigit() else x.lower() for x in re.split(r"(\d+)", p.name)
            ]

        self.files = sorted(
            [
                p
                for p in Path(path).iterdir()
                if not p.name.startswith(".")
                and p.suffix.lower() in {".aif", ".aiff", ".aifc", ".wav"}
            ],
            key=order,
        )
        if not 1 <= len(self.files) <= 99:
            raise ValueError("Expected 1..99 audio tracks")
        self.songs = []
        self.stream = None
        self.index = None
        for p in self.files:
            info = sf.info(str(p))
            if (info.samplerate, info.channels, info.subtype) != (
                FREQUENCY,
                2,
                "PCM_16",
            ) or info.frames % SAMPLES:
                raise ValueError(
                    f"{p.name}: expected stereo 44.1 kHz 16-bit whole CD frames"
                )
            if not 1 <= info.frames // SAMPLES <= MAX:
                raise ValueError("Invalid track duration")
            self.songs.append(Song(p.stem, info.frames // SAMPLES, []))

    def read(self, i, start, count):
        import soundfile as sf

        if self.index != i:
            self.close()
            self.stream = sf.SoundFile(str(self.files[i]))
            self.index = i
        if self.stream.tell() != start * SAMPLES:
            self.stream.seek(start * SAMPLES)
        return bytes(self.stream.buffer_read(count * SAMPLES, dtype="int16"))

    def close(self):
        if self.stream is not None:
            self.stream.close()
        self.stream = self.index = None


def audio_output():
    import sounddevice as sd

    return sd.RawOutputStream(
        samplerate=FREQUENCY,
        blocksize=SAMPLES,
        channels=2,
        dtype="int16",
        latency="low",
    )


class Transport:
    """A slow optical read never holds the control lock. Old seeks cannot refill a new queue."""

    def __init__(self, disc, rows, output=audio_output, stop_at_end=False):
        self.stop_at_end = stop_at_end
        self.finished = False
        self.disc, self.rows, self.output = disc, rows, output
        self.index = self.pos = self.cue = self.generation = 0
        self.state, self.mode = "CUE", "ALL"
        self.cv = Condition()
        self.queue = deque()
        self.error = None
        self.done = False
        self.workers = [
            Thread(target=f, daemon=True) for f in (self.reader, self.writer)
        ]
        for worker in self.workers:
            worker.start()

    def seek(self, i, p, state):
        self.generation += 1
        self.queue.clear()
        self.index, self.pos, self.state = i, p, state
        self.cv.notify_all()

    def reader(self):
        try:
            while True:
                with self.cv:
                    self.cv.wait_for(
                        lambda: self.done
                        or (
                            self.state in ("PLAY", "CUE", "PAUSE")
                            and len(self.queue) < 134
                            and self.pos + len(self.queue)
                            < self.disc.songs[self.index].total
                        )
                    )
                    if self.done:
                        return
                    g, i, start = (
                        self.generation,
                        self.index,
                        self.pos + len(self.queue),
                    )
                    n = min(16, self.disc.songs[i].total - start)
                try:
                    data = self.disc.read(i, start, n)
                    if len(data) != n * BYTES:
                        raise OSError("Short CD-DA read")
                except Exception as exc:
                    with self.cv:
                        if g == self.generation:
                            self.fail(exc)
                    continue
                with self.cv:
                    if g == self.generation and not self.done:
                        self.queue.extend(
                            data[a : a + BYTES] for a in range(0, len(data), BYTES)
                        )
                        self.cv.notify_all()
        finally:
            self.disc.close()

    def fail(self, exc):
        self.error = str(exc)
        self.seek(self.index, 0, "EMPTY")
        print("CD-DA:", exc, file=sys.stderr)

    def writer(self):
        try:
            while True:
                with self.cv:
                    self.cv.wait_for(
                        lambda: self.done or self.state == "PLAY" and self.queue
                    )
                    if self.done:
                        return
                with self.output() as stream:
                    while True:
                        with self.cv:
                            if self.done:
                                return
                            if self.state != "PLAY":
                                break
                            g = self.generation
                            chunk = self.queue[0] if self.queue else None
                        stream.write(chunk or bytes(BYTES))
                        with self.cv:
                            if self.done:
                                return
                            if chunk and g == self.generation:
                                self.queue.popleft()
                                self.pos += 1
                                if self.pos == self.disc.songs[self.index].total:
                                    if (self.stop_at_end and self.mode == "ALL"
                                            and self.index+1 == len(self.disc.songs)):
                                        self.finished = True
                                        self.seek(0, 0, "STOP")
                                        self.cue = 0
                                        break
                                    nxt = {
                                        "ONE": self.index,
                                        "RND": random.randrange(len(self.disc.songs)),
                                        "ALL": (self.index + 1) % len(self.disc.songs),
                                    }[self.mode]
                                    if nxt != self.index:
                                        self.cue = 0
                                    self.seek(nxt, 0, "PLAY")
                                self.cv.notify_all()
        except Exception as exc:
            with self.cv:
                self.fail(exc)

    def start(self):
        with self.cv:
            if self.error:
                return False
            self.finished = False
            self.state = "PLAY"
            self.cv.notify_all()
            return True

    def command(self, action):
        with self.cv:
            if self.error:
                return False
            self.finished = False
            i = self.index
            playing = self.state == "PLAY"
            if action == "PLAY_PAUSE":
                if playing:
                    self.seek(i, self.pos, "PAUSE")
                else:
                    self.state = "PLAY"
            elif action == "SET_CUE":
                self.cue = self.pos
            elif action == "CUE":
                self.seek(i, self.cue, "CUE")
            elif action == "STOP":
                self.seek(i, 0, "STOP")
            elif action in ("NEXT", "PREV"):
                self.cue = 0
                self.seek(
                    (i + (1 if action == "NEXT" else -1)) % len(self.disc.songs),
                    0,
                    "PLAY" if playing else "CUE",
                )
            elif action == "MODE":
                self.mode = {"ALL": "ONE", "ONE": "RND", "RND": "ALL"}[self.mode]
            elif action in ("FRAME_PLUS", "FRAME_MINUS") and not playing:
                p = max(
                    0,
                    min(
                        self.pos + (1 if action == "FRAME_PLUS" else -1),
                        self.disc.songs[i].total - 1,
                    ),
                )
                self.seek(i, p, "PAUSE")
            else:
                return False
            self.cv.notify_all()
            return True

    def snapshot(self):
        with self.cv:
            if self.error:
                return (0, 0, 0, "EMPTY", self.mode), ("READ ERROR", "", "")
            song = self.disc.songs[self.index]
            return (
                self.index + 1,
                self.pos,
                song.total,
                self.state,
                self.mode,
            ), self.rows(song.title, song.lines, self.pos)

    def close(self):
        with self.cv:
            self.done = True
            self.cv.notify_all()
        for w in self.workers:
            w.join(timeout=1)


class Twin:
    """Serial control loop owns selection. Each drive retains its own queue."""
    def __init__(self, a, b, rows, relay=False, output=audio_output):
        from contextlib import contextmanager
        from threading import Lock
        lock = Lock()

        @contextmanager
        def exclusive():
            with lock, output() as stream:
                yield stream

        self.selected = 0
        self.relay = relay
        self.decks = [Transport(d, rows, exclusive, relay) for d in (a, b)]

    @property
    def active(self):
        return self.decks[self.selected]

    @property
    def state(self):
        return self.active.state

    def start(self):
        return self.active.start()

    def command(self, action):
        if action != "DRIVE":
            return self.active.command(action)
        old = self.active
        with old.cv:
            if old.state == "PLAY":
                old.command("PLAY_PAUSE")
            old.finished = False
        self.selected ^= 1
        return True

    def snapshot(self):
        old = self.active
        with old.cv:
            if old.finished:
                old.finished = False
                target = self.decks[1-self.selected]
                with target.cv:
                    if not target.error:
                        target.seek(0, 0, "PLAY")
                        target.cue = 0
                        self.selected ^= 1
        status, text = self.active.snapshot()
        letter = "AB"[self.selected]
        return status, (letter + " / " + text[0], *text[1:])

    def close(self):
        for d in self.decks:
            d.close()
