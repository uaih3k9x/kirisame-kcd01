"""新解析器对接未改动的 host/bridge.py，走伪终端。只读 host/，临时文件放系统临时目录。"""
import ctypes
import os
from pathlib import Path
import pty
import select
import subprocess
import sys
import tempfile
import time
import tty
import unittest

HOST = Path(__file__).resolve().parents[3] / "host" / "bridge.py"
ACTIONS = "PLAY_PAUSE CUE SET_CUE PREV NEXT TIME MODE TEXT FRAME_PLUS FRAME_MINUS STOP DRIVE".split()
ACK, STATE, MODE, TRACK, POS, BAD, STALE, GOOD = range(8)
PLAY, PAUSE, CUED, STOPPED = range(4)
ACCEPTED, REJECTED = 2, 3


class Compat(unittest.TestCase):
    def setUp(self):
        self.c = ctypes.CDLL(str(Path(os.environ["PANEL_LIB"]).resolve()))
        self.c.probe_key.restype = self.c.probe_row.restype = ctypes.c_char_p
        self.c.probe_reset()
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.lrc = Path(self.tmp.name) / "a.lrc"
        self.lrc.write_text("[00:00.00]鳥の詩 🌙\n[00:01.00]" + "春" * 40, encoding="utf-8")
        self.master, self.slave = pty.openpty()
        tty.setraw(self.slave)
        self.addCleanup(os.close, self.master)
        self.addCleanup(os.close, self.slave)
        self.start = time.monotonic()
        self.launch()

    def launch(self):
        self.proc = subprocess.Popen(
            [sys.executable, "-B", str(HOST), "--port", os.ttyname(self.slave), "--lrc", str(self.lrc)],
            stdin=subprocess.DEVNULL)
        self.addCleanup(self.proc.wait, 3)
        self.addCleanup(self.proc.terminate)

    def ms(self):
        return int((time.monotonic() - self.start) * 1000)

    def pump(self, done, limit=3.0):
        end = time.monotonic() + limit
        while time.monotonic() < end:
            if select.select([self.master], [], [], 0.02)[0]:
                data = os.read(self.master, 4096)
                self.c.probe_rx(data, len(data), self.ms())
            if done():
                return
        self.fail("timeout")

    def get(self, what):
        return self.c.probe_get(what)

    def press(self, name, want=ACCEPTED):
        os.write(self.master, self.c.probe_key(ACTIONS.index(name), self.ms()))
        self.pump(lambda: self.get(ACK) == want)

    def test_actions(self):
        self.pump(lambda: self.get(STATE) == CUED and self.c.probe_row(2))
        self.assertEqual(self.c.probe_row(1).decode(), "鳥の詩 🌙")
        self.assertEqual(self.c.probe_row(2).decode(), "春" * 30)
        for name in ("FRAME_PLUS", "SET_CUE", "TIME", "TEXT"):
            self.press(name)
        self.press("DRIVE", REJECTED)
        self.press("PLAY_PAUSE")
        self.pump(lambda: self.get(STATE) == PLAY and self.get(POS) > 20)
        self.press("FRAME_MINUS", REJECTED)
        self.press("CUE")
        self.pump(lambda: self.get(STATE) == CUED and self.get(POS) == 1)
        self.press("MODE")
        self.pump(lambda: self.get(MODE) == 1)
        self.press("NEXT")
        self.pump(lambda: self.get(TRACK) == 2)
        self.press("STOP")
        self.pump(lambda: self.get(STATE) == STOPPED)
        self.assertEqual((self.get(BAD), self.get(STALE)), (0, 0))

    def test_new_frames_are_ignored(self):
        """旧主机收到 R、I 帧必须无声忽略，随后的按键照常。"""
        self.pump(lambda: self.get(GOOD) > 3)
        sys.path.insert(0, str(HOST.parent))
        sys.dont_write_bytecode = True
        from bridge import frame
        os.write(self.master, frame("R,01F319") + frame("I,1,IWDG,5,1,0,0,0,0,NONE,HSE"))
        self.press("NEXT")
        self.assertIsNone(self.proc.poll())

    def test_restart(self):
        """桥进程重启后序号归零，面板须很快重新同步。"""
        self.pump(lambda: self.get(GOOD) > 3)
        self.press("PLAY_PAUSE")
        self.pump(lambda: self.get(POS) > 40)
        self.proc.terminate()
        self.proc.wait(3)
        self.launch()
        self.pump(lambda: self.get(STATE) == CUED and self.get(POS) == 0)


if __name__ == "__main__":
    unittest.main()
