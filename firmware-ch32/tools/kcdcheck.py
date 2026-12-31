#!/usr/bin/env python3
"""KCD-01 W1 首板体检的电脑端。只用标准库（Windows 需另装 pyserial）。

  python3 kcdcheck.py                 自动找串口，实时显示
  python3 kcdcheck.py --port 路径     指定串口
  python3 kcdcheck.py --ram ram.bin   解码 WCH-LinkE 读出的 RAM（从 0x20000000 起 512 字节）

运行时可输入：
  go            打开显示供电。会先要求断电量对地电阻，输入 measured 后才真正授权
  y 编号        该步骤人眼确认通过        n 编号   确认不通过
  skip 编号     标记为未安装，跳过（灯、屏、数码管、按键、编码器）
  run 编号      重跑一步                  restart  全部重来
  off           关显示供电                status   重新读取全部状态
  bl 0..255     背光亮度                  dim 0..15 数码管亮度
  q             退出
"""
import argparse
import glob
import struct
import sys
import time

VERSION = 2
STATUS = ["未开始", "进行中", "通过", "失败", "待人眼确认", "跳过"]
STEPS = {
    "lamp": ("启动指示灯", "四个灯依次亮过：CUE、PLAY、A、B（没焊的灯不亮属正常）"),
    "clock": ("8 MHz 晶振", ""),
    "vdd": ("V33 电压", ""),
    "usb": ("USB 枚举", ""),
    "check": ("上电前人工检查", ""),
    "power": ("显示供电", "现在用万用表量：V5 应为 4.6 到 5.25 V，LCD_3V3 应为 3.2 到 3.4 V，"
                        "且没有器件发烫。超出范围立即输入 off"),
    "lcd": ("屏", "红绿蓝白黑依次出现；最后外圈白框四边完整，F 正着可读，"
                 "角块左上红、右上绿、左下蓝、右下白"),
    "digits": ("数码管", "A 到 G 和小数点逐段亮、从左到右逐位亮，最后显示 01234567"),
    "keys": ("六个按键", ""),
    "encoder": ("旋钮编码器", ""),
    "lamps": ("指示灯", "CUE、PLAY、A、B 依次亮两轮，顺序和颜色正确"),
}
ORDER = list(STEPS)
WHY = {
    1: "超时", 2: "晶振没起振，已退回内部时钟；USB 可以试，但不保证",
    3: "PLL 没锁定，只有 8 MHz，USB 不可用", 4: "V33 不在 3.15 到 3.45 V",
    5: "没有 48 MHz 时钟，USB 不可用", 6: "10 秒内主机没有完成枚举",
    7: "没有授权，未打开显示供电", 8: "V33 跌落，已关断显示并锁定，复位前不再打开",
    9: "上次打开显示供电时板子复位了，疑似短路，本次不再打开", 10: "显示供电没开",
    11: "总线没有响应", 12: "上次在这一步进了异常，已跳过", 13: "人工判为不通过",
    14: "只测到一个旋转方向", 15: "没有测到转动", 16: "未安装，跳过",
}
KEYS = ["CUE", "PLAY", "TIME", "MODE", "SCREEN", "旋钮按下"]
CLOCKS = ["外部晶振", "内部时钟（晶振失效）", "内部 8 MHz（PLL 失效）"]
DISPLAY = ["关", "上电中", "开", "已锁定"]
MEASURE = """打开显示供电之前，先做对地检查：
  1. 拔掉 USB，等 10 秒放电。
  2. 量 V5 对地、LCD_3V3 对地，红表笔接电源，等读数稳定。
  3. 任何一路低于约 100 欧（经验值）就先查短路，不要继续。
  4. 没有短路，重新插上 USB。"""
# 选择字 USER[7:5]，应用手册 V2.5 表 32-4
RAM_MODES = ["192K+128K", "192K+128K", "224K+96K", "224K+96K",
             "256K+64K", "256K+64K", "128K+192K", "288K+32K"]
