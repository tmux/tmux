#!/bin/sh

# Swap tiled and floating panes within a window and across windows.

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

# check <pane> <expected floating:zoomed:window>
check()
{
	got=$(run display-message -p -t "$1" \
	    '#{pane_floating_flag}:#{pane_zoomed_flag}:#{window_index}') ||
	    exit 1
	[ "$got" = "$2" ] || fail "$3: $1 got '$got', expected '$2'"
}

# checkwin <window> <expected window_zoomed_flag:window_panes> <label>
checkwin()
{
	got=$(run display-message -p -t "$1" \
	    '#{window_zoomed_flag}:#{window_panes}') || exit 1
	[ "$got" = "$2" ] || fail "$3: window $1 got '$got', expected '$2'"
}

# checkgeom <pane> <expected WxH+X+Y> <label>
checkgeom()
{
	got=$(run display-message -p -t "$1" \
	    '#{pane_width}x#{pane_height}+#{pane_left}+#{pane_top}') || exit 1
	[ "$got" = "$2" ] || fail "$3: $1 geometry got '$got', expected '$2'"
}

# checkactive <window> <expected pane> <label>
checkactive()
{
	got=$(run display-message -p -t "$1" '#{pane_id}') || exit 1
	[ "$got" = "$2" ] ||
	    fail "$3: window $1 active got '$got', expected '$2'"
}

# The layout has to survive being read back, which catches a cell that no
# longer matches its pane.
checklayout()
{
	l=$(run display-message -p -t "$1" '#{window_layout}') || exit 1
	run select-layout -t "$1" "$l"
	got=$(run display-message -p -t "$1" '#{window_layout}') || exit 1
	[ "$got" = "$l" ] || fail "$2: layout of $1 changed on reload"
}

run new-session -d -x 80 -y 24
a=$(run display-message -p '#{pane_id}') || exit 1
b=$(run split-window -dPF '#{pane_id}') || exit 1
f=$(run new-pane -dPF '#{pane_id}' -x 20 -y 8 -X 8 -Y 3) || exit 1
run new-window -d
c=$(run display-message -p -t :1 '#{pane_id}') || exit 1
d=$(run split-window -dPF '#{pane_id}' -t :1) || exit 1

# a is the top tiled pane, b the bottom one, f is a float and c and d are the
# tiled panes in window 1.
check $a 0:0:0 start
check $f 1:0:0 start
check $c 0:0:1 start
checkgeom $a 80x12+0+0 start
checkgeom $b 80x11+0+13 start
checkgeom $f 18x6+9+4 start

# Two tiled panes in the same window trade places.
run swap-pane -d -s $a -t $b
checkgeom $a 80x11+0+13 'tiled swap'
checkgeom $b 80x12+0+0 'tiled swap'
check $a 0:0:0 'tiled swap'
check $b 0:0:0 'tiled swap'
checklayout :0 'tiled swap'
checkactive :0 $a 'tiled swap keeps active pane'
run swap-pane -d -s $a -t $b
checkgeom $a 80x12+0+0 'tiled swap back'

# A tiled pane and a float exchange state as well as place.
run swap-pane -d -s $b -t $f
check $b 1:0:0 'tiled-float swap'
check $f 0:0:0 'tiled-float swap'
checkgeom $b 18x6+9+4 'tiled-float swap'
checkgeom $f 80x11+0+13 'tiled-float swap'
checklayout :0 'tiled-float swap'
run swap-pane -d -s $b -t $f
check $b 0:0:0 'tiled-float swap back'
check $f 1:0:0 'tiled-float swap back'
checkgeom $f 18x6+9+4 'tiled-float swap back'

# The same across windows.
run swap-pane -d -s $f -t $d
check $f 0:0:1 'float to other window'
check $d 1:0:0 'float to other window'
checkgeom $f 80x11+0+13 'float to other window'
checkgeom $d 18x6+9+4 'float to other window'
checkwin :0 0:3 'float to other window'
checkwin :1 0:2 'float to other window'
checklayout :0 'float to other window'
checklayout :1 'float to other window'
run swap-pane -d -s $f -t $d
check $f 1:0:0 'float to other window back'
check $d 0:0:1 'float to other window back'

# Without -d the destination becomes active, within and across windows.
run select-pane -t $a
run swap-pane -s $a -t $b
checkactive :0 $b 'swap active'
run swap-pane -s $a -t $b
run select-pane -t $c
run swap-pane -s $a -t $c
checkactive :0 $c 'swap active across windows'
checkactive :1 $a 'swap active across windows'
run swap-pane -s $a -t $c
run select-window -t :0

# -D and -U wrap around the tiled panes, skipping floats.
run select-pane -t $a
run swap-pane -D -d
checkgeom $a 80x11+0+13 '-D'
checkgeom $b 80x12+0+0 '-D'
check $f 1:0:0 '-D'
run swap-pane -U -d
checkgeom $a 80x12+0+0 '-U'
checkgeom $b 80x11+0+13 '-U'
$TMUX swap-pane -D -t $f 2>/dev/null && fail '-D on a float succeeded'
$TMUX swap-pane -U -t $f 2>/dev/null && fail '-U on a float succeeded'

# A modal pane cannot be swapped.
m=$(run new-pane -OPF '#{pane_id}' -t $a -x 10 -y 4 -X 2 -Y 2) || exit 1
$TMUX swap-pane -s $m -t $b 2>/dev/null && fail 'swapped a modal pane'
$TMUX swap-pane -s $b -t $m 2>/dev/null && fail 'swapped with a modal pane'

run kill-pane -t "$m"

exit 0
