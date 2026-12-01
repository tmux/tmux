#!/bin/sh

# Tests for stashed floating panes.

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
export PATH TERM LC_ALL

. ./regress-common.inc

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
OUT=$(test_tmpdir) || exit 1
TMUX_TMPDIR="$OUT"
export TMUX_TMPDIR
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMUX2="$TEST_TMUX -LtestB$$ -f/dev/null"

cleanup()
{
	stop_servers
	rm -rf "$OUT"
}
trap cleanup EXIT

fail()
{
	echo "$*" >&2
	exit 1
}

must_equal()
{
	got=$1
	want=$2
	[ "$got" = "$want" ] || fail "got '$got', expected '$want'"
}

must_fail()
{
	"$@" >/dev/null 2>&1 && fail "unexpected success: $*"
	return 0
}

check()
{
	got=$($TMUX display-message -p -t "$1" "$2") || exit 1
	[ "$got" = "$3" ] || fail "$1 $2: got '$got', expected '$3'"
}

$TMUX new-session -d -s main -x 80 -y 24 'cat' || exit 1
w1=$($TMUX display-message -p -t main:0 '#{window_id}') || exit 1
p1=$($TMUX display-message -p -t main:0 '#{pane_id}') || exit 1
w2=$($TMUX new-window -dPF '#{window_id}' -t main 'cat') || exit 1
$TMUX resize-window -t "$w1" -x 80 -y 24 || exit 1
$TMUX resize-window -t "$w2" -x 80 -y 24 || exit 1

# Basic break-pane -S and join-pane -S with a named stash.
fp=$($TMUX new-pane -t "$w1" -PF '#{pane_id}' -x 30 -y 10 -X 4 -Y 2 'cat') ||
    fail "new-pane failed"
check "$w1" '#{window_panes}' 2
check main '#{session_stashed_panes}' 0

stashed_id=$($TMUX break-pane -S -P -n scratch -s "$fp") ||
    fail "break-pane -S failed"
must_equal "$stashed_id" "$fp"

# Stashed panes are excluded from normal window and session pane lists.
check "$w1" '#{window_panes}' 1
check "$w1" '#{P:#{pane_id}}' "$p1"
must_equal "$($TMUX list-panes -t "$w1" -F '#{pane_id}')" "$p1"
must_equal "$($TMUX list-panes -s -t main -F '#{pane_id}' | grep -c "^$fp\$")" 0
must_equal "$($TMUX list-panes -a -F '#{pane_id}' | grep -c "^$fp\$")" 0
check main '#{session_stashed_panes}' 1

must_equal \
    "$($TMUX list-panes -S -t main -F '#{pane_id}:#{pane_stash_name}:#{pane_stashed_flag}:#{pane_flags}:#{window_id}')" \
    "$fp:scratch:1:S:"

$TMUX join-pane -S -n scratch -t "$w2" || fail "join-pane -S failed"
check main '#{session_stashed_panes}' 0
check "$w1" '#{window_panes}' 1
check "$w2" '#{window_panes}' 2
check "$fp" '#{window_id}:#{pane_floating_flag}:#{pane_stashed_flag}:#{pane_stash_name}' \
    "$w2:1:0:scratch"
check "$fp" '#{pane_width}x#{pane_height}@#{pane_left},#{pane_top}' '28x8@5,3'
$TMUX kill-pane -t "$fp" || exit 1

# Unnamed stashes restore in LIFO order.
u1=$($TMUX new-pane -t "$w1" -PF '#{pane_id}' -x 20 -y 6 -X 2 -Y 2 'cat') || exit 1
u2=$($TMUX new-pane -t "$w1" -PF '#{pane_id}' -x 20 -y 6 -X 6 -Y 4 'cat') || exit 1
$TMUX break-pane -S -s "$u1" || exit 1
$TMUX break-pane -S -s "$u2" || exit 1
check main '#{session_stashed_panes}' 2
$TMUX join-pane -S -t "$w2" || exit 1
check "$w2" '#{pane_id}' "$u2"
$TMUX join-pane -S -t "$w2" || exit 1
check "$w2" '#{pane_id}' "$u1"
$TMUX kill-pane -t "$u1" || exit 1
$TMUX kill-pane -t "$u2" || exit 1

