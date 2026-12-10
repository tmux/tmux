/* $OpenBSD: cmd-queue.c,v 1.130 2026/12/09 12:05:03 nicm Exp $ */

/*
 * Copyright (c) 2013 Nicholas Marriott <nicholas.marriott@gmail.com>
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

#include <ctype.h>
#include <pwd.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "tmux.h"

/* Command queue item type. */
enum cmdq_type {
	CMDQ_COMMAND,
	CMDQ_CALLBACK,
};

/* State of a command's deferred guard in control mode. */
enum cmdq_guard_state {
	CMDQ_GUARD_NONE,
	CMDQ_GUARD_PENDING,
	CMDQ_GUARD_OPEN,
};

/*
 * One execution of a command sequence. On error, the queue removes later
 * items in the same sequence.
 *
 * Each list appended to the queue uses its first sequence as its root.
 * Commands inserted later inherit the root of the item they follow.
 * The root holds the item on which all its sequences are waiting, if any.
 */
struct cmdq_seq {
	u_int			 references;
	struct cmdq_seq		*root;
	struct cmdq_item	*wait;
};

/* Command queue item. */
struct cmdq_item {
	char			*name;
	struct cmdq_list	*queue;
	struct cmdq_item	*next;
	struct cmdq_item	*hook_after; /* last item before the after hook */

	struct client		*client;
	struct client		*queue_client; /* keeps the queue alive */
	struct client		*target_client;

	enum cmdq_type		 type;
	struct cmdq_seq		*seq;

	u_int			 number;
	time_t			 time;
	enum cmdq_guard_state	 guard;

	int			 flags;

	struct cmdq_state	*state;
	struct cmd_find_state	 source;
	struct cmd_find_state	 target;

	struct cmd_list		*cmdlist;
	struct cmd		*cmd;

	cmdq_cb			 cb;
	void			*data;

	TAILQ_ENTRY(cmdq_item)	 entry;
};
TAILQ_HEAD(cmdq_item_list, cmdq_item);

/*
 * Command queue state. This is the context for commands on the command queue.
 * It holds information about how the commands were fired (the key and flags),
 * any additional formats for the commands, and the current default target.
 * Multiple commands can share the same state and a command may update the
 * default target.
 */
struct cmdq_state {
	int			 references;
	int			 flags;

	struct format_tree	*formats;

	struct key_event	 event;
	struct cmd_find_state	 current;
};

/* Command queue. */
struct cmdq_list {
	struct cmdq_item	*item;
	struct cmdq_item	*waiting;
	struct cmdq_item_list	 list;
};

/* Active dispatch context, restored after nested queue processing. */
static struct cmdq_item *cmdq_active_item;

/* Get command queue name. */
static const char *
cmdq_name(struct client *c)
{
	static char	s[256];

	if (c == NULL)
		return ("<global>");
	if (c->name != NULL)
		xsnprintf(s, sizeof s, "<%s>", c->name);
	else
		xsnprintf(s, sizeof s, "<%p>", c);
	return (s);
}

/* Get command queue from client. */
static struct cmdq_list *
cmdq_get(struct client *c)
{
	static struct cmdq_list *global_queue;

	if (c == NULL) {
		if (global_queue == NULL)
			global_queue = cmdq_new();
		return (global_queue);
	}
	return (c->queue);
}

/* Create a queue. */
struct cmdq_list *
cmdq_new(void)
{
	struct cmdq_list	*queue;

	queue = xcalloc(1, sizeof *queue);
	TAILQ_INIT (&queue->list);
	return (queue);
}

/* Free a queue. */
void
cmdq_free(struct cmdq_list *queue)
{
	if (!TAILQ_EMPTY(&queue->list))
		fatalx("queue not empty");
	free(queue);
}

/* Get item name. */
const char *
cmdq_get_name(struct cmdq_item *item)
{
	return (item->name);
}

/* Get item command. */
struct cmd *
cmdq_get_cmd(struct cmdq_item *item)
{
	return (item->cmd);
}

