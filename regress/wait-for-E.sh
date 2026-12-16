#!/bin/sh

. ./regress-common.inc

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
LANG=C.UTF-8
export TERM LC_ALL LANG

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
OUT=$(test_tmpdir)
TMUX_TMPDIR="$OUT"
export TMUX_TMPDIR
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMUX2="$TEST_TMUX -LtestB$$ -f/dev/null"

fail()
{
	echo "$*" >&2
	exit 1
}

cleanup()
{
	stop_server $TMUX2 || exit 1
	stop_server $TMUX || exit 1
	rm -rf "$OUT"
}
trap cleanup EXIT

wait_channel()
{
	channel=$1

	if command -v timeout >/dev/null 2>&1; then
		timeout 10 $TMUX wait-for "$channel" ||
			fail "wait-for $channel timed out"
		return
	fi

	$TMUX wait-for "$channel" &
	pid=$!
	i=0
	while kill -0 "$pid" 2>/dev/null; do
		[ $i -lt 50 ] || {
			kill "$pid" 2>/dev/null || true
			fail "wait-for $channel timed out"
		}
		i=$((i + 1))
		sleep 0.2
	done
	wait "$pid" || fail "wait-for $channel failed"
}

assert_unchanged()
{
	option=$1
	expected=$2
	count=${3:-15}
	i=0

	while [ $i -lt "$count" ]; do
		value=$($TMUX show -gqv "$option" 2>/dev/null || true)
		[ "$value" = "$expected" ] ||
			fail "expected $option to remain '$expected' but got '$value'"
		i=$((i + 1))
		sleep 0.2
	done
}

wait_list()
{
	event=$1
	name=$2
	i=0

	while [ $i -lt 50 ]; do
		if [ "$event" = 1 ]; then
			value=$($TMUX wait-for -E -l "$name" 2>/dev/null || true)
		else
			value=$($TMUX wait-for -l "$name" 2>/dev/null || true)
		fi
		if [ -n "$value" ]; then
			printf '%s\n' "$value" | sed -n '1p'
			return
		fi
		i=$((i + 1))
		sleep 0.2
	done
	fail "wait-for -l $name found no waiters"
}

listed_names()
{
	$TMUX2 capture-pane -p -t outer | awk '/^client-[0-9]+/ { print $1 }'
}

$TMUX new -d -s wf -n initial || fail "new-session failed"

$TMUX wait-for wf-list &
list_pid=$!
client=$(wait_list 0 wf-list)
$TMUX wait-for -w "$client" wf-list || fail "wait-for -w wf-list failed"
wait "$list_pid" || fail "wait-for -w did not wake channel waiter"

$TMUX set -g @forced 0 || fail "set @forced failed"
$TMUX wait-for -E @forced-event \; set -g @forced 1 &
forced_pid=$!
client=$(wait_list 1 @forced-event)
$TMUX wait-for -E -w "$client" @forced-event ||
	fail "wait-for -E -w @forced-event failed"
wait "$forced_pid" || fail "wait-for -E -w did not wake event waiter"
[ "$($TMUX show -gqv @forced)" = 1 ] ||
	fail "wait-for -E -w did not continue event waiter"

if $TMUX wait-for -E foobar 2>/dev/null; then
	fail "wait-for -E accepted invalid event"
fi

$TMUX wait-for -E @not-yet-fired &
not_yet_pid=$!
client=$(wait_list 1 @not-yet-fired)
$TMUX wait-for -E -w "$client" @not-yet-fired ||
	fail "wait-for -E -w @not-yet-fired failed"
wait "$not_yet_pid" || fail "wait-for -E @not-yet-fired failed"

$TMUX set -g @wf_value 0 || fail "set @wf_value failed"
$TMUX set-hook -g -B '@wf::#{@wf_value}' 'wait-for -S wf-hook' ||
	fail "set-hook -B failed"

$TMUX wait-for -E @wf \; wait-for -S wf-event &
event_pid=$!

