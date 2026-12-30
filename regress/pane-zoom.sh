#!/bin/sh

# Zoomed panes release tiled space and share the floating stacking order.

. ./regress-common.inc

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
trap '$TMUX kill-server 2>/dev/null' 0
trap 'exit 1' 1 2 15

fail()
{
	echo "$*" >&2
	exit 1
}

run()
{
	$TMUX "$@" || fail "failed: $*"
}

check()
{
	got=$(run display-message -p -t "$1" "$2") || exit 1
	[ "$got" = "$3" ] || fail "$1 $2: got '$got', expected '$3'"
}

geometry()
{
	run list-panes -F \
	    '#{pane_id}:#{pane_left},#{pane_top},#{pane_width},#{pane_height}'
}

reset()
{
	stop_server $TMUX || exit 1
	run new-session -d -x 80 -y 24 'sleep 100'
	run set -g default-command 'sleep 100'
	A=$(run display-message -p '#{pane_id}') || exit 1
	B=$(run split-window -hdPF '#{pane_id}' -l 20) || exit 1
	C=$(run split-window -hdPF '#{pane_id}' -t "$B" -l 8) || exit 1
}

# Floating and zooming both retain an unchanged, uneven tiled allocation.
reset
before=$(geometry)
run break-pane -W -s "$C"
check "$B" '#{pane_width}' 20
run join-pane -s "$C" -t "$C"
[ "$(geometry)" = "$before" ] || fail 'floating changed tiled allocation'
run resize-pane -Z -t "$C"
check "$C" '#{pane_floating_flag}:#{pane_zoomed_flag}' '1:1'
check "$B" '#{pane_width}' 11
run resize-pane -Z -t "$C"
[ "$(geometry)" = "$before" ] || fail 'zooming changed tiled allocation'

# Ordinary floating panes do not change the tiled allocation being restored.
run resize-pane -Z -t "$C"
X=$(run new-pane -dPF '#{pane_id}' '') || exit 1
run kill-pane -t "$X"
run resize-pane -Z -t "$C"
[ "$(geometry)" = "$before" ] || fail 'closing a float changed tiled allocation'

# Restoring a stack unwinds the saved, uneven allocations in reverse order.
run resize-pane -Z -t "$A"
run resize-pane -Z -t "$B"
run resize-pane -Z -t "$C"
run resize-pane -aZ
[ "$(geometry)" = "$before" ] ||
    fail 'stack of zoomed panes changed tiled allocation'

# A window with no tiled panes still follows the normal window-size policy.
run resize-pane -Z -t "$A"
run resize-pane -Z -t "$B"
run resize-pane -Z -t "$C"
run resize-window -x 60 -y 18
check "$C" '#{pane_width}:#{pane_height}:#{window_width}' '60:18:60'
run resize-pane -aZ
width=2
for p in "$A" "$B" "$C"; do
	check "$p" '#{pane_floating_flag}:#{pane_height}' '0:18'
	part=$(run display-message -p -t "$p" '#{pane_width}')
	[ "$part" -ge 1 ] || fail 'restored pane below its minimum width'
	width=$((width + part))
done
[ "$width" -eq 60 ] || fail 'restored panes do not fill the resized window'
run resize-window -x 80 -y 24

# After a resize, restoring a tiled pane splits only its neighbour.
run resize-pane -Z -t "$C"
run resize-pane -x 40 -t "$B"
width=$(run display-message -p -t "$A" '#{pane_unzoomed_width}')
run resize-pane -Z -t "$C"
check "$A" '#{pane_width}' "$width"

# A float can sit between zoomed panes, then be raised above both.
run resize-pane -Z -t "$A"
X=$(run new-pane -PF '#{pane_id}' -x 20 -y 8 '') || exit 1
run resize-pane -Z -t "$B"
run select-pane -t "$X"
check "$X" '#{pane_z}:#{pane_active}' '0:1'
check "$B" '#{pane_z}:#{pane_zoomed_flag}' '1:1'
check "$A" '#{pane_zoomed_flag}' 1
run select-pane -t "$B"
check "$X" '#{pane_z}' 0
check "$B" '#{pane_active}' 1