/* Get item client. */
struct client *
cmdq_get_client(struct cmdq_item *item)
{
	return (item->client);
}

/* Check whether a client owns the queue or executes the item. */
int
cmdq_has_client(struct cmdq_item *item, struct client *c)
{
	return (item->queue_client == c || item->client == c);
}

/* Change a queued item's client without changing its queue. */
void
cmdq_set_client(struct cmdq_item *item, struct client *c)
{
	if (item->client == c)
		return;
	if (c != NULL && c != item->queue_client)
		c->references++;
	if (item->client != NULL && item->client != item->queue_client)
		server_client_unref(item->client);
	item->client = c;
}

/* Get item target client. */
struct client *
cmdq_get_target_client(struct cmdq_item *item)
{
	return (item->target_client);
}

/* Get item state. */
struct cmdq_state *
cmdq_get_state(struct cmdq_item *item)
{
	return (item->state);
}

/* Get item target. */
struct cmd_find_state *
cmdq_get_target(struct cmdq_item *item)
{
	return (&item->target);
}

/* Get item source. */
struct cmd_find_state *
cmdq_get_source(struct cmdq_item *item)
{
	return (&item->source);
}

/* Get state event. */
struct key_event *
cmdq_get_event(struct cmdq_item *item)
{
	return (&item->state->event);
}

/* Get state current target. */
struct cmd_find_state *
cmdq_get_current(struct cmdq_item *item)
{
	return (&item->state->current);
}

/* Get state flags. */
int
cmdq_get_flags(struct cmdq_item *item)
{
	return (item->state->flags);
}

/* Add flags to an item. */
void
cmdq_add_flags(struct cmdq_item *item, int flags)
{
	item->flags |= flags;
}

/* Create a new state. */
struct cmdq_state *
cmdq_new_state(struct cmd_find_state *current, struct key_event *event,
    int flags)
{
	struct cmdq_state	*state;

	state = xcalloc(1, sizeof *state);
	state->references = 1;
	state->flags = flags;

	if (event != NULL)
		memcpy(&state->event, event, sizeof state->event);
	else
		state->event.key = KEYC_NONE;
	if (current != NULL && cmd_find_valid_state(current))
		cmd_find_copy_state(&state->current, current);
	else
		cmd_find_clear_state(&state->current, 0);

	return (state);
}

/* Add a reference to a state. */
struct cmdq_state *
cmdq_link_state(struct cmdq_state *state)
{
	state->references++;
	return (state);
}

/* Make a copy of a state. */
struct cmdq_state *
cmdq_copy_state(struct cmdq_state *state, struct cmd_find_state *current)
{
	if (current != NULL)
		return (cmdq_new_state(current, &state->event, state->flags));
	return (cmdq_new_state(&state->current, &state->event, state->flags));
}

/* Free a state. */
void
cmdq_free_state(struct cmdq_state *state)
{
	if (--state->references != 0)
		return;

	if (state->formats != NULL)
		format_free(state->formats);
	free(state);
}

/* Add a format to command queue. */
void
cmdq_add_format(struct cmdq_state *state, const char *key, const char *fmt, ...)
{
	va_list	 ap;
	char	*value;

	va_start(ap, fmt);
	xvasprintf(&value, fmt, ap);
	va_end(ap);

	if (state->formats == NULL)
		state->formats = format_create(NULL, NULL, FORMAT_NONE, 0);
	format_add(state->formats, key, "%s", value);

	free(value);
}

/* Add formats to command queue. */
void
cmdq_add_formats(struct cmdq_state *state, struct format_tree *ft)
{
	if (state->formats == NULL)
		state->formats = format_create(NULL, NULL, FORMAT_NONE, 0);
	format_merge(state->formats, ft);
}

