#!/bin/sh

# Test client-side Kitty keyboard protocol support: an outer tmux acts as a
# Kitty-capable terminal for the inner tmux which is the one under test. The
# inner tmux queries the outer one, the outer one replies, and the inner one
# then parses the key sequences sent to it.

PATH=/bin:/usr/bin
TERM=screen

. ./regress-common.inc

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
CONF=$(mktemp)

printf '%s\n' 'set -g extended-keys on' >"$CONF"

TMUX="$TEST_TMUX -LtestKIA$$ -f$CONF"
TMUX2="$TEST_TMUX -LtestKIB$$ -f$CONF"

trap 'rm -f "$CONF"; $TMUX kill-server 2>/dev/null; \
    $TMUX2 kill-server 2>/dev/null' 0 1 15

$TMUX2 new-session -d -x80 -y24 || exit 1
$TMUX new-session -d -x80 -y24 "$TMUX2 attach" || exit 1

exit_status=0

# Wait for the inner client to enable the requested protocol.
wait_for_mode()
{
	wait_for_output "$1" $TMUX display-message -pt: '#{pane_key_mode}'
}

# Check the key name produced from a wire sequence.
assert_key()
{
	keys=$1
	expected=$2

	$TMUX2 set-option -g @key '' || exit 1
	$TMUX2 command-prompt -bk 'set-option -g @key "%%"' || exit 1

	# Send raw bytes so the outer tmux does not encode them itself.
	raw=$(printf '%s' "$keys" | sed -e 's/Escape /\\033/g' -e 's/ //g')
	$TMUX send-keys -H $(printf "$raw" | od -An -v -t x1)
	wait_for_output "$expected" $TMUX2 show-option -gqv @key || :
	actual=$($TMUX2 show-option -gqv @key)
	if [ "$actual" = "$expected" ]; then
		[ -n "$VERBOSE" ] && echo "[PASS] $keys -> $actual"
	else
		echo "[FAIL] $keys -> $expected (got '$actual')"
		exit_status=1
	fi
}

# The inner tmux must detect the outer one and push its flags.
if ! wait_for_mode 'Kitty 5'; then
	echo "[FAIL] inner tmux did not enable the Kitty protocol"
	exit 1
fi

# Modifiers, including the Kitty-only Super and Hyper.
assert_key 'Escape [97;2u' 'A'
assert_key 'Escape [97;3u' 'M-a'
assert_key 'Escape [97;4u' 'M-A'
assert_key 'Escape [97;5u' 'C-a'
assert_key 'Escape [97;6u' 'C-S-a'
assert_key 'Escape [97;7u' 'C-M-a'
assert_key 'Escape [97;9u' 'Sp-a'
assert_key 'Escape [97;17u' 'Hp-a'
assert_key 'Escape [65;2u' 'A'

# Keys with a dedicated tmux key code.
assert_key 'Escape [9;5u' 'C-Tab'
assert_key 'Escape [9;2u' 'BTab'
assert_key 'Escape [13;5u' 'C-Enter'

# Omitted modifiers default to 1, including the cases from issue 6046.
assert_key 'Escape [27u' 'Escape'
assert_key 'Escape [27;1u' 'Escape'
assert_key 'Escape [13u' 'Enter'
assert_key 'Escape [9u' 'Tab'
assert_key 'Escape [127u' 'BSpace'
assert_key 'Escape [57399u' 'KP0'
assert_key 'Escape [57427u' 'KPBegin'

assert_key 'Escape [32;5u' 'C-Space'
assert_key 'Escape [127;5u' 'C-BSpace'

# Keys with a CSI final byte other than u.
assert_key 'Escape [1;5A' 'C-Up'
assert_key 'Escape [1;3D' 'M-Left'
assert_key 'Escape [1;5H' 'C-Home'
assert_key 'Escape [1;5P' 'C-F1'

# Functional and non-ASCII keys.
assert_key 'Escape [57399;5u' 'C-KP0'
assert_key 'Escape [233;5u' 'C-é'
assert_key 'Escape [128512;5u' 'C-😀'

# Alternate keys supply shifted characters for ordinary tmux bindings.
assert_key 'Escape [97:65;2u' 'A'
assert_key 'Escape [44:60;4u' 'M-<'
assert_key 'Escape [49:33;4u' 'M-!'
assert_key 'Escape [246:214;4u' 'M-Ö'
assert_key 'Escape [44:60;6u' 'C-S-,'
assert_key 'Escape [1092;5u' 'C-ф'
assert_key 'Escape [1092::97;5u' 'C-a'
assert_key 'Escape [1092::97;3u' 'M-ф'
assert_key 'Escape [233::50;5u' 'C-2'
assert_key 'Escape [97:65:97;5u' 'C-a'
assert_key 'Escape [97;5;97u' 'C-a'

# A repeat event is a key press, a release event is dropped. The C-b that
# follows shows that the sequence was consumed and not passed through.
assert_key 'Escape [97;5:1u' 'C-a'
assert_key 'Escape [97;5:2u' 'C-a'
assert_key 'Escape [97;5:3u Escape [98;5u' 'C-b'

# Unsupported events and code points are consumed without leaking bytes.
assert_key 'Escape [97;5:0u Escape [98;5u' 'C-b'
assert_key 'Escape [97;5:4u Escape [98;5u' 'C-b'
assert_key 'Escape [55296u Escape [98;5u' 'C-b'
assert_key 'Escape [1114112u Escape [98;5u' 'C-b'
assert_key 'Escape [57364u Escape [98;5u' 'C-b'
assert_key 'Escape [97:55296;2u Escape [98;5u' 'C-b'
assert_key 'Escape [97;;27u Escape [98;5u' 'C-b'
assert_key 'Escape [97;;1114112u Escape [98;5u' 'C-b'
long_text=$(printf '%0130d' 0)
assert_key "Escape [97;;${long_text}u Escape [98;5u" 'C-b'

# The Meta modifier bit is not representable and is dropped.
assert_key 'Escape [97;33u Escape [98;5u' 'C-b'

# Lock modifiers are ignored rather than dropping the key.
assert_key 'Escape [97;65u' 'a'
assert_key 'Escape [97;129u' 'a'

# Shifted letters also match ordinary bindings while report-all is active.
$TMUX2 respawn-pane -k \
    "stty raw -echo; printf '\033[>9u'; exec cat" || exit 1
wait_for_mode 'Kitty 13' || exit 1
$TMUX2 bind-key -n A set-option -g @uppercase yes || exit 1
$TMUX send-keys -H 1b 5b 39 37 3b 32 75 || exit 1
wait_for_output yes $TMUX2 show-option -gqv @uppercase || exit 1

# Preserve an Escape preceding an unmodified Kitty Escape key.
$TMUX2 set-option -g assume-paste-time 0 || exit 1
$TMUX2 set-option -g @escapes '' || exit 1
$TMUX2 bind-key -n Escape set-option -gF @escapes '#{@escapes}E' || exit 1
$TMUX send-keys -H 1b 1b 5b 32 37 75 || exit 1
wait_for_output EE $TMUX2 show-option -gqv @escapes || exit 1

$TMUX kill-server 2>/dev/null
$TMUX2 kill-server 2>/dev/null

exit $exit_status
