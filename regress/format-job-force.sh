#!/bin/sh

# Forced status redraws do not kill a running #() job unless its expanded
# command changes, while still starting a new run when idle.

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

trap 'stop_servers; rm -rf "$OUT"' 0 1 15
cap() { $TMUX2 capture-pane -pt outer:0.0 -S7 -E7; }
done_count() {
	cap | sed -n "s/.*done:$1:\([0-9][0-9]*\).*/\1/p"
}
done_gt() {
	n=$(done_count "$1")
	[ -n "$n" ] && [ "$n" -gt "$2" ]
}

: >"$OUT/starts"
cat >"$OUT/job.sh" <<EOF
#!/bin/sh
printf '%s\n' "\$1" >>"$OUT/starts"
count=\$(wc -l <"$OUT/starts")
count=\$((count + 0))
printf '%s\n' "\$\$" >"$OUT/pid_\$1.tmp"
mv "$OUT/pid_\$1.tmp" "$OUT/pid_\$1"
while [ ! -f "$OUT/gate_\$1" ]; do sleep 0.05; done
printf 'done:%s:%s' "\$1" "\$count"
EOF
chmod +x "$OUT/job.sh"

$TMUX new -d -s inner -x 40 -y 8 'exec sleep 100' || exit 1
$TMUX set -g status-interval 0 \; set -g @seq S0 \; set -g @tag A \; \
    set -g status-format[0] "seq=#{@seq} #(exec $OUT/job.sh #{@tag})" || exit 1
$TMUX2 new -d -s outer -x 40 -y 8 'exec sleep 100' || exit 1
$TMUX2 set -g status off \; \
    respawn-pane -k -t outer:0.0 "$TMUX attach -t inner" || exit 1
wait_for_clients 1 $TMUX || exit 1

# Forced redraws do not kill or restart the running job.
wait_until test -f "$OUT/pid_A" || exit 1
pid_a=$(cat "$OUT/pid_A")
$TMUX set -g @seq S1 \; refresh-client -S || exit 1
wait_for_text 'seq=S1' cap || exit 1
$TMUX set -g @seq S2 \; refresh-client -S || exit 1
wait_for_text 'seq=S2' cap || exit 1
kill -0 "$pid_a" 2>/dev/null || exit 1
[ "$(wc -l <"$OUT/starts")" -eq 1 ] || exit 1

# Changing the expanded command kills the running job and starts the new one.
: >"$OUT/gate_A"
wait_for_exit "$pid_a" || exit 1
wait_for_text 'seq=S2 done:A:' cap || exit 1
$TMUX set -g @tag B \; refresh-client -S || exit 1
wait_until test -f "$OUT/pid_B" || exit 1
pid_b=$(cat "$OUT/pid_B")
: >"$OUT/gate_C"
$TMUX set -g @tag C \; refresh-client -S || exit 1
wait_for_exit "$pid_b" || exit 1
wait_until done_gt C 0 || exit 1

# Start a new command and force it to run again after it finishes. Retry if
# the clock ticked between the two runs, since an ordinary redraw can then
# start the job too.
for attempt in 1 2 3 4 5; do
	tag=idle$attempt
	: >"$OUT/gate_$tag"
	second=$(date +%s)
	$TMUX set -g @tag "$tag" \; refresh-client -S || exit 1
	wait_until done_gt "$tag" 0 || exit 1
	first=$(done_count "$tag")
	$TMUX refresh-client -S || exit 1
	wait_until done_gt "$tag" "$first" || exit 1
	[ "$(date +%s)" = "$second" ] && exit 0
done

echo "could not observe two runs in the same second" >&2
exit 1
