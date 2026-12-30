#!/bin/sh

# Check that message-format in status messages and command prompts receives
# the drawing client, so client variables expand and #() reuses the client's
# job tree and redraws on completion.

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
export PATH TERM LC_ALL

. ./regress-common.inc

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)

OUT=$(test_tmpdir)
TMUX_TMPDIR="$OUT"
export TMUX_TMPDIR
TMUX="$TEST_TMUX -LtestA$$ -f/dev/null"
TMUX2="$TEST_TMUX -LtestB$$ -f/dev/null"

cleanup()
{
	stop_server $TMUX2
	stop_server $TMUX
	rm -rf "$OUT"
}
trap cleanup 0 1 15

fail()
{
	echo "$*" >&2
	exit 1
}

cat >"$OUT/job.sh" <<EOF
#!/bin/sh
n=\$((\$(cat "$OUT/runs" 2>/dev/null || echo 0) + 1))
printf '%s\n' "\$n" >"$OUT/runs"
printf 'JOB:%s\n' "\$n"
exec sleep 60
EOF
chmod +x "$OUT/job.sh"

$TMUX new-session -d -s inner -x 80 -y 8 'exec sleep 100' || exit 1
$TMUX set -g status-interval 1 || exit 1
$TMUX set -g status-format[0] "STAT:#($OUT/job.sh)" || exit 1

$TMUX2 new-session -d -s outer -x 80 -y 8 'sleep 100' || exit 1
$TMUX2 set -g status off || exit 1
$TMUX2 respawn-pane -k -t outer:0.0 "$TMUX attach -t inner" || exit 1
wait_for_clients 1 $TMUX || fail "client did not attach"
CLIENT=$($TMUX list-clients -F '#{client_name}') || exit 1

wait_for_text 'STAT:JOB:1' $TMUX2 capture-pane -pt outer:0.0 -S7 -E7 ||
    fail "status line did not run job"
[ "$(cat "$OUT/runs")" = "1" ] ||
    fail "expected 1 run, got $(cat "$OUT/runs")"

# Status message reuses the client's cached job output.
$TMUX set -g message-format "MSG:#($OUT/job.sh):#{message}" || exit 1
$TMUX display-message -t "$CLIENT" -d 5000 "HELLO" || exit 1
wait_for_text 'MSG:JOB:1:HELLO' $TMUX2 capture-pane -pt outer:0.0 -S7 -E7 ||
    fail "message did not reuse client job"
[ "$(cat "$OUT/runs")" = "1" ] ||
    fail "message ran duplicate job: $(cat "$OUT/runs")"

# A #() job only in message-format redraws the message on completion.
$TMUX set -g message-format "NEW:#(printf DONE):#{message}" || exit 1
$TMUX display-message -t "$CLIENT" -d 5000 "WAIT" || exit 1
wait_for_text 'NEW:DONE:WAIT' $TMUX2 capture-pane -pt outer:0.0 -S7 -E7 ||
    fail "message did not redraw after #() completed"

# Command prompt expands client variables and reuses the client's job.
$TMUX set -g message-format \
    "PRM:#{client_name}:#{client_width}:#($OUT/job.sh):#{message}" || exit 1
$TMUX command-prompt -b -t "$CLIENT" -p 'GO>,NEXT>' \
    -I "#{client_width}/#($OUT/job.sh),#{client_name}/#($OUT/job.sh)" \
    'display-message %%' || exit 1
wait_for_text "PRM:$CLIENT:80:JOB:1:GO> 80/JOB:1" \
    $TMUX2 capture-pane -pt outer:0.0 -S7 -E7 ||
    fail "prompt did not expand client format or reuse job"
[ "$(cat "$OUT/runs")" = "1" ] ||
    fail "prompt ran duplicate job: $(cat "$OUT/runs")"
$TMUX2 send-keys -t outer:0.0 Enter || exit 1
wait_for_text "NEXT> $CLIENT/JOB:1" $TMUX2 capture-pane -pt outer:0.0 -S7 -E7 ||
    fail "second prompt input did not use the client's format tree"
$TMUX2 send-keys -t outer:0.0 Escape || exit 1
wait_for_text 'STAT:JOB:1' $TMUX2 capture-pane -pt outer:0.0 -S7 -E7 ||
    fail "prompt did not close"

# A #() job only in message-format redraws the prompt on completion.
$TMUX set -g message-format "PNEW:#(printf PDONE):#{message}" || exit 1
$TMUX command-prompt -b -t "$CLIENT" -p "P>" 'display-message %%' || exit 1
wait_for_text 'PNEW:PDONE:P>' $TMUX2 capture-pane -pt outer:0.0 -S7 -E7 ||
    fail "prompt did not redraw after #() completed"
$TMUX2 send-keys -t outer:0.0 Escape || exit 1
wait_for_text 'STAT:JOB:1' $TMUX2 capture-pane -pt outer:0.0 -S7 -E7 ||
    fail "second prompt did not close"

# A pane prompt is shared, so its label and initial input have no client.
$TMUX set -g message-format 'PANE[#{client_width}]:#{message}' || exit 1
$TMUX command-prompt -b -P -t "$CLIENT" -p 'GO>' -I 'W[#{client_width}]' \
    'display-message %%' || exit 1
wait_for_text 'PANE[]:GO> W[]' $TMUX2 capture-pane -pt outer:0.0 ||
    fail "pane prompt used a client width"

exit 0
