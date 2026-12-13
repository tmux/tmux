#!/bin/sh

. ./regress-common.inc

TERM=screen
export TERM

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

record()
{
	printf "stty raw -echo; printf '\\\\033[?2004h'; exec cat >%s" "$D/$1"
}

send_raw()
{
	$OUTER send-keys -t "$1" -H $(printf '%b' "$2" | od -An -v -tx1) ||
	    exit 1
}

recorded()
{
	od -An -v -tx1 "$D/$1" | tr -d ' \n'
}

assert_recorded()
{
	expected=$(printf '%b' "$2" | od -An -v -tx1 | tr -d ' \n')
	wait_for_output "$expected" recorded "$1" && return
	printf '%s: got %s, expected %s\n' "$1" "$(recorded "$1")" \
	    "$expected" >&2
	exit 1
}

reset_recording()
{
	$INNER respawn-pane -kt "$other" "$(record "$1")" || exit 1
	wait_for_output 1 $INNER display -pt "$other" '#{bracket_paste_flag}' ||
	    exit 1
}

first=$($INNER new -d -s original -x80 -y10 -P -F '#{pane_id}' \
    "$(record first)") ||
    exit 1
$INNER set -g assume-paste-time 0 || exit 1
$INNER set -g display-time 10000 || exit 1
$OUTER new -d -s one -x80 -y10 "$INNER attach" || exit 1
$OUTER new -d -s two -x80 -y10 "$INNER attach" || exit 1
wait_for_clients 2 $INNER || exit 1
wait_for_output 1 $INNER display -pt "$first" '#{bracket_paste_flag}' ||
    exit 1

# Reject a second client's paste once while the first pane is receiving one.
send_raw one '\033[200~ab'
wait_for_output 1b5b3230307e6162 recorded first || exit 1
send_raw two '\033[200~XY\033[201~'
wait_for_text 'Pane already receiving a paste' $OUTER capture-pane -pt two ||
    exit 1
messages=$($INNER show-messages | grep -c 'Pane already receiving a paste')
[ "$messages" -eq 1 ] || exit 1

# Changing the active pane leaves the original recipient in place.
other=$($INNER splitw -P -F '#{pane_id}' "$(record other)") || exit 1
wait_for_output 1 $INNER display -pt "$other" '#{bracket_paste_flag}' ||
    exit 1
send_raw one 'c\033[201~z'
wait_for_output 1b5b3230307e6162631b5b3230317e recorded first || exit 1
wait_for_output 7a recorded other || exit 1

# A pane's new process does not inherit its unfinished paste.
send_raw one '\033[200~ab'
wait_for_output 7a1b5b3230307e6162 recorded other || exit 1
reset_recording new
send_raw one 'c\033[201~z'
wait_for_output 7a recorded new || exit 1

# Disabling synchronized input closes that recipient's framing immediately.
$INNER set -w synchronize-panes on || exit 1
send_raw one '\033[200~ab'
assert_recorded first '\033[200~abc\033[201~\033[200~ab'
assert_recorded new 'z\033[200~ab'
$INNER select-pane -d -t "$first" || exit 1
assert_recorded first '\033[200~abc\033[201~\033[200~ab\033[201~'
send_raw one 'c'
assert_recorded new 'z\033[200~abc'
$INNER select-pane -e -t "$first" || exit 1
send_raw one 'd\033[201~'
assert_recorded new 'z\033[200~abcd\033[201~'
assert_recorded first '\033[200~abc\033[201~\033[200~ab\033[201~'
$INNER set -w synchronize-panes off || exit 1

# An open paste reaches its pane through a waiting prompt.
reset_recording waiting
$INNER bind -n F1 run-shell -d 1 '\;' command-prompt -p 'Waiting>' || exit 1
send_raw one '\033OP\033[200~ab'
assert_recorded waiting '\033[200~ab'
wait_for_text 'Waiting>' $OUTER capture-pane -pt one || exit 1
send_raw one 'c\033[201~'
assert_recorded waiting '\033[200~abc\033[201~'
send_raw one '\003'

# Timeout closes the pane's paste through both kinds of wait.
for waiting in prompt gate; do
	reset_recording "$waiting"
	if [ "$waiting" = prompt ]; then
		$INNER bind -n F1 run-shell -d 1 '\;' command-prompt -p 'Idle>' ||
		    exit 1
	else
		$INNER bind -n F1 run-shell -d 1 '\;' set -g @waiting yes '\;' \
		    wait-for gate || exit 1
	fi
	send_raw one '\033OP\033[200~ab\033[20'
	assert_recorded "$waiting" '\033[200~ab'
	if [ "$waiting" = prompt ]; then
		wait_for_text 'Idle>' $OUTER capture-pane -pt one || exit 1
	else
		wait_for_output yes $INNER show -gv @waiting || exit 1
	fi
	assert_recorded "$waiting" '\033[200~ab^[[20\033[201~'
	send_raw two '\033[200~XY\033[201~'
	assert_recorded "$waiting" '\033[200~ab^[[20\033[201~\033[200~XY\033[201~'
	if [ "$waiting" = prompt ]; then
		send_raw one '\003'
	else
		$INNER wait-for -S gate || exit 1
	fi
done

# A double-click generated during a paste waits for the gate without
# preventing timeout from releasing the pane for another client's paste.
reset_recording click
$INNER set -g mouse on || exit 1
$INNER bind -n DoubleClick1Pane send-keys -l D || exit 1
$INNER bind -n F1 run-shell -d 0.05 '\;' set -g @waiting click '\;' \
    wait-for gate || exit 1
click='\033[<0;2;7M\033[<0;2;7m'
send_raw one "$click$click\033OP\033[200~ab"
assert_recorded click '\033[200~ab'
wait_for_output click $INNER show -gv @waiting || exit 1
sleep 6
send_raw two '\033[200~XY\033[201~'
assert_recorded click '\033[200~ab\033[201~\033[200~XY\033[201~'
$INNER wait-for -S gate || exit 1
assert_recorded click '\033[200~ab\033[201~\033[200~XY\033[201~D'
$INNER set -g mouse off || exit 1

# Revoking write access closes the paste and drops the remaining text.
reset_recording readonly
send_raw one '\033[200~ab'
assert_recorded readonly '\033[200~ab'
client=$($OUTER display -pt one '#{pane_tty}') || exit 1
$INNER switch-client -rc "$client" || exit 1
send_raw one 'XY\033[201~'
assert_recorded readonly '\033[200~ab\033[201~'

# A client moved by session destruction discards the rest of its paste.
reset_recording replacement
doomed=$($INNER new -d -s doomed -x80 -y10 -P -F '#{pane_id}' \
    "$(record doomed)") || exit 1
$INNER set -t doomed detach-on-destroy off || exit 1
$INNER bind -n x send-keys -l X || exit 1
client=$($OUTER display -pt two '#{pane_tty}') || exit 1
$INNER switch-client -c "$client" -t doomed || exit 1
wait_for_output 1 $INNER display -pt "$doomed" '#{bracket_paste_flag}' ||
    exit 1
send_raw two '\033[200~ab'
assert_recorded doomed '\033[200~ab'
$INNER kill-session -t doomed || exit 1
wait_for_output original $INNER display -pc "$client" '#{client_session}' ||
    exit 1
send_raw two 'x\033[201~z'
assert_recorded replacement 'z'

exit 0
