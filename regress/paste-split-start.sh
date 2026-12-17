#!/bin/sh

# No key sends \033[201~. When the start marker is split between reads
# further apart than escape-time, its bytes are typed keys and reach the pane,
# so the end marker must reach the pane too and close the paste there. A key
# prompt opened afterwards must still wait for a typed key.

. ./regress-common.inc

PATH=/bin:/usr/bin
TERM=screen
export PATH TERM

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
INNER="$TEST_TMUX -LtestI$$ -f/dev/null"
OUTER="$TEST_TMUX -LtestO$$ -f/dev/null"
TMP=$(mktemp) || exit 1
prompt_pid=

cleanup()
{
	if [ -n "$prompt_pid" ]; then
		kill "$prompt_pid" 2>/dev/null
		wait "$prompt_pid" 2>/dev/null
	fi
	stop_server $OUTER
	stop_server $INNER
	rm -f "$TMP"
}
trap cleanup 0
trap 'exit 1' 1 2 15

fail()
{
	printf '%s\n' "$*" >&2
	exit 1
}

$INNER new-session -d -s inner -x80 -y10 \
    "stty raw -echo; printf '\033[?2004h'; exec cat -v" || exit 1
$INNER set-option -g assume-paste-time 0 || exit 1
$INNER set-option -s escape-time 10 || exit 1
$OUTER new-session -d -s outer -x80 -y10 "$INNER attach -t inner" || exit 1
$OUTER set-option -g assume-paste-time 0 || exit 1
wait_for_clients 1 $INNER || fail 'client did not attach'
wait_for_output 1 $INNER display-message -p '#{bracket_paste_flag}' ||
    fail 'pane did not enable bracketed paste'

send_raw()
{
	$OUTER send-keys -H $(printf '%b' "$1" | od -An -v -tx1) || exit 1
}

pane()
{
	$INNER capture-pane -p | tr -d '\n'
}

# Wait longer than escape-time even while the client waits for replies to its
# terminal queries.
expected=
n=0
for split in '\033' '\033[' '\033[200'; do
	n=$((n + 1))
	stream='\033[200~ab\033[201~'
	send_raw "$split"
	sleep 1
	send_raw "${stream#"$split"}"
	expected=$expected'^[[200~ab^[[201~'
	wait_for_output "$expected" pane ||
	    fail "split after $split: got '$(pane)', expected '$expected'"

	prompt="key-$n:"
	$INNER command-prompt -k -p "$prompt" "display-message -pl '%%'" \
	    >"$TMP" &
	prompt_pid=$!
	wait_for_text "$prompt" $OUTER capture-pane -p ||
	    fail "split after $split: no prompt"
	send_raw x
	wait_for_exit "$prompt_pid" || fail "split after $split: prompt waits"
	wait "$prompt_pid" || fail "split after $split: prompt failed"
	prompt_pid=
	[ "$(cat "$TMP")" = x ] ||
	    fail "split after $split: prompt read '$(cat "$TMP")', not x"
done

exit 0
