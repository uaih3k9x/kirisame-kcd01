import contextlib
import io
import os
import re
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import kcdcheck as k


class Decode(unittest.TestCase):
    def test_ram_block_written_by_c(self):
        data = Path(os.environ["KCD_RAM_SAMPLE"]).read_bytes()
        out = k.decode_ram(data)
        for part in ("启动第 3 次", "内部时钟", "48 MHz", "3.30 V", "已枚举", "编码器 -8",
                     "体检已跑完", "没测到按键：CUE", "显示供电 开", "256K+64K",
                     "mepc=0x00001234"):
            self.assertIn(part, out)
        self.assertNotIn("write-mem", out)              # 显示已开，不再提示授权
        off = bytearray(data)
        off[64 + 44 + 3] = 0
        self.assertIn("wlink write-mem 0x20000068 0x%08x " % k.auth_answer(0x12345678),
                      k.decode_ram(bytes(off)))
        off[20] = 3
        self.assertIn("已停机", k.decode_ram(bytes(off)))
        app_only = bytes(off[:64]) + bytes(448)
        self.assertIn("已停机", k.decode_ram(app_only))
        with self.assertRaises(ValueError):
            k.decode_ram(bytes(512))
        with self.assertRaises(ValueError):
            k.decode_ram(data[:100])

    def test_tables_match_firmware(self):
        header = (ROOT / "bringup/report.h").read_text()
        enum = re.search(r"typedef enum \{\s*WHY_NONE(.*?)WHY_KEYS_MISSING", header, re.S)[1]
        self.assertEqual(len(re.findall(r"WHY_\w+", enum)), len(k.WHY))
        main = (ROOT / "bringup/main.c").read_text()
        self.assertEqual(re.findall(r'\[STEP_\w+\]\s*=\s*\{ "(\w+)"', main), k.ORDER)
        self.assertIn(f"REPORT_VERSION = {k.VERSION}", header)
        self.assertIn("0x474f4f4bu", (ROOT / "bringup/auth.c").read_text())
        self.assertEqual(k.LAYOUT.size, 100)


class Lines(unittest.TestCase):
    def test_session(self):
        s = k.Session()
        self.assertIn("外部晶振", s.feed("B,2,1,0,48000000,0c000000,4,0", 0))
        self.assertIn("V5", s.feed("S,5,power,4,0\r", 0))
        self.assertIsNone(s.feed("S,5,power,4,0", 0))       # 重复状态不刷屏
        self.assertIn("没有授权", s.feed("S,5,power,5,7", 0))
        self.assertIn("MODE、旋钮按下", s.feed("S,8,keys,3,%d" % (0x100 | 0x28), 0))
        self.assertIn("PLAY 按下", s.feed("K,1,1", 0))
        self.assertIn("无法识别", s.feed("K,x", 0))
        self.assertIn("跳过 1", s.summary())
        self.assertIn("版本", s.feed("B,9,1,0,1,0,0,0", 0))

    def test_clock_error(self):
        s = k.Session()
        s.feed("T,1000,3300,0,0", 10.0)
        self.assertIsNone(s.feed("T,2000,3300,0,0", 11.0))
        self.assertIn("快 100 ppm", s.feed("T,101010,3300,0,0", 110.0))

    def test_commands(self):
        self.assertEqual(k.command("skip 8"), "SKIP 8")
        self.assertEqual(k.command("Y 5"), "OK 5")
        self.assertEqual(k.command("bl 128"), "BL 128")
        for bad in ("", "go", "y", "y x", "go 1", "rm 1"):
            self.assertIsNone(k.command(bad))

    def test_go_needs_measurement(self):
        with contextlib.redirect_stdout(io.StringIO()) as shown:
            g = k.Gate()
            self.assertIs(g.filter("measured"), g.TOLD)     # 没看过说明，不发
            self.assertIs(g.filter("go"), g.TOLD)
            self.assertIn("V5 对地", shown.getvalue())
            self.assertEqual(g.filter("measured"), "GO")
            self.assertIs(g.filter("measured"), g.TOLD)     # 一次确认只用一次
            g.filter("go")
            self.assertEqual(g.filter("status"), "STATUS")
            self.assertIs(g.filter("measured"), g.TOLD)


if __name__ == "__main__":
    unittest.main()
