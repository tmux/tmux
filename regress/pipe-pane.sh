#!/bin/sh

# Tests of pipe-pane behaviour.

. ./regress-common.inc

PATH=/bin:/usr/bin
TERM=screen
LANG=C.UTF-8
LC_ALL=C.UTF-8
export TERM LANG LC_ALL

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
$TMUX kill-server 2>/dev/null

fail()
{
	echo "$1"
	$TMUX kill-server 2>/dev/null
	exit 1
}

check_ok()
{
	if ! $TMUX "$@"; then
		fail "Command failed: $*"
	fi
}

check_alive()
{
	if [ "$($TMUX display-message -p alive 2>&1)" != "alive" ]; then
		fail "Server died"
	fi
}

# A pipe-pane -I child may write after the pane process has exited. With
# remain-on-exit, the pane stays around but its bufferevent has been freed.
check_ok new-session -d -s pipe -x 80 -y 24 'sleep 1'
check_ok set-option -t pipe:0 remain-on-exit on
check_ok pipe-pane -t pipe:0.0 -I 'sleep 2; printf x'

i=0
while [ "$($TMUX display-message -p -t pipe:0.0 '#{pane_dead}')" != "1" ]; do
	i=$((i + 1))
	[ "$i" -gt 50 ] && fail "Pane did not die"
	sleep 0.1
done

sleep 2
check_alive

# An input-only pipe gives the command an empty, readable standard input.
check_ok new-window -t pipe -n stdin cat
check_ok pipe-pane -t pipe:stdin -I \
	'dd bs=1 count=1 >/dev/null 2>/dev/null && printf "stdin reached EOF\n"'
wait_for_text 'stdin reached EOF' $TMUX capture-pane -p -t pipe:stdin ||
	fail "Pipe command did not read EOF from standard input"

$TMUX kill-server 2>/dev/null
