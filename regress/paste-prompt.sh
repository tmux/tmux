#!/bin/sh

. ./regress-common.inc

TERM=screen
export TERM

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
INNER="$TEST_TMUX -LtestI$$ -f/dev/null"
OUTER="$TEST_TMUX -LtestO$$ -f/dev/null"

cleanup()
{
	stop_server $OUTER
	stop_server $INNER
}
trap cleanup 0
trap 'exit 1' 1 2 15

$INNER new -d -x80 -y10 'stty raw -echo; exec cat -v' || exit 1
$INNER set -g assume-paste-time 0 || exit 1
$OUTER new -d -x80 -y10 "$INNER attach" || exit 1
wait_for_clients 1 $INNER || exit 1

send_raw()
{
	$OUTER send-keys -H $(printf '%b' "$1" | od -An -v -tx1) || exit 1
}

value()
{
	$INNER show -gv @paste
}

pane_text()
{
	$INNER capture-pane -p | tr -d '\n'
}

# An incremental prompt applies the paste once, up to the first control.
$INNER command-prompt -i -p 'Paste>' 'set -ag @paste "%%"' || exit 1
wait_for_output = value || exit 1
send_raw '\033[200~abc\rignored\033[201~d'
wait_for_output '==abc=abcd' value || exit 1
send_raw '\003'

# A key prompt waits for a typed key.
$INNER command-prompt -b -k -p 'Key>' 'set -g @paste "%%"' || exit 1
wait_for_text 'Key>' $OUTER capture-pane -p || exit 1
send_raw '\033[200~a\033[201~b'
wait_for_output b value || exit 1

# A mouse move declined by a waiting prompt does not defer a paste past C-c.
$INNER set -g mouse on || exit 1
$INNER bind -n F1 command-prompt -p 'Blocking>' || exit 1
send_raw '\033OP'
wait_for_text 'Blocking>' $OUTER capture-pane -p || exit 1
send_raw '\033[<35;2;2M\033[200~leaked\033[201~\003z'
wait_for_output z pane_text || {
	printf 'pane received %s, expected z\n' "$(pane_text)" >&2
	exit 1
}

exit 0
