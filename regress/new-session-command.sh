#!/bin/sh

# Check the arguments passed to new-session from the configuration file.

. ./regress-common.inc

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMP=$(mktemp) || exit 1
trap 'rm -f "$TMP"; stop_server $TMUX || exit 1' 0

cat <<EOF >$TMP
new sleep 101
new -- sleep 102
new "sleep 103"
EOF

$TMUX -f"$TMP" start || exit 1
output_is '0:sleep 101
1:sleep 102
2:"sleep 103"' $TMUX ls -F '#{session_name}:#{pane_start_command}' || exit 1

exit 0
