#!/bin/sh

# Verify pane OSC 52 query forwarding (cpqs01234567 selection handling,
# empty/omitted/mismatched selections, bad-query rejection with multi-char
# writes intact), serialized single-in-flight queuing with refresh-client -l
# interop, coalescing and empty-reply fallback, write-sealing, per-pane order
# preservation, queue limits, pane close and client detach cancellation, and
# 500 ms pane timeout advance.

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
import signal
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


def read_until(fd, needle, timeout=5, buf=b""):
    end = time.monotonic() + timeout
    data = buf
    if needle in data:
        return data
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


def read_for(fd, duration):
    end = time.monotonic() + duration
    data = b""
    while True:
        left = end - time.monotonic()
        if left <= 0:
            break
        r, _, _ = select.select([fd], [], [], left)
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


def wait_file(path, length, timeout=5, interval=0.02):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        try:
            with open(path, "rb") as f:
                data = f.read()
            if len(data) >= length:
                return data
        except FileNotFoundError:
            pass
        time.sleep(interval)
    with open(path, "rb") as f:
        return f.read()


def wait_pane(needle, target="paneclip:0.0", timeout=5):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if needle in out("capture-pane", "-p", "-t", target):
            return
        time.sleep(0.01)
    raise RuntimeError("did not see %r on %s: %r" %
        (needle, target, out("capture-pane", "-p", "-t", target)))


def attach():
    pid, fd = os.forkpty()
    if pid == 0:
        os.environ["TERM"] = "xterm-256color"
        fcntl.ioctl(0, termios.TIOCSWINSZ,
            struct.pack("HHHH", 24, 80, 0, 0))
        os.execv(tmux, server + ["attach-session", "-t", "paneclip"])
    os.set_blocking(fd, False)
    return pid, fd


def respawn(command, target="paneclip:0.0"):
    run("respawn-pane", "-k", "-t", target, command)


