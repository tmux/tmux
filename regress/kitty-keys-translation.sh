#!/bin/sh

# Translate input for Kitty, VT10x and extended panes.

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

# Capture the translated key and a marker to detect dropped or extra bytes.
check_translation()
{
	wire=$1
	expected=$2
	count=$((${#expected} / 2))
	key_number=$((key_number + 1))

	: >"$OUT"
	$INNER respawn-pane -k \
	    "stty raw -echo; printf '${3}\033]2;ready$key_number\007';
	    dd bs=1 count=$count 2>/dev/null | od -An -v -t x1 >'$OUT';
	    sleep 60" || exit 1
	wait_for_output "ready$key_number" $INNER display-message -p \
	    '#{pane_title}' || exit 1
	if [ -n "$5" ]; then
		wait_for_output "Kitty $5" $OUTER display-message -pt: \
		    '#{pane_key_mode}' || exit 1
	fi
	case "$4" in
	named) $INNER send-keys "$wire" x || exit 1 ;;
	bytewise)
		for byte in $(printf "$wire" | od -An -v -t x1) 78; do
			$OUTER send-keys -H "$byte" || exit 1
		done
		;;
	*)
		$OUTER send-keys -H $(printf "$wire" | od -An -v -t x1) 78 ||
		    exit 1
		;;
	esac
	wait_until test -s "$OUT" || exit 1
	actual=$(tr -d ' \n' <"$OUT")
	if [ "$actual" != "$expected" ]; then
		echo "$wire: expected $expected, got $actual"
		exit 1
	fi
}

# Legacy and extended panes receive a literal x as the marker.
check_key()
{
	check_translation "$1" "${2}78" "$3" "$4"
}

# A Kitty pane may also encode the marker or request associated text.
check_kitty()
{
	flags=$1
	case $((flags & 24)) in
	24) marker='\033[120;;120u' ;;
	8) marker='\033[120u' ;;
	*) marker=x ;;
	esac
	client_flags=$((flags | 4))
	[ $((flags & 9)) -ne 0 ] || client_flags=5
	expected=$(printf "$3$marker" | od -An -v -t x1 | tr -d ' \n')
	check_translation "$2" "$expected" "\033[>${flags}u" "$4" "$client_flags"
}

# Legacy programs receive the shifted character, including Meta punctuation.
check_kitty 0 '\033[44:60;4u' '\033<'
check_kitty 0 '\033[49:33;4u' '\033!'
check_kitty 0 '\033[246:214;4u' '\033Ö'
check_kitty 4 '\033[44:60;4u' '\033<'

# Each enhancement independently controls the optional fields.
check_kitty 1 '\033[44:60;4u' '\033[44;4u'
check_kitty 5 '\033[44:60;4u' '\033[44:60;4u'
check_kitty 9 '\033[97:65;2;65u' '\033[97;2u'
check_kitty 13 '\033[97:65;2;65u' '\033[97:65;2u'
check_kitty 25 '\033[97:65;2;65u' '\033[97;2;65u'
check_kitty 29 '\033[97:65;2;65u' '\033[97:65;2;65u'

# Encoded keys retain lock modifiers without report-all.
check_kitty 1 '\033[99;69u' '\033[99;69u'
check_kitty 1 '\033[1;129A' '\033[1;129A'
check_kitty 5 '\033[1;65A' '\033[1;65A'

# Preserve the base layout, lock modifiers, and every associated code point.
check_kitty 29 '\033[1092::97;5u' '\033[1092::97;5u'
check_kitty 29 '\033[97;65;65u' '\033[97;65;65u'
check_kitty 29 '\033[101;;101:769u' '\033[101;;101:769u' bytewise
check_kitty 29 '\033[0;;128512u' '\033[0;;128512u'
check_kitty 29 '\033[57399;;48u' '\033[57399;;48u'
check_kitty 0 '\033[101;;101:769u' 'é'
check_kitty 1 '\033[101;;101:769u' 'é'

# Layout data belongs to an event, even when shifted characters coincide.
check_kitty 29 '\033[44:60;4u\033[46:60;4u' \
    '\033[44:60;4u\033[46:60;4u'
check_kitty 29 '<' '\033[60;;60u'
check_kitty 29 '\033[60;3u' '\033[60;3u'

# Shifted Meta letters keep their case when sent to legacy programs.
check_key '\033[97;4u' 1b41

# Control uses the base layout key if the key is not ASCII.
check_key '\033[1089::99;5u' 03
check_key '\033[1093::91;5u' 1b
check_key '\033[233::50;5u' 00
check_key '\033[246::59;5u' 3b

# Non-text keypad keys use their ordinary equivalents outside Kitty mode.
check_key '\033[57417u' 1b5b44
check_key '\033[57419u' 1b5b41
check_key '\033[57421u' 1b5b357e
check_key '\033[57423u' 1b5b317e
check_key '\033[57426u' 1b5b337e
check_key '\033[57427~' 1b5b45
check_key '\033[57415u' 3d
check_key '\033[57416u' 2c
check_key '\033[57417;5u' 1b5b313b3544
check_key '\033[57427;5~' 1b5b313b3545
check_key '\033[57419u' 1b4f41 '\033[?1h'

# Ctrl-Shift-/ is Ctrl-? when the terminal supplies the shifted key.
check_key '\033[47:63;6u' 7f

