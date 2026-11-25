#!/bin/sh

. ./regress-common.inc

# Check #{pane_visible} and pane-visible/pane-invisible hooks on attach/detach,
# window switches, splits, zoom, floating/modal panes, control mode clients,
# viewport clipping, resizes and pane destruction.

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
LANG=C.UTF-8
export PATH TERM LC_ALL LANG

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
OUT=$(test_tmpdir)
TMUX_TMPDIR="$OUT"
export TMUX_TMPDIR
INNER="$TEST_TMUX -LtestI$$ -f/dev/null"
OUTER="$TEST_TMUX -LtestO$$ -f/dev/null"

fail()
{
	echo "$*" >&2
	exit 1
}

cleanup()
{
	stop_server $OUTER || exit 1
	stop_server $INNER || exit 1
	rm -rf "$OUT"
}
trap cleanup EXIT

attach_cmd()
{
	printf 'env -i PATH=/bin:/usr/bin TERM=screen LC_ALL=C.UTF-8 '
	printf 'TMUX_TMPDIR=%s %s -LtestI%s -f/dev/null ' \
		"$OUT" "$TEST_TMUX" "$$"
	printf 'attach-session -t %s' "$1"
}

control_attach_cmd()
{
	printf 'env -i PATH=/bin:/usr/bin TERM=screen LC_ALL=C.UTF-8 '
	printf 'TMUX_TMPDIR=%s %s -LtestI%s -f/dev/null -C ' \
		"$OUT" "$TEST_TMUX" "$$"
	printf 'attach-session -t %s' "$1"
}

assert_visible()
{
	pane=$1
	expected=$2
	actual=$($INNER display-message -pt "$pane" '#{pane_visible}') ||
		fail "display pane_visible for $pane failed"
	[ "$actual" = "$expected" ] ||
		fail "expected pane_visible=$expected for $pane, got '$actual'"
}

# Create two windows in a detached session.
p0=$($INNER new-session -d -s main -x 80 -y 24 -PF '#{pane_id}' \
	'exec sleep 100') || fail "new-session main failed"
$INNER set-option -g status off || fail "set status off failed"
p1=$($INNER new-window -d -t main -PF '#{pane_id}' 'exec sleep 100') ||
	fail "new-window failed"

# Detached panes are not visible.
assert_visible "$p0" 0
assert_visible "$p1" 0

$INNER set-option -g @log '' || fail "set @log failed"
$INNER set-hook -g pane-visible \
	'set-option -gF @log "#{@log}|V:#{hook_pane}"' ||
	fail "set-hook pane-visible failed"
$INNER set-hook -g pane-invisible \
	'set-option -gF @log "#{@log}|I:#{hook_pane}"' ||
	fail "set-hook pane-invisible failed"

# Attach client 1: p0 becomes visible, p1 stays invisible.
$OUTER new-session -d -s outer -x 80 -y 24 "$(attach_cmd main)" ||
	fail "outer new-session failed"
$OUTER set-option -g status off || fail "outer set status off failed"
wait_for_clients 1 $INNER || fail "client 1 did not attach"
wait_for_output "|V:$p0" $INNER show-options -gqv @log ||
	fail "pane-visible on attach: $($INNER show-options -gqv @log)"
assert_visible "$p0" 1
assert_visible "$p1" 0

# A redraw does not re-fire pane-visible.
$INNER refresh-client || fail "refresh-client failed"
$INNER display-message -p '' >/dev/null || fail "sync display failed"
log=$($INNER show-options -gqv @log)
[ "$log" = "|V:$p0" ] || fail "redraw caused spurious hook: '$log'"

# Switch to window 1: p0 becomes invisible, p1 becomes visible.
$INNER set-option -g @log '' || fail "reset @log failed"
$INNER select-window -t main:1 || fail "select-window 1 failed"
assert_visible "$p0" 0
assert_visible "$p1" 1
wait_for_output "|I:$p0|V:$p1" $INNER show-options -gqv @log ||
	fail "window switch hooks wrong: $($INNER show-options -gqv @log)"