# new-pane -g / -n toggles, restores across windows, moves, and focuses.
pad=$($TMUX new-pane -g -n pad -t "$w1" -PF '#{pane_id}' -x 30 -y 10 -X 4 -Y 2 \
    'sh -c "printf ALIVE_PAD; exec cat"') || fail "new-pane -g -n create failed"
wait_for_text ALIVE_PAD $TMUX capture-pane -p -t "$pad" || exit 1

$TMUX new-pane -g -n pad -t "$w1" || fail "new-pane -g -n stash failed"
check "$w1" '#{window_panes}' 1
check main '#{session_stashed_panes}' 1

got=$($TMUX new-pane -g -n pad -t "$w2" -PF '#{pane_id}') ||
    fail "new-pane -g -n restore failed"
must_equal "$got" "$pad"
check "$w2" '#{window_panes}' 2
$TMUX capture-pane -p -t "$pad" | grep -Fq ALIVE_PAD ||
    fail "stashed pane lost content across restore"

got=$($TMUX new-pane -g -n pad -t "$w1" -PF '#{pane_id}') ||
    fail "new-pane -g -n move failed"
must_equal "$got" "$pad"
check "$w2" '#{window_panes}' 1
check "$w1" '#{window_panes}' 2
check main '#{session_stashed_panes}' 0

$TMUX select-pane -t "$p1" || exit 1
$TMUX new-pane -n pad -t "$w1" || fail "new-pane -n focus failed"
check "$w1" '#{pane_id}' "$pad"
check "$w1" '#{window_panes}' 2

$TMUX new-pane -g -n pad -t "$w1" || exit 1
check main '#{session_stashed_panes}' 1
$TMUX kill-pane -S -n pad -t main || fail "kill-pane -S -n failed"
check main '#{session_stashed_panes}' 0

# Anonymous new-pane -g creates, stashes, and restores the top stashed pane.
anon=$($TMUX new-pane -g -t "$w1" -PF '#{pane_id}' -x 20 -y 6 -X 2 -Y 2 'cat') ||
    fail "new-pane -g create failed"
check "$w1" '#{window_panes}' 2
$TMUX new-pane -g -t "$anon" || fail "new-pane -g stash failed"
check "$w1" '#{window_panes}' 1
check main '#{session_stashed_panes}' 1
got=$($TMUX new-pane -g -t "$w2" -PF '#{pane_id}') ||
    fail "new-pane -g restore failed"
must_equal "$got" "$anon"
check "$w2" '#{window_panes}' 2
$TMUX kill-pane -t "$anon" || exit 1

# Output written while stashed is kept when the pane is restored.
TRIG="$OUT/bg-trig"
DONE="$OUT/bg-done"
bg=$($TMUX new-pane -g -n bg -t "$w1" -PF '#{pane_id}' -x 30 -y 8 -X 2 -Y 2 \
    "sh -c 'while [ ! -f \"$TRIG\" ]; do sleep 0.05; done; printf \"BG_STASH_OK\\n\"; : >\"$DONE\"; exec cat'") ||
    exit 1
$TMUX break-pane -S -s "$bg" || exit 1
: >"$TRIG"
wait_until test -f "$DONE" || fail "stashed pane process did not run"
$TMUX join-pane -S -n bg -t "$w2" || exit 1
wait_for_text BG_STASH_OK $TMUX capture-pane -p -t "$bg" ||
    fail "output produced while stashed was lost"
$TMUX kill-pane -t "$bg" || exit 1

# Restoring onto smaller windows clamps position and size, respecting borders.
wbig=$($TMUX new-window -dPF '#{window_id}' -t main 'cat') || exit 1
wsmall=$($TMUX new-window -dPF '#{window_id}' -t main 'cat') || exit 1
wtiny=$($TMUX new-window -dPF '#{window_id}' -t main 'cat') || exit 1
$TMUX resize-window -t "$wbig" -x 120 -y 40 || exit 1
$TMUX resize-window -t "$wsmall" -x 60 -y 20 || exit 1
$TMUX resize-window -t "$wtiny" -x 30 -y 10 || exit 1