# Marking a pane never changes focus or stacking, even behind a zoomed pane.
run select-pane -m -t "$A"
check "$A" '#{pane_marked}:#{pane_zoomed_flag}' '1:1'
check "$B" '#{pane_active}' 1
check "$X" '#{pane_z}' 0
run select-pane -M -t "$A"
run select-pane -m -t "$X"
check "$B" '#{pane_active}' 1
run select-pane -M -t "$X"
run select-pane -m -t "$C"
check "$C" '#{pane_marked}' 1
check "$B" '#{pane_active}' 1

# A zoomed pane cannot be moved or resized; splitting first restores it.
$TMUX move-pane -X 10 -t "$B" 2>/dev/null && fail 'moved zoomed pane'
$TMUX resize-pane -x 20 -t "$B" 2>/dev/null && fail 'resized zoomed pane'
check "$B" '#{pane_width}:#{pane_height}' '80:24'

# Named stacking operations and numeric z-indices preserve zoom.
for position in front back forward backward forward-loop backward-loop; do
	run move-pane -t "$B" -P "$position"
	check "$B" '#{pane_zoomed_flag}:#{pane_width}:#{pane_height}' '1:80:24'
done
run move-pane -t "$B" -z 0
check "$B" '#{pane_zoomed_flag}:#{pane_width}:#{pane_height}' '1:80:24'

# A geometry position remains forbidden when an ignored -z is also supplied.
for position in centre center bottom-right; do
	$TMUX move-pane -t "$B" -P "$position" 2>/dev/null &&
	    fail 'repositioned zoomed pane'
	$TMUX move-pane -t "$B" -P "$position" -z 0 2>/dev/null &&
	    fail '-z allowed repositioning a zoomed pane'
	check "$B" '#{pane_zoomed_flag}:#{pane_width}:#{pane_height}' '1:80:24'
done
run split-window -d -t "$B"
check "$B" '#{pane_floating_flag}:#{pane_zoomed_flag}' '0:0'

# Nested groups can leave the tiled layout and return without losing panes.
reset
run kill-pane -t "$C"
C=$(run split-window -vdPF '#{pane_id}' -t "$A" -l 8) || exit 1
before=$(geometry)
run resize-pane -Z -t "$A"
run resize-pane -Z -t "$C"
check "$B" '#{pane_width}:#{pane_height}' '20:24'
run resize-pane -Z -t "$C"
run resize-pane -Z -t "$A"
[ "$(geometry)" = "$before" ] || fail 'nested allocation was not restored'

# Loading a zoomed layout retains its tiled origin and floating rectangle.
reset
run resize-pane -Z -t "$A"
X=$(run new-pane -PF '#{pane_id}' -x 20 -y 8 '') || exit 1
normal=$(run display-message -p -t "$X" \
    '#{pane_left},#{pane_top},#{pane_width},#{pane_height}')
run resize-pane -Z -t "$X"
saved=$(run display-message -p '#{window_layout}')
run select-layout "$saved"
check "$X" '#{pane_zoomed_flag}:#{pane_floating_flag}' '1:1'
run resize-pane -Z -t "$X"
check "$X" '#{pane_left},#{pane_top},#{pane_width},#{pane_height}' "$normal"
run resize-pane -Z -t "$A"
check "$A" '#{pane_floating_flag}:#{pane_zoomed_flag}' '0:0'

# Restoring tiled panes below the physical minimum uses the viewport policy.
reset
run break-pane -Wd -s "$B"
run break-pane -Wd -s "$C"
run resize-window -x 1 -y 1
run join-pane -d -s "$B" -t "$B"
run join-pane -d -s "$C" -t "$C"
for p in "$A" "$B" "$C"; do
	check "$p" '#{pane_floating_flag}' 0
done
check "$A" '#{window_width}' 5

# With -Z the new pane is selected even when -d is supplied.
run resize-window -x 80 -y 24
X=$(run new-pane -dZPF '#{pane_id}' '') || exit 1
check "$X" '#{pane_zoomed_flag}:#{pane_active}' '1:1'

# Collapsed groups restore uneven widths after changes to their outer height.
stop_server $TMUX || exit 1
run new-session -d -x 80 -y 24 'sleep 100'
run set -g default-command 'sleep 100'
run split-window -vd -t %0
run split-window -vd -t %1
run split-window -vd -t %2
run split-window -hd -t %1
run split-window -hd -t %1
before=$(geometry)
restore=
for p in %0 %1 %2 %3 %4; do
	run break-pane -Wd -s "$p"
	restore="$p $restore"