/* Merge formats from item. */
void
cmdq_merge_formats(struct cmdq_item *item, struct format_tree *ft)
{
	const struct cmd_entry	*entry;

	if (item->cmd != NULL) {
		entry = cmd_get_entry(item->cmd);
		format_add(ft, "command", "%s", entry->name);
	}
	if (item->state->formats != NULL)
		format_merge(ft, item->state->formats);
}

/* Put the items on the queue and assign each one to its sequence. */
static struct cmdq_item *
cmdq_insert(struct client *c, struct cmdq_list *queue, struct cmdq_item *after,
    struct cmdq_item *item)
{
	struct client		*queue_client = c;
	struct cmdq_seq		*seq = NULL, *root = NULL;
	struct cmdq_item	*next;

	if (after != NULL) {
		root = after->seq->root;
		queue_client = after->queue_client;
	}
	do {
		next = item->next;
		item->next = NULL;

		if (seq == NULL ||
		    (item->cmd != NULL &&
		    (cmd_get_flags(item->cmd) & CMD_STARTSEQUENCE))) {
			seq = xcalloc(1, sizeof *seq);
			if (root == NULL)
				root = seq;
			else
				root->references++;
			seq->root = root;
		}
		seq->references++;
		item->seq = seq;

		if (queue_client != NULL)
			queue_client->references++;
		item->queue_client = queue_client;
		if (c != NULL && c != queue_client)
			c->references++;
		item->client = c;

		item->queue = queue;
		if (after == NULL)
			TAILQ_INSERT_TAIL(&queue->list, item, entry);
		else
			TAILQ_INSERT_AFTER(&queue->list, after, item, entry);
		log_debug("%s %s: %s sequence %p", __func__, cmdq_name(c),
		    item->name, seq);

		after = item;
		item = next;
	} while (item != NULL);
	return (after);
}

/* Append items with a new root. */
struct cmdq_item *
cmdq_append(struct client *c, struct cmdq_item *item)
{
	return (cmdq_insert(c, cmdq_get(c), NULL, item));
}

/* Insert items after an existing item and share its root. */
struct cmdq_item *
cmdq_insert_after(struct cmdq_item *after, struct cmdq_item *item)
{
	return (cmdq_insert(after->client, after->queue, after, item));
}

/* Insert work that must finish before the command's after hook fires. */
struct cmdq_item *
cmdq_insert_before_hook(struct cmdq_item *item, struct cmdq_item *after,
    struct cmdq_item *new_item)
{
	item->hook_after = cmdq_insert_after(after, new_item);
	return (item->hook_after);
}

struct cmdq_hook {
	char			*name;
	struct event_payload	*event;
};

/* Check whether either client needed to run this item has disconnected. */
static int
cmdq_client_lost(struct cmdq_item *item)
{
	if (item->client != NULL && (item->client->flags & CLIENT_DEAD))
		return (1);
	return (item->queue_client != NULL &&
	    (item->queue_client->flags & CLIENT_DEAD));
}

/* Fire a hook after its command's queued work has finished. */
static enum cmd_retval
cmdq_fire_hook(struct cmdq_item *item, void *arg)
{
	struct cmdq_hook	*hook = arg;

	if (cmdq_client_lost(item))
		event_payload_free(hook->event);
	else {
		event_payload_set_pointer(hook->event, "_cmdq_item", item,
		    NULL, NULL);
		events_fire(hook->name, hook->event);
	}
	free(hook->name);
	free(hook);
	return (CMD_RETURN_NORMAL);
}

/* Insert a hook. */
void
cmdq_insert_hook(__unused struct session *s, struct cmdq_item *item,
    struct cmd_find_state *current, const char *fmt, ...)
{
	struct cmd			*cmd = item->cmd;
	struct args			*args = cmd_get_args(cmd);
	struct args_entry		*ae;
	struct args_value		*av;
	struct event_payload		*ep;
	struct cmdq_item		*cb;
	struct cmdq_hook		*hook;
	va_list				 ap;
	char				*name, tmp[32], flag, *arguments;
	u_int				 i;
	const char			*value;

