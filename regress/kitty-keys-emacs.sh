#!/bin/sh

# Exercise Emacs's native Kitty decoder with real terminal input.

PATH=/bin:/usr/bin
TERM=screen

. ./regress-common.inc

command -v emacs >/dev/null 2>&1 || exit 101
emacs --batch -Q --eval \
    '(progn (require (quote term/kitty-kbd-proto) nil t)
      (kill-emacs (if (and (boundp (quote kitty-kbd-proto-progressive-enhancements))
        (= kitty-kbd-proto-progressive-enhancements 29)) 0 1)))' ||
	exit 101

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
DIR=$(test_tmpdir) || exit 1
CONF=$DIR/conf
INNER="$TEST_TMUX -LtestKemi$$ -f$CONF"
OUTER="$TEST_TMUX -LtestKemo$$ -f$CONF"

# Stop both test servers and remove the Emacs captures.
cleanup()
{
	stop_server $OUTER
	stop_server $INNER
	rm -rf "$DIR"
}
trap cleanup 0
trap 'exit 1' 1 2 15

cat >"$DIR/test.el" <<'EOF'
(require 'term/kitty-kbd-proto)
;; Emacs does not probe TERM=tmux by default. Test explicit activation too.
(when (equal (getenv "TMUX_KITTY_TEST_MODE") "native")
  (kitty-kbd-proto-init nil))
(let ((dir (getenv "TMUX_KITTY_TEST_DIR"))
      (count 2)
      long-text events characters)
  (when (terminal-parameter nil 'tty-kitty-kbd-proto)
    ;; Avoid Emacs's fallback from an unbound <tab> to the TAB character.
    (global-set-key [tab] #'ignore)
    (setq count 10
          long-text (apply #'concat (make-list 64 "漢字é😀")))
    (with-temp-file (concat dir "/expected-long") (insert long-text))
    (with-temp-file (concat dir "/frame")
      (insert "\e[0;;"
              (mapconcat #'number-to-string (string-to-list long-text) ":")
              "u")))
  (with-temp-file (concat dir "/ready")
    (prin1 (terminal-parameter nil 'tty-kitty-kbd-proto) (current-buffer)))
  (dotimes (_ count)
    (push (key-description (read-key-sequence-vector "")) events))
  (with-temp-file (concat dir "/out")
    (dolist (event (nreverse events))
      (insert event "\n")))
  (when long-text
    (dotimes (_ (length long-text)) (push (read-event) characters))
    (with-temp-file (concat dir "/out-long")
      (insert (apply #'string (nreverse characters))))))
(kill-emacs 0)
EOF

printf '%s\n' 'set -s extended-keys on' \
    'set -g assume-paste-time 0' 'set -s escape-time 60000' \
    'set -gw remain-on-exit on' >"$CONF"
$INNER new-session -d -x80 -y24 'sleep 60' || exit 1
$OUTER new-session -d -x80 -y24 "$INNER attach-session" || exit 1
wait_for_output 'Kitty 5' $INNER list-clients -F '#{client_key_mode}' ||
	exit 1

for mode in legacy native detect; do
	rm -f "$DIR/ready" "$DIR/out" "$DIR/out-long" "$DIR/frame"
	emacs_term=tmux-256color
	[ "$mode" != detect ] || emacs_term=xterm-256color
	$INNER respawn-pane -k \
	    "TERM=$emacs_term TMUX_KITTY_TEST_MODE=$mode TMUX_KITTY_TEST_DIR='$DIR' emacs -nw -q --load '$DIR/test.el'" || exit 1
	wait_until test -s "$DIR/ready" || exit 1
	if [ "$mode" = legacy ]; then
		wait_for_output nil cat "$DIR/ready" || exit 1
		wire='\033[44:60;4u\033[49:33;4u'
		printf '%s\n' 'M-<' 'M-!' >"$DIR/expected"
	else
		wait_for_output t cat "$DIR/ready" || exit 1
		wait_for_output 'Kitty 29' $INNER display-message -p \
		    '#{pane_key_mode}' || exit 1
		wait_for_output 'Kitty 29' $INNER list-clients \
		    -F '#{client_key_mode}' || exit 1

		# Text, shifted Meta punctuation, control keys and composed text.
		wire='\033[97;;97u\033[97:65;2;65u\033[44:60;4u'
		wire="$wire\033[49:33;4u\033[13;5u\033[105;5u\033[9u"
		wire="$wire\033[233;;233u\033[101;;101:769u"
		printf '%s\n' a A 'M-<' 'M-!' 'C-<return>' TAB '<tab>' é e ́ \
		    >"$DIR/expected"
	fi
	$OUTER send-keys -H $(printf "$wire" | od -An -v -t x1) || exit 1
	if [ "$mode" != legacy ]; then
		od -An -v -t x1 <"$DIR/frame" |
		    while IFS= read -r bytes; do
			$OUTER send-keys -H $bytes || exit 1
		done || exit 1
		wait_until test -s "$DIR/out-long" || exit 1
		cmp "$DIR/expected-long" "$DIR/out-long" || exit 1
	fi
	wait_until test -s "$DIR/out" || exit 1
	diff -u "$DIR/expected" "$DIR/out" || exit 1
done

exit 0
