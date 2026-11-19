#!/bin/sh

# Verify refresh-client [-b buffer-name] [-l [selection]] validation,
# selection/buffer handling, empty replies, and FIFO/out-of-order
# handling across client and pane clipboard requests.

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


def spawn_pty(term, args):
    pid, fd = os.forkpty()
    if pid == 0:
        os.environ["TERM"] = term
        fcntl.ioctl(0, termios.TIOCSWINSZ,
            struct.pack("HHHH", 24, 80, 0, 0))
        os.execv(tmux, server + args)
    os.set_blocking(fd, False)
    return pid, fd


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


def wait_buffer(expected, bufname=None, timeout=5):
    end = time.monotonic() + timeout
    args = ["show-buffer"]
    if bufname is not None:
        args += ["-b", bufname]
    while time.monotonic() < end:
        p = run(*args, check=False)
        if p.returncode == 0 and p.stdout.decode().rstrip("\n") == expected:
            return
        time.sleep(0.02)
    raise RuntimeError("buffer %r did not become %r (got %r)" %
        (bufname, expected, out(*args)))


def cleanup(ptys):
    for pid, fd in ptys:
        if fd is not None:
            try:
                os.close(fd)
            except OSError:
                pass
    run("kill-server", check=False)
    for pid, _ in ptys:
        if pid is not None:
            try:
                os.waitpid(pid, 0)
            except ChildProcessError:
                pass


run("kill-server", check=False)

