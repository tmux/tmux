# Tmux Security and Robustness Review

This document summarizes a security and robustness review of the tmux codebase, focusing on null pointer dereferences, unbounded operations, and defensive checks. The review was prompted by crashes in the session grid (-G) code path.

## Summary of Fixes Applied

### 1. NULL pointer and defensive checks (already in tree from -G fix)

- **server-client.c** `server_client_set_path()`: Check `s->curw->window->active == NULL` before use.
- **window-client.c** `window_client_draw()`: Return early if `c->session->curw->window->active` is NULL.
- **cfg.c** `cfg_show_causes()`: Return early if `s->curw->window->active` is NULL.
- **resize.c** `resize_window()`: Return early if `w->active == NULL`.
- **screen-write.c** `screen_write_preview()`: Return if `src == NULL || src->grid == NULL`.
- **window.c** `window_add_pane()`: When `other == NULL` and the pane list is non-empty, set `other = TAILQ_LAST(&w->panes, window_panes)` to avoid `TAILQ_INSERT_AFTER(..., NULL, ...)` (session grid mirror panes bug).

### 2. Bounded allocation (this review)

- **client.c** `client_dispatch_exit_message()`:
  - Cap exit message length to `MAX_IMSGSIZE - IMSG_HEADER_SIZE - sizeof retval` so the server cannot cause unbounded allocation.
  - Allocate `datalen + 1` and write NUL at `client_exitmessage[datalen]` (no reliance on `datalen - 1` when datalen is 0).

### 3. Additional NULL checks (this review)

- **window-tree.c** `window_tree_build_window()`: If `wl->window->active == NULL`, goto `empty` (window has no panes).
- **window-tree.c** `window_tree_build_session()`: If `wl->window->active == NULL`, return early.
- **cmd.c** `cmd_mouse_pane()`: If `m->wp == -1` and `wl->window->active` is NULL, return NULL.
- **screen-write.c** `screen_write_set_client_cb()`: Check `c->session->curw == NULL` before dereferencing.
- **layout.c** `layout_split_pane()`: If `lc == NULL` (pane has no layout cell or window has no layout root), return NULL.

---

## Findings: Safe Practices Already in Use

- **No classic unsafe libc**: The codebase does not use `strcpy`, `sprintf`, `gets`, `scanf`, or unbounded `strcat`. It uses `strlcpy`/`strlcat` and `snprintf`-style patterns.
- **Allocation helpers**: `xreallocarray` and `xrecallocarray` are used for array growth; these wrap `reallocarray`/`recallocarray`, which guard against integer overflow in size calculations.
- **Message size checks**: File and server code generally check `msglen > MAX_IMSGSIZE - IMSG_HEADER_SIZE` before using message lengths.

---

## Remaining Recommendations

### High value

1. **Validate imsg lengths on read**: Ensure every `imsg->hdr.len` is validated (e.g. against `MAX_IMSGSIZE` and minimum expected size) before using it for allocations or memcpy. The client exit message path is now capped; other dispatch paths should be audited similarly.
2. **Consistent window->active checks**: Any code that does `s->curw->window->active` or `wl->window->active` without a prior check can crash if the window has no panes (e.g. during teardown or grid edge cases). Consider a helper that returns NULL when `active` is missing and use it in hot paths (format, tty, server-client).
3. **TAILQ / list macros**: Any use of `TAILQ_INSERT_AFTER(head, elm, ...)` or `TAILQ_INSERT_BEFORE(elm, ...)` requires `elm` to be non-NULL and to be in the list. The `window_add_pane` fix addresses the grid case; other call sites (e.g. layout.c, cmd-join-pane.c, cmd-swap-pane.c) assume the reference element is valid—ensure callers never pass a NULL or detached element.

### Medium value

4. **memcpy with variable length**: Many `memcpy(dst, src, len)` calls use `len` from evbuffer length or message length. Ensure `len` is always bounded by the destination size or a protocol maximum before use. The format.c and file.c paths that use `EVBUFFER_LENGTH` + `EVBUFFER_DATA` are generally safe as long as the buffer is not modified concurrently.
5. **session_has / curw**: Code that assumes `c->session != NULL` and `c->session->curw != NULL` (e.g. in redraw and status paths) should add defensive checks or document the invariant so that detach/reattach and grid toggling cannot leave a client in a state where these are NULL when the code runs.

### Lower priority

6. **fatal/fatalx**: Uses of `fatal()` and `fatalx()` can be triggered by malformed input or state. Consider whether any of these can be reached with attacker-controlled data and replace with error returns where appropriate.
7. **Audit format string expansion**: Format expansion (format.c, key bindings, options) can consume untrusted or config-driven strings; ensure there are no format-string or runaway expansion issues.

---

## Testing

After applying the fixes:

- Build: `make`
- Run: `tmux -G` (session grid) and normal attach/detach.
- Run: window tree (e.g. `tmux choose-tree`) and swap/split/join panes to stress `window->active` and layout paths.

---

## References

- Session grid crash: server exited when entering grid with no sessions or when adding multiple mirror panes; root cause was `window_add_pane(w, NULL, ...)` with non-empty pane list leading to `TAILQ_INSERT_AFTER(..., NULL, ...)`.
- Defensive `window->active` and `grid` checks prevent similar crashes when a window has no panes or a pane/screen is not yet initialized.