# Split window 1: p2 becomes visible, p1 stays visible.
$INNER set-option -g @log '' || fail "reset @log failed"
p2=$($INNER split-window -t "$p1" -PF '#{pane_id}' 'exec sleep 100') ||
	fail "split-window failed"
assert_visible "$p1" 1
assert_visible "$p2" 1
wait_for_output "|V:$p2" $INNER show-options -gqv @log ||
	fail "split-window hook wrong: $($INNER show-options -gqv @log)"

# Zoom p2: p1 becomes invisible, p2 stays visible.
$INNER set-option -g @log '' || fail "reset @log failed"
$INNER resize-pane -Z -t "$p2" || fail "zoom failed"
assert_visible "$p1" 0
assert_visible "$p2" 1
wait_for_output "|I:$p1" $INNER show-options -gqv @log ||
	fail "zoom hook wrong: $($INNER show-options -gqv @log)"

# Unzoom: p1 becomes visible again, p2 stays visible.
$INNER set-option -g @log '' || fail "reset @log failed"
$INNER resize-pane -Z -t "$p2" || fail "unzoom failed"
assert_visible "$p1" 1
assert_visible "$p2" 1
wait_for_output "|V:$p1" $INNER show-options -gqv @log ||
	fail "unzoom hook wrong: $($INNER show-options -gqv @log)"

# Killing a visible pane does not fire pane-invisible.
$INNER set-option -g @log '' || fail "reset @log failed"
$INNER kill-pane -t "$p2" || fail "kill-pane p2 failed"
$INNER display-message -p '' >/dev/null || fail "sync display failed"
log=$($INNER show-options -gqv @log)
[ -z "$log" ] || fail "kill-pane fired spurious hook: '$log'"
assert_visible "$p1" 1

# A small floating pane leaves p1 visible.
$INNER set-option -g @log '' || fail "reset @log failed"
fp_small=$($INNER new-pane -d -PF '#{pane_id}' -x 20 -y 6 -X 5 -Y 5 \
	-t "$p1" 'exec sleep 100') || fail "partial floating pane failed"
assert_visible "$p1" 1
assert_visible "$fp_small" 1
wait_for_output "|V:$fp_small" $INNER show-options -gqv @log ||
	fail "partial float hook wrong: $($INNER show-options -gqv @log)"

$INNER set-option -g @log '' || fail "reset @log failed"
$INNER kill-pane -t "$fp_small" || fail "kill partial float failed"
$INNER display-message -p '' >/dev/null || fail "sync display failed"
log=$($INNER show-options -gqv @log)
[ -z "$log" ] || fail "killing partial float fired spurious hook: '$log'"
assert_visible "$p1" 1

# A modal pane covering the whole window hides p1.
$INNER set-option -g @log '' || fail "reset @log failed"
fp_full=$($INNER new-pane -O -PF '#{pane_id}' -B none -x 80 -y 24 -X 0 -Y 0 \
	-t "$p1" 'exec sleep 100') || fail "full modal pane failed"
assert_visible "$p1" 0
assert_visible "$fp_full" 1
wait_for_output "|I:$p1|V:$fp_full" $INNER show-options -gqv @log ||
	fail "full modal hook wrong: $($INNER show-options -gqv @log)"

# Killing the modal pane makes p1 visible again.
$INNER set-option -g @log '' || fail "reset @log failed"
$INNER kill-pane -t "$fp_full" || fail "kill full modal failed"
assert_visible "$p1" 1
wait_for_output "|V:$p1" $INNER show-options -gqv @log ||
	fail "modal close hook wrong: $($INNER show-options -gqv @log)"

