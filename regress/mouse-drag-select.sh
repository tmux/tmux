#!/bin/sh

# With mouse-drag-select on, a drag selects text and any other mouse events are
# sent to the application.

. ./regress-common.inc

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMUX2="$TEST_TMUX -LtestB$$ -f/dev/null"
DIR=$(test_tmpdir) || exit 1

trap 'stop_servers; rm -rf "$DIR"' 0
trap 'exit 1' 1 2 15

fail()
{
	echo "$*" >&2
	exit 1
}

# mouse EVENT...: send mouse events to the inner client.
mouse()
{
	for event; do
		$TMUX2 send-keys -l "$(printf '\033[<%s' "$event")" || exit 1
	done
}

# check NAME SELECTED EVENT...: check the selected text and the events sent to
# the application, then reset both. The key shows all events have been handled.
check()
{
	name=$1 selected=$2
	shift 2
	$TMUX2 send-keys -l . || exit 1
	{ [ $# -eq 0 ] || printf '\033[<%s' "$@"; echo .; } >"$DIR/expected"
	wait_until app_matches || {
		cat -v "$DIR/app" >&2
		fail "$name: wrong events sent to application"
	}
	wait_for_output "$selected" $TMUX show-buffer ||
	    fail "$name: wrong text selected"
	$TMUX set-buffer none || exit 1
	: >"$DIR/app"
}
app_matches()
{
	{ cat "$DIR/app"; echo; } | cmp -s - "$DIR/expected"
}

: >"$DIR/app"
$TMUX new-session -d -x 80 -y 24 "stty raw -echo;
    printf 'alpha beta\033[?1003h\033[?1006h'; exec cat >>$DIR/app" || exit 1
$TMUX set -g mouse on \; set -g mouse-drag-select on \; set-buffer none ||
    exit 1
# Double clicks are sent by a timer so could happen at any time.
$TMUX unbind -n DoubleClick1Pane \; unbind -T copy-mode DoubleClick1Pane ||
    exit 1
$TMUX2 new-session -d -x 80 -y 24 "$TMUX attach" || exit 1
wait_for_clients 1 $TMUX || exit 1
wait_for_output 1 $TMUX display-message -p '#{mouse_any_flag}' || exit 1

mouse '0;5;5M' '0;5;5m'
check click none '0;5;5M' '0;5;5m'
mouse '0;5;5M' '2;5;5M' '2;5;5m' '0;5;5m'
check 'two buttons' none '0;5;5M' '2;5;5M' '2;5;5m' '0;5;5m'
mouse '64;5;5M' '35;6;5M'
check 'wheel and move' none '64;5;5M' '35;6;5M'

mouse '0;1;1M' '32;3;1M' '32;5;1M' '0;5;1m' '2;5;5M' '2;5;5m'
check 'drag then click' alph '2;5;5M' '2;5;5m'
mouse '0;1;1M' '0;1;1m' '0;1;1M' '32;5;1M' '0;5;1m'
check 'click then drag' alph '0;1;1M' '0;1;1m'

# A drag is sent to the application if the press has already been sent.
mouse '0;1;1M' '64;1;1M' '32;3;1M' '32;5;1M' '0;5;1m'
check 'wheel then drag' none '0;1;1M' '64;1;1M' '32;3;1M' '32;5;1M' '0;5;1m'

# If copy mode is left during a drag, the release is not sent.
mouse '0;1;1M' '32;5;1M'
wait_for_output 1 $TMUX display-message -p '#{pane_in_mode}' || exit 1
$TMUX send-keys -X cancel || exit 1
mouse '0;5;1m'
check cancel none

# The whole drag is sent if the option is off or a key binding sends it.
$TMUX set -g mouse-drag-select off || exit 1
mouse '0;1;1M' '32;5;1M' '0;5;1m'
check off none '0;1;1M' '32;5;1M' '0;5;1m'
$TMUX set -g mouse-drag-select on || exit 1
$TMUX bind -n MouseDrag1Pane send-keys -M || exit 1
mouse '0;1;1M' '32;5;1M' '0;5;1m'
check binding none '0;1;1M' '32;5;1M' '0;5;1m'

exit 0
