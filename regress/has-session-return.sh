#!/bin/sh

. ./regress-common.inc

# 971
# has-session should return 1 on error

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
trap 'stop_server $TMUX || exit 1' 0

check_missing()
{
	$TMUX "$@" has -tfoo </dev/null 2>/dev/null
	[ "$?" -eq 1 ] || exit 1
}

check_missing
check_missing start \; set -s exit-empty off \;
check_missing new -d \;
$TMUX new -dsfoo \; has -tfoo </dev/null 2>/dev/null || exit 1

exit 0
