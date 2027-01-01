#!/bin/sh

# pane-flash-colour highlights a pane and its border when it becomes the active
# pane and fades back to the normal colours. The only pane in a window and
# zoomed panes are not highlighted.

. ./regress-common.inc

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
export PATH TERM LC_ALL

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMP=$(mktemp -d) || exit 1
TMUX_TMPDIR="$TMP"
export TMUX_TMPDIR
INNER="$TEST_TMUX -LtestI$$ -f/dev/null"
OUTER="$TEST_TMUX -LtestO$$ -f/dev/null"
trap '$OUTER kill-server 2>/dev/null; $INNER kill-server 2>/dev/null; rm -rf "$TMP"' EXIT
trap 'exit 1' 1 2 15

# First and last step for the pane are 15% and 1% of #ff8700 in #303446. The
# first step for the border is 45% of it in #404352.
PANE_FIRST='48;2;79;64;59'
PANE_LAST='48;2;50;52;69'
BORDER_FIRST='48;2;149;97;45'

fail()
{
	echo "$*"
	exit 1
}

# Run a command in the inner tmux and keep what the client draws until long
# after a flash would have ended.
record()
{
	$OUTER pipe-pane -t o:0 -O "cat >$TMP/out"
	$INNER "$@" || fail "$* failed"
	sleep 0.8
	$OUTER pipe-pane -t o:0
	sleep 0.1
}

flashed()
{
	grep -Fq "$PANE_FIRST" "$TMP/out" || fail "$1: no flash in pane"
	grep -Fq "$BORDER_FIRST" "$TMP/out" || fail "$1: no flash in border"
	$OUTER capture-pane -ept o:0 >"$TMP/screen"
	grep -Eq '48;2;(5|6|7)[0-9];(5|6)[0-9];(5|6)[0-9]m' "$TMP/screen" &&
	    fail "$1: pane still has the flash colour"
	grep -Fq '48;2;64;67;82' "$TMP/screen" ||
	    fail "$1: border is not back to normal"
}

not_flashed()
{
	grep -Fq "$PANE_FIRST" "$TMP/out" && fail "$1: flash in pane"
	grep -Fq "$BORDER_FIRST" "$TMP/out" && fail "$1: flash in border"
}

$INNER new-session -d -s i -x80 -y20 cat || exit 1
$INNER set -g status off
$INNER set -as terminal-features ',*:RGB'
$INNER set -g pane-active-border-style 'fg=#ff8700,bg=#404352'
$INNER split-window -h cat
$INNER new-window -d cat
$OUTER new-session -d -s o -x80 -y20 "$INNER attach -t i" || exit 1
$OUTER set -g status off
$OUTER set -g window-style 'bg=#303446'
wait_for_clients 1 $INNER || exit 1
sleep 1

record select-pane -L
not_flashed "off"

$INNER set -g pane-flash-colour '#ff8700'
record select-pane -R
flashed "select-pane"
grep -Fq "$PANE_LAST" "$TMP/out" || fail "flash does not fade"
record select-pane -R
flashed "select-pane again"

record new-window -d cat
not_flashed "window in background"
record select-window -t:1
not_flashed "only pane"
record select-window -t:0
flashed "select-window"
record select-pane -t:0.1
record resize-pane -Z
not_flashed "zoom"
record select-pane -Z -L
not_flashed "zoomed"
record resize-pane -Z
not_flashed "unzoom"

# The program is not told about the colour of the flash.
$INNER select-pane -R
[ "$($INNER display -p '#{pane_bg}')" = default ] || fail "pane_bg changed"

exit 0
