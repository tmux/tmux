#!/bin/sh

. ./regress-common.inc

# Observe a nested client's cursor colour in the outer pane, and its cursor
# style escape sequences through a pipe. Pane prompts must use their own
# cursor settings and restore the pane cursor when they close.

PATH=/bin:/usr/bin
TERM=tmux-256color
export TERM

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
OUT="$TEST_TMUX -LcursorA$$ -f/dev/null"
IN="$TEST_TMUX -LcursorB$$ -f/dev/null"
log=$(mktemp) || exit 1
trap '$OUT kill-server 2>/dev/null; $IN kill-server 2>/dev/null; rm -f "$log"' EXIT

fail() {
	echo "[FAIL] $*"
	exit 1
}

style_seen() {
	tail -c +"$((offset + 1))" "$log" |
	    grep -qF "$(printf '\033[%s q' "$1")"
}

check() {
	wait_for_output "$1" $OUT display -p '#{cursor_colour}' ||
	    fail "$2: expected cursor colour $1"
	if [ -n "$3" ]; then
		wait_until style_seen "$3" ||
		    fail "$2: expected cursor style $3"
	fi
}

$IN new -d -x80 -y23 'exec sleep 1000' || exit 1
$IN set -s escape-time 10 || exit 1
$IN set -g mode-keys vi || exit 1
$IN set -g status-keys vi || exit 1
$IN set -g prompt-cursor-colour '#ff0000' || exit 1
$IN set -g prompt-command-cursor-colour '#00ff00' || exit 1
$IN set -g prompt-cursor-style bar || exit 1
$IN set -g prompt-command-cursor-style block || exit 1
$OUT new -d -x80 -y24 "$IN attach" || exit 1
$OUT set -g status off || exit 1
wait_for_clients 1 $IN || fail "inner client did not attach"
$OUT pipe-pane -O "cat > '$log'" || exit 1

$OUT send C-b : || exit 1
check '#ff0000' 'status prompt'
$OUT send C-c || exit 1
check none "status prompt closed"
$OUT send C-b '[' || exit 1
wait_for_output 1 $IN display -p '#{pane_in_mode}' ||
	fail "copy mode did not open"
$OUT send / || exit 1
check '#ff0000' 'copy-mode search prompt'
$OUT send -l abc || exit 1
wait_for_text abc $OUT capturep -p || fail "search text did not appear"
offset=$(wc -c < "$log")
$OUT send Escape || exit 1
check '#00ff00' 'copy-mode search command mode' 2
offset=$(wc -c < "$log")
$OUT send i || exit 1
check '#ff0000' 'copy-mode search insert mode' 6
$OUT send C-c || exit 1
check none 'copy-mode prompt closed'

exit 0
