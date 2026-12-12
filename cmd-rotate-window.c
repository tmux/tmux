/* $OpenBSD: cmd-rotate-window.c,v 1.35 2026/10/09 13:12:14 nicm Exp $ */

/*
 * Copyright (c) 2009 Nicholas Marriott <nicholas.marriott@gmail.com>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF MIND, USE, DATA OR PROFITS, WHETHER
 * IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING
 * OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

#include <sys/types.h>

#include "tmux.h"

/*
 * Rotate the panes in a window.
 */

static enum cmd_retval	cmd_rotate_window_exec(struct cmd *,
			    struct cmdq_item *);

const struct cmd_entry cmd_rotate_window_entry = {
	.name = "rotate-window",
	.description = "Rotate panes in a window.",
	.alias = "rotatew",

	.args = { "Dt:UZ", 0, 0, NULL },
	.usage = "[-DUZ] " CMD_TARGET_WINDOW_USAGE,

	.target = { 't', CMD_FIND_WINDOW, 0 },

	.flags = 0,
	.exec = cmd_rotate_window_exec
};

/* Layout cells in pane list order and stacking order during rotation. */
struct cmd_rotate_window_slot {
	struct layout_cell	*cell;   /* original pane list position */
	struct layout_cell	*stack;  /* original stack position */
};

/* Rotate tiles, including the tiled positions temporarily shown fullscreen. */
static enum cmd_retval
cmd_rotate_window_exec(struct cmd *self, struct cmdq_item *item)
{
	struct args			*args = cmd_get_args(self);
	struct cmd_find_state		*current = cmdq_get_current(item);
	struct winlink			*wl = cmdq_get_target(item)->wl;
	struct window			*w = wl->window;
	struct window_pane		*wp, *first = NULL, *previous;
	struct layout_cell		*lc, *active;
	struct cmd_rotate_window_slot	*slots;
	u_int				 i, n;

	if (!args_has(args, 'Z'))
		window_unzoom(w, 1);
	active = w->active->layout_cell;
	n = window_count_panes(w, 1);
	slots = xcalloc(n, sizeof *slots);

	/* Keep each stack position attached to its original layout cell. */
	i = 0;
	TAILQ_FOREACH(wp, &w->z_index, zentry)
		slots[i++].stack = wp->layout_cell;
	previous = NULL;
	TAILQ_FOREACH(wp, &w->panes, entry) {
		lc = wp->layout_cell;
		if (!layout_cell_is_tiled(lc) &&
		    (~lc->flags & LAYOUT_CELL_ZOOMEDTILED)) {
			continue;
		}
		if (previous == NULL)
			first = wp;
		else if (args_has(args, 'D'))
			lc->wp = previous;
		else
			previous->layout_cell->wp = wp;
		previous = wp;
	}
	if (first != NULL) {
		if (args_has(args, 'D'))
			first->layout_cell->wp = previous;
		else
			previous->layout_cell->wp = first;
	}

	/* Save the cells in pane order before changing their back pointers. */
	i = 0;
	TAILQ_FOREACH(wp, &w->panes, entry)
		slots[i++].cell = wp->layout_cell;
	TAILQ_INIT(&w->panes);
	TAILQ_INIT(&w->z_index);
	for (i = 0; i < n; i++) {
		wp = slots[i].stack->wp;
		TAILQ_INSERT_TAIL(&w->z_index, wp, zentry);
	}
	for (i = 0; i < n; i++) {
		lc = slots[i].cell;
		wp = lc->wp;
		TAILQ_INSERT_TAIL(&w->panes, wp, entry);
		wp->layout_cell = lc;
		if (lc->flags & LAYOUT_CELL_ZOOMEDTILED)
			wp->flags |= PANE_ZOOMED;
		else if (layout_cell_is_tiled(lc))
			wp->flags &= ~PANE_ZOOMED;
	}
	free(slots);

	/* Apply pane stacking rules before choosing focus or resizing. */
	window_fix_pane_stack(w);
	layout_fix_panes(w, NULL);
	if (window_pane_is_visible(active->wp))
		window_focus_pane(w, active->wp, 1);
	else
		window_fix_pane_focus(w);
	cmd_find_from_winlink_pane(current, wl, w->active, 0);
	redraw_invalidate_scene(w);
	server_redraw_window(w);
	return (CMD_RETURN_NORMAL);
}
