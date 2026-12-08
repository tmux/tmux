/*
 * Copyright (c) 2026 Aditya Merchant <adityamerchant08@gmail.com>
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
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * The terminfo interface tmux uses, for native Windows, where there is no
 * terminfo database. This file is plain C with no Windows calls so that it
 * can be tested anywhere.
 *
 * A Windows console program never writes to the terminal emulator itself.
 * What it writes is read by the console host (conhost), which is the same
 * program whatever terminal is on the other side of it. So there is exactly
 * one terminal to describe and no use for a database: whatever TERM says,
 * setupterm() gives the description below. It is the xterm-256color entry
 * from ncurses 6.6, limited to the capabilities tmux reads, which is what
 * Windows Terminal and the console host set out to be compatible with.
 *
 * One thing does depend on TERM. A client in a pane of another tmux is
 * typed at by that tmux, which the console host passes on as it is, and
 * tmux sends two keys otherwise than xterm does.
 */

struct win32_terminal;
typedef struct win32_terminal TERMINAL;

TERMINAL	*cur_term;

int		 setupterm(char *, int, int *);
int		 del_curterm(TERMINAL *);
char		*tigetstr(char *);
int		 tigetnum(char *);
int		 tigetflag(char *);
char		*tiparm_s(int, int, const char *, ...);

