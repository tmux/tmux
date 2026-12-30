#!/bin/sh

# A tiled pane's border title must reappear after a floating pane moves away.

. ./regress-common.inc

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
export TERM LC_ALL

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMUX2="$TEST_TMUX -LtestB$$ -f/dev/null"
trap 'stop_servers' 0

mouse()
{
	seq=$(printf '\033[<%s;%s;%s%s' "$1" "$col" "$2" "$3")
	$TMUX2 send-keys -l "$seq" || exit 1
}

check_title()
{
	wait_for_text "$1" $TMUX2 capturep -p -S 0 -E 0 || exit 1
}

$TMUX new-session -d -s inner -x 60 -y 20 'sleep 100' || exit 1
$TMUX set -g mouse on || exit 1
$TMUX set -g pane-border-status top || exit 1
$TMUX select-pane -T TILEDTITLE || exit 1
float=$($TMUX new-pane -dPF '#{pane_id}' -x 16 -y 5 -X 5 -Y 5 \
    -T FLOAT 'sleep 100') || exit 1
top=$($TMUX display -p -t "$float" '#{pane_top}') || exit 1
left=$($TMUX display -p -t "$float" '#{pane_left}') || exit 1
col=$((left + 8))

$TMUX2 new-session -d -x 60 -y 20 "$TMUX attach -t inner" || exit 1
check_title TILEDTITLE

# Start on the floating pane's top border below row zero. Keep the same
# drag active until the border has covered the title and moved away again.
mouse 0 "$top" M
row=$top
while [ "$row" -gt 1 ]; do
	row=$((row - 1))
	mouse 32 "$row" M
done
check_title FLOAT
line=$($TMUX2 capturep -p -S 0 -E 0) || exit 1
case "$line" in
*TILEDTITLE*) echo "tiled title was not obscured" >&2; exit 1 ;;
esac

while [ "$row" -lt "$top" ]; do
	row=$((row + 1))
	mouse 32 "$row" M
done
mouse 0 "$top" m
wait_for_output "$top" $TMUX display -p -t "$float" '#{pane_top}' || exit 1
check_title TILEDTITLE

exit 0
