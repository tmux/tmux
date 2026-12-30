#!/bin/sh

. ./regress-common.inc

PATH=/bin:/usr/bin
TERM=screen
export PATH TERM

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
OUT=$(test_tmpdir) || exit 1
TMUX="$TEST_TMUX -S$OUT/socket -f/dev/null"
TMUX2="$TEST_TMUX -S$OUT/outer -f/dev/null"
pid=

cleanup()
{
	if [ -n "$pid" ]; then
		kill "$pid" 2>/dev/null || true
	fi
	stop_server $TMUX2 || exit 1
	stop_server $TMUX || exit 1
	rm -rf "$OUT"
}
trap cleanup EXIT

fail()
{
	echo "$*" >&2
	exit 1
}

wait_ev()
{
	wait_for_output "$1" $TMUX wait-for -E -l window-renamed || fail "$2"
}

$TMUX new-session -d -s stream 'exec sleep 100' || fail "new-session failed"
$TMUX set -wg automatic-rename off || fail "set automatic-rename failed"

# Reject -s with -v, and reject -s on control and attached clients.
$TMUX wait-for -E -s -v window-renamed 2>/dev/null && fail "accepted -s -v"

$TMUX -C wait-for -E -s window-renamed </dev/null >"$OUT/ctrl.out" 2>&1 &
pid=$!
wait_for_exit "$pid" || fail "control accepted -s"
wait "$pid" && fail "control exited 0"
grep -Fq "can't stream" "$OUT/ctrl.out" || fail "missing control error"
pid=

$TMUX set -g @attached_s 0 || fail "set @attached_s failed"
$TMUX bind -n F6 'wait-for -E -s window-renamed ; set -g @attached_s 1' ||
	fail "bind F6 failed"
$TMUX2 new-session -d -s outer -x80 -y24 "$TMUX attach -t stream" ||
	fail "new-session outer failed"
wait_for_clients 1 $TMUX || fail "client did not attach"
$TMUX2 send-keys -t outer F6 || fail "send-keys F6 failed"
wait_for_text "Can't stream" $TMUX2 capture-pane -p -t outer ||
	fail "attached accepted -s"
[ "$($TMUX show -gqv @attached_s)" = 0 ] || fail "attached -s continued"
wait_ev "" "attached -s registered waiter"
stop_server $TMUX2 || fail "stop_server outer failed"
wait_for_clients 0 $TMUX || fail "client still attached"

# Streaming -s default output, unattached, exited via -w.
$TMUX wait-for -E -s window-renamed >"$OUT/def" &
pid=$!
wait_ev "client-$pid" "stream waiter"
[ "$($TMUX display-message -p -t stream '#{session_attached}')" = 0 ] ||
	fail "stream attached session"
$TMUX rename-window -t stream:0 one || fail "rename one failed"
wait_for_output window-renamed cat "$OUT/def" || fail "missing event 1"
$TMUX rename-window -t stream:0 two || fail "rename two failed"
wait_for_output "window-renamed
window-renamed" cat "$OUT/def" || fail "missing event 2"
kill -0 "$pid" 2>/dev/null || fail "stream exited early"
$TMUX wait-for -E -w "client-$pid" window-renamed || fail "wake failed"
wait_for_exit "$pid" || fail "stream did not exit"
wait "$pid" || fail "stream failed"
pid=
wait_ev "" "stream waiter left"

# Streaming -s with -F filter and -o format.
$TMUX wait-for -E -s -F '#{!=:#{new_name},skip}' \
	-o '#{event}:#{new_name}' window-renamed >"$OUT/fmt" &
pid=$!
wait_ev "client-$pid" "fmt waiter"
$TMUX rename-window -t stream:0 skip || fail "rename skip failed"
$TMUX rename-window -t stream:0 alpha || fail "rename alpha failed"
wait_until grep -Fxq "window-renamed:alpha" "$OUT/fmt" || fail "missing alpha"
$TMUX rename-window -t stream:0 beta || fail "rename beta failed"
wait_until grep -Fxq "window-renamed:beta" "$OUT/fmt" || fail "missing beta"
$TMUX wait-for -E -w "client-$pid" window-renamed || fail "wake fmt failed"
wait_for_exit "$pid" || fail "fmt stream did not exit"
wait "$pid" || fail "fmt stream failed"
pid=
grep -Fq skip "$OUT/fmt" && fail "filter -F did not skip event"

