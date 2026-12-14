/* $OpenBSD: cmd-join-pane.c,v 1.82 2026/12/11 08:56:41 nicm Exp $ */

/*
 * Copyright (c) 2011 George Nachman <tmux@georgester.com>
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
#include <unistd.h>

#include "tmux.h"

/*
 * Join or move a pane into another (like split/swap/kill).
 */

static enum cmd_retval	cmd_join_pane_exec(struct cmd *, struct cmdq_item *);
static enum cmd_retval	cmd_join_pane_mouse_update(struct cmdq_item *);
static void		cmd_join_pane_mouse_move(struct client *,
			    struct mouse_event *);

const struct cmd_entry cmd_join_pane_entry = {
	.name = "join-pane",
	.description = "Move a pane into another window.",
	.alias = "joinp",

	.args = { "Abdfhl:p:s:t:vWx:X:y:Y:", 0, 0, NULL },
	.usage = "[-AbdfhvW] [-l size] " CMD_SRCDST_PANE_USAGE " [-x width] "
		 "[-y height] [-X x-position] [-Y y-position]",

	.source = { 's', CMD_FIND_PANE, CMD_FIND_DEFAULT_MARKED },
	.target = { 't', CMD_FIND_PANE, 0 },

	.flags = 0,
	.exec = cmd_join_pane_exec
};

const struct cmd_entry cmd_move_pane_entry = {
	.name = "move-pane",
	.description = "Move a pane or reposition a floating pane.",
	.alias = "movep",

	.args = { "AbdD::fhl:L::MP:R::s:t:U::vWx:X:y:Y:z:", 0, 0, NULL },
	.usage = "[-AbdfhMvW] [-D lines] [-l size] [-L columns] [-P position] "
		 "[-R columns] " CMD_SRCDST_PANE_USAGE " [-U lines] "
		 "[-x width] [-y height] [-X x-position] [-Y y-position] "
		 "[-z z-index]",

	.source = { 's', CMD_FIND_PANE, CMD_FIND_DEFAULT_MARKED },
	.target = { 't', CMD_FIND_PANE, 0 },

	.flags = 0,
	.exec = cmd_join_pane_exec
};

/* Stacking classes, ordered from front to back. */
enum cmd_join_pane_stack_class {
	CMD_JOIN_PANE_MODAL,
	CMD_JOIN_PANE_ALWAYS_ON_TOP,
	CMD_JOIN_PANE_NORMAL
};

/* Get the stacking class of a pane. */
static enum cmd_join_pane_stack_class
cmd_join_pane_stack_class(struct window_pane *wp)
{
	if (wp == wp->window->modal)
		return (CMD_JOIN_PANE_MODAL);
	if (wp->flags & PANE_ALWAYS_ON_TOP)
		return (CMD_JOIN_PANE_ALWAYS_ON_TOP);
	return (CMD_JOIN_PANE_NORMAL);
}

/* Get the floating pane just in front in the same stacking class. */
static struct window_pane *
cmd_join_pane_forward(struct window_pane *wp)
{
	struct window_pane		*owp;
	enum cmd_join_pane_stack_class	 class = cmd_join_pane_stack_class(wp);

	owp = TAILQ_PREV(wp, window_panes_zindex, zentry);
	if (owp != NULL && (!window_pane_is_floating(owp) ||
	    cmd_join_pane_stack_class(owp) != class)) {
		owp = NULL;
	}
	return (owp);
}

/* Get the floating pane just behind in the same stacking class. */
static struct window_pane *
cmd_join_pane_backward(struct window_pane *wp)
{
	struct window_pane		*owp;
	enum cmd_join_pane_stack_class	 class = cmd_join_pane_stack_class(wp);

	owp = TAILQ_NEXT(wp, zentry);
	if (owp != NULL && (!window_pane_is_floating(owp) ||
	    cmd_join_pane_stack_class(owp) != class)) {
		owp = NULL;
	}
	return (owp);
}

