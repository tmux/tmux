#!/bin/sh

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
LANG=C.UTF-8
export TERM LC_ALL LANG

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"

TMPDIR=$(mktemp -d)
IN1="$TMPDIR/in1"
IN2="$TMPDIR/in2"
OUT1="$TMPDIR/out1"
OUT2="$TMPDIR/out2"
PID1=
PID2=

cleanup()
{
	[ -n "$PID1" ] && kill "$PID1" 2>/dev/null
	[ -n "$PID2" ] && kill "$PID2" 2>/dev/null
	$TMUX kill-server 2>/dev/null
	rm -rf "$TMPDIR"
}
trap cleanup EXIT

fail()
{
	echo "$1"
	echo "client1:"
	cat "$OUT1" 2>/dev/null
	echo "client2:"
	cat "$OUT2" 2>/dev/null
	exit 1
}

wait_for()
{
	file=$1
	pattern=$2
	i=0

	while [ "$i" -lt 60 ]; do
		if grep -F -- "$pattern" "$file" >/dev/null 2>&1; then
			return 0
		fi
		sleep 0.1
		i=$((i + 1))
	done
	fail "missing '$pattern' in $file"
}

send1()
{
	printf '%s\n' "$*" >&3
}

send2()
{
	printf '%s\n' "$*" >&4
}

check_server()
{
	out=$($TMUX display-message -p -t "$1" "$2")
	[ "$out" = "$3" ] || fail "expected '$3' for $1 $2, got '$out'"
}

$TMUX kill-server 2>/dev/null
$TMUX new-session -d -s aw -x 80 -y 24 -n w0 || exit 1
$TMUX new-window -d -t aw: -n w1 || exit 1
$TMUX new-window -d -t aw: -n w2 || exit 1
$TMUX new-session -d -s aw2 -x 80 -y 24 -n x0 || exit 1
$TMUX new-window -d -t aw2: -n x1 || exit 1

mkfifo "$IN1" "$IN2" || exit 1
: >"$OUT1"
: >"$OUT2"
$TMUX -C attach-session -t aw <"$IN1" >"$OUT1" 2>&1 &
PID1=$!
$TMUX -C attach-session -t aw <"$IN2" >"$OUT2" 2>&1 &
PID2=$!
exec 3>"$IN1"
exec 4>"$IN2"

send1 'display-message -p C1READY'
send2 'display-message -p C2READY'
wait_for "$OUT1" C1READY
wait_for "$OUT2" C2READY

# Default shared selection: client 1 changes session current, client 2 follows.
send1 'display-message -p "C1A #{active_window_index} #{local_active_window} #{window_index}"'
wait_for "$OUT1" 'C1A 0 0 0'
send1 'select-window -t :1'
wait_for "$OUT2" '%session-window-changed $0 @1'
send2 'display-message -p "C2A #{active_window_index} #{local_active_window} #{window_index}"'
wait_for "$OUT2" 'C2A 1 0 1'
check_server 'aw:' '#{window_index}' '1'

# Local selection changes only client 1 and becomes the default command target.
send1 'select-window -L'
send1 'select-window -t :2'
send1 'display-message -p "C1B #{active_window_index} #{local_active_window} #{window_index}"'
wait_for "$OUT1" 'C1B 2 1 2'
send2 'display-message -p "C2B #{active_window_index} #{local_active_window} #{window_index}"'
wait_for "$OUT2" 'C2B 1 0 1'
check_server 'aw:' '#{window_index}' '1'

# Local last-window history is independent of the session shared stack.
send1 'last-window'
send1 'display-message -p "C1C #{active_window_index} #{window_index}"'
wait_for "$OUT1" 'C1C 1 1'
send1 'next-window'
send1 'display-message -p "C1D #{active_window_index} #{window_index}"'
wait_for "$OUT1" 'C1D 2 2'
check_server 'aw:' '#{window_index}' '1'

# Session switches preserve per-session local selections.
send1 'switch-client -t aw2'
send1 'select-window -L'
send1 'select-window -t :1'
send1 'display-message -p "C1E #{session_name} #{active_window_index} #{local_active_window}"'
wait_for "$OUT1" 'C1E aw2 1 1'
send1 'switch-client -t aw'
send1 'display-message -p "C1F #{session_name} #{active_window_index} #{local_active_window}"'
wait_for "$OUT1" 'C1F aw 2 1'

# Returning to shared mode immediately follows the session current window.
send1 'select-window -S'
send1 'display-message -p "C1G #{active_window_index} #{local_active_window} #{window_index}"'
wait_for "$OUT1" 'C1G 1 0 1'

# Invalid local windows recover to a valid session window without changing curw.
send1 'select-window -L'
send1 'select-window -t :2'
$TMUX kill-window -t aw:2 || fail 'kill-window failed'
send1 'display-message -p "C1H #{active_window_index} #{local_active_window} #{window_index}"'
wait_for "$OUT1" 'C1H 1 1 1'
check_server 'aw:' '#{window_index}' '1'

