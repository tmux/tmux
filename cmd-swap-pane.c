/* $OpenBSD: cmd-swap-pane.c,v 1.62 2026/12/28 10:26:17 nicm Exp $ */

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

#include <stdlib.h>

#include "tmux.h"

/*
 * Swap two panes.
 */

static enum cmd_retval	cmd_swap_pane_exec(struct cmd *, struct cmdq_item *);

const struct cmd_entry cmd_swap_pane_entry = {
	.name = "swap-pane",
	.description = "Swap two panes.",
	.alias = "swapp",

	.args = { "dDs:t:UZ", 0, 0, NULL },
	.usage = "[-dDUZ] " CMD_SRCDST_PANE_USAGE,

	.source = { 's', CMD_FIND_PANE, CMD_FIND_DEFAULT_MARKED },
	.target = { 't', CMD_FIND_PANE, 0 },

	.flags = 0,
	.exec = cmd_swap_pane_exec
};

static struct window_pane *
cmd_swap_pane_next_tiled_pane(struct window_pane *wp)
{
	while (wp != NULL && !layout_cell_is_tiled(wp->layout_cell))
		wp = TAILQ_NEXT(wp, entry);
	return (wp);
}

static struct window_pane *
cmd_swap_pane_prev_tiled_pane(struct window_pane *wp)
{
	while (wp != NULL && !layout_cell_is_tiled(wp->layout_cell))
		wp = TAILQ_PREV(wp, window_panes, entry);
	return (wp);
}

static void
cmd_swap_pane_select(struct window *w, struct window_pane *wp,
    struct window_pane *gone, int keep_zoom)
{
	if (keep_zoom) {
		if (!window_pane_is_visible(wp))
			wp = window_get_top_pane(w, NULL);
		if (wp == NULL)
			return;
	} else
		window_redraw_active_switch(w, wp, 1);
	window_set_active_pane(w, wp, 1);
	window_pane_stack_remove(&w->last_panes, gone);
}