# Swapping windows without -d changes which window is shown in main:1.
$INNER set-option -g @log '' || fail "reset @log failed"
$INNER swap-window -s main:1 -t main:0 || fail "swap-window failed"
assert_visible "$p0" 1
assert_visible "$p1" 0
wait_for_output "|V:$p0|I:$p1" $INNER show-options -gqv @log ||
	fail "swap-window hooks wrong: $($INNER show-options -gqv @log)"

$INNER set-option -g @log '' || fail "reset @log failed"
$INNER swap-window -s main:1 -t main:0 || fail "swap-window back failed"
assert_visible "$p0" 0
assert_visible "$p1" 1
wait_for_output "|I:$p0|V:$p1" $INNER show-options -gqv @log ||
	fail "swap-window back hooks wrong: $($INNER show-options -gqv @log)"

# Querying #{pane_visible} in the same command sequence as kill-pane rebuilds
# the scene on demand before the redraw loop runs.
$INNER set-option -g @log '' || fail "reset @log failed"
fp_seq=$($INNER new-pane -PF '#{pane_id}' -B none -x 80 -y 24 -X 0 -Y 0 \
	-t "$p1" 'exec sleep 100') || fail "seq float pane failed"
assert_visible "$p1" 0
assert_visible "$fp_seq" 1
wait_for_output "|I:$p1|V:$fp_seq" $INNER show-options -gqv @log ||
	fail "seq float hook wrong: $($INNER show-options -gqv @log)"

$INNER set-option -g @log '' || fail "reset @log failed"
$INNER set-option -g @ifvis '' || fail "reset @ifvis failed"
$INNER kill-pane -t "$fp_seq" \; \
	if-shell -t "$p1" -F '#{pane_visible}' \
	'set-option -g @ifvis 1' 'set-option -g @ifvis 0' ||
	fail "kill-pane; if-shell failed"
ifvis=$($INNER show-options -gqv @ifvis)
[ "$ifvis" = "1" ] ||
	fail "kill-pane; if-shell pane_visible expected 1, got '$ifvis'"
wait_for_output "|V:$p1" $INNER show-options -gqv @log ||
	fail "kill-pane; if-shell hook wrong: $($INNER show-options -gqv @log)"

# Floating an existing tiled pane with break-pane -W hides covered panes.
$INNER set-option -g @log '' || fail "reset @log failed"
bp=$($INNER split-window -t "$p1" -PF '#{pane_id}' 'exec sleep 100') ||
	fail "split-window bp failed"
wait_for_output "|V:$bp" $INNER show-options -gqv @log ||
	fail "split-window bp hook wrong: $($INNER show-options -gqv @log)"

$INNER set-option -g @log '' || fail "reset @log failed"
$INNER break-pane -W -x 80 -y 24 -X 0 -Y 0 -s "$bp" ||
	fail "break-pane -W failed"
assert_visible "$p1" 0
assert_visible "$bp" 1
wait_for_output "|I:$p1" $INNER show-options -gqv @log ||
	fail "break-pane -W hook wrong: $($INNER show-options -gqv @log)"

$INNER set-option -g @log '' || fail "reset @log failed"
$INNER kill-pane -t "$bp" || fail "kill-pane bp failed"
assert_visible "$p1" 1
wait_for_output "|V:$p1" $INNER show-options -gqv @log ||
	fail "kill floated bp hook wrong: $($INNER show-options -gqv @log)"

# Joining a detached pane as a full-screen float with join-pane -W updates
# visibility for both panes, and breaking it back out to a detached session
# immediately updates #{pane_visible} in the same command sequence.
jp=$($INNER new-session -d -s stash -x 80 -y 24 -PF '#{pane_id}' \
	'exec sleep 100') || fail "new-session stash failed"
assert_visible "$jp" 0
$INNER set-option -g @log '' || fail "reset @log failed"
$INNER join-pane -W -x 80 -y 24 -X 0 -Y 0 -s "$jp" -t "$p1" ||
	fail "join-pane -W failed"
