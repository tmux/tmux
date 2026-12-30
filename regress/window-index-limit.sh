#!/bin/sh

# Inserting a window next to the highest index must fail without moving it.

. ./regress-common.inc

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestWIL$$ -f/dev/null"
trap 'stop_server $TMUX || exit 1' 0

$TMUX new -d -s one || exit 1
$TMUX set -g base-index 2147483647 || exit 1
$TMUX neww -d -t one || exit 1

for flag in -a -b; do
	out=$($TMUX neww -d "$flag" -t one:2147483647 2>&1)
	[ "$?" -eq 1 ] || exit 1
	[ "$out" = "create window failed: index 2147483647 in use" ] || exit 1
	output_is '0
2147483647' $TMUX lsw -t one -F '#{window_index}' || exit 1
done

exit 0