/* Reorder a float, or move an unzoomed float to a named position. */
static enum cmd_retval
cmd_join_pane_place(struct cmdq_item *item, struct winlink *wl,
    struct window_pane *wp, const char *position)
{
	struct window		*w = wl->window;
	struct layout_cell	*lc = wp->layout_cell;
	struct window_pane	*owp, *previous;
	int			 wx, wy, px, py, border;
	int			 xoff = lc->g.xoff, yoff = lc->g.yoff;

	previous = TAILQ_PREV(wp, window_panes_zindex, zentry);

	if (strcmp(position, "front") == 0) {
		window_raise_pane(wp);
	} else if (strcmp(position, "back") == 0) {
		window_lower_pane(wp);
	} else if (strcmp(position, "forward") == 0) {
		owp = cmd_join_pane_forward(wp);
		if (owp != NULL) {
			TAILQ_REMOVE(&w->z_index, wp, zentry);
			TAILQ_INSERT_BEFORE(owp, wp, zentry);
		}
	} else if (strcmp(position, "backward") == 0) {
		owp = cmd_join_pane_backward(wp);
		if (owp != NULL) {
			TAILQ_REMOVE(&w->z_index, wp, zentry);
			TAILQ_INSERT_AFTER(&w->z_index, owp, wp, zentry);
		}
	} else if (strcmp(position, "forward-loop") == 0) {
		owp = cmd_join_pane_forward(wp);
		if (owp != NULL) {
			TAILQ_REMOVE(&w->z_index, wp, zentry);
			TAILQ_INSERT_BEFORE(owp, wp, zentry);
		} else
			window_lower_pane(wp);
	} else if (strcmp(position, "backward-loop") == 0) {
		owp = cmd_join_pane_backward(wp);
		if (owp != NULL) {
			TAILQ_REMOVE(&w->z_index, wp, zentry);
			TAILQ_INSERT_AFTER(&w->z_index, owp, wp, zentry);
		} else
			window_raise_pane(wp);
	} else {
		/* Fullscreen panes can be reordered but cannot be moved. */
		if (wp->flags & PANE_ZOOMED) {
			cmdq_error(item, "pane is zoomed");
			return (CMD_RETURN_ERROR);
		}
		wx = w->sx;
		wy = w->sy;
		px = lc->g.sx;
		py = lc->g.sy;
		border = 1;
		if (window_pane_get_pane_lines(wp) == PANE_LINES_NONE)
			border = 0;

		if (strcmp(position, "top-left") == 0) {
			xoff = border;
			yoff = border;
		} else if (strcmp(position, "top-centre") == 0 ||
		    strcmp(position, "top-center") == 0) {
			xoff = (wx - px) / 2;
			yoff = border;
		} else if (strcmp(position, "top-right") == 0) {
			xoff = wx - px - border;
			yoff = border;
		} else if (strcmp(position, "centre-left") == 0 ||
		    strcmp(position, "center-left") == 0) {
			xoff = border;
			yoff = (wy - py) / 2;
		} else if (strcmp(position, "centre") == 0 ||
		    strcmp(position, "center") == 0) {
			xoff = (wx - px) / 2;
			yoff = (wy - py) / 2;
		} else if (strcmp(position, "centre-right") == 0 ||
		    strcmp(position, "center-right") == 0) {
			xoff = wx - px - border;
			yoff = (wy - py) / 2;
		} else if (strcmp(position, "bottom-left") == 0) {
			xoff = border;
			yoff = wy - py - border;
		} else if (strcmp(position, "bottom-centre") == 0 ||
		    strcmp(position, "bottom-center") == 0) {
			xoff = (wx - px) / 2;
			yoff = wy - py - border;
		} else if (strcmp(position, "bottom-right") == 0) {
			xoff = wx - px - border;
			yoff = wy - py - border;
		} else if (strcmp(position, "top-left-centre") == 0 ||
		    strcmp(position, "top-left-center") == 0) {
			xoff = wx / 4 - px / 2;
			yoff = wy / 4 - py / 2;
		} else if (strcmp(position, "top-right-centre") == 0 ||
		    strcmp(position, "top-right-center") == 0) {
			xoff = (3 * wx) / 4 - px / 2;
			yoff = wy / 4 - py / 2;
		} else if (strcmp(position, "bottom-left-centre") == 0 ||
		    strcmp(position, "bottom-left-center") == 0) {
			xoff = wx / 4 - px / 2;
			yoff = (3 * wy) / 4 - py / 2;
		} else if (strcmp(position, "bottom-right-centre") == 0 ||
		    strcmp(position, "bottom-right-center") == 0) {
			xoff = (3 * wx) / 4 - px / 2;
			yoff = (3 * wy) / 4 - py / 2;
		} else {
			cmdq_error(item, "unknown position: %s", position);
			return (CMD_RETURN_ERROR);
		}
	}

