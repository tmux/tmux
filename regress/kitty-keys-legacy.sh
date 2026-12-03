#!/bin/sh

# Translate Kitty input for a pane which uses legacy keyboard reporting.

PATH=/bin:/usr/bin
TERM=screen

. ./regress-common.inc

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
DIR=$(test_tmpdir) || exit 1
CONF=$DIR/conf
OUT=$DIR/out
INNER="$TEST_TMUX -LtestKli$$ -f$CONF"
OUTER="$TEST_TMUX -LtestKlo$$ -f$CONF"
key_number=0

# Stop the test servers and remove their captures.
cleanup()
{
	stop_server $OUTER
	stop_server $INNER
	rm -rf "$DIR"
}
trap cleanup 0
trap 'exit 1' 1 2 15

printf '%s\n' 'set -s extended-keys on' >"$CONF"
$INNER new-session -d -x80 -y24 'sleep 60' || exit 1
$OUTER new-session -d -x80 -y24 "$INNER attach-session" || exit 1
wait_for_output 'Kitty 1' $INNER list-clients -F '#{client_key_mode}' ||
	exit 1

# Capture a wire key followed by a marker, so dropped keys also fail.
check_key()
{
	wire=$1
	expected=${2}78
	count=$((${#expected} / 2))
	key_number=$((key_number + 1))

	: >"$OUT"
	$INNER respawn-pane -k \
	    "stty raw -echo; printf '${3}\033]2;ready$key_number\007'; dd bs=1 count=$count 2>/dev/null | od -An -v -t x1 >'$OUT'; sleep 60" || exit 1
	wait_for_output "ready$key_number" $INNER display-message -p \
	    '#{pane_title}' || exit 1
	$OUTER send-keys -H $(printf "$wire" | od -An -v -t x1) 78 || exit 1
	wait_until test -s "$OUT" || exit 1
	actual=$(tr -d ' \n' <"$OUT")
	if [ "$actual" != "$expected" ]; then
		echo "expected $expected, got $actual"
		exit 1
	fi
}

# Shifted Meta letters keep their case when sent to legacy programs.
check_key '\033[97;4u' 1b41

# Non-text keypad keys use their ordinary equivalents outside Kitty mode.
check_key '\033[57417u' 1b5b44
check_key '\033[57418u' 1b5b43
check_key '\033[57419u' 1b5b41
check_key '\033[57420u' 1b5b42
check_key '\033[57421u' 1b5b357e
check_key '\033[57422u' 1b5b367e
check_key '\033[57423u' 1b5b317e
check_key '\033[57424u' 1b5b347e
check_key '\033[57425u' 1b5b327e
check_key '\033[57426u' 1b5b337e
check_key '\033[57427~' 1b5b45
check_key '\033[57415u' 3d
check_key '\033[57416u' 2c
check_key '\033[57417;5u' 1b5b313b3544
check_key '\033[57427;5~' 1b5b313b3545
check_key '\033[57419u' 1b4f41 '\033[?1h'

exit 0
