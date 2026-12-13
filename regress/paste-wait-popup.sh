#!/bin/sh

. ./regress-common.inc

TERM=screen
export TERM

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
INNER="$TEST_TMUX -LtestI$$ -f/dev/null"
OUTER="$TEST_TMUX -LtestO$$ -f/dev/null"

send_to()
{
	$OUTER send-keys -t "$1" -H $(printf '%b' "$2" | od -An -v -tx1)
}

send_raw()
{
	send_to one "$1"
}

screen_has()
{
	wait_for_text "$1" $OUTER capture-pane -p -t "${2:-one}"
}

prompt_closed()
{
	! $OUTER capture-pane -p -t one | grep -q 'Held>'
}

# F1 blocks the client's command queue in wait-for until the gate is
# signalled. With "other", F1 first waits for a prompt on a second client.
start()
{
	trap 'stop_server $OUTER; stop_server $INNER' 0
	trap 'exit 1' 1 2 15
	$INNER new -d -x80 -y20 'sleep 300' || exit 1
	$INNER set -g assume-paste-time 0 || exit 1
	$OUTER new -d -s one -x80 -y20 "$INNER attach" || exit 1
	wait_for_clients 1 $INNER || exit 1
	CLIENT=$($OUTER display -p -t one '#{pane_tty}')
	if [ "$1" = other ]; then
		$OUTER new -d -s two -x80 -y20 "$INNER attach" || exit 1
		wait_for_clients 2 $INNER || exit 1
		other=$($OUTER display -p -t two '#{pane_tty}')
		set -- command-prompt -t "$other" -p Other 'set -g @x 1' '\;'
	else
		set --
	fi
	$INNER bind -n F1 "$@" set -g @waiting yes '\;' wait-for gate '\;' \
	    set -g @released yes || exit 1
	send_raw '\033OP' || exit 1
	if [ $# -ne 0 ]; then
		screen_has Other two
	else
		wait_for_output yes $INNER show -gqv @waiting
	fi || exit 1
}

# Paste while nothing can take it and wait until the client has read it: a
# theme report is handled as soon as it is read, even while keys wait. With
# "other", the paste is refused while the queue waits for the other client's
# prompt, which is then cancelled so the queue moves on to wait-for.
held_paste()
{
	send_raw '\033[200~xyz\033[201~\033[?997;1n' || exit 1
	wait_for_output dark $INNER display -p -c "$CLIENT" '#{client_theme}' ||
	    exit 1
	if [ "$1" = other ]; then
		send_to two '\003' || exit 1
		wait_for_output yes $INNER show -gqv @waiting || exit 1
	fi
}

# The popup reading the paste is what releases the client's wait. An earlier
# paste nothing could take comes first.
popup_reads_paste()
(
	start "$1"
	want=abc
	if [ "$1" != new ]; then
		held_paste "$1"
		want=xyzabc
	fi
	reader="echo ready; IFS= read -r line; $INNER set -g @line \"\$line\""
	$INNER display-popup -E -c "$CLIENT" \
	    "$reader; [ \"\$line\" = $want ] && $INNER wait-for -S gate" &
	screen_has ready || exit 1
	send_raw '\033[200~abc\n\033[201~' || exit 1
	wait_for_output yes $INNER show -gqv @released || {
		line=$($INNER show -gqv @line)
		echo "popup ($1) read '$line', expected '$want'" >&2
		exit 1
	}
)

# A typed Ctrl-C closes the popup while the client's wait is still active:
# with or after a paste, or after a new paste behind an earlier one.
popup_accepts_cancel()
(
	start "$1"
	case $1 in
	held|other) held_paste "$1" ;;
	esac
	$INNER display-popup -c "$CLIENT" 'echo ready; exec sleep 300' &
	popup=$!
	screen_has ready || exit 1
	case $1 in
	with)
		send_raw '\033[200~abc\033[201~\003' || exit 1
		;;
	*)
		send_raw '\033[200~abc\033[201~' || exit 1
		screen_has abc || {
			echo "popup ($1) did not show the paste" >&2
			exit 1
		}
		send_raw '\003' || exit 1
		;;
	esac
	wait_for_exit "$popup" || {
		echo "typed Ctrl-C ($1) did not close the popup" >&2
		exit 1
	}
	[ -z "$($INNER show -gqv @released)" ] || exit 1
	$INNER wait-for -S gate || exit 1
	wait_for_output yes $INNER show -gqv @released
)

# The same for a prompt opened from outside the client's queue.
prompt_accepts_cancel()
(
	start "$1"
	held_paste "$1"
	$INNER command-prompt -b -t "$CLIENT" -p 'Held>' 'set -g @x 1' ||
	    exit 1
	screen_has 'Held>' || exit 1
	send_raw '\033[200~abc\033[201~' || exit 1
	screen_has abc || {
		echo "prompt ($1) did not show the paste" >&2
		exit 1
	}
	send_raw '\003' || exit 1
	wait_until prompt_closed || {
		echo "typed Ctrl-C ($1) did not close the prompt" >&2
		exit 1
	}
	[ -z "$($INNER show -gqv @released)" ] || exit 1
	$INNER wait-for -S gate || exit 1
	wait_for_output yes $INNER show -gqv @released
)

result=0
for mode in new held other; do
	popup_reads_paste $mode || result=1
done
for mode in with after held other; do
	popup_accepts_cancel $mode || result=1
done
for mode in held other; do
	prompt_accepts_cancel $mode || result=1
done
exit "$result"
