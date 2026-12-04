"""The host's side of ps2mcp's wire protocol, as far as checking the emulator's target needs.

ps2mcp itself is the real host (../ps2mcp, docs/ps2mcp-target.md). This is the little of the
protocol that scripts/check-system speaks to `ps2emu --target`, written from the protocol's
description so that the check needs nothing installed: HELLO, memory, RUN with the program's
files served from a folder, the events, and STOP.
"""

import os
import pathlib
import select
import socket
import struct
import time

HELLO, PING, RESET, READ, WRITE, RUN, STOP = 0x0001, 0x0002, 0x0003, 0x0101, 0x0102, 0x0201, 0x0202
FILE_OPEN, FILE_CLOSE, FILE_READ, FILE_WRITE, FILE_SEEK = 0x0401, 0x0402, 0x0403, 0x0404, 0x0405
SEQUENCE, SCREENSHOT, DISPLAY, PAD = 0x0301, 0x0601, 0x0602, 0x0801
TTY, EXIT, EXCEPTION = 0x0501, 0x0502, 0x0503
DEBUG, HELD = 0x0701, 0x0702
STATE, FLAGS, REGISTERS, CONTINUE, STEP, HALT, WATCH = range(7)  # What DEBUG asks
REPLY, EVENT = 1, 2
OK, NOT_FOUND, IO = 0, -6, -7
EE, IOP = 0, 1


