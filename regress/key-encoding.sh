#!/bin/sh

# Rejected keys must leave neither their names nor a Meta prefix in the pane.

PATH=/bin:/usr/bin
TERM=screen
. ./regress-common.inc

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestEncoding$$ -f/dev/null"
OUT=$(mktemp) || exit 1
trap 'stop_server $TMUX; rm -f "$OUT"' 0
trap 'exit 1' 1 2 15

$TMUX new-session -d "stty raw -echo; $TMUX wait-for -S ready;
    dd bs=1 count=12 2>/dev/null | od -An -v -tx1 >'$OUT'; sleep 30" || exit 1
$TMUX wait-for ready || exit 1
$TMUX send-keys C-Escape C-BSpace 'C-#' C-M-Escape M-C-BSpace M-a xy || exit 1
$TMUX send-keys -l C-Escape || exit 1
wait_until test -s "$OUT" || exit 1
printf '\033axyC-Escape' | od -An -v -tx1 | cmp - "$OUT"