# Creating a window without -d in local mode selects it locally only.
send1 'new-window -n w3'
send1 'display-message -p "C1I #{local_active_window} #{window_name}"'
wait_for "$OUT1" 'C1I 1 w3'
send2 'display-message -p "C2C #{local_active_window} #{window_name}"'
wait_for "$OUT2" 'C2C 0 w1'
check_server 'aw:' '#{window_name}' 'w1'

# Reusing an existing window with -S must also select it locally only.
send1 'new-window -S -t aw:0'
send1 'display-message -p "C1_REUSE_TARGET #{window_name} #{local_active_window}"'
wait_for "$OUT1" 'C1_REUSE_TARGET w0 1'
check_server 'aw:' '#{window_name}' 'w1'
send1 'new-window -S -n w3'
send1 'display-message -p "C1_REUSE_NAME #{window_name} #{local_active_window}"'
wait_for "$OUT1" 'C1_REUSE_NAME w3 1'
check_server 'aw:' '#{window_name}' 'w1'
send1 'display-message -p -t "{current}" "C1_CURRENT #{window_name}"'
wait_for "$OUT1" 'C1_CURRENT w3'

# Relative targets and last-window formats use client-local selection/history.
send1 'select-window -t :1'
send1 'select-window -t :2'
send1 'display-message -p -t :+ "C1_NEXT_TARGET #{window_name}"'
send1 'display-message -p -t :- "C1_PREVIOUS_TARGET #{window_name}"'
send1 'display-message -p -t :! "C1_LAST_TARGET #{window_name}"'
send1 'display-message -p -t aw:! "C1_SESSION_LAST #{window_name}"'
send1 'display-message -p -t aw: "C1_SESSION_CURRENT #{window_name}"'
send1 'display-message -p -t :1 "C1_LOCAL_LAST_FLAG #{window_last_flag}"'
send1 'display-message -p -t :0 "C1_SHARED_LAST_FLAG #{window_last_flag}"'
send2 'display-message -p -t :0 "C2_SHARED_LAST_FLAG #{window_last_flag}"'
wait_for "$OUT1" 'C1_NEXT_TARGET w0'
wait_for "$OUT1" 'C1_PREVIOUS_TARGET w1'
wait_for "$OUT1" 'C1_LAST_TARGET w1'
wait_for "$OUT1" 'C1_SESSION_LAST w1'
wait_for "$OUT1" 'C1_SESSION_CURRENT w3'
wait_for "$OUT1" 'C1_LOCAL_LAST_FLAG 1'
wait_for "$OUT1" 'C1_SHARED_LAST_FLAG 0'
wait_for "$OUT2" 'C2_SHARED_LAST_FLAG 1'

# Index offsets for window creation start at the local current window too.
send1 'new-window -d -t :+1 -n relative'
send1 'display-message -p -t relative "C1_RELATIVE_INDEX #{window_index}"'
wait_for "$OUT1" 'C1_RELATIVE_INDEX 3'
check_server 'aw:' '#{window_name}' 'w1'

# Joining and breaking a floating pane select the destination locally.
send1 'join-pane -W -s :3 -t :0'
send1 'display-message -p "C1_JOIN #{window_index} #{pane_floating_flag}"'
wait_for "$OUT1" 'C1_JOIN 0 1'
check_server 'aw:' '#{window_name}' 'w1'
send1 'break-pane -t :3'
send1 'display-message -p "C1_BREAK #{window_index} #{pane_floating_flag}"'
wait_for "$OUT1" 'C1_BREAK 3 1'
send2 'display-message -p "C2_BREAK #{window_name}"'
wait_for "$OUT2" 'C2_BREAK w1'

# {best} must use the local current window and search past nonmatching history.
send1 'new-window -t :4 -n w1'
send1 'display-message -p -t ":{best}w1" "C1_BEST_CURRENT #{window_index}"'
send1 'select-window -t :2'
send1 'select-window -t :0'
send1 'display-message -p -t "aw:{best}{exact}w1" "C1_BEST_LAST #{window_index}"'
wait_for "$OUT1" 'C1_BEST_CURRENT 4'
wait_for "$OUT1" 'C1_BEST_LAST 4'
send2 'display-message -p -t ":{best}w1" "C2_BEST_CURRENT #{window_index}"'
wait_for "$OUT2" 'C2_BEST_CURRENT 1'

# A tiled join into a zoomed pane must select its window only for client 1.
send1 'resize-pane -Z -t :2'
send1 'join-pane -s :4 -t :2'
send1 'display-message -p "C1_TILE #{window_index} #{window_panes} #{window_zoomed_flag}"'
wait_for "$OUT1" 'C1_TILE 2 2 0'
check_server 'aw:' '#{window_index}' '1'

exit 0