gp=$($TMUX new-pane -t "$wbig" -PF '#{pane_id}' -n geom \
    -x 40 -y 12 -X 70 -Y 24 'cat') || exit 1
check "$gp" '#{pane_width}x#{pane_height}@#{pane_left},#{pane_top}' '38x10@71,25'
$TMUX break-pane -S -s "$gp" || exit 1

$TMUX join-pane -S -n geom -t "$wsmall" || exit 1
check "$gp" '#{pane_width}x#{pane_height}@#{pane_left},#{pane_top}' '38x10@21,9'
$TMUX break-pane -S -s "$gp" || exit 1

$TMUX join-pane -S -n geom -t "$wtiny" || exit 1
check "$gp" '#{pane_width}x#{pane_height}@#{pane_left},#{pane_top}' '28x8@1,1'
$TMUX break-pane -S -s "$gp" || exit 1

$TMUX new-pane -n geom -t "$wbig" -x 26 -y 8 -X 10 -Y 4 || exit 1
check "$gp" '#{pane_width}x#{pane_height}@#{pane_left},#{pane_top}' '24x6@11,5'
$TMUX kill-pane -t "$gp" || exit 1

nb=$($TMUX new-pane -t "$wbig" -PF '#{pane_id}' -n noborder -B none \
    -x 40 -y 12 -X 70 -Y 24 'cat') || exit 1
check "$nb" '#{pane_width}x#{pane_height}@#{pane_left},#{pane_top}' '40x12@70,24'
$TMUX break-pane -S -s "$nb" || exit 1
$TMUX join-pane -S -n noborder -t "$wsmall" || exit 1
check "$nb" '#{pane_width}x#{pane_height}@#{pane_left},#{pane_top}' '40x12@20,8'
$TMUX kill-pane -t "$nb" || exit 1
$TMUX kill-window -t "$wbig" || exit 1
$TMUX kill-window -t "$wsmall" || exit 1
$TMUX kill-window -t "$wtiny" || exit 1

# Float-over-zoom (-A) survives stashing and restoring across zoomed windows.
z1=$($TMUX new-window -dPF '#{window_id}' -t main 'cat') || exit 1
z2=$($TMUX new-window -dPF '#{window_id}' -t main 'cat') || exit 1
$TMUX split-window -t "$z1" 'cat' || exit 1
$TMUX split-window -t "$z2" 'cat' || exit 1
$TMUX resize-pane -Z -t "$z1" || exit 1
$TMUX resize-pane -Z -t "$z2" || exit 1
check "$z1" '#{window_zoomed_flag}' 1
check "$z2" '#{window_zoomed_flag}' 1

zp=$($TMUX new-pane -g -n zpad -A -t "$z1" -PF '#{pane_id}' -x 20 -y 6 -X 5 -Y 3 'cat') || exit 1
check "$z1" '#{window_zoomed_flag}:#{pane_id}' "1:$zp"

$TMUX new-pane -g -n zpad -t "$z1" || exit 1
check "$z1" '#{window_zoomed_flag}' 1
check main '#{session_stashed_panes}' 1

$TMUX new-pane -g -n zpad -t "$z2" || exit 1
check "$z2" '#{window_zoomed_flag}:#{pane_id}' "1:$zp"

# Restoring an ordinary float onto a zoomed window unzooms it even when a -A
# pane is currently active.
nz=$($TMUX new-pane -t "$w1" -PF '#{pane_id}' -n nozoom -x 20 -y 6 -X 4 -Y 2 'cat') || exit 1
$TMUX break-pane -S -s "$nz" || exit 1
$TMUX join-pane -S -n nozoom -t "$z2" || exit 1
check "$z2" '#{window_zoomed_flag}' 0
check "$nz" '#{pane_floating_flag}:#{pane_width}x#{pane_height}' '1:18x4'
$TMUX kill-pane -t "$nz" || exit 1
$TMUX kill-pane -t "$zp" || exit 1

