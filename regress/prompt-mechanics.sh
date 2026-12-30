#!/bin/sh

. ./regress-common.inc

# Exercise the prompt mechanics shared by all three host paths of the prompt
# engine in prompt.c:
#
#   status.c     status_prompt_set     - the status-line command prompt.
#   window.c     window_pane_set_prompt - a prompt drawn over a pane (-P).
#   mode-tree.c  mode_tree_set_prompt   - search/filter prompts in tree modes.
#
# prompt-keys.sh covers the editing keys; this test covers that each path OPENS
# and DRAWS in the right place and that the prompt flags select the right engine
# behaviour: -1 (single), -N (numeric), -i (incremental), -k (key), -e
# (backspace exit), -I (prefill), multi prompts, type-scoped history and command
# completion.

PATH=/bin:/usr/bin
TERM=screen
LC_ALL=C.UTF-8
LANG=C.UTF-8
export TERM LC_ALL LANG

[ -z "$TEST_TMUX" ] && TEST_TMUX=$(readlink -f ../tmux)
OUT="$TEST_TMUX -LtestA$$ -f/dev/null"		# outer (host for the client)
IN="$TEST_TMUX -LtestB$$ -f/dev/null"		# inner (under test)

$OUT kill-server 2>/dev/null
$IN kill-server 2>/dev/null
trap "$OUT kill-server 2>/dev/null; $IN kill-server 2>/dev/null" EXIT

fail() {
	echo "[FAIL] $1"
	exit 1
}

# Capture the outer pane: what the inner client rendered.  Pane-area prompts
# (over a pane or in a tree mode) and the status-line prompt all end up here.
capture() {
	$OUT capture-pane -p
}

# The inner status line is the last row of the outer capture.
status_line() {
	capture | tail -1
}

# The recovered buffer.  Every prompt below accepts into the @r option so the
# exact final string can be checked; reset it to a sentinel first so we can tell
# "accept ran" from "prompt cancelled".
got() {
	$IN show -gv @r
}
wait_opt() {
	wait_for_output "$2" $IN show -gqv "$1" ||
		fail "expected $1 to be '$2'"
}
reset() {
	$IN set -g @r "SENTINEL" || exit 1
}

prompt_gone() {
	screen=$(capture) || return 1
	case "$screen" in
	*"$1"*) return 1 ;;
	esac
}

# --- Inner session under test. ---------------------------------------------
#
# The window is created at -y23 so that, with a one-row bottom status, the pane
# area (23) exactly fills the 24-row client: a pane prompt drawn on the pane's
# bottom row lands on visible row 23, just above the status line on row 24.  A
# second, distinctively named window gives the tree something to filter.
$IN new -d -x80 -y23 -n YAK "sh -c 'exec sleep 1000'" || exit 1
$IN set -g status on || exit 1
$IN set -g status-position bottom || exit 1
$IN set -g status-keys emacs || exit 1
$IN set -g window-size manual || exit 1
$IN new-window -d -n ZEBRA "sh -c 'exec sleep 1000'" || exit 1

# One root-table key per path/flag.  The accept template records the final
# buffer in @r (or both buffers, for the multi-prompt case).
$IN bind -n M-s command-prompt    -p '(stat)'         "set -g @r '%%'"      || exit 1
$IN bind -n M-p command-prompt -P -p '(pane)'         "set -g @r '%%'"      || exit 1
$IN bind -n M-o command-prompt -P -1 -p '(one)'       "set -g @r '%%'"      || exit 1
$IN bind -n M-n command-prompt -P -N -I 5 -p '(num)'  "set -g @r '%%'"      || exit 1
$IN bind -n M-i command-prompt -P -i -p '(inc)'       "set -g @r '%%'"      || exit 1
$IN bind -n M-k command-prompt -P -k -p '(key)'       "set -g @r '%%'"      || exit 1
$IN bind -n M-e command-prompt -P -e -p '(bs)'        "set -g @r '%%'"      || exit 1
$IN bind -n M-j command-prompt -P -I hello -p '(pre)' "set -g @r '%%'"      || exit 1
$IN bind -n M-m command-prompt    -p 'first,second'   "set -g @r '%1/%2'"   || exit 1
$IN bind -n M-c command-prompt    -p '(cmd)'          "set -g @r '%%'"      || exit 1
$IN bind -n M-h command-prompt -T search -p '(srch)'  "set -g @r '%%'"      || exit 1
$IN set-hook -g pane-prompt-opened \
	'set -gF @prompt_open "#{hook}:#{hook_pane}:#{hook_prompt_type}"' ||
	exit 1
$IN set-hook -g pane-prompt-closed \
	'set -gF @prompt_close "#{hook}:#{hook_pane}:#{hook_prompt_type}"' ||
	exit 1

