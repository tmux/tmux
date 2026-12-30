#!/bin/sh

# Combinations of tiled, floating, zoomed and hidden panes.
#
# Every pane is tiled or floating, zoomed or not, and hidden or not, and these
# are independent. For each combination of those states for two panes (and for
# three), each pane command that changes or depends on them is run and the
# result is compared with what the command should do, using awk to work out the
# expectation from the state before. This covers:
# - select-pane, including -Z and next, last or directional pane selection;
# - resize-pane -Z (toggle a zoom), -h/-H (hide or show), -a -Z (unzoom all);
# - break-pane -W and join-pane to float and tile panes;
# - split-window, new-pane and kill-pane;
# - next-layout, select-layout, rotate-window and resize-window.
#
# The tiled panes are laid out in different shapes: split top to bottom or side
# by side, and for three panes stacked, in a row or nested.
#
# It also checks properties that must hold after every command: the active pane
# is not hidden if any pane is not, there is one active pane,
# window_zoomed_flag matches the visible zoomed panes and visible panes have
# a size. Status line clicks and the cursor are covered by other tests.

PATH=/bin:/usr/bin
TERM=screen

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
SOCK=testA$$
RUN=0

# Run a command on the server for this case.
tm()
{
	$TEST_TMUX -L"$SOCK$RUN" -f/dev/null "$@"
}

# Stop the server for this case.
cleanup()
{
	tm kill-server >/dev/null 2>&1
}
trap cleanup 0
trap 'exit 1' 1 2 15

FMT='#{pane_id} #{pane_floating_flag} #{pane_zoomed_flag} '
FMT=$FMT'#{pane_hidden_flag} #{pane_active} #{pane_width} '
FMT=$FMT'#{pane_height} #{window_zoomed_flag}'

