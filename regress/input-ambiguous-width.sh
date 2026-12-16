#!/bin/sh

. ./input-common.inc

# Alpha and middle dot have ambiguous width. The combining acute accent
# on e and the wide ideograph should keep their widths at both settings.
text='α·e\314\201界'
start_pane narrow 20 3 "$text"
check_cursor narrow '5,0'

$TMUX set -s ambiguous-width 2 || exit 1
start_pane wide 20 3 "$text"
check_cursor wide '7,0'

$TMUX set -s codepoint-widths 'U+03B1=1' || exit 1
start_pane override 20 3 "$text"
check_cursor override '6,0'

$TMUX set -su codepoint-widths || exit 1
$TMUX set -s ambiguous-width 1 || exit 1
start_pane narrow-again 20 3 "$text"
check_cursor narrow-again '5,0'

exit $exit_status