def spawn_query(seq, path=None, count=None, target="paneclip:0.0"):
    if path is not None:
        with open(path, "wb"):
            pass
    cmd = "stty raw -echo min 1 time 50; printf '%s'; " % seq
    if path is None:
        cmd += "exec cat"
    elif count is None:
        cmd += "exec cat >%s" % shlex.quote(path)
    else:
        cmd += "dd bs=1 count=%d 2>/dev/null >%s; exec cat" % (
            count, shlex.quote(path))
    respawn(cmd, target=target)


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

    pid, fd = attach()
    read_until(fd, b"\033]11;?\033\\\033[c")
    drain(fd)
    run("set-option", "-g", "assume-paste-time", "0")
    image_support = out("display-message", "-p", "#{image_support}")
    da1 = b"\033[?1;2;4;52c" if image_support == "1" else b"\033[?1;2;52c"

    with tempfile.TemporaryDirectory() as directory:
        output = os.path.join(directory, "reply")
        output2 = os.path.join(directory, "reply2")

        # 1. get-clipboard request: representative cpqs01234567 selections,
        # empty "", omitted-selection, and mismatched terminal reply
        # selections; reject invalid/multi-char queries while accepting writes.
        run("set-option", "-s", "get-clipboard", "request")
        cases = [
            ("p", "\\007", b"\007", "p", "p", "p", "req-p"),
            ("0", "\\033\\\\", b"\033\\", "0", "0", "0", "req-0"),
            ("", "\\007", b"\007", "", "", "", "req-empty-sel"),
            ("p", "\\007", b"\007", "p", "", "p", "req-p-omitted"),
            ("q", "\\007", b"\007", "q", "c", "c", "req-q-mismatch"),
        ]
        for sel, pane_esc, pane_end, query_sel, wire_sel, reply_sel, val in cases:
            expected = ("\033]52;%s;%s" %
                (reply_sel, b64(val))).encode() + pane_end
            client_query = ("\033]52;%s;?\007" % query_sel).encode()
            drain(fd)
            spawn_query("\\033]52;%s;?%s" % (sel, pane_esc), output,
                len(expected))
            read_until(fd, client_query)
            os.write(fd, ("\033]52;%s;%s\007" %
                (wire_sel, b64(val))).encode())
            got = wait_file(output, len(expected))
            assert got == expected, ("request", sel, wire_sel, expected, got)

        bad_seq = "".join("\\033]52;%s;?\\007" % s
            for s in ("x", "pc", "cc", "cx", "s0")) + "\\033[c"
        drain(fd)
        spawn_query(bad_seq, output, len(da1))
        got = wait_file(output, len(da1))
        assert got == da1, ("request bad_sel", da1, got)
        assert b"\033]52;" not in drain(fd)

        # Multi-character writes remain supported.
        drain(fd)
        respawn("printf '\\033]52;pc;%s\\007'; exec cat" % b64("multi-write"))
        read_until(fd, ("\033]52;pc;%s\007" % b64("multi-write")).encode())
        assert out("show-buffer") == "multi-write"

        # 2. Serialized single-in-flight queue across selections + DA1:
        # p requested before c with trailing DA1; c is NOT sent until p replies.
        expected_p = ("\033]52;p;%s\007" % b64("ser-p")).encode()
        expected_c = ("\033]52;c;%s\007" % b64("ser-c")).encode()
        expected_all = b"A" + expected_p + b"B" + expected_c + da1 + b"Z"
        drain(fd)
        spawn_query("\\033]52;p;?\\007\\033]52;c;?\\007\\033[cS2", output)
        wire = read_until(fd, b"\033]52;p;?\007")
        wait_pane("S2")
        wire += drain(fd)
        assert b"\033]52;c;?\007" not in wire, ("c sent before p replied", wire)

        run("send-keys", "-t", "paneclip:0.0", "A")
        os.write(fd, ("\033]52;p;%s\007B" % b64("ser-p")).encode())
        got = wait_file(output, 2 + len(expected_p), interval=0.01)
        assert got == b"A" + expected_p + b"B", ("ser-p before DA1", got)
        read_until(fd, b"\033]52;c;?\007")

        os.write(fd, ("\033]52;c;%s\007Z" % b64("ser-c")).encode())
        got = wait_file(output, len(expected_all))
        assert got == expected_all, ("ser-c", expected_all, got)

        # 3. refresh-client -l holds up queued pane query + trailing DA1 past
        # 500 ms pane timeout; pane in flight holds up refresh-client -l.
        expected_c = ("\033]52;c;%s\007" % b64("after-ref")).encode()
        drain(fd)
        run("refresh-client", "-l")
        read_until(fd, b"\033]52;;?\007")
        spawn_query("\\033]52;c;?\\007\\033[cS3A", output)
        wait_pane("S3A")
        wire = read_for(fd, 0.7)
        assert b"\033]52;c;?\007" not in wire, ("pane c sent before refresh", wire)
        with open(output, "rb") as f:
            got = f.read()
        assert got == b"", ("pane output flushed prematurely", got)

        os.write(fd, ("\033]52;;%s\007" % b64("from-refresh")).encode())
        read_until(fd, b"\033]52;c;?\007", buf=wire)
        assert out("show-buffer") == "from-refresh"
        os.write(fd, ("\033]52;c;%s\007" % b64("after-ref")).encode())
        got = wait_file(output, len(expected_c + da1))
        assert got == expected_c + da1, ("after-ref", expected_c + da1, got)

        # Pane in flight holds up refresh-client -l.
        expected_p = ("\033]52;p;%s\007" % b64("pane-first")).encode()
        drain(fd)
        spawn_query("\\033]52;p;?\\007S3B", output, len(expected_p))
        read_until(fd, b"\033]52;p;?\007")
        wait_pane("S3B")
        run("refresh-client", "-l")
        wire = drain(fd)
        assert b"\033]52;;?\007" not in wire, ("refresh sent before pane p", wire)
        os.write(fd, ("\033]52;p;%s\007" % b64("pane-first")).encode())
        assert wait_file(output, len(expected_p)) == expected_p
        read_until(fd, b"\033]52;;?\007", buf=wire)
        os.write(fd, ("\033]52;;%s\007" % b64("refresh-second")).encode())
        end = time.monotonic() + 5
        while out("show-buffer") != "refresh-second":
            assert time.monotonic() < end
            time.sleep(0.02)

        # 4. Coalescing: across panes, same-pane, and refresh-client -l +
        # get-clipboard both (single automatic paste buffer created), plus
        # empty reply forwarding fallback selection without touching buffer.
        run("set-option", "-s", "get-clipboard", "both")
        expected_coal = ("\033]52;c;%s\007" % b64("coal-panes")).encode()
        before_bufs = len(out("list-buffers").splitlines())
        pane1 = out("split-window", "-d", "-t", "paneclip:0", "-P",
            "-F", "#{pane_id}", "cat")
        drain(fd)
        spawn_query("\\033]52;c;?\\007S4A0", output, len(expected_coal))
        read_until(fd, b"\033]52;c;?\007")
        wait_pane("S4A0")
        spawn_query("\\033]52;c;?\\007S4A1", output2, len(expected_coal),
            target=pane1)
        wait_pane("S4A1", target=pane1)
        wire = drain(fd)
        assert b"\033]52;c;?\007" not in wire, ("duplicate wire query", wire)
        os.write(fd, ("\033]52;c;%s\007" % b64("coal-panes")).encode())
        assert wait_file(output, len(expected_coal)) == expected_coal
        assert wait_file(output2, len(expected_coal)) == expected_coal
        after_bufs = len(out("list-buffers").splitlines())
        assert after_bufs == before_bufs + 1, (before_bufs, after_bufs)
        assert out("show-buffer") == "coal-panes"
        run("kill-pane", "-t", pane1)

        # Same-pane back-to-back identical queries coalesce and add 1 buffer.
        expected_same = ("\033]52;c;%s\007" % b64("coal-same")).encode() * 2
        before_bufs = len(out("list-buffers").splitlines())
        drain(fd)
        spawn_query("\\033]52;c;?\\007\\033]52;c;?\\007S4B", output,
            len(expected_same))
        wire = read_until(fd, b"\033]52;c;?\007")
        wait_pane("S4B")
        wire += drain(fd)
        assert wire.count(b"\033]52;c;?\007") == 1, ("same-pane wire count", wire)
        os.write(fd, ("\033]52;c;%s\007" % b64("coal-same")).encode())
        assert wait_file(output, len(expected_same)) == expected_same
        after_bufs = len(out("list-buffers").splitlines())
        assert after_bufs == before_bufs + 1, (before_bufs, after_bufs)
        assert out("show-buffer") == "coal-same"

        # refresh-client -l (clip == "") coalesces with pane "" query,
        # shares 5s deadline, and creates only 1 automatic buffer.
        expected_rc = ("\033]52;;%s\007" % b64("coal-rc")).encode()
        before_bufs = len(out("list-buffers").splitlines())
        drain(fd)
        run("refresh-client", "-l")
        wire = read_until(fd, b"\033]52;;?\007")
        spawn_query("\\033]52;;?\\007S4C", output, len(expected_rc))
        wait_pane("S4C")
        wire += read_for(fd, 0.7)
        assert wire.count(b"\033]52;;?\007") == 1, ("rc+pane wire count", wire)
        os.write(fd, ("\033]52;;%s\007" % b64("coal-rc")).encode())
        assert wait_file(output, len(expected_rc)) == expected_rc
        after_bufs = len(out("list-buffers").splitlines())
        assert after_bufs == before_bufs + 1, (before_bufs, after_bufs)
        assert out("show-buffer") == "coal-rc"

        # Empty reply under both forwards fallback selection without altering
        # the existing paste buffer.
        expected_empty = b"\033]52;s;\033\\"
        drain(fd)
        spawn_query("\\033]52;s;?\\033\\\\", output, len(expected_empty))
        read_until(fd, b"\033]52;s;?\007")
        os.write(fd, b"\033]52;;\033\\")
        assert wait_file(output, len(expected_empty)) == expected_empty
        assert out("show-buffer") == "coal-rc"

        # 5. Write-sealing: tty_set_selection() seals in-flight head so a
        # subsequent read for the same selection does not coalesce onto it.
        run("set-option", "-s", "get-clipboard", "request")
        exp_a = ("\033]52;c;%s\007" % b64("pre-write")).encode()
        exp_b = ("\033]52;c;%s\007" % b64("post-write")).encode()
        pane1 = out("split-window", "-d", "-t", "paneclip:0", "-P",
            "-F", "#{pane_id}", "cat")
        drain(fd)
        spawn_query("\\033]52;c;?\\007S5A", output, len(exp_a))
        read_until(fd, b"\033]52;c;?\007")
        wait_pane("S5A")
        run("set-buffer", "-w", "sealed-write")
        read_until(fd, ("\033]52;;%s\007" % b64("sealed-write")).encode())
        spawn_query("\\033]52;c;?\\007S5B", output2, len(exp_b), target=pane1)
        wait_pane("S5B", target=pane1)
        wire = drain(fd)
        assert b"\033]52;c;?\007" not in wire, ("read coalesced across write", wire)

        os.write(fd, ("\033]52;c;%s\007" % b64("pre-write")).encode())
        assert wait_file(output, len(exp_a)) == exp_a
        with open(output2, "rb") as f:
            assert f.read() == b""
        read_until(fd, b"\033]52;c;?\007", buf=wire)
        os.write(fd, ("\033]52;c;%s\007" % b64("post-write")).encode())
        assert wait_file(output2, len(exp_b)) == exp_b
        run("kill-pane", "-t", pane1)

        # 6. Per-pane order preservation: c, p, c and c, DA1, c must not
        # coalesce across intervening requests.
        e1 = ("\033]52;c;%s\007" % b64("cpc-1")).encode()
        e2 = ("\033]52;p;%s\007" % b64("cpc-2")).encode()
        e3 = ("\033]52;c;%s\007" % b64("cpc-3")).encode()
        drain(fd)
        spawn_query("\\033]52;c;?\\007\\033]52;p;?\\007\\033]52;c;?\\007",
            output, len(e1 + e2 + e3))
        wire = read_until(fd, b"\033]52;c;?\007")
        wire += read_for(fd, 0.1)
        assert b"\033]52;p;?\007" not in wire
        os.write(fd, ("\033]52;c;%s\007" % b64("cpc-1")).encode())
        assert wait_file(output, len(e1)) == e1
        wire = read_until(fd, b"\033]52;p;?\007", buf=wire)
        assert b"\033]52;c;?\007" not in wire[wire.index(b"\033]52;p;?\007"):]
        os.write(fd, ("\033]52;p;%s\007" % b64("cpc-2")).encode())
        assert wait_file(output, len(e1 + e2)) == e1 + e2
        read_until(fd, b"\033]52;c;?\007")
        os.write(fd, ("\033]52;c;%s\007" % b64("cpc-3")).encode())
        assert wait_file(output, len(e1 + e2 + e3)) == e1 + e2 + e3

        # c, DA1, c: DA1 stays between first c and second c.
        c1 = ("\033]52;c;%s\007" % b64("cdac-1")).encode()
        c2 = ("\033]52;c;%s\007" % b64("cdac-2")).encode()
        drain(fd)
        spawn_query("\\033]52;c;?\\007\\033[c\\033]52;c;?\\007", output)
        wire = read_until(fd, b"\033]52;c;?\007")
        wire += read_for(fd, 0.1)
        assert wire.count(b"\033]52;c;?\007") == 1, wire
        os.write(fd, ("\033]52;c;%s\007" % b64("cdac-1")).encode())
        assert wait_file(output, len(c1 + da1)) == c1 + da1
        read_until(fd, b"\033]52;c;?\007")
        os.write(fd, ("\033]52;c;%s\007" % b64("cdac-2")).encode())
        assert wait_file(output, len(c1 + da1 + c2)) == c1 + da1 + c2

        # 7. Queue limit of 10: 11th non-coalescing pane query is dropped
        # without being added to ictx->requests, so trailing DA1 flushes right
        # after the 10th query completes.
        drain(fd)
        sels = ["c", "p"] * 5 + ["c"]
        seq = "".join("\\033]52;%s;?\\007" % s for s in sels) + "\\033[c"
        spawn_query(seq, output)
        expected_total = b""
        for i, s in enumerate(sels[:10]):
            qbytes = ("\033]52;%s;?\007" % s).encode()
            read_until(fd, qbytes)
            val = "lim-%d" % i
            os.write(fd, ("\033]52;%s;%s\007" % (s, b64(val))).encode())
            expected_total += ("\033]52;%s;%s\007" % (s, b64(val))).encode()
            if i < 9:
                assert wait_file(output, len(expected_total)) == expected_total
        assert b"\033]52;" not in read_for(fd, 0.12), "11th query was sent"
        got = wait_file(output, len(expected_total + da1))
        assert got == expected_total + da1, got

        # 8. Pane close while head query is in flight: abandoned head stays
        # active until reply/timeout so a queued pane query is not sent early.
        expected_b = ("\033]52;c;%s\007" % b64("after-close")).encode()
        pane1 = out("split-window", "-d", "-t", "paneclip:0", "-P",
            "-F", "#{pane_id}", "cat")
        drain(fd)
        spawn_query("\\033]52;p;?\\007S8A", target=pane1)
        read_until(fd, b"\033]52;p;?\007")
        wait_pane("S8A", target=pane1)
        run("kill-pane", "-t", pane1)
        spawn_query("\\033]52;c;?\\007S8B", output, len(expected_b))
        wait_pane("S8B")
        wire = drain(fd)
        assert b"\033]52;c;?\007" not in wire, ("sent c before head p replied", wire)
        os.write(fd, ("\033]52;p;%s\007" % b64("orphaned")).encode())
        read_until(fd, b"\033]52;c;?\007", buf=wire)
        os.write(fd, ("\033]52;c;%s\007" % b64("after-close")).encode())
        assert wait_file(output, len(expected_b)) == expected_b

        # 9. Client detach cancels an in-flight pane clipboard query and
        # flushes trailing DA1 before the client-detached hook runs.
        run("set-option", "-g", "@active", "")
        run("bind-key", "-n", "F12", "set-option", "-gF", "@active",
            "#{client_name}")
        pid2, fd2 = attach()
        try:
            read_until(fd2, b"\033]11;?\033\\\033[c")
            drain(fd2)
            os.write(fd2, b"\033[24~")
            end = time.monotonic() + 5
            while not out("show-option", "-gv", "@active"):
                assert time.monotonic() < end, "client2 did not activate"
                time.sleep(0.01)
                os.write(fd2, b"\033[24~")

            expected = b"A" + da1 + b"Z"
            run("set-hook", "-g", "client-detached",
                "send-keys -t paneclip:0.0 Z")
            spawn_query("\\033]52;p;?\\007\\033[c", output, len(expected))
            read_until(fd2, b"\033]52;p;?\007")
            run("send-keys", "-t", "paneclip:0.0", "A")
            os.kill(pid2, signal.SIGHUP)
            os.waitpid(pid2, 0)
            pid2 = None
            os.close(fd2)
            fd2 = None
            got = wait_file(output, len(expected))
            assert got == expected, ("detach-cancel", expected, got)
        finally:
            run("set-hook", "-gu", "client-detached", check=False)
            run("unbind-key", "-n", "F12", check=False)
            if pid2 is not None:
                try:
                    os.kill(pid2, signal.SIGHUP)
                except ProcessLookupError:
                    pass
                os.waitpid(pid2, 0)
            if fd2 is not None:
                os.close(fd2)

        # 10. 500 ms pane clipboard timeout advances the next queued query.
        expected_c = ("\033]52;c;%s\007" % b64("after-tmo")).encode()
        expected = b"A" + expected_c + da1 + b"Z"
        for attempt in range(3):
            drain(fd)
            spawn_query("\\033]52;p;?\\007\\033]52;c;?\\007\\033[cS10",
                output)
            wire = read_until(fd, b"\033]52;p;?\007")
            wait_pane("S10")
            wire += drain(fd)
            assert b"\033]52;c;?\007" not in wire, ("c sent early", wire)
            run("send-keys", "-t", "paneclip:0.0", "A")
            read_until(fd, b"\033]52;c;?\007", buf=wire)
            with open(output, "rb") as f:
                got = f.read()
            if got != b"A":
                continue
            os.write(fd, ("\033]52;c;%s\007Z" % b64("after-tmo")).encode())
            got = wait_file(output, len(expected), timeout=1)
            if got == expected:
                break
        else:
            raise AssertionError(("timeout-advance", expected, got))
finally:
    cleanup(pid, fd)
PY
