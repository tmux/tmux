#!/bin/sh

# A bracketed paste from the outer terminal is text. Its control characters
# reach the pane escaped like paste-buffer, with UTF-8 unchanged, and nothing
# in it is parsed as keys, mouse events or replies. No popup, prompt, menu,
# key binding or dead pane acts on it, and it goes only where it started. A
# paste whose end is lost ends after five seconds without input.

. ./regress-common.inc

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
export PATH TERM LC_ALL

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

fail()
{
	printf '%s\n' "$*" >&2
	exit 1
}

# Pane command that saves every byte it reads to FILE in raw mode, so nothing
# acts on them. It asks for bracketed paste unless MODE is "off"; READER
# replaces cat.
record()
{
	file=$D/$1
	reader=${3:-cat}
	if [ "$2" = off ]; then
		printf "stty raw -echo; exec %s >%s" "$reader" "$file"
	else
		printf "stty raw -echo; printf '\\\\033[?2004h'; exec %s >%s" \
		    "$reader" "$file"
	fi
}

hex()
{
	printf '%b' "$1" | od -An -v -tx1 | tr -d ' \n'
}

bytes()
{
	[ -f "$D/$1" ] && od -An -v -tx1 "$D/$1" | tr -d ' \n'
}

# assert_bytes FILE EXPECTED: wait until FILE holds exactly EXPECTED.
assert_bytes()
{
	expected=$(hex "$2")
	wait_for_output "$expected" bytes "$1" ||
	    fail "$1: got $(bytes "$1"), expected $expected"
}

send()
{
	$OUTER send-keys -H $(printf '%b' "$1" | od -An -v -tx1) || exit 1
}

count()
{
	$INNER "$@" -F x | grep -c x
}

option()
{
	$INNER show-options -gv @x 2>/dev/null
}

screen_has()
{
	wait_for_text "$1" $OUTER capture-pane -p -t outer || fail "no $1"
}

bracketed_panes_are()
{
	output_is "$1" sh -c "$INNER list-panes -t inner \
	    -F '#{bracket_paste_flag}' | grep -c 1"
}

# start [MODE] [ATTACH-FLAGS]: fresh servers with one recording pane.
start()
{
	stop_server $OUTER
	stop_server $INNER
	rm -f -- "$D"/pane "$D"/popup "$D"/other
	$INNER new-session -d -s inner -x80 -y20 "$(record pane "$1")" ||
	    exit 1
	$INNER set-option -g status off || exit 1
	$INNER set-option -g assume-paste-time 0 || exit 1
	$INNER set-option -g focus-events on || exit 1
	$INNER set-option -s escape-time 20 || exit 1
	$OUTER new-session -d -s outer -x80 -y20 \
	    "$INNER attach $2 -t inner" || exit 1
	wait_for_clients 1 $INNER || fail 'client did not attach'
	CLIENT=$($INNER list-clients -F '#{client_name}')
	wait_until test -f "$D/pane" || fail 'pane did not start'
	[ "$1" = off ] || wait_until bracketed_panes_are 1 ||
	    fail 'pane did not enable bracketed paste'
}

# popup FLAGS [READER]: open a recording popup.
popup()
{
	$INNER display-popup -c "$CLIENT" $1 "$(record popup on "$2")" &
	wait_until test -f "$D/popup" || fail 'popup did not start'
	wait_until bracketed_panes_are 2 ||
	    fail 'popup did not enable bracketed paste'
}

# Every C0 control and DEL is escaped except BEL, BS, HT, LF and CR, whether
# or not the pane asked for bracketed paste. A typed C-c still arrives.
start
send '\033[200~\0\001\002\003\004\005\006\007\010\011\012\013\014\015\016\017'
send '\020\021\022\023\024\025\026\027\030\031\032\033\034\035\036\037\177'
send '\033[201~'
assert_bytes pane '\033[200~^@^A^B^C^D^E^F\007\010\011\012^K^L\015^N^O'\
'^P^Q^R^S^T^U^V^W^X^Y^Z^[^\\^]^^^_^?\033[201~'
send '\003'
assert_bytes pane '\033[200~^@^A^B^C^D^E^F\007\010\011\012^K^L\015^N^O'\
'^P^Q^R^S^T^U^V^W^X^Y^Z^[^\\^]^^^_^?\033[201~\003'

