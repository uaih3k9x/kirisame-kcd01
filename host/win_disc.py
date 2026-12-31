"""Read audio CDs through Windows CD-ROM class driver, no drive playback."""
import re
import struct

from cdda import BYTES, MAX, Song

READ_TOC = 0x24000
RAW_READ = 0x2403E
CDDA = 2


def parse_toc(data):
    if len(data) < 4 or data[2] != 1 or not 1 <= data[3] <= 99:
        raise ValueError("Expected tracks 1..99")
    last = data[3]
    if len(data) < 4 + 8 * (last + 1):
        raise ValueError("Incomplete TOC")
    starts = []
    for i in range(last + 1):
        _, flags, track, _, _, minute, sec, frame = struct.unpack_from(
            "8B", data, 4 + 8 * i
        )
        if track != (i+1 if i < last else 0xAA) or (i < last and flags & 4):
            raise ValueError("Mixed or nonstandard disc")
        if sec >= 60 or frame >= 75:
            raise ValueError("Invalid track address")
        starts.append((minute * 60 + sec) * 75 + frame - 150)
    if starts[0] < 0 or any(not 1 <= b-a <= MAX for a,b in zip(starts,starts[1:])):
        raise ValueError("Invalid audio track lengths")
    return starts


class WindowsDisc:
    def __init__(self, drive, swap=False):
        import win32file
        if not re.fullmatch(r"[a-zA-Z]:", drive):
            raise ValueError("Use a drive letter such as D:")
        self.swap = swap
        self.handle = win32file.CreateFile(
            "\\\\.\\" + drive, win32file.GENERIC_READ,
            win32file.FILE_SHARE_READ | win32file.FILE_SHARE_WRITE,
            None, win32file.OPEN_EXISTING, 0, None)
        self.io = win32file.DeviceIoControl
        try:
            self.lba = parse_toc(self.io(self.handle, READ_TOC, None, 804))
            self.songs = [Song(f"TRACK {i+1:02}", b-a, [])
                          for i,(a,b) in enumerate(zip(self.lba,self.lba[1:]))]
        except BaseException:
            self.close()
            raise

    def read(self, i, start, count):
        if not (1 <= count <= 16 and 0 <= start <= self.songs[i].total-count):
            raise ValueError("Sector outside track")
        # RAW_READ_INFO uses 2048-byte addressing even for 2352-byte audio.
        req = struct.pack("<qII", (self.lba[i]+start)*2048, count, CDDA)
        data = self.io(self.handle, RAW_READ, req, count*BYTES)
        if len(data) != count*BYTES:
            raise OSError("Short Windows CD-DA read")
        if self.swap:
            from array import array
            pcm = array("h",data)
            pcm.byteswap()
            return pcm.tobytes()
        return data

    def close(self):
        self.handle.Close()
