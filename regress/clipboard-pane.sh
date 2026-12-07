#!/bin/sh

# Verify pane OSC 52 query forwarding for the full cpqs01234567 selection set,
# multi-letter selections using the first valid flag, omitted-selection replies,
# invalid selections, empty payloads, and get-clipboard modes (off, buffer,
# request, both).

PATH=/bin:/usr/bin:/usr/local/bin
TERM=screen
export PATH TERM

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
command -v python3 >/dev/null || exit 101

python3 -B - "$TEST_TMUX" <<'PY'
import base64
import fcntl
import os
import select
import shlex
import struct
import subprocess
import sys
import tempfile
import termios
import time

tmux = sys.argv[1]
label = "testA%d" % os.getpid()
server = [tmux, "-L" + label, "-f/dev/null"]


def run(*args, check=True):
    p = subprocess.run(server + list(args), capture_output=True, timeout=10)
    if check and p.returncode != 0:
        raise RuntimeError("%r failed (%d): %s" %
            (args, p.returncode, p.stderr.decode()))
    return p


def out(*args):
    return run(*args).stdout.decode().rstrip("\n")


def b64(text):
    return base64.b64encode(text.encode()).decode()


def read_until(fd, needle, timeout=5):
    end = time.monotonic() + timeout
    data = b""
    while time.monotonic() < end:
        r, _, _ = select.select([fd], [], [], 0.05)
        if fd in r:
            try:
                chunk = os.read(fd, 65536)
            except BlockingIOError:
                chunk = b""
            if chunk:
                data += chunk
                if needle in data:
                    return data
    raise RuntimeError("did not see %r in %r" % (needle, data))


def drain(fd):
    data = b""
    while True:
        r, _, _ = select.select([fd], [], [], 0.02)
        if not r:
            break
        try:
            chunk = os.read(fd, 65536)
        except (BlockingIOError, OSError):
            break
        if not chunk:
            break
        data += chunk
    return data


def wait_file(path, length, timeout=5):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        try:
            with open(path, "rb") as f:
                data = f.read()
            if len(data) >= length:
                return data
        except FileNotFoundError:
            pass
        time.sleep(0.02)
    with open(path, "rb") as f:
        return f.read()


def respawn(command):
    run("respawn-window", "-k", "-t", "paneclip:0", command)


def cleanup(pid=None, fd=None):
    if fd is not None:
        try:
            os.close(fd)
        except OSError:
            pass
    run("kill-server", check=False)
    if pid is not None:
        try:
            os.waitpid(pid, 0)
        except ChildProcessError:
            pass


run("kill-server", check=False)

