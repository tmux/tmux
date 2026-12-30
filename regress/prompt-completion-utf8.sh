#!/bin/sh

# Check UTF-8 command prompt completion.

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
export TERM LC_ALL
. ./regress-common.inc

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMUX2="$TEST_TMUX -LtestB$$ -f/dev/null"
trap '$TMUX2 kill-server 2>/dev/null; $TMUX kill-server 2>/dev/null' EXIT

$TMUX new-session -d || exit 1
$TMUX2 new-session -d -x 80 -y 24 "$TMUX attach" || exit 1
$TMUX2 set -g status off || exit 1
wait_for_clients 1 $TMUX || exit 1

# Open the prompt with a word ready for completion.
open_prompt()
{
	$TMUX command-prompt -b -p cmd -I "$1" 'set -g @result "%%"'
}

# The common first byte of é and ê cannot extend the input.
$TMUX set -s 'command-alias[100]' 'audit-é=list-keys' || exit 1
$TMUX set -s 'command-alias[101]' 'audit-ê=list-keys' || exit 1
open_prompt audit- || exit 1
$TMUX2 send-keys Tab || exit 1
wait_for_text 'cmd audit-' $TMUX2 capture-pane -p || exit 1
$TMUX2 send-keys Enter || exit 1
wait_for_output 'audit-' $TMUX show -gv @result || exit 1

# Backspace removes the trailing space and then the whole completed character.
$TMUX set -s 'command-alias[102]' 'wide-選=list-keys' || exit 1
open_prompt wide- || exit 1
$TMUX2 send-keys Tab BSpace || exit 1
wait_for_text 'cmd wide-' $TMUX2 capture-pane -p || exit 1
$TMUX2 send-keys BSpace x || exit 1
wait_for_text 'cmd wide-x' $TMUX2 capture-pane -p || exit 1