# Let the monitor take its first sample so the next change is reported.
sleep 1.5

$TMUX set -g @wf_value 1 || fail "set @wf_value 1 failed"

wait_channel wf-event
wait_channel wf-hook
wait "$event_pid" || fail "wait-for -E command failed"

$TMUX set -g @late 0 || fail "set @late failed"
$TMUX wait-for -E @wf \; set -g @late 1 \; wait-for -S wf-late &
late_pid=$!
assert_unchanged @late 0 5

$TMUX set -g @wf_value 2 || fail "set @wf_value 2 failed"
wait_channel wf-late
wait "$late_pid" || fail "late wait-for -E command failed"

$TMUX set -g @filtered 0 || fail "set @filtered failed"
$TMUX wait-for -E -F '#{==:#{value},3}' @wf \; set -g @filtered 1 \; \
	wait-for -S wf-filtered &
filtered_pid=$!
assert_unchanged @filtered 0 5

$TMUX set -g @wf_value unmatched || fail "set @wf_value unmatched failed"
assert_unchanged @filtered 0 5

$TMUX set -g @wf_value 3 || fail "set @wf_value 3 failed"
wait_channel wf-filtered
wait "$filtered_pid" || fail "filtered wait-for -E command failed"

verbose_file="$OUT/verbose"
$TMUX wait-for -E -v @wf \; wait-for -S wf-verbose >"$verbose_file" &
verbose_pid=$!

wait_for_output "client-$verbose_pid" $TMUX wait-for -E -l @wf ||
	fail "verbose waiter did not register"
$TMUX set -g @wf_value 4 || fail "set @wf_value 4 failed"
wait_channel wf-verbose
wait "$verbose_pid" || fail "verbose wait-for -E command failed"
grep '^event=@wf$' "$verbose_file" >/dev/null ||
	fail "verbose wait-for -E did not print event payload"
grep '^value=4$' "$verbose_file" >/dev/null ||
	fail "verbose wait-for -E did not print value payload"
grep '^_hook_monitor=' "$verbose_file" >/dev/null &&
	fail "verbose wait-for -E printed private payload"

$TMUX new -d -s wf2 -n initial || fail "new-session wf2 failed"

$TMUX wait-for -E window-renamed \; wait-for -S wf-renamed &
renamed_pid=$!

wait_for_output "client-$renamed_pid" $TMUX wait-for -E -l window-renamed ||
	fail "window-renamed waiter did not register"
$TMUX rename-window -t wf2:0 renamed || fail "rename-window failed"
wait_channel wf-renamed
wait "$renamed_pid" || fail "wait-for -E window-renamed failed"

$TMUX set-hook -g window-renamed 'wait-for -S wf-hook-renamed' ||
	fail "set-hook window-renamed failed"
$TMUX rename-window -t wf2:0 renamed-again ||
	fail "rename-window renamed-again failed"
wait_channel wf-hook-renamed

$TMUX set -g @builtin_filtered 0 || fail "set @builtin_filtered failed"
target=$($TMUX splitw -d -t wf2:0 -P -F '#{pane_id}' 'sleep 30') ||
	fail "split-window target failed"
$TMUX wait-for -E -F "#{==:#{pane},$target}" pane-exited \; \
	set -g @builtin_filtered 1 \; wait-for -S wf-builtin-filtered &
builtin_filtered_pid=$!
assert_unchanged @builtin_filtered 0 5

$TMUX splitw -d -t wf2:0 'true' || fail "split-window nonmatching failed"
assert_unchanged @builtin_filtered 0 5

$TMUX send-keys -t "$target" C-c || fail "send C-c to target failed"
wait_channel wf-builtin-filtered
wait "$builtin_filtered_pid" ||
	fail "filtered wait-for -E pane-exited command failed"

$TMUX new-window -d -t wf -n bg 'exec sleep 100' ||
	fail "new-window bg failed"
