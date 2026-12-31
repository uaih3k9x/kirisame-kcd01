"""从标准输入读两帧 284x76 RGB565，放大 4 倍存成 PNG。"""
from pathlib import Path
import struct
import sys
import zlib

W, H, K = 284, 76, 4
out = Path(sys.argv[1])
raw = sys.stdin.buffer.read()
names = ("default.png", "lyrics.png")
if len(raw) != len(names) * W * H * 2:
    sys.exit("渲染失败，帧数据长度不对")


def chunk(tag, data):
    body = tag + data
    return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body))


for i, name in enumerate(names):
    px = struct.unpack_from(f"<{W * H}H", raw, i * W * H * 2)
    rows = b""
    for y in range(H):
        line = b"".join(
            bytes(((c >> 11) * 255 // 31, (c >> 5 & 63) * 255 // 63, (c & 31) * 255 // 31)) * K
            for c in px[y * W:(y + 1) * W])
        rows += (b"\0" + line) * K
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", W * K, H * K, 8, 2, 0, 0, 0))
    (out / name).write_bytes(png + chunk(b"IDAT", zlib.compress(rows, 9)) + chunk(b"IEND", b""))
    print(out / name)
