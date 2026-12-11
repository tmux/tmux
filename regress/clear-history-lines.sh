#!/bin/sh

. ./input-common.inc

start_pane_history clear 10 4 \
    '\033[1;1HOLD1\033[2;1HOLD2\033[3;1HOLD3\033[4;1HOLD4\n\rPROMPT'
check_capture clear 'OLD1
OLD2
OLD3
OLD4
PROMPT'
check_cursor clear '6,3'

$TMUX clear-history -l 1 -t clear: || exit 1
check_capture clear 'PROMPT'
check_cursor clear '6,0'

start_pane clear-empty 10 4 '\033[2;1HPROMPT'
check_capture clear-empty 'PROMPT'
check_cursor clear-empty '6,1'

$TMUX clear-history -l 1 -t clear-empty: || exit 1
check_capture clear-empty 'PROMPT'
check_cursor clear-empty '6,0'
