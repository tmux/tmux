#!/bin/sh

# Test pane keyboard state and the encoding of synthetic keys.

PATH=/bin:/usr/bin
TERM=screen

. ./regress-common.inc

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
DIR=$(test_tmpdir) || exit 1
OUT=$DIR/out
TMUX="$TEST_TMUX -LtestK$$ -f/dev/null"

# Stop the server and remove its captures.
cleanup()
{
	stop_server $TMUX
	rm -rf "$DIR"
}
trap cleanup 0
trap 'exit 1' 1 2 15

$TMUX new-session -d -x80 -y24 || exit 1
$TMUX set-option -s extended-keys on || exit 1

# Collect query replies or send a key after the pane changes mode.
check_output()
{
	request=$1
	expected=$2
	shift 2
	count=$((${#expected} / 2))
	: >"$OUT"
	$TMUX respawn-pane -k "stty raw -echo; printf '$request';
	    dd bs=1 count=$count 2>/dev/null | od -An -v -t x1 >'$OUT';
	    sleep 60" || exit 1
	if [ "$#" -gt 0 ]; then
		wait_for_output "Kitty $1" $TMUX display-message -p \
		    '#{pane_key_mode}' || exit 1
		shift
		$TMUX send-keys "$@" || exit 1
	fi
	wait_until test -s "$OUT" || exit 1
	actual=$(tr -d ' \n' <"$OUT")
	if [ "$actual" != "$expected" ]; then
		echo "$request $*: expected $expected, got $actual"
		exit 1
	fi
}

# "always" forces modifyOtherKeys mode 1 without enabling Kitty.
$TMUX set-option -s extended-keys always || exit 1
check_output '\033[>0u\033[?u' 1b5b3f3075
wait_for_output 'Ext 1' $TMUX display-message -p '#{pane_key_mode}' || exit 1
$TMUX set-option -s extended-keys on || exit 1
check_output '\033[>4;2m\033[?u' 1b5b3f3075

# Replace, enable and disable flags without changing saved entries.
check_output '\033[=1u\033[=8;2u\033[?u\033[=1;3u\033[?u' \
    1b5b3f39751b5b3f3875
check_output '\033[=31u\033[?u' 1b5b3f323975
check_output '\033[=8u\033[=1;0u\033[?u' 1b5b3f3875
check_output '\033[=8u\033[=1;4u\033[?u' 1b5b3f3875

# An explicit zero pops nothing and an omitted count pops one entry.
check_output '\033[>1u\033[>8u\033[<0u\033[?u\033[<u\033[?u' \
    1b5b3f38751b5b3f3175
check_output '\033[>1u\033[>8u\033[<2u\033[?u' 1b5b3f3075

# Nested pushes restore every earlier mode, including after a set request.
push='\033[>1u\033[>5u\033[>9u'
pop='\033[<u\033[?u'
check_output "$push\033[>29u$pop$pop$pop$pop" 1b5b3f39751b5b3f35751b5b3f31751b5b3f3075
check_output "$push\033[=29u$pop$pop$pop" 1b5b3f35751b5b3f31751b5b3f3075
check_output "$push\033[>29u\033[<2u\033[?u\033[<2u\033[?u" 1b5b3f35751b5b3f3075
check_output '\033[>1u\033[>5u\033[<1000000u\033[?u' 1b5b3f3075

# A full stack evicts the oldest mode and accepts the new push.
request='\033[=9u'
i=0
while [ "$i" -lt 32 ]; do
	request="$request\033[>1u"
	i=$((i + 1))
done
check_output "$request\033[>29u\033[?u\033[<32u\033[?u\033[<u\033[?u" \
    1b5b3f3239751b5b3f31751b5b3f3075

# Main-screen flags and saved modes survive an alternate-screen visit.
alt='\033[?1049h'
main='\033[?1049l'
check_output "$push$alt\033[>13u\033[>25u\033[>29u\033[<2u\033[?u$main$pop$pop$pop" \
    1b5b3f3133751b5b3f35751b5b3f31751b5b3f3075

# Re-entering the alternate screen restores its flags and stack.
check_output "\033[>1u$alt\033[>5u\033[>29u$main\033[?u$alt\033[?u$pop" \
    1b5b3f31751b5b3f3239751b5b3f3575

# Disabling extended keys clears active and saved modes on both screens.
$TMUX respawn-pane -k "printf '\033[>4;2m\033[>5u\033[?1049h\033[>9u\033[>29u';
    $TMUX wait-for resume; printf '\033[<u\033[?1049l\033]2;done\007';
    sleep 60" || exit 1
wait_for_output 'Kitty 29' $TMUX display-message -p '#{pane_key_mode}' ||
	exit 1
$TMUX set-option -s extended-keys off || exit 1
wait_for_output VT10x $TMUX display-message -p '#{pane_key_mode}' || exit 1
$TMUX wait-for -S resume || exit 1
wait_for_output done $TMUX display-message -p '#{pane_title}' || exit 1
$TMUX set-option -s extended-keys on || exit 1
wait_for_output VT10x $TMUX display-message -p '#{pane_key_mode}' || exit 1

# RIS clears the current flags and every saved mode on this screen.
check_output '\033[>1u\033[>5u\033[>9u\033c\033[<2u\033[?u' 1b5b3f3075

# Kitty takes precedence over modifyOtherKeys and popping restores that mode.
check_output '\033[>4;2m\033[>1u\033[?u\033[<u\033[?u' \
    1b5b3f31751b5b3f3075
wait_for_output 'Ext 2' $TMUX display-message -p '#{pane_key_mode}' || exit 1

# Send one named key with the requested enhancements.
check_key()
{
	check_output "${4}\033[>${1}u" "$3" "$1" "$2"
}

check_key 1 C-S-a 1b5b39373b3675
check_key 8 a 1b5b393775

# Flag 1 preserves unmodified keys and disambiguates every modified form.
check_key 1 Enter 0d
check_key 1 Tab 09
check_key 1 BSpace 7f
check_key 1 S-Enter 1b5b31333b3275
check_key 1 s-Enter 1b5b31333b3275
check_key 1 sp-a 1b5b39373b3975
check_key 1 HP-a 1b5b39373b313775
check_key 1 C-SP-hp-a 1b5b39373b323975
check_key 1 C-Enter 1b5b31333b3575
check_key 1 C-S-Enter 1b5b31333b3675
check_key 1 M-Enter 1b5b31333b3375
check_key 1 S-Tab 1b5b393b3275
check_key 1 BTab 1b5b393b3275
check_key 1 C-Tab 1b5b393b3575
check_key 1 M-Tab 1b5b393b3375
check_key 1 S-BSpace 1b5b3132373b3275
check_key 1 C-BSpace 1b5b3132373b3575
check_key 1 M-BSpace 1b5b3132373b3375

# Uppercase ASCII uses a lowercase code point and the Shift modifier.
check_key 9 A 1b5b39373b3275
check_key 1 C-A 1b5b39373b3675
check_key 1 M-Z 1b5b3132323b3475
check_key 1 C-é 1b5b3233333b3575
check_key 1 C-😀 1b5b3132383531323b3575

# A standalone modifier press includes its own bit.
check_key 29 LeftControl 1b5b35373434323b3575
check_key 29 LeftMeta 1b5b35373434363b333375
check_key 29 C-RightShift 1b5b35373434373b3675

# Function keys use canonical CSI sequences under flag 1 as well.
check_key 1 F1 1b5b50
check_key 1 F2 1b5b51
check_key 1 F3 1b5b31337e
check_key 1 F4 1b5b53
check_key 1 Home 1b5b48
check_key 1 End 1b5b46
check_key 1 Up 1b5b41 '\033[?1h'

# Modified F3 must be distinct from a cursor position report under flag 1.
check_key 1 S-F3 1b5b31333b327e

# Non-text keypad keys stay distinct under flag 1.
check_key 1 KPBegin 1b5b35373432377e
check_key 1 S-KPBegin 1b5b35373432373b327e
check_key 9 KPBegin 1b5b35373432377e

# The modifyOtherKeys output format does not change Kitty encoding.
for format in csi-u xterm; do
	$TMUX set-option -s extended-keys-format "$format" || exit 1
	check_key 1 C-a 1b5b39373b3575
done

# Only unmodified and shifted text gets an associated text field.
check_output '\033[>29u' \
    1b5b39373b3b3937751b5b39373a36353b323b3635751b5b39373a36353b3475 29 a A M-A

exit 0
