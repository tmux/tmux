#!/bin/sh

# A missing paste end must not reset the idle lock or make its client latest.

. ./regress-common.inc

PATH=/bin:/usr/bin
TERM=screen
export PATH TERM

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
INNER="$TEST_TMUX -LtestI$$ -f/dev/null"
OUTER="$TEST_TMUX -LtestO$$ -f/dev/null"
D=$(test_tmpdir) || exit 1

cleanup()
{
	stop_server $OUTER
	stop_server $INNER
	rm -rf -- "$D"
}
trap cleanup 0
trap 'exit 1' 1 2 15

fail()
{
	echo "$*" >&2
	exit 1
}

$INNER new-session -d -s inner -x80 -y10 \
    "stty raw -echo; printf '\033[?2004h'; exec cat -v" || exit 1
$INNER set-option -g status off || exit 1
$INNER set-option -g assume-paste-time 0 || exit 1
$INNER set-option -g window-size latest || exit 1
$INNER set-option -g lock-command "touch $D/locked" || exit 1
$OUTER new-session -d -s first -x80 -y10 "$INNER attach -t inner" || exit 1
$OUTER new-session -d -s second -x60 -y10 "$INNER attach -t inner" || exit 1
wait_for_clients 2 $INNER || fail 'clients did not attach'
wait_for_output 1 $INNER display-message -p '#{bracket_paste_flag}' ||
    fail 'pane did not enable bracketed paste'
second=$($OUTER display-message -p -t second '#{pane_tty}') || exit 1

$INNER set-option -g lock-after-time 8 || exit 1
$INNER set-hook -g client-active 'set -gF @latest "#{hook_client}"' || exit 1
$OUTER send-keys -t first -H 1b 5b 32 30 30 7e 61 || exit 1
wait_for_text '^[[200~a' $INNER capture-pane -p || fail 'paste did not start'
wait_for_output 80 $INNER display-message -p '#{window_width}' ||
    fail 'paste input did not make the first client latest'

# The second client supplies the last real input. Allow two extra seconds
# for the lock, less than the five seconds a synthesized end would add.
deadline=$(($(date +%s) + 10))
$OUTER send-keys -t second -l b || exit 1
wait_for_text '^[[200~ab' $INNER capture-pane -p || fail 'second key was lost'
wait_for_output "$second" $INNER show-options -gv @latest ||
    fail 'second key did not make its client latest'

while [ ! -f "$D/locked" ] && [ "$(date +%s)" -lt "$deadline" ]; do
	sleep 0.05
done
status=0
if [ "$($INNER show-options -gv @latest)" != "$second" ]; then
	echo 'synthesized paste end made the first client latest' >&2
	status=1
fi
[ -f "$D/locked" ] || fail 'synthesized paste end postponed the lock'

exit "$status"
