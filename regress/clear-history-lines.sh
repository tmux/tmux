#!/bin/sh

. ./input-common.inc

start_pane_history clear 10 4 'HISTORY\r\nOLD\r\nKEEP\r\nPROMPT\r\nBELOW\033[3;4H'
output_is 'HISTORY
OLD
KEEP
PROMPT
BELOW' $TMUX capture-pane -p -S - -t clear: || exit 1

$TMUX copy-mode -t clear: || exit 1
if $TMUX clear-history -l -1 -t clear: 2>/dev/null; then
	exit 1
fi
output_is copy-mode $TMUX display -p -t clear: '#{pane_mode}' || exit 1

$TMUX clear-history -l 2 -t clear: || exit 1
output_is 'KEEP
PROMPT' $TMUX capture-pane -p -S - -t clear: || exit 1
output_is '0,3,1' $TMUX display -p -t clear: \
    '#{history_size},#{cursor_x},#{cursor_y}' || exit 1

$TMUX clear-history -l -t clear: || exit 1
output_is 'PROMPT' $TMUX capture-pane -p -S - -t clear: || exit 1
output_is '3,0' $TMUX display -p -t clear: '#{cursor_x},#{cursor_y}' || exit 1

$TMUX clear-history -l 0 -t clear: || exit 1
output_is '' $TMUX capture-pane -p -S - -t clear: || exit 1
output_is '0,0' $TMUX display -p -t clear: '#{cursor_x},#{cursor_y}' || exit 1
