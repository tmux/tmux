/* $OpenBSD: cmd-confirm-before.c,v 1.65 2026/12/04 13:17:03 nicm Exp $ */

/*
 * Copyright (c) 2009 Tiago Cunha <me@tiagocunha.org>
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
#include <stdlib.h>
#include <string.h>

#include "tmux.h"

/*
 * Asks for confirmation before executing a command.
 */

static enum args_parse_type	cmd_confirm_before_args_parse(struct args *,
				    u_int, char **);
static enum cmd_retval		cmd_confirm_before_exec(struct cmd *,
				    struct cmdq_item *);

static enum prompt_result cmd_confirm_before_callback(struct client *, void *,
		    const char *, enum prompt_key_result);
static void	cmd_confirm_before_free(void *);

const struct cmd_entry cmd_confirm_before_entry = {
	.name = "confirm-before",
	.description = "Ask for confirmation before a command.",
	.alias = "confirm",

	.args = { "bc:p:t:y", 1, 1, cmd_confirm_before_args_parse },
	.usage = "[-by] [-c confirm-key] [-p prompt] " CMD_TARGET_CLIENT_USAGE
		 " command",

	.flags = CMD_CLIENT_TFLAG,
	.exec = cmd_confirm_before_exec
};

struct cmd_confirm_before_data {
	struct cmdq_item	*item;
	struct cmd_parse_tree	*tree;
	u_char			 confirm_key;
	int			 default_yes;
};

static enum args_parse_type
cmd_confirm_before_args_parse(__unused struct args *args, __unused u_int idx,
    __unused char **cause)
{
	return (ARGS_PARSE_COMMANDS_OR_STRING);
}

static enum cmd_retval
cmd_confirm_before_exec(struct cmd *self, struct cmdq_item *item)
{
	struct args			*args = cmd_get_args(self);
	struct cmd_confirm_before_data	*cdata;
	struct client			*tc = cmdq_get_target_client(item);
	struct cmd_find_state		*target = cmdq_get_target(item);
	struct cmd_parse_node		*root;
	char				*new_prompt, *cause = NULL;
	const char			*confirm_key, *prompt, *cmd;
	int				 wait = !args_has(args, 'b'), n;

	cdata = xcalloc(1, sizeof *cdata);
	cdata->tree = args_to_commands(self, item, 0, NULL, 1, &cause);
	if (cdata->tree == NULL) {
		cmdq_error(item, "%s", cause);
		free(cause);
		free(cdata);
		return (CMD_RETURN_ERROR);
	}

	cdata->default_yes = args_has(args, 'y');
	if ((confirm_key = args_get(args, 'c')) != NULL) {
		if (confirm_key[0] > 31 &&
		    confirm_key[0] < 127 &&
		    confirm_key[1] == '\0')
			cdata->confirm_key = confirm_key[0];
		else {
			cmdq_error(item, "invalid confirm key");
			cmd_confirm_before_free(cdata);
			return (CMD_RETURN_ERROR);
		}
	}
	else
		cdata->confirm_key = 'y';

	root = cmd_parse_root(cdata->tree);
	if ((prompt = args_get(args, 'p')) != NULL)
		xasprintf(&new_prompt, "%s ", prompt);
	else if (cmd_parse_node_first_child(root) == NULL)
		xasprintf(&new_prompt, "Confirm? (%c/n) ", cdata->confirm_key);
	else {
		cmd = args_string(args, 0);
		n = strcspn(cmd, " ,");
		xasprintf(&new_prompt, "Confirm '%.*s'? (%c/n) ", n, cmd,
		    cdata->confirm_key);
	}

	if (wait)
		cdata->item = item;
	status_prompt_set(tc, target, new_prompt, NULL,
	    cmd_confirm_before_callback, cmd_confirm_before_free, cdata,
	    PROMPT_SINGLE, PROMPT_TYPE_COMMAND);
	free(new_prompt);

	if (!wait)
		return (CMD_RETURN_NORMAL);
	cmdq_add_flags(item, CMDQ_PROMPT);
	return (CMD_RETURN_WAIT);
}

static void
cmd_confirm_before_finish(struct cmd_confirm_before_data *cdata, int retcode)
{
	struct cmdq_item	*item = cdata->item;
	struct client		*c;

	if (item == NULL)
		return;
	cdata->item = NULL;

	c = cmdq_get_client(item);
	if (c != NULL && c->session == NULL)
		c->retval = retcode;
	cmdq_continue(item);
}

static enum prompt_result
cmd_confirm_before_callback(struct client *c, void *data, const char *s,
    __unused enum prompt_key_result key)
{
	struct cmd_confirm_before_data	*cdata = data;
	struct cmdq_item		*item = cdata->item, *new_item;
	struct cmdq_state		*cs;
	int				 retcode = 1;

	if (c->flags & CLIENT_DEAD)
		goto out;

	if (s == NULL)
		goto out;
	if (s[0] != cdata->confirm_key && (s[0] != '\r' || !cdata->default_yes))
		goto out;
	retcode = 0;

	if (item == NULL) {
		new_item = cmd_invoke_get(cdata->tree, NULL, NULL);
		cmdq_append(c, new_item);
	} else {
		cs = cmdq_get_state(item);
		new_item = cmd_invoke_get(cdata->tree, cs, NULL);
		cmdq_insert_after(item, new_item);
	}

out:
	cmd_confirm_before_finish(cdata, retcode);
	return (PROMPT_CLOSE);
}

static void
cmd_confirm_before_free(void *data)
{
	struct cmd_confirm_before_data	*cdata = data;

	cmd_confirm_before_finish(cdata, 1);
	cmd_parse_free(cdata->tree);
	free(cdata);
}