	/* Raising or lowering an already positioned pane needs no redraw. */
	if (xoff == lc->g.xoff && yoff == lc->g.yoff &&
	    previous == TAILQ_PREV(wp, window_panes_zindex, zentry)) {
		return (CMD_RETURN_NORMAL);
	}
	if (xoff != lc->g.xoff || yoff != lc->g.yoff) {
		lc->g.xoff = xoff;
		lc->g.yoff = yoff;
		layout_fix_panes(w, NULL);
	}
	window_fix_pane_focus(w);
	redraw_invalidate_scene(w);
	events_fire_window("window-layout-changed", w);
	server_redraw_window(w);

	return (CMD_RETURN_NORMAL);
}

/* Move an unzoomed float by coordinates or directional offsets. */
static enum cmd_retval
cmd_join_pane_move(struct cmdq_item *item, struct args *args,
    struct winlink *wl, struct window_pane *wp)
{
	struct window		*w = wl->window;
	struct layout_cell	*lc = wp->layout_cell;
	const char		*errstr, *argval;
	const char		 flags[] = { 'U', 'D', 'L', 'R' };
	char			*cause = NULL, flag;
	int			 xoff = lc->g.xoff, yoff = lc->g.yoff, adjust;
	u_int			 i;
	enum pane_lines		 lines;

	if (wp->flags & PANE_ZOOMED) {
		cmdq_error(item, "pane is zoomed");
		return (CMD_RETURN_ERROR);
	}
	lines = window_pane_get_pane_lines(wp);

	if (args_has(args, 'X')) {
		xoff = args_percentage_and_expand(args, 'X', -(int)w->sx,
		    w->sx, w->sx, item, &cause);
		if (cause != NULL) {
			cmdq_error(item, "position %s", cause);
			free(cause);
			return (CMD_RETURN_ERROR);
		}
		if (lines != PANE_LINES_NONE)
			xoff += 1;
	}
	if (args_has(args, 'Y')) {
		yoff = args_percentage_and_expand(args, 'Y', -(int)w->sy,
		    w->sy, w->sy, item, &cause);
		if (cause != NULL) {
			cmdq_error(item, "position %s", cause);
			free(cause);
			return (CMD_RETURN_ERROR);
		}
		if (lines != PANE_LINES_NONE)
			yoff += 1;
	}

	for (i = 0; i < nitems(flags); i++) {
		flag = flags[i];
		if (!args_has(args, flag))
			continue;

		argval = args_get(args, flag);
		if (argval == NULL)
			argval = "1";
		adjust = strtonum(argval, INT_MIN, INT_MAX, &errstr);
		if (errstr != NULL) {
			cmdq_error(item, "offset %s", errstr);
			return (CMD_RETURN_ERROR);
		}

		if (flag == 'U')
			yoff -= adjust;
		else if (flag == 'D')
			yoff += adjust;
		else if (flag == 'L')
			xoff -= adjust;
		else
			xoff += adjust;
	}

	if (xoff != lc->g.xoff || yoff != lc->g.yoff) {
		lc->g.xoff = xoff;
		lc->g.yoff = yoff;
		layout_fix_panes(w, NULL);
		events_fire_window("window-layout-changed", w);
		server_redraw_window(w);
	}

	return (CMD_RETURN_NORMAL);
}