RESETS = [(0x04000000, "复位脚"), (0x08000000, "上电或掉电"), (0x10000000, "软件"),
          (0x20000000, "独立看门狗"), (0x40000000, "窗口看门狗"), (0x80000000, "低功耗")]


def pick(table, i):
    return table[i] if 0 <= i < len(table) else f"未知({i})"


def resets(flags):
    return "、".join(n for bit, n in RESETS if flags & bit) or "无标志"


def why(detail):
    if detail & 0x100:
        return "没测到按键：" + "、".join(k for i, k in enumerate(KEYS) if detail >> i & 1)
    return WHY.get(detail, f"代码 {detail}") if detail else ""


def step_line(index, name, status, detail):
    title, look = STEPS.get(name, (name, ""))
    extra = look if status == 4 else why(detail)
    return f"[{index}] {title}：{pick(STATUS, status)}" + (f"。{extra}" if extra else "")


def boot_line(boots, clock, hclk, flags, ram, traps):
    text = (f"启动第 {boots} 次，时钟 {pick(CLOCKS, clock)}，主频 {hclk / 1e6:g} MHz，"
            f"复位原因 {resets(flags)}，Flash+RAM 配置 {pick(RAM_MODES, ram)}")
    return text + (f"，异常 {traps} 次" if traps else "")


class Session:
    """把固件的文本行变成给人看的行，并用主机时钟估算板上时钟偏差。"""

    def __init__(self):
        self.status = {}
        self.first = None
        self.last_health = None

    def feed(self, line, now):
        kind, *f = line.strip().split(",")
        try:
            if kind == "B":
                self.first = None
                if int(f[0]) != VERSION:
                    return f"固件协议版本 {f[0]} 与脚本版本 {VERSION} 不一致，请用配套脚本"
                return boot_line(int(f[1]), int(f[2]), int(f[3]), int(f[4], 16), int(f[5]), int(f[6]))
            if kind == "S":
                index, name, status, detail = int(f[0]), f[1], int(f[2]), int(f[3])
                old = self.status.get(index)
                self.status[index] = (name, status, detail)
                return None if status == 0 or old == self.status[index] else \
                    step_line(index, name, status, detail)
            if kind == "K":
                return f"  按键 {pick(KEYS, int(f[0]))} {'按下' if int(f[1]) else '松开'}"
            if kind == "E":
                return f"  编码器 {int(f[0])}"
            if kind == "N":
                return f"  固件：{','.join(f)}"
            if kind == "T":
                return self.health(int(f[0]), int(f[1]), int(f[2]), int(f[3]), now)
        except (IndexError, ValueError):
            pass
        return f"  无法识别：{line.strip()!r}" if line.strip() else None

    def health(self, ms, vdd, display, fault, now):
        if self.first is None or ms < self.first[0]:
            self.first = (ms, now)
        text = None
        if (display, fault) != self.last_health:
            self.last_health = (display, fault)
            text = f"  显示供电 {pick(DISPLAY, display)}，V33 约 {vdd / 1000:.2f} V"
        host = now - self.first[1]
        if host >= 60:      # USB 抖动约 1 ms，60 秒窗口内约 20 ppm
            ppm = ((ms - self.first[0]) / 1000 / host - 1) * 1e6
            self.first = (ms, now)
            text = f"  板上时钟比电脑{'快' if ppm > 0 else '慢'} {abs(ppm):.0f} ppm，V33 约 {vdd / 1000:.2f} V"
        return text

    def summary(self):
        lines = [step_line(i, *self.status[i]) for i in sorted(self.status)]
        count = [sum(s[1] == n for s in self.status.values()) for n in range(len(STATUS))]
        lines.append(f"合计：通过 {count[2]}，失败 {count[3]}，待人眼确认 {count[4]}，"
                     f"跳过 {count[5]}，未完成 {count[0] + count[1]}")
        return "\n".join(lines)


