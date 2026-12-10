#!/bin/sh

. ./regress-common.inc
PATH=/bin:/usr/bin
TERM=screen
export TERM
[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
trap 'stop_server $TMUX' EXIT

# All keys in this batch use the copy-mode table, even after q exits.
$TMUX new -d 'IFS= read -r line; printf "received=<%s>\n" "$line"; exec cat' ||
    exit 1
$TMUX set -w mode-keys vi || exit 1
$TMUX bind -T copy-mode-vi z 'set -g @handled yes' || exit 1
$TMUX unbind -T copy-mode-vi Enter || exit 1
$TMUX copy-mode || exit 1
$TMUX send-keys q z Enter || exit 1
output_is 0 $TMUX display -p '#{pane_in_mode}' || exit 1
$TMUX send-keys done Enter || exit 1
wait_for_text 'received=<done>' $TMUX capture-pane -p || exit 1
output_is yes $TMUX show -gqv @handled