static enum cmd_retval
cmd_join_pane_mouse_update(struct cmdq_item *item)
{
	struct cmd_find_state	*target = cmdq_get_target(item);
	struct key_event	*event = cmdq_get_event(item);
	struct client		*c = cmdq_get_client(item);
	struct session		*s = target->s;
	struct winlink		*wl;
	struct window		*w;
	struct window_pane	*wp;

	if (!event->m.valid)
		return (CMD_RETURN_NORMAL);
	wp = cmd_mouse_pane(&event->m, &s, &wl);
	if (wp == NULL || c == NULL || c->session != s)
		return (CMD_RETURN_NORMAL);
	if (!window_pane_is_floating(wp))
		return (CMD_RETURN_NORMAL);

	w = wl->window;
	window_redraw_active_switch(w, wp);
	window_set_active_pane(w, wp, 1);

	c->tty.mouse_drag_update = cmd_join_pane_mouse_move;
	cmd_join_pane_mouse_move(c, &event->m);
	return (CMD_RETURN_NORMAL);
}

static void
cmd_join_pane_mouse_move(struct client *c, struct mouse_event *m)
{
	struct winlink		*wl;
	struct window		*w;
	struct window_pane	*wp;
	struct layout_cell	*lc;
	int			 y, ly, x, lx, oxoff, oyoff, osx, osy;

	wp = cmd_mouse_pane(m, NULL, &wl);
	if (wp == NULL) {
		c->tty.mouse_drag_update = NULL;
		return;
	}
	w = wl->window;
	lc = wp->layout_cell;

	y = m->y + m->oy; x = m->x + m->ox;
	if (m->statusat == 0 && y >= (int)m->statuslines)
		y -= m->statuslines;
	else if (m->statusat > 0 && y >= m->statusat)
		y = m->statusat - 1;
	if (m->sideat == 0 && x >= (int)m->sidewidth)
		x -= m->sidewidth;
	else if (m->sideat > 0 && x >= m->sideat)
		x = m->sideat - 1;
	ly = m->ly + m->oy; lx = m->lx + m->ox;
	if (m->statusat == 0 && ly >= (int)m->statuslines)
		ly -= m->statuslines;
	else if (m->statusat > 0 && ly >= m->statusat)
		ly = m->statusat - 1;
	if (m->sideat == 0 && lx >= (int)m->sidewidth)
		lx -= m->sidewidth;
	else if (m->sideat > 0 && lx >= m->sideat)
		lx = m->sideat - 1;

	if (x != lx || y != ly) {
		oxoff = wp->xoff;
		oyoff = wp->yoff;
		osx = wp->sx;
		osy = wp->sy;

		lc->g.xoff += x - lx;
		lc->g.yoff += y - ly;
		layout_fix_panes(w, NULL);

		window_redraw_floating_pane(wp, oxoff, oyoff, osx, osy);
		server_redraw_window_borders(w);
	}
}

/* Move a floating pane to a pane_z index within its stacking class. */
static enum cmd_retval
cmd_join_pane_zindex(struct cmdq_item *item, struct winlink *wl,
    struct window_pane *wp, const char *s)
{
	struct window			*w = wl->window;
	struct window_pane		*owp, *previous;
	const char			*errstr;
	u_int				 n, z;
	enum cmd_join_pane_stack_class	 class, other_class;

	z = strtonum(s, 0, UINT_MAX, &errstr);
	if (errstr != NULL) {
		cmdq_error(item, "z-index %s", errstr);
		return (CMD_RETURN_ERROR);
	}
	if (window_pane_zindex(wp, &n) == 0 && n == z)
		return (CMD_RETURN_NORMAL);
	previous = TAILQ_PREV(wp, window_panes_zindex, zentry);
	TAILQ_REMOVE(&w->z_index, wp, zentry);

	/* Count visible floats ahead of the insertion point in all classes. */
	class = cmd_join_pane_stack_class(wp);
	n = 0;
	TAILQ_FOREACH(owp, &w->z_index, zentry) {
		other_class = cmd_join_pane_stack_class(owp);
		if (!window_pane_is_floating(owp) || other_class > class)
			break;
		if (other_class == class && n >= z)
			break;
		if (window_pane_is_visible(owp))
			n++;
	}