assert_visible "$p1" 0
assert_visible "$jp" 1
wait_for_output "|I:$p1|V:$jp" $INNER show-options -gqv @log ||
	fail "join-pane -W hooks wrong: $($INNER show-options -gqv @log)"

$INNER new-session -d -s stash -x 80 -y 24 'exec sleep 100' ||
	fail "recreate stash failed"
$INNER set-option -g @log '' || fail "reset @log failed"
$INNER set-option -g @ifvis '' || fail "reset @ifvis failed"
$INNER break-pane -d -s "$jp" -t stash: \; \
	if-shell -t "$jp" -F '#{pane_visible}' \
	'set-option -g @ifvis 1' 'set-option -g @ifvis 0' ||
	fail "break-pane -d; if-shell failed"
ifvis=$($INNER show-options -gqv @ifvis)
[ "$ifvis" = "0" ] ||
	fail "break-pane -d; if-shell pane_visible expected 0, got '$ifvis'"
assert_visible "$p1" 1
assert_visible "$jp" 0
wait_for_output "|V:$p1|I:$jp" $INNER show-options -gqv @log ||
	fail "break-pane -d hooks wrong: $($INNER show-options -gqv @log)"
$INNER kill-session -t stash || fail "kill-session stash failed"

# Replacing an active linked window with new-window -k hides the displaced
# window and shows the new one.
$INNER new-session -d -s backup -x 80 -y 24 'exec sleep 100' ||
	fail "new-session backup failed"
$INNER link-window -d -s main:1 -t backup:1 || fail "link-window failed"
$INNER set-option -g @log '' || fail "reset @log failed"
p1_new=$($INNER new-window -k -t main:1 -PF '#{pane_id}' 'exec sleep 100') ||
	fail "new-window -k failed"
assert_visible "$p1" 0
assert_visible "$p1_new" 1
wait_for_output "|I:$p1|V:$p1_new" $INNER show-options -gqv @log ||
	fail "new-window -k hooks wrong: $($INNER show-options -gqv @log)"
$INNER kill-session -t backup || fail "kill-session backup failed"
p1=$p1_new

# A second client attaching does not re-fire pane-visible.
$INNER set-option -g @log '' || fail "reset @log failed"
$OUTER new-window -d "$(attach_cmd main)" || fail "outer new-window failed"
wait_for_clients 2 $INNER || fail "client 2 did not attach"
$INNER display-message -p '' >/dev/null || fail "sync display failed"
log=$($INNER show-options -gqv @log)
[ -z "$log" ] || fail "second client attach fired spurious hook: '$log'"
assert_visible "$p1" 1

# Detaching one client while another stays attached leaves p1 visible.
c1=$($INNER list-clients -F '#{client_name}' | head -n 1)
$INNER detach-client -t "$c1" || fail "detach client 1 failed"
wait_for_clients 1 $INNER || fail "client 1 did not detach"
$INNER display-message -p '' >/dev/null || fail "sync display failed"
log=$($INNER show-options -gqv @log)
[ -z "$log" ] || fail "first client detach fired spurious hook: '$log'"
assert_visible "$p1" 1

# Detaching the last client makes p1 invisible.
c2=$($INNER list-clients -F '#{client_name}' | head -n 1)
$INNER detach-client -t "$c2" || fail "detach client 2 failed"
wait_for_clients 0 $INNER || fail "client 2 did not detach"
assert_visible "$p1" 0
wait_for_output "|I:$p1" $INNER show-options -gqv @log ||
	fail "last client detach hook wrong: $($INNER show-options -gqv @log)"

# Control mode clients do not count for visibility.
$INNER set-option -g @log '' || fail "reset @log failed"
$OUTER new-session -d -s ctrl -x 80 -y 24 "$(control_attach_cmd main)" ||
	fail "outer control session failed"
$OUTER set-option -g status off || fail "outer set status off failed"
wait_for_clients 1 $INNER || fail "control client did not attach"
$INNER display-message -p '' >/dev/null || fail "sync display failed"
log=$($INNER show-options -gqv @log)
[ -z "$log" ] || fail "control client fired spurious hook: '$log'"
assert_visible "$p1" 0