# A zoomed floating pane can be stashed and restores its saved floating size.
zfp=$($TMUX new-pane -t "$z1" -PF '#{pane_id}' -n zfloat -x 24 -y 8 -X 6 -Y 3 'cat') || exit 1
$TMUX resize-pane -Z -t "$zfp" || exit 1
check "$z1" '#{window_zoomed_flag}' 1
$TMUX break-pane -S -s "$zfp" || fail "stashing zoomed floating pane failed"
check "$z1" '#{window_zoomed_flag}' 0
check main '#{session_stashed_panes}' 1
$TMUX join-pane -S -n zfloat -t "$z2" || exit 1
check "$zfp" '#{pane_floating_flag}:#{pane_width}x#{pane_height}@#{pane_left},#{pane_top}' \
    '1:22x6@7,4'
$TMUX kill-pane -t "$zfp" || exit 1
$TMUX kill-window -t "$z1" || exit 1
$TMUX kill-window -t "$z2" || exit 1

# Hooks and process exit while stashed, with remain-on-exit off and on.
HLOG="$OUT/hooks.log"
: >"$HLOG"
$TMUX set-hook -g pane-stashed \
    "run-shell 'echo stashed:#{hook_pane}:#{hook_stash_name} >>\"$HLOG\"'" || exit 1
$TMUX set-hook -g pane-unstashed \
    "run-shell 'echo unstashed:#{hook_pane}:#{hook_stash_name} >>\"$HLOG\"'" || exit 1
$TMUX set-hook -g pane-exited \
    "run-shell 'echo exited:#{hook_pane} >>\"$HLOG\"'" || exit 1
$TMUX set-hook -g pane-died \
    "run-shell 'echo died:#{hook_pane}:#{hook_exit_status} >>\"$HLOG\"'" || exit 1

TEXIT="$OUT/exit-off"
ep=$($TMUX new-pane -t "$w1" -PF '#{pane_id}' -n ephemeral -x 20 -y 6 -X 2 -Y 2 \
    "sh -c 'while [ ! -f \"$TEXIT\" ]; do sleep 0.05; done; exit 0'") || exit 1
$TMUX break-pane -S -s "$ep" || exit 1
wait_for_text "stashed:$ep:ephemeral" cat "$HLOG" ||
    fail "pane-stashed hook did not fire"
: >"$TEXIT"
wait_for_output 0 $TMUX display-message -p -t main '#{session_stashed_panes}' ||
    fail "exited stashed pane was not removed"
wait_for_text "exited:$ep" cat "$HLOG" ||
    fail "pane-exited hook did not fire for stashed pane"

TDIED="$OUT/exit-on"
dp=$($TMUX new-pane -t "$w1" -PF '#{pane_id}' -n sticky -x 30 -y 8 -X 2 -Y 2 \
    "sh -c 'printf STICKY_OUT; while [ ! -f \"$TDIED\" ]; do sleep 0.05; done; exit 7'") || exit 1
$TMUX set-option -p -t "$dp" remain-on-exit on || exit 1
wait_for_text STICKY_OUT $TMUX capture-pane -p -t "$dp" || exit 1
$TMUX break-pane -S -s "$dp" || exit 1
: >"$TDIED"
wait_for_output "1:7" $TMUX list-panes -S -t main -F '#{pane_dead}:#{pane_dead_status}' ||
    fail "dead stashed pane state wrong"
wait_for_text "died:$dp:7" cat "$HLOG" ||
    fail "global pane-died hook did not fire for stashed pane"

$TMUX join-pane -S -n sticky -t "$w2" || exit 1
wait_for_text "unstashed:$dp:sticky" cat "$HLOG" ||
    fail "pane-unstashed hook did not fire"
check "$dp" '#{pane_dead}:#{pane_dead_status}' '1:7'
$TMUX capture-pane -p -S - -t "$dp" | grep -Fq STICKY_OUT ||
    fail "dead stashed pane lost output"
$TMUX kill-pane -t "$dp" || exit 1

# Pane-local hooks on the stashed pane fire without leaking hooks from another
# pane in the session.
PLOG="$OUT/pane-hook.log"
: >"$PLOG"
LEAKLOG="$OUT/leak.log"
$TMUX set-hook -p -t "$p1" pane-stashed \
    "run-shell 'echo leaked-stashed >>\"$LEAKLOG\"'" || exit 1
$TMUX set-hook -p -t "$p1" pane-died \
    "run-shell 'echo leaked-died >>\"$LEAKLOG\"'" || exit 1
