#!/bin/sh

# split-window -W must not continue before server_destroy_pane finishes

PATH=/bin:/usr/bin
TERM=screen
export PATH TERM
unset TMUX_PANE

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestSWD$$ -f/dev/null"
TMP=$(mktemp) || exit 1
$TMUX kill-server 2>/dev/null
trap "$TMUX kill-server 2>/dev/null; rm -f '$TMP'" 0 1 15

awk 'BEGIN {
	for (i = 1; i < 1500; i++)
		printf "L%05d_ABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789\n", i
	print "FINAL_MARKER"
}' >"$TMP" || exit 1

$TMUX new -d -x 120 -y 40 -s s0 'sleep 60' || exit 1
$TMUX set -g history-limit 50000 || exit 1
base=$($TMUX list-panes -t s0 -F '#{pane_id}') || exit 1

# With remain-on-exit on, the chained command must see the dead pane and its
# remain-on-exit status line immediately after split-window -W continues.
$TMUX set -g remain-on-exit on || exit 1
i=0
while [ "$i" -lt 30 ]; do
	out=$($TMUX splitw -W -t s0 "cat '$TMP'; exit 7" \; \
	    display -p 'dead=#{pane_dead} status=#{pane_dead_status}' \; \
	    capture-pane -p -S -)
	rc=$?
	if [ "$rc" != 7 ]; then
		echo "remain-on-exit on iter $i: expected exit 7, got $rc" >&2
		exit 1
	fi
	hdr=$(printf '%s\n' "$out" | sed -n '1p')
	if [ "$hdr" != "dead=1 status=7" ]; then
		echo "remain-on-exit on iter $i: expected 'dead=1 status=7', got '$hdr'" >&2
		exit 1
	fi
	if ! printf '%s\n' "$out" | grep -qx FINAL_MARKER; then
		echo "remain-on-exit on iter $i: missing final output" >&2
		exit 1
	fi
	case "$out" in
	*"Pane is dead (status 7,"*) ;;
	*)
		echo "remain-on-exit on iter $i: missing remain-on-exit status line" >&2
		exit 1
		;;
	esac
	for p in $($TMUX list-panes -t s0 -F '#{pane_id}'); do
		[ "$p" = "$base" ] || $TMUX killp -t "$p" || exit 1
	done
	i=$((i + 1))
done

# Short output must still be completely captured right after -W continues.
i=0
while [ "$i" -lt 10 ]; do
	out=$($TMUX splitw -W -t s0 "printf 'MARKER_OK\\n'; exit 7" \; \
	    display -p 'dead=#{pane_dead} status=#{pane_dead_status}' \; \
	    capture-pane -p -S -)
	rc=$?
	if [ "$rc" != 7 ]; then
		echo "short output iter $i: expected exit 7, got $rc" >&2
		exit 1
	fi
	hdr=$(printf '%s\n' "$out" | sed -n '1p')
	if [ "$hdr" != "dead=1 status=7" ]; then
		echo "short output iter $i: expected 'dead=1 status=7', got '$hdr'" >&2
		exit 1
	fi
	case "$out" in
	*MARKER_OK*) ;;
	*)
		echo "short output iter $i: missing MARKER_OK" >&2
		exit 1
		;;
	esac
	for p in $($TMUX list-panes -t s0 -F '#{pane_id}'); do
		[ "$p" = "$base" ] || $TMUX killp -t "$p" || exit 1
	done
	i=$((i + 1))
done

# Unchained split-window -W must still return the child's exit status.
$TMUX splitw -W -t s0 "cat '$TMP'; exit 7"
rc=$?
if [ "$rc" != 7 ]; then
	echo "unchained splitw -W: expected exit 7, got $rc" >&2
	exit 1
fi
for p in $($TMUX list-panes -t s0 -F '#{pane_id}'); do
	[ "$p" = "$base" ] || $TMUX killp -t "$p" || exit 1
done

# With remain-on-exit off, the exited pane must already be removed before the
# chained command runs.
$TMUX set -g remain-on-exit off || exit 1
i=0
while [ "$i" -lt 30 ]; do
	panes=$($TMUX splitw -W -t s0 "cat '$TMP'" \; \
	    list-panes -t s0 -F '#{pane_id}') || exit 1
	count=$(printf '%s\n' "$panes" | awk 'NF { n++ } END { print n + 0 }')
	if [ "$count" != 1 ]; then
		echo "remain-on-exit off iter $i: expected 1 pane, got $count" >&2
		exit 1
	fi
	i=$((i + 1))
done

exit 0
