#!/bin/sh

# Control characters in a bracketed paste from the outer terminal reach the
# pane escaped, as with paste-buffer, and UTF-8 split across keys by the key
# timer reaches the pane unchanged.

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
export PATH TERM LC_ALL

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
INNER="$TEST_TMUX -LtestI$$ -f/dev/null"
OUTER="$TEST_TMUX -LtestO$$ -f/dev/null"

fail()
{
	printf '%s\n' "$*" >&2
	exit 1
}

cleanup()
{
	$OUTER kill-server 2>/dev/null
	$INNER kill-server 2>/dev/null
}
trap cleanup 0
trap 'exit 1' 1 2 15

# The pane echoes what it reads; a raw control character draws nothing.
$INNER new-session -d -s inner -x80 -y10 \
    "stty raw -echo; printf '\033[?2004h'; exec cat" || exit 1
$INNER set-option -g status off || exit 1
$INNER set-option -g assume-paste-time 0 || exit 1
$INNER set-option -s escape-time 20 || exit 1
$OUTER new-session -d -s outer -x80 -y10 "$INNER attach -t inner" || exit 1
$OUTER set-option -g assume-paste-time 0 || exit 1

i=0
while [ -z "$($INNER list-clients -F '#{client_name}')" ] ||
    [ "$($INNER display-message -p '#{bracket_paste_flag}')" != 1 ]; do
	[ "$i" -lt 100 ] || fail 'client did not attach or enable bracketed paste'
	sleep 0.05
	i=$((i + 1))
done

send_raw()
{
	bytes=$(printf '%s' "$1" | od -An -v -tx1)
	$OUTER send-keys -H $bytes || exit 1
}

assert_output()
{
	i=0
	while [ "$i" -lt 100 ]; do
		actual=$($INNER capture-pane -p | tr -d '\n')
		[ "$actual" = "$1" ] && return 0
		sleep 0.05
		i=$((i + 1))
	done
	fail "got '$actual', expected '$1'"
}

send_raw "$(printf '\033[200~a\003b\034c\032d\033[201~')"
expected='a^Cb^\c^Zd'
assert_output "$expected"

# Split a UTF-8 character so the key timer expires between its bytes.
send_raw "$(printf '\033[200~x\304')"
sleep 1
send_raw "$(printf '\203y\033[201~')"
expected=$expected'xăy'
assert_output "$expected"

exit 0
