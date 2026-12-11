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

# Exercise terminal, client-injected and directly targeted pane keys.
check_order()
{
	transport=$1
	sequence=$2
	label="$transport $sequence"
	$TMUX select-window -t "$wid" || exit 1
	$TMUX select-pane -t "$host" || exit 1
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
	direct|inactive)
		if [ "$transport" = inactive ]; then
			$TMUX select-pane -t "$other" || exit 1
		fi
		$TMUX send-keys -t "$host" $sequence || exit 1
		;;
	literal|hex)
		text=$(printf '%s' "$sequence" | sed 's/ Enter$//;s/ //g')
		if [ "$transport" = literal ]; then
			$TMUX send-keys -lt "$host" \
			    "$(printf '%s\r' "$text")" || exit 1
		else
			bytes=$(printf '%s\r' "$text" | od -An -tx1)
			$TMUX send-keys -Ht "$host" $bytes || exit 1
		fi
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

	# The sender's queue must not supply the creation client context.
	wait_for_output "$TMP/chooser" $TMUX display -p -t "$expected" \
	    '#{pane_start_path}' || fail "$label: wrong working directory"
	wait_for_output "$client" $TMUX show -gqv @created_client ||
	    fail "$label: hook used the wrong client"

	# Check the startup environment; Enter may update the session's copy.
	wait_for_text ENV=chooser $TMUX capture-pane -p -t "$expected" ||
	    fail "$label: pane started with the sender's environment"
}

mkdir "$TMP/chooser" "$TMP/sender" || exit 1
cd "$TMP/sender" || exit 1
CHOOSE_TREE_ENV=sender
export CHOOSE_TREE_ENV
$TMUX new -d -s host -n original -c "$TMP/chooser" -x 80 -y 24 cat ||
    exit 1
$TMUX set -g default-command \
    'printf "ENV=%s\n" "$CHOOSE_TREE_ENV"; exec cat' || exit 1
$TMUX set -g update-environment CHOOSE_TREE_ENV || exit 1
host=$($TMUX display -p '#{pane_id}')
sid=$($TMUX display -p '#{session_id}')
wid=$($TMUX display -p '#{window_id}')
other=$($TMUX split-window -d -P -F '#{pane_id}' -t "$host" cat) || exit 1
hook='set -gF @created_client "#{client_name}"; '
$TMUX set-hook -g after-new-session \
    "$hook"'set -gF @created_session "#{session_id}"' || exit 1
$TMUX set-hook -g after-new-window \
    "$hook"'set -gF @created_window "#{window_id}"' || exit 1
$TMUX2 new -d -s out -x 80 -y 24 \
    "env CHOOSE_TREE_ENV=chooser $TMUX attach -t host" || exit 1
wait_for_clients 1 $TMUX || fail "client did not attach"
client=$($TMUX list-clients -F '#{client_name}')

# The after hook must observe the effect of the last direct key.
$TMUX set-hook -g after-send-keys \
    'set -gF @mode_after_send "#{pane_in_mode}:#{hook_argument_0}"' || exit 1
for keys in q 'w Enter'; do
	$TMUX choose-tree -t "$host" -sN || exit 1
	$TMUX send-keys -t "$host" $keys || exit 1
	output_is "0:${keys%% *}" $TMUX show -gqv @mode_after_send ||
	    fail "after-send-keys ran before $keys finished"
done
$TMUX set-hook -gu after-send-keys || exit 1

for input in terminal injected direct literal hex inactive; do
	for keys in 's Enter' 'w Enter' 's w Enter'; do
		check_order "$input" "$keys"
	done
done

# A hook may remove the target before the remaining direct keys are delivered.
$TMUX select-window -t "$wid" || exit 1
$TMUX select-pane -t "$host" || exit 1
$TMUX switch-client -c "$client" -t "$sid" || exit 1
$TMUX choose-tree -t "$host" -sN || exit 1
$TMUX set-hook -g after-new-session "kill-pane -t '$host'" || exit 1
$TMUX send-keys -t "$host" s Enter || exit 1
wait_for_output 1 $TMUX display -p -t "$wid" '#{window_panes}' ||
    fail "hook did not remove the target pane"
$TMUX has -t "$sid" || fail "server exited after the target pane was removed"

exit 0