/* Flags have an empty value and numbers are given as strings. */
static const struct {
	const char	*name;
	const char	*value;
} win32_term_table[] = {
	{ "AX", "" },
	{ "Cr", "\033]112\007" },
	{ "Cs", "\033]12;%p1%s\007" },
	{ "E3", "\033[3J" },
	{ "Ms", "\033]52;%p1%s;%p2%s\007" },
	{ "Se", "\033[2 q" },
	{ "Ss", "\033[%p1%d q" },
	{ "XT", "" },
	{ "acsc", "``aaffggiijjkkllmmnnooppqqrrssttuuvvwwxxyyzz{{||}}~~" },
	{ "am", "" },
	{ "bce", "" },
	{ "bel", "\007" },
	{ "blink", "\033[5m" },
	{ "bold", "\033[1m" },
	{ "civis", "\033[?25l" },
	{ "clear", "\033[H\033[2J" },
	{ "cnorm", "\033[?12l\033[?25h" },
	{ "colors", "256" },
	{ "csr", "\033[%i%p1%d;%p2%dr" },
	{ "cub", "\033[%p1%dD" },
	{ "cub1", "\010" },
	{ "cud", "\033[%p1%dB" },
	{ "cud1", "\012" },
	{ "cuf", "\033[%p1%dC" },
	{ "cuf1", "\033[C" },
	{ "cup", "\033[%i%p1%d;%p2%dH" },
	{ "cuu", "\033[%p1%dA" },
	{ "cuu1", "\033[A" },
	{ "cvvis", "\033[?12;25h" },
	{ "dch", "\033[%p1%dP" },
	{ "dch1", "\033[P" },
	{ "dim", "\033[2m" },
	{ "dl", "\033[%p1%dM" },
	{ "dl1", "\033[M" },
	{ "ech", "\033[%p1%dX" },
	{ "ed", "\033[J" },
	{ "el", "\033[K" },
	{ "el1", "\033[1K" },
	{ "home", "\033[H" },
	{ "hpa", "\033[%i%p1%dG" },
	{ "ich", "\033[%p1%d@" },
	{ "il", "\033[%p1%dL" },
	{ "il1", "\033[L" },
	{ "ind", "\012" },
	{ "indn", "\033[%p1%dS" },
	{ "invis", "\033[8m" },
	{ "kDC", "\033[3;2~" },
	{ "kDC3", "\033[3;3~" },
	{ "kDC4", "\033[3;4~" },
	{ "kDC5", "\033[3;5~" },
	{ "kDC6", "\033[3;6~" },
	{ "kDC7", "\033[3;7~" },
	{ "kDN", "\033[1;2B" },
	{ "kDN3", "\033[1;3B" },
	{ "kDN4", "\033[1;4B" },
	{ "kDN5", "\033[1;5B" },
	{ "kDN6", "\033[1;6B" },
	{ "kDN7", "\033[1;7B" },
	{ "kEND", "\033[1;2F" },
	{ "kEND3", "\033[1;3F" },
	{ "kEND4", "\033[1;4F" },
	{ "kEND5", "\033[1;5F" },
	{ "kEND6", "\033[1;6F" },
	{ "kEND7", "\033[1;7F" },
	{ "kHOM", "\033[1;2H" },
	{ "kHOM3", "\033[1;3H" },
	{ "kHOM4", "\033[1;4H" },
	{ "kHOM5", "\033[1;5H" },
	{ "kHOM6", "\033[1;6H" },
	{ "kHOM7", "\033[1;7H" },
	{ "kIC", "\033[2;2~" },
	{ "kIC3", "\033[2;3~" },
	{ "kIC4", "\033[2;4~" },
	{ "kIC5", "\033[2;5~" },
	{ "kIC6", "\033[2;6~" },
	{ "kIC7", "\033[2;7~" },
	{ "kLFT", "\033[1;2D" },
	{ "kLFT3", "\033[1;3D" },
	{ "kLFT4", "\033[1;4D" },
	{ "kLFT5", "\033[1;5D" },
	{ "kLFT6", "\033[1;6D" },
	{ "kLFT7", "\033[1;7D" },
	{ "kNXT", "\033[6;2~" },
	{ "kNXT3", "\033[6;3~" },
	{ "kNXT4", "\033[6;4~" },
	{ "kNXT5", "\033[6;5~" },
	{ "kNXT6", "\033[6;6~" },
	{ "kNXT7", "\033[6;7~" },
	{ "kPRV", "\033[5;2~" },
	{ "kPRV3", "\033[5;3~" },
	{ "kPRV4", "\033[5;4~" },
	{ "kPRV5", "\033[5;5~" },
	{ "kPRV6", "\033[5;6~" },
	{ "kPRV7", "\033[5;7~" },
	{ "kRIT", "\033[1;2C" },
	{ "kRIT3", "\033[1;3C" },
	{ "kRIT4", "\033[1;4C" },
	{ "kRIT5", "\033[1;5C" },
	{ "kRIT6", "\033[1;6C" },
	{ "kRIT7", "\033[1;7C" },
	{ "kUP", "\033[1;2A" },
	{ "kUP3", "\033[1;3A" },
	{ "kUP4", "\033[1;4A" },
	{ "kUP5", "\033[1;5A" },
	{ "kUP6", "\033[1;6A" },
	{ "kUP7", "\033[1;7A" },
	{ "kcbt", "\033[Z" },
	{ "kcub1", "\033OD" },
	{ "kcud1", "\033OB" },
	{ "kcuf1", "\033OC" },
	{ "kcuu1", "\033OA" },
	{ "kdch1", "\033[3~" },
	{ "kend", "\033OF" },
	{ "kf1", "\033OP" },
	{ "kf10", "\033[21~" },
	{ "kf11", "\033[23~" },
	{ "kf12", "\033[24~" },
	{ "kf13", "\033[1;2P" },
	{ "kf14", "\033[1;2Q" },
	{ "kf15", "\033[1;2R" },
	{ "kf16", "\033[1;2S" },
	{ "kf17", "\033[15;2~" },
	{ "kf18", "\033[17;2~" },
	{ "kf19", "\033[18;2~" },
	{ "kf2", "\033OQ" },
	{ "kf20", "\033[19;2~" },
	{ "kf21", "\033[20;2~" },
	{ "kf22", "\033[21;2~" },
	{ "kf23", "\033[23;2~" },
	{ "kf24", "\033[24;2~" },
	{ "kf25", "\033[1;5P" },
	{ "kf26", "\033[1;5Q" },
	{ "kf27", "\033[1;5R" },
	{ "kf28", "\033[1;5S" },
	{ "kf29", "\033[15;5~" },
	{ "kf3", "\033OR" },
	{ "kf30", "\033[17;5~" },
	{ "kf31", "\033[18;5~" },
	{ "kf32", "\033[19;5~" },
	{ "kf33", "\033[20;5~" },
	{ "kf34", "\033[21;5~" },
	{ "kf35", "\033[23;5~" },
	{ "kf36", "\033[24;5~" },
	{ "kf37", "\033[1;6P" },
	{ "kf38", "\033[1;6Q" },
	{ "kf39", "\033[1;6R" },
	{ "kf4", "\033OS" },
	{ "kf40", "\033[1;6S" },
	{ "kf41", "\033[15;6~" },
	{ "kf42", "\033[17;6~" },
	{ "kf43", "\033[18;6~" },
	{ "kf44", "\033[19;6~" },
	{ "kf45", "\033[20;6~" },
	{ "kf46", "\033[21;6~" },
	{ "kf47", "\033[23;6~" },
	{ "kf48", "\033[24;6~" },
	{ "kf49", "\033[1;3P" },
	{ "kf5", "\033[15~" },
	{ "kf50", "\033[1;3Q" },
	{ "kf51", "\033[1;3R" },
	{ "kf52", "\033[1;3S" },
	{ "kf53", "\033[15;3~" },
	{ "kf54", "\033[17;3~" },
	{ "kf55", "\033[18;3~" },
	{ "kf56", "\033[19;3~" },
	{ "kf57", "\033[20;3~" },
	{ "kf58", "\033[21;3~" },
	{ "kf59", "\033[23;3~" },
	{ "kf6", "\033[17~" },
	{ "kf60", "\033[24;3~" },
	{ "kf61", "\033[1;4P" },
	{ "kf62", "\033[1;4Q" },
	{ "kf63", "\033[1;4R" },
	{ "kf7", "\033[18~" },
	{ "kf8", "\033[19~" },
	{ "kf9", "\033[20~" },
	{ "khome", "\033OH" },
	{ "kich1", "\033[2~" },
	{ "kind", "\033[1;2B" },
	{ "kmous", "\033[<" },
	{ "knp", "\033[6~" },
	{ "kpp", "\033[5~" },
	{ "kri", "\033[1;2A" },
	{ "op", "\033[39;49m" },
	{ "rep", "%p1%c\033[%p2%{1}%-%db" },
	{ "rev", "\033[7m" },
	{ "ri", "\033M" },
	{ "rin", "\033[%p1%dT" },
	{ "rmacs", "\033(B" },
	{ "rmcup", "\033[?1049l\033[23;0;0t" },
	{ "rmkx", "\033[?1l\033>" },
	{ "setab",
	    "\033[%?%p1%{8}%<%t4%p1%d%e%p1%{16}%<%t10%p1%{8}%-%d%e48;5;"
	    "%p1%d%;m" },
	{ "setaf",
	    "\033[%?%p1%{8}%<%t3%p1%d%e%p1%{16}%<%t9%p1%{8}%-%d%e38;5;%"
	    "p1%d%;m" },
	{ "sgr0", "\033(B\033[m" },
	{ "sitm", "\033[3m" },
	{ "smacs", "\033(0" },
	{ "smcup", "\033[?1049h\033[22;0;0t" },
	{ "smkx", "\033[?1h\033=" },
	{ "smso", "\033[7m" },
	{ "smul", "\033[4m" },
	{ "smxx", "\033[9m" },
	{ "vpa", "\033[%i%p1%dd" },
};
#define WIN32_TERM_NTABLE \
	(sizeof win32_term_table / sizeof win32_term_table[0])