# Attaching a terminal client alongside the control client makes p1 visible,
# and detaching it makes p1 invisible again while the control client remains.
$OUTER new-window -d -t ctrl "$(attach_cmd main)" ||
	fail "outer terminal attach failed"
wait_for_clients 2 $INNER || fail "terminal client did not attach"
wait_for_output "|V:$p1" $INNER show-options -gqv @log ||
	fail "attach alongside control: $($INNER show-options -gqv @log)"
assert_visible "$p1" 1

$INNER set-option -g @log '' || fail "reset @log failed"
cterm=$($INNER list-clients -F '#{?client_control_mode,,#{client_name}}' |
	grep -v '^$' | head -n 1)
$INNER detach-client -t "$cterm" || fail "detach terminal client failed"
wait_for_clients 1 $INNER || fail "terminal client did not detach"
assert_visible "$p1" 0
wait_for_output "|I:$p1" $INNER show-options -gqv @log ||
	fail "detach with control left: $($INNER show-options -gqv @log)"

$INNER set-option -g @log '' || fail "reset @log failed"
cctrl=$($INNER list-clients -F '#{client_name}' | head -n 1)
$INNER detach-client -t "$cctrl" || fail "detach control client failed"
wait_for_clients 0 $INNER || fail "control client did not detach"
$INNER display-message -p '' >/dev/null || fail "sync display failed"
log=$($INNER show-options -gqv @log)
[ -z "$log" ] || fail "control detach fired spurious hook: '$log'"

# Panes outside a smaller client's viewport are not visible until panned or
# resized into view.
vp_l=$($INNER new-session -d -s vp -x 100 -y 24 -PF '#{pane_id}' \
	'exec sleep 100') || fail "new-session vp failed"
$INNER set-window-option -t vp:0 window-size manual ||
	fail "set window-size manual failed"
$INNER resize-window -t vp:0 -x 100 -y 24 || fail "resize-window vp failed"
vp_r=$($INNER split-window -h -t "$vp_l" -PF '#{pane_id}' 'exec sleep 100') ||
	fail "split-window vp failed"
$INNER select-pane -t "$vp_l" || fail "select-pane vp_l failed"

$INNER set-option -g @log '' || fail "reset @log failed"
$OUTER new-session -d -s vpout -x 40 -y 24 "$(attach_cmd vp)" ||
	fail "outer vpout session failed"
$OUTER set-option -g status off || fail "outer set status off failed"
$OUTER set-window-option -t vpout:0 window-size manual ||
	fail "outer set window-size manual failed"
wait_for_clients 1 $INNER || fail "vp client did not attach"
wait_for_output "|V:$vp_l" $INNER show-options -gqv @log ||
	fail "vp attach hooks wrong: $($INNER show-options -gqv @log)"
assert_visible "$vp_l" 1
assert_visible "$vp_r" 0

# Pan right so vp_l leaves the viewport and vp_r enters it.
$INNER set-option -g @log '' || fail "reset @log failed"
cvp=$($INNER list-clients -F '#{client_name}' | head -n 1)
$INNER refresh-client -t "$cvp" -R 60 || fail "pan right failed"
assert_visible "$vp_l" 0
assert_visible "$vp_r" 1
wait_for_output "|I:$vp_l|V:$vp_r" $INNER show-options -gqv @log ||
	fail "pan right hooks wrong: $($INNER show-options -gqv @log)"

# Pan back left so vp_l returns and vp_r leaves the viewport.
$INNER set-option -g @log '' || fail "reset @log failed"
$INNER refresh-client -t "$cvp" -L 60 || fail "pan left failed"
assert_visible "$vp_l" 1
assert_visible "$vp_r" 0
wait_for_output "|V:$vp_l|I:$vp_r" $INNER show-options -gqv @log ||
	fail "pan left hooks wrong: $($INNER show-options -gqv @log)"

