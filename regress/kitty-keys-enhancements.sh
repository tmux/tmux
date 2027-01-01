#!/bin/sh

# Preserve alternate keys and associated text through client input and panes.

PATH=/bin:/usr/bin
TERM=screen

. ./regress-common.inc

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
DIR=$(test_tmpdir) || exit 1
CONF=$DIR/conf
OUT=$DIR/out
INNER="$TEST_TMUX -LtestKei$$ -f$CONF"
OUTER="$TEST_TMUX -LtestKeo$$ -f$CONF"
key_number=0

# Stop both test servers and remove their captures.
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
wait_for_output 'Kitty 5' $OUTER display-message -pt: '#{pane_key_mode}' ||
	exit 1

# Capture one key and an x marker in the application's requested format.
check_key()
{
	flags=$1
	wire=$2
	expected=$3
	case $((flags & 24)) in
	24) marker='\033[120;;120u' ;;
	8) marker='\033[120u' ;;
	*) marker=x ;;
	esac
	expected=$(printf "$expected$marker" | od -An -v -t x1 |
	    tr -d ' \n')
	count=$((${#expected} / 2))
	key_number=$((key_number + 1))
	client_flags=$((flags | 4))
	[ $((flags & 9)) -ne 0 ] || client_flags=5

	: >"$OUT"
	$INNER respawn-pane -k \
	    "stty raw -echo; printf '\033[>${flags}u\033]2;ready$key_number\007'; dd bs=1 count=$count 2>/dev/null | od -An -v -t x1 >'$OUT'; sleep 60" || exit 1
	wait_for_output "ready$key_number" $INNER display-message -p \
	    '#{pane_title}' || exit 1
	wait_for_output "Kitty $client_flags" $OUTER display-message -pt: \
	    '#{pane_key_mode}' || exit 1
	bytes=$(printf "$wire" | od -An -v -t x1)
	if [ "$4" = bytewise ]; then
		for byte in $bytes; do
			$OUTER send-keys -H "$byte" || exit 1
		done
		$OUTER send-keys -H 78 || exit 1
	else
		$OUTER send-keys -H $bytes 78 || exit 1
	fi
	wait_until test -s "$OUT" || exit 1
	actual=$(tr -d ' \n' <"$OUT")
	if [ "$actual" != "$expected" ]; then
		echo "flags $flags: expected $expected, got $actual"
		exit 1
	fi
}

# Legacy programs receive the shifted character, including Meta punctuation.
check_key 0 '\033[44:60;4u' '\033<'
check_key 0 '\033[49:33;4u' '\033!'
check_key 0 '\033[246:214;4u' '\033Ö'
check_key 4 '\033[44:60;4u' '\033<'

# Each enhancement independently controls the optional fields.
check_key 1 '\033[44:60;4u' '\033[44;4u'
check_key 5 '\033[44:60;4u' '\033[44:60;4u'
check_key 9 '\033[97:65;2;65u' '\033[97;2u'
check_key 13 '\033[97:65;2;65u' '\033[97:65;2u'
check_key 25 '\033[97:65;2;65u' '\033[97;2;65u'
check_key 29 '\033[97:65;2;65u' '\033[97:65;2;65u'

# Encoded keys retain lock modifiers without report-all.
check_key 1 '\033[99;69u' '\033[99;69u'
check_key 1 '\033[1;129A' '\033[1;129A'
check_key 5 '\033[1;65A' '\033[1;65A'

# Preserve the base layout, lock modifiers, and every associated code point.
check_key 29 '\033[1092::97;5u' '\033[1092::97;5u'
check_key 29 '\033[97;65;65u' '\033[97;65;65u'
check_key 29 '\033[101;;101:769u' '\033[101;;101:769u'
check_key 29 '\033[101;;101:769u' '\033[101;;101:769u' bytewise
check_key 29 '\033[0;;128512u' '\033[0;;128512u'
check_key 29 '\033[57399;;48u' '\033[57399;;48u'
check_key 0 '\033[101;;101:769u' 'é'
check_key 1 '\033[101;;101:769u' 'é'

# Layout data belongs to an event, even when shifted characters coincide.
check_key 29 '\033[44:60;4u\033[46:60;4u' \
    '\033[44:60;4u\033[46:60;4u'
check_key 29 '\033[44:60;4u' '\033[44:60;4u'
check_key 29 '\033[46:60;4u' '\033[46:60;4u'
check_key 29 '<' '\033[60;;60u'
check_key 29 '\033[60;3u' '\033[60;3u'

# Normalized characters continue to match tmux bindings.
$INNER bind-key -n 'M-<' set-option -g @shifted yes || exit 1
$OUTER send-keys -H 1b 5b 34 34 3a 36 30 3b 34 75 || exit 1
wait_for_output yes $INNER show-option -gqv @shifted || exit 1
$INNER unbind-key -n 'M-<' || exit 1

# Synchronized panes encode the same event with their own enhancements.
left=$($INNER display-message -p '#{pane_id}')
keypad=$(printf '\033[57400;129;49u\033[57413;;43u')
first=$(printf '\033[44;4u1+')
second=$(printf '\033[57441;2u\033[44:60;4u%s' "$keypad")
$INNER respawn-pane -k -t "$left" \
    "stty raw -echo; printf '\033[>1u\033]2;left\007';
	dd bs=1 count=${#first} 2>/dev/null | od -An -v -t x1 >'$DIR/left';
	sleep 60" || exit 1
wait_for_output left $INNER display-message -pt "$left" \
    '#{pane_title}' || exit 1
right=$($INNER split-window -h -PF '#{pane_id}' \
    "stty raw -echo; printf '\033[>29u\033]2;right\007';
	dd bs=1 count=${#second} 2>/dev/null | od -An -v -t x1 >'$DIR/right';
	sleep 60") || exit 1
wait_for_output right $INNER display-message -pt "$right" \
    '#{pane_title}' || exit 1
$INNER set-option -w synchronize-panes on || exit 1
$INNER select-pane -t "$right" || exit 1
wait_for_output 'Kitty 29' $OUTER display-message -pt: '#{pane_key_mode}' ||
	exit 1
$OUTER send-keys -H 1b 5b 35 37 34 34 31 3b 32 75 || exit 1
$OUTER send-keys -H 1b 5b 34 34 3a 36 30 3b 34 75 || exit 1

# Only the report-all pane should receive keypad text as key sequences.
$OUTER send-keys -H $(printf '%s' "$keypad" | od -An -v -t x1) || exit 1
wait_until test -s "$DIR/left" || exit 1
wait_until test -s "$DIR/right" || exit 1
printf '%s' "$first" | od -An -v -t x1 >"$DIR/expected-left"
printf '%s' "$second" | od -An -v -t x1 >"$DIR/expected-right"
diff -u "$DIR/expected-left" "$DIR/left" || exit 1
diff -u "$DIR/expected-right" "$DIR/right" || exit 1

# A legacy pane cannot prevent delivery to its synchronized Kitty peer.
$INNER respawn-pane -k -t "$left" 'sleep 60' || exit 1
$INNER select-pane -t "$left" || exit 1
wait_for_output 'Kitty 5' $OUTER display-message -pt: '#{pane_key_mode}' ||
	exit 1
keys=$(printf '\033[127;5u\033[27;5u')
$INNER respawn-pane -k -t "$right" \
    "stty raw -echo; printf '\033[>1u\033]2;peer\007';
	cat >'$DIR/peer'" || exit 1
wait_for_output peer $INNER display-message -pt "$right" '#{pane_title}' ||
	exit 1
$OUTER send-keys -H $(printf '%s' "$keys" | od -An -v -t x1) || exit 1
wait_for_output "$keys" cat "$DIR/peer" || exit 1

# Do not retry a synchronized key as literal text after delivery.
$INNER send-keys C-BSpace C-Escape x || exit 1
wait_for_output "${keys}${keys}x" cat "$DIR/peer" || exit 1

exit 0
