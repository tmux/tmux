#!/bin/sh

. ./regress-common.inc

PATH=/bin:/usr/bin
TERM=screen
export PATH TERM

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
OUT=$(test_tmpdir)
TMUX="$TEST_TMUX -S$OUT/socket -f/dev/null"
TMUX2="$TEST_TMUX -S$OUT/outer -f/dev/null"
pids=

cleanup()
{
	for pid in $pids; do
		kill "$pid" 2>/dev/null || true
	done
	stop_server $TMUX2 || exit 1
	stop_server $TMUX || exit 1
	rm -rf "$OUT"
}
trap cleanup EXIT

fail() { echo "$*" >&2; exit 1; }
file_has() { grep -Fx -- "$2" "$1" >/dev/null 2>&1; }
file_sub() { grep -F -- "$2" "$1" >/dev/null 2>&1; }
line_count() { [ "$(grep -Fxc -- "$2" "$1" 2>/dev/null || true)" -eq "$3" ]; }
wait_ev()
{
	wait_for_output "$1" $TMUX wait-for -E -l window-renamed || fail "$2"
}

$TMUX new-session -d -s stream 'exec sleep 100' || fail "new-session failed"
$TMUX set -wg automatic-rename off || fail "set automatic-rename failed"

# Reject -s with -v, and reject -s on control and attached clients.
$TMUX wait-for -E -s -v window-renamed 2>/dev/null && fail "accepted -s -v"

mkfifo "$OUT/ctrl.in" || fail "mkfifo ctrl.in failed"
$TMUX -C <"$OUT/ctrl.in" >"$OUT/ctrl.out" 2>&1 &
cpid=$!; pids="$cpid"
exec 3>"$OUT/ctrl.in"
printf 'wait-for -E -s window-renamed\n' >&3
wait_until file_sub "$OUT/ctrl.out" "can't stream" || fail "control accepted -s"
exec 3>&-
wait_for_exit "$cpid" || fail "control did not exit"
wait "$cpid" 2>/dev/null && fail "control exited 0"
pids=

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
spid=$!; pids="$spid"
wait_ev "client-$spid" "stream waiter"
[ "$($TMUX display-message -p -t stream '#{session_attached}')" = 0 ] ||
	fail "stream attached session"
$TMUX rename-window -t stream:0 one || fail "rename one failed"
wait_until line_count "$OUT/def" window-renamed 1 || fail "missing event 1"
$TMUX rename-window -t stream:0 two || fail "rename two failed"
wait_until line_count "$OUT/def" window-renamed 2 || fail "missing event 2"
kill -0 "$spid" 2>/dev/null || fail "stream exited early"
$TMUX wait-for -E -w "client-$spid" window-renamed || fail "wake failed"
wait_for_exit "$spid" || fail "stream did not exit"
wait "$spid" || fail "stream failed"
pids=
wait_ev "" "stream waiter left"

# Streaming -s with -F filter and -o format.
$TMUX wait-for -E -s -F '#{!=:#{new_name},skip}' \
	-o '#{event}:#{new_name}' window-renamed >"$OUT/fmt" &
fpid=$!; pids="$fpid"
wait_ev "client-$fpid" "fmt waiter"
$TMUX rename-window -t stream:0 skip || fail "rename skip failed"
$TMUX rename-window -t stream:0 alpha || fail "rename alpha failed"
wait_until file_has "$OUT/fmt" "window-renamed:alpha" || fail "missing alpha"
$TMUX rename-window -t stream:0 beta || fail "rename beta failed"
wait_until file_has "$OUT/fmt" "window-renamed:beta" || fail "missing beta"
$TMUX wait-for -E -w "client-$fpid" window-renamed || fail "wake fmt failed"
wait_for_exit "$fpid" || fail "fmt stream did not exit"
wait "$fpid" || fail "fmt stream failed"
pids=
file_sub "$OUT/fmt" skip && fail "filter -F did not skip event"

# One-shot -o format.
$TMUX wait-for -E -o '#{event}:#{new_name}' window-renamed >"$OUT/one" &
opid=$!; pids="$opid"
wait_ev "client-$opid" "one-shot waiter"
$TMUX rename-window -t stream:0 gamma || fail "rename gamma failed"
wait_for_exit "$opid" || fail "one-shot did not exit"
wait "$opid" || fail "one-shot failed"
pids=
[ "$(cat "$OUT/one")" = "window-renamed:gamma" ] ||
	fail "unexpected one-shot output: $(cat "$OUT/one")"

# event_ prefix avoids collisions with built-in format variables.
$TMUX wait-for -E -F '#{==:#{event_window_index},1}' \
	-o '#{event_window_index}:#{event_window_name}' \
	window-linked >"$OUT/pref" &
