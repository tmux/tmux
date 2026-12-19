#!/bin/sh

# Kitty keypad navigation also works with ordinary tmux bindings and prompts.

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
wait_for_output 'Kitty 1' $INNER list-clients -F '#{client_key_mode}' ||
	exit 1

# Send an already encoded Kitty key to the inner client.
send_wire()
{
	$OUTER send-keys -H $(printf "$1" | od -An -v -t x1)
}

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
send_wire '\031\033[57423u\033[57420u\r' || exit 1
wait_for_output two $INNER show-option -gqv @menu || exit 1

exit 0