pid = fd = None
try:
    run("new-session", "-d", "-x", "80", "-y", "24", "-s", "paneclip", "cat")
    run("set-option", "-as", "terminal-features", ",xterm*:clipboard")
    run("set-option", "-s", "set-clipboard", "on")

    pid, fd = os.forkpty()
    if pid == 0:
        os.environ["TERM"] = "xterm-256color"
        fcntl.ioctl(0, termios.TIOCSWINSZ,
            struct.pack("HHHH", 24, 80, 0, 0))
        os.execv(tmux, server + ["attach-session", "-t", "paneclip"])

    os.set_blocking(fd, False)
    read_until(fd, b"\033]11;?\033\\")
    time.sleep(0.1)
    drain(fd)

    with tempfile.TemporaryDirectory() as directory:
        output = os.path.join(directory, "reply")

        # 1. get-clipboard off: ignore pane queries completely.
        run("set-buffer", "seed-buf")
        run("set-option", "-s", "get-clipboard", "off")
        with open(output, "wb"):
            pass
        drain(fd)
        respawn("stty raw -echo min 1 time 10; "
            "printf '\\033]52;p;?\\007'; "
            "dd bs=1 count=1 2>/dev/null >%s; exec cat" %
            shlex.quote(output))
        time.sleep(0.15)
        assert b"\033]52;" not in drain(fd)
        with open(output, "rb") as f:
            assert f.read() == b""

        # 2. get-clipboard buffer: reply from paste buffer preserving selection
        # (multi-letter pc uses first flag p); invalid x is ignored.
        run("set-option", "-s", "get-clipboard", "buffer")
        for sel, pane_esc, pane_end, reply_sel in (
            ("c", "\\007", b"\007", "c"),
            ("pc", "\\033\\\\", b"\033\\", "p"),
            ("", "\\007", b"\007", ""),
        ):
            expected = ("\033]52;%s;%s" % (reply_sel, b64("seed-buf"))).encode() + pane_end
            with open(output, "wb"):
                pass
            drain(fd)
            respawn("stty raw -echo min 1 time 50; "
                "printf '\\033]52;%s;?%s'; "
                "dd bs=1 count=%d 2>/dev/null >%s; exec cat" %
                (sel, pane_esc, len(expected), shlex.quote(output)))
            got = wait_file(output, len(expected))
            assert got == expected, ("buffer", sel, expected, got)
            assert b"\033]52;" not in drain(fd)

        with open(output, "wb"):
            pass
        respawn("stty raw -echo min 1 time 10; "
            "printf '\\033]52;x;?\\007'; "
            "dd bs=1 count=1 2>/dev/null >%s; exec cat" %
            shlex.quote(output))
        time.sleep(0.15)
        with open(output, "rb") as f:
            assert f.read() == b""

        # 3. get-clipboard request: forward full cpqs01234567 selection set,
        # use first valid flag for multi-letter pc and s0, handle empty
        # selection "" and omitted-selection replies, and verify invalid x is
        # not forwarded.
        run("set-option", "-s", "get-clipboard", "request")
        cases = [
            ("c", "\\007", b"\007", "c", "c", "c", "req-c"),
            ("p", "\\007", b"\007", "p", "p", "p", "req-p"),
            ("q", "\\007", b"\007", "q", "q", "q", "req-q"),
            ("s", "\\033\\\\", b"\033\\", "s", "s", "s", "req-s"),
            ("0", "\\007", b"\007", "0", "0", "0", "req-0"),
            ("1", "\\007", b"\007", "1", "1", "1", "req-1"),
            ("2", "\\007", b"\007", "2", "2", "2", "req-2"),
            ("3", "\\007", b"\007", "3", "3", "3", "req-3"),
            ("4", "\\007", b"\007", "4", "4", "4", "req-4"),
            ("5", "\\007", b"\007", "5", "5", "5", "req-5"),
            ("6", "\\007", b"\007", "6", "6", "6", "req-6"),
            ("7", "\\007", b"\007", "7", "7", "7", "req-7"),
            ("pc", "\\007", b"\007", "p", "p", "p", "req-pc"),
            ("s0", "\\033\\\\", b"\033\\", "s", "s", "s", "req-s0"),
            ("", "\\007", b"\007", "", "", "", "req-empty-sel"),
            ("p", "\\007", b"\007", "p", "", "p", "req-p-omitted"),
            ("s", "\\033\\\\", b"\033\\", "s", "", "s", "req-s-omitted"),
        ]
        for sel, pane_esc, pane_end, query_sel, wire_sel, reply_sel, val in cases:
            expected = ("\033]52;%s;%s" %
                (reply_sel, b64(val))).encode() + pane_end
            client_query = ("\033]52;%s;?\007" % query_sel).encode()
            with open(output, "wb"):
                pass
            drain(fd)
            respawn("stty raw -echo min 1 time 50; "
                "printf '\\033]52;%s;?%s'; "
                "dd bs=1 count=%d 2>/dev/null >%s; exec cat" %
                (sel, pane_esc, len(expected), shlex.quote(output)))
            wire = read_until(fd, client_query)
            assert client_query in wire, ("missing client query", sel, wire)
            os.write(fd, ("\033]52;%s;%s\007" %
                (wire_sel, b64(val))).encode())
            got = wait_file(output, len(expected))
            assert got == expected, ("request", sel, wire_sel, expected, got)

        drain(fd)
        with open(output, "wb"):
            pass
        respawn("stty raw -echo min 1 time 10; "
            "printf '\\033]52;x;?\\007'; "
            "dd bs=1 count=1 2>/dev/null >%s; exec cat" %
            shlex.quote(output))
        time.sleep(0.15)
        assert b"\033]52;" not in drain(fd)
        with open(output, "rb") as f:
            assert f.read() == b""

        # 4. get-clipboard both: non-empty replies add automatic paste buffers;
        # empty replies forward empty payload without altering existing buffer.
        run("set-option", "-s", "get-clipboard", "both")
        for sel, pane_esc, pane_end, wire_sel, val in (
            ("p", "\\007", b"\007", "p", "both-p"),
            ("q", "\\033\\\\", b"\033\\", "", "both-q"),
            ("c", "\\007", b"\007", "c", "both-c"),
        ):
            expected = ("\033]52;%s;%s" % (sel, b64(val))).encode() + pane_end
            client_query = ("\033]52;%s;?\007" % sel).encode()
            with open(output, "wb"):
                pass
            drain(fd)
            respawn("stty raw -echo min 1 time 50; "
                "printf '\\033]52;%s;?%s'; "
                "dd bs=1 count=%d 2>/dev/null >%s; exec cat" %
                (sel, pane_esc, len(expected), shlex.quote(output)))
            read_until(fd, client_query)
            os.write(fd, ("\033]52;%s;%s\007" %
                (wire_sel, b64(val))).encode())
            got = wait_file(output, len(expected))
            assert got == expected, ("both", sel, expected, got)
            assert out("show-buffer") == val

        for sel, pane_esc, pane_end, wire_reply in (
            ("p", "\\007", b"\007", b"\033]52;p;\007"),
            ("s", "\\033\\\\", b"\033\\", b"\033]52;;\033\\"),
        ):
            expected = ("\033]52;%s;" % sel).encode() + pane_end
            client_query = ("\033]52;%s;?\007" % sel).encode()
            with open(output, "wb"):
                pass
            drain(fd)
            respawn("stty raw -echo min 1 time 50; "
                "printf '\\033]52;%s;?%s'; "
                "dd bs=1 count=%d 2>/dev/null >%s; exec cat" %
                (sel, pane_esc, len(expected), shlex.quote(output)))
            read_until(fd, client_query)
            os.write(fd, wire_reply)
            got = wait_file(output, len(expected))
            assert got == expected, ("empty", sel, expected, got)
            assert out("show-buffer") == "both-c"

        # 5. Out-of-order pane clipboard replies: p requested before c with a
        # trailing DA1 query; c answered first, DA1 stays queued until p replies.
        run("set-option", "-s", "get-clipboard", "request")
        expected_c = ("\033]52;c;%s\007" % b64("ooo-c")).encode()
        expected_p = ("\033]52;p;%s\007" % b64("ooo-p")).encode()
        with open(output, "wb"):
            pass
        drain(fd)
        respawn("stty raw -echo min 1 time 50; "
            "printf '\\033]52;p;?\\007\\033]52;c;?\\007\\033[c'; "
            "exec cat >%s" % shlex.quote(output))
        read_until(fd, b"\033]52;c;?\007")

        os.write(fd, ("\033]52;c;%s\007" % b64("ooo-c")).encode())
        got = wait_file(output, len(expected_c))
        time.sleep(0.05)
        with open(output, "rb") as f:
            got = f.read()
        assert got == expected_c, ("ooo-c before DA1", expected_c, got)

        os.write(fd, ("\033]52;p;%s\007" % b64("ooo-p")).encode())
        end = time.monotonic() + 5
        while time.monotonic() < end:
            with open(output, "rb") as f:
                got = f.read()
            if got.startswith(expected_c + expected_p) and got.endswith(b"c"):
                break
            time.sleep(0.01)
        assert got.startswith(expected_c + expected_p), ("ooo-p", got)
        da1 = got[len(expected_c) + len(expected_p):]
        assert da1.startswith(b"\033[?1;2") and da1.endswith(b";52c"), ("DA1", da1)

        # Palette reply arriving while an earlier clipboard query is pending
        # also preserves both the clipboard request and trailing DA1 ordering.
        expected_pal = b"\033]4;99;rgb:0101/0202/0303\007"
        expected_p2 = ("\033]52;p;%s\007" % b64("pal-p")).encode()
        with open(output, "wb"):
            pass
        drain(fd)
        respawn("stty raw -echo min 1 time 50; "
            "printf '\\033]52;p;?\\007\\033]4;99;?\\007\\033[c'; "
            "exec cat >%s" % shlex.quote(output))
        read_until(fd, b"\033]4;99;?\033\\")

        os.write(fd, b"\033]4;99;rgb:0101/0202/0303\007")
        got = wait_file(output, len(expected_pal))
        time.sleep(0.05)
        with open(output, "rb") as f:
            got = f.read()
        assert got == expected_pal, ("palette before clipboard", expected_pal, got)

        os.write(fd, ("\033]52;p;%s\007" % b64("pal-p")).encode())
        end = time.monotonic() + 5
        while time.monotonic() < end:
            with open(output, "rb") as f:
                got = f.read()
            if got.startswith(expected_pal + expected_p2) and got.endswith(b"c"):
                break
            time.sleep(0.01)
        assert got.startswith(expected_pal + expected_p2), ("pal-p", got)
        da1 = got[len(expected_pal) + len(expected_p2):]
        assert da1.startswith(b"\033[?1;2") and da1.endswith(b";52c"), ("DA1-2", da1)
finally:
    cleanup(pid, fd)
PY