TDIED2="$OUT/exit-on2"
dp2=$($TMUX new-pane -t "$w1" -PF '#{pane_id}' -n sticky2 -x 30 -y 8 -X 2 -Y 2 \
    "sh -c 'while [ ! -f \"$TDIED2\" ]; do sleep 0.05; done; exit 3'") || exit 1
$TMUX set-option -p -t "$dp2" remain-on-exit on || exit 1
$TMUX set-hook -p -t "$dp2" pane-died \
    "run-shell 'echo pane-died-local:#{hook_pane} >>\"$PLOG\"'" || exit 1
$TMUX break-pane -S -s "$dp2" || exit 1
: >"$TDIED2"
wait_for_text "pane-died-local:$dp2" cat "$PLOG" ||
    fail "pane-level pane-died hook did not fire while stashed"
[ ! -s "$LEAKLOG" ] || fail "unrelated pane hook fired: $(cat "$LEAKLOG")"
$TMUX set-hook -pu -t "$p1" pane-stashed || exit 1
$TMUX set-hook -pu -t "$p1" pane-died || exit 1
$TMUX kill-pane -S -n sticky2 -t main || exit 1

$TMUX set-hook -gu pane-stashed || exit 1
$TMUX set-hook -gu pane-unstashed || exit 1
$TMUX set-hook -gu pane-exited || exit 1
$TMUX set-hook -gu pane-died || exit 1

# Invalid targets, flags, and duplicate stash names must fail.
must_fail $TMUX break-pane -S -s "$p1"
mp=$($TMUX new-pane -O -t "$w1" -PF '#{pane_id}' -x 20 -y 6 -X 2 -Y 2 'cat') || exit 1
must_fail $TMUX break-pane -S -s "$mp"
$TMUX kill-pane -t "$mp" || exit 1

wlone=$($TMUX new-window -dPF '#{window_id}' -t main 'cat') || exit 1
$TMUX break-pane -W -s "$wlone" -x 20 -y 6 -X 2 -Y 2 || exit 1
must_fail $TMUX break-pane -S -s "$wlone"
$TMUX kill-window -t "$wlone" || exit 1

must_fail $TMUX break-pane -S -W -s "$p1"
must_fail $TMUX new-pane -L -n bad -t "$w1" 'cat'
must_fail $TMUX new-pane -O -n bad -t "$w1" 'cat'
must_fail $TMUX new-pane -n "" -t "$w1" 'cat'
must_fail $TMUX join-pane -S -t "$w1"
must_fail $TMUX join-pane -S -n missing -t "$w1"
must_fail $TMUX join-pane -n foo -t "$w1"
must_fail $TMUX kill-pane -S -t main
must_fail $TMUX kill-pane -S -n missing -t main
must_fail $TMUX kill-pane -n foo -t main

d1=$($TMUX new-pane -t "$w1" -PF '#{pane_id}' -n dup -x 20 -y 6 -X 2 -Y 2 'cat') || exit 1
d2=$($TMUX new-pane -t "$w1" -PF '#{pane_id}' -x 20 -y 6 -X 4 -Y 4 'cat') || exit 1
must_fail $TMUX break-pane -S -n dup -s "$d2"
$TMUX break-pane -S -s "$d1" || exit 1
must_fail $TMUX break-pane -S -n dup -s "$d2"
$TMUX break-pane -S -n keep -s "$d2" || exit 1

$TMUX kill-pane -aS -t main -f '#{==:#{pane_stash_name},dup}' || exit 1
must_equal "$($TMUX list-panes -S -t main -F '#{pane_stash_name}')" "keep"
$TMUX kill-pane -aS -t main || exit 1
check main '#{session_stashed_panes}' 0

# Multi-session listing, cross-session name collision, and session cleanup.
$TMUX new-session -d -s other -x 80 -y 24 'cat' || exit 1
PIDFILE="$OUT/stash.pid"
sp1=$($TMUX new-pane -t "$w1" -PF '#{pane_id}' -n s1pad -x 20 -y 6 -X 2 -Y 2 'cat') || exit 1
$TMUX break-pane -S -s "$sp1" || exit 1
sp2=$($TMUX new-pane -t other:0 -PF '#{pane_id}' -n s2pad -x 20 -y 6 -X 2 -Y 2 \
    "sh -c 'echo \$\$ >\"$PIDFILE\"; exec sleep 100'") || exit 1