ptys = []
try:
    run("new-session", "-d", "-x", "80", "-y", "24", "-s", "refclip", "cat")
    run("set-option", "-as", "terminal-features", ",xterm*:clipboard")
    run("set-option", "-s", "set-clipboard", "on")

    pid_x, fd_x = spawn_pty("xterm-256color", ["attach-session", "-t", "refclip"])
    ptys.append((pid_x, fd_x))
    read_until(fd_x, b"\033]11;?\033\\")
    time.sleep(0.1)
    drain(fd_x)

    xterm_client = out("list-clients", "-t", "refclip", "-F", "#{client_name}")
    assert xterm_client, "missing attached xterm client"

    # 1. Argument validation errors.
    for args, needle in (
        (["-b", "foo"], "-b only valid with -l"),
        (["-l", "p", "extra"], "too many arguments"),
        (["-b", "", "-l", "p"], "empty buffer name"),
        (["-l", "x"], "bad clipboard: x"),
        (["-l", "pc"], "bad clipboard: pc"),
        (["-l", "px"], "bad clipboard: px"),
        (["-l", "-"], "bad clipboard: -"),
    ):
        p = run("refresh-client", "-t", xterm_client, *args, check=False)
        assert p.returncode != 0, (args, p.returncode)
        err = p.stderr.decode()
        assert needle in err, (args, needle, err)

    p = run(b"refresh-client", b"-t", xterm_client.encode(),
        b"-b", b"\xff", b"-l", b"p", check=False)
    assert p.returncode != 0, ("invalid utf8", p.returncode)
    assert b"invalid buffer name" in p.stderr, p.stderr

    # 2. Named buffers and single selections c, p, q, s, 0, omitted-selection
    # reply, and plain -l / -l "".
    run("set-buffer", "auto-seed")
    for flag_args, expected_query, wire_sel, bufname, payload in (
        (["-b", "primary", "-l", "p"], b"\033]52;p;?\007", "p", "primary", "val-p"),
        (["-b", "secondary", "-l", "q"], b"\033]52;q;?\007", "", "secondary", "val-q"),
        (["-b", "zero", "-l", "0"], b"\033]52;0;?\007", "0", "zero", "val-0"),
    ):
        drain(fd_x)
        run("refresh-client", "-t", xterm_client, *flag_args)
        read_until(fd_x, expected_query)
        os.write(fd_x, ("\033]52;%s;%s\007" % (wire_sel, b64(payload))).encode())
        wait_buffer(payload, bufname)
        assert out("show-buffer") == "auto-seed"

    for flag_args, expected_query, wire_sel, payload in (
        (["-l", "s"], b"\033]52;s;?\007", "s", "auto-s"),
        (["-l", "c"], b"\033]52;c;?\007", "c", "auto-c"),
        (["-l"], b"\033]52;;?\007", "c", "auto-omit"),
        (["-l", ""], b"\033]52;;?\007", "", "auto-empty-arg"),
    ):
        drain(fd_x)
        run("refresh-client", "-t", xterm_client, *flag_args)
        read_until(fd_x, expected_query)
        os.write(fd_x, ("\033]52;%s;%s\033\\" %
            (wire_sel, b64(payload))).encode())
        wait_buffer(payload)

    # 3. Empty replies leave named and automatic buffers unchanged.
    for reply in (b"\033]52;p;\007", b"\033]52;;\033\\"):
        drain(fd_x)
        run("refresh-client", "-t", xterm_client, "-b", "primary", "-l", "p")
        read_until(fd_x, b"\033]52;p;?\007")
        os.write(fd_x, reply)
        time.sleep(0.1)
        assert out("show-buffer", "-b", "primary") == "val-p"
        assert out("show-buffer") == "auto-empty-arg"

    # 4. Concurrent refresh-client -l and pane INPUT_REQUEST_CLIPBOARD in strict
    # FIFO order.
    run("set-option", "-s", "get-clipboard", "request")
    with tempfile.TemporaryDirectory() as directory:
        output = os.path.join(directory, "pane-reply")

        # Order A: pane request c first, refresh-client -b primary -l p second.
        pane_expected = ("\033]52;c;%s\007" % b64("pane-A")).encode()
        with open(output, "wb"):
            pass
        drain(fd_x)
        run("respawn-window", "-k", "-t", "refclip:0",
            "stty raw -echo min 1 time 50; "
            "printf '\\033]52;c;?\\007'; "
            "dd bs=1 count=%d 2>/dev/null >%s; exec cat" %
            (len(pane_expected), shlex.quote(output)))
        read_until(fd_x, b"\033]52;c;?\007")
        run("refresh-client", "-t", xterm_client, "-b", "primary", "-l", "p")
        read_until(fd_x, b"\033]52;p;?\007")

        os.write(fd_x, ("\033]52;c;%s\007" % b64("pane-A")).encode())
        got = wait_file(output, len(pane_expected))
        assert got == pane_expected, ("Order A pane", pane_expected, got)
        assert out("show-buffer", "-b", "primary") == "val-p"

        os.write(fd_x, ("\033]52;p;%s\007" % b64("ref-A")).encode())
        wait_buffer("ref-A", "primary")

        # Order B: refresh-client -b primary -l p first, pane request c second,
        # replies arrive in matching FIFO order.
        pane_expected = ("\033]52;c;%s\007" % b64("pane-B")).encode()
        with open(output, "wb"):
            pass
        drain(fd_x)
        run("refresh-client", "-t", xterm_client, "-b", "primary", "-l", "p")
        read_until(fd_x, b"\033]52;p;?\007")
        run("respawn-window", "-k", "-t", "refclip:0",
            "stty raw -echo min 1 time 50; "
            "printf '\\033]52;c;?\\007'; "
            "dd bs=1 count=%d 2>/dev/null >%s; exec cat" %
            (len(pane_expected), shlex.quote(output)))
        read_until(fd_x, b"\033]52;c;?\007")

        os.write(fd_x, ("\033]52;p;%s\007" % b64("ref-B")).encode())
        wait_buffer("ref-B", "primary")
        os.write(fd_x, ("\033]52;c;%s\007" % b64("pane-B")).encode())
        got = wait_file(output, len(pane_expected))
        assert got == pane_expected, ("Order B pane", pane_expected, got)

        # Order C: pane request c first, refresh-client -b primary -l p second,
        # terminal sends omitted-selection replies (both satisfied in FIFO order).
        pane_expected = ("\033]52;c;%s\007" % b64("pane-C")).encode()
        with open(output, "wb"):
            pass
        drain(fd_x)
        run("respawn-window", "-k", "-t", "refclip:0",
            "stty raw -echo min 1 time 50; "
            "printf '\\033]52;c;?\\007'; "
            "dd bs=1 count=%d 2>/dev/null >%s; exec cat" %
            (len(pane_expected), shlex.quote(output)))
        read_until(fd_x, b"\033]52;c;?\007")
        run("refresh-client", "-t", xterm_client, "-b", "primary", "-l", "p")
        read_until(fd_x, b"\033]52;p;?\007")

        os.write(fd_x, ("\033]52;;%s\007" % b64("pane-C")).encode())
        got = wait_file(output, len(pane_expected))
        assert got == pane_expected, ("Order C pane", pane_expected, got)
        assert out("show-buffer", "-b", "primary") == "ref-B"

        os.write(fd_x, ("\033]52;;%s\007" % b64("ref-C")).encode())
        wait_buffer("ref-C", "primary")

        # Order D: plain refresh-client -b primary -l (clip == "") first,
        # pane request c second, both satisfied by c replies in FIFO order.
        pane_expected = ("\033]52;c;%s\007" % b64("pane-D")).encode()
        with open(output, "wb"):
            pass
        drain(fd_x)
        run("refresh-client", "-t", xterm_client, "-b", "primary", "-l")
        read_until(fd_x, b"\033]52;;?\007")
        run("respawn-window", "-k", "-t", "refclip:0",
            "stty raw -echo min 1 time 50; "
            "printf '\\033]52;c;?\\007'; "
            "dd bs=1 count=%d 2>/dev/null >%s; exec cat" %
            (len(pane_expected), shlex.quote(output)))
        read_until(fd_x, b"\033]52;c;?\007")

        os.write(fd_x, ("\033]52;c;%s\007" % b64("ref-D")).encode())
        wait_buffer("ref-D", "primary")
        os.write(fd_x, ("\033]52;c;%s\007" % b64("pane-D")).encode())
        got = wait_file(output, len(pane_expected))
        assert got == pane_expected, ("Order D pane", pane_expected, got)

        # Order E: refresh-client -b primary -l p first, pane request c second,
        # reply c arrives first (skipping earlier p) -> pane still receives c
        # and primary remains unchanged until p arrives later.
        pane_expected = ("\033]52;c;%s\007" % b64("pane-E")).encode()
        with open(output, "wb"):
            pass
        drain(fd_x)
        run("refresh-client", "-t", xterm_client, "-b", "primary", "-l", "p")
        read_until(fd_x, b"\033]52;p;?\007")
        run("respawn-window", "-k", "-t", "refclip:0",
            "stty raw -echo min 1 time 50; "
            "printf '\\033]52;c;?\\007'; "
            "dd bs=1 count=%d 2>/dev/null >%s; exec cat" %
            (len(pane_expected), shlex.quote(output)))
        read_until(fd_x, b"\033]52;c;?\007")

        os.write(fd_x, ("\033]52;c;%s\007" % b64("pane-E")).encode())
        got = wait_file(output, len(pane_expected))
        assert got == pane_expected, ("Order E pane", pane_expected, got)
        assert out("show-buffer", "-b", "primary") == "ref-D"

        os.write(fd_x, ("\033]52;p;%s\007" % b64("ref-E")).encode())
        wait_buffer("ref-E", "primary")

        # Order F: two concurrent refresh-client -l queries for p then c,
        # c replies first -> c populates buf_c while p waits intact for p.
        drain(fd_x)
        run("refresh-client", "-t", xterm_client, "-b", "buf_p", "-l", "p")
        read_until(fd_x, b"\033]52;p;?\007")
        run("refresh-client", "-t", xterm_client, "-b", "buf_c", "-l", "c")
        read_until(fd_x, b"\033]52;c;?\007")

        os.write(fd_x, ("\033]52;c;%s\007" % b64("ooo-c")).encode())
        wait_buffer("ooo-c", "buf_c")
        assert run("show-buffer", "-b", "buf_p", check=False).returncode != 0

        os.write(fd_x, ("\033]52;p;%s\007" % b64("ooo-p")).encode())
        wait_buffer("ooo-p", "buf_p")
        run("delete-buffer", "-b", "buf_p")
        run("delete-buffer", "-b", "buf_c")
finally:
    cleanup(ptys)
PY