done
for p in $restore; do
	run join-pane -d -s "$p" -t "$p"
done
[ "$(geometry)" = "$before" ] || fail 'collapsed group widths were not restored'

# Reload a stack with keyboard focus below an ordinary float.
reset
run resize-pane -Z -t "$A"
X=$(run new-pane -dPF '#{pane_id}') || exit 1
before=$(run display -p '#{window_layout}')
run select-layout "$before"
check "$A" '#{pane_active}' 1
check "$X" '#{pane_z}' 0

# Lowering the active zoomed pane exposes the next one.
run resize-pane -Z -t "$B"
run move-pane -t "$B" -P back
check "$B" '#{pane_active}' 0
check "$X" '#{pane_active}' 1
run swap-pane -Z -s "$A" -t "$A"
for direction in -U -D; do
	run resize-pane -Z -t "$X"
	run rotate-window -Z "$direction"
	check "$X" '#{pane_active}:#{pane_zoomed_flag}' '1:1'
	run resize-pane -Z -t "$X"
done

# Follow the same neighbours before and after zooming the lower left pane.
stop_server $TMUX || exit 1
run new-session -d -x 80 -y 24
run splitw -dh -l 23 -t %0
run splitw -dv -l 7 -t %0
run splitw -dv -l 8 -t %1
run selectp -R -t %2
check %3 '#{pane_active}' 1
run resizep -Z -t %2
run selectp -ZR
check %3 '#{pane_active}:#{pane_zoomed_flag}' '1:1'
run selectp -ZL
check %2 '#{pane_active}:#{pane_zoomed_flag}' '1:1'

# A covered tiled pane also navigates by its underlying neighbours.
reset
run select-pane -L -t "$C"
check "$B" '#{pane_active}' 1
run resize-pane -Z -t "$A"
run select-pane -ZL -t "$C"
check "$B" '#{pane_active}:#{pane_zoomed_flag}' '1:1'
check "$A" '#{pane_zoomed_flag}' 0

# Reordering zoomed panes must preserve the underlying tiled allocation.
reset
before=$(geometry)
legacy=$($TMUX -C display -p '#{window_layout}' | sed '/^%/d')
for p in "$A" "$B" "$C"; do
	run resize-pane -Z -t "$p"
done
run move-pane -t "$C" -P back
[ "$($TMUX -C display -p '#{window_layout}' | sed '/^%/d')" = "$legacy" ] ||
    fail 'reordering zoomed panes changed the legacy tiled layout'
saved=$(run display -p '#{window_layout}')
run select-layout "$saved"
[ "$(run display -p '#{window_layout}')" = "$saved" ] ||
    fail 'layout reload changed reordered zoomed panes'
run resize-pane -aZ
[ "$(geometry)" = "$before" ] ||
    fail 'reordering zoomed panes changed the restored allocation'

# Individual unzooms restore the same allocation in any order.
for order in ABC ACB BAC BCA CAB CBA; do
	for p in "$A" "$B" "$C"; do
		run resize-pane -Z -t "$p"
	done
	for name in $(printf '%s' "$order" | sed 's/./& /g'); do
		case $name in
		A) p=$A ;;
		B) p=$B ;;
		C) p=$C ;;
		esac
		run resize-pane -Z -t "$p"
	done
	[ "$(geometry)" = "$before" ] ||
	    fail "unzoom order $order changed the restored allocation"
done

# An imported removal order must leave room for another zoomed tiled pane.
run resize-pane -Z -t "$A"
saved=$(run display -p '#{window_layout}' |
    sed 's/"o":[0-9][0-9]*/"o":4294967292/') || exit 1
invalid=$(printf '%s' "$saved" | sed 's/"o":4294967292/"o":4294967296/')
if $TMUX select-layout "$invalid" 2>/dev/null; then
	fail 'accepted tiled zoom order above UINT_MAX'
fi
run select-layout "$saved"
for p in "$B" "$C" "$B" "$B" "$C" "$C"; do
	run resize-pane -Z -t "$p"
done
saved=$(run display -p '#{window_layout}') || exit 1
case "$saved" in
*'"o":3,'*) ;;
*) fail 'tiled zoom order did not restart at the limit' ;;
esac
run select-layout "$saved"
run resize-pane -aZ
[ "$(geometry)" = "$before" ] || fail 'large order changed tiled allocation'

