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


def wait_option(name, expected, timeout=5):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        p = run("show-option", "-gv", name, check=False)
        if p.returncode == 0 and p.stdout.decode().rstrip("\n") == expected:
            return
        time.sleep(0.02)
    raise RuntimeError("option %r did not become %r (got %r)" %
        (name, expected, out("show-option", "-gv", name)))


def start_wait(client_name, verbose=False, selection=None):
    cmd = list(server) + ["wait-for", "-E"]
    if verbose:
        cmd.append("-v")
    flt = "#{==:#{client},%s}" % client_name
    if selection is not None:
        flt = "#{&&:%s,#{==:#{selection},%s}}" % (flt, selection)
    cmd += ["-F", flt, "client-clipboard"]
    return subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE)


def start_refresh_wait(refresh_args, client_name, verbose=False, selection=None):
    cmd = list(server) + ["refresh-client"] + list(refresh_args) + [";"]
    cmd += ["wait-for", "-E"]
    if verbose:
        cmd.append("-v")
    flt = "#{==:#{client},%s}" % client_name
    if selection is not None:
        flt = "#{&&:%s,#{==:#{selection},%s}}" % (flt, selection)
    cmd += ["-F", flt, "client-clipboard"]
    return subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE)


def finish_proc(proc, timeout=5):
    stdout, stderr = proc.communicate(timeout=timeout)
    if proc.returncode != 0:
        raise RuntimeError("command failed (%d): %s" %
            (proc.returncode, stderr.decode()))
    return stdout.decode()


def read_line_matching(stream, prefix, timeout=5):
    end = time.monotonic() + timeout
    lines = []
    fd = stream.fileno()
    buf = bytearray()
    while time.monotonic() < end:
        r, _, _ = select.select([fd], [], [], 0.05)
        if fd in r:
            ch = os.read(fd, 1)
            if not ch:
                break
            if ch == b"\n":
                text = buf.decode(errors="replace").rstrip("\r")
                buf.clear()
                lines.append(text)
                if text.startswith(prefix):
                    return text, lines
            else:
                buf += ch
    raise RuntimeError("did not see %r in %r" % (prefix, lines))


def cleanup(procs, ptys):
    for p in procs:
        if p.poll() is None:
            p.kill()
            try:
                p.wait(timeout=2)
            except Exception:
                pass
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