# Lines starting with B and A contain the pane formats above before and
# after each command.
# op is the operation, tgt the target pane and rc the command exit status.
# mode is "setup" to check that the start state was made as wanted, with want
# holding floating, zoomed and hidden for each pane in order.
ORACLE='
function fail(msg)
{
	printf "%s %s (exit %s): %s\n", op, tgt, rc, msg
	bad = 1
	exit 1
}
function normalF(id,    p)
{
	p = substr(id, 2) + 0
	return int(origins / (2 ^ (3 * p))) % 2
}
function restoredF(skip,    i, id, want)
{
	for (i = 1; i <= nb; i++) {
		id = bid[i]
		if (id == skip || !(id in ina)) continue
		want = bZ[id] ? normalF(id) : bF[id]
		if (aF[id] != want)
			fail("pane " id " restored floating " aF[id] \
			    ", wanted " want)
	}
}
function sameF(skip,    i, id)
{
	for (i = 1; i <= nb; i++) {
		id = bid[i]
		if (id == skip || !(id in ina))
			continue
		if (aF[id] != bF[id])
			fail("pane " id " floating " bF[id] " became " aF[id])
	}
}
function sameZ(skip,    i, id)
{
	for (i = 1; i <= nb; i++) {
		id = bid[i]
		if (id == skip || !(id in ina))
			continue
		if (aZ[id] != bZ[id])
			fail("pane " id " zoomed " bZ[id] " became " aZ[id])
	}
}
function sameH(skip,    i, id)
{
	for (i = 1; i <= nb; i++) {
		id = bid[i]
		if (id == skip || !(id in ina))
			continue
		if (aH[id] != bH[id])
			fail("pane " id " hidden " bH[id] " became " aH[id])
	}
}
function noZoom(    i)
{
	for (i = 1; i <= na; i++) {
		if (aZ[aid[i]])
			fail("pane " aid[i] " is still zoomed")
	}
}
function selected(t,    i, id, restore, want)
{
	sameH(t)
	restore = covered(t)
	for (i = 1; i <= nb; i++) {
		id = bid[i]
		want = bZ[id] && (bH[id] || !restore)
		if (aZ[id] != want)
			fail("wrong zoom state for " id)
		if (aF[id] != (want ? 1 : normalF(id)))
			fail("wrong floating state for " id)
	}
}
function covered(t,    i, q)
{
	if (bF[t] || bZ[t])
		return 0
	for (i = 1; i <= nb; i++) {
		q = bid[i]
		if (q != t && bZ[q] && !bH[q])
			return 1
	}
	return 0
}
function newPane(    i, k, id)
{
	k = 0
	for (i = 1; i <= na; i++) {
		id = aid[i]
		if (!(id in inb)) {
			k++
			created = id
		}
	}
	if (k != 1)
		fail(k " new panes, expected 1")
	if (na != nb + 1)
		fail("pane count " nb " became " na)
}
$1 == "B" {
	nb++; id = $2; bid[nb] = id; inb[id] = 1
	bF[id] = $3; bZ[id] = $4; bH[id] = $5; bA[id] = $6
}
$1 == "A" {
	na++; id = $2; aid[na] = id; ina[id] = 1
	aF[id] = $3; aZ[id] = $4; aH[id] = $5; aA[id] = $6
	aW[id] = $7; aT[id] = $8; aWZ[id] = $9
}
END {
	if (mode == "setup") {
		split(want, w, " ")
		for (i = 1; i <= nb; i++) {
			id = bid[i]; p = substr(id, 2) + 0
			if (bF[id] != w[3 * p + 1] || bZ[id] != w[3 * p + 2] ||
			    bH[id] != w[3 * p + 3])
				fail("pane " id " is " bF[id] bZ[id] bH[id] \
				    ", wanted " \
				    w[3 * p + 1] w[3 * p + 2] w[3 * p + 3])
		}
		exit 0
	}

	# Properties of any state.
	if (na < 1)
		fail("no panes left")
	nact = 0; anyZ = 0; anyvis = 0
	for (i = 1; i <= na; i++) {
		id = aid[i]
		if (aA[id] == 1) { nact++; act = id }
		if (aZ[id] && !aH[id]) anyZ = 1
		if (!aH[id]) anyvis = 1
	}
	if (nact != 1)
		fail(nact " active panes")
	for (i = 1; i <= na; i++) {
		id = aid[i]
		if (aWZ[id] != anyZ)
			fail("window_zoomed_flag " aWZ[id] \
			    " with visible zoomed panes " anyZ)
		if (!aH[id] && (aW[id] < 1 || aT[id] < 1))
			fail("pane " id " is " aW[id] "x" aT[id])
	}
	if (op != "split" && op != "newpane" && anyvis && aH[act])
		fail("active pane " act " is hidden but others are not")

	# A command that failed changed nothing.
	if (rc != 0) {
		if (na != nb)
			fail("pane count " nb " became " na)
		sameF(""); sameZ(""); sameH("")
		exit 0
	}

	T = tgt
	if (op == "select") {
		if (aA[T] != 1) fail("not active")
		if (aH[T]) fail("still hidden")
		selected(T)
	} else if (op == "selectZ") {
		if (!aA[T] || aH[T]) fail("target not shown and active")
		for (i = 1; i <= nb; i++) {
			id = bid[i]
			if (aZ[id] && !bZ[id] && id != T)
				fail("another pane was zoomed")
			if (aF[id] != bF[id] &&
			    aF[id] != (aZ[id] ? 1 : normalF(id))) {
				fail("wrong floating state after " \
				    "transferring zoom")
			}
		}
	} else if (op == "zoom") {
		sameF(T)
		if (aF[T] != (bZ[T] ? normalF(T) : 1))
			fail("wrong floating state after zoom")
		if (bZ[T]) {
			if (aZ[T]) fail("not unzoomed")
			sameZ(T); sameH("")
		} else {
			if (!aZ[T]) fail("not zoomed")
			if (!bH[T] && !aA[T]) fail("zoomed pane is not active")
			sameZ(T); sameH("")
		}
	} else if (op == "hide") {
		sameF(""); sameZ(""); sameH(T)
		if (!aH[T]) fail("not hidden")
	} else if (op == "show") {
		if (aH[T]) fail("not shown")
		if (aA[T] != 1) fail("not active when shown")
		selected(T)
	} else if (op == "unzoomall") {
		restoredF(""); sameH(""); noZoom()
	} else if (op == "break") {
		if (!aF[T]) fail("not floated")
		sameF(T); sameZ(T); sameH("")
	} else if (op == "join") {
		if (aF[T] || aZ[T]) fail("not tiled")
		sameF(T); sameZ(T); sameH("")
	} else if (op == "kill") {
		if (T in ina) fail("not killed")
		if (na != nb - 1) fail("pane count " nb " became " na)
		sameF(T); sameH(T)
		sameZ(T)
	} else if (op == "split") {
		newPane()
		want = bZ[T] ? normalF(T) : bF[T]
		if (aF[created] != want || aF[T] != want)
			fail("wrong floating state after split")
		if (aZ[created] || aZ[T]) fail("split pane zoomed")
		if (aH[created] != bH[T] || aH[T] != bH[T])
			fail("wrong hidden state after detached split")
		sameF(T); sameZ(T); sameH(T)
	} else if (op == "newpane") {
		newPane()
		if (!aF[created]) fail("new pane is not floating")
		if (aZ[created] || aH[created])
			fail("new pane zoomed or hidden")
		sameF(""); sameZ(""); sameH("")
	} else if (op == "nextlayout" || op == "tiled" || op == "rotate") {
		restoredF(""); sameH(""); noZoom()
	} else {
		selected(act)
	}
	exit 0
}
'