# 与 bringup/report.h 的 report_t 一致
LAYOUT = struct.Struct("<IHHIIIIIiIII8B16B16H")
ANSWER_ADDRESS = 0x20000068
CORE_MAGIC, TRAP_LIMIT = 0x4B434442, 3


def auth_answer(challenge):
    """与 bringup/auth.c 的 auth_answer 一致。"""
    return (challenge ^ 0x474F4F4B) or 1


def decode_core(data):
    """bsp 保留区（0x20000000 起 40 字节），体检固件和正式固件都有。"""
    magic, boots, _ramp, _hsi, flags, traps, cause, pc, value = struct.unpack_from("<9I", data)
    if magic != CORE_MAGIC:
        return None
    out = [f"启动第 {boots} 次，复位原因 {resets(flags)}，异常计数 {traps}"]
    if traps >= TRAP_LIMIT:
        out.append("已停机：反复异常，显示供电和背光已关。断电重插、按复位键或重新烧录后恢复")
    if pc or cause:
        out.append(f"最近一次异常 mcause=0x{cause:08x} mepc=0x{pc:08x} mtval=0x{value:08x}")
    return "\n".join(out)


def decode_ram(data):
    if len(data) < 64 + LAYOUT.size:
        raise ValueError("文件太短，请从 0x20000000 读 512 字节")
    core = decode_core(data)
    v = LAYOUT.unpack_from(data, 64)
    if v[0] != 0x3144434B:
        if core:
            return core + "\n没有体检结果：当前运行的可能是正式固件"
        raise ValueError("没有找到体检结果：固件没跑起来，或读错了地址")
    if v[1] != VERSION or v[2] != LAYOUT.size:
        raise ValueError(f"结果块版本 {v[1]}、长度 {v[2]} 与脚本不符，请用配套脚本")
    uptime, _boots, _flags, hclk, vdd, encoder, _crashed, challenge, answer = v[3:12]
    clock, current, finished, display, lock, _keys, usb, ram = v[12:20]
    status, detail = v[20:36], v[36:52]
    usb_text = "已打开" if usb & 4 else "已枚举" if usb & 2 else "已启动，未枚举" if usb & 1 else "未启动"
    out = [core] if core else []
    out += [f"时钟 {pick(CLOCKS, clock)}，主频 {hclk / 1e6:g} MHz，Flash+RAM 配置 {pick(RAM_MODES, ram)}",
            f"已运行 {uptime / 1000:.1f} 秒，V33 约 {vdd / 1000:.2f} V，USB {usb_text}，"
            f"显示供电 {pick(DISPLAY, display)}，编码器 {encoder}"]
    if lock:
        out.append(why({1: 8, 2: 9}.get(lock, lock)))
    out.append("体检已跑完" if finished else f"正在第 {current} 步")
    out += [step_line(i, name, status[i], detail[i]) for i, name in enumerate(ORDER)]
    if answer:
        out.append("应答字已写入，复位后生效")
    elif display == 0 and not lock:
        out += ["", "USB 不通、又要打开显示供电时：", MEASURE,
                "  5. 断电会换口令，所以重新插上后要再读一次 RAM，用新打印出的命令：",
                f"     wlink write-mem 0x{ANSWER_ADDRESS:08x} 0x{auth_answer(challenge):08x} && wlink reset quit",
                "     若这次读取之前已经量过，直接执行上面的命令即可。只生效一次。"]
    return "\n".join(out)


def command(text):
    """把用户输入翻译成固件命令；无效时返回 None。"""
    words = text.lower().split()
    if len(words) == 1 and words[0] in ("off", "status", "restart"):
        return words[0].upper()
    table = {"y": "OK", "ok": "OK", "n": "NG", "ng": "NG", "skip": "SKIP", "run": "RUN", "bl": "BL", "dim": "DIM"}
    if len(words) == 2 and words[0] in table and words[1].isascii() and words[1].isdigit():
        return f"{table[words[0]]} {int(words[1])}"
    return None


