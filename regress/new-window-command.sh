#!/bin/sh

# Check the arguments passed to new-window from the configuration file.

. ./regress-common.inc

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMP=$(mktemp) || exit 1
trap 'rm -f "$TMP"; stop_server $TMUX || exit 1' 0

cat <<EOF >$TMP
new
neww sleep 101
neww -- sleep 102
neww "sleep 103"
EOF

$TMUX -f"$TMP" start || exit 1
output_is '0:
1:sleep 101
2:sleep 102
3:"sleep 103"' $TMUX lsw -F '#{window_index}:#{pane_start_command}' || exit 1

exit 0