start off
send '\033[200~a\003b\033[201~'
assert_bytes pane 'a^Cb'

# UTF-8 split by the key timer arrives unchanged. A start marker, focus report,
# mouse event or extended key inside a paste is text, and a gap shorter than
# the timeout does not end the paste.
start
send '\033[200~x\304'
sleep 1
send '\203\033[200~\033[I\033[<0;1;1M\033[99;5uy\033[201~'
assert_bytes pane '\033[200~x\304\203^[[200~^[[I^[[<0;1;1M^[[99;5uy\033[201~'
send '\033[200~\033]52;c;YWJj\007\033[201~'
assert_bytes pane '\033[200~x\304\203^[[200~^[[I^[[<0;1;1M^[[99;5uy\033[201~'\
'\033[200~^[]52;c;YWJj\007\033[201~'
[ -z "$($INNER list-buffers)" ] || fail 'pasted OSC 52 set a buffer'

# A popup gets the paste escaped, C-c in a paste does not close a popup
# without -E, and nothing reaches the pane behind it or a key binding.
start
popup -E
send '\033[200~a\003b\033[99;5uc\033[201~'
assert_bytes popup '\033[200~a^Cb^[[99;5uc\033[201~'

start
popup
send '\033[200~a\003\002c\r\033[201~'
assert_bytes popup '\033[200~a^C^Bc\r\033[201~'
[ "$(count list-panes -t inner)" = 2 ] || fail 'pasted C-c closed the popup'
send '\003'
wait_until output_is 1 count list-panes -t inner ||
    fail 'typed C-c did not close the popup'
send 'z'
assert_bytes pane 'z'
[ "$(count list-windows -t inner)" = 1 ] || fail 'paste ran a key binding'

# A popup is never synchronized with the panes behind it.
start
$INNER set-option -w -t inner synchronize-panes on || exit 1
popup -E
send '\033[200~a\003b\033[201~'
assert_bytes popup '\033[200~a^Cb\033[201~'
$INNER display-popup -C -c "$CLIENT" || exit 1
wait_until output_is 1 count list-panes -t inner || fail 'popup did not close'
send 'z'
assert_bytes pane 'z'

# A paste stays with a popup that exits: the rest is not sent to the pane.
start
popup -E 'head -c10'
send '\033[200~0123'
wait_until output_is 1 count list-panes -t inner || fail 'popup did not exit'
send '45\r\033[201~'
send 'z'
assert_bytes pane 'z'

# A prompt takes text up to the first control character and does not run it.
start
$INNER command-prompt -t "$CLIENT" -p 'Q>' 'set -g @x "%%"' &
screen_has 'Q>'
send '\033[200~abc\rdef\033[201~'
screen_has 'Q> abc'
send '\r'
wait_for_output abc option || fail "prompt got $(option)"
send 'z'
assert_bytes pane 'z'

start
$INNER command-prompt -b -P -t "$CLIENT" -p 'P>' 'set -g @x "%%"' || exit 1
screen_has 'P>'
send '\033[200~abc\rdef\033[201~'
screen_has 'P> abc'
send '\r'
wait_for_output abc option || fail "pane prompt got $(option)"
send 'z'
assert_bytes pane 'z'

# A paste just after a key that opens the prompt goes to the prompt.
start
send '\002:\033[200~abc\rdef\033[201~'
screen_has ':abc'
send '\003'
send 'z'
assert_bytes pane 'z'

# A confirmation prompt, a key prompt, a menu and a dead pane waiting for a key
# ignore pastes.
start
$INNER confirm-before -t "$CLIENT" -p 'C>' 'set -g @x yes' &
screen_has 'C>'
send '\033[200~y\033[201~'
send 'y'
wait_for_output yes option || fail 'confirmation prompt lost'
send 'z'
assert_bytes pane 'z'

