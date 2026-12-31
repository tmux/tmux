#!/bin/sh

# A string (DCS, OSC, APC) which is still arriving must not be ended by the
# timeout, but one which has stalled or is too long must be.

. ./input-common.inc

# Seven seconds to arrive, but never more than one without new data.
slow="printf '\\033_slow'; for i in 1 2 3 4 5 6 7; do sleep 1; printf x; done; "
slow="${slow}printf '\\033\\\\done'; $INPUT_HOLD"

# No terminator and no new data.
stalled="printf '\\033_lost'; sleep 6; printf 'done'; $INPUT_HOLD"

# No terminator and longer than input-buffer-size, with new data every second.
long="printf '\\033P'; head -c 1100000 /dev/zero|tr '\\0' x; "
long="${long}for i in 1 2 3 4 5 6 7 8; do sleep 1; printf y; done; "
long="${long}printf '\\r\\ndone'; $INPUT_HOLD"

$TMUX new-session -d -x 40 -y 5 -s slow "$slow" || exit 1
$TMUX new-session -d -x 40 -y 5 -s stalled "$stalled" || exit 1
$TMUX new-session -d -x 40 -y 5 -s long "$long" || exit 1
sleep 10

check_capture slow 'done'
printf 'slowxxxxxxx\n' >"$EXP"
$TMUX display-message -p -t slow: '#{pane_title}' >"$TMP"
cmp -s "$TMP" "$EXP" || fail 'slow title'

check_capture stalled 'done'

printf 'done\n' >"$EXP"
capture_grid long | tail -1 >"$TMP"
cmp -s "$TMP" "$EXP" || fail 'long'

exit $exit_status