# --- Outer session: attach the inner one inside its pane. -------------------
$OUT new -d -x80 -y24 || exit 1
$OUT set -g status off || exit 1
$OUT set -g window-size manual || exit 1
$OUT send-keys -l "$IN attach" || exit 1
$OUT send-keys Enter || exit 1
wait_for_clients 1 $IN || fail "inner client did not attach"

# ===========================================================================
# 1. Each path opens and draws in the right place.
# ===========================================================================

# --- 1a. status.c: drawn on the status line (the last row). ---
reset
$OUT send-keys M-s || exit 1
wait_for_text '(stat)' status_line || \
	fail "status-line prompt not on the status line (got '$(status_line)')"
$OUT send-keys -l "go" || exit 1
$OUT send-keys Enter || exit 1
wait_opt @r "go"

# --- 1b. window.c: drawn over the pane, not on the status line. ---
reset
pane=$($IN display-message -p '#{pane_id}') || exit 1
$OUT send-keys M-p || exit 1
wait_opt @prompt_open "pane-prompt-opened:$pane:command"
wait_for_text '(pane)' capture || fail "pane prompt not drawn in the pane"
status_line | grep -qF '(pane)' && \
	fail "pane prompt drawn on the status line, not over the pane"
$OUT send-keys -l "deep" || exit 1
$OUT send-keys Enter || exit 1
wait_opt @prompt_close "pane-prompt-closed:$pane:command"
wait_opt @r deep

# --- 1c. mode-tree.c: search prompt drawn in the pane. ---
$IN choose-tree || exit 1
[ "$($IN display-message -p '#{pane_mode}')" = "tree-mode" ] || \
	fail "choose-tree did not enter tree-mode"
$IN send-keys C-s || exit 1
wait_for_text '(search)' capture ||
	fail "mode-tree search prompt not drawn in the pane"
status_line | grep -qF '(search)' && \
	fail "mode-tree search prompt drawn on the status line"
$IN send-keys Escape || exit 1

# --- 1d. mode-tree.c: filter prompt opens, applies, prefills, and clears. ---
$IN send-keys f || exit 1
wait_for_text '(filter)' capture || fail "mode-tree filter prompt not drawn"
$IN send-keys -l "ZEBRA" || exit 1
$IN send-keys Enter || exit 1
wait_for_text 'filter: active' capture ||
	fail "accepting the filter did not apply it"
# Reopening the filter prompt prefills it with the current filter.
$IN send-keys f || exit 1
wait_for_text '(filter) ZEBRA' capture || \
	fail "filter prompt not prefilled with the current filter"
$IN send-keys Escape || exit 1
# 'c' clears the filter.
$IN send-keys c || exit 1
wait_until prompt_gone 'filter: active' || exit 1
$IN send-keys q || exit 1

# ===========================================================================
# 2. Flags select the right engine behaviour.
# ===========================================================================

# --- 2a. -1 (PROMPT_SINGLE): one keystroke closes and accepts that char. ---
reset
$OUT send-keys M-o || exit 1
wait_for_text '(one)' capture || fail "single prompt did not open"
$OUT send-keys -l "q" || exit 1
wait_opt @r "q"
wait_until prompt_gone '(one)' || exit 1

# --- 2b. -N (PROMPT_NUMERIC): prefilled, digits append, non-digit closes. ---
reset
$OUT send-keys M-n || exit 1
wait_for_text '(num) 5' capture || fail "numeric prompt not prefilled with 5"
$OUT send-keys -l "7" || exit 1		# 57
$OUT send-keys Enter || exit 1		# Enter is a non-digit: close
wait_opt @r "57"
# A non-digit key closes the prompt with the existing buffer, dropping the key.
reset
$OUT send-keys M-n || exit 1
wait_for_text '(num)' capture || exit 1
$OUT send-keys -l "x" || exit 1
wait_opt @r "5"
wait_until prompt_gone '(num)' || exit 1

# --- 2c. -i (PROMPT_INCREMENTAL): callback fires on every edit, stays open. ---
# The incremental code path prefixes the buffer with '=' (or +/-), so the '='
# proves the value came through the incremental callback, not a plain accept.
reset
$OUT send-keys M-i || exit 1
wait_opt @r "="
$OUT send-keys -l "a" || exit 1
wait_opt @r "=a"
$OUT send-keys -l "b" || exit 1
wait_opt @r "=ab"
wait_for_text '(inc)' capture || fail "incremental prompt closed during editing"
$OUT send-keys Escape || exit 1
wait_until prompt_gone '(inc)' || exit 1

# --- 2d. -k (PROMPT_KEY): the next key closes and delivers its name. ---
reset
$OUT send-keys M-k || exit 1
wait_for_text '(key)' capture || fail "key prompt did not open"
$OUT send-keys -l "z" || exit 1
wait_opt @r "z"
wait_until prompt_gone '(key)' || exit 1

# --- 2e. -e (PROMPT_BSPACE_EXIT): backspace on empty cancels (no accept). ---
reset
$OUT send-keys M-e || exit 1
wait_for_text '(bs)' capture || exit 1
$OUT send-keys BSpace || exit 1
wait_until prompt_gone '(bs)' || fail "backspace did not close the prompt"
[ "$(got)" = "SENTINEL" ] || fail "backspace-exit ran the accept action (got '$(got)')"

