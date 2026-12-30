/* $OpenBSD: cmd-select-layout.c,v 1.48 2026/12/28 10:26:17 nicm Exp $ */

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
 * Switch window to selected layout.
 */

static enum cmd_retval	cmd_select_layout_exec(struct cmd *,
			    struct cmdq_item *);

const struct cmd_entry cmd_select_layout_entry = {
	.name = "select-layout",
	.description = "Choose or apply a layout.",
	.alias = "selectl",

	.args = { "Enopt:", 0, 1, NULL },
	.usage = "[-Enop] " CMD_TARGET_PANE_USAGE " [layout-name]",

	.target = { 't', CMD_FIND_PANE, 0 },

	.flags = CMD_AFTERHOOK,
	.exec = cmd_select_layout_exec
};

const struct cmd_entry cmd_next_layout_entry = {
	.name = "next-layout",
	.description = "Select the next layout.",
	.alias = "nextl",

	.args = { "t:", 0, 0, NULL },
	.usage = CMD_TARGET_WINDOW_USAGE,

	.target = { 't', CMD_FIND_WINDOW, 0 },

	.flags = CMD_AFTERHOOK,
	.exec = cmd_select_layout_exec
};

const struct cmd_entry cmd_previous_layout_entry = {
	.name = "previous-layout",
	.description = "Select the previous layout.",
	.alias = "prevl",

	.args = { "t:", 0, 0, NULL },
	.usage = CMD_TARGET_WINDOW_USAGE,

	.target = { 't', CMD_FIND_WINDOW, 0 },

	.flags = CMD_AFTERHOOK,
	.exec = cmd_select_layout_exec
};

static enum cmd_retval
cmd_select_layout_exec(struct cmd *self, struct cmdq_item *item)
{
	struct args		*args = cmd_get_args(self);
	struct cmd_find_state	*target = cmdq_get_target(item);
	struct client		*c = cmdq_get_target_client(item);
	struct winlink		*wl = target->wl;
	struct window		*w = wl->window;
	struct window_pane	*wp = target->wp;
	struct layout_parse_ctx	*pctx = NULL;
	const char		*layoutname;
	char			*cause = NULL;
	int			 next, previous, spread, layout = -1;
	int			 unzoomed = 0, was_zoomed = 0, flags = 0;

	next = (cmd_get_entry(self) == &cmd_next_layout_entry);
	if (args_has(args, 'n'))
		next = 1;
	previous = (cmd_get_entry(self) == &cmd_previous_layout_entry);
	if (args_has(args, 'p'))
		previous = 1;
	spread = args_has(args, 'E');

	if (c != NULL &&
	    (c->flags & CLIENT_CONTROL) &&
	    (~c->flags & CLIENT_CONTROL_NEWLAYOUTS))
		flags |= LAYOUT_CUSTOM_OLD_FORMAT;

	if (args_count(args) != 0)
		layoutname = args_string(args, 0);
	else if (args_has(args, 'o'))
		layoutname = w->old_layout;
	else
		layoutname = NULL;

	if (!next && !previous && !spread) {
		if (!args_has(args, 'o')) {
			if (layoutname == NULL)
				layout = w->lastlayout;
			else
				layout = layout_set_lookup(layoutname);
		}
		if (layout == -1 && layoutname != NULL) {
			pctx = layout_parse(w, layoutname, &cause);
			if (pctx == NULL) {
				cmdq_error(item, "%s: %s", cause, layoutname);
				free(cause);
				return (CMD_RETURN_ERROR);
			}
		}
	}

	free(w->old_layout);
	w->old_layout = layout_dump_window(w, flags);
	if (next || previous || spread || layout != -1) {
		was_zoomed = (window_zoomed_pane(w) != NULL);
		unzoomed = (window_unzoom(w, 0) == 0);
	} else if (pctx == NULL)
		server_unzoom_window(w);
	if (next)
		layout_set_next(w);
	else if (previous)
		layout_set_previous(w);
	else if (spread)
		layout_spread_out(wp);
	else if (layout != -1)
		layout_set_select(w, layout);
	else if (pctx != NULL)
		layout_apply(w, pctx);
	else
		return (CMD_RETURN_NORMAL);

	if (unzoomed) {
		window_update_panes(w, NULL);
		window_notify_zoom(w, was_zoomed);
	}
	recalculate_sizes();
	server_redraw_window(w);
	events_fire_window("window-layout-changed", w);
	return (CMD_RETURN_NORMAL);
}