# Resizing the client wider brings vp_r into view, and shrinking hides it again.
$INNER set-option -g @log '' || fail "reset @log failed"
$OUTER resize-window -t vpout:0 -x 80 -y 24 || fail "outer grow failed"
wait_for_output 80 $INNER display-message -pt "$vp_l" '#{client_width}' ||
	fail "inner client did not grow to 80"
assert_visible "$vp_l" 1
assert_visible "$vp_r" 1
wait_for_output "|V:$vp_r" $INNER show-options -gqv @log ||
	fail "client grow hooks wrong: $($INNER show-options -gqv @log)"

$INNER set-option -g @log '' || fail "reset @log failed"
$OUTER resize-window -t vpout:0 -x 40 -y 24 || fail "outer shrink failed"
wait_for_output 40 $INNER display-message -pt "$vp_l" '#{client_width}' ||
	fail "inner client did not shrink to 40"
assert_visible "$vp_l" 1
assert_visible "$vp_r" 0
wait_for_output "|I:$vp_r" $INNER show-options -gqv @log ||
	fail "client shrink hooks wrong: $($INNER show-options -gqv @log)"

$INNER detach-client -t "$cvp" || fail "detach vp client failed"
wait_for_clients 0 $INNER || fail "vp client did not detach"

# Shrinking an attached client on an auto-resized 2-pane window must not cause
# a spurious invisible/visible flicker while the window resize settles.
r_l=$($INNER new-session -d -s rsz -x 80 -y 24 -PF '#{pane_id}' \
	'exec sleep 100') || fail "new-session rsz failed"
r_r=$($INNER split-window -h -t "$r_l" -PF '#{pane_id}' 'exec sleep 100') ||
	fail "split-window rsz failed"
$INNER select-pane -t "$r_l" || fail "select-pane r_l failed"

$OUTER new-session -d -s rszout -x 80 -y 24 "$(attach_cmd rsz)" ||
	fail "outer rszout session failed"
$OUTER set-option -g status off || fail "outer set status off failed"
$OUTER set-window-option -t rszout:0 window-size manual ||
	fail "outer rszout window-size manual failed"
wait_for_clients 1 $INNER || fail "rsz client did not attach"
wait_for_output 1 $INNER display-message -pt "$r_r" '#{pane_visible}' ||
	fail "r_r did not become visible"

$INNER set-option -g @log '' || fail "reset @log failed"
$OUTER resize-window -t rszout:0 -x 40 -y 24 || fail "outer rsz shrink failed"
wait_for_output 40 $INNER display-message -pt "$r_l" '#{window_width}' ||
	fail "rsz window did not shrink to 40"
$INNER display-message -p '' >/dev/null || fail "sync display failed"
log=$($INNER show-options -gqv @log)
[ -z "$log" ] || fail "auto-resize caused spurious hook: '$log'"
assert_visible "$r_l" 1
assert_visible "$r_r" 1

crsz=$($INNER list-clients -F '#{client_name}' | head -n 1)
$INNER detach-client -t "$crsz" || fail "detach rsz client failed"
wait_for_clients 0 $INNER || fail "rsz client did not detach"

# Attaching a smaller client that resizes a window so a floating pane covers the
# base pane must not fire a false visible/invisible transition on the base pane.
m_base=$($INNER new-session -d -s cov -x 80 -y 24 -PF '#{pane_id}' \
	'printf "\033[1;61H"; exec sleep 100') ||
	fail "new-session cov failed"
wait_for_output 60 $INNER display-message -pt "$m_base" '#{cursor_x}' ||
	fail "cursor did not move to column 60"
m_flt=$($INNER new-pane -d -PF '#{pane_id}' -B none -x 40 -y 24 -X 0 -Y 0 \
	-t "$m_base" 'exec sleep 100') || fail "floating pane cov failed"