# describe N STATE: print the start state in words.
describe()
{
	n=$1
	s=$2
	i=0
	out=
	while [ $i -lt "$n" ]; do
		bits=$(( (s >> (3 * i)) & 7 ))
		k=T
		[ $((bits & 1)) -ne 0 ] && k=F
		z=
		[ $((bits & 2)) -ne 0 ] && z=z
		h=
		[ $((bits & 4)) -ne 0 ] && h=h
		out="$out %$i=$k$z$h"
		i=$((i + 1))
	done
	echo "$out"
}

# run_one N STATE OP TARGET: set up the state, run the operation, check it.
run_one()
{
	n=$1
	s=$2
	op=$3
	tgt=$4
	RUN=$((RUN + 1))

	# The tiled panes are split in different ways: top to bottom or side by
	# side for two, and stacked, in a row or nested for three.
	set -- new-session -d -x 80 -y 24 cat
	if [ "$n" -eq 2 ]; then
		shape=$((RUN % 2))
	else
		shape=$((RUN % 3))
	fi
	case "$n$shape" in
	20) set -- "$@" ';' split-window -d '' ;;
	21) set -- "$@" ';' split-window -d -h '' ;;
	30) set -- "$@" ';' split-window -d '' ';' split-window -d '' ;;
	31) set -- "$@" ';' split-window -d -h '' ';' split-window -d -h '' ;;
	32) set -- "$@" ';' split-window -d -h -t %0 '' \
	    ';' split-window -d -v -t %1 '' ;;
	esac
	want=
	for stage in 1 2 4; do
		i=0
		while [ $i -lt "$n" ]; do
			bits=$(( (s >> (3 * i)) & 7 ))
			if [ $((bits & stage)) -ne 0 ]; then
				case $stage in
				1) set -- "$@" ';' break-pane -d -W -s "%$i" ;;
				2) set -- "$@" ';' resize-pane -Z -t "%$i" ;;
				4) set -- "$@" ';' resize-pane -h -t "%$i" ;;
				esac
			fi
			i=$((i + 1))
		done
	done
	i=0
	while [ $i -lt "$n" ]; do
		bits=$(( (s >> (3 * i)) & 7 ))
		want="$want $(((bits & 1) != 0 || (bits & 2) != 0))"
		want="$want $(((bits >> 1) & 1)) $(((bits >> 2) & 1))"
		i=$((i + 1))
	done
	set -- "$@" ';' list-panes -F "B $FMT"
	before=$(tm "$@" 2>&1)
	if ! msg=$(echo "$before" | awk -v mode=setup -v want="$want" \
	    -v op=setup -v tgt=- -v rc=0 "$ORACLE" 2>&1); then
		echo "setup of $(describe "$n" "$s") failed: $msg"
		echo "$before"
		cleanup
		exit 1
	fi

	p="-t $tgt"
	rc=0
	case $op in
	select) tm select-pane -t "$tgt" || rc=$? ;;
	selectZ) tm select-pane -Z -t "$tgt" || rc=$? ;;
	zoom) tm resize-pane -Z -t "$tgt" || rc=$? ;;
	hide) tm resize-pane -h -t "$tgt" || rc=$? ;;
	show) tm resize-pane -H -t "$tgt" || rc=$? ;;
	break) tm break-pane -d -W -s "$tgt" || rc=$? ;;
	join) tm join-pane -d -s "$tgt" -t "$tgt" || rc=$? ;;
	kill) tm kill-pane -t "$tgt" || rc=$? ;;
	split) tm split-window -d -t "$tgt" '' || rc=$? ;;
	newpane) tm new-pane -d -t "$tgt" -x 20 -y 6 '' || rc=$? ;;
	unzoomall) tm resize-pane -a -Z -t %0 || rc=$? ;;
	nextlayout) tm next-layout -t %0 || rc=$? ;;
	tiled) tm select-layout -t %0 tiled || rc=$? ;;
	rotate) tm rotate-window -t %0 || rc=$? ;;
	nextpane) tm select-pane -t :.+ || rc=$? ;;
	lastpane) tm last-pane -t %0 || rc=$? ;;
	left) tm select-pane -L || rc=$? ;;
	right) tm select-pane -R || rc=$? ;;
	up) tm select-pane -U || rc=$? ;;
	down) tm select-pane -D || rc=$? ;;
	resize) tm resize-window -t %0 -x 50 -y 14 || rc=$? ;;
	*) echo "unknown operation $op"; exit 1 ;;
	esac >/dev/null 2>&1

	after=$(tm list-panes -F "A $FMT" 2>&1)
	result=$( (echo "$before"; echo "$after") |
	    awk -v mode=check -v origins="$s" -v op="$op" \
	    -v tgt="$tgt" -v rc="$rc" "$ORACLE")
	if [ $? -ne 0 ] || [ -n "$result" ]; then
		echo "FAILED with $n panes, start $(describe "$n" "$s"):"
		echo "  $result"
		echo "before:"; echo "$before" | sed 's/^/  /'
		echo "after:"; echo "$after" | sed 's/^/  /'
		cleanup
		exit 1
	fi
	cleanup
}

PER_PANE="select selectZ zoom hide show break join kill split newpane"
GLOBAL="unzoomall nextlayout tiled"
GLOBAL="$GLOBAL rotate nextpane lastpane left right up down resize"

# Two panes: every state, every operation.
s=0
while [ $s -lt 64 ]; do
	for op in $GLOBAL; do
		run_one 2 $s "$op" %0
	done
	for op in $PER_PANE; do
		run_one 2 $s "$op" %0
		run_one 2 $s "$op" %1
	done
	s=$((s + 1))
done

# Three panes: every state, and two operations on each, rotating so that every
# operation and target is used with many different states.
ALL="$GLOBAL"
for op in $PER_PANE; do
	ALL="$ALL $op:0 $op:1 $op:2"
done
set -- $ALL
M=$#
s=0
while [ $s -lt 512 ]; do
	for k in $(( (s * 7 + s / M) % M )) $(( (s * 5 + 11) % M )); do
		set -- $ALL
		shift $k
		item=$1
		case $item in
		*:*) run_one 3 $s "${item%:*}" "%${item#*:}" ;;
		*) run_one 3 $s "$item" %0 ;;
		esac
	done
	s=$((s + 1))
done

exit 0
