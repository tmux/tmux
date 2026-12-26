#!/bin/sh

# Terminal replies must reach Kitty applications without key encoding.

PATH=/bin:/usr/bin
TERM=screen

. ./regress-common.inc

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
DIR=$(test_tmpdir) || exit 1
CONF=$DIR/conf
OUT=$DIR/out
INNER="$TEST_TMUX -LtestRpi$$ -f$CONF"
OUTER="$TEST_TMUX -LtestRpo$$ -f$CONF"
number=0

# Stop the private servers and remove captures.
cleanup()
{
	stop_server $OUTER
	stop_server $INNER
	rm -rf "$DIR"
}
trap cleanup 0
trap 'exit 1' 1 2 15

printf '%s\n' 'set -s extended-keys on' \
    'set -g assume-paste-time 0' 'set -s escape-time 60000' >"$CONF"
$INNER new-session -d -x80 -y24 'sleep 60' || exit 1
$OUTER new-session -d -x80 -y24 "$INNER attach-session" || exit 1
wait_for_output 'Kitty 5' $INNER list-clients -F '#{client_key_mode}' ||
	exit 1
$INNER bind-key -n '\;' set-option -g @reply-key yes || exit 1

# Wait for the complete capture and compare its bytes.
check_capture()
{
	expected=$1
	wait_until test -s "$OUT" || exit 1
	actual=$(tr -d ' \n' <"$OUT")
	if [ "$actual" != "$expected" ]; then
		echo "expected $expected, got $actual"
		exit 1
	fi
}

# Compare a terminal reply and a genuine Ctrl-A key in the requested mode.
check_reply()
{
	flags=$1
	reply=$2
	number=$((number + 1))
	expected=$(printf "$reply" | od -An -v -tx1 | tr -d ' \n')
	if [ "$flags" -eq 0 ]; then
		expected=${expected}01
	else
		expected=${expected}1b5b39373b3575
	fi
	count=$((${#expected} / 2))
	: >"$OUT"
	$INNER respawn-pane -k \
	    "stty raw -echo; printf '\033[>%su\033]2;ready$number\007' '$flags';
	dd bs=1 count=$count 2>/dev/null | od -An -v -tx1 >'$OUT';
	sleep 60" || exit 1
	wait_for_output "ready$number" $INNER display-message -p \
	    '#{pane_title}' || exit 1
	bytes=$(printf "$reply\033[97;5u" | od -An -v -tx1)
	if [ "$3" = bytewise ]; then
		for byte in $bytes; do
			$OUTER send-keys -H "$byte" || exit 1
		done
	else
		$OUTER send-keys -H $bytes || exit 1
	fi
	check_capture "$expected"
}

# These are the graphics probe identifiers used by Yazi.
for flags in 1 9 0; do
	check_reply "$flags" '\033_Gi=278941603;OK\033\\'
	check_reply "$flags" '\033_Gi=916472805;OK\033\\'
	check_reply "$flags" '\033[?62;52;c'
	check_reply "$flags" '\033[>1;2;3c'
	check_reply "$flags" '\033[?9u'
	check_reply "$flags" '\033[?12;2$y'
	check_reply "$flags" '\033[6;20;10t'
	check_reply "$flags" '\033P>|ReplyTest\033\\'
	check_reply "$flags" '\033]777;ReplyTest\007'
	check_reply "$flags" '\033_Gi=916472805;OK\033\\' bytewise
	check_reply "$flags" '\033[?62;52;c' bytewise
done

[ -z "$($INNER show-option -gqv @reply-key)" ] || exit 1

# A legacy outer terminal must also preserve replies for a Kitty application.
$OUTER set-option -s extended-keys off || exit 1
$OUTER respawn-pane -k "$INNER attach-session" || exit 1
wait_for_output Ext $INNER list-clients -F '#{client_key_mode}' || exit 1
check_reply 1 '\033_Gi=916472805;OK\033\\'
check_reply 1 '\033[?62;52;c'

# A terminal reply must not type into an open tmux prompt.
reply='\033_Gi=916472805;OK\033\\'
expected=$(printf "$reply" | od -An -v -tx1 | tr -d ' \n')
count=$((${#expected} / 2))
: >"$OUT"
$INNER respawn-pane -k \
    "stty raw -echo; printf '\033[>1u\033]2;prompt-ready\007';
	dd bs=1 count=$count 2>/dev/null | od -An -v -tx1 >'$OUT';
	sleep 60" || exit 1
wait_for_output prompt-ready $INNER display-message -p '#{pane_title}' ||
	exit 1
$INNER command-prompt -b -p waiting 'set-option -g @prompt "%%"' || exit 1
$OUTER send-keys -H $(printf "$reply\033[97;5ua\r" | od -An -v -tx1) ||
	exit 1
check_capture "$expected"
wait_for_output a $INNER show-option -gqv @prompt || exit 1

exit 0
