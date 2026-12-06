#!/bin/sh

. ./regress-common.inc

# Creation and selection must finish before the next queued chooser key.
PATH=/bin:/usr/bin
TERM=screen
[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMP=$(test_tmpdir) || exit 1
TMUX_TMPDIR="$TMP"
export TMUX_TMPDIR
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMUX2="$TEST_TMUX -LtestB$$ -f/dev/null"

cleanup()
{
	stop_server $TMUX || exit 1
	stop_server $TMUX2 || exit 1
	rm -rf "$TMP"
}
trap cleanup EXIT

fail()
{
	echo "$1" >&2
	exit 1
}

# Exercise terminal input and keys queued on a different sender client.
check_order()
{
	transport=$1
	sequence=$2
	label="$transport $sequence"
	$TMUX select-window -t "$wid" || exit 1
	$TMUX switch-client -c "$client" -t "$sid" || exit 1
	$TMUX set -g @created_session '' || exit 1
	$TMUX set -g @created_window '' || exit 1
	$TMUX choose-tree -t "$host" -sN || exit 1
	wait_for_output tree-mode $TMUX display -p -t "$host" '#{pane_mode}' ||
	    fail "chooser did not open"

	case "$transport" in
	terminal)
		$TMUX2 send-keys -t out:0 $sequence || exit 1
		;;
	injected)
		$TMUX send-keys -K -c "$client" $sequence || exit 1
		;;
	esac
	case "$sequence" in
	s*)
		wait_for_text '$' $TMUX show -gqv @created_session ||
		    fail "$label: session was not created"
		expected=$($TMUX show -gqv @created_session)
		;;
	*)
		expected=$sid
		;;
	esac
	wait_for_output "$expected" $TMUX list-clients -F '#{session_id}' ||
	    fail "$label: Enter chose the wrong session"
	case "$sequence" in
	*w*)
		wait_for_text '@' $TMUX show -gqv @created_window ||
		    fail "$label: window was not created"
		expected=$($TMUX show -gqv @created_window)
		wait_for_output "$expected" $TMUX list-clients \
		    -F '#{window_id}' ||
		    fail "$label: Enter chose the wrong window"
		;;
	esac
	wait_for_output '' $TMUX display -p -t "$host" '#{pane_mode}' ||
	    fail "$label: Enter did not close the chooser"
}

$TMUX new -d -s host -n original -x 80 -y 24 cat || exit 1
$TMUX set -g default-command cat || exit 1
host=$($TMUX display -p '#{pane_id}')
sid=$($TMUX display -p '#{session_id}')
wid=$($TMUX display -p '#{window_id}')
$TMUX set-hook -g after-new-session \
    'set -gF @created_session "#{session_id}"' || exit 1
$TMUX set-hook -g after-new-window \
    'set -gF @created_window "#{window_id}"' || exit 1
$TMUX2 new -d -s out -x 80 -y 24 "$TMUX attach -t host" || exit 1
wait_for_clients 1 $TMUX || fail "client did not attach"
client=$($TMUX list-clients -F '#{client_name}')

for input in terminal injected; do
	for keys in 's Enter' 'w Enter' 's w Enter'; do
		check_order "$input" "$keys"
	done
done

exit 0