# --- 2f. -I (prefill): prompt opens with the given buffer. ---
reset
$OUT send-keys M-j || exit 1
wait_for_text '(pre) hello' capture || fail "prefill not shown"
$OUT send-keys Enter || exit 1
wait_opt @r "hello"

# --- 2g. Multi prompt: accept advances to the next, both are delivered. ---
reset
$OUT send-keys M-m || exit 1
wait_for_text 'first' capture || fail "first of multi prompt not shown"
$OUT send-keys -l "X" || exit 1
$OUT send-keys Enter || exit 1
wait_for_text 'second' capture ||
	fail "multi prompt did not advance to the second"
$OUT send-keys -l "Y" || exit 1
$OUT send-keys Enter || exit 1
wait_opt @r "X/Y"

# ===========================================================================
# 3. Type-scoped history and command completion.
# ===========================================================================

# --- 3a. Command history is recalled with Up; search history is separate. ---
reset
$OUT send-keys M-c || exit 1
wait_for_text '(cmd)' capture || exit 1
$OUT send-keys -l "alpha" || exit 1
$OUT send-keys Enter || exit 1
wait_opt @r "alpha"
# Reopen the command prompt: Up recalls the command-type entry.
$OUT send-keys M-c || exit 1
wait_for_text '(cmd)' capture || exit 1
$OUT send-keys Up || exit 1
wait_for_text '(cmd) alpha' capture || fail "Up did not recall command history"
$OUT send-keys Escape || exit 1
wait_until prompt_gone '(cmd)' || exit 1
# A search-type prompt must NOT recall the command-type entry (separate rings).
$OUT send-keys M-h || exit 1
wait_for_text '(srch)' capture || exit 1
$OUT send-keys Up || exit 1
sleep 0.5
capture | grep -qF 'alpha' && fail "search prompt recalled command-type history"
$OUT send-keys Escape || exit 1
wait_until prompt_gone '(srch)' || exit 1

# --- 3b. Tab completion works in a command prompt (command type only). ---
$OUT send-keys M-c || exit 1
wait_for_text '(cmd)' capture || exit 1
$OUT send-keys -l "new-w" || exit 1
$OUT send-keys Tab || exit 1
wait_for_text 'new-window' status_line || \
	fail "Tab did not complete new-w to new-window (got '$(status_line)')"
$OUT send-keys Escape || exit 1
wait_until prompt_gone '(cmd)' || exit 1
# A search-type prompt does not complete commands: Tab is literal / inert.
$OUT send-keys M-h || exit 1
wait_for_text '(srch)' capture || exit 1
$OUT send-keys -l "new-w" || exit 1
$OUT send-keys Tab || exit 1
sleep 0.5
status_line | grep -qF 'new-window' && fail "search prompt completed a command"
$OUT send-keys Escape || exit 1
wait_until prompt_gone '(srch)' || exit 1

# ===========================================================================
# 4. Robustness: re-entrancy guard and Escape, then liveness.
# ===========================================================================

# --- 4a. A second prompt while one is open is refused (status path). ---
client=$($IN list-clients -F '#{client_name}' | head -1)
reset
$OUT send-keys M-s || exit 1
wait_for_text '(stat)' capture || exit 1
$OUT send-keys -l "AAA" || exit 1
wait_for_text AAA capture || exit 1
$IN command-prompt -t"$client" -p '(re)' "set -g @r 'REENTERED'" 2>/dev/null
sleep 0.5
capture | grep -qF '(re)' && fail "a second status prompt opened over the first"
wait_for_text '(stat) AAA' status_line ||
	fail "first status prompt was disturbed"
$OUT send-keys Escape || exit 1
wait_until prompt_gone '(stat)' || exit 1
[ "$(got)" = "SENTINEL" ] || fail "Escape ran the status prompt accept action"

# --- 4b. A second pane prompt while one is open is refused (pane path). ---
reset
$OUT send-keys M-p || exit 1
wait_for_text '(pane)' capture || exit 1
$OUT send-keys -l "BBB" || exit 1
wait_for_text BBB capture || exit 1
$IN command-prompt -P -t"$client" -p '(re)' "set -g @r 'REENTERED'" 2>/dev/null
sleep 0.5
capture | grep -qF '(re)' && fail "a second pane prompt opened over the first"
wait_for_text '(pane) BBB' capture || fail "first pane prompt was disturbed"
$OUT send-keys Escape || exit 1
wait_until prompt_gone '(pane)' || exit 1
[ "$(got)" = "SENTINEL" ] || fail "Escape ran the pane prompt accept action"

# --- 4c. Inner tmux survived every path and flag. ---
$IN display-message -p '#{version}' >/dev/null 2>&1 || fail "inner tmux died"

exit 0
