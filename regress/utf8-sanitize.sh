#!/bin/sh

# A leading zero-width space must not kill the server when printing to a
# non-UTF-8 client.

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
export PATH TERM LC_ALL
unset TMUX

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
trap '$TMUX kill-server 2>/dev/null' 0 1 15

$TMUX new-session -d 'exec sleep 60' || exit 1

check()
{
	got=$(LC_ALL=C $TMUX display-message -p "$1") || exit 1
	[ "$got" = "$2" ] || exit 1
}

space=$(printf '\342\200\213')
check "${space}A" A
check "$space" ''
check "é${space}あ" ___

$TMUX has-session || exit 1