	if (item->state->flags & CMDQ_STATE_NOHOOKS)
		return;

	va_start(ap, fmt);
	xvasprintf(&name, fmt, ap);
	va_end(ap);

	ep = event_payload_create();
	if (current != NULL && cmd_find_valid_state(current))
		event_payload_set_target(ep, current);

	arguments = args_print(args);
	event_payload_set_string(ep, "arguments", "%s", arguments);
	free(arguments);

	for (i = 0; i < args_count(args); i++) {
		xsnprintf(tmp, sizeof tmp, "argument_%u", i);
		event_payload_set_string(ep, tmp, "%s", args_string(args, i));
	}
	flag = args_first(args, &ae);
	while (flag != 0) {
		value = args_get(args, flag);
		xsnprintf(tmp, sizeof tmp, "flag_%c", flag);
		if (value == NULL)
			event_payload_set_string(ep, tmp, "1");
		else
			event_payload_set_string(ep, tmp, "%s", value);

		i = 0;
		av = args_first_value(args, flag);
		while (av != NULL) {
			xsnprintf(tmp, sizeof tmp, "flag_%c_%u", flag, i);
			event_payload_set_string(ep, tmp, "%s", av->string);
			i++;
			av = args_next_value(av);
		}

		flag = args_next(&ae);
	}

	if (item->hook_after == NULL) {
		event_payload_set_pointer(ep, "_cmdq_item", item, NULL, NULL);
		events_fire(name, ep);
		free(name);
	} else {
		hook = xmalloc(sizeof *hook);
		hook->name = name;
		hook->event = ep;
		cb = cmdq_get_callback(cmdq_fire_hook, hook);

		/* Keep the originating command and key available to hooks. */
		cmdq_free_state(cb->state);
		cb->state = cmdq_link_state(item->state);
		cb->cmd = cmd;
		cb->cmdlist = item->cmdlist;
		cb->cmdlist->references++;
		cmdq_insert_after(item->hook_after, cb);
	}
}

/* Start a deferred reply. */
static void
cmdq_open_guard(struct cmdq_item *item)
{
	if (item->guard != CMDQ_GUARD_PENDING)
		return;
	item->guard = CMDQ_GUARD_OPEN;
	cmdq_guard(item, "begin", !!(item->state->flags & CMDQ_STATE_CONTROL));
}

/* Finish the reply, starting a block even if the reply is empty. */
static void
cmdq_close_guard(struct cmdq_item *item, const char *guard)
{
	cmdq_open_guard(item);
	cmdq_guard(item, guard, !!(item->state->flags & CMDQ_STATE_CONTROL));
	item->guard = CMDQ_GUARD_NONE;
}

/* Continue processing command queue. */
void
cmdq_continue(struct cmdq_item *item)
{
	struct cmdq_seq	*root = item->seq->root;

	if (item->guard != CMDQ_GUARD_NONE)
		cmdq_close_guard(item, "end");
	if (item->queue->waiting == item)
		item->queue->waiting = NULL;
	if (root->wait == item)
		root->wait = NULL;
	item->flags &= ~CMDQ_WAITING;
}

/* Find the next key behind a prompt that has not been offered. */
static struct cmdq_item *
cmdq_prompt_key(struct cmdq_item *item)
{
	struct cmdq_item	*next;
	int			 flags;

	if (~item->flags & CMDQ_PROMPT)
		return (NULL);
	next = TAILQ_NEXT(item, entry);
	while (next != NULL) {
		if (next->seq->root->wait == NULL) {
			flags = next->flags;
			if (flags & CMDQ_WAITING)
				return (NULL);
			if ((flags & CMDQ_KEY) && (~flags & CMDQ_KEYOFFERED))
				return (next);
		}
		next = TAILQ_NEXT(next, entry);
	}
	return (NULL);
}

