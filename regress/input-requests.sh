#!/bin/sh

# Verify palette and clipboard payload delivery with both OSC terminators,
# fragmented replies and a separate Escape before the reply. Invalid payloads
# must leave the request pending for a subsequent valid reply. Check that
# foreground and background reports update the colours queried by a pane, that
# queued local replies stay ordered behind pending requests and flush when
# requests complete, expire, are discarded, or are cancelled across one or more
# clients, and that palette and clipboard replies do not discard each other.

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)

python3 - "$TEST_TMUX" <<'PY'
import os
import select
import shlex
import signal
import subprocess
import sys
import tempfile
import time

tmux = sys.argv[1]
label = "testA%d" % os.getpid()
server = [tmux, "-L" + label, "-f/dev/null"]

def run(*args, check=True):
    return subprocess.run(server + list(args), check=check,
        stdout=subprocess.PIPE, stderr=subprocess.PIPE)

def attach():
    pid, fd = os.forkpty()
    if pid == 0:
        os.environ["TERM"] = "xterm-256color"
        os.execl(tmux, tmux, "-L" + label, "-f/dev/null", "attach-session",
            "-t", "requests")
    os.set_blocking(fd, False)
    return pid, fd

def read_until(fd, *needles, timeout=5):
    end = time.time() + timeout
    data = b""
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], 0.05)
        if fd in r:
            try:
                chunk = os.read(fd, 4096)
            except BlockingIOError:
                chunk = b""
            if chunk == b"":
                continue
            data += chunk
            if all(needle in data for needle in needles):
                return data
    raise RuntimeError("did not see terminal requests %r in %r" %
        (needles, data))

def drain(fd):
    while True:
        r, _, _ = select.select([fd], [], [], 0.01)
        if fd not in r:
            return
        try:
            if os.read(fd, 4096) == b"":
                return
        except (BlockingIOError, OSError):
            return

def wait_file(path, length, timeout=5, interval=0.05):
    end = time.time() + timeout
    while time.time() < end:
        try:
            with open(path, "rb") as f:
                data = f.read()
            if len(data) >= length:
                return data
        except FileNotFoundError:
            pass
        time.sleep(interval)
    return b""

def respawn(command, output):
    with open(output, "wb"):
        pass
    run("respawn-window", "-k", "-t", "requests:0", command)

# Ask the terminal for a palette entry, queue DA1 behind it and record input.
def query_and_record(idx, path, count, wait=False):
    start = "stty raw -echo; "
    if wait:
        start += "printf ready; read x; printf '\\r\\033[K'; "
    return start + ("printf '\\033]4;%d;?\\033\\\\\\033[c'; "
        "dd bs=1 count=%d 2>/dev/null >%s; exec cat -v" %
        (idx, count, shlex.quote(path)))

def wait_pane(expected, context, target="requests:0"):
    end = time.monotonic() + 5
    while True:
        got = run("capture-pane", "-p", "-t", target).stdout.strip()
        if got == expected:
            return
        assert time.monotonic() < end, (context, "unexpected pane bytes", got)
        time.sleep(.01)

def cleanup(pid=None):
    if pid is not None:
        try:
            os.kill(pid, signal.SIGHUP)
        except ProcessLookupError:
            pass
    run("kill-server", check=False)
    if pid is not None:
        os.waitpid(pid, 0)

run("kill-server", check=False)
run("new-session", "-d", "-x", "80", "-y", "24", "-s", "requests",
    "sleep 60")