/* What differs when TERM is screen or tmux: Home and End. */
static const struct {
	const char	*name;
	const char	*value;
} win32_term_inside[] = {
	{ "kend", "\033[4~" },
	{ "khome", "\033[1~" },
};
static int	win32_term_is_inside;

static const char *
win32_term_find(const char *name)
{
	size_t	i;

	if (win32_term_is_inside) {
		for (i = 0; i < sizeof win32_term_inside /
		    sizeof win32_term_inside[0]; i++) {
			if (strcmp(win32_term_inside[i].name, name) == 0)
				return (win32_term_inside[i].value);
		}
	}
	for (i = 0; i < WIN32_TERM_NTABLE; i++) {
		if (strcmp(win32_term_table[i].name, name) == 0)
			return (win32_term_table[i].value);
	}
	return (NULL);
}

int
setupterm(char *term, __attribute__((__unused__)) int fd, int *error)
{
	static int	dummy;

	win32_term_is_inside = (term != NULL &&
	    (strncmp(term, "screen", 6) == 0 || strncmp(term, "tmux", 4) == 0));
	cur_term = (TERMINAL *)&dummy;
	if (error != NULL)
		*error = 1;
	return (0);
}

int
del_curterm(__attribute__((__unused__)) TERMINAL *term)
{
	cur_term = NULL;
	return (0);
}

char *
tigetstr(char *name)
{
	const char	*value = win32_term_find(name);

	if (value == NULL || *value == '\0')
		return (NULL);
	return ((char *)value);
}

