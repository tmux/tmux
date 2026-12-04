#!/bin/sh

# MSG_COMMAND with an argument count but no arguments is rejected with an
# error and the server keeps working.

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
command -v python3 >/dev/null || exit 101

python3 - "$TEST_TMUX" "$(dirname "$0")/../tmux-protocol.h" <<'PY'
import os
from pathlib import Path
import re
import socket
import struct
import subprocess
import sys
import tempfile
import time

tmux = sys.argv[1]
header = Path(sys.argv[2]).read_text()
version = int(re.search(r"#define PROTOCOL_VERSION\s+(\d+)", header)[1])
enum = re.search(r"enum msgtype\s*\{(.*?)\};", header, re.S)[1]
enum = re.sub(r"/\*.*?\*/", "", enum, flags=re.S)
types = {}
value = 0
for entry in enum.split(","):
    entry = entry.strip()
    if not entry:
        continue
    if "=" in entry:
        entry, number = entry.split("=")
        value = int(number.strip())
    types[entry.strip()] = value
    value += 1

def message(name, body=b""):
    return struct.pack("=IIII", types[name], 16 + len(body), version,
        os.getpid()) + body

def wait_for(predicate):
    end = time.monotonic() + 5
    while time.monotonic() < end:
        result = predicate()
        if result:
            return result
        time.sleep(0.05)
    raise AssertionError("timed out")

with tempfile.TemporaryDirectory(prefix="tmux-argv-", dir="/tmp") as tmp:
    root = Path(tmp)
    sockpath = root / "socket"
    base = [tmux, "-S", str(sockpath), "-f", "/dev/null"]
    subprocess.run(base[:1] + ["-v"] + base[1:] + ["new-session", "-d"],
        cwd=tmp, check=True)

    def log():
        return "".join(p.read_text() for p in root.glob("tmux-server-*.log"))

    try:
        # An argument count of one, with no packed arguments after it.
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as client:
            client.connect(str(sockpath))
            client.sendall(message("MSG_COMMAND", struct.pack("=i", 1)))
            client.settimeout(5)
            data = b""
            seen = set()
            while types["MSG_EXIT"] not in seen:
                chunk = client.recv(4096)
                if not chunk:
                    break
                data += chunk
                while len(data) >= 16:
                    kind, size = struct.unpack("=II", data[:8])
                    if len(data) < size:
                        break
                    seen.add(kind)
                    data = data[size:]
            assert types["MSG_EXIT"] in seen, "no MSG_EXIT"
        wait_for(lambda: "command too long" in log())

        # The server still works.
        result = subprocess.run(base + ["display-message", "-p", "ok"],
            capture_output=True, text=True, timeout=5)
        assert result.stdout == "ok\n", result
    finally:
        subprocess.run(base + ["kill-server"], stderr=subprocess.DEVNULL)
PY