start
$INNER command-prompt -k -t "$CLIENT" -p 'K>' 'set -g @x "%%"' &
screen_has 'K>'
send '\033[200~ab\033[201~'
send 'q'
wait_for_output q option || fail "key prompt got $(option)"
send 'z'
assert_bytes pane 'z'

start
$INNER display-menu -c "$CLIENT" -x0 -y0 'Set' s 'set -g @x yes' &
screen_has 'Set'
send '\033[200~s\033[201~'
send 's'
wait_for_output yes option || fail 'menu lost'
send 'z'
assert_bytes pane 'z'

start
$INNER set-option -g remain-on-exit key || exit 1
$INNER new-window -t inner 'exit 0' || exit 1
screen_has 'Pane is dead'
send '\033[200~ab\033[201~'
send 'z'
wait_until output_is 1 count list-windows -t inner ||
    fail 'dead pane not closed by a key'
send 'w'
assert_bytes pane 'w'

start
$INNER set-option -g display-panes-time 10000 || exit 1
send '\002q'
sleep 0.5
send '\033[200~ab\033[201~'
send 'z'
send 'y'
assert_bytes pane 'y'

# A paste keeps its place among typed keys around a key that runs a command.
start
$INNER bind-key -n F12 run-shell 'sleep 0.5' || exit 1
send '\033[24~a\033[200~bc\033[201~d'
assert_bytes pane 'a\033[200~bc\033[201~d'

# Synchronized panes get the same text, with markers only where asked for.
start
$INNER split-window -t inner "$(record other off)" || exit 1
wait_until test -f "$D/other" || fail 'second pane did not start'
$INNER select-pane -t inner:0.0 || exit 1
$INNER set-option -w -t inner synchronize-panes on || exit 1
send '\033[200~a\003b\033[201~'
assert_bytes pane '\033[200~a^Cb\033[201~'
assert_bytes other 'a^Cb'

# A read-only client pastes nothing. A pending prefix is cancelled by a paste
# without losing its start marker.
start on -r
send '\033[200~ab\033[201~'
send 'z'
sleep 0.5
assert_bytes pane ''

start
send '\002'
send '\033[200~ab\033[201~'
send 'c'
assert_bytes pane '\033[200~ab\033[201~c'
[ "$(count list-windows -t inner)" = 1 ] || fail 'prefix survived a paste'

# The start and end are found even if user-keys has the same sequences, and
# an end split by a pause is still the end.
start
$INNER set-option -s user-keys[0] "$(printf '\033[200~')" || exit 1
$INNER set-option -s user-keys[1] "$(printf '\033[201~')" || exit 1
send '\033[200~ab\033[201~z'
assert_bytes pane '\033[200~ab\033[201~z'
send '\033[200~cd\033[20'
sleep 1
send '1~y'
assert_bytes pane '\033[200~ab\033[201~z\033[200~cd\033[201~y'

# A paste whose end is lost ends after five seconds without input and its pane
# gets the end. A late end marker is dropped and typed keys work again.
start
$INNER set-option -s user-keys[0] "$(printf '\033[201~')" || exit 1
$INNER bind-key -n User0 set -g @x late || exit 1
send '\033[200~abc'
assert_bytes pane '\033[200~abc'
sleep 4
assert_bytes pane '\033[200~abc\033[201~'
send '\033[201~z'
assert_bytes pane '\033[200~abc\033[201~z'
[ -z "$(option)" ] || fail 'late paste end ran a key binding'

start
send '\033[200~abc\033[20'
assert_bytes pane '\033[200~abc'
sleep 4
assert_bytes pane '\033[200~abc^[[20\033[201~'

# Slow input keeps one paste going past five seconds.
start
send '\033[200~a'
for i in 1 2 3 4 5 6; do
	sleep 1
	send 'b'
done
send '\033[201~'
assert_bytes pane '\033[200~abbbbbb\033[201~'

exit 0
