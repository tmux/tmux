#!/bin/sh

. ./input-common.inc

# New cells after a short run must retain the default cleared state.
start_pane short 120 3 'ABCDEFGH'
check_capture short 'ABCDEFGH'
check_cursor short '8,0'
check_raw_matches short \
	'C 0,7 data=\(1,1,H\)' \
	'C 0,8 data=\(1,1, \) flags=CLEARED\[[0-9a-f]+\].*bg=default\[8\]' \
	'C 0,29 data=\(1,1, \) flags=CLEARED\[[0-9a-f]+\].*bg=default\[8\]'

# A run starting past the allocated cells must clear the gap and the tail.
start_pane gap 120 3 '\033[41m\033[70GXYZ'
check_cursor gap '72,0'
check_raw_matches gap \
	'C 0,0 data=\(1,1, \) flags=CLEARED\[[0-9a-f]+\].*bg=default\[8\]' \
	'C 0,68 data=\(1,1, \) flags=CLEARED\[[0-9a-f]+\].*bg=default\[8\]' \
	'C 0,69 data=\(1,1,X\).*bg=red\[1\]' \
	'C 0,72 data=\(1,1, \) flags=CLEARED\[[0-9a-f]+\].*bg=default\[8\]' \
	'C 0,119 data=\(1,1, \) flags=CLEARED\[[0-9a-f]+\].*bg=default\[8\]'

# Growing again must retain earlier text and clear newly allocated gaps.
start_pane grow 120 3 'abc\033[49G0123456789\033[100GZZ'
check_cursor grow '101,0'
check_raw_matches grow \
	'C 0,0 data=\(1,1,a\)' \
	'C 0,47 data=\(1,1, \) flags=CLEARED\[[0-9a-f]+\]' \
	'C 0,48 data=\(1,1,0\)' \
	'C 0,57 data=\(1,1,9\)' \
	'C 0,58 data=\(1,1, \) flags=CLEARED\[[0-9a-f]+\]' \
	'C 0,98 data=\(1,1, \) flags=CLEARED\[[0-9a-f]+\]' \
	'C 0,99 data=\(1,1,Z\)' \
	'C 0,100 data=\(1,1,Z\)' \
	'C 0,101 data=\(1,1, \) flags=CLEARED\[[0-9a-f]+\]'

# A run spanning old and new cells must preserve the earlier style.
start_pane overlap 120 3 '\033[44mabcdefghij\033[42m\033[20G0123456789012345678901234567890123456789'
check_cursor overlap '59,0'
check_raw_matches overlap \
	'C 0,0 data=\(1,1,a\).*bg=blue\[4\]' \
	'C 0,10 data=\(1,1, \) flags=CLEARED\[[0-9a-f]+\].*bg=default\[8\]' \
	'C 0,18 data=\(1,1, \) flags=CLEARED\[[0-9a-f]+\].*bg=default\[8\]' \
	'C 0,19 data=\(1,1,0\).*bg=green\[2\]' \
	'C 0,58 data=\(1,1,9\).*bg=green\[2\]' \
	'C 0,59 data=\(1,1, \) flags=CLEARED\[[0-9a-f]+\].*bg=default\[8\]'

exit $exit_status
