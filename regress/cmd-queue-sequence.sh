#!/bin/sh

# Queue the same binding twice. Each failure skips only its own remaining
# commands, and the command following send-keys still runs.

PATH=/bin:/usr/bin
TERM=screen
export PATH TERM

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
. ./regress-common.inc
trap 'stop_server $TMUX' EXIT

$TMUX new-session -d -s test 'exec cat' || exit 1
$TMUX set -w mode-keys emacs || exit 1
$TMUX bind -T copy-mode x 'set -ag @trace A ; show -gv @missing ; set -ag @trace B' ||
	exit 1
$TMUX copy-mode || exit 1
if $TMUX send-keys x x \; set -ag @trace C 2>/dev/null; then
	exit 1
fi
output_is AAC $TMUX show -gv @trace
