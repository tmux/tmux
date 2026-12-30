/* $OpenBSD: cmd-break-pane.c,v 1.84 2026/12/28 10:26:17 nicm Exp $ */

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
#include <string.h>

#include "tmux.h"

/*
 * Break pane off into a window.
 */

#define BREAK_PANE_TEMPLATE "#{session_name}:#{window_index}.#{pane_index}"

static enum cmd_retval	cmd_break_pane_exec(struct cmd *, struct cmdq_item *);

const struct cmd_entry cmd_break_pane_entry = {
	.name = "break-pane",
	.description = "Move a pane into its own window or make it floating.",
	.alias = "breakp",

	.args = { "abdPF:n:s:t:Wx:X:y:Y:", 0, 0, NULL },
	.usage = "[-abdPW] [-F format] [-n window-name] [-s src-pane] "
		 "[-t dst-window] [-x width] [-y height] [-X x-position] "
		 "[-Y y-position]",

	.source = { 's', CMD_FIND_PANE, 0 },
	.target = { 't', CMD_FIND_WINDOW, CMD_FIND_WINDOW_INDEX },

	.flags = 0,
	.exec = cmd_break_pane_exec
};

static enum cmd_retval
cmd_break_pane_float(struct cmdq_item *item, struct args *args,
    struct window *w, struct window_pane *wp)
{
	struct layout_cell	*lc = wp->layout_cell;
	char			*cause = NULL;
	enum pane_lines		 lines = window_get_pane_lines(w);
	struct layout_geometry	*fg = &lc->fg;

	if (window_pane_is_floating(wp)) {
		cmdq_error(item, "pane is already floating");
		return (CMD_RETURN_ERROR);
	}

	if (layout_floating_args_parse(item, args, lines, w, fg, &cause) != 0) {
		cmdq_error(item, "failed to float pane: %s", cause);
		free(cause);
		return (CMD_RETURN_ERROR);
	}
	layout_remove_tiled_cell(w, lc);
	lc->flags |= LAYOUT_CELL_FLOATING;
	layout_set_size(lc, fg->sx, fg->sy, fg->xoff, fg->yoff);

	window_raise_pane(wp);

	if (!args_has(args, 'd'))
		window_set_active_pane(w, wp, 1);
	layout_fix_offsets(w);
	layout_fix_panes(w, NULL);
	events_fire_window("window-layout-changed", w);
	server_redraw_window(w);

	return (CMD_RETURN_NORMAL);
}

