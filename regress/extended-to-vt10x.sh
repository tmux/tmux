#!/bin/sh

# Translate extended keys for a pane which uses legacy keyboard reporting.

PATH=/bin:/usr/bin
TERM=screen

. ./regress-common.inc

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
DIR=$(test_tmpdir) || exit 1
CONF=$DIR/conf
OUT=$DIR/out
INNER="$TEST_TMUX -LtestVti$$ -f$CONF"
OUTER="$TEST_TMUX -LtestVto$$ -f/dev/null"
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

printf '%s\n' 'set -s extended-keys on' \
    'set -g assume-paste-time 0' >"$CONF"
$INNER new-session -d -x80 -y24 'sleep 60' || exit 1
# Do not negotiate a different protocol with the inner client.
$OUTER new-session -d -x80 -y24 'sleep 60' || exit 1
$OUTER set-option -s extended-keys off || exit 1
$OUTER respawn-pane -k "$INNER attach-session" || exit 1
wait_for_clients 1 $INNER || exit 1

# Check both modifyOtherKeys formats and include a final marker.
check_key()
{
	number=$1
	mod=$2
	expected=${3}${3}78
	key_number=$((key_number + 1))
	$INNER respawn-pane -k \
	    "stty raw -echo; printf '\033]2;ready$key_number\007';
	    exec cat >'$OUT'" || exit 1
	wait_for_output "ready$key_number" $INNER display-message -p \
	    '#{pane_title}' || exit 1
	bytes=$(printf '\033[%u;%uu\033[27;%u;%u~x' \
	    "$number" "$mod" "$mod" "$number" | od -An -v -t x1)
	$OUTER send-keys -H $bytes || exit 1
	wait_for_output "$expected" read_hex || exit 1
}

# Read the full pane output without terminal processing.
read_hex()
{
	od -An -v -t x1 "$OUT" | tr -d ' \n'
}

check_key 127 5 08
check_key 27 5 1b
check_key 127 7 1b08
check_key 27 7 1b1b
check_key 33 6 21
check_key 35 6 23
check_key 36 6 24
check_key 37 6 25
check_key 38 6 26
check_key 42 6 2a
check_key 60 6 3c
check_key 123 6 1b
check_key 35 8 1b23
check_key 63 6 7f
check_key 64 6 00
check_key 95 6 1f
