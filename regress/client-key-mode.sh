#!/bin/sh

# Report the keyboard mode requested from each client terminal.

PATH=/bin:/usr/bin
TERM=screen
. ./regress-common.inc

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
CONF=$(mktemp) || exit 1
INNER="$TEST_TMUX -LtestModeI$$ -f$CONF"
OUTER="$TEST_TMUX -LtestModeO$$ -f/dev/null"

# Stop the private servers and remove the configuration.
cleanup()
{
	stop_server $OUTER
	stop_server $INNER
	rm -f "$CONF"
}
trap cleanup 0
trap 'exit 1' 1 2 15

for option in on off; do
	printf '%s\n' "set -s extended-keys $option" \
	    "set -as terminal-features ',*:extkeys'" >"$CONF"
	$INNER new-session -d 'sleep 60' || exit 1
	$OUTER new-session -d "sleep 60" || exit 1
	$OUTER set-option -s extended-keys off || exit 1
	$OUTER respawn-pane -k "$INNER attach-session" || exit 1
	mode=VT10x
	if [ "$option" = on ]; then
		mode=Ext
	fi
	wait_for_output "$mode" $INNER list-clients -F '#{client_key_mode}' ||
		exit 1
	stop_server $OUTER
	stop_server $INNER
done