int
tigetnum(char *name)
{
	const char	*value = win32_term_find(name);

	if (value == NULL || !isdigit((unsigned char)*value))
		return (-1);
	return (atoi(value));
}

int
tigetflag(char *name)
{
	const char	*value = win32_term_find(name);

	return (value != NULL && *value == '\0');
}

/*
 * tparm(): expand a capability with its parameters, as terminfo(5) describes.
 * A parameter is a number or a string; which one it is must be known before
 * it is used, so the caller says (as with ncurses' tiparm_s()).
 */
#define WIN32_TPARM_STACK	32
#define WIN32_TPARM_PARAMS	9

struct win32_tparm_value {
	int		 is_string;
	long		 number;
	const char	*string;
};

struct win32_tparm {
	struct win32_tparm_value stack[WIN32_TPARM_STACK];
	unsigned int			 depth;

	char			*out;
	size_t			 len;
	size_t			 size;
};

static void
win32_tparm_push_number(struct win32_tparm *tp, long number)
{
	if (tp->depth == WIN32_TPARM_STACK)
		return;
	tp->stack[tp->depth].is_string = 0;
	tp->stack[tp->depth].number = number;
	tp->stack[tp->depth].string = NULL;
	tp->depth++;
}

static void
win32_tparm_push(struct win32_tparm *tp, const struct win32_tparm_value *v)
{
	if (tp->depth == WIN32_TPARM_STACK)
		return;
	tp->stack[tp->depth++] = *v;
}

/* Popping an empty stack gives zero or the empty string, as ncurses does. */
static long
win32_tparm_pop_number(struct win32_tparm *tp)
{
	if (tp->depth == 0)
		return (0);
	tp->depth--;
	if (tp->stack[tp->depth].is_string)
		return (0);
	return (tp->stack[tp->depth].number);
}

static const char *
win32_tparm_pop_string(struct win32_tparm *tp)
{
	if (tp->depth == 0)
		return ("");
	tp->depth--;
	if (!tp->stack[tp->depth].is_string ||
	    tp->stack[tp->depth].string == NULL)
		return ("");
	return (tp->stack[tp->depth].string);
}

static int
win32_tparm_add(struct win32_tparm *tp, const char *data, size_t len)
{
	char	*out;
	size_t	 size;

	if (tp->len + len + 1 > tp->size) {
		size = tp->size == 0 ? 128 : tp->size;
		while (tp->len + len + 1 > size)
			size *= 2;
		if ((out = realloc(tp->out, size)) == NULL)
			return (-1);
		tp->out = out;
		tp->size = size;
	}
	memcpy(tp->out + tp->len, data, len);
	tp->len += len;
	tp->out[tp->len] = '\0';
	return (0);
}

/*
 * Skip from just after %t to just after the matching %e or %;, or from just
 * after %e to just after the matching %;. Returns the new position.
 */
static const char *
win32_tparm_skip(const char *cp, int stop_at_else)
{
	unsigned int	nested = 0;

	while (*cp != '\0') {
		if (*cp++ != '%')
			continue;
		if (*cp == '\0')
			break;
		switch (*cp++) {
		case '?':
			nested++;
			break;
		case ';':
			if (nested == 0)
				return (cp);
			nested--;
			break;
		case 'e':
			if (nested == 0 && stop_at_else)
				return (cp);
			break;
		}
	}
	return (cp);
}

/*
 * Read the start of a printf-like conversion, [:][flags][width][.precision],
 * into fmt, which must hold 32 bytes. As in ncurses, a - is only a flag after
 * a colon (otherwise %- is subtraction) and there is no + flag.
 */
static const char *
win32_tparm_prefix(const char *cp, char *fmt, size_t *n)
{
	int	minus = 0;

	*n = 0;
	fmt[(*n)++] = '%';
	for (;;) {
		if (*cp == ':')
			minus = 1;
		else if (*cp == '#' || *cp == ' ' || (*cp == '-' && minus)) {
			if (*n < 8)
				fmt[(*n)++] = *cp;
		} else
			break;
		cp++;
	}
	while (isdigit((unsigned char)*cp)) {
		if (*n < 14)
			fmt[(*n)++] = *cp;
		cp++;
	}
	if (*cp == '.') {
		fmt[(*n)++] = *cp++;
		while (isdigit((unsigned char)*cp)) {
			if (*n < 22)
				fmt[(*n)++] = *cp;
			cp++;
		}
	}
	fmt[*n] = '\0';
	return (cp);
}

