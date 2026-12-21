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

. ./regress-common.inc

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
$INNER set-option -as terminal-overrides ',*:Enbp@' || exit 1
$OUTER new-session -d -s outer -x80 -y10 "$INNER attach -t inner" || exit 1
$OUTER set-option -g assume-paste-time 0 || exit 1

wait_for_clients 1 $INNER || exit 1
wait_for_output 1 $INNER display-message -p '#{bracket_paste_flag}' || exit 1

send_raw()
{
	bytes=$(printf '%s' "$1" | od -An -v -tx1)
	$OUTER send-keys -H $bytes || exit 1
}

capture()
{
	$INNER capture-pane -p | tr -d '\n'
}

assert_output()
{
	wait_for_output "$1" capture || exit 1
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

# A default popup treats a pasted Ctrl-C as text and a typed one as cancel.
$INNER bind-key -n F1 display-popup -w 70 -h 8 \
    "stty raw -echo; printf ready; exec cat" || exit 1
$OUTER send-keys F1 || exit 1
assert_output ready
send_raw "$(printf '\033[200~a\003b\033[201~')"
assert_output 'readya^Cb'
send_raw "$(printf '\003')"
assert_output "$expected"

# With -E, check the exact bytes including both markers and the typed Ctrl-C.
$INNER bind-key -n F1 display-popup -E -w 70 -h 8 \
    "stty raw -echo; printf '\033[?2004hready\r\n'; \
    dd bs=1 count=15 2>/dev/null | od -An -v -tx1 | tr -d ' '; exec cat" ||
    exit 1
$OUTER send-keys F1 || exit 1
assert_output ready
send_raw "$(printf '\033[200~\003\033[201~\003')"
assert_output 'ready1b5b3230307e5e431b5b3230317e03'
$INNER display-popup -C || exit 1

# A timing-detected paste bypasses bindings and passes Ctrl-C through raw.
$INNER new-window "stty raw -echo; printf 'ready\r\n'; \
    dd bs=1 count=5 2>/dev/null | od -An -v -tx1 | tr -d ' '; exec cat" ||
    exit 1
assert_output ready
$INNER set-option -g assume-paste-time 1000 || exit 1
$INNER bind-key -n C-c send-keys -l bound || exit 1
send_raw "$(printf 'ab\003cd')"
assert_output 'ready6162036364'

exit 0
