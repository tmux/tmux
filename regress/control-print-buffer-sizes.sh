#!/bin/sh

# show-buffer in control mode prints the whole buffer for any size, including
# sizes that fill a libevent buffer chain exactly (the terminating NUL then
# goes into a new chain).

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestCPBS$$ -f/dev/null"
$TMUX kill-server 2>/dev/null

TMP=$(mktemp)
trap "rm -f $TMP; $TMUX kill-server 2>/dev/null" 0 1 15

$TMUX new -d || exit 1

for n in 975 976 977 2000 4072 4073; do
	data=$(printf "%${n}s" | tr ' ' A)
	printf 'set-buffer %s\nshow-buffer\n' "$data" |
		LC_ALL=C $TMUX -C attach >$TMP 2>&1
	$TMUX has-session || exit 1
	grep -qx "$data" $TMP || exit 1
done

exit 0