/*
 * Do a conversion (one of doxXs) as printf would with the flags, width and
 * precision in fmt. Numbers are ints, as they are in ncurses.
 */
static void
win32_tparm_format(struct win32_tparm *tp, int ch, const char *fmt)
{
	static const char	 lower[] = "0123456789abcdef";
	static const char	 upper[] = "0123456789ABCDEF";
	const char		*digits = lower, *cp, *prefix = "";
	const char		*string;
	char			 buf[48], *end = buf + sizeof buf, *start = end;
	int			 left = 0, alt = 0, space = 0, zero, number;
	int			 width = 0, precision = -1, base = 10;
	size_t			 len, zeros = 0, pad, i;
	unsigned int		 value;

	for (cp = fmt + 1; *cp == '#' || *cp == ' ' || *cp == '-'; cp++) {
		if (*cp == '#')
			alt = 1;
		else if (*cp == ' ')
			space = 1;
		else
			left = 1;
	}
	zero = (*cp == '0');
	for (; isdigit((unsigned char)*cp); cp++)
		width = width * 10 + (*cp - '0');
	if (*cp == '.') {
		precision = 0;
		for (cp++; isdigit((unsigned char)*cp); cp++)
			precision = precision * 10 + (*cp - '0');
	}

	if (ch == 's') {
		string = win32_tparm_pop_string(tp);
		len = strlen(string);
		if (precision >= 0 && (size_t)precision < len)
			len = precision;
	} else {
		number = win32_tparm_pop_number(tp);
		value = number;
		if (ch == 'd') {
			if (number < 0) {
				prefix = "-";
				value = -(unsigned int)number;
			} else if (space)
				prefix = " ";
		} else if (ch == 'o')
			base = 8;
		else {
			base = 16;
			if (ch == 'X')
				digits = upper;
			if (alt && value != 0)
				prefix = ch == 'X' ? "0X" : "0x";
		}
		do
			*--start = digits[value % base];
		while ((value /= base) != 0);
		if (precision == 0 && number == 0)
			start = end;
		len = end - start;
		if (precision > 0 && (size_t)precision > len)
			zeros = precision - len;
		if (ch == 'o' && alt && zeros == 0 &&
		    (len == 0 || *start != '0'))
			zeros = 1;
		string = start;
	}

	pad = strlen(prefix) + zeros + len;
	pad = (size_t)width > pad ? width - pad : 0;
	if (zero && !left && precision < 0 && ch != 's') {
		/* A width starting with 0 pads with zeros after any sign. */
		zeros += pad;
		pad = 0;
	}
	for (i = 0; !left && i < pad; i++)
		win32_tparm_add(tp, " ", 1);
	win32_tparm_add(tp, prefix, strlen(prefix));
	for (i = 0; i < zeros; i++)
		win32_tparm_add(tp, "0", 1);
	win32_tparm_add(tp, string, len);
	for (i = 0; left && i < pad; i++)
		win32_tparm_add(tp, " ", 1);
}