/* Offer a key to a prompt if it is waiting. */
static int
cmdq_offer_key(struct cmdq_item *item)
{
	struct cmdq_item	*saved = cmdq_active_item;
	int		 r;

	cmdq_active_item = item;
	if (item->data == NULL)
		r = 1;
	else
		r = server_client_key_prompt(item, item->data);
	cmdq_active_item = saved;
	cmdq_add_flags(item, CMDQ_KEYOFFERED);
	return (r);
}

/* Remove an item. */
static void
cmdq_remove(struct cmdq_item *item)
{
	struct cmdq_seq	*seq = item->seq;
	struct cmdq_seq	*root = seq->root;

	if (--seq->references == 0) {
		if (root != seq && --root->references == 0)
			free(root);
		free(seq);
	}
	if (item->queue_client != NULL)
		server_client_unref(item->queue_client);
	if (item->client != NULL && item->client != item->queue_client)
		server_client_unref(item->client);
	if (item->cmdlist != NULL)
		cmd_list_free(item->cmdlist);
	cmdq_free_state(item->state);

	TAILQ_REMOVE(&item->queue->list, item, entry);

	free(item->name);
	free(item);
}

/* Remove the remaining commands in a failed sequence. */
static void
cmdq_remove_sequence(struct cmdq_item *item)
{
	struct cmdq_item	*this, *next;

	this = TAILQ_NEXT(item, entry);
	while (this != NULL) {
		next = TAILQ_NEXT(this, entry);
		if (this->seq == item->seq)
			cmdq_remove(this);
		this = next;
	}
}

/* Empty command callback. */
static enum cmd_retval
cmdq_empty_command(__unused struct cmdq_item *item, __unused void *data)
{
	return (CMD_RETURN_NORMAL);
}

/* Get a command for the command queue. */
struct cmdq_item *
cmdq_get_command(struct cmd_list *cmdlist, struct cmdq_state *state)
{
	struct cmdq_item	*item, *first = NULL, *last = NULL;
	struct cmd		*cmd;
	const struct cmd_entry	*entry;
	int			 created = 0;

	if ((cmd = cmd_list_first(cmdlist)) == NULL)
		return (cmdq_get_callback(cmdq_empty_command, NULL));

	if (state == NULL) {
		state = cmdq_new_state(NULL, NULL, 0);
		created = 1;
	}

	while (cmd != NULL) {
		entry = cmd_get_entry(cmd);

		item = xcalloc(1, sizeof *item);
		xasprintf(&item->name, "[%s/%p]", entry->name, item);
		item->type = CMDQ_COMMAND;

		item->state = cmdq_link_state(state);

		item->cmdlist = cmdlist;
		item->cmd = cmd;

		cmdlist->references++;

		if (first == NULL)
			first = item;
		if (last != NULL)
			last->next = item;
		last = item;

		cmd = cmd_list_next(cmd);
	}

	if (created)
		cmdq_free_state(state);
	return (first);
}

/* Fill in flag for a command. */
static enum cmd_retval
cmdq_find_flag(struct cmdq_item *item, struct cmd_find_state *fs,
    const struct cmd_entry_flag *flag)
{
	const char	*value;

	if (flag->flag == 0) {
		cmd_find_from_client(fs, item->target_client, 0);
		return (CMD_RETURN_NORMAL);
	}

	value = args_get(cmd_get_args(item->cmd), flag->flag);
	if (cmd_find_target(fs, item, value, flag->type, flag->flags) != 0) {
		cmd_find_clear_state(fs, 0);
		return (CMD_RETURN_ERROR);
	}
	return (CMD_RETURN_NORMAL);
}

