#!/bin/sh

. ./regress-common.inc

PATH=/bin:/usr/bin
TERM=screen
export PATH TERM

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
INNER="$TEST_TMUX -Lrefresh-inner-$$ -f/dev/null"
OUTER="$TEST_TMUX -Lrefresh-outer-$$ -f/dev/null"
trap 'set +e; stop_server $OUTER; stop_server $INNER' 0
trap 'exit 1' 1 2 15

set -e

terminal_line()
{
	$OUTER capture-pane -p -t outer: -S 5 -E 5
}

$INNER new-session -d -s inner -x40 -y12 'exec sleep 300' \; \
    set -g status off \; new-window -t inner: ''
printf '\033[6;1HAAAAA\033[10;1H' | $INNER display-message -I -t inner:
$OUTER new-session -d -s outer -x40 -y12 "$INNER attach -t inner" \; \
    set -g status off

$INNER copy-mode -t inner:
wait_for_text '[0/0]' $OUTER capture-pane -p -t outer: -S 0 -E 0
wait_for_output AAAAA terminal_line

printf '\033[6;1HBBBBB\033[10;1H' | $INNER display-message -I -t inner:
wait_for_output BBBBB $INNER capture-pane -p -t inner: -S 5 -E 5
$INNER send-keys -t inner: -X refresh-now

# The new text must reach the attached client as well as the backing grid.
wait_for_output BBBBB $INNER capture-pane -pM -t inner: -S 5 -E 5
wait_for_output BBBBB terminal_line || {
	printf 'after refresh-now: expected BBBBB, got %s\n' "$(terminal_line)" >&2
	exit 1
}