# One-shot -o format.
$TMUX wait-for -E -o '#{event}:#{new_name}' window-renamed >"$OUT/one" &
pid=$!
wait_ev "client-$pid" "one-shot waiter"
$TMUX rename-window -t stream:0 gamma || fail "rename gamma failed"
wait_for_exit "$pid" || fail "one-shot did not exit"
wait "$pid" || fail "one-shot failed"
pid=
[ "$(cat "$OUT/one")" = "window-renamed:gamma" ] ||
	fail "unexpected one-shot output: $(cat "$OUT/one")"

# event_ prefix avoids collisions with built-in format variables.
$TMUX wait-for -E -F '#{==:#{event_window_index},1}' \
	-o '#{event_window_index}:#{event_window_name}' \
	window-linked >"$OUT/pref" &
pid=$!
wait_for_output "client-$pid" $TMUX wait-for -E -l window-linked ||
	fail "window-linked waiter"
$TMUX new-window -d -t stream -n linked 'exec sleep 100' ||
	fail "new-window linked failed"
wait_for_exit "$pid" || fail "pref waiter did not exit"
wait "$pid" || fail "pref waiter failed"
pid=
[ "$(cat "$OUT/pref")" = "1:linked" ] ||
	fail "unexpected event_ output: $(cat "$OUT/pref")"

# Control-mode -o output appears between %begin and %end.
$TMUX -C wait-for -E -o 'event=#{event} status=#{exit_status}' \
	pane-exited </dev/null >"$OUT/ctrl_o" &
pid=$!
wait_for_output "client-$pid" $TMUX wait-for -E -l pane-exited ||
	fail "control -o waiter"
$TMUX split-window -d -t stream:0 'true' || fail "split-window failed"
wait_for_exit "$pid" || fail "control -o did not exit"
wait "$pid" || fail "control -o failed"
pid=
control_reply_has "$OUT/ctrl_o" "event=pane-exited status=0" %end ||
	fail "unexpected control reply: $(cat "$OUT/ctrl_o")"

# Reject -v with -F in control mode, while allowing -F -o and -v alone.
$TMUX -C wait-for -E -v -F 1 window-renamed </dev/null >"$OUT/ctrl_vf" 2>&1 &&
	fail "control accepted -v -F"
grep -Fq -- "-v and -F cannot be used together" "$OUT/ctrl_vf" ||
	fail "missing -v -F error in control mode: $(cat "$OUT/ctrl_vf")"
wait_ev "" "control -v -F registered waiter"

$TMUX -C wait-for -E -F '#{==:#{new_name},delta}' -o '#{new_name}' \
	window-renamed </dev/null >"$OUT/ctrl_fo" &
pid=$!
wait_ev "client-$pid" "control -F -o waiter"
$TMUX rename-window -t stream:0 nope || fail "rename nope failed"
$TMUX rename-window -t stream:0 delta || fail "rename delta failed"
wait_for_exit "$pid" || fail "control -F -o did not exit"
wait "$pid" || fail "control -F -o failed"
pid=
control_reply_has "$OUT/ctrl_fo" "delta" %end ||
	fail "unexpected control reply: $(cat "$OUT/ctrl_fo")"

$TMUX -C wait-for -E -v window-renamed </dev/null >"$OUT/ctrl_v" &
pid=$!
wait_ev "client-$pid" "control -v waiter"
$TMUX rename-window -t stream:0 eps || fail "rename eps failed"
wait_for_exit "$pid" || fail "control -v did not exit"
wait "$pid" || fail "control -v failed"
pid=
control_reply_has "$OUT/ctrl_v" "new_name=eps" %end ||
	fail "unexpected control reply: $(cat "$OUT/ctrl_v")"

exit 0
