#!/bin/sh

# pane-max-width and pane-max-height limit the size of a pane without changing
# the layout: the pane is put at the top centre of its space and neighbours,
# borders and zoom work as before.

. ./regress-common.inc

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMUX2="$TEST_TMUX -LtestB$$ -f/dev/null"
trap '$TMUX2 kill-server 2>/dev/null; $TMUX kill-server 2>/dev/null' EXIT
trap 'exit 1' 1 2 15

check()
{
	got=$($TMUX display -pt "$1" '#{pane_left},#{pane_top} #{pane_width}x#{pane_height}')
	if [ "$got" != "$2" ]; then
		echo "$3: expected $2, got $got"
		exit 1
	fi
}

$TMUX new-session -d -x200 -y40 cat || exit 1
$TMUX set -g status off
$TMUX resize-window -x200 -y40
P=$($TMUX display -p '#{pane_id}')
LAYOUT=$($TMUX display -p '#{window_layout}')
check "$P" "0,0 200x40" "no limit"

$TMUX set -g pane-max-width 140
check "$P" "30,0 140x40" "width"
$TMUX set -g pane-max-height 75%
check "$P" "30,0 140x30" "height"
$TMUX set -p -t "$P" pane-max-width 50%
check "$P" "50,0 100x30" "pane option"
$TMUX set -p -t "$P" pane-max-width 1000
check "$P" "0,0 200x30" "larger than the pane"
$TMUX set -pu -t "$P" pane-max-width
check "$P" "30,0 140x30" "pane option unset"
[ "$($TMUX display -p '#{window_layout}')" = "$LAYOUT" ] || exit 1
[ "$($TMUX display -p '#{pane_at_left}#{pane_at_right}#{pane_at_top}#{pane_at_bottom}')" = 1111 ] || exit 1

# The program is told about the smaller size.
W=$($TMUX new-window -dP -F '#{pane_id}' 'stty size; cat')
wait_for_text "30 140" $TMUX capture-pane -pt "$W" || exit 1
$TMUX kill-pane -t "$W"

# Neighbours are still found.
R=$($TMUX split-window -hdP -F '#{pane_id}' -t "$P" -l 30 cat)
check "$P" "14,0 140x30" "split left"
check "$R" "170,0 30x30" "split right"
$TMUX select-pane -t "$P"
$TMUX select-pane -R
[ "$($TMUX display -p '#{pane_id}')" = "$R" ] || exit 1
$TMUX select-pane -L
[ "$($TMUX display -p '#{pane_id}')" = "$P" ] || exit 1

# A zoomed pane uses the full height.
$TMUX resize-pane -Z -t "$P"
check "$P" "30,0 140x40" "zoom"
$TMUX resize-pane -Z -t "$P"
check "$P" "14,0 140x30" "unzoom"

# Floating panes are not limited.
F=$($TMUX new-pane -dP -F '#{pane_id}' -x 160 -y 35 cat) || exit 1
case $($TMUX display -pt "$F" '#{pane_width}') in
15[0-9]|160) ;;
*) echo "floating pane is limited"; exit 1;;
esac
$TMUX kill-pane -t "$F"
$TMUX kill-pane -t "$R"

# The space around the pane is empty and has the colours of the pane.
$TMUX resize-window -x40 -y10
$TMUX set -g pane-max-width 20
$TMUX set -g pane-max-height 5
$TMUX set -g window-style bg=red
$TMUX respawn-pane -k 'yes | head -100 | tr -d "\n"; exec cat'
$TMUX2 new-session -d -x40 -y10 "$TMUX attach" || exit 1
$TMUX2 set -g status off
wait_for_text "          yyyyyyyyyyyyyyyyyyyy" $TMUX2 capture-pane -p || exit 1
$TMUX2 capture-pane -pN | awk '
	NR <= 4 && !/^ {10}y{20} {10}$/ { exit 1 }
	NR >= 6 && !/^ {40}$/ { exit 1 }
' || { $TMUX2 capture-pane -pN; exit 1; }
[ "$($TMUX2 capture-pane -pe | grep -c "$(printf '\033\[41m')")" -ge 1 ] || exit 1

exit 0
