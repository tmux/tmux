#!/bin/sh

# Check Kitty input decoding, bindings and keypad navigation in nested tmux.

PATH=/bin:/usr/bin
TERM=screen

. ./regress-common.inc

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
DIR=$(test_tmpdir) || exit 1
CONF=$DIR/conf
INNER="$TEST_TMUX -LtestKbi$$ -f$CONF"
OUTER="$TEST_TMUX -LtestKbo$$ -f$CONF"

# Stop the test servers and remove their configuration.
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
$OUTER new-session -d -x80 -y24 "$INNER attach-session" || exit 1
wait_for_output 'Kitty 5' $OUTER display-message -pt: '#{pane_key_mode}' ||
	exit 1

# Send an already encoded Kitty key to the inner client.
send_wire()
{
	$OUTER send-keys -H $(printf "$1" | od -An -v -t x1)
}

# Check the key name seen by a command prompt.
assert_key()
{
	$INNER set-option -g @key '' || exit 1
	$INNER command-prompt -bk 'set-option -g @key "%%"' || exit 1
	send_wire "\033[$1" || exit 1
	wait_for_output "$2" $INNER show-option -gqv @key || exit 1
}

# Modifiers, including the Kitty-only Super and Hyper.
assert_key '97;2u' 'A'
assert_key '97;3u' 'M-a'
assert_key '97;4u' 'M-A'
assert_key '97;5u' 'C-a'
assert_key '97;6u' 'C-S-a'
assert_key '97;7u' 'C-M-a'
assert_key '97;9u' 'Sp-a'
assert_key '97;17u' 'Hp-a'
assert_key '65;2u' 'A'

# Keys with a dedicated tmux key code.
assert_key '9;5u' 'C-Tab'
assert_key '9;2u' 'BTab'
assert_key '13;5u' 'C-Enter'

# Omitted modifiers default to 1, including the cases from issue 6046.
assert_key '27u' 'Escape'
assert_key '27;1u' 'Escape'
assert_key '13u' 'Enter'
assert_key '9u' 'Tab'
assert_key '127u' 'BSpace'
assert_key '57399u' 'KP0'
assert_key '57427u' 'KPBegin'

assert_key '32;5u' 'C-Space'
assert_key '127;5u' 'C-BSpace'

# Keys with a CSI final byte other than u.
assert_key '1;5A' 'C-Up'
assert_key '1;3D' 'M-Left'
assert_key '1;5H' 'C-Home'
assert_key '1;5P' 'C-F1'

# Functional and non-ASCII keys.
assert_key '57399;5u' 'C-KP0'
assert_key '233;5u' 'C-é'
assert_key '128512;5u' 'C-😀'

# Alternate keys supply shifted characters for ordinary tmux bindings.
assert_key '97:65;2u' 'A'
assert_key '44:60;4u' 'M-<'
assert_key '49:33;4u' 'M-!'
assert_key '246:214;4u' 'M-Ö'
assert_key '44:60;6u' 'C-S-,'
assert_key '1092;5u' 'C-ф'
assert_key '1092::97;5u' 'C-a'
assert_key '1092::97;3u' 'M-ф'
assert_key '233::50;5u' 'C-2'
assert_key '97:65:97;5u' 'C-a'
assert_key '97;5;97u' 'C-a'

# Deliver repeat events and discard releases before the following C-b.
assert_key '97;5:1u' 'C-a'
assert_key '97;5:2u' 'C-a'
assert_key '97;5:3u\033[98;5u' 'C-b'

# Invalid events and genuine Meta are consumed before the following C-b.
long_text=$(printf '%0130d' 0)
for key in '97;5:0u' '97;5:4u' '55296u' '1114112u' '57364u' '97:55296;2u' \
    '97;;27u' '97;;1114112u' "97;;${long_text}u" '97;33u'; do
	assert_key "${key}\033[98;5u" C-b
done

# Lock modifiers do not affect binding names.
assert_key '97;65u' 'a'
assert_key '97;129u' 'a'

# Control shortcuts and the prefix use the base layout on a Russian keyboard.
$INNER bind-key -n C-a set-option -g @layout root || exit 1
send_wire '\033[1092::97;5u' || exit 1
wait_for_output root $INNER show-option -gqv @layout || exit 1
$INNER bind-key x set-option -g @layout prefix || exit 1
send_wire '\033[1080::98;5ux' || exit 1
wait_for_output prefix $INNER show-option -gqv @layout || exit 1