$INNER set-option -g @log '' || fail "reset @log failed"
$OUTER new-session -d -s covout -x 40 -y 24 "$(attach_cmd cov)" ||
	fail "outer covout session failed"
$OUTER set-option -g status off || fail "outer set status off failed"
wait_for_clients 1 $INNER || fail "cov client did not attach"
wait_for_output 40 $INNER display-message -pt "$m_base" '#{window_width}' ||
	fail "cov window did not resize to 40"
wait_for_output "|V:$m_flt" $INNER show-options -gqv @log ||
	fail "cov attach hooks wrong: $($INNER show-options -gqv @log)"
assert_visible "$m_base" 0
assert_visible "$m_flt" 1

ccov=$($INNER list-clients -F '#{client_name}' | head -n 1)
$INNER detach-client -t "$ccov" || fail "detach cov client failed"
wait_for_clients 0 $INNER || fail "cov client did not detach"

# A pane-visible hook that switches windows must settle chained visibility
# hooks immediately without waiting for another event.
ch0=$($INNER new-session -d -s chain -x 80 -y 24 -PF '#{pane_id}' \
	'exec sleep 100') || fail "new-session chain failed"
ch1=$($INNER new-window -d -t chain -PF '#{pane_id}' 'exec sleep 100') ||
	fail "new-window chain failed"
$INNER set-option -g @log '' || fail "reset @log failed"
hook_ch0='set-option -gF @log "#{@log}|V:#{hook_pane}"'
hook_ch0="$hook_ch0; select-window -t chain:1"
$INNER set-hook -p -t "$ch0" pane-visible "$hook_ch0" ||
	fail "set-hook ch0 failed"
hook_ch1='set-option -gF @log "#{@log}|V:#{hook_pane}"'
hook_ch1="$hook_ch1; run-shell -b 'touch $OUT/chained'"
$INNER set-hook -p -t "$ch1" pane-visible "$hook_ch1" ||
	fail "set-hook ch1 failed"

$OUTER new-session -d -s chainout -x 80 -y 24 "$(attach_cmd chain)" ||
	fail "outer chainout session failed"
$OUTER set-option -g status off || fail "outer set status off failed"
wait_until test -f "$OUT/chained" ||
	fail "chained hook did not fire: $($INNER show-options -gqv @log)"
assert_visible "$ch0" 0
assert_visible "$ch1" 1
log=$($INNER show-options -gqv @log)
[ "$log" = "|V:$ch0|I:$ch0|V:$ch1" ] ||
	fail "chained hook log wrong: '$log'"

cchain=$($INNER list-clients -F '#{client_name}' | head -n 1)
$INNER detach-client -t "$cchain" || fail "detach chain client failed"
wait_for_clients 0 $INNER || fail "chain client did not detach"

# wait-for -E pane-visible must wake promptly with status off and no hooks set.
$INNER set-hook -gu pane-visible || fail "unset pane-visible hook failed"
$INNER set-hook -gu pane-invisible || fail "unset pane-invisible hook failed"
$INNER new-session -d -s wf -x 80 -y 24 'exec sleep 100' ||
	fail "new-session wf failed"
$INNER wait-for -E pane-visible &
wf_pid=$!
wait_until sh -c "$INNER wait-for -l -E pane-visible | grep -q ." || {
	kill "$wf_pid" 2>/dev/null
	fail "wait-for -E pane-visible did not register"
}
$OUTER new-session -d -s wfout -x 80 -y 24 "$(attach_cmd wf)" || {
	kill "$wf_pid" 2>/dev/null
	fail "outer wfout session failed"
}
$OUTER set-option -g status off || {
	kill "$wf_pid" 2>/dev/null
	fail "outer set status off failed"
}
wait_for_exit "$wf_pid" || {
	kill "$wf_pid" 2>/dev/null
	fail "wait-for -E pane-visible did not wake"
}
wait "$wf_pid" || fail "wait-for -E pane-visible failed"

exit 0