static enum cmd_retval
cmd_break_pane_exec(struct cmd *self, struct cmdq_item *item)
{
	struct args		*args = cmd_get_args(self);
	struct cmd_find_state	*current = cmdq_get_current(item);
	struct cmd_find_state	*target = cmdq_get_target(item);
	struct cmd_find_state	*source = cmdq_get_source(item);
	struct client		*c = cmdq_get_client(item);
	struct client		*tc = cmdq_get_target_client(item);
	struct client		*ac;
	struct winlink		*wl = source->wl;
	struct winlink		*current_wl;
	struct session		*src_s = source->s;
	struct session		*dst_s = target->s;
	struct window_pane	*wp = source->wp;
	struct window		*w = wl->window, *old_w = w;
	char			*cause, *cp;
	int			 idx = target->idx, before, old_idx = wl->idx;
	struct layout_cell	*lc = wp->layout_cell;
	struct layout_geometry	 floating;
	int			 is_floating, detached, local;
	const char		*template, *name = args_get(args, 'n');

	if (wp == w->modal) {
		cmdq_error(item, "pane is modal");
		return (CMD_RETURN_ERROR);
	}

	if (args_has(args, 'W'))
		return (cmd_break_pane_float(item, args, w, wp));

	if (name != NULL && !check_name(name)) {
		cmdq_error(item, "invalid window name: %s", name);
		return (CMD_RETURN_ERROR);
	}

	before = args_has(args, 'b');
	ac = tc;
	if (ac == NULL || ac->session != dst_s)
		ac = c;
	detached = args_has(args, 'd');
	local = (!detached && active_is_local_window(ac, dst_s));
	if (args_has(args, 'a') || before) {
		if (target->wl != NULL)
			idx = winlink_shuffle_up(dst_s, target->wl, before);
		else {
			current_wl = active_get_effective_winlink(ac, dst_s);
			idx = winlink_shuffle_up(dst_s, current_wl, before);
		}
		if (idx == -1)
			return (CMD_RETURN_ERROR);
	}
	if (window_count_panes(w, 1) == 1) {
		if (server_link_window(src_s, wl, dst_s, idx, 0,
		    !detached && !local, &cause) != 0) {
			cmdq_error(item, "%s", cause);
			free(cause);
			return (CMD_RETURN_ERROR);
		}
		if (wp->flags & PANE_ZOOMED)
			window_unzoom_pane(wp, 1);
		if (name != NULL) {
			window_set_name(w, name, 0);
			options_set_number(w->options, "automatic-rename", 0);
		}
		server_unlink_window(src_s, wl);
		wl = winlink_find_by_window(&dst_s->windows, w);
		if (wl == NULL)
			return (CMD_RETURN_ERROR);
		if (local) {
			active_select_window(ac, dst_s, wl);
			if (ac != NULL && ac->session == dst_s)
				cmd_find_from_client(current, ac, 0);
			if (ac != NULL && ac->session == dst_s)
				server_redraw_client(ac);
		}
		window_fire_pane_moved(wp, old_w, old_idx, w, wl->idx);
		goto out;
	}
	if (idx != -1 && winlink_find_by_index(&dst_s->windows, idx) != NULL) {
		cmdq_error(item, "index in use: %d", idx);
		return (CMD_RETURN_ERROR);
	}

	if (~lc->flags & LAYOUT_CELL_ZOOMEDTILED)
		is_floating = window_pane_is_floating(wp);
	else
		is_floating = 0;
	if (is_floating) {
		if (wp->flags & PANE_ZOOMED)
			memcpy(&floating, &lc->fg, sizeof floating);
		else
			memcpy(&floating, &lc->g, sizeof floating);
	}

	server_client_remove_pane(wp);
	window_lost_pane(w, wp);
	TAILQ_REMOVE(&w->panes, wp, entry);
	TAILQ_REMOVE(&w->z_index, wp, zentry);
	layout_close_pane(wp);

	w = wp->window = window_create(w->sx, w->sy, w->xpixel, w->ypixel);
	window_add_ref(w, __func__);
	options_set_parent(wp->options, w->options);
	wp->flags |= (PANE_STYLECHANGED|PANE_THEMECHANGED);
	TAILQ_INSERT_HEAD(&w->panes, wp, entry);
	TAILQ_INSERT_HEAD(&w->z_index, wp, zentry);
	w->active = wp;
	w->latest = tc;

	free(w->name);
	if (name == NULL)
		w->name = default_window_name(w);
	else {
		w->name = clean_name(name, CLEAN_NOSLASH);
		options_set_number(w->options, "automatic-rename", 0);
	}
	window_set_fill_cells(w);

	if (idx == -1)
		idx = -1 - options_get_number(dst_s->options, "base-index");
	wl = session_attach(dst_s, w, idx, &cause); /* can't fail */

	layout_init(w, wp);
	if (is_floating) {
		wp->layout_cell->flags |= LAYOUT_CELL_FLOATING;
		memcpy(&wp->layout_cell->g, &floating, sizeof floating);
		layout_fix_panes(w, NULL);
	}
	wp->flags |= PANE_CHANGED;
	colour_palette_from_option(&wp->palette, wp->options);

	window_remove_ref(w, __func__);
	events_fire_window("window-created", w);
	window_fire_pane_moved(wp, old_w, old_idx, w, wl->idx);
	if (!detached) {
		if (local)
			active_select_window(ac, dst_s, wl);
		else
			session_select(dst_s, wl->idx);
		if (local && ac != NULL && ac->session == dst_s)
			cmd_find_from_client(current, ac, 0);
		else
			cmd_find_from_session(current, dst_s, 0);
		if (local && ac != NULL && ac->session == dst_s)
			server_redraw_client(ac);
	}

	server_redraw_session(src_s);
	if (src_s != dst_s)
		server_redraw_session(dst_s);
	server_status_session_group(src_s);
	if (src_s != dst_s)
		server_status_session_group(dst_s);

out:
	if (args_has(args, 'P')) {
		if ((template = args_get(args, 'F')) == NULL)
			template = BREAK_PANE_TEMPLATE;
		cp = format_single(item, template, tc, dst_s, wl, wp);
		cmdq_print(item, "%s", cp);
		free(cp);
	}
	return (CMD_RETURN_NORMAL);
}