	if (owp != NULL)
		TAILQ_INSERT_BEFORE(owp, wp, zentry);
	else
		TAILQ_INSERT_TAIL(&w->z_index, wp, zentry);
	if (previous == TAILQ_PREV(wp, window_panes_zindex, zentry))
		return (CMD_RETURN_NORMAL);

	window_fix_pane_focus(w);
	redraw_invalidate_scene(w);
	events_fire_window("window-layout-changed", w);
	server_redraw_window(w);

	return (CMD_RETURN_NORMAL);
}

/* Return a floating pane to its retained place in the tiled layout. */
static enum cmd_retval
cmd_join_pane_tile(struct cmdq_item *item, struct args *args, struct window *w,
    struct window_pane *wp)
{
	struct layout_cell	*lc = wp->layout_cell;

	if (!window_pane_is_floating(wp)) {
		cmdq_error(item, "pane is not floating");
		return (CMD_RETURN_ERROR);
	}

	memcpy(&lc->fg, &lc->g, sizeof lc->fg);

	layout_insert_tile(w, lc);

	if (~wp->flags & PANE_ZOOMED) {
		TAILQ_REMOVE(&w->z_index, wp, zentry);
		TAILQ_INSERT_TAIL(&w->z_index, wp, zentry);
	}

	if (!args_has(args, 'd'))
		window_set_active_pane(w, wp, 1);
	layout_fix_offsets(w);
	layout_fix_panes(w, NULL);
	redraw_invalidate_scene(w);
	events_fire_window("window-layout-changed", w);
	server_redraw_window(w);

	return (CMD_RETURN_NORMAL);
}

static void
cmd_join_pane_move_to_window(struct window_pane *wp, struct window *dst_w)
{
	struct window	*src_w = wp->window;
	struct options	*oo = wp->options;

	layout_remove_pane_cell(wp);
	server_client_remove_pane(wp);
	if (src_w != dst_w)
		window_lost_pane(src_w, wp);
	TAILQ_REMOVE(&src_w->panes, wp, entry);
	TAILQ_REMOVE(&src_w->z_index, wp, zentry);

	wp->window = dst_w;
	options_set_parent(oo, dst_w->options);
	style_set_scrollbar_style_from_option(&wp->scrollbar_style, oo);
	wp->flags |= (PANE_STYLECHANGED|PANE_THEMECHANGED);
}

static enum cmd_retval
cmd_join_pane_float(struct cmdq_item *item, struct args *args,
    struct cmd_find_state *source, struct cmd_find_state *target)
{
	struct cmd_find_state	*current = cmdq_get_current(item);
	struct session		*dst_s = target->s;
	struct winlink		*src_wl = source->wl, *dst_wl = target->wl;
	struct window		*src_w = src_wl->window;
	struct window		*dst_w = dst_wl->window;
	struct window_pane	*src_wp = source->wp, *dst_wp = target->wp;
	struct options		*oo = src_wp->options;
	struct layout_cell	*lc;
	struct layout_geometry	 lg;
	int			 was_zoomed;
	enum pane_lines		 lines;
	char			*cause = NULL;
	int			 src_idx = src_wl->idx, dst_idx = dst_wl->idx;

	if (src_wp == dst_wp) {
		if (window_pane_is_floating(src_wp))
			cmdq_error(item, "pane is already floating");
		else
			cmdq_error(item, "same source and target pane");
		return (CMD_RETURN_ERROR);
	}

	if (options_get_only(oo, "pane-border-lines") != NULL)
		lines = options_get_number(oo, "pane-border-lines");
	else
		lines = window_get_pane_lines(dst_w);

	lg.sx = UINT_MAX;
	lg.sy = UINT_MAX;
	lg.xoff = INT_MAX;
	lg.yoff = INT_MAX;
	if (layout_floating_args_parse(item, args, lines, dst_w, &lg,
	    &cause) != 0) {
		cmdq_error(item, "failed to float pane: %s", cause);
		free(cause);
		return (CMD_RETURN_ERROR);
	}

