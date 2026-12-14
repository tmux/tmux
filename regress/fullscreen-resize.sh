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
    command = line.strip()
    if command == "mark":
        # Place a marker beyond the edge of the unzoomed tiled pane.
        sys.stdout.write("\033[5;75H!")
        sys.stdout.flush()
    record(command)
PY
$TMUX new -d -x 80 -y 24
$TMUX splitw -dh "exec python3 '$tmp/watch' '$tmp/events'"
wait_until grep -q '^ready 39 24$' "$tmp/events"

# A zoom/unzoom round trip requires no terminal resize in the other tiled pane.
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

# A third pane stays at its terminal size during a direct zoom transfer.
$TMUX new-window -n transfer -d
$TMUX resizew -t :transfer -x 100 -y 24
$TMUX splitw -dh -l 33 -t :transfer.0
$TMUX splitw -dh -l 10 -t :transfer.1 \
    "exec python3 '$tmp/watch' '$tmp/transfer'"
wait_until grep -q '^ready 10 24$' "$tmp/transfer"
$TMUX resizep -Z -t :transfer.0
$TMUX resizew -t :transfer -x 110
$TMUX set -g @zoom-event none
$TMUX set-hook -g window-zoomed 'set -g @zoom-event zoomed'
$TMUX set-hook -g window-unzoomed 'set -g @zoom-event unzoomed'
$TMUX selectp -Z -t :transfer.1
[ "$($TMUX show -gv @zoom-event)" = none ]
[ "$($TMUX display -p -t :transfer.2 '#{pane_width}')" = 10 ]
$TMUX send -t :transfer.2 still-covered Enter
wait_until grep -q '^still-covered 10 24$' "$tmp/transfer"
if grep -q '^resize' "$tmp/transfer"; then
	exit 1
fi
$TMUX resizep -aZ -t :transfer
wait_until grep -q '^resize 15 24$' "$tmp/transfer"
[ "$(grep -c '^resize' "$tmp/transfer")" = 1 ]

# Switching away from a zoomed pane and back must preserve both its terminal
# size and output written while it was covered (GitHub issue 4187).
$TMUX new-window -n switch
$TMUX resizew -x 80 -y 24
pane=$($TMUX splitw -dhPF '#{pane_id}' "exec python3 '$tmp/watch' '$tmp/switch'")
wait_until grep -q '^ready 39 24$' "$tmp/switch"
$TMUX resizep -Z -t "$pane"
wait_until grep -q '^resize 80 24$' "$tmp/switch"
$TMUX selectp -Z -t ':.{next}'
[ "$($TMUX display -p '#{pane_index}:#{pane_zoomed_flag}')" = '0:1' ]
$TMUX send -t "$pane" mark Enter
wait_until grep -q '^mark 80 24$' "$tmp/switch"

marker_column()
{
	$TMUX capturep -pt "$pane" | awk 'NR == 5 { print index($0, "!") }'
}
wait_for_output 75 marker_column
$TMUX last-pane -Z
[ "$($TMUX display -p '#{pane_id}:#{pane_zoomed_flag}')" = "$pane:1" ]
[ "$(marker_column)" = 75 ]

# A real unzoom must still notify the application. These two size changes
# should be the only signals it received, including both pane switches.
$TMUX resizep -Z -t "$pane"
wait_until grep -q '^resize 39 24$' "$tmp/switch"
[ "$(grep -c '^resize' "$tmp/switch")" = 2 ]
