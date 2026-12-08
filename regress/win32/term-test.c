/*
 * Test for compat/win32-term.c against the real ncurses (6.4 or later, for
 * tiparm_s). Run on a Unix machine:
 *
 *   R="-Dsetupterm=w_setupterm -Ddel_curterm=w_del_curterm"
 *   R="$R -Dtigetstr=w_tigetstr -Dtigetnum=w_tigetnum"
 *   R="$R -Dtigetflag=w_tigetflag -Dtiparm_s=w_tiparm_s -Dcur_term=w_cur_term"
 *   cc $R -c compat/win32-term.c -o win32-term.o
 *   cc -o term-test regress/win32/term-test.c win32-term.o -lncurses
 *   ./term-test xterm-256color tmux-256color screen-256color linux vt100
 *
 * 1. Every value in the built-in table is what ncurses has for
 *    xterm-256color.
 * 2. For every string capability with parameters in each named entry, and
 *    for a set of strings written to reach every operator, the expansion is
 *    the same as ncurses' for many parameter values.
 */
#include <curses.h>
#include <term.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int	 w_setupterm(char *, int, int *);
char	*w_tigetstr(char *);
int	 w_tigetnum(char *);
int	 w_tigetflag(char *);
char	*w_tiparm_s(int, int, const char *, ...);

static int	failed, compared, refused;

static const int	numbers[][3] = {
	{ 0, 0, 0 }, { 1, 2, 3 }, { 5, 10, 20 }, { 7, 8, 9 }, { 8, 7, 16 },
	{ 15, 16, 17 }, { 16, 15, 255 }, { 255, 128, 7 }, { 256, 1, 0 },
	{ 79, 23, 1 }, { 1000, 2000, 65535 }, { 65, 97, 48 }, { 3, 0, 1 },
	{ 0, 3, 2 }, { 2, 2, 2 }, { -1, 4, -7 }, { 4, -1, 0 }, { -300, -2, 9 },
	{ 2147483647, 1, 1 }, { 12345, 678, 9 }
};
static const char	*strings[][2] = {
	{ "", "" }, { "a", "b" }, { "hello", "world" }, { "c", "Zm9v" },
	{ "with space", "x" }
};

/* Which parameters does the string use as strings: "%pN" then "%s"/"%l". */
static int
string_mask(const char *s)
{
	int	mask = 0;

	for (; *s != '\0'; s++) {
		if (s[0] == '%' && s[1] == 'p' && s[2] >= '1' && s[2] <= '9' &&
		    s[3] == '%' && (s[4] == 's' || s[4] == 'l'))
			mask |= 1 << (s[2] - '1');
	}
	return (mask);
}

/* How many parameters the string takes: ncurses insists on being told. */
static int
param_count(const char *s)
{
	int	count = 0;

	for (; *s != '\0'; s++) {
		if (s[0] == '%' && s[1] == 'p' && s[2] >= '1' && s[2] <= '9' &&
		    s[2] - '0' > count)
			count = s[2] - '0';
	}
	return (count);
}

static void
compare(const char *what, const char *cap, const char *real, const char *mine)
{
	compared++;
	if (real == NULL && mine == NULL)
		return;
	if (real != NULL && mine != NULL && strcmp(real, mine) == 0)
		return;
	/* ncurses refuses some strings; that is not a difference in output. */
	if (real == NULL) {
		refused++;
		return;
	}
	if (failed++ < 20)
		printf("FAIL %s %s: ncurses \"%s\", here \"%s\"\n", what, cap,
		    real, mine == NULL ? "(null)" : mine);
}

