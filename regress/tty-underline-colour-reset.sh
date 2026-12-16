#!/bin/sh

. ./regress-common.inc

# After a palette underscore colour (sent with Setulc1), the next cell must get
# its own underscore colour on the terminal: the default after SGR 59, or an
# RGB colour used before it.

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
export PATH TERM LC_ALL

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
command -v python3 >/dev/null || exit 101
DIR=$(test_tmpdir) || exit 1
TMUX_TMPDIR=$DIR
export TMUX_TMPDIR
INNER="$TEST_TMUX -Li$$ -f/dev/null"
OUTER="$TEST_TMUX -Lo$$ -f/dev/null"

cleanup()
{
	stop_server $OUTER || exit 1
	stop_server $INNER || exit 1
	rm -rf "$DIR"
}
trap cleanup 0 1 15

cat >"$DIR/emitter.sh" <<'EOF'
printf '\033[1;1H\033[4;58:5:1mA\033[59mB\033[0m'
printf '\033[2;1H\033[4;58:2::1:2:3mA\033[59mB\033[0m'
printf '\033[3;1H\033[4;58:2::1:2:3mA\033[58:5:1mB\033[58:2::1:2:3mC\033[0m'
printf '\033]2;ready\007'
sleep 100
EOF

$INNER new-session -d -s inner -x 40 -y 4 \
    "sh '$DIR/emitter.sh'" || exit 1
$INNER set-option -g status off || exit 1
$INNER set-option -g window-size manual || exit 1
$INNER set-option -as terminal-features '*:RGB:usstyle' || exit 1
wait_for_output ready $INNER display-message -p '#{pane_title}' || exit 1

$OUTER new-session -d -s outer -x 40 -y 4 'sleep 100' || exit 1
$OUTER set-option -g status off || exit 1
$OUTER set-option -g window-size manual || exit 1
$OUTER respawn-pane -k -t outer:0.0 \
    "$TEST_TMUX -Li$$ -f/dev/null attach-session -t inner" || exit 1
wait_for_clients 1 $INNER || exit 1

colours()
{
	$OUTER capture-pane -pe -S 0 -E 2 -t outer:0.0 >"$DIR/capture" ||
	    return 1
	python3 -B - "$DIR/capture" <<'PY'
import re
import sys

result = []
with open(sys.argv[1]) as f:
    for line in f.read().splitlines():
        underline = None
        seen = {}
        for match in re.finditer(r'\033\[([0-9;:]*)m|([ABC])', line):
            if match[2] is not None:
                seen[match[2]] = underline
                continue
            args = iter(int(n or 0)
                        for n in match[1].replace(':', ';').split(';'))
            for value in args:
                if value in (0, 59):
                    underline = None
                elif value in (38, 48, 58):
                    mode = next(args)
                    if mode == 2:
                        colour = tuple(next(args) for _ in range(3))
                    else:
                        colour = next(args)
                    if value == 58:
                        underline = colour
        result.append(seen)
print(result == [{'A': 1, 'B': None},
                  {'A': (1, 2, 3), 'B': None},
                  {'A': (1, 2, 3), 'B': 1, 'C': (1, 2, 3)}])
PY
}

wait_for_output True colours || {
	cat "$DIR/capture" >&2
	exit 1
}

exit 0