procs = []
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

    # 5. wait-for -E client-clipboard with -F filter and -v output.
    drain(fd_x)
    t0 = time.monotonic()
    proc = start_refresh_wait(
        ["-t", xterm_client, "-b", "primary", "-l", "p"],
        xterm_client, verbose=True)
    procs.append(proc)
    read_until(fd_x, b"\033]52;p;?\007")
    os.write(fd_x, ("\033]52;p;%s\007" % b64("hook-ev")).encode())
    vout = finish_proc(proc)
    elapsed = time.monotonic() - t0
    assert elapsed < 2.5, ("client-clipboard wait took too long", elapsed)
    assert "event=client-clipboard\n" in vout, vout
    assert ("client=%s\n" % xterm_client) in vout, vout
    assert "selection=p\n" in vout, vout
    assert "success=1\n" in vout, vout
    assert "paste_buffer=primary\n" in vout, vout
    assert out("show-buffer", "-b", "primary") == "hook-ev"

    # Automatic buffer reply populates paste_buffer with the generated name.
    drain(fd_x)
    proc = start_refresh_wait(
        ["-t", xterm_client, "-l", "c"], xterm_client, verbose=True)
    procs.append(proc)
    read_until(fd_x, b"\033]52;c;?\007")
    os.write(fd_x, ("\033]52;c;%s\007" % b64("auto-ev")).encode())
    vout = finish_proc(proc)
    assert "selection=c\n" in vout, vout
    assert "success=1\n" in vout, vout
    pb_lines = [l.split("=", 1)[1] for l in vout.splitlines()
        if l.startswith("paste_buffer=")]
    assert len(pb_lines) == 1 and pb_lines[0].startswith("buffer"), (pb_lines, vout)
    assert out("show-buffer", "-b", pb_lines[0]) == "auto-ev"

    # Empty reply fires client-clipboard with success=1 and no paste_buffer.
    drain(fd_x)
    t0 = time.monotonic()
    proc = start_refresh_wait(
        ["-t", xterm_client, "-b", "primary", "-l", "p"],
        xterm_client, verbose=True)
    procs.append(proc)
    read_until(fd_x, b"\033]52;p;?\007")
    os.write(fd_x, b"\033]52;p;\007")
    vout = finish_proc(proc)
    elapsed = time.monotonic() - t0
    assert elapsed < 2.5, ("empty reply wait took too long", elapsed)
    assert "selection=p\n" in vout, vout
    assert "success=1\n" in vout, vout
    assert "paste_buffer=" not in vout, vout
    assert out("show-buffer", "-b", "primary") == "hook-ev"

    # 6. set-hook -g client-clipboard and set-option -g client-clipboard.
    run("set-hook", "-g", "client-clipboard",
        "set-option -gF @cbhook "
        "'#{hook}:#{hook_client}:#{hook_selection}:#{hook_success}:#{hook_paste_buffer}'")
    drain(fd_x)
    run("refresh-client", "-t", xterm_client, "-b", "primary", "-l", "p")
    read_until(fd_x, b"\033]52;p;?\007")
    os.write(fd_x, ("\033]52;p;%s\007" % b64("via-hook")).encode())
    wait_buffer("via-hook", "primary")
    wait_option("@cbhook", "client-clipboard:%s:p:1:primary" % xterm_client)
    run("set-hook", "-gu", "client-clipboard")

    run("set-option", "-g", "client-clipboard",
        "set-option -gF @cbopt "
        "'#{hook}:#{hook_client}:#{hook_selection}:#{hook_success}:#{hook_paste_buffer}'")
    drain(fd_x)
    run("refresh-client", "-t", xterm_client, "-b", "primary", "-l", "p")
    read_until(fd_x, b"\033]52;p;?\007")
    os.write(fd_x, ("\033]52;p;%s\007" % b64("via-opt")).encode())
    wait_buffer("via-opt", "primary")
    wait_option("@cbopt", "client-clipboard:%s:p:1:primary" % xterm_client)
    drain(fd_x)
    run("refresh-client", "-t", xterm_client, "-b", "primary", "-l", "p")
    read_until(fd_x, b"\033]52;p;?\007")
    os.write(fd_x, b"\033]52;p;\007")
    wait_option("@cbopt", "client-clipboard:%s:p:1:" % xterm_client)
    run("set-option", "-gu", "client-clipboard")

    # 7. Concurrent refresh-client -l calls (-b buf1 -l c and -b buf2 -l p)
    # with concurrent wait-for -E -F waiters completing out of order.
    drain(fd_x)
    run("refresh-client", "-t", xterm_client, "-b", "buf1", "-l", "c")
    read_until(fd_x, b"\033]52;c;?\007")
    run("refresh-client", "-t", xterm_client, "-b", "buf2", "-l", "p")
    read_until(fd_x, b"\033]52;p;?\007")

    proc_p = start_wait(xterm_client, selection="p")
    procs.append(proc_p)
    proc_c = start_wait(xterm_client, verbose=True, selection="c")
    procs.append(proc_c)
    end = time.monotonic() + 2.5
    while len(out("wait-for", "-E", "-l", "client-clipboard").splitlines()) < 2:
        assert time.monotonic() < end
        time.sleep(0.02)

    os.write(fd_x, ("\033]52;c;%s\007" % b64("conc-1")).encode())
    vout_c = finish_proc(proc_c)
    assert "selection=c\n" in vout_c, vout_c
    assert "success=1\n" in vout_c, vout_c
    assert "paste_buffer=buf1\n" in vout_c, vout_c
    assert proc_p.poll() is None, "p waiter woke prematurely"
    assert out("show-buffer", "-b", "buf1") == "conc-1"
    assert run("show-buffer", "-b", "buf2", check=False).returncode != 0

    os.write(fd_x, ("\033]52;p;%s\007" % b64("conc-2")).encode())
    finish_proc(proc_p)
    assert out("show-buffer", "-b", "buf2") == "conc-2"

    # 8. suspend-client (tty_stop_tty) cancels pending query and fires hook.
    pid_s, fd_s = spawn_pty("xterm-256color", ["attach-session", "-t", "refclip"])
    ptys.append((pid_s, fd_s))
    read_until(fd_s, b"\033]11;?\033\\")
    time.sleep(0.1)
    drain(fd_s)
    susp_clients = [
        c for c in out("list-clients", "-t", "refclip", "-F", "#{client_name}").splitlines()
        if c != xterm_client
    ]
    assert len(susp_clients) == 1, susp_clients
    susp_client = susp_clients[0]

    run("refresh-client", "-t", susp_client, "-b", "primary", "-l", "p")
    read_until(fd_s, b"\033]52;p;?\007")
    proc = start_wait(susp_client, verbose=True)
    procs.append(proc)
    end = time.monotonic() + 2.5
    while not out("wait-for", "-E", "-l", "client-clipboard"):
        assert time.monotonic() < end
        time.sleep(0.02)
    t0 = time.monotonic()
    run("suspend-client", "-t", susp_client)
    vout = finish_proc(proc)
    assert time.monotonic() - t0 < 2.5
    assert "selection=p\n" in vout, vout
    assert "success=0\n" in vout, vout
    assert "paste_buffer=" not in vout, vout
    run("detach-client", "-t", susp_client)
    os.close(fd_s)
    os.waitpid(pid_s, 0)
    ptys.remove((pid_s, fd_s))

    # 9. Client disconnect (server_client_lost) and detach-client (MSG_EXITING)
    # fire session-scoped client-clipboard hooks while c->session is valid.
    sess_id = out("display-message", "-t", "refclip", "-p", "#{session_id}")
    run("set-hook", "-t", "refclip", "client-clipboard",
        "set-option -gF @cbsess '#{hook}:#{hook_client}:#{hook_session}'")

    pid_d, fd_d = spawn_pty("xterm-256color", ["attach-session", "-t", "refclip"])
    ptys.append((pid_d, fd_d))
    read_until(fd_d, b"\033]11;?\033\\")
    time.sleep(0.1)
    drain(fd_d)
    disc_clients = [
        c for c in out("list-clients", "-t", "refclip", "-F", "#{client_name}").splitlines()
        if c != xterm_client
    ]
    assert len(disc_clients) == 1, disc_clients
    disc_client = disc_clients[0]

    run("refresh-client", "-t", disc_client, "-b", "primary", "-l", "p")
    read_until(fd_d, b"\033]52;p;?\007")
    proc = start_wait(disc_client, verbose=True)
    procs.append(proc)
    end = time.monotonic() + 2.5
    while not out("wait-for", "-E", "-l", "client-clipboard"):
        assert time.monotonic() < end
        time.sleep(0.02)
    t0 = time.monotonic()
    os.close(fd_d)
    os.waitpid(pid_d, 0)
    ptys.remove((pid_d, fd_d))
    vout = finish_proc(proc)
    assert time.monotonic() - t0 < 2.5
    assert "selection=p\n" in vout, vout
    assert "success=0\n" in vout, vout
    assert "paste_buffer=" not in vout, vout
    wait_option("@cbsess", "client-clipboard:%s:%s" % (disc_client, sess_id))

    pid_e, fd_e = spawn_pty("xterm-256color", ["attach-session", "-t", "refclip"])
    ptys.append((pid_e, fd_e))
    read_until(fd_e, b"\033]11;?\033\\")
    time.sleep(0.1)
    drain(fd_e)
    det_clients = [
        c for c in out("list-clients", "-t", "refclip", "-F", "#{client_name}").splitlines()
        if c != xterm_client
    ]
    assert len(det_clients) == 1, det_clients
    det_client = det_clients[0]

    run("refresh-client", "-t", det_client, "-b", "primary", "-l", "p")
    read_until(fd_e, b"\033]52;p;?\007")
    proc = start_wait(det_client, verbose=True)
    procs.append(proc)
    end = time.monotonic() + 2.5
    while not out("wait-for", "-E", "-l", "client-clipboard"):
        assert time.monotonic() < end
        time.sleep(0.02)
    t0 = time.monotonic()
    run("detach-client", "-t", det_client)
    vout = finish_proc(proc)
    assert time.monotonic() - t0 < 2.5
    assert "selection=p\n" in vout, vout
    assert "success=0\n" in vout, vout
    assert "paste_buffer=" not in vout, vout
    wait_option("@cbsess", "client-clipboard:%s:%s" % (det_client, sess_id))
    os.close(fd_e)
    os.waitpid(pid_e, 0)
    ptys.remove((pid_e, fd_e))
    run("set-hook", "-t", "refclip", "-u", "client-clipboard")

    # 10. Client without TTYC_MS fires client-clipboard on next event loop tick
    # with no OSC 52 sequence emitted.
    run("set-option", "-as", "terminal-overrides", ",vt100*:Ms@")
    run("set-option", "-as", "terminal-features", ",vt100*:clipboard@")
    pid_v, fd_v = spawn_pty("vt100", ["attach-session", "-t", "refclip"])
    ptys.append((pid_v, fd_v))
    end = time.monotonic() + 2.5
    vt_clients = []
    clients = []
    while time.monotonic() < end:
        clients = out("list-clients", "-t", "refclip",
            "-F", "#{client_name} #{client_termname}").splitlines()
        vt_clients = [c.split()[0] for c in clients if c.endswith(" vt100")]
        if vt_clients:
            break
        time.sleep(0.02)
    assert len(vt_clients) == 1, clients
    vt_client = vt_clients[0]
    drain(fd_v)

    t0 = time.monotonic()
    proc = start_refresh_wait(["-t", vt_client, "-l", "p"], vt_client, verbose=True)
    procs.append(proc)
    vout = finish_proc(proc, timeout=5)
    elapsed = time.monotonic() - t0
    assert elapsed < 2.5, ("vt100 fallback took too long", elapsed)
    assert "selection=p\n" in vout, vout
    assert "success=0\n" in vout, vout
    assert "paste_buffer=" not in vout, vout
    assert b"\033]52;" not in drain(fd_v)
    run("detach-client", "-t", vt_client)
    os.close(fd_v)
    os.waitpid(pid_v, 0)
    ptys.remove((pid_v, fd_v))

    # 11. Control-mode client fires client-clipboard immediately with its name.
    ctrl = subprocess.Popen(
        server + ["-C", "attach-session", "-t", "refclip"],
        stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    procs.append(ctrl)
    ctrl.stdin.write(b"display-message -p 'CTRL_CLIENT=#{client_name}'\n")
    ctrl.stdin.flush()
    cname_line, _ = read_line_matching(ctrl.stdout, "CTRL_CLIENT=")
    ctrl_client = cname_line.split("=", 1)[1]
    assert ctrl_client, cname_line
    read_line_matching(ctrl.stdout, "%end")

    t0 = time.monotonic()
    ctrl.stdin.write(
        b"refresh-client -l p ; wait-for -E -v "
        b"-F '#{==:#{client},#{client_name}}' client-clipboard\n")
    ctrl.stdin.flush()
    line, lines = read_line_matching(ctrl.stdout, "client=", timeout=5)
    elapsed = time.monotonic() - t0
    assert elapsed < 2.5, ("control mode took too long", elapsed, lines)
    assert line == ("client=%s" % ctrl_client), (line, ctrl_client, lines)
    _, rest = read_line_matching(ctrl.stdout, "success=", timeout=5)
    all_lines = lines + rest
    assert "event=client-clipboard" in all_lines, all_lines
    assert "selection=p" in all_lines, all_lines
    assert "success=0" in all_lines, all_lines
    assert not any(l.startswith("paste_buffer=") for l in all_lines), all_lines
    ctrl.stdin.write(b"detach-client\n")
    ctrl.stdin.flush()
    ctrl.stdin.close()
    ctrl.stdout.read()
    ctrl.stderr.read()
    ctrl.wait(timeout=3)

    # 12. Repeated queries for another selection do not starve an earlier
    # unanswered query's deadline.
    drain(fd_x)
    t0 = time.monotonic()
    run("refresh-client", "-t", xterm_client, "-b", "stale_p", "-l", "p")
    read_until(fd_x, b"\033]52;p;?\007")

    for delay, tag in ((2.0, "c1"), (1.5, "c2")):
        time.sleep(delay)
        run("refresh-client", "-t", xterm_client, "-b", "fresh_c", "-l", "c")
        read_until(fd_x, b"\033]52;c;?\007")
        proc = start_wait(xterm_client)
        procs.append(proc)
        end = time.monotonic() + 2.5
        while not out("wait-for", "-E", "-l", "client-clipboard"):
            assert time.monotonic() < end
            time.sleep(0.02)
        os.write(fd_x, ("\033]52;c;%s\007" % b64(tag)).encode())
        finish_proc(proc)
        assert out("show-buffer", "-b", "fresh_c") == tag

    proc = start_wait(xterm_client, verbose=True)
    procs.append(proc)
    vout = finish_proc(proc, timeout=5)
    elapsed = time.monotonic() - t0
    assert 4.5 <= elapsed < 6.2, ("per-query deadline starved", elapsed)
    assert "selection=p\n" in vout, vout
    assert "success=0\n" in vout, vout
    assert "paste_buffer=" not in vout, vout
    assert run("show-buffer", "-b", "stale_p", check=False).returncode != 0
    os.write(fd_x, ("\033]52;p;%s\007" % b64("late-p")).encode())
    time.sleep(0.1)
    assert run("show-buffer", "-b", "stale_p", check=False).returncode != 0
finally:
    cleanup(procs, ptys)
PY