static void
check_string(const char *what, const char *cap)
{
	char		*real, *copy;
	const char	*mine;
	int		 mask = string_mask(cap), count = param_count(cap);
	size_t		 i;

	if (mask == 0) {
		for (i = 0; i < sizeof numbers / sizeof numbers[0]; i++) {
			real = tiparm_s(count, 0, cap, numbers[i][0],
			    numbers[i][1], numbers[i][2], 0, 0, 0, 0, 0, 0);
			copy = real == NULL ? NULL : strdup(real);
			mine = w_tiparm_s(count, 0, cap, numbers[i][0],
			    numbers[i][1], numbers[i][2], 0, 0, 0, 0, 0, 0);
			compare(what, cap, copy, mine);
			free(copy);
		}
		return;
	}
	for (i = 0; i < sizeof strings / sizeof strings[0]; i++) {
		if (mask == 1 && count == 1) {
			real = tiparm_s(1, 1, cap, strings[i][0]);
			copy = real == NULL ? NULL : strdup(real);
			mine = w_tiparm_s(1, 1, cap, strings[i][0]);
		} else if (mask == 3 && count == 2) {
			real = tiparm_s(2, 3, cap, strings[i][0],
			    strings[i][1]);
			copy = real == NULL ? NULL : strdup(real);
			mine = w_tiparm_s(2, 3, cap, strings[i][0],
			    strings[i][1]);
		} else if (mask == 2 && count == 2) {
			real = tiparm_s(2, 2, cap, (int)i + 1, strings[i][1]);
			copy = real == NULL ? NULL : strdup(real);
			mine = w_tiparm_s(2, 2, cap, (int)i + 1,
			    strings[i][1]);
		} else
			return;
		compare(what, cap, copy, mine);
		free(copy);
	}
}

static const char	*written[] = {
	"%p1%d", "%p1%3d|", "%p1%03d|", "%p1%:-5d|", "%p1%:+d", "%p1%x",
	"%p1%X", "%p1%o", "%p1%#x", "%p1%c", "%p1%p2%+%d", "%p1%p2%-%d",
	"%p1%p2%*%d", "%p1%p2%/%d", "%p1%p2%m%d", "%p1%p2%&%d", "%p1%p2%|%d",
	"%p1%p2%^%d", "%p1%p2%=%d", "%p1%p2%<%d", "%p1%p2%>%d", "%p1%p2%A%d",
	"%p1%p2%O%d", "%p1%!%d", "%p1%~%d", "%%", "100%%", "%i%p1%d;%p2%d",
	"%i%i%p1%d;%p2%d;%p3%d", "%p1%{2}%*%d", "%{65}%c", "%'a'%c",
	"%'x'%d", "%p1%Pa%ga%ga%+%d", "%p1%PA%gA%d", "%p2%Pz%p1%gz%-%d",
	"%?%p1%tyes%eno%;", "%?%p1%tyes%;", "a%?%p1%tb%;c",
	"%?%p1%{1}%=%tA%e%p1%{2}%=%tB%e%p1%{3}%=%tC%eD%;",
	"%?%p1%t%?%p2%tboth%efirst%;%e%?%p2%tsecond%enone%;%;",
	"%?%p1%{8}%<%t3%p1%d%e%p1%{16}%<%t9%p1%{8}%-%d%e38;5;%p1%d%;m",
	"%p1%{0}%/%d", "%p1%{0}%m%d", "x%p3%dy%p2%dz%p1%d", "plain",
	"%p1%#x|%p2%#X|%p3%#o", "%p1%8x|%p2%:-8X|%p3%08d", "%p1%.0d|%p2%.5x",
	"%p1%10.4d|%p2%:-10.4d|", "%p1% 5d|%p2%: -5d|", "%p1%#.3o|%p1%#5o|",
	"%p1%#10x|%p1%:-#10x|", "%p1%2d%p2%02d%p3%3d", "%p1%.3s|%p1%5.1s|",
	"%p1%zd", "%p1%d%z", "%p1%5", "%p1%d%d", "%p1% d|", "%p1%-5d|",
	"%p1%#o", "%p1%.3d", "%p1%5.3d|", "%'a'%'b'%-%d", "%{12}%{5}%-%d",
	"%p1%s", "<%p1%s>", "%p1%s;%p2%s", "%p1%l%d", "%p1%10s|", "%p1%:-10s|",
	"%p1%.2s|", "\033]52;%p1%s;%p2%s\007", "%p1%d%p2%s"
};

