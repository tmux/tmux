#!/bin/sh

# Test negotiation, mixed clients and fragmented input.

PATH=/bin:/usr/bin
TERM=screen
export PATH TERM

. ./regress-common.inc

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
DIR=$(test_tmpdir) || exit 1
INNER="$TEST_TMUX -LtestKmc$$ -f/dev/null"
KITTY="$TEST_TMUX -LtestKka$$ -f/dev/null"
LEGACY="$TEST_TMUX -LtestKua$$ -f/dev/null"

# Stop the nested clients and remove the captures.
cleanup()
{
	stop_server $KITTY
	stop_server $LEGACY
	stop_server $INNER
	rm -rf "$DIR"
}
trap cleanup 0
trap 'exit 1' 1 2 15

# Only one of the two outer servers answers the keyboard probe.
$INNER new-session -d -x80 -y24 -s kitty 'sleep 60' || exit 1
$INNER set-option -s extended-keys on || exit 1
$INNER new-session -d -x80 -y24 -s legacy 'sleep 60' || exit 1
$KITTY new-session -d -x80 -y24 'sleep 60' || exit 1
$KITTY set-option -s extended-keys on || exit 1
$KITTY respawn-pane -k "$INNER attach-session -t kitty" || exit 1
$LEGACY new-session -d -x80 -y24 'sleep 60' || exit 1
$LEGACY set-option -s extended-keys off || exit 1
$LEGACY respawn-pane -k "$INNER attach-session -t legacy" || exit 1
wait_for_clients 2 $INNER || exit 1
wait_for_output 'Kitty 5' $KITTY display-message -pt: '#{pane_key_mode}' ||
	exit 1

# The other client must still decode standard extended keys.
client=$($INNER list-clients -F '#{client_name} #{client_session}' |
    awk '$2 == "legacy" { print $1 }')
[ -n "$client" ] || exit 1
$INNER command-prompt -t"$client" -bk 'set-option -g @key "%%"' || exit 1
$LEGACY send-keys Escape '[97;5u' || exit 1
wait_for_output C-a $INNER show-option -gqv @key || exit 1

# Disabling extended keys restores the outer pane's previous mode.
$INNER set-option -s extended-keys off || exit 1
wait_for_output VT10x $KITTY display-message -pt: '#{pane_key_mode}' || exit 1
$INNER set-option -s extended-keys on || exit 1
wait_for_output 'Kitty 5' $KITTY display-message -pt: '#{pane_key_mode}' ||
	exit 1

# The pane gets Kitty replies and keys even with only a legacy client.
stop_server $KITTY
wait_for_clients 1 $INNER || exit 1
$INNER respawn-pane -k -t legacy: "stty raw -echo; printf '\033[>1u\033[?u';
    cat >'$DIR/out'" || exit 1
reply=$(printf '\033[?1u')
wait_for_output "$reply" cat "$DIR/out" || exit 1
$LEGACY send-keys C-a Escape '[99;5u' || exit 1
wait_for_output "$(printf '%s\033[97;5u\033[99;5u' "$reply")" cat "$DIR/out" ||
	exit 1

# Use a PTY to control the timing of terminal replies and long packets.
command -v python3 >/dev/null || exit 101
python3 -B - "$TEST_TMUX" "$DIR" <<'PY'
import errno
import fcntl
import os
import select
import struct
import subprocess
import sys
import termios
import time
from pathlib import Path

tmux = sys.argv[1]


# Run a tmux command against the current private server.
def run(*args, check=True):
    p = subprocess.run(server + list(args), capture_output=True, timeout=10)
    if check and p.returncode != 0:
        raise RuntimeError((args, p.stderr.decode()))
    value = p.stdout.decode().strip()
    return value


# Read available terminal output while waiting for an observable condition.
def wait_for(predicate):
    deadline = time.monotonic() + 10
    while True:
        if select.select([fd], [], [], .01)[0]:
            output.extend(os.read(fd, 65536))
        if predicate():
            return
        if time.monotonic() >= deadline:
            raise AssertionError((case, "timed out", bytes(output[-256:])))


# The sixel feature confirms that primary DA has been applied.
def primary_da_applied():
    features = run("list-clients", "-F", "#{client_termfeatures}")
    return "sixel" in features.split(",")


# Check a long packet followed by a marker that exposes lost or leaked bytes.
def check_text(flags, text, fragment, bad=None):
    numbers = [str(ord(c)) for c in text]
    if bad is not None:
        numbers.append(bad)
    packet = ("\033[0;;" + ":".join(numbers) + "u").encode()
    marker = b"\033[120;;120u" if flags & 16 else b"x"
    expected = packet if flags & 16 else text.encode()
    if bad is not None:
        expected = b""
    capture = Path(sys.argv[2]) / "text"
    capture.unlink(missing_ok=True)
    run("respawn-pane", "-k", "stty raw -echo; printf '\\033[>%du'; "
        "cat >'%s'" % (flags, capture))
    mode = "Kitty %d" % flags if flags else "VT10x"
    wait_for(lambda: capture.exists() and
             run("display-message", "-p", "#{pane_key_mode}") == mode)
    data = packet + b"x"
    for start in range(0, len(data), fragment):
        chunk = memoryview(data)[start:start + fragment]
        while chunk:
            if not select.select([], [fd], [], 10)[1]:
                raise AssertionError("terminal input blocked")
            chunk = chunk[os.write(fd, chunk):]
    wait_for(lambda: capture.read_bytes().endswith(marker))
    assert capture.read_bytes() == expected + marker, (flags, fragment, bad)