wait_until test -s "$PIDFILE" || fail "pidfile not written"
sp2_pid=$(cat "$PIDFILE")
$TMUX break-pane -S -s "$sp2" || exit 1

all_stashed=$($TMUX list-panes -aS -F '#{session_name}:#{pane_stash_name}' | sort)
must_equal "$all_stashed" "$(printf 'main:s1pad\nother:s2pad')"

wmv=$($TMUX new-window -dPF '#{window_id}' -t other 'cat') || exit 1
mvp=$($TMUX new-pane -t "$wmv" -PF '#{pane_id}' -n s1pad -x 20 -y 6 -X 2 -Y 2 'cat') || exit 1
$TMUX move-window -s "$wmv" -t main: || exit 1
check "$mvp" '#{pane_stash_name}' ''
$TMUX kill-window -t "$wmv" || exit 1

kill -0 "$sp2_pid" 2>/dev/null || fail "stashed child exited early"
$TMUX kill-session -t other || exit 1
wait_for_exit "$sp2_pid" || fail "stashed child still running after kill-session"
$TMUX kill-pane -aS -t main || exit 1

# Attached client redraws cleanly when stashing and restoring an overlay.
$TMUX set-option -g status off || exit 1
$TMUX set-option -g window-size manual || exit 1
$TMUX new-window -t main -n draw 'sh -c "printf \"BASE_LINE_1\\nBASE_LINE_2\\nBASE_LINE_3\\nBASE_LINE_4\\n\"; exec cat"' || exit 1
$TMUX resize-window -t main:draw -x 40 -y 12 || exit 1
wait_for_text BASE_LINE_4 $TMUX capture-pane -p -t main:draw || exit 1

$TMUX2 new-session -d -s outer -x 40 -y 12 'sleep 100' || exit 1
$TMUX2 set-option -g status off || exit 1
$TMUX2 set-option -g window-size manual || exit 1
$TMUX2 respawn-pane -k -t outer:0.0 \
    "$TEST_TMUX -LtestA$$ -f/dev/null attach-session -t main" || exit 1
wait_for_clients 1 $TMUX || fail "outer client did not attach"
wait_for_text BASE_LINE_4 $TMUX2 capture-pane -p -t outer:0.0 ||
    fail "outer did not render base window"
$TMUX2 capture-pane -p -t outer:0.0 >"$OUT/base.cap" || exit 1

ov=$($TMUX new-pane -g -n ov -t main:draw -PF '#{pane_id}' \
    -x 20 -y 5 -X 0 -Y 0 'sh -c "printf OVERLAY_TXT; exec cat"') || exit 1
wait_for_text OVERLAY_TXT $TMUX2 capture-pane -p -t outer:0.0 ||
    fail "outer did not render floating overlay"

$TMUX new-pane -g -n ov -t main:draw || exit 1
wait_until capture_matches_file "$OUT/base.cap" "$OUT/after.cap" \
    $TMUX2 capture-pane -p -t outer:0.0 ||
    fail "outer screen not restored after stashing floating pane"

$TMUX new-pane -g -n ov -t main:draw || exit 1
wait_for_text OVERLAY_TXT $TMUX2 capture-pane -p -t outer:0.0 ||
    fail "outer did not render floating overlay after restore"

# Leave a live and a dead stashed pane for server shutdown.
TEND="$OUT/exit-end"
$TMUX break-pane -S -s "$ov" || exit 1
dead_end=$($TMUX new-pane -t "$w1" -PF '#{pane_id}' -n deadend -x 20 -y 6 \
    -X 2 -Y 2 "sh -c 'while [ ! -f \"$TEND\" ]; do sleep 0.05; done; exit 0'") || exit 1
$TMUX set-option -p -t "$dead_end" remain-on-exit on || exit 1
$TMUX break-pane -S -s "$dead_end" || exit 1
: >"$TEND"
wait_for_output 1 $TMUX list-panes -S -t main -f '#{==:#{pane_stash_name},deadend}' -F '#{pane_dead}' ||
    fail "deadend stashed pane did not exit"

exit 0
