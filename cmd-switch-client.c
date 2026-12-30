/* $OpenBSD: cmd-switch-client.c,v 1.80 2026/12/28 10:26:17 nicm Exp $ */

/*
 * Copyright (c) 2007 Nicholas Marriott <nicholas.marriott@gmail.com>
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
 * Switch client to a different session.
 */

static enum cmd_retval	cmd_switch_client_exec(struct cmd *,
			    struct cmdq_item *);

const struct cmd_entry cmd_switch_client_entry = {
	.name = "switch-client",
	.description = "Switch a client to another session.",
	.alias = "switchc",

	.args = { "c:EFlnO:pt:rT:Z", 0, 0, NULL },
	.usage = "[-ElnprZ] [-c target-client] [-t target-session] "
		 "[-T key-table] [-O order]",

	/* -t is special */

	.flags = CMD_READONLY|CMD_CLIENT_CFLAG,
	.exec = cmd_switch_client_exec
};

static enum cmd_retval
cmd_switch_client_exec(struct cmd *self, struct cmdq_item *item)
{
	struct args		*args = cmd_get_args(self);
	struct cmd_find_state	*current = cmdq_get_current(item);
	struct cmd_find_state	 target;
	const char		*tflag = args_get(args, 't');
	enum cmd_find_type	 type;
	int			 flags, visible, window_target;
	int			 Zflag = args_has(args, 'Z');
	struct client		*c = cmdq_get_client(item);
	struct client		*tc = cmdq_get_target_client(item);
	struct session		*s;
	struct winlink		*wl, *current_wl;
	struct window		*w;
	struct window_pane	*wp, *zwp = NULL;
	const char		*tablename;
	struct sort_criteria	 sort_crit;
	uid_t			 uid;

	if (c != NULL && (c->flags & CLIENT_READONLY) && c != tc) {
		cmdq_error(item, "client is read-only");
		return (CMD_RETURN_ERROR);
	}

	window_target = 0;
	if (tflag != NULL) {
		if (tflag[strcspn(tflag, ":.%")] != '\0' ||
		    strcmp(tflag, "=") == 0)
			window_target = 1;
	}
	if (window_target) {
		type = CMD_FIND_PANE;
		flags = 0;
	} else {
		type = CMD_FIND_SESSION;
		flags = CMD_FIND_PREFER_UNATTACHED;
	}
	if (cmd_find_target(&target, item, tflag, type, flags) != 0)
		return (CMD_RETURN_ERROR);
	s = target.s;
	wl = target.wl;
	wp = target.wp;

	if (c != NULL && (c->flags & CLIENT_READONLY) &&
	    (wl != s->curw || (wp != NULL && wp != wp->window->active))) {
		cmdq_error(item, "client is read-only");
		return (CMD_RETURN_ERROR);
	}

	if (args_has(args, 'r')) {
		if (tc->flags & CLIENT_READONLY) {
			uid = proc_get_peer_uid(c->peer);
			if (uid != getuid()) {
				cmdq_error(item, "client is read-only");
				return (CMD_RETURN_ERROR);
			}
		}
		if (tc->flags & CLIENT_READONLY)
			tc->flags &= ~(CLIENT_READONLY|CLIENT_IGNORESIZE);
		else
			tc->flags |= (CLIENT_READONLY|CLIENT_IGNORESIZE);
	}

	tablename = args_get(args, 'T');
	if (tablename != NULL) {
		if (key_bindings_get_table(tablename, 0) == NULL) {
			cmdq_error(item, "table %s doesn't exist", tablename);
			return (CMD_RETURN_ERROR);
		}
		server_client_set_key_table(tc, tablename);
		return (CMD_RETURN_NORMAL);
	}

	sort_crit.order = sort_order_from_string(args_get(args, 'O'));
	if (sort_crit.order == SORT_END && args_has(args, 'O')) {
		cmdq_error(item, "invalid sort order");
		return (CMD_RETURN_ERROR);
	}
	sort_crit.reversed = args_has(args, 'r');

	if (args_has(args, 'n')) {
		s = session_next_session(tc->session, &sort_crit);
		if (s == NULL) {
			cmdq_error(item, "can't find next session");
			return (CMD_RETURN_ERROR);
		}
	} else if (args_has(args, 'p')) {
		s = session_previous_session(tc->session, &sort_crit);
		if (s == NULL) {
			cmdq_error(item, "can't find previous session");
			return (CMD_RETURN_ERROR);
		}
	} else if (args_has(args, 'l')) {
		if (tc->last_session != NULL && session_alive(tc->last_session))
			s = tc->last_session;
		else
			s = NULL;
		if (s == NULL) {
			cmdq_error(item, "can't find last session");
			return (CMD_RETURN_ERROR);
		}
	} else {
		if (cmdq_get_client(item) == NULL)
			return (CMD_RETURN_NORMAL);
		if (window_target && wl != NULL && wp != NULL &&
		    wp != wl->window->active) {
			w = wl->window;
			if (w->modal != NULL && wp != w->modal)
				visible = 1;
			else
				visible = window_pane_is_visible(wp);
			if (!visible && Zflag && (~wp->flags & PANE_ZOOMED))
				zwp = window_zoomed_pane(w);
			window_redraw_active_switch(w, wp, 1);
			if (zwp != NULL) {
				window_zoom_move(zwp, wp);
				server_redraw_window(w);
			}
			window_set_active_pane(w, wp, 1);
		}
		if (window_target && wl != NULL) {
			active_select_window(tc, s, wl);
			if (active_is_local_window(tc, s)) {
				current_wl = active_get_effective_winlink(tc, s);
				cmd_find_from_winlink(current, current_wl, 0);
			} else
				cmd_find_from_session(current, s, 0);
		}
	}

	if (!args_has(args, 'E') && (~tc->flags & CLIENT_READONLY))
		environ_update(s->options, tc->environ, s->environ);

	server_client_set_session(tc, s);
	if (~cmdq_get_flags(item) & CMDQ_STATE_REPEAT)
		server_client_set_key_table(tc, NULL);

	return (CMD_RETURN_NORMAL);
}
