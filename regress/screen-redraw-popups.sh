#!/bin/sh

# Exercise drawing of popups (display-popup) over the window scene. A popup is an
# overlay drawn on top of the redraw scene (the overlay_draw path in
# screen-redraw.c), so this guards against regressions in how popups appear.
#
# A popup is modal and stays open until its command exits, so each scene fully
# re-creates the servers and re-attaches; the popup is opened in the background
# (display-popup blocks the client that runs it) and the outer pane is captured
# while it is open.
#
# Run with GENERATE=1 to (re)create the golden files.

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
export TERM LC_ALL

. ./regress-common.inc

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX=
TMUX2=
SETUP=0
RESULTS=screen-redraw-results

TMP=$(mktemp)

cleanup() {
	rm -f "$TMP"
	[ -n "$TMUX" ] && $TMUX kill-server 2>/dev/null
	[ -n "$TMUX2" ] && $TMUX2 kill-server 2>/dev/null
}
trap cleanup 0 1 15

fail() {
	echo "$*" >&2
	exit 1
}

compare() {
	sleep 1
	$TMUX capturep -p >$TMP || exit 1
	if [ -n "$GENERATE" ]; then
		cp $TMP "$RESULTS/$1.result" || exit 1
		echo "generated $1"
	else
		cmp -s $TMP "$RESULTS/$1.result" || \
			fail "scene $1 differs from $RESULTS/$1.result"
	fi
}

C="sh -c 'i=0; while [ \$i -lt 13 ]; do printf \"POP%02d abcdefghij\n\" \$i; i=\$((i + 1)); done; exec sleep 100'"

# setup: fresh inner window attached inside a fresh outer pane, 40x14.
setup() {
	[ -n "$TMUX" ] && $TMUX kill-server 2>/dev/null
	[ -n "$TMUX2" ] && $TMUX2 kill-server 2>/dev/null
	SETUP=$((SETUP + 1))
	TMUX="$TEST_TMUX -LtestA$$-$SETUP -f/dev/null"
	TMUX2="$TEST_TMUX -LtestB$$-$SETUP -f/dev/null"
	$TMUX2 new -d -x40 -y14 "$C" || exit 1
	$TMUX2 set -g status off || exit 1
	$TMUX2 set -g window-size manual || exit 1
	$TMUX2 resizew -x40 -y14 || exit 1
	$TMUX new -d -x40 -y14 || exit 1
	$TMUX set -g status off || exit 1
	$TMUX set -g window-size manual || exit 1
	$TMUX set -g default-terminal "tmux-256color" || exit 1
	$TMUX send -l "$TMUX2 attach" || exit 1
	$TMUX send Enter || exit 1
	sleep 1
}

# popup <args>: open a popup running a fixed command, in the background (it stays
# open because the command sleeps; the servers are killed at the next setup).
popup() {
	$TMUX2 display-popup "$@" -E "sh -c 'printf POPUP; exec sleep 100'" &
	sleep 1
}

# Basic popup over a single pane.
setup
popup -w20 -h6 -x6 -y3
compare popup-basic

# Put an X just outside each border. A rocket straddling the border must
# erase the X and leave the border intact.
TTY=$($TMUX2 display -p '#{pane_tty}') || exit 1
printf '\033[2;6HX\033[3;27HX' >"$TTY" || exit 1
printf '\033[2;6H🚀\033[3;26H🚀\033[14;1HEDGES' >"$TTY" || exit 1
wait_for_text EDGES $TMUX capturep -p || exit 1
$TMUX capturep -p -S 1 -E 2 >"$TMP" || exit 1
sed -n '2,3p' "$RESULTS/popup-basic.result" | diff -u - "$TMP" ||
    fail "wide character at popup edge"

# Popup over a split: drawn on top of the pane border.
setup
$TMUX2 splitw -h "$C" || exit 1
popup -w24 -h8 -x8 -y3
compare popup-over-split

# Popup with no border lines (-B).
setup
popup -B -w20 -h6 -x6 -y3
compare popup-noborder

# Write a wide character under POPUP, then a visible marker on the same row.
TTY=$($TMUX2 display -p '#{pane_tty}') || exit 1
printf '\033[1;8H🚀\033[1;1HREADY' >"$TTY" || exit 1
wait_for_text READY $TMUX capturep -p -S 0 -E 0 || exit 1
ROW=$($TMUX capturep -p -S 0 -E 0) || exit 1
[ "$ROW" = "READY POPUP" ] || fail "wide character behind popup: got '$ROW'"

# Popup with double border lines.
setup
popup -b double -w20 -h6 -x6 -y3
compare popup-double

exit 0