int
main(int argc, char **argv)
{
	char		*s, name[64], kind[16], value[512];
	const char	*real;
	int		 error, a, i, n;
	size_t		 j;
	FILE		*f;

	if (argc < 2) {
		fprintf(stderr, "usage: term-test term...\n");
		return (2);
	}
	w_setupterm(NULL, 1, &error);

	/* 1. The table. */
	if (setupterm("xterm-256color", 1, &error) != OK) {
		printf("no xterm-256color entry\n");
		return (2);
	}
	if ((f = popen("sed -n 's/^\t{ \"\\([^\"]*\\)\".*/\\1/p' "
	    "compat/win32-term.c", "r")) == NULL)
		return (2);
	n = 0;
	while (fgets(name, sizeof name, f) != NULL) {
		name[strcspn(name, "\n")] = '\0';
		n++;
		s = tigetstr(name);
		if (s != NULL && s != (char *)-1) {
			real = w_tigetstr(name);
			if (real == NULL || strcmp(real, s) != 0) {
				printf("FAIL table %s\n", name);
				failed++;
			}
		} else if ((a = tigetnum(name)) >= 0) {
			if (w_tigetnum(name) != a) {
				printf("FAIL table number %s\n", name);
				failed++;
			}
		} else if (tigetflag(name) > 0) {
			if (w_tigetflag(name) != 1) {
				printf("FAIL table flag %s\n", name);
				failed++;
			}
		} else {
			printf("FAIL table %s is not in xterm-256color\n",
			    name);
			failed++;
		}
	}
	pclose(f);
	printf("table: %d entries checked\n", n);
	if (n < 150)
		failed++;
	if (w_tigetstr("nosuchcap") != NULL || w_tigetnum("clear") != -1 ||
	    w_tigetflag("clear") != 0 || w_tigetflag("nosuchcap") != 0) {
		printf("FAIL lookups of absent names\n");
		failed++;
	}
	/* Inside tmux, Home and End are as terminfo has them for screen. */
	w_setupterm((char *)"screen-256color", 1, &error);
	if (setupterm((char *)"screen-256color", 1, &error) == OK) {
		for (a = 0; a < 2; a++) {
			s = tigetstr((char *)(a == 0 ? "khome" : "kend"));
			real = w_tigetstr((char *)(a == 0 ? "khome" : "kend"));
			if (s == NULL || s == (char *)-1 || real == NULL ||
			    strcmp(s, real) != 0) {
				printf("FAIL %s for screen\n",
				    a == 0 ? "khome" : "kend");
				failed++;
			}
		}
		printf("inside tmux: khome and kend checked\n");
	} else {
		printf("FAIL no screen-256color entry to compare with\n");
		failed++;
	}
	w_setupterm((char *)"tmux", 1, &error);
	if (strcmp(w_tigetstr((char *)"khome"), "\033[1~") != 0) {
		printf("FAIL khome for tmux\n");
		failed++;
	}
	w_setupterm((char *)"xterm-256color", 1, &error);
	if (strcmp(w_tigetstr((char *)"khome"), "\033OH") != 0) {
		printf("FAIL khome for xterm-256color\n");
		failed++;
	}
	(void)kind;
	(void)value;

	/* 2. Expansion. */
	for (j = 0; j < sizeof written / sizeof written[0]; j++)
		check_string("written", written[j]);
	for (a = 1; a < argc; a++) {
		if (setupterm(argv[a], 1, &error) != OK) {
			printf("skip %s: no such entry here\n", argv[a]);
			continue;
		}
		n = 0;
		for (i = 0; strnames[i] != NULL; i++) {
			s = tigetstr((char *)strnames[i]);
			if (s == NULL || s == (char *)-1 ||
			    strchr(s, '%') == NULL)
				continue;
			check_string(argv[a], s);
			n++;
		}
		printf("%s: %d capabilities with parameters\n", argv[a], n);
	}

	printf("term-test: %s (%d expansions compared, %d differ, %d refused "
	    "by ncurses)\n", failed ? "FAILED" : "ok", compared, failed,
	    refused);
	if (refused * 10 > compared)
		failed++;
	return (failed != 0);
}