	was_zoomed = (window_zoomed_pane(dst_w) != NULL);
	if (src_w == dst_w && (src_wp->flags & PANE_ZOOMED))
		window_unzoom_placement(src_wp);
	cmd_join_pane_move_to_window(src_wp, dst_w);
	if (args_has(args, 'A'))
		src_wp->flags |= PANE_ALWAYS_ON_TOP;
	else
		src_wp->flags &= ~PANE_ALWAYS_ON_TOP;

	TAILQ_INSERT_TAIL(&dst_w->panes, src_wp, entry);
	TAILQ_INSERT_TAIL(&dst_w->z_index, src_wp, zentry);
	lc = layout_floating_pane(dst_w, dst_wp, &lg);
	layout_make_leaf(lc, src_wp);
	window_raise_pane(src_wp);
	colour_palette_from_option(&src_wp->palette, oo);
	window_reconcile_panes(dst_w, NULL);
	if (src_w != dst_w && src_w->layout_root != NULL)
		window_reconcile_panes(src_w, NULL);
	window_notify_zoom(dst_w, was_zoomed);

	if (!args_has(args, 'd')) {
		window_set_active_pane(dst_w, src_wp, 1);
		session_select(dst_s, dst_idx);
		cmd_find_from_session(current, dst_s, 0);
	}

	recalculate_sizes();

	if (!args_has(args, 'd'))
		server_redraw_session(dst_s);
	else
		server_status_session(dst_s);

	window_fire_pane_moved(src_wp, src_w, src_idx, dst_w, dst_idx);
	if (window_count_panes(src_w, 1) == 0) {
		server_kill_window(src_w, 1);
	} else if (src_w != dst_w) {
		server_redraw_window(src_w);
		events_fire_window("window-layout-changed", src_w);
	}
	server_redraw_window(dst_w);
	events_fire_window("window-layout-changed", dst_w);

	return (CMD_RETURN_NORMAL);
}