# Keep shifted punctuation without a control code.
check_key '\033[51:35;6u' 23
check_key '\033[44:60;6u' 3c
check_key '\033[91:123;6u' 7b
check_key '\033[50:64;6u' 00

# Use the shifted character even when it is not ASCII.
check_key '\033[51:163;6u' c2a3
check_key '\033[246:214;6u' c396
check_key '\033[246:214;8u' 1bc396

# Modified keypad keys use their ordinary equivalents.
check_key '\033[57414;2u' 0d
check_key '\033[57414;5u' 0d
check_key '\033[57413;5u' 2b
check_key '\033[57411;5u' 2a
check_key '\033[57414u' 1b4f4d '\033='
check_key S-KPEnter 0d '' named
check_key C-KP+ 2b '' named

# Meta keypad keys must agree across input sources and pane modes.
while read -r format mode enter one; do
	$INNER set-option -s extended-keys-format "$format" || exit 1
	for key in '\033[57414;3u' '\033\033OM'; do
		check_key "$key" "$enter" "$mode"
	done
	check_key M-KPEnter "$enter" "$mode" named
	for key in '\033[57400;3u' '\033\033Oq'; do
		check_key "$key" "$one" "$mode"
	done
	check_key M-KP1 "$one" "$mode" named
done <<'EOF'
csi-u \033[>4;0m 1b0d 1b31
csi-u \033[>4;1m 1b0d 1b31
csi-u \033[>4;2m 1b5b31333b3375 1b5b34393b3375
xterm \033[>4;1m 1b0d 1b31
xterm \033[>4;2m 1b5b32373b333b31337e 1b5b32373b333b34397e
EOF

# Use the shifted character with modifyOtherKeys, preserving the modifiers.
$INNER set-option -s extended-keys-format csi-u || exit 1
check_key S-KPEnter 1b5b31333b3275 '\033[>4;2m' named
check_key C-KP+ 1b5b34333b3575 '\033[>4;2m' named
check_key '\033[57414;2u' 1b5b31333b3275 '\033[>4;2m'
check_key '\033[57414;5u' 1b5b31333b3575 '\033[>4;2m'
check_key '\033[57413;5u' 1b5b34333b3575 '\033[>4;2m'
check_key '\033[47:63;6u' 1b5b36333b3675 '\033[>4;1m'
check_key '\033[45:95;6u' 1b5b39353b3675 '\033[>4;1m'
check_key '\033[51:35;6u' 1b5b33353b3675 '\033[>4;1m'
check_key '\033[97;6u' 1b5b36353b3675 '\033[>4;2m'
check_key '\033[97:65;6u' 1b5b36353b3675 '\033[>4;2m'
check_key '\033[44:60;6u' 1b5b36303b3675 '\033[>4;2m'
check_key '\033[97:65;4u' 1b5b36353b3475 '\033[>4;2m'
check_key '\033[44:60;4u' 1b5b36303b3475 '\033[>4;2m'
$INNER set-option -s extended-keys-format xterm || exit 1
check_key '\033[51:35;6u' 1b5b32373b363b33357e '\033[>4;1m'
check_key '\033[97:65;6u' 1b5b32373b363b36357e '\033[>4;2m'
check_key '\033[97:65;4u' 1b5b32373b343b36357e '\033[>4;2m'

# Neither legacy encoding can represent Super or Hyper.
check_key '\033[97;9u\033[97;17u' '' '\033[>4;2m'
check_key '\033[97;9u\033[97;17u' ''

# Check both mode 2 encodings of Ctrl-Shift-3.
check_shift_three()
{
	$INNER set-option -s extended-keys-format xterm || exit 1
	check_key "$1" 1b5b32373b363b33357e '\033[>4;2m'
	$INNER set-option -s extended-keys-format csi-u || exit 1
	check_key "$1" 1b5b33353b3675 '\033[>4;2m'
}
check_shift_three '\033[51:35;6u'

# Only the report-all pane receives printable keypad keys as sequences.
left=$($INNER display-message -p '#{pane_id}')
$INNER respawn-pane -k -t "$left" \
    "stty raw -echo; printf '\033[>1u'; cat >'$DIR/left'" || exit 1
wait_for_output 'Kitty 1' $INNER display-message -pt "$left" \
    '#{pane_key_mode}' || exit 1
right=$($INNER split-window -h -PF '#{pane_id}' \
    "stty raw -echo; printf '\033[>29u'; cat >'$DIR/right'") || exit 1
$INNER set-option -w synchronize-panes on || exit 1
wait_for_output 'Kitty 29' $OUTER display-message -pt: '#{pane_key_mode}' ||
	exit 1
keys=$(printf '\033[57441;2u\033[44:60;4u\033[57400;129;49u\033[57413;;43u')
$OUTER send-keys -H $(printf '%s' "$keys" | od -An -v -t x1) || exit 1
wait_for_output "$(printf '\033[44;4u1+')" cat "$DIR/left" || exit 1
wait_for_output "$keys" cat "$DIR/right" || exit 1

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

$INNER kill-pane -t "$right" || exit 1

# Reattach without Kitty support to test both xterm input formats.
$INNER set-option -as terminal-features ',*:extkeys:kittykeys@' || exit 1
$OUTER respawn-pane -k "$INNER attach-session" || exit 1
wait_for_output 'Ext 2' $OUTER display-message -pt: '#{pane_key_mode}' ||
	exit 1
check_shift_three '\033[35;6u'
check_shift_three '\033[27;6;35~'

exit 0
