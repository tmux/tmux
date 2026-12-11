#!/bin/sh

# Observe the kernel terminal size and SIGWINCH inside a covered pane.

set -e
. ./regress-common.inc
TMUX="${TEST_TMUX:-../tmux} -Lresize$$ -f/dev/null"
tmp=$(test_tmpdir)
trap 'stop_server $TMUX; rm -rf "$tmp"' 0
trap 'exit 1' 1 2 15
cat >"$tmp/watch" <<'PY'
import os
import signal
import sys

def record(event):
    size = os.get_terminal_size()
    with open(sys.argv[1], "a") as out:
        print(event, size.columns, size.lines, file=out)

signal.signal(signal.SIGWINCH, lambda *_: record("resize"))
record("ready")
for line in sys.stdin:
    record(line.strip())
PY
$TMUX new -d -x 80 -y 24
$TMUX splitw -dh "exec python3 '$tmp/watch' '$tmp/events'"
wait_until grep -q '^ready 39 24$' "$tmp/events"

# A zoom/unzoom round trip requires no terminal resize in the other tile.
$TMUX resizep -Z -t %0
$TMUX send -t %1 covered Enter
wait_until grep -q '^covered 39 24$' "$tmp/events"
$TMUX resizep -Z -t %0
$TMUX send -t %1 restored Enter
wait_until grep -q '^restored 39 24$' "$tmp/events"
if grep -q '^resize' "$tmp/events"; then
	exit 1
fi

# Only the final size reaches the application when the covering pane closes.
$TMUX resizep -Z -t %0
$TMUX resizew -x 90 -y 27
$TMUX resizew -x 100 -y 30
$TMUX send -t %1 covered-again Enter
wait_until grep -q '^covered-again 39 24$' "$tmp/events"
$TMUX killp -t %0
wait_until grep -q '^resize 100 30$' "$tmp/events"
[ "$(grep -c '^resize' "$tmp/events")" = 1 ]

# Lowering a fullscreen exposes the fullscreen below at the final window size.
$TMUX resizep -Z -t %1
float=$($TMUX new-pane -dPF '#{pane_id}')
$TMUX resizep -Z -t "$float"
$TMUX resizew -x 110 -y 34
$TMUX send -t %1 behind Enter
wait_until grep -q '^behind 100 30$' "$tmp/events"
$TMUX movep -t "$float" -P back
wait_until grep -q '^resize 110 34$' "$tmp/events"
[ "$(grep -c '^resize' "$tmp/events")" = 2 ]
