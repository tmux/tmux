#!/bin/sh

# Ctrl-drag starts the command at the final size, without narrow prompt debris.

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

# Report the failed creation or prompt check.
fail()
{
	echo "$*" >&2
	exit 1
}

# Send an event and wait until the attached client has handled it.
mouse()
{
	$TMUX set -g @mouse-ready '' || exit 1
	sequence=$(printf '\033[<%s;%s;%s%s\033[24~' "$1" "$2" "$3" "$4")
	$TMUX2 send-keys -t outer:0.0 -l "$sequence" || exit 1
	wait_for_output done $TMUX show -gv @mouse-ready || exit 1
}

# Create a narrow preview, leaving the mouse button held.
start_drag()
{
	mouse 16 8 4 M
	mouse 48 9 16 M
	FLOAT=$($TMUX display -p '#{pane_id}') || exit 1
	wait_for_output 1 $TMUX display -p -t "$FLOAT" \
	    '#{pane_floating_flag}' || exit 1
	wait_for_output '1 11' $TMUX display -p -t "$FLOAT" \
	    '#{pane_width} #{pane_height}' || exit 1
	[ ! -e "$DIR/start-size" ] || fail 'command started during the drag'
}

# Capture nonempty pane lines, including any old prompt fragments in history.
capture_prompt()
{
	text=$($TMUX capture-pane -p -t "$FLOAT" -S -) || return 1
	printf '%s\n' "$text" | sed '/^$/d'
}

cat >"$DIR/command.sh" <<'EOF'
stty size >"$CLEAN_HOME/start-size"
exec env -i PATH=/bin:/usr/bin:/usr/local/bin HOME="$CLEAN_HOME" TERM=screen \
    INPUTRC=/dev/null HISTFILE=/dev/null PS1='PROMPT>' \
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

# Grow through several widths without letting the shell see provisional sizes.
start_drag
i=1
while [ "$i" -le 10 ]; do
	mouse 48 "$((9 + 2 * i))" "$((16 + i))" M
	[ ! -e "$DIR/start-size" ] || fail 'command started before release'
	i=$((i + 1))
done
mouse 0 29 26 m
wait_until test -s "$DIR/start-size" || exit 1
wait_for_output '21 20' cat "$DIR/start-size" || exit 1
wait_for_output 'PROMPT>' capture_prompt || exit 1
$TMUX kill-pane -t "$FLOAT" || exit 1
rm -f "$DIR/start-size"

# A queue waiting for -W must still finish the drag and start the child.
$TMUX bind -n C-MouseDrag1Pane \
    "new-pane -M -W \"stty size >>'$DIR/wait-size'\"; set -g @wait-done done" ||
    exit 1
$TMUX set -g @wait-done '' || exit 1
mouse 16 8 4 M
sequence=$(printf '\033[<48;9;16M')
$TMUX2 send-keys -t outer:0.0 -l "$sequence" || exit 1
wait_for_output 1 $TMUX display -p '#{pane_floating_flag}' || exit 1
sequence=$(printf '\033[<48;15;20M\033[<48;29;26M\033[<0;29;26m')
$TMUX2 send-keys -t outer:0.0 -l "$sequence" || exit 1
wait_for_output done $TMUX show -gv @wait-done || exit 1
wait_for_output '21 20' cat "$DIR/wait-size" || exit 1
$TMUX bind -n C-MouseDrag1Pane new-pane -M || exit 1

# Removing the preview must reap the child without running its command.
start_drag
PID=$($TMUX display -p -t "$FLOAT" '#{pane_pid}') || exit 1
$TMUX kill-pane -t "$FLOAT" || exit 1
wait_for_exit "$PID" || exit 1
[ ! -e "$DIR/start-size" ] || fail 'deleted preview ran its command'
mouse 16 9 16 m

# A child which exits before release must stay dead with remain-on-exit.
$TMUX set -g remain-on-exit on || exit 1
start_drag
PID=$($TMUX display -p -t "$FLOAT" '#{pane_pid}') || exit 1
kill -TERM "$PID" || exit 1
wait_for_output 1 $TMUX display -p -t "$FLOAT" '#{pane_dead}' || exit 1
mouse 16 9 16 m
[ ! -e "$DIR/start-size" ] || fail 'terminated preview ran its command'
$TMUX kill-pane -t "$FLOAT" || exit 1
$TMUX set -g remain-on-exit off || exit 1

# Detaching also ends the interaction and must not leave the child waiting.
start_drag
CLIENT=$($TMUX list-clients -F '#{client_name}') || exit 1
$TMUX detach-client -t "$CLIENT" || exit 1
wait_until test -s "$DIR/start-size" || exit 1
wait_for_output '11 1' cat "$DIR/start-size" || exit 1

exit 0
