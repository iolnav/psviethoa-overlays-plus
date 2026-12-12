"""Minimal ps5debug-NG client (TCP 744). Read-only helpers first.

Protocol: https://github.com/Pharaoh2k/ps5debug-NG/blob/master/PROTOCOL.md
"""
from __future__ import annotations

import socket
import struct

MAGIC = 0xFFAABBCC

CMD_VERSION = 0xBD000001
CMD_FW_VERSION = 0xBD000500
CMD_PROC_LIST = 0xBDAA0001
CMD_PROC_READ = 0xBDAA0002
CMD_PROC_MAPS = 0xBDAA0004
CMD_PROC_INFO = 0xBDAA000A
CMD_PROC_CALL = 0xBDAA0006
CMD_PROC_ALLOC = 0xBDAA000B
CMD_PROC_FREE = 0xBDAA000C
CMD_PROC_WRITE = 0xBDAA0003
CMD_KERN_BASE = 0xBDCC0001
CMD_KERN_READ = 0xBDCC0002
CMD_CONSOLE_NOTIFY = 0xBDDD0004
CMD_FOREGROUND = 0xBDDD0006

SUCCESS_WIRE = 0x80000000


def bitswap32(x: int) -> int:
    return ((x >> 1) & 0x55555555) | ((x << 1) & 0xAAAAAAAA)


class DbgError(RuntimeError):
    pass


class PS5Dbg:
    def __init__(self, host: str, port: int = 744, timeout: float = 15.0):
        self.s = socket.create_connection((host, port), timeout=timeout)
        self.s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)

    def close(self):
        self.s.close()

    # ---- framing ----
    def _send(self, cmd: int, body: bytes = b"", extra: bytes = b""):
        self.s.sendall(struct.pack("<III", MAGIC, cmd, len(body)) + body + extra)

    def _recv(self, n: int) -> bytes:
        buf = bytearray()
        while len(buf) < n:
            chunk = self.s.recv(min(n - len(buf), 1 << 20))
            if not chunk:
                raise DbgError("connection closed")
            buf += chunk
        return bytes(buf)

    def _status(self):
        raw = struct.unpack("<I", self._recv(4))[0]
        if raw != SUCCESS_WIRE:
            raise DbgError(f"status 0x{raw:08x} (unswapped 0x{bitswap32(raw):08x})")

    # ---- info ----
    def version(self) -> str:
        self._send(CMD_VERSION)
        n = struct.unpack("<I", self._recv(4))[0]
        return self._recv(n).decode(errors="replace")

    def fw(self) -> int:
        self._send(CMD_FW_VERSION)
        return struct.unpack("<H", self._recv(2))[0]

    def foreground(self) -> dict:
        self._send(CMD_FOREGROUND)
        self._status()
        b = self._recv(140)
        pid = struct.unpack_from("<I", b, 0)[0]
        cstr = lambda o, n: b[o:o + n].split(b"\0")[0].decode(errors="replace")
        return {"pid": pid, "titleid": cstr(4, 16), "contentid": cstr(20, 64),
                "name": cstr(84, 40), "app_ver": cstr(124, 16)}

    # ---- process ----
    def proc_list(self) -> list[tuple[int, str]]:
        self._send(CMD_PROC_LIST)
        self._status()
        n = struct.unpack("<I", self._recv(4))[0]
        out = []
        data = self._recv(36 * n)
        for i in range(n):
            name = data[i * 36:i * 36 + 32].split(b"\0")[0].decode(errors="replace")
            pid = struct.unpack_from("<i", data, i * 36 + 32)[0]
            out.append((pid, name))
        return out

    def proc_info(self, pid: int) -> dict:
        self._send(CMD_PROC_INFO, struct.pack("<I", pid))
        self._status()
        b = self._recv(188)
        cstr = lambda o, n: b[o:o + n].split(b"\0")[0].decode(errors="replace")
        return {"pid": struct.unpack_from("<I", b, 0)[0], "name": cstr(4, 40), "path": cstr(44, 64),
                "titleid": cstr(108, 16), "contentid": cstr(124, 64)}

    def proc_maps(self, pid: int) -> list[dict]:
        self._send(CMD_PROC_MAPS, struct.pack("<I", pid))
        self._status()
        n = struct.unpack("<I", self._recv(4))[0]
        data = self._recv(58 * n)
        out = []
        for i in range(n):
            o = i * 58
            name = data[o:o + 32].split(b"\0")[0].decode(errors="replace")
            start, end, off, prot = struct.unpack_from("<QQQH", data, o + 32)
            out.append({"name": name, "start": start, "end": end, "offset": off, "prot": prot})
        return out

    def proc_read(self, pid: int, addr: int, length: int) -> bytes:
        self._send(CMD_PROC_READ, struct.pack("<IQI", pid, addr, length))
        self._status()
        return self._recv(length)

    def read_big(self, pid: int, addr: int, length: int, step: int = 1 << 20) -> bytes:
        out = bytearray()
        for off in range(0, length, step):
            out += self.proc_read(pid, addr + off, min(step, length - off))
        return bytes(out)

    # ---- kernel ----
    def kern_base(self) -> int:
        self._send(CMD_KERN_BASE)
        self._status()
        return struct.unpack("<Q", self._recv(8))[0]

    def kern_read(self, addr: int, length: int) -> bytes:
        self._send(CMD_KERN_READ, struct.pack("<QI", addr, length))
        self._status()
        return self._recv(length)

    # ---- console ----
    def notify(self, text: str):
        t = text.encode()
        self._send(CMD_CONSOLE_NOTIFY, struct.pack("<II", 0, len(t)), t)
        self._status()


if __name__ == "__main__":
    import sys
    host = sys.argv[1] if len(sys.argv) > 1 else "192.168.100.249"
    d = PS5Dbg(host)
    print("version:", d.version())
    print("fw:", d.fw())
    print("foreground:", d.foreground())
    for pid, name in d.proc_list():
        print(f"{pid:6d} {name}")