class Host:
    def __init__(self, port, root, wait=120.0):
        """Connects to a target on this computer, waiting for it to start listening."""
        self.root = pathlib.Path(root).resolve()
        self.files = {}
        self.events = []
        self.last_id = 0
        deadline = time.monotonic() + wait
        while True:
            try:
                self.socket = socket.create_connection(("127.0.0.1", port))
                break
            except OSError:
                if time.monotonic() > deadline:
                    raise
                time.sleep(0.1)

    def close(self):
        self.socket.close()

    def _take(self, size):
        data = b""
        while len(data) < size:
            more = self.socket.recv(size - len(data))
            if not more:
                raise EOFError("the target closed the link")
            data += more
        return data

    def _frame(self):
        magic, kind, flags, number, length = struct.unpack("<4sHHII", self._take(16))
        if magic != b"P2MC":
            raise ValueError("not the protocol's frame")
        return kind, flags, number, self._take(length)

    def _send(self, kind, payload=b"", flags=0, number=None):
        if number is None:
            self.last_id += 1
            number = self.last_id
        self.socket.sendall(b"P2MC" + struct.pack("<HHII", kind, flags, number, len(payload))
                            + payload)
        return number

    def _serve(self, kind, number, payload):
        """Answers one of the target's requests for a file, from the folder and nowhere else."""
        def reply(status, body=b""):
            self._send(kind, struct.pack("<i", status) + body, REPLY, number)
        try:
            if kind == FILE_OPEN:
                (flags,) = struct.unpack_from("<I", payload)
                name = payload[4:].split(b"\0", 1)[0].decode().split(":", 1)[-1].lstrip("/")
                path = (self.root / name).resolve()
                if self.root not in path.parents:
                    raise PermissionError(name)
                mode = {1: os.O_RDONLY, 2: os.O_WRONLY, 3: os.O_RDWR}[flags & 3]
                mode |= os.O_APPEND if flags & 4 else 0
                mode |= os.O_CREAT if flags & 8 else 0
                mode |= os.O_TRUNC if flags & 16 else 0
                descriptor = max(self.files, default=0) + 1
                self.files[descriptor] = os.open(path, mode, 0o644)
                reply(OK, struct.pack("<i", descriptor))
            elif kind == FILE_CLOSE:
                os.close(self.files.pop(struct.unpack_from("<i", payload)[0]))
                reply(OK)
            elif kind == FILE_READ:
                descriptor, size = struct.unpack_from("<iI", payload)
                reply(OK, os.read(self.files[descriptor], size))
            elif kind == FILE_WRITE:
                (descriptor,) = struct.unpack_from("<i", payload)
                reply(OK, struct.pack("<I", os.write(self.files[descriptor], payload[4:])))
            elif kind == FILE_SEEK:
                descriptor, offset, origin = struct.unpack_from("<iiI", payload)
                reply(OK, struct.pack("<i", os.lseek(self.files[descriptor], offset, origin)))
            else:
                reply(-1)
        except FileNotFoundError:
            reply(NOT_FOUND)
        except (OSError, KeyError, struct.error):
            reply(IO)

    def _handle(self, kind, flags, number, payload):
        if flags & EVENT:
            self.events.append((kind, payload))
        elif not flags & REPLY:
            self._serve(kind, number, payload)

    def ask(self, kind, payload=b""):
        """Makes a request, and returns its reply's status and body."""
        wanted = self._send(kind, payload)
        while True:
            got, flags, number, body = self._frame()
            if flags & REPLY and number == wanted:
                return struct.unpack_from("<i", body)[0], body[4:]
            self._handle(got, flags, number, body)

    def hello(self):
        """The target's kind, its capabilities, and its identity as a dictionary."""
        status, body = self.ask(HELLO, struct.pack("<HH", 1, 0))
        if status != OK:
            raise ValueError(f"HELLO was answered {status}")
        _, _, kind, capabilities = struct.unpack_from("<HHIQ", body)
        identity = dict(line.split("=", 1) for line in body[16:].decode().splitlines())
        return kind, capabilities, identity

    def read(self, space, width, address, count):
        return self.ask(READ, struct.pack("<BBHII", space, width, 0, address, count))

    def write(self, space, width, address, data):
        count = len(data) // (width or 1)
        return self.ask(WRITE, struct.pack("<BBHII", space, width, 0, address, count) + data)

    def run(self, program, arguments=(), until=None, timeout=60.0):
        """Runs a program of the folder's until it ends, is held, prints `until`, or the time
        is up. Returns RUN's status, what was printed, and how it ended: ("exit", code),
        ("exception", cause, epc), ("held",), ("until",) or ("timeout",)."""
        self.events.clear()
        words = [f"host:{program}", *arguments]
        status, _ = self.ask(RUN, struct.pack("<BBH", 0, 0, len(words))
                             + b"".join(word.encode() + b"\0" for word in words))
        if status != OK:
            return status, "", None
        return (status, *self.wait(until, timeout))

    def wait(self, until=None, timeout=60.0):
        """Waits for the running program as `run` does. Returns what it printed meanwhile and
        how the wait ended."""
        printed = ""
        deadline = time.monotonic() + timeout
        while True:
            while self.events:
                kind, payload = self.events.pop(0)
                if kind == TTY:
                    printed += payload[4:].decode("utf-8", "replace")
                elif kind == EXIT:
                    return printed, ("exit", struct.unpack("<i", payload)[0])
                elif kind == EXCEPTION:
                    cause, epc = struct.unpack_from("<II", payload, 4)
                    return printed, ("exception", cause, epc)
                elif kind == HELD:
                    return printed, ("held",)
            if until is not None and until in printed:
                return printed, ("until",)
            if time.monotonic() > deadline:
                return printed, ("timeout",)
            if select.select([self.socket], [], [], 0.1)[0]:
                self._handle(*self._frame())

    def debug(self, what, argument=0, data=b""):
        """A DEBUG request. Returns its status, whether a program is held, the holds so far,
        and where the held program goes on from."""
        status, body = self.ask(DEBUG, struct.pack("<II", what, argument) + data)
        if status != OK:
            return status, False, 0, 0
        held, holds = struct.unpack_from("<II", body)
        return status, bool(held), holds, struct.unpack_from("<I", body, 16 + 32 * 16 + 8)[0]

    def measure(self, steps, limit=4096, interrupts_off=False):
        """Runs a sequence whose steps are already bytes. Returns its status, the steps done
        and the results' bytes."""
        status, body = self.ask(SEQUENCE, struct.pack("<BBHI", 0, 1 if interrupts_off else 0, 0,
                                                      limit) + steps)
        if len(body) < 8:
            return status, 0, b""
        done, size = struct.unpack_from("<II", body)
        return status, done, body[8:8 + size]

    def screenshot(self):
        """What's being shown: its status, width, height, format and pixels."""
        status, body = self.ask(SCREENSHOT, struct.pack("<I", 0))
        if status != OK:
            return status, 0, 0, 0, b""
        width, height, form = struct.unpack_from("<HHI", body)
        return status, width, height, form, body[8:]

    def display(self):
        """The GS's display registers: the status, which were written, how many writes, and
        the sixteen as last written."""
        status, body = self.ask(DISPLAY)
        if status != OK:
            return status, 0, 0, ()
        written, writes = struct.unpack_from("<II", body)
        return status, written, writes, struct.unpack_from("<16Q", body, 8)

    def pad(self, buttons, plugged=True, sticks=(0x80, 0x80, 0x80, 0x80)):
        """Presses the first port's controller's buttons. Returns the status, whether
        anything reads controllers, and the polls so far."""
        status, body = self.ask(PAD, struct.pack("<BBH4B", 0, 1 if plugged else 0, buttons,
                                                 *sticks))
        return (status, *struct.unpack("<II", body)) if status == OK else (status, 0, 0)

    def stop(self):
        return self.ask(STOP)[0]
