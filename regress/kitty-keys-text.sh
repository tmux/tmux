#!/bin/sh

# Preserve long associated text through Kitty and legacy keyboard encoders.

PATH=/bin:/usr/bin
TERM=screen
export PATH TERM
[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
command -v python3 >/dev/null || exit 101

python3 -B - "$TEST_TMUX" <<'PY'
import fcntl
import os
import re
import select
import signal
import struct
import subprocess
import sys
import tempfile
import termios
import time
from pathlib import Path

with tempfile.TemporaryDirectory(prefix="tmux-kitty-text-") as directory:
    root = Path(directory)
    config = root / "conf"
    config.write_text("set -s extended-keys on\n"
                      "set -g assume-paste-time 0\n"
                      "set -s escape-time 60000\n"
                      "set -as terminal-features ',xterm*:kittykeys'\n")
    tmux = [sys.argv[1], "-Ltext%d" % os.getpid(), "-f" + str(config)]
    pid = fd = None

    # Run a command against the private server.
    def run(*args, check=True):
        result = subprocess.run(tmux + list(args), capture_output=True,
                                timeout=10)
        assert not check or result.returncode == 0, (args, result.stderr)
        value = result.stdout.decode().strip()
        return value

    terminal = bytearray()

    # Drain terminal output so the attached client cannot block on redraws.
    def pump():
        while select.select([fd], [], [], 0)[0]:
            try:
                data = os.read(fd, 65536)
                if not data:
                    break
                terminal.extend(data)
            except BlockingIOError:
                break

    # Read the last keyboard push or set sequence from tmux.
    def mode():
        modes = re.findall(rb"\033\[[>=](\d+)u", terminal)
        return int(modes[-1]) if modes else 0

    # Poll observable application or client state while draining the terminal.
    def wait_for(predicate):
        deadline = time.monotonic() + 10
        while True:
            pump()
            if predicate():
                return
            assert time.monotonic() < deadline, "timed out"
            time.sleep(.01)

    # Send complete or fragmented packets without assuming PTY write sizes.
    def send(data, fragment):
        for start in range(0, len(data), fragment):
            chunk = memoryview(data)[start:start + fragment]
            while chunk:
                pump()
                if select.select([], [fd], [], 10)[1]:
                    count = os.write(fd, chunk)
                    chunk = chunk[count:]
                else:
                    raise AssertionError("terminal input blocked")

    # Capture a text event and a marker in the pane's requested format.
    def check(flags, packet, text, fragment=65536, invalid=False):
        output = root / "out"
        output.unlink(missing_ok=True)
        marker = b"x"
        expected = text.encode()
        if flags & 8:
            marker = b"\033[120u"
            expected = b"\033[0u"
            if flags & 16:
                marker = b"\033[120;;120u"
                expected = packet
        if invalid:
            expected = b""
        expected += marker
        command = ("stty raw -echo; printf '\033[>%du\033]2;ready%du\007'; "
                   "dd bs=1 count=%d 2>/dev/null >'%s'; sleep 60" %
                   (flags, index, len(expected), output))
        run("respawn-pane", "-k", command)
        wait_for(lambda: run("display-message", "-p", "#{pane_title}") ==
                 "ready%du" % index)
        client_flags = flags | 4 if flags & 9 else 5
        wait_for(lambda: mode() == client_flags)
        send(packet + b"x", fragment)
        wait_for(lambda: output.exists() and
                 output.stat().st_size == len(expected))
        actual = output.read_bytes()
        assert actual == expected, (flags, len(packet), len(expected),
                                    actual[:80], expected[:80])

    try:
        run("new-session", "-d", "-x80", "-y24", "sleep 60")
        pid, fd = os.forkpty()
        if pid == 0:
            os.environ["TERM"] = "xterm-256color"
            fcntl.ioctl(0, termios.TIOCSWINSZ,
                        struct.pack("HHHH", 24, 80, 0, 0))
            os.execv(sys.argv[1], tmux + ["attach-session"])
        os.set_blocking(fd, False)
        wait_for(lambda: mode() == 5)
        send(b"\033[?0u\033[?65;4c", 65536)

        index = 0
        texts = ["漢字" * 12, "😀" * 96, "漢字" * 256,
                 "e\u0301" * 512, "a" * 4096]
        for text in texts:
            packet = ("\033[0;;" + ":".join(str(ord(c)) for c in text) +
                      "u").encode()
            for flags in (29, 25, 1, 0):
                for fragment in (65536, 17):
                    index += 1
                    check(flags, packet, text, fragment)

        # Reject an invalid scalar after a long valid prefix as one event.
        for bad in ("27", "55296", "1114112", "4294967296", ""):
            packet = ("\033[0;;" + ":".join(["28450"] * 256 + [bad]) +
                      "u").encode()
            index += 1
            check(29, packet, "", fragment=17, invalid=True)
    finally:
        run("kill-server", check=False)
        if fd is not None:
            os.close(fd)
        if pid is not None:
            try:
                os.kill(pid, signal.SIGTERM)
            except ProcessLookupError:
                pass
            os.waitpid(pid, 0)
PY
