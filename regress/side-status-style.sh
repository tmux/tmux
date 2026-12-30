#!/bin/sh

. ./regress-common.inc

# The style at the end of a side status row carries over to the next row, as
# if the rows were one line: attributes removed from side-status-style stay
# removed, a pushed or set default stays in place, and the alignment, fill and
# hyperlink carry on. The inner client runs in an outer pane which is captured
# with its attributes.

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
export PATH TERM LC_ALL

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMUX2="$TEST_TMUX -LtestB$$ -f/dev/null"

cleanup()
{
	$TMUX2 kill-server >/dev/null 2>&1
	$TMUX kill-server >/dev/null 2>&1
}
trap cleanup 0 1 15

fail()
{
	echo "$*" >&2
	exit 1
}

row_starts_with()
{
	got=$($TMUX2 capture-pane -ep -t outer:0.0 -S1 -E1) || return 1
	case "$got" in
	"$1"*) return 0 ;;
	esac
	return 1
}

row2()
{
	wait_until row_starts_with "$2" || fail "$1: wrong second row"
}

$TMUX new-session -d -s inner -x 40 -y 10 'sleep 100' || exit 1
$TMUX set -g status off || exit 1
$TMUX set -g side-status left || exit 1
$TMUX2 new-session -d -s outer -x 40 -y 10 'sleep 100' || exit 1
$TMUX2 set -g status off || exit 1
$TMUX2 respawn-pane -k -t outer:0.0 "$TMUX attach -t inner" || exit 1

ESC=$(printf '\033')

$TMUX set -g side-status-style bold || exit 1
$TMUX set -g side-status-format '#[nobold]one#[nl]two' || exit 1
row2 "nobold" "two"

$TMUX set -g side-status-style default || exit 1
$TMUX set -g side-status-format \
    '#[fg=red]#[push-default]one#[nl]#[fg=blue]#[default]two' || exit 1
row2 "push-default" "$ESC[31mtwo"

$TMUX set -g side-status-format \
    '#[fg=red]#[set-default]#[fg=blue]#[push-default]one#[nl]'\
'#[pop-default]#[default]three' || exit 1
row2 "set-default" "$ESC[31mthree"

$TMUX set -g side-status-format '#[align=right]one#[nl]two' || exit 1
row2 "align" "          two"

$TMUX set -g side-status-format '#[fill=red]one#[nl]two' || exit 1
row2 "fill" "two$ESC[41m"

$TMUX set -g side-status-format '#[link=https://example.com/]one#[nl]two' ||
    exit 1
row2 "link" "$ESC]8;"

exit 0
