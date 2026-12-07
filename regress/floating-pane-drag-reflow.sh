#!/bin/sh

# Growing a one-column floating pane should leave a single prompt.
. ./regress-common.inc

command -v bash >/dev/null 2>&1 || exit 101
[ -n "$TEST_TMUX" ] || TEST_TMUX=$(readlink -f ../tmux)
DIR=$(test_tmpdir) || exit 1
TMUX="$TEST_TMUX -S $DIR/socket -f/dev/null"
trap 'stop_server $TMUX; rm -rf "$DIR"' EXIT

# Wait for Bash to finish each redraw before changing the size again.
resize()
{
	$TMUX select-pane -t "$pane" -T resizing &&
	    $TMUX resize-pane -t "$pane" -x "$1" -y "$2" &&
	    wait_for_output drawn $TMUX display -p -t "$pane" '#{pane_title}'
}

$TMUX new-session -d -x 80 -y 30 'exec sleep 1000' || exit 1
$TMUX set -g default-shell /bin/sh || exit 1
pane=$($TMUX new-pane -PF '#{pane_id}' -x 3 -y 3 \
    "exec env -i HOME='$DIR' PATH='/bin:/usr/bin' TERM=screen \
    INPUTRC=/dev/null HISTFILE=/dev/null PS1='PROMPT>\\[\\e]2;drawn\\a\\]' \
    bash --noprofile --norc -i") || exit 1
# One content cell plus the two borders.
wait_for_output '1 1' $TMUX display -p -t "$pane" \
    '#{pane_width} #{pane_height}' || exit 1
wait_for_output 1 $TMUX display -p -t "$pane" '#{bracket_paste_flag}' || exit 1
resize 3 13 || exit 1
resize 4 14 || exit 1
resize 6 15 || exit 1
resize 10 17 || exit 1
resize 22 23 || exit 1

text=$($TMUX capture-pane -p -J -S - -t "$pane") || exit 1
[ "$text" = 'PROMPT>' ] || { printf 'unexpected prompt:\n%s\n' "$text"; exit 1; }