$TMUX set -g @done 0 || fail "set @done failed"
$TMUX bind -n F6 'wait-for -E -v pane-mode-entered ; set -g @done 1' ||
	fail "bind F6 failed"
$TMUX bind -n F7 \
	"wait-for -E -v -F '#{==:#{current_mode},copy-mode}' \
	pane-mode-entered ; set -g @done 2" || fail "bind F7 failed"

$TMUX2 new-session -d -s outer -x80 -y24 "$TMUX attach -t wf" ||
	fail "new-session outer failed"
wait_for_clients 1 $TMUX || fail "inner client did not attach"
attached=$($TMUX list-clients -F '#{client_name}') || exit 1

# One-shot wait-for -E -v on pane-mode-entered.
$TMUX2 send-keys -t outer F6 || fail "send-keys F6 failed"
wait_for_output "$attached" $TMUX wait-for -E -l pane-mode-entered ||
	fail "F6 waiter did not register"
$TMUX copy-mode -t wf:bg || fail "copy-mode failed"
wait_for_output 1 $TMUX show -gqv @done ||
	fail "server crashed or F6 waiter did not finish"
wait_for_output "" $TMUX wait-for -E -l pane-mode-entered ||
	fail "F6 waiter was not removed"
wait_for_output view-mode \
	$TMUX display-message -p -t wf:0.0 '#{pane_mode}' ||
	fail "view-mode was not entered"
wait_for_text "event=pane-mode-entered" $TMUX2 capture-pane -p -t outer ||
	fail "verbose payload was not printed"

# Exit view-mode and copy-mode, then test filtered wait-for -E -v where the
# first event opens view-mode (firing pane-mode-entered again) without matching.
$TMUX copy-mode -q -t wf:0.0 || fail "cancel view-mode failed"
wait_for_output "" $TMUX display-message -p -t wf:0.0 '#{pane_mode}' ||
	fail "view-mode did not exit"
$TMUX copy-mode -q -t wf:bg || fail "cancel copy-mode failed"

$TMUX2 send-keys -t outer F7 || fail "send-keys F7 failed"
wait_for_output "$attached" $TMUX wait-for -E -l pane-mode-entered ||
	fail "F7 waiter did not register"
$TMUX clock-mode -t wf:bg || fail "clock-mode failed"
wait_for_output view-mode \
	$TMUX display-message -p -t wf:0.0 '#{pane_mode}' ||
	fail "view-mode was not entered on non-matching event"
[ "$($TMUX show -gqv @done)" = 1 ] ||
	fail "filtered waiter woke on non-matching event"
output_is "$attached" $TMUX wait-for -E -l pane-mode-entered ||
	fail "filtered waiter disappeared on non-matching event"

$TMUX copy-mode -q -t wf:bg || fail "cancel clock-mode failed"
$TMUX copy-mode -t wf:bg || fail "second copy-mode failed"
wait_for_output 2 $TMUX show -gqv @done ||
	fail "filtered waiter did not wake on copy-mode"
wait_for_output "" $TMUX wait-for -E -l pane-mode-entered ||
	fail "F7 waiter was not removed"

# An attached client should see all matching waiters in registration order.
$TMUX copy-mode -q -t wf:0.0 || fail "cancel view-mode failed"
$TMUX wait-for -E @listed &
first=$!
wait_for_output "client-$first" $TMUX wait-for -E -l @listed || exit 1
$TMUX wait-for -E @listed &
second=$!
names=$(printf 'client-%s\nclient-%s' "$first" "$second")
wait_for_output "$names" $TMUX wait-for -E -l @listed || exit 1
$TMUX bind -n F8 'wait-for -E -l @listed' || exit 1
$TMUX2 send-keys -t outer F8 || exit 1
wait_for_output "$names" listed_names || fail "incorrect waiter list"
$TMUX set-hook -E @listed || exit 1
wait_for_output "" $TMUX wait-for -E -l @listed || exit 1
wait "$first" && wait "$second" || fail "listed waiters did not finish"

exit 0