/* Add message with command. */
static void
cmdq_add_message(struct cmdq_item *item)
{
	struct client		*c = item->client;
	struct cmdq_state	*state = item->state;
	const char		*key;
	char			*tmp;
	uid_t                    uid;
	struct passwd		*pw;
	char                    *user = NULL;

	tmp = cmd_print(item->cmd);
	if (c != NULL) {
		uid = proc_get_peer_uid(c->peer);
		if (uid != (uid_t)-1 && uid != getuid()) {
			if ((pw = getpwuid(uid)) != NULL)
				xasprintf(&user, "[%s]", pw->pw_name);
			else
				user = xstrdup("[unknown]");
		} else
			user = xstrdup("");
		if (c->session != NULL && state->event.key != KEYC_NONE) {
			key = key_string_lookup_key(state->event.key, 0);
			server_add_message("%s%s key %s: %s", c->name, user,
			    key, tmp);
		} else {
			server_add_message("%s%s command: %s", c->name, user,
			    tmp);
		}
		free(user);
	} else
		server_add_message("command: %s", tmp);
	free(tmp);
}

/* Fire command on command queue. */
static enum cmd_retval
cmdq_fire_command(struct cmdq_item *item)
{
	const char		*name = cmdq_name(item->client);
	struct cmdq_state	*state = item->state;
	struct cmd		*cmd = item->cmd;
	struct args		*args = cmd_get_args(cmd);
	const struct cmd_entry	*entry = cmd_get_entry(cmd);
	struct client		*tc, *saved = item->client;
	enum cmd_retval		 retval;
	struct cmd_find_state	*fsp, fs;
	int			 flags, quiet = 0;
	char			*tmp;

	if (cmdq_client_lost(item))
		return (CMD_RETURN_ERROR);

	if (cfg_finished)
		cmdq_add_message(item);
	if (log_get_level() > 1) {
		tmp = cmd_print(cmd);
		log_debug("%s %s: (%p) %s", __func__, name, item->seq, tmp);
		free(tmp);
	}

	flags = !!(state->flags & CMDQ_STATE_CONTROL);
	if (saved != NULL &&
	    (saved->flags & CLIENT_CONTROL) &&
	    (entry->flags & CMD_DEFERGUARD))
		item->guard = CMDQ_GUARD_PENDING;
	else
		cmdq_guard(item, "begin", flags);

	if (flags &&
	    saved != NULL &&
	    (saved->flags & CLIENT_READONLY) &&
	    (~entry->flags & CMD_READONLY)) {
		cmdq_error(item, "client is read-only");
		retval = CMD_RETURN_ERROR;
		goto out;
	}

	if (item->client == NULL)
		item->client = cmd_find_client(item, NULL, 1);

	if (entry->flags & CMD_CLIENT_CANFAIL)
		quiet = 1;
	if (entry->flags & CMD_CLIENT_CFLAG) {
		tc = cmd_find_client(item, args_get(args, 'c'), quiet);
		if (tc == NULL && !quiet) {
			retval = CMD_RETURN_ERROR;
			goto out;
		}
	} else if (entry->flags & CMD_CLIENT_TFLAG) {
		tc = cmd_find_client(item, args_get(args, 't'), quiet);
		if (tc == NULL && !quiet) {
			retval = CMD_RETURN_ERROR;
			goto out;
		}
	} else
		tc = cmd_find_client(item, NULL, 1);
	item->target_client = tc;

	retval = cmdq_find_flag(item, &item->source, &entry->source);
	if (retval == CMD_RETURN_ERROR)
		goto out;
	retval = cmdq_find_flag(item, &item->target, &entry->target);
	if (retval == CMD_RETURN_ERROR)
		goto out;

	retval = entry->exec(cmd, item);
	if (retval == CMD_RETURN_ERROR)
		goto out;

	if (entry->flags & CMD_AFTERHOOK) {
		if (cmd_find_valid_state(&item->target))
			fsp = &item->target;
		else if (cmd_find_valid_state(&item->state->current))
			fsp = &item->state->current;
		else if (cmd_find_from_client(&fs, item->client, 0) == 0)
			fsp = &fs;
		else
			goto out;
		cmdq_insert_hook(fsp->s, item, fsp, "after-%s", entry->name);
	}

out:
	item->client = saved;

	/*
	 * Defer the reply until the command completes so pane output and
	 * notifications can reach the client during the wait.
	 */
	if (CMD_RETURN_IS_WAIT(retval) && item->guard == CMDQ_GUARD_PENDING)
		return (retval);

	if (retval == CMD_RETURN_ERROR) {
		fsp = NULL;
		if (cmd_find_valid_state(&item->target))
			fsp = &item->target;
		else if (cmd_find_valid_state(&item->state->current))
			fsp = &item->state->current;
		else if (cmd_find_from_client(&fs, item->client, 0) == 0)
			fsp = &fs;
		cmdq_insert_hook(fsp != NULL ? fsp->s : NULL, item, fsp,
		    "command-error");
		cmdq_close_guard(item, "error");
	} else
		cmdq_close_guard(item, "end");
	return (retval);
}