static enum cmd_retval
cmd_join_pane_exec(struct cmd *self, struct cmdq_item *item)
{
	struct args		*args = cmd_get_args(self);
	struct cmd_find_state	*current = cmdq_get_current(item);
	struct cmd_find_state	*target = cmdq_get_target(item);
	struct cmd_find_state	*source = cmdq_get_source(item);
	struct session		*dst_s;
	struct winlink		*src_wl, *dst_wl;
	struct window		*src_w, *dst_w;
	struct window_pane	*src_wp, *dst_wp;
	const char		*s;
	char			*cause = NULL;
	int			 flags = 0, dst_idx;
	struct layout_cell	*lc;
	struct layout_edit	 edit = { 0 };
	struct window		 preview, *layout;
	int			 was_zoomed;
	enum cmd_retval		 retval;

	dst_s = target->s;
	dst_wl = target->wl;
	dst_wp = target->wp;
	dst_w = dst_wl->window;
	dst_idx = dst_wl->idx;

	if (cmd_get_entry(self) == &cmd_move_pane_entry &&
	    !args_has(args, 'W')) {
		if (args_has(args, 'M'))
			return (cmd_join_pane_mouse_update(item));
		if (args_has(args, 'P') ||
		    args_has(args, 'z') ||
		    args_has(args, 'X') ||
		    args_has(args, 'Y') ||
		    args_has(args, 'U') ||
		    args_has(args, 'D') ||
		    args_has(args, 'L') ||
		    args_has(args, 'R')) {
			if (!window_pane_is_floating(dst_wp)) {
				cmdq_error(item, "pane is not floating");
				return (CMD_RETURN_ERROR);
			}
			s = args_get(args, 'P');
			if (s != NULL) {
				retval = cmd_join_pane_place(item, dst_wl,
				    dst_wp, s);
				return (retval);
			}
			s = args_get(args, 'z');
			if (s != NULL) {
				retval = cmd_join_pane_zindex(item, dst_wl,
				    dst_wp, s);
				return (retval);
			}
			retval = cmd_join_pane_move(item, args, dst_wl, dst_wp);
			return (retval);
		}
	}

	src_wl = source->wl;
	src_wp = source->wp;
	src_w = src_wl->window;

	if (src_wp == src_w->modal || dst_wp == dst_w->modal) {
		cmdq_error(item, "pane is modal");
		return (CMD_RETURN_ERROR);
	}

	if (args_has(args, 'W'))
		return (cmd_join_pane_float(item, args, source, target));

	if (src_wp == dst_wp) {
		if (src_wp->flags & PANE_ZOOMED) {
			window_unzoom_pane(src_wp, 1);
			if (!window_pane_is_floating(src_wp))
				return (CMD_RETURN_NORMAL);
		}
		if (window_pane_is_floating(src_wp))
			return (cmd_join_pane_tile(item, args, src_w, src_wp));
		cmdq_error(item, "source and target panes must be different");
		return (CMD_RETURN_ERROR);
	}

	if (args_has(args, 'h'))
		flags |= SPAWN_HORIZONTAL;
	if (args_has(args, 'b'))
		flags |= SPAWN_BEFORE;
	if (args_has(args, 'f'))
		flags |= SPAWN_FULLSIZE;

	/* Prepare the destination split before changing either window. */
	layout = dst_w;
	was_zoomed = (window_zoomed_pane(dst_w) != NULL);
	if ((dst_wp->flags & PANE_ZOOMED) ||
	    (src_w == dst_w && (src_wp->flags & PANE_ZOOMED))) {
		layout_edit_begin(&edit, &preview, dst_w, src_wp, dst_wp);
		layout = &preview;
	}
	lc = layout_get_tiled_cell(item, args, layout, dst_wp, flags, &cause);
	if (layout == &preview) {
		edit.root = preview.layout_root;
		edit.sx = preview.sx;
		edit.sy = preview.sy;
	}
	if (cause != NULL) {
		layout_edit_finish(&edit, dst_w, 0);
		cmdq_error(item, "size or position %s", cause);
		free(cause);
		return (CMD_RETURN_ERROR);
	}
	if (edit.root != NULL) {
		layout_edit_apply(&edit, dst_w);
		layout_edit_finish(&edit, dst_w, 1);
	}

	cmd_join_pane_move_to_window(src_wp, dst_w);
	if (flags & SPAWN_BEFORE) {
		if (flags & SPAWN_FULLSIZE)
			TAILQ_INSERT_HEAD(&dst_w->panes, src_wp, entry);
		else
			TAILQ_INSERT_BEFORE(dst_wp, src_wp, entry);
	} else {
		if (flags & SPAWN_FULLSIZE)
			TAILQ_INSERT_TAIL(&dst_w->panes, src_wp, entry);
		else
			TAILQ_INSERT_AFTER(&dst_w->panes, dst_wp, src_wp, entry);
	}
	TAILQ_INSERT_TAIL(&dst_w->z_index, src_wp, zentry);
	layout_make_leaf(lc, src_wp);
	colour_palette_from_option(&src_wp->palette, src_wp->options);

	if (!args_has(args, 'd') && !window_pane_is_visible(src_wp)) {
		/* Selecting a covered tile reports its own unzoom. */
		window_set_active_pane(dst_w, src_wp, 1);
		was_zoomed = 0;
	} else if (!args_has(args, 'd'))
		window_focus_pane(dst_w, src_wp, 1);
	window_reconcile_panes(dst_w, NULL);
	if (src_w != dst_w && src_w->layout_root != NULL)
		window_reconcile_panes(src_w, NULL);
	window_notify_zoom(dst_w, was_zoomed);
	recalculate_sizes();

	server_redraw_window(src_w);
	server_redraw_window(dst_w);

	if (!args_has(args, 'd')) {
		session_select(dst_s, dst_idx);
		cmd_find_from_session(current, dst_s, 0);
		server_redraw_session(dst_s);
	} else
		server_status_session(dst_s);

	window_fire_pane_moved(src_wp, src_w, src_wl->idx, dst_w, dst_idx);
	if (window_count_panes(src_w, 1) == 0)
		server_kill_window(src_w, 1);
	else
		events_fire_window("window-layout-changed", src_w);
	events_fire_window("window-layout-changed", dst_w);

	return (CMD_RETURN_NORMAL);
}