pid, fd = attach()
try:
    time.sleep(0.5)

    run("set-option", "-g", "assume-paste-time", "0")
    run("set-option", "-s", "escape-time", "1000")
    run("set-option", "-g", "@seen", "")
    run("bind-key", "-n", "Escape", "set-option", "-gF", "@seen",
        "#{@seen}E")
    run("set-option", "-s", "set-clipboard", "on")
    run("set-option", "-s", "get-clipboard", "request")
    expected_escapes = b""
    replies = [
        ("palette", "\\033]4;99;?\\033\\\\", b"\033]4;99;?\033\\",
            b"\033]4;99;rgb:0101/0202/0303", b"\033]4;99;invalid"),
        ("clipboard", "\\033]52;c;?\\033\\\\", b"]52;",
            b"\033]52;c;UmVxdWVzdA==", b"\033]52;c;!!!!"),
        ("clipboard-empty", "\\033]52;c;?\\033\\\\", b"]52;",
            b"\033]52;c;", b"\033]52;c"),
    ]
    with tempfile.TemporaryDirectory() as directory:
        output = os.path.join(directory, "reply")
        for name, query, needle, payload, invalid in replies:
            for prefixed in (False, True):
                for split in (False, True):
                    for terminator in (b"\007", b"\033\\"):
                        context = (name, prefixed, split, terminator)
                        # Replies to the pane use its request's ST terminator,
                        # regardless of the terminal reply's terminator.
                        expected = payload + b"\033\\"
                        respawn("stty raw -echo min 1 time 50; "
                            "printf '%s'; dd bs=1 count=%d 2>/dev/null >%s; "
                            "exec cat -v" %
                            (query, len(expected), shlex.quote(output)), output)
                        data = read_until(fd, needle)
                        assert b"?" in data, (context, "query missing", data)

                        os.write(fd, invalid + terminator)
                        time.sleep(.05)
                        with open(output, "rb") as f:
                            assert f.read() == b"", (context, "invalid payload delivered")

                        wire = (b"\033" if prefixed else b"") + payload + terminator
                        if split:
                            os.write(fd, wire[:-1])
                            time.sleep(.05)
                            with open(output, "rb") as f:
                                assert f.read() == b"", (context, "partial payload delivered")
                            os.write(fd, wire[-1:])
                        else:
                            os.write(fd, wire)
                        got = wait_file(output, len(expected))
                        assert got == expected, (context, expected, got)
                        if prefixed:
                            expected_escapes += b"E"
                        seen = run("show-option", "-gv", "@seen").stdout.strip()
                        assert seen == expected_escapes, (context, "Escape count", seen)

                        # Check that decoding did not deliver the reply twice
                        # or leak raw bytes after delivering the payload.
                        os.write(fd, b"Z")
                        wait_pane(b"Z", context)

        colour_value = 1
        for colour in (10, 11):
            for prefixed in (False, True):
                for terminator in (b"\007", b"\033\\"):
                    context = ("colour", colour, prefixed, terminator)
                    # A different colour each time prevents an earlier
                    # successful report from masking a later ignored one.
                    payload = b"\033]%d;rgb:%04x/0202/0303" % (
                        colour, colour_value * 257)
                    colour_value += 1
                    wire = (b"\033" if prefixed else b"") + payload + terminator
                    if prefixed:
                        os.write(fd, wire[:-1])
                        time.sleep(.05)
                        assert run("capture-pane", "-p").stdout.strip() == b"Z", (
                            context, "partial reply leaked")
                        os.write(fd, wire[-1:] + b"X")
                        expected_escapes += b"E"
                    else:
                        os.write(fd, wire + b"X")
                    wait_pane(b"ZX", context)
                    seen = run("show-option", "-gv", "@seen").stdout.strip()
                    assert seen == expected_escapes, (context, "Escape count", seen)

                    expected = payload + b"\033\\"
                    respawn("stty raw -echo min 1 time 50; "
                        "printf '\\033]%d;?\\033\\\\'; "
                        "dd bs=1 count=%d 2>/dev/null >%s; exec cat -v" %
                        (colour, len(expected), shlex.quote(output)), output)
                    got = wait_file(output, len(expected))
                    assert got == expected, (context, "colour not applied", got)
                    os.write(fd, b"Z")
                    wait_pane(b"Z", context)

        image_support = run("display-message", "-p",
            "#{image_support}").stdout.strip()
        da1 = b"\033[?1;2;4;52c" if image_support == b"1" else b"\033[?1;2;52c"

        # Queued local replies must stay behind an active request and flush
        # immediately on completion.
        expected = b"A\033]4;99;rgb:0101/0202/0303\033\\" + da1 + b"Z"
        respawn(query_and_record(99, output, len(expected)), output)
        read_until(fd, b"\033]4;99;?\033\\")
        run("send-keys", "-t", "requests:0", "A")
        os.write(fd, b"\033]4;99;rgb:0101/0202/0303\033\\Z")
        got = wait_file(output, len(expected))
        assert got == expected, ("queued-complete", expected, got)
        os.write(fd, b"Z")
        wait_pane(b"Z", ("queued-complete",))

        # Discarding an unmatched earlier request must flush its pane's
        # queued replies before handling a later matching reply.
        expected = b"A" + da1 + b"\033]4;99;rgb:0101/0202/0303\033\\" + da1 + b"Z"
        respawn("stty raw -echo min 1 time 50; "
            "printf '\\033]4;98;?\\033\\\\\\033[c"
            "\\033]4;99;?\\033\\\\\\033[c'; "
            "dd bs=1 count=%d 2>/dev/null >%s; exec cat -v" %
            (len(expected), shlex.quote(output)), output)
        read_until(fd, b"\033]4;99;?\033\\")
        run("send-keys", "-t", "requests:0", "A")
        os.write(fd, b"\033]4;99;rgb:0101/0202/0303\033\\Z")
        got = wait_file(output, len(expected))
        assert got == expected, ("queued-discard", expected, got)
        os.write(fd, b"Z")
        wait_pane(b"Z", ("queued-discard",))

        # An unmatched palette reply discards every palette request on this
        # client. Both panes must get their queued DA1 between the two
        # ordinary keys, before the client answers either pane's query.
        expected = b"A" + da1 + b"Z"
        second_output = os.path.join(directory, "second-reply")
        run("set-window-option", "-t", "requests:0", "synchronize-panes", "on")
        # Start both queries together so the first request cannot time
        # out while the second pane is being created.
        respawn(query_and_record(98, output, len(expected), wait=True), output)
        command = query_and_record(99, second_output, len(expected), wait=True)
        second = run("split-window", "-dP", "-F", "#{pane_id}", "-t",
            "requests:0", command).stdout.strip()
        for target in ("requests:0", second):
            wait_pane(b"ready", ("queued-unmatched", target), target)
        os.write(fd, b"\n")
        read_until(fd, b"\033]4;98;?\033\\", b"\033]4;99;?\033\\")
        run("send-keys", "-t", "requests:0", "A")
        os.write(fd, b"\033]4;97;rgb:0000/0000/0000\033\\Z")
        for path in (output, second_output):
            got = wait_file(path, len(expected))
            assert got == expected, ("queued-unmatched", path, expected, got)
        # The original replies now arrive too late. Only the key following
        # them should reach either pane.
        os.write(fd, b"\033]4;98;rgb:0101/0202/0303\033\\"
            b"\033]4;99;rgb:0404/0505/0606\033\\X")
        for target in ("requests:0", second):
            wait_pane(b"X", ("late-after-discard", target), target)
        run("kill-pane", "-t", second)
        run("set-window-option", "-u", "-t", "requests:0", "synchronize-panes")

        # When an earlier request expires while a later request is still
        # unexpired, only the newly unblocked queued reply may flush.
        expected = da1 + b"\033]4;99;rgb:0101/0202/0303\033\\" + da1
        for attempt in range(3):
            respawn("stty raw -echo min 1 time 50; "
                "printf '\\033]4;98;?\\033\\\\'; sleep 0.3; "
                "printf '\\033[c\\033]4;99;?\\033\\\\\\033[c'; "
                "dd bs=1 count=%d 2>/dev/null >%s; exec cat -v" %
                (len(expected), shlex.quote(output)), output)
            read_until(fd, b"\033]4;99;?\033\\")
            got = wait_file(output, len(da1))
            if got != da1:
                continue
            os.write(fd, b"\033]4;99;rgb:0101/0202/0303\033\\")
            got = wait_file(output, len(expected), timeout=1)
            if got == expected:
                break
        else:
            raise AssertionError(("queued-timer", expected, got))
        os.write(fd, b"Z")
        wait_pane(b"Z", ("queued-timer",))

        # Completing a later request on a second client must leave an earlier
        # pending request on the first client intact and hold the second
        # reply and trailing DA1 in-place until the first request completes;
        # detaching the second client must flush queued replies immediately.
        run("set-option", "-g", "@active", "")
        run("bind-key", "-n", "F12", "set-option", "-gF", "@active",
            "#{client_name}")
        fifo = os.path.join(directory, "fifo")
        os.mkfifo(fifo)
        def activate(client_fd, target):
            os.write(client_fd, b"\033[24~")
            end = time.monotonic() + 5
            while True:
                name = run("show-option", "-gv", "@active").stdout.strip()
                if target(name):
                    return name
                assert time.monotonic() < end, "client did not activate"
                time.sleep(.01)
                os.write(client_fd, b"\033[24~")

        pid2, fd2 = attach()
        try:
            end = time.monotonic() + 5
            while len(run("list-clients").stdout.splitlines()) < 2:
                assert time.monotonic() < end, "second client did not attach"
                time.sleep(.05)
            c1 = activate(fd, bool)
            c2 = activate(fd2, lambda n: n and n != c1)

            expected = (b"\033]4;98;rgb:0404/0505/0606\033\\" + da1 +
                b"\033]4;99;rgb:0101/0202/0303\033\\" + da1)
            for attempt in range(3):
                activate(fd, lambda n: n == c1)
                drain(fd)
                drain(fd2)
                respawn("stty raw -echo min 1 time 50; "
                    "printf '\\033]4;98;?\\033\\\\\\033[c'; read x <%s; "
                    "printf '\\033]4;99;?\\033\\\\\\033[c'; "
                    "dd bs=1 count=%d 2>/dev/null >%s; exec cat -v" %
                    (shlex.quote(fifo), len(expected), shlex.quote(output)),
                    output)
                read_until(fd, b"\033]4;98;?\033\\")

                activate(fd2, lambda n: n == c2)
                with open(fifo, "wb") as f:
                    f.write(b"\n")
                read_until(fd2, b"\033]4;99;?\033\\")

                os.write(fd2, b"\033]4;99;rgb:0101/0202/0303\033\\")
                time.sleep(.05)
                with open(output, "rb") as f:
                    got = f.read()
                if got != b"":
                    continue
                os.write(fd, b"\033]4;98;rgb:0404/0505/0606\033\\")
                got = wait_file(output, len(expected), timeout=1)
                if got == expected:
                    break
            else:
                raise AssertionError(("two-clients", expected, got))
            os.write(fd2, b"Z")
            wait_pane(b"Z", ("two-clients",))

            # The detach hook sends Z after the server handles client loss.
            # Waiting for the request timer would put DA1 after Z.
            expected = b"A" + da1 + b"Z"
            run("set-hook", "-g", "client-detached", "send-keys -t requests:0 Z")
            respawn(query_and_record(99, output, len(expected)), output)
            read_until(fd2, b"\033]4;99;?\033\\")
            run("send-keys", "-t", "requests:0", "A")
            os.kill(pid2, signal.SIGHUP)
            os.waitpid(pid2, 0)
            pid2 = None
            os.close(fd2)
            fd2 = None
            got = wait_file(output, len(expected))
            assert got == expected, ("queued-cancel", expected, got)
        finally:
            if pid2 is not None:
                try:
                    os.kill(pid2, signal.SIGHUP)
                except ProcessLookupError:
                    pass
                os.waitpid(pid2, 0)
            if fd2 is not None:
                os.close(fd2)

        # Replies only match requests of the same type, so an out-of-order
        # reply for one protocol must leave earlier requests of another type
        # pending and wait behind them in original VT-stream order.
        osc4_reply = b"\033]4;99;rgb:0101/0202/0303\033\\"
        osc52_reply = b"\033]52;c;UmVxdWVzdA==\033\\"
        cases = [
            ("osc52-then-osc4",
                "\\033]52;c;?\\033\\\\\\033]4;99;?\\033\\\\\\033[c",
                osc4_reply, osc52_reply, osc52_reply + osc4_reply + da1),
            ("osc52-da1-osc4-da1",
                "\\033]52;c;?\\033\\\\\\033[c"
                "\\033]4;99;?\\033\\\\\\033[c",
                osc4_reply, osc52_reply,
                osc52_reply + da1 + osc4_reply + da1),
            ("osc4-then-osc52",
                "\\033]4;99;?\\033\\\\\\033]52;c;?\\033\\\\\\033[c",
                osc52_reply, osc4_reply, osc4_reply + osc52_reply + da1),
        ]
        for name, seq, first_reply, second_reply, expected in cases:
            expected = b"AB" + expected + b"Z"
            respawn("stty raw -echo min 1 time 50; printf '%s'; "
                "dd bs=1 count=%d 2>/dev/null >%s; exec cat -v" %
                (seq, len(expected), shlex.quote(output)), output)
            read_until(fd, b"]52;", b"\033]4;99;?\033\\")
            run("send-keys", "-t", "requests:0", "A")
            os.write(fd, first_reply + b"B")
            got = wait_file(output, 2, interval=0.01)
            assert got == b"AB", (name, b"AB", got)
            os.write(fd, second_reply + b"Z")
            got = wait_file(output, len(expected))
            assert got == expected, (name, expected, got)
            os.write(fd, b"X")
            wait_pane(b"X", (name,))
finally:
    cleanup(pid)
    os.close(fd)
PY