class Gate:
    """GO 之前必须先看到检查说明，并由人输入 measured。每次授权都要重新确认。"""
    TOLD = object()

    def __init__(self):
        self.asked = False

    def filter(self, text):
        word = text.strip().lower()
        if word == "go":
            self.asked = True
            print(MEASURE)
            print("  5. 量过且没有短路，输入 measured；还没量就先拔线去量，回来重新运行本脚本。")
            return self.TOLD
        ready, self.asked = self.asked, False
        if word == "measured":
            if ready:
                return "GO"
            print("请先输入 go，按提示检查")
            return self.TOLD
        return command(text)


def find_port():
    """只认带本机序列号前缀的串口，避免误开 WCH-LinkE 自己的串口。"""
    found = sorted(glob.glob("/dev/cu.usbmodem*KCD*") + glob.glob("/dev/serial/by-id/*KCD*"))
    if len(found) > 1:
        sys.exit("找到多个串口，请用 --port 指定：\n" + "\n".join(found))
    return found[0] if found else None


class PosixPort:
    def __init__(self, path):
        import os
        import termios
        import tty
        self.os = os
        self.fd = os.open(path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        tty.setraw(self.fd, termios.TCSANOW)

    def read(self):
        import select
        if not select.select([self.fd], [], [], 0.05)[0]:
            return b""
        data = self.os.read(self.fd, 4096)
        if not data:
            raise OSError("串口已断开")
        return data

    def write(self, data):
        self.os.write(self.fd, data)


class SerialPort:
    def __init__(self, path):
        import serial
        self.port = serial.Serial(path, timeout=0.05)
        self.port.dtr = True

    def read(self):
        return self.port.read(4096)

    def write(self, data):
        self.port.write(data)


def stdin_lines():
    import queue
    import threading
    q = queue.Queue()

    def pump():
        for line in sys.stdin:
            q.put(line)
        q.put(None)
    threading.Thread(target=pump, daemon=True).start()
    return q


def live(path, log):
    session, keyboard, gate, buffer = Session(), stdin_lines(), Gate(), b""
    port = (SerialPort if sys.platform == "win32" else PosixPort)(path)
    print(f"已打开 {path}。输入 go 授权显示供电，q 退出，其余命令见 --help")
    port.write(b"\nSTATUS\n")
    while True:
        buffer += port.read()
        *lines, buffer = buffer.split(b"\n")
        for raw in lines:
            line = raw.decode("ascii", "replace")
            if log:
                log.write(f"{time.time():.3f} {line}\n")
                log.flush()
            text = session.feed(line, time.monotonic())
            if text:
                print(text, flush=True)
        while not keyboard.empty():
            typed = keyboard.get()
            if typed is None or typed.strip().lower() == "q":
                print(session.summary())
                return
            if typed.strip():
                cmd = gate.filter(typed)
                if cmd is Gate.TOLD:
                    pass
                elif cmd:
                    port.write(cmd.encode() + b"\n")
                else:
                    print("看不懂这个命令，见 --help")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port")
    ap.add_argument("--ram", metavar="文件")
    ap.add_argument("--log", metavar="文件", help="保存原始串口记录")
    ap.add_argument("--wait", type=float, default=30, help="等待串口出现的秒数")
    args = ap.parse_args()
    if args.ram:
        with open(args.ram, "rb") as f:
            try:
                print(decode_ram(f.read()))
            except ValueError as e:
                sys.exit(str(e))
        return
    path, deadline = args.port or find_port(), time.monotonic() + args.wait
    if not path:
        print("等待板子的 USB 串口出现……", flush=True)
    while not path and time.monotonic() < deadline:
        time.sleep(0.3)
        path = find_port()
    if not path:
        sys.exit("没有找到串口。USB 没枚举时，用 WCH-LinkE 读 RAM 再加 --ram 解码，见 README")
    log = open(args.log, "a", encoding="utf-8") if args.log else None
    try:
        live(path, log)
    except OSError as e:
        sys.exit(f"串口中断：{e}")
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