# Ordinary bindings work, but an explicit keypad binding takes precedence.
$INNER bind-key -n Left set-option -g @key ordinary || exit 1
send_wire '\033[57417u' || exit 1
wait_for_output ordinary $INNER show-option -gqv @key || exit 1
$INNER bind-key -n KPLeft set-option -g @key keypad || exit 1
send_wire '\033[57417u' || exit 1
wait_for_output keypad $INNER show-option -gqv @key || exit 1

# Copy mode and keys injected into its table use the same fallback.
$INNER set-option -g mode-keys emacs || exit 1
$INNER bind-key -Tcopy-mode Right set-option -g @copy typed || exit 1
$INNER copy-mode || exit 1
send_wire '\033[57418u' || exit 1
wait_for_output typed $INNER show-option -gqv @copy || exit 1
$INNER set-option -g @copy '' || exit 1
$INNER send-keys KPRight || exit 1
wait_for_output typed $INNER show-option -gqv @copy || exit 1
$INNER send-keys -X cancel || exit 1

# Keypad Left moves the prompt cursor and keypad Enter accepts the input.
$INNER command-prompt -b -p value 'set-option -g @prompt "%%"' || exit 1
send_wire 'ab\033[57417uX\033[57414u' || exit 1
wait_for_output aXb $INNER show-option -gqv @prompt || exit 1

# Keypad Home and Down move the menu selection.
$INNER bind-key -n C-y display-menu -T test \
    One o 'set-option -g @menu one' \
    Two t 'set-option -g @menu two' || exit 1
send_wire '\031\033[57423u\033[57420u\033[57414u' || exit 1
wait_for_output two $INNER show-option -gqv @menu || exit 1

# Keypad Down moves the selection in tree mode.
$INNER new-window -d 'sleep 60' || exit 1
$INNER choose-tree -w || exit 1
send_wire '\033[57420u\033[57414u' || exit 1
wait_for_output 1 $INNER display-message -p '#{window_index}' || exit 1
$INNER select-window -t:0 || exit 1
$INNER kill-window -t:1 || exit 1

# An unbound modifier must leave the prefix table active.
$INNER respawn-pane -k "printf '\033[>29u'; sleep 60" || exit 1
wait_for_output 'Kitty 29' $OUTER display-message -pt: '#{pane_key_mode}' ||
	exit 1
$INNER bind-key X set-option -g @prefix yes || exit 1
send_wire '\033[98;5u\033[57441;2u\033[120:88;2;88u' || exit 1
wait_for_output yes $INNER show-option -gqv @prefix || exit 1

# Strip only the modifier's own bit before looking up bindings.
$INNER bind-key -n LeftControl set-option -g @modifier ctrl || exit 1
$INNER bind-key -n C-RightShift set-option -g @modifier both || exit 1
$INNER bind-key -n LeftMeta set-option -g @modifier meta || exit 1
send_wire '\033[57442;5u' || exit 1
wait_for_output ctrl $INNER show-option -gqv @modifier || exit 1
send_wire '\033[57447;6u' || exit 1
wait_for_output both $INNER show-option -gqv @modifier || exit 1
send_wire '\033[57446;33u' || exit 1
wait_for_output meta $INNER show-option -gqv @modifier || exit 1

# Shifted letters and punctuation still match ordinary bindings.
$INNER bind-key -n A set-option -g @uppercase yes || exit 1
send_wire '\033[97;2u' || exit 1
wait_for_output yes $INNER show-option -gqv @uppercase || exit 1
$INNER bind-key -n 'M-<' set-option -g @shifted yes || exit 1
send_wire '\033[44:60;4u' || exit 1
wait_for_output yes $INNER show-option -gqv @shifted || exit 1

# Preserve an Escape preceding an unmodified Kitty Escape key.
$INNER set-option -g @escapes '' || exit 1
$INNER bind-key -n Escape set-option -gF @escapes '#{@escapes}E' || exit 1
send_wire '\033\033[27u' || exit 1
wait_for_output EE $INNER show-option -gqv @escapes || exit 1

exit 0
