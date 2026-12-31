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
wait_for_output 'Kitty 5' $OUTER display-message -pt: '#{pane_key_mode}' ||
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
	if [ "$4" = named ]; then
		$INNER send-keys "$wire" x || exit 1
	else
		$OUTER send-keys -H $(printf "$wire" | od -An -v -t x1) 78 ||
		    exit 1
	fi
	wait_until test -s "$OUT" || exit 1
	actual=$(tr -d ' \n' <"$OUT")
	if [ "$actual" != "$expected" ]; then
		echo "expected $expected, got $actual"
		exit 1
	fi
}

# Shifted Meta letters keep their case when sent to legacy programs.
check_key '\033[97;4u' 1b41

# Control uses the base layout key if the key is not ASCII.
check_key '\033[1089::99;5u' 03
check_key '\033[1093::91;5u' 1b
check_key '\033[233::50;5u' 00
check_key '\033[246::59;5u' 3b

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

# Reattach without Kitty support to test both xterm input formats.
$INNER set-option -as terminal-features ',*:extkeys:kittykeys@' || exit 1
$OUTER respawn-pane -k "$INNER attach-session" || exit 1
wait_for_output 'Ext 2' $OUTER display-message -pt: '#{pane_key_mode}' ||
	exit 1
check_shift_three '\033[35;6u'
check_shift_three '\033[27;6;35~'

exit 0
