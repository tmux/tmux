#!/bin/sh

# Check choose-tree, choose-client and choose-buffer -W from the command line
# and from a key binding.

PATH=/bin:/usr/bin
TERM=screen
export PATH TERM

. ./regress-common.inc

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
DIR=$(test_tmpdir) || exit 1
TMUX_TMPDIR=$DIR
export TMUX_TMPDIR
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMUX2="$TEST_TMUX -LtestB$$ -f/dev/null"

cleanup()
{
	stop_server $TMUX2 || exit 1
	stop_server $TMUX || exit 1
	rm -rf "$DIR"
}
trap cleanup EXIT

fail()
{
	echo "$*" >&2
	exit 1
}

wait_mode()
{
	wait_for_output "$2" $TMUX display-message -p -t "$1" '#{pane_mode}' ||
	    fail "expected mode '$2' in $1"
}

# Start a command which should wait for a mode in the background.
start()
{
	target=$1
	mode=$2
	shift 2
	$TMUX "$@" >"$DIR/out" 2>"$DIR/error" &
	pid=$!
	wait_mode "$target" "$mode"
	kill -0 "$pid" 2>/dev/null || fail "$1 did not wait"
}

# Check the exit status and output of the waiting command.
finish()
{
	wait_for_exit "$pid" || fail "command did not exit"
	wait "$pid"
	status=$?
	[ "$status" -eq "$1" ] || fail "exit status $status not $1"
	output_is "$2" cat "$DIR/out" || fail "wrong output: $(cat "$DIR/out")"
}

print='display-message -p "%%"'

$TMUX new-session -d -s m -x 80 -y 24 cat || exit 1
p=$($TMUX display-message -p -t m:0 '#{pane_id}') || exit 1
s=$($TMUX display-message -p -t m:0 '#{session_id}') || exit 1
$TMUX set-buffer -b one 1 || exit 1
$TMUX set-buffer -b two 2 || exit 1
$TMUX2 new-session -d -s out -x 80 -y 24 "$TMUX attach -t m" || exit 1
wait_for_clients 1 $TMUX || exit 1
c=$($TMUX list-clients -F '#{client_name}') || exit 1

# The choice runs on the caller's queue, before the next command.
start "$p" tree-mode choose-tree -sWt "$p" "$print" \; display-message -p next
$TMUX2 send-keys Enter || exit 1
finish 0 "$s:
next"
wait_mode "$p" ''

start "$p" client-mode choose-client -Wt "$p" "$print"
$TMUX2 send-keys Enter || exit 1
finish 0 "$c"

start "$p" buffer-mode choose-buffer -WO name -t "$p" "$print"
$TMUX2 send-keys Enter || exit 1
finish 0 one

# Tagged buffers run in order.
start "$p" buffer-mode choose-buffer -WO name -t "$p" "$print"
$TMUX2 send-keys C-t P || exit 1
finish 0 'one
two'

# A bad command is reported to the caller.
start "$p" tree-mode choose-tree -Wt "$p" 'no-such-command %%'
$TMUX2 send-keys Enter || exit 1
finish 1 ''
grep -q 'unknown command' "$DIR/error" || fail "missing error"

# Cancelling runs nothing.
for key in q Escape; do
	start "$p" tree-mode choose-tree -Wt "$p" "$print"
	$TMUX2 send-keys "$key" || exit 1
	finish 0 ''
done

# Do not wait for a mode which is already open, even behind another.
$TMUX choose-tree -t "$p" "$print" || exit 1
$TMUX choose-tree -Wt "$p" "$print" >"$DIR/out" || fail "existing mode failed"
$TMUX copy-mode -t "$p" || exit 1
$TMUX choose-tree -Wt "$p" "$print" >"$DIR/out" || fail "hidden mode failed"
[ ! -s "$DIR/out" ] || fail "existing mode printed"
$TMUX send-keys -t "$p" q || exit 1
wait_mode "$p" copy-mode
$TMUX send-keys -t "$p" -X cancel || exit 1
wait_mode "$p" ''

# Another mode on top leaves the caller waiting.
start "$p" tree-mode choose-tree -sWt "$p" "$print"
$TMUX copy-mode -t "$p" || exit 1
wait_mode "$p" copy-mode
kill -0 "$pid" 2>/dev/null || fail "new mode released caller"
$TMUX send-keys -t "$p" -X cancel || exit 1
wait_mode "$p" tree-mode
$TMUX2 send-keys Enter || exit 1
finish 0 "$s:"

# Killing what holds the mode releases the caller.
for action in pane window session; do
	case $action in
	pane) new="split-window -dt $p" ;;
	window) new='new-window -dt m:' ;;
	session) new='new-session -ds victim' ;;
	esac
	victim=$($TMUX $new -PF '#{pane_id}' cat) || exit 1
	start "$victim" tree-mode choose-tree -Wt "$victim" "$print"
	$TMUX kill-$action -t "$victim" || exit 1
	finish 0 ''
done

# If the caller has gone, choosing does nothing.
start "$p" tree-mode choose-tree -Wt "$p" 'set -g @lost %%'
kill "$pid"
wait "$pid" 2>/dev/null
$TMUX2 send-keys Enter || exit 1
wait_mode "$p" ''
output_is '' $TMUX show -gqv @lost || fail "lost caller ran command"

# Only the binding which opened the mode should wait.
$TMUX bind -n F2 choose-tree -sW 'set -ag @order B' '\;' set -ag @order C ||
    exit 1
$TMUX bind -n F3 set -ag @order A || exit 1
$TMUX2 send-keys F2 || exit 1
wait_mode "$p" tree-mode
$TMUX select-window -t "$($TMUX new-window -dPt m: cat)" || exit 1
$TMUX2 send-keys F3 || exit 1
wait_for_output A $TMUX show -gqv @order || fail "other binding waited"
$TMUX select-window -t m:0 || exit 1
$TMUX2 send-keys Enter || exit 1
wait_for_output ABC $TMUX show -gqv @order || fail "binding did not finish"

exit 0
