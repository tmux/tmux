#!/bin/sh

# A bracketed paste from the outer terminal, including its start and end
# markers, bypasses key bindings and keeps its place among typed keys. The keys
# inside a paste are text, so a terminal reply in a paste is not used.

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
export PATH TERM LC_ALL

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
INNER="$TEST_TMUX -LtestI$$ -f/dev/null"
OUTER="$TEST_TMUX -LtestO$$ -f/dev/null"

. ./regress-common.inc

fail()
{
	echo "$*" >&2
	exit 1
}

cleanup()
{
	stop_server $OUTER
	stop_server $INNER
}
trap cleanup 0
trap 'exit 1' 1 2 15

$INNER new-session -d -s inner -x80 -y10 \
    "stty raw -echo; printf '\033[?2004h'; exec cat -v" || exit 1
$INNER set-option -g status off || exit 1
$INNER set-option -g assume-paste-time 0 || exit 1
$INNER set-option -s escape-time 20 || exit 1
$INNER unbind-key -a -T root || exit 1
$INNER unbind-key -a -T prefix || exit 1
$INNER bind-key -n Any send-keys -l '*' || exit 1
$INNER bind-key -n y wait-for blocked || exit 1
$INNER bind-key -T prefix x send-keys -l P || exit 1
$OUTER new-session -d -s outer -x80 -y10 "$INNER attach -t inner" || exit 1
$OUTER set-option -g assume-paste-time 0 || exit 1

wait_for_clients 1 $INNER || fail 'client did not attach'
wait_for_output 1 $INNER display-message -p '#{bracket_paste_flag}' ||
    fail 'pane did not enable bracketed paste'
client=$($INNER list-clients -F '#{client_name}')

send_raw()
{
	bytes=$(printf '%s' "$1" | od -An -v -tx1)
	$OUTER send-keys -H $bytes || exit 1
}

capture()
{
	$INNER capture-pane -p -t "$1" | tr -d '\n'
}

assert_output()
{
	wait_for_output "$2" capture "$1" ||
	    fail "got '$(capture "$1")', expected '$2'"
}

no_message()
{
	! output_has message $OUTER capture-pane -p
}

# Neither the markers nor an end marker outside a paste use the Any binding.
send_raw "$(printf '\033[200~a\033[201~\033[201~x')"
expected='^[[200~a^[[201~^[[201~*'
assert_output inner "$expected"

# A paste cancels the prefix, so the next key uses the root table.
$OUTER send-keys C-b || exit 1
send_raw "$(printf '\033[200~b\033[201~x')"
expected=$expected'^[[200~b^[[201~*'
assert_output inner "$expected"

# The second paste starts while y blocks the queue and the rest of it arrives
# before the queue is woken. It must reach the pane in order, not be lost.
send_raw "$(printf '\033[200~one\033[201~y\033[200~two')"
expected=$expected'^[[200~one^[[201~'
assert_output inner "$expected"
wait_for_output "$client" $INNER wait-for -l blocked ||
    fail 'y did not block the queue'
send_raw "$(printf 'three\033[201~x')"
sleep 1
$INNER wait-for -S blocked || exit 1
expected=$expected'^[[200~twothree^[[201~*'
assert_output inner "$expected"

# A message shown with -N ignores a paste as it does typed keys.
$INNER display-message -c "$client" -N -d 2000 message || exit 1
wait_for_text message $OUTER capture-pane -p || fail 'no message'
send_raw "$(printf '\033[200~c\033[201~')"
wait_until no_message || fail 'message did not close'
send_raw x
expected=$expected'*'
assert_output inner "$expected"

# A theme report is used when typed but is text inside a paste.
send_raw "$(printf '\033[?997;2n')"
wait_for_output light $INNER display-message -c "$client" -p \
    '#{client_theme}' || fail 'typed theme report was not used'
send_raw "$(printf '\033[200~\033[?997;1n\033[201~')"
expected=$expected'^[[200~^[[?997;1n^[[201~'
assert_output inner "$expected"
output_is light $INNER display-message -c "$client" -p '#{client_theme}' ||
    fail 'pasted theme report was used'

# With synchronized panes, only panes that enabled bracketed paste get the
# markers, whichever pane is active.
$INNER new-window -n sync \
    "stty raw -echo; printf '\033[?2004h'; exec cat -v" || exit 1
$INNER split-window -t sync "stty raw -echo; exec cat -v" || exit 1
$INNER set-option -w -t sync synchronize-panes on || exit 1
wait_for_output 1 $INNER display-message -p -t sync.0 \
    '#{bracket_paste_flag}' || fail 'pane did not enable bracketed paste'
send_raw "$(printf '\033[200~d\033[201~')"
assert_output sync.1 d
$INNER select-pane -t sync.0 || exit 1
send_raw "$(printf '\033[200~e\033[201~')"
assert_output sync.0 '^[[200~d^[[201~^[[200~e^[[201~'
assert_output sync.1 de

exit 0