/* Get a callback for the command queue. */
struct cmdq_item *
cmdq_get_callback1(const char *name, cmdq_cb cb, void *data)
{
	struct cmdq_item	*item;

	item = xcalloc(1, sizeof *item);
	xasprintf(&item->name, "[%s/%p]", name, item);
	item->type = CMDQ_CALLBACK;

	item->state = cmdq_new_state(NULL, NULL, 0);

	item->cb = cb;
	item->data = data;

	return (item);
}

/* Generic error callback. */
static enum cmd_retval
cmdq_error_callback(struct cmdq_item *item, void *data)
{
	char	*error = data;

	cmdq_error(item, "%s", error);
	free(error);

	return (CMD_RETURN_NORMAL);
}

/* Get an error callback for the command queue. */
struct cmdq_item *
cmdq_get_error(const char *error)
{
	return (cmdq_get_callback(cmdq_error_callback, xstrdup(error)));
}

/* Fire callback on callback queue. */
static enum cmd_retval
cmdq_fire_callback(struct cmdq_item *item)
{
	return (item->cb(item, item->data));
}

/*
 * Return the item blocking the queue, or the first item whose root has
 * no deferred wait.
 */
static struct cmdq_item *
cmdq_next_item(struct cmdq_list *queue)
{
	struct cmdq_item	*item;

	if (queue->waiting != NULL)
		return (queue->waiting);
	TAILQ_FOREACH(item, &queue->list, entry) {
		if (item->seq->root->wait == NULL)
			return (item);
	}
	return (NULL);
}

/* Process next item on command queue. */
u_int
cmdq_next(struct client *c)
{
	struct cmdq_list	*queue = cmdq_get(c);
	const char		*name = cmdq_name(c);
	struct cmdq_item	*item, *next, *saved;
	enum cmd_retval		 retval;
	u_int			 items = 0;
	static u_int		 number;

	if (TAILQ_EMPTY(&queue->list)) {
		log_debug("%s %s: empty", __func__, name);
		return (0);
	}

	log_debug("%s %s: enter", __func__, name);
	for (;;) {
		queue->item = item = cmdq_next_item(queue);
		if (item == NULL)
			break;

		/*
		 * Waiting prompts can consume queued keys; unconsumed keys keep
		 * their place. Other waits need an external event to continue.
		 */
		if (item->flags & CMDQ_WAITING) {
			next = cmdq_prompt_key(item);
			if (next == NULL)
				goto waiting;
			if (cmdq_offer_key(next) != 0)
				continue;
			item = queue->item = next;
		}
		log_debug("%s %s: %s (%d), flags %x", __func__, name,
		    item->name, item->type, item->flags);

		/*
		 * Items are only fired once, once the fired flag is set, a
		 * waiting flag can only be cleared by an external event.
		 */
		if (~item->flags & CMDQ_FIRED) {
			item->time = time(NULL);
			item->number = ++number;

			/* Preserve the outer item if dispatch recurses. */
			saved = cmdq_active_item;
			cmdq_active_item = item;
			switch (item->type) {
			case CMDQ_COMMAND:
				retval = cmdq_fire_command(item);

				if (retval == CMD_RETURN_ERROR)
					cmdq_remove_sequence(item);
				break;
			case CMDQ_CALLBACK:
				retval = cmdq_fire_callback(item);
				break;
			default:
				retval = CMD_RETURN_ERROR;
				break;
			}
			cmdq_active_item = saved;
			item->flags |= CMDQ_FIRED;

			if (CMD_RETURN_IS_WAIT(retval)) {
				item->flags |= CMDQ_WAITING;
				if (retval == CMD_RETURN_WAIT ||
				    c == NULL ||
				    c->session == NULL ||
				    (c->flags & CLIENT_CONTROL)) {
					queue->waiting = item;
					goto waiting;
				}
				item->seq->root->wait = item;
				items++;
				continue;
			}
			items++;
		}
		cmdq_remove(item);
	}
	queue->item = NULL;

	log_debug("%s %s: exit", __func__, name);
	return (items);

waiting:
	log_debug("%s %s: exit (wait)", __func__, name);
	return (items);
}

