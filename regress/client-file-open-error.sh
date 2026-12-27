#!/bin/sh

# A client file that fails to open, followed by a read from stdin that ends at
# once, must not crash the client.

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestCFOE$$ -f/dev/null"
$TMUX kill-server 2>/dev/null

TMP=$(mktemp)
trap "rm -f $TMP; $TMUX kill-server 2>/dev/null" 0 1 15

$TMUX new -d || exit 1

$TMUX load-buffer /nonexistent \; split-window -I -P '' </dev/null \
	>/dev/null 2>$TMP
[ $? -eq 1 ] || exit 1
grep -q '/nonexistent' $TMP || exit 1
$TMUX has-session || exit 1

exit 0
