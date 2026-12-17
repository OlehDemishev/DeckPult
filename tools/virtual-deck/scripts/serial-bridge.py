#!/usr/bin/env python3
"""Byte bridge between stdin/stdout and a serial device, for the DeckPult virtual deck (Python standard library only;
Node has no pseudo terminals without a native module).

  serial-bridge.py --pty         create a pseudo terminal in raw mode, print "PTY <path>" on stderr and copy bytes
                                 between it and stdin/stdout. The bridge keeps its own handle on the terminal open, so
                                 an app may open and close the path any number of times.
  serial-bridge.py --open PATH   open an existing serial device (e.g. a board's USB port, or a path from --pty) in raw
                                 mode with DTR and RTS asserted, print "OPEN <path>" and copy bytes the same way.

Ends when stdin closes. Errors: "ERROR <text>" on stderr, exit code 1."""
import errno
import fcntl
import os
import select
import struct
import sys
import termios
import tty


def write_all(fd, data):
    view = memoryview(data)
    while view:
        n = os.write(fd, view)
        view = view[n:]


def main():
    keep = None
    if sys.argv[1:] == ["--pty"]:
        fd, keep = os.openpty()
        tty.setraw(keep)
        sys.stderr.write("PTY %s\n" % os.ttyname(keep))
    elif len(sys.argv) == 3 and sys.argv[1] == "--open":
        fd = os.open(sys.argv[2], os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        tty.setraw(fd)
        try:  # assert DTR and RTS once; never toggle them (docs/LINK.md)
            lines = getattr(termios, "TIOCM_DTR", 0x002) | getattr(termios, "TIOCM_RTS", 0x004)
            fcntl.ioctl(fd, getattr(termios, "TIOCMBIS"), struct.pack("I", lines))
        except (AttributeError, OSError):
            pass  # pseudo terminals have no modem lines
        os.set_blocking(fd, True)
        sys.stderr.write("OPEN %s\n" % sys.argv[2])
    else:
        sys.stderr.write("ERROR usage: serial-bridge.py --pty | --open PATH\n")
        return 1
    sys.stderr.flush()
    stdin, stdout = sys.stdin.fileno(), sys.stdout.fileno()
    while True:
        ready, _, _ = select.select([stdin, fd], [], [])
        if fd in ready:
            try:
                data = os.read(fd, 65536)
            except OSError as error:
                if error.errno != errno.EIO:
                    raise
                data = b""
            if not data:
                sys.stderr.write("ERROR the serial device is gone\n")
                return 1
            write_all(stdout, data)
        if stdin in ready:
            data = os.read(stdin, 65536)
            if not data:
                return 0
            write_all(fd, data)


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception as error:  # report, don't dump a traceback into the byte stream
        sys.stderr.write("ERROR %s\n" % error)
        sys.exit(1)
