#!/bin/sh

. ./input-common.inc

# Discard more populated lines than the cache can retain.
awk 'BEGIN {
	for (i = 0; i < 600; i++) {
		if (i != 0)
			printf "\r\n"
		printf "\033[38;2;1;2;3mseed-%d\t\343\201\202\033[75GX", i
	}
}' >"$TMP"
start_cmd seed 80 600 \
	"cat '$TMP'; printf '\\033]2;input-ready\\007'; $INPUT_HOLD"
wait_for_output input-ready $TMUX display-message -p -t seed: \
	'#{pane_title}' || exit 1

# Reuse wider buffers without retaining text, padding, tabs or colours.
start_pane narrow 20 3 '\033[13GXY'
check_capture narrow '            XY'
check_cursor narrow '14,0'
check_raw_matches narrow \
	'C 0,0 data=\(1,1, \) flags=CLEARED\[[0-9a-f]+\].*bg=default\[8\]' \
	'C 0,11 data=\(1,1, \) flags=CLEARED\[[0-9a-f]+\].*bg=default\[8\]' \
	'C 0,12 data=\(1,1,X\).*fg=default\[8\].*bg=default\[8\]' \
	'C 0,14 data=\(1,1, \) flags=CLEARED\[[0-9a-f]+\].*bg=default\[8\]'

# Initialize reused cells with the new background, including extended cells.
start_pane background 80 3 '\033[48;2;4;5;6m\033[2J\033[2;3HX'
check_capture background '
  X'
check_raw_matches background \
	'C 0,0 data=\(1,1, \).*bg=#040506\[' \
	'C 1,2 data=\(1,1,X\).*bg=#040506\[' \
	'C 2,79 data=\(1,1, \).*bg=#040506\['

# Grow a reused smaller buffer and retain the earlier cells.
start_pane grow 120 3 'small\033[110Gend'
check_cursor grow '112,0'
check_raw_matches grow \
	'C 0,0 data=\(1,1,s\)' \
	'C 0,108 data=\(1,1, \) flags=CLEARED\[[0-9a-f]+\].*bg=default\[8\]' \
	'C 0,109 data=\(1,1,e\)' \
	'C 0,112 data=\(1,1, \) flags=CLEARED\[[0-9a-f]+\].*bg=default\[8\]'

exit $exit_status