# Applying a legacy layout must only report its final pane sizes.
run resize-pane -x 40 -t "$A"
run resize-pane -Z -t "$A"
run set-hook -g pane-resized 'set -ag @resize-events x'
run select-layout "$legacy"
check "$A" '#{@resize-events}' xx
run set-hook -gu pane-resized
[ "$(geometry)" = "$before" ] || fail 'legacy layout changed tiled allocation'

# Applying a preset layout also reports only the final pane sizes.
run resize-pane -Z -t "$A"
run set -gu @resize-events
run set-hook -g pane-resized 'set -ag @resize-events x'
run select-layout even-horizontal
check "$A" '#{@resize-events}' xxx
run set-hook -gu pane-resized

# Selecting a zoomed pane with -Z raises it without clearing other zooms.
for p in "$A" "$B" "$C"; do
	run resize-pane -Z -t "$p"
done
run select-pane -Z -t "$A"
check "$A" '#{pane_active}:#{pane_z}' '1:0'
for p in "$A" "$B" "$C"; do
	check "$p" '#{pane_zoomed_flag}' 1
done
run resize-pane -aZ

# A new zoomed pane behind an always-on-top zoomed pane cannot take focus.
X=$(run new-pane -AdPF '#{pane_id}') || exit 1
run resize-pane -Z -t "$X"
run resize-pane -Z -t "$A"
check "$X" '#{pane_active}:#{pane_z}' '1:0'
check "$A" '#{pane_active}:#{pane_zoomed_flag}' '0:1'
run select-pane -Z -t "$A"
check "$X" '#{pane_active}:#{pane_zoomed_flag}' '1:1'

# new-pane -Z zooms the new pane even when it cannot take focus.
Y=$(run new-pane -ZPF '#{pane_id}' '') || exit 1
check "$Y" '#{pane_active}:#{pane_zoomed_flag}' '0:1'
check "$X" '#{pane_active}:#{pane_zoomed_flag}' '1:1'

# Failed geometry must leave both windows, focus and zoom hooks unchanged.
reset
D=$(run new-window -dPF '#{pane_id}' 'sleep 100')
run resize-pane -Z -t "$D"
run resize-pane -Z -t "$A"
run resize-pane -Z -t "$B"
before=$(run display -p -t "$A" '#{window_layout}')
source=$(run display -p -t "$D" '#{window_layout}')
run set-hook -g window-unzoomed 'set -g @unzoomed yes'
for command in split join break; do
	case $command in
	split) set -- split-window -t "$A" -l bad ;;
	join) set -- join-pane -s "$D" -t "$A" -l bad ;;
	break) set -- break-pane -s "$A" -t :1 ;;
	esac
	if $TMUX "$@" 2>/dev/null; then
		fail "invalid $command succeeded"
	fi
	[ "$(run display -p -t "$A" '#{window_layout}')" = "$before" ] ||
	    fail "failed $command changed the destination"
	[ "$(run display -p -t "$D" '#{window_layout}')" = "$source" ] ||
	    fail "failed $command changed the source"
	check "$A" '#{@unzoomed}' ''
done

# A successful split only unzooms its target and uses the underlying size.
run split-window -dh -t "$A" -l 50%
check "$A" '#{pane_zoomed_flag}' 0
check "$B" '#{pane_zoomed_flag}' 1
check "$D" '#{pane_zoomed_flag}' 1

# A successful detached join preserves zooms unrelated to the move.
run resize-pane -Z -t "$A"
run join-pane -dh -t "$A" -s "$D"
check "$A" '#{pane_zoomed_flag}' 0
check "$B" '#{pane_zoomed_flag}' 1
check "$D" '#{pane_zoomed_flag}:#{pane_floating_flag}' '0:0'

# A valid split can also fail when the restored tiled pane is too narrow.
stop_server $TMUX || exit 1
run new-session -d -x 5 -y 10 'sleep 100'
run split-window -dh -t %0 'sleep 100'
run resize-pane -Z -t %0
before=$(run display -p '#{window_layout}')
if $TMUX split-window -dh -t %0 2>/dev/null; then
	fail 'split of a narrow zoomed tiled pane succeeded'
fi
[ "$(run display -p '#{window_layout}')" = "$before" ] ||
    fail 'split with no space changed the zoomed layout'

exit 0