for case in ("detect", "enable-later", "during-da", "disabled", "forced"):
    server = [tmux, "-Lkn%d-%s" % (os.getpid(), case), "-f/dev/null"]
    pid = fd = None
    try:
        run("new-session", "-d", "-s", "keyboard", "-x", "80", "-y", "24",
            "sleep 60")
        extended_keys = "on"
        if case in ("enable-later", "during-da"):
            extended_keys = "off"
        run("set-option", "-s", "extended-keys", extended_keys)
        run("set-option", "-as", "terminal-features", ",*:extkeys")
        if case in ("disabled", "forced"):
            feature = "kittykeys@" if case == "disabled" else "kittykeys"
            run("set-option", "-as", "terminal-features", ",*:" + feature)

        pid, fd = os.forkpty()
        if pid == 0:
            os.environ["TERM"] = "xterm-256color"
            # Avoid a pending size query extending the Escape timer.
            fcntl.ioctl(0, termios.TIOCSWINSZ,
                struct.pack("HHHH", 24, 80, 640, 384))
            os.execv(tmux, server + ["attach-session", "-t", "keyboard"])
        output = bytearray()
        wait_for(lambda: b"\033[c" in output)
        if case in ("enable-later", "during-da"):
            assert b"\033[?u" not in output, (case, "unexpected probe")
            run("set-option", "-s", "escape-time", "60")
            if case == "enable-later":
                os.write(fd, b"\033[?65;4c")
                wait_for(primary_da_applied)
            output.clear()
            run("set-option", "-s", "extended-keys", "on", ";",
                "set-option", "-s", "extended-keys", "on")
            wait_for(lambda: b"\033[?u" in output)
        else:
            assert b"\033[?u" in output, (case, "missing probe")

        # The forced feature works even when no keyboard reply is received.
        if case == "forced":
            os.write(fd, b"\033[?65;4c")
        elif case == "during-da":
            os.write(fd, b"\033[?65;4c")
            wait_for(primary_da_applied)
            os.write(fd, b"\033[?0u")
        elif case == "enable-later":
            os.write(fd, b"\033")
            time.sleep(.015)  # Start the ordinary Escape timer.
            os.write(fd, b"[?0")
            time.sleep(.1)  # Split the reply beyond escape-time.
            os.write(fd, b"u")
        else:
            os.write(fd, b"\033[?8u\033[?65;4c")
        wait_for(primary_da_applied)
        if case == "disabled":
            wait_for(lambda: b"\033[>4;2m" in output)
            assert b"\033[>5u" not in output, (case, "unexpected push")
        else:
            wait_for(lambda: b"\033[>5u" in output)
            assert output.count(b"\033[?u") == 1, (case, "extra probe")
            assert output.count(b"\033[>5u") == 1, (case, "extra push")

            # Turning the option off pops the terminal's saved mode once.
            output.clear()
            run("set-option", "-s", "extended-keys", "off")
            wait_for(lambda: b"\033[<u" in output)
            assert output.count(b"\033[<u") == 1, (case, "extra pop")
            output.clear()
            run("set-option", "-s", "extended-keys", "on")
            wait_for(lambda: b"\033[>5u" in output)
            assert b"\033[?u" not in output, (case, "repeated probe")

        if case == "detect":
            run("set-option", "-g", "assume-paste-time", "0")
            run("set-option", "-s", "escape-time", "60000")
            check_text(29, "漢字" * 256, 65536)
            check_text(25, "😀" * 96, 17)
            check_text(1, "e\u0301" * 512, 17)
            check_text(0, "a" * 4096, 17)
            for bad in ("27", "55296", "1114112", "4294967296", ""):
                check_text(29, "漢" * 256, 17, bad)

        # Detach restores the terminal's mode and leaves the session alive.
        output.clear()
        run("detach-client")
        while True:
            if not select.select([fd], [], [], 10)[0]:
                raise AssertionError((case, "client did not detach"))
            try:
                chunk = os.read(fd, 65536)
            except OSError as error:
                if error.errno != errno.EIO:
                    raise
                break
            if not chunk:
                break
            output.extend(chunk)
        expected = 0 if case == "disabled" else 1
        assert output.count(b"\033[<u") == expected, (case, bytes(output))
        run("has-session", "-t", "keyboard")
    finally:
        run("kill-server", check=False)
        if fd is not None:
            os.close(fd)
        if pid is not None:
            os.waitpid(pid, 0)
PY