static char *
win32_tparm(const char *string, struct win32_tparm_value *params)
{
	static struct win32_tparm	 tp;
	static struct win32_tparm_value	 statics[26];
	struct win32_tparm_value	 dynamics[26], value;
	const char			*cp = string, *percent;
	char				 fmt[32], ch;
	size_t				 n;
	long				 x, y;
	unsigned int				 i;
	int				 incremented = 0;

	if (string == NULL)
		return (NULL);
	memset(dynamics, 0, sizeof dynamics);
	tp.depth = 0;
	tp.len = 0;
	if (win32_tparm_add(&tp, "", 0) != 0)
		return (NULL);

	while (*cp != '\0') {
		if (*cp != '%') {
			percent = strchr(cp, '%');
			if (percent == NULL)
				percent = cp + strlen(cp);
			if (win32_tparm_add(&tp, cp, percent - cp) != 0)
				return (NULL);
			cp = percent;
			continue;
		}
		cp = win32_tparm_prefix(cp + 1, fmt, &n);

		switch (*cp) {
		case '\0':
			break;
		case '%':
			win32_tparm_add(&tp, "%", 1);
			cp++;
			break;
		case 'd':
		case 'o':
		case 'x':
		case 'X':
		case 's':
			win32_tparm_format(&tp, *cp++, fmt);
			break;
		case 'c':
			/* A NUL cannot be in the result: 0200 is sent. */
			cp++;
			x = win32_tparm_pop_number(&tp);
			ch = x == 0 ? (char)0200 : (char)x;
			win32_tparm_add(&tp, &ch, 1);
			break;
		case 'p':
			cp++;
			if (*cp >= '1' && *cp <= '9')
				win32_tparm_push(&tp, &params[*cp++ - '1']);
			break;
		case 'P':
			cp++;
			if (tp.depth != 0)
				value = tp.stack[--tp.depth];
			else
				memset(&value, 0, sizeof value);
			if (*cp >= 'a' && *cp <= 'z')
				dynamics[*cp++ - 'a'] = value;
			else if (*cp >= 'A' && *cp <= 'Z')
				statics[*cp++ - 'A'] = value;
			break;
		case 'g':
			cp++;
			if (*cp >= 'a' && *cp <= 'z')
				win32_tparm_push(&tp, &dynamics[*cp++ - 'a']);
			else if (*cp >= 'A' && *cp <= 'Z')
				win32_tparm_push(&tp, &statics[*cp++ - 'A']);
			break;
		case '\'':
			cp++;
			if (*cp != '\0') {
				win32_tparm_push_number(&tp,
				    (unsigned char)*cp++);
				if (*cp == '\'')
					cp++;
			}
			break;
		case '{':
			cp++;
			x = strtol(cp, (char **)&cp, 10);
			win32_tparm_push_number(&tp, x);
			if (*cp == '}')
				cp++;
			break;
		case 'l':
			cp++;
			win32_tparm_push_number(&tp,
			    strlen(win32_tparm_pop_string(&tp)));
			break;
		case 'i':
			/* Once only, however often it appears. */
			cp++;
			for (i = 0; i < 2 && !incremented; i++) {
				if (!params[i].is_string)
					params[i].number++;
			}
			incremented = 1;
			break;
		case '+':
		case '-':
		case '*':
		case '/':
		case 'm':
		case '&':
		case '|':
		case '^':
		case '=':
		case '<':
		case '>':
		case 'A':
		case 'O':
			y = win32_tparm_pop_number(&tp);
			x = win32_tparm_pop_number(&tp);
			switch (*cp++) {
			case '+':
				x += y;
				break;
			case '-':
				x -= y;
				break;
			case '*':
				x *= y;
				break;
			case '/':
				x = y != 0 ? x / y : 0;
				break;
			case 'm':
				x = y != 0 ? x % y : 0;
				break;
			case '&':
				x &= y;
				break;
			case '|':
				x |= y;
				break;
			case '^':
				x ^= y;
				break;
			case '=':
				x = (x == y);
				break;
			case '<':
				x = (x < y);
				break;
			case '>':
				x = (x > y);
				break;
			case 'A':
				x = (x && y);
				break;
			case 'O':
				x = (x || y);
				break;
			}
			win32_tparm_push_number(&tp, x);
			break;
		case '!':
			cp++;
			win32_tparm_push_number(&tp,
			    !win32_tparm_pop_number(&tp));
			break;
		case '~':
			cp++;
			win32_tparm_push_number(&tp,
			    ~win32_tparm_pop_number(&tp));
			break;
		case '?':
		case ';':
			cp++;
			break;
		case 't':
			cp++;
			if (!win32_tparm_pop_number(&tp))
				cp = win32_tparm_skip(cp, 1);
			break;
		case 'e':
			cp = win32_tparm_skip(cp + 1, 0);
			break;
		default:
			/* Anything else is dropped, with its %. */
			cp++;
			break;
		}
	}
	return (tp.out);
}

/*
 * As ncurses: the capability takes "count" parameters and bit n of "strings"
 * is set if parameter n + 1 is a string rather than a number.
 */
char *
tiparm_s(int count, int strings, const char *string, ...)
{
	struct win32_tparm_value	params[WIN32_TPARM_PARAMS];
	va_list				ap;
	int				i;

	memset(params, 0, sizeof params);
	va_start(ap, string);
	for (i = 0; i < count && i < WIN32_TPARM_PARAMS; i++) {
		if (strings & (1 << i)) {
			params[i].is_string = 1;
			params[i].string = va_arg(ap, const char *);
		} else
			params[i].number = va_arg(ap, int);
	}
	va_end(ap);
	return (win32_tparm(string, params));
}