ppid=$!; pids="$ppid"
wait_for_output "client-$ppid" $TMUX wait-for -E -l window-linked ||
	fail "window-linked waiter"
$TMUX new-window -d -t stream -n linked 'exec sleep 100' ||
	fail "new-window linked failed"
wait_for_exit "$ppid" || fail "pref waiter did not exit"
wait "$ppid" || fail "pref waiter failed"
pids=
[ "$(cat "$OUT/pref")" = "1:linked" ] ||
	fail "unexpected event_ output: $(cat "$OUT/pref")"

# Control-mode -o output appears between %begin and %end.
$TMUX -C wait-for -E -o 'event=#{event} status=#{exit_status}' \
	pane-exited </dev/null >"$OUT/ctrl_o" &
copid=$!; pids="$copid"
wait_for_output "client-$copid" $TMUX wait-for -E -l pane-exited ||
	fail "control -o waiter"
$TMUX split-window -d -t stream:0 'true' || fail "split-window failed"
wait_for_exit "$copid" || fail "control -o did not exit"
wait "$copid" || fail "control -o failed"
pids=
awk '
/^%begin / { in_block = 1; next }
/^%end / { if (in_block && saw) ok = 1; in_block = 0; next }
in_block && $0 == "event=pane-exited status=0" { saw = 1 }
END { exit(ok ? 0 : 1) }
' "$OUT/ctrl_o" || fail "control -o output not inside %begin/%end:
$(cat "$OUT/ctrl_o")"

# Reject -v with -F in control mode, while allowing -F -o and -v alone.
$TMUX -C wait-for -E -v -F 1 window-renamed </dev/null >"$OUT/ctrl_vf" 2>&1 &&
	fail "control accepted -v -F"
file_sub "$OUT/ctrl_vf" "-v and -F cannot be used together" ||
	fail "missing -v -F error in control mode: $(cat "$OUT/ctrl_vf")"
wait_ev "" "control -v -F registered waiter"

$TMUX -C wait-for -E -F '#{==:#{new_name},delta}' -o '#{new_name}' \
	window-renamed </dev/null >"$OUT/ctrl_fo" &
cfopid=$!; pids="$cfopid"
wait_ev "client-$cfopid" "control -F -o waiter"
$TMUX rename-window -t stream:0 nope || fail "rename nope failed"
$TMUX rename-window -t stream:0 delta || fail "rename delta failed"
wait_for_exit "$cfopid" || fail "control -F -o did not exit"
wait "$cfopid" || fail "control -F -o failed"
pids=
awk '
/^%begin / { in_block = 1; next }
/^%end / { if (in_block && saw) ok = 1; in_block = 0; next }
in_block && /^%/ { bad = 1 }
in_block && $0 == "delta" { saw = 1 }
END { exit(ok && !bad ? 0 : 1) }
' "$OUT/ctrl_fo" || fail "control -F -o guard broken:
$(cat "$OUT/ctrl_fo")"

$TMUX -C wait-for -E -v window-renamed </dev/null >"$OUT/ctrl_v" &
cvpid=$!; pids="$cvpid"
wait_ev "client-$cvpid" "control -v waiter"
$TMUX rename-window -t stream:0 eps || fail "rename eps failed"
wait_for_exit "$cvpid" || fail "control -v did not exit"
wait "$cvpid" || fail "control -v failed"
pids=
awk '
/^%begin / { in_block = 1; next }
/^%end / { if (in_block && saw) ok = 1; in_block = 0; next }
in_block && /^%/ { bad = 1 }
in_block && $0 == "new_name=eps" { saw = 1 }
END { exit(ok && !bad ? 0 : 1) }
' "$OUT/ctrl_v" || fail "control -v guard broken:
$(cat "$OUT/ctrl_v")"

# Deferred error from wait-for -L woken by -w closes with %error.
$TMUX wait-for -L cl || fail "lock cl failed"
$TMUX -C wait-for -L cl </dev/null >"$OUT/ctrl_l" &
clpid=$!; pids="$clpid"
wait_for_output "client-$clpid" $TMUX wait-for -l cl || fail "locker waiter"
$TMUX wait-for -w "client-$clpid" cl || fail "wake locker failed"
wait_for_exit "$clpid" || fail "control -L did not exit"
wait "$clpid" 2>/dev/null && fail "control -L exited 0"
pids=
awk '
/^%begin / { in_block = 1; next }
/^%error / { if (in_block && saw) ok = 1; in_block = 0; next }
/^%end / { if (in_block) bad = 1; in_block = 0; next }
in_block && $0 == "channel cl still locked" { saw = 1 }
END { exit(ok && !bad ? 0 : 1) }
' "$OUT/ctrl_l" || fail "control -L error guard broken:
$(cat "$OUT/ctrl_l")"
$TMUX wait-for -U cl || fail "unlock cl failed"

exit 0