/* Get the item being dispatched, regardless of which client owns its queue. */
struct cmdq_item *
cmdq_active(void)
{
	return (cmdq_active_item);
}

/* Get running item if any. */
struct cmdq_item *
cmdq_running(struct client *c)
{
	struct cmdq_list	*queue = cmdq_get(c);

	if (queue->item == NULL)
		return (NULL);
	if (queue->item->flags & CMDQ_WAITING)
		return (NULL);
	return (queue->item);
}

/* Print a guard line. */
void
cmdq_guard(struct cmdq_item *item, const char *guard, int flags)
{
	struct client	*c = item->client;
	long		 t = item->time;
	u_int		 number = item->number;

	if (c != NULL && (c->flags & CLIENT_CONTROL))
		control_write_guard(c, guard, t, number, flags);
}

/* Show message from command. */
void
cmdq_print_data(struct cmdq_item *item, struct evbuffer *evb)
{
	cmdq_open_guard(item);
	server_client_print(item->client, 1, evb);
}

/* Show message from command. */
void
cmdq_print(struct cmdq_item *item, const char *fmt, ...)
{
	va_list		 ap;
	struct evbuffer	*evb;

	evb = evbuffer_new();
	if (evb == NULL)
		fatalx("out of memory");

	va_start(ap, fmt);
	evbuffer_add_vprintf(evb, fmt, ap);
	va_end(ap);

	cmdq_print_data(item, evb);
	evbuffer_free(evb);
}

/* Show error from command. */
void
cmdq_error(struct cmdq_item *item, const char *fmt, ...)
{
	struct client	*c = item->client;
	struct cmd	*cmd = item->cmd;
	va_list		 ap;
	char		*msg, *tmp;
	const char	*file;
	u_int		 line;

	va_start(ap, fmt);
	xvasprintf(&msg, fmt, ap);
	va_end(ap);

	log_debug("%s: %s", __func__, msg);

	cmdq_open_guard(item);
	if (c == NULL) {
		cmd_get_source(cmd, &file, &line);
		if (!cfg_finished) {
			if (file != NULL)
				cfg_add_cause("%s:%u: %s", file, line, msg);
			else
				cfg_add_cause("%s", msg);
		} else {
			if (file != NULL) {
				server_add_message("message: %s:%u: %s", file,
				    line, msg);
			} else
				server_add_message("message: %s", msg);
		}
	} else if (c->session == NULL || (c->flags & CLIENT_CONTROL)) {
		server_add_message("%s message: %s", c->name, msg);
		if (~c->flags & CLIENT_UTF8) {
			tmp = msg;
			msg = utf8_sanitize(tmp);
			free(tmp);
		}
		if (c->flags & CLIENT_CONTROL)
			control_write(c, "%s", msg);
		else
			file_error(c, "%s\n", msg);
		c->retval = 1;
	} else {
		*msg = toupper((u_char) *msg);
		status_message_set(c, -1, 1, 0, 0, "%s", msg);
	}

	free(msg);
}
