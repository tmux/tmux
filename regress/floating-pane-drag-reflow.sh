#!/bin/sh

# Show and reflow output while creating a pane with Ctrl-drag.

PATH=/bin:/usr/bin:/usr/local/bin
TERM=screen
ENV=/dev/null
BASH_ENV=/dev/null
export PATH TERM ENV BASH_ENV

. ./regress-common.inc

command -v bash >/dev/null 2>&1 || exit 101
[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
DIR=$(test_tmpdir) || exit 1
TMUX="$TEST_TMUX -S $DIR/inner -f/dev/null"
TMUX2="$TEST_TMUX -S $DIR/outer -f/dev/null"

# Stop the isolated servers and remove the empty test home.
cleanup()
{
	stop_servers
	rm -rf "$DIR"
}
trap cleanup 0 1 15

# Send an event and wait until the attached client has handled it.
mouse()
{
	$TMUX set -g @mouse-ready '' || exit 1
	sequence=$(printf '\033[<%s;%s;%s%s\033[24~' "$1" "$2" "$3" "$4")
	$TMUX2 send-keys -t outer:0.0 -l "$sequence" || exit 1
	wait_for_output done $TMUX show -gv @mouse-ready || exit 1
}

# Capture the visible text or join wrapped lines back through history.
capture()
{
	text=$($TMUX capture-pane -p -t "$FLOAT" "$@") || return 1
	printf '%s\n' "$text" | sed '/^$/d'
}

cat >"$DIR/command.sh" <<'EOF'
printf 'first line\nsecond line\n'
exec env -i PATH=/bin:/usr/bin:/usr/local/bin HOME="$CLEAN_HOME" TERM=screen \
    INPUTRC=/dev/null HISTFILE=/dev/null PS1="${DRAG_PROMPT-PROMPT>}" \
    bash --noprofile --norc -i
EOF

$TMUX new-session -d -s inner -x 80 -y 30 'exec sleep 1000' || exit 1
$TMUX set -g default-shell /bin/sh || exit 1
$TMUX set -g status off || exit 1
$TMUX set -g window-size manual || exit 1
$TMUX set -g mouse on || exit 1
$TMUX set -g pane-border-status off || exit 1
$TMUX set-environment -g CLEAN_HOME "$DIR" || exit 1
$TMUX set -g default-command "exec /bin/sh '$DIR/command.sh'" || exit 1
$TMUX bind -n F12 set -g @mouse-ready done || exit 1
$TMUX2 new-session -d -s outer -x 80 -y 30 'exec sleep 1000' || exit 1
$TMUX2 set -g default-shell /bin/sh || exit 1
$TMUX2 set -g status off || exit 1
$TMUX2 respawn-pane -k -t outer:0.0 "$TMUX attach -t inner" || exit 1
wait_for_clients 1 $TMUX || exit 1

# Only the tail fits in one cell. Earlier output is still in history.
mouse 16 8 4 M
mouse 48 9 5 M
FLOAT=$($TMUX display -p '#{pane_id}') || exit 1
wait_for_output '1 1' $TMUX display -p -t "$FLOAT" \
    '#{pane_width} #{pane_height}' || exit 1
wait_for_output '>' capture || exit 1
expected='first line
second line
PROMPT>'
wait_for_output "$expected" capture -J -S - || exit 1

# Grow through narrow widths and check the visible output before release.
i=1
while [ "$i" -le 10 ]; do
	mouse 48 "$((9 + 2 * i))" "$((5 + i))" M
	i=$((i + 1))
done
wait_for_output "$expected" capture || exit 1
mouse 0 29 15 m
PTY=$($TMUX display -p -t "$FLOAT" '#{pane_tty}') || exit 1
wait_for_output '10 20' sh -c 'stty size < "$1"' sh "$PTY" || exit 1
wait_for_output "$expected" capture -J -S - || exit 1

# The running shell accepts input at its final size.
$TMUX send-keys -t "$FLOAT" 'stty size' Enter || exit 1
wait_for_text '10 20' capture || exit 1
$TMUX kill-pane -t "$FLOAT" || exit 1

# A redraw at a width below the prompt length must leave one prompt.
prompt='ABCDEFGHIJKLMNOPQRSTUVWXYZ012345>'
$TMUX set-environment -g DRAG_PROMPT "$prompt"'\[\e]2;drawn\a\]' || exit 1
mouse 16 8 4 M
mouse 48 9 5 M
FLOAT=$($TMUX display -p '#{pane_id}') || exit 1
long_expected="first line
second line
$prompt"
wait_for_output "$long_expected" capture -J -S - || exit 1
mouse 48 29 15 M
wait_for_output "$long_expected" capture -J -S - || exit 1
$TMUX select-pane -t "$FLOAT" -T resizing || exit 1
mouse 0 29 15 m
wait_for_output drawn $TMUX display -p -t "$FLOAT" '#{pane_title}' || exit 1
wait_for_output "$long_expected" capture -J -S - || exit 1
$TMUX kill-pane -t "$FLOAT" || exit 1
$TMUX set-environment -gu DRAG_PROMPT || exit 1

# Detaching the dragging client also delivers the current size to the child.
mouse 16 8 4 M
mouse 48 9 16 M
FLOAT=$($TMUX display -p '#{pane_id}') || exit 1
wait_for_output "$expected" capture -J -S - || exit 1
PTY=$($TMUX display -p -t "$FLOAT" '#{pane_tty}') || exit 1
CLIENT=$($TMUX list-clients -F '#{client_name}') || exit 1
$TMUX detach-client -t "$CLIENT" || exit 1
wait_for_output '11 1' sh -c 'stty size < "$1"' sh "$PTY" || exit 1

exit 0