static enum cmd_retval
cmd_swap_pane_exec(struct cmd *self, struct cmdq_item *item)
{
	struct args		*args = cmd_get_args(self);
	struct cmd_find_state	*source = cmdq_get_source(item);
	struct cmd_find_state	*target = cmdq_get_target(item);
	struct window		*src_w, *dst_w;
	struct window_pane	*tmp_wp, *src_wp, *dst_wp;
	struct layout_cell	*src_lc, *dst_lc;
	int			 src_idx, dst_idx, flags, keep_zoom;

	dst_w = target->wl->window;
	dst_wp = target->wp;
	dst_idx = target->wl->idx;
	src_w = source->wl->window;
	src_wp = source->wp;
	src_idx = source->wl->idx;
	keep_zoom = args_has(args, 'Z');

	if (src_wp == src_w->modal || dst_wp == dst_w->modal) {
		cmdq_error(item, "pane is modal");
		return (CMD_RETURN_ERROR);
	}

	if (args_has(args, 'D')) {
		if (window_pane_is_floating(dst_wp)) {
			cmdq_error(item, "cannot swap down on floating pane");
			return (CMD_RETURN_ERROR);
		}
		src_w = dst_w;
		src_wp = TAILQ_NEXT(dst_wp, entry);
		src_wp = cmd_swap_pane_next_tiled_pane(src_wp);
		if (src_wp == NULL) {
			src_wp = TAILQ_FIRST(&dst_w->panes);
			src_wp = cmd_swap_pane_next_tiled_pane(src_wp);
		}
	} else if (args_has(args, 'U')) {
		if (window_pane_is_floating(dst_wp)) {
			cmdq_error(item, "cannot swap up on floating pane");
			return (CMD_RETURN_ERROR);
		}
		src_w = dst_w;
		src_wp = TAILQ_PREV(dst_wp, window_panes, entry);
		src_wp = cmd_swap_pane_prev_tiled_pane(src_wp);
		if (src_wp == NULL) {
			src_wp = TAILQ_LAST(&dst_w->panes, window_panes);
			src_wp = cmd_swap_pane_prev_tiled_pane(src_wp);
		}
	}

	if (src_wp == NULL || src_wp == dst_wp)
		return (CMD_RETURN_NORMAL);

	server_client_remove_pane(src_wp);
	server_client_remove_pane(dst_wp);

	tmp_wp = TAILQ_PREV(dst_wp, window_panes, entry);
	TAILQ_REMOVE(&dst_w->panes, dst_wp, entry);
	TAILQ_REPLACE(&src_w->panes, src_wp, dst_wp, entry);
	if (tmp_wp == src_wp)
		tmp_wp = dst_wp;
	if (tmp_wp == NULL)
		TAILQ_INSERT_HEAD(&dst_w->panes, src_wp, entry);
	else
		TAILQ_INSERT_AFTER(&dst_w->panes, tmp_wp, src_wp, entry);

	tmp_wp = TAILQ_PREV(dst_wp, window_panes, zentry);
	TAILQ_REMOVE(&dst_w->z_index, dst_wp, zentry);
	TAILQ_REPLACE(&src_w->z_index, src_wp, dst_wp, zentry);
	if (tmp_wp == src_wp)
		tmp_wp = dst_wp;
	if (tmp_wp == NULL)
		TAILQ_INSERT_HEAD(&dst_w->z_index, src_wp, zentry);
	else
		TAILQ_INSERT_AFTER(&dst_w->z_index, tmp_wp, src_wp, zentry);

	/* Zoom and being hidden belong to the position, like the cell. */
	flags = (src_wp->flags ^ dst_wp->flags) &
	    (PANE_ZOOMED|PANE_HIDDEN|PANE_DESKTOP_UNHIDE);
	src_wp->flags ^= flags;
	dst_wp->flags ^= flags;

	src_lc = src_wp->layout_cell;
	dst_lc = dst_wp->layout_cell;
	src_lc->wp = dst_wp;
	dst_wp->layout_cell = src_lc;
	dst_lc->wp = src_wp;
	src_wp->layout_cell = dst_lc;

	src_wp->window = dst_w;
	options_set_parent(src_wp->options, dst_w->options);
	src_wp->flags |= (PANE_STYLECHANGED|PANE_THEMECHANGED);
	dst_wp->window = src_w;
	options_set_parent(dst_wp->options, src_w->options);
	dst_wp->flags |= (PANE_STYLECHANGED|PANE_THEMECHANGED);

	/* Keep always-on-top panes above ordinary floating panes. */
	if ((src_wp->flags ^ dst_wp->flags) & PANE_ALWAYSONTOP) {
		window_fix_pane_zindex(src_w);
		if (src_w != dst_w)
			window_fix_pane_zindex(dst_w);
	}

	if (src_w != dst_w) {
		window_pane_stack_remove(&src_w->last_panes, src_wp);
		window_pane_stack_remove(&dst_w->last_panes, dst_wp);
	}
	if (!args_has(args, 'd')) {
		if (src_w != dst_w) {
			cmd_swap_pane_select(src_w, dst_wp, src_wp, keep_zoom);
			cmd_swap_pane_select(dst_w, src_wp, dst_wp, keep_zoom);
		} else
			cmd_swap_pane_select(src_w, dst_wp, NULL, keep_zoom);
	} else if (src_w != dst_w) {
		if (src_w->active == src_wp)
			cmd_swap_pane_select(src_w, dst_wp, src_wp, keep_zoom);
		if (dst_w->active == dst_wp)
			cmd_swap_pane_select(dst_w, src_wp, dst_wp, keep_zoom);
	}

	if (src_w != dst_w) {
		if (src_w->modal_last == src_wp)
			src_w->modal_last = NULL;
		if (dst_w->modal_last == dst_wp)
			dst_w->modal_last = NULL;
		colour_palette_from_option(&src_wp->palette, src_wp->options);
		colour_palette_from_option(&dst_wp->palette, dst_wp->options);
		window_update_panes(src_w, NULL);
		server_redraw_window(src_w);
	}
	window_update_panes(dst_w, NULL);
	server_redraw_window(dst_w);

	if (src_w != dst_w) {
		window_fire_pane_moved(src_wp, src_w, src_idx, dst_w, dst_idx);
		window_fire_pane_moved(dst_wp, dst_w, dst_idx, src_w, src_idx);
	}
	events_fire_window("window-layout-changed", src_w);
	if (src_w != dst_w)
		events_fire_window("window-layout-changed", dst_w);

	return (CMD_RETURN_NORMAL);
}
