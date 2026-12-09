/* $OpenBSD: utf8-combined.c,v 1.15 2026/11/22 11:39:14 nicm Exp $ */

/*
 * Copyright (c) 2023 Nicholas Marriott <nicholas.marriott@gmail.com>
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
#include <wchar.h>

#include "tmux.h"

enum hanguljamo_subclass {
	HANGULJAMO_SUBCLASS_NOT_HANGULJAMO,
	HANGULJAMO_SUBCLASS_CHOSEONG,			// U+1100 - U+1112
	HANGULJAMO_SUBCLASS_OLD_CHOSEONG,		// U+1113 - U+115E
	HANGULJAMO_SUBCLASS_CHOSEONG_FILLER,		// U+115F
	HANGULJAMO_SUBCLASS_JUNGSEONG_FILLER,		// U+1160
	HANGULJAMO_SUBCLASS_JUNGSEONG,			// U+1161 - U+1175
	HANGULJAMO_SUBCLASS_OLD_JUNGSEONG,		// U+1176 - U+11A7
	HANGULJAMO_SUBCLASS_JONGSEONG,			// U+11A8 - U+11C2
	HANGULJAMO_SUBCLASS_OLD_JONGSEONG,		// U+11C3 - U+11FF
	HANGULJAMO_SUBCLASS_EXTENDED_OLD_CHOSEONG,	// U+A960 - U+A97C
	HANGULJAMO_SUBCLASS_EXTENDED_OLD_JUNGSEONG,	// U+D7B0 - U+D7C6
	HANGULJAMO_SUBCLASS_EXTENDED_OLD_JONGSEONG	// U+D7CB - U+D7FB
};

enum hanguljamo_class {
	HANGULJAMO_CLASS_NOT_HANGULJAMO,
	HANGULJAMO_CLASS_CHOSEONG,
	HANGULJAMO_CLASS_JUNGSEONG,
	HANGULJAMO_CLASS_JONGSEONG
};

struct utf8_combined_range {
	int	first;
	int	last;
};

/* Indic consonants (Indic_Conjunct_Break=Consonant, Unicode 16.0). */
static const struct utf8_combined_range utf8_indic_consonants[] = {
	{ 0x0915, 0x0939 }, { 0x0958, 0x095F }, { 0x0978, 0x097F },
	{ 0x0995, 0x09A8 }, { 0x09AA, 0x09B0 }, { 0x09B2, 0x09B2 },
	{ 0x09B6, 0x09B9 }, { 0x09DC, 0x09DD }, { 0x09DF, 0x09DF },
	{ 0x09F0, 0x09F1 }, { 0x0A95, 0x0AA8 }, { 0x0AAA, 0x0AB0 },
	{ 0x0AB2, 0x0AB3 }, { 0x0AB5, 0x0AB9 }, { 0x0AF9, 0x0AF9 },
	{ 0x0B15, 0x0B28 }, { 0x0B2A, 0x0B30 }, { 0x0B32, 0x0B33 },
	{ 0x0B35, 0x0B39 }, { 0x0B5C, 0x0B5D }, { 0x0B5F, 0x0B5F },
	{ 0x0B71, 0x0B71 }, { 0x0C15, 0x0C28 }, { 0x0C2A, 0x0C39 },
	{ 0x0C58, 0x0C5A }, { 0x0D15, 0x0D3A }
};

/* Indic_Conjunct_Break=Extend characters, from Unicode 16.0. */
static const struct utf8_combined_range utf8_indic_extends[] = {
	{ 0x0300, 0x036F }, { 0x0483, 0x0489 }, { 0x0591, 0x05BD },
	{ 0x05BF, 0x05BF }, { 0x05C1, 0x05C2 }, { 0x05C4, 0x05C5 },
	{ 0x05C7, 0x05C7 }, { 0x0610, 0x061A }, { 0x064B, 0x065F },
	{ 0x0670, 0x0670 }, { 0x06D6, 0x06DC }, { 0x06DF, 0x06E4 },
	{ 0x06E7, 0x06E8 }, { 0x06EA, 0x06ED }, { 0x0711, 0x0711 },
	{ 0x0730, 0x074A }, { 0x07A6, 0x07B0 }, { 0x07EB, 0x07F3 },
	{ 0x07FD, 0x07FD }, { 0x0816, 0x0819 }, { 0x081B, 0x0823 },
	{ 0x0825, 0x0827 }, { 0x0829, 0x082D }, { 0x0859, 0x085B },
	{ 0x0897, 0x089F }, { 0x08CA, 0x08E1 }, { 0x08E3, 0x0902 },
	{ 0x093A, 0x093A }, { 0x093C, 0x093C }, { 0x0941, 0x0948 },
	{ 0x0951, 0x0957 }, { 0x0962, 0x0963 }, { 0x0981, 0x0981 },
	{ 0x09BC, 0x09BC }, { 0x09BE, 0x09BE }, { 0x09C1, 0x09C4 },
	{ 0x09D7, 0x09D7 }, { 0x09E2, 0x09E3 }, { 0x09FE, 0x09FE },
	{ 0x0A01, 0x0A02 }, { 0x0A3C, 0x0A3C }, { 0x0A41, 0x0A42 },
	{ 0x0A47, 0x0A48 }, { 0x0A4B, 0x0A4D }, { 0x0A51, 0x0A51 },
	{ 0x0A70, 0x0A71 }, { 0x0A75, 0x0A75 }, { 0x0A81, 0x0A82 },
	{ 0x0ABC, 0x0ABC }, { 0x0AC1, 0x0AC5 }, { 0x0AC7, 0x0AC8 },
	{ 0x0AE2, 0x0AE3 }, { 0x0AFA, 0x0AFF }, { 0x0B01, 0x0B01 },
	{ 0x0B3C, 0x0B3C }, { 0x0B3E, 0x0B3F }, { 0x0B41, 0x0B44 },
	{ 0x0B55, 0x0B57 }, { 0x0B62, 0x0B63 }, { 0x0B82, 0x0B82 },
	{ 0x0BBE, 0x0BBE }, { 0x0BC0, 0x0BC0 }, { 0x0BCD, 0x0BCD },
	{ 0x0BD7, 0x0BD7 }, { 0x0C00, 0x0C00 }, { 0x0C04, 0x0C04 },
	{ 0x0C3C, 0x0C3C }, { 0x0C3E, 0x0C40 }, { 0x0C46, 0x0C48 },
	{ 0x0C4A, 0x0C4C }, { 0x0C55, 0x0C56 }, { 0x0C62, 0x0C63 },
	{ 0x0C81, 0x0C81 }, { 0x0CBC, 0x0CBC }, { 0x0CBF, 0x0CC0 },
	{ 0x0CC2, 0x0CC2 }, { 0x0CC6, 0x0CC8 }, { 0x0CCA, 0x0CCD },
	{ 0x0CD5, 0x0CD6 }, { 0x0CE2, 0x0CE3 }, { 0x0D00, 0x0D01 },
	{ 0x0D3B, 0x0D3C }, { 0x0D3E, 0x0D3E }, { 0x0D41, 0x0D44 },
	{ 0x0D57, 0x0D57 }, { 0x0D62, 0x0D63 }, { 0x0D81, 0x0D81 },
	{ 0x0DCA, 0x0DCA }, { 0x0DCF, 0x0DCF }, { 0x0DD2, 0x0DD4 },
	{ 0x0DD6, 0x0DD6 }, { 0x0DDF, 0x0DDF }, { 0x0E31, 0x0E31 },
	{ 0x0E34, 0x0E3A }, { 0x0E47, 0x0E4E }, { 0x0EB1, 0x0EB1 },
	{ 0x0EB4, 0x0EBC }, { 0x0EC8, 0x0ECE }, { 0x0F18, 0x0F19 },
	{ 0x0F35, 0x0F35 }, { 0x0F37, 0x0F37 }, { 0x0F39, 0x0F39 },
	{ 0x0F71, 0x0F7E }, { 0x0F80, 0x0F84 }, { 0x0F86, 0x0F87 },
	{ 0x0F8D, 0x0F97 }, { 0x0F99, 0x0FBC }, { 0x0FC6, 0x0FC6 },
	{ 0x102D, 0x1030 }, { 0x1032, 0x1037 }, { 0x1039, 0x103A },
	{ 0x103D, 0x103E }, { 0x1058, 0x1059 }, { 0x105E, 0x1060 },
	{ 0x1071, 0x1074 }, { 0x1082, 0x1082 }, { 0x1085, 0x1086 },
	{ 0x108D, 0x108D }, { 0x109D, 0x109D }, { 0x135D, 0x135F },
	{ 0x1712, 0x1715 }, { 0x1732, 0x1734 }, { 0x1752, 0x1753 },
	{ 0x1772, 0x1773 }, { 0x17B4, 0x17B5 }, { 0x17B7, 0x17BD },
	{ 0x17C6, 0x17C6 }, { 0x17C9, 0x17D3 }, { 0x17DD, 0x17DD },
	{ 0x180B, 0x180D }, { 0x180F, 0x180F }, { 0x1885, 0x1886 },
	{ 0x18A9, 0x18A9 }, { 0x1920, 0x1922 }, { 0x1927, 0x1928 },
	{ 0x1932, 0x1932 }, { 0x1939, 0x193B }, { 0x1A17, 0x1A18 },
	{ 0x1A1B, 0x1A1B }, { 0x1A56, 0x1A56 }, { 0x1A58, 0x1A5E },
	{ 0x1A60, 0x1A60 }, { 0x1A62, 0x1A62 }, { 0x1A65, 0x1A6C },
	{ 0x1A73, 0x1A7C }, { 0x1A7F, 0x1A7F }, { 0x1AB0, 0x1ACE },
	{ 0x1B00, 0x1B03 }, { 0x1B34, 0x1B3D }, { 0x1B42, 0x1B44 },
	{ 0x1B6B, 0x1B73 }, { 0x1B80, 0x1B81 }, { 0x1BA2, 0x1BA5 },
	{ 0x1BA8, 0x1BAD }, { 0x1BE6, 0x1BE6 }, { 0x1BE8, 0x1BE9 },
	{ 0x1BED, 0x1BED }, { 0x1BEF, 0x1BF3 }, { 0x1C2C, 0x1C33 },
	{ 0x1C36, 0x1C37 }, { 0x1CD0, 0x1CD2 }, { 0x1CD4, 0x1CE0 },
	{ 0x1CE2, 0x1CE8 }, { 0x1CED, 0x1CED }, { 0x1CF4, 0x1CF4 },
	{ 0x1CF8, 0x1CF9 }, { 0x1DC0, 0x1DFF }, { 0x200D, 0x200D },
	{ 0x20D0, 0x20F0 }, { 0x2CEF, 0x2CF1 }, { 0x2D7F, 0x2D7F },
	{ 0x2DE0, 0x2DFF }, { 0x302A, 0x302F }, { 0x3099, 0x309A },
	{ 0xA66F, 0xA672 }, { 0xA674, 0xA67D }, { 0xA69E, 0xA69F },
	{ 0xA6F0, 0xA6F1 }, { 0xA802, 0xA802 }, { 0xA806, 0xA806 },
	{ 0xA80B, 0xA80B }, { 0xA825, 0xA826 }, { 0xA82C, 0xA82C },
	{ 0xA8C4, 0xA8C5 }, { 0xA8E0, 0xA8F1 }, { 0xA8FF, 0xA8FF },
	{ 0xA926, 0xA92D }, { 0xA947, 0xA951 }, { 0xA953, 0xA953 },
	{ 0xA980, 0xA982 }, { 0xA9B3, 0xA9B3 }, { 0xA9B6, 0xA9B9 },
	{ 0xA9BC, 0xA9BD }, { 0xA9C0, 0xA9C0 }, { 0xA9E5, 0xA9E5 },
	{ 0xAA29, 0xAA2E }, { 0xAA31, 0xAA32 }, { 0xAA35, 0xAA36 },
	{ 0xAA43, 0xAA43 }, { 0xAA4C, 0xAA4C }, { 0xAA7C, 0xAA7C },
	{ 0xAAB0, 0xAAB0 }, { 0xAAB2, 0xAAB4 }, { 0xAAB7, 0xAAB8 },
	{ 0xAABE, 0xAABF }, { 0xAAC1, 0xAAC1 }, { 0xAAEC, 0xAAED },
	{ 0xAAF6, 0xAAF6 }, { 0xABE5, 0xABE5 }, { 0xABE8, 0xABE8 },
	{ 0xABED, 0xABED }, { 0xFB1E, 0xFB1E }, { 0xFE00, 0xFE0F },
	{ 0xFE20, 0xFE2F }, { 0xFF9E, 0xFF9F }, { 0x101FD, 0x101FD },
	{ 0x102E0, 0x102E0 }, { 0x10376, 0x1037A }, { 0x10A01, 0x10A03 },
	{ 0x10A05, 0x10A06 }, { 0x10A0C, 0x10A0F }, { 0x10A38, 0x10A3A },
	{ 0x10A3F, 0x10A3F }, { 0x10AE5, 0x10AE6 }, { 0x10D24, 0x10D27 },
	{ 0x10D69, 0x10D6D }, { 0x10EAB, 0x10EAC }, { 0x10EFC, 0x10EFF },
	{ 0x10F46, 0x10F50 }, { 0x10F82, 0x10F85 }, { 0x11001, 0x11001 },
	{ 0x11038, 0x11046 }, { 0x11070, 0x11070 }, { 0x11073, 0x11074 },
	{ 0x1107F, 0x11081 }, { 0x110B3, 0x110B6 }, { 0x110B9, 0x110BA },
	{ 0x110C2, 0x110C2 }, { 0x11100, 0x11102 }, { 0x11127, 0x1112B },
	{ 0x1112D, 0x11134 }, { 0x11173, 0x11173 }, { 0x11180, 0x11181 },
	{ 0x111B6, 0x111BE }, { 0x111C0, 0x111C0 }, { 0x111C9, 0x111CC },
	{ 0x111CF, 0x111CF }, { 0x1122F, 0x11231 }, { 0x11234, 0x11237 },
	{ 0x1123E, 0x1123E }, { 0x11241, 0x11241 }, { 0x112DF, 0x112DF },
	{ 0x112E3, 0x112EA }, { 0x11300, 0x11301 }, { 0x1133B, 0x1133C },
	{ 0x1133E, 0x1133E }, { 0x11340, 0x11340 }, { 0x1134D, 0x1134D },
	{ 0x11357, 0x11357 }, { 0x11366, 0x1136C }, { 0x11370, 0x11374 },
	{ 0x113B8, 0x113B8 }, { 0x113BB, 0x113C0 }, { 0x113C2, 0x113C2 },
	{ 0x113C5, 0x113C5 }, { 0x113C7, 0x113C9 }, { 0x113CE, 0x113D0 },
	{ 0x113D2, 0x113D2 }, { 0x113E1, 0x113E2 }, { 0x11438, 0x1143F },
	{ 0x11442, 0x11444 }, { 0x11446, 0x11446 }, { 0x1145E, 0x1145E },
	{ 0x114B0, 0x114B0 }, { 0x114B3, 0x114B8 }, { 0x114BA, 0x114BA },
	{ 0x114BD, 0x114BD }, { 0x114BF, 0x114C0 }, { 0x114C2, 0x114C3 },
	{ 0x115AF, 0x115AF }, { 0x115B2, 0x115B5 }, { 0x115BC, 0x115BD },
	{ 0x115BF, 0x115C0 }, { 0x115DC, 0x115DD }, { 0x11633, 0x1163A },
	{ 0x1163D, 0x1163D }, { 0x1163F, 0x11640 }, { 0x116AB, 0x116AB },
	{ 0x116AD, 0x116AD }, { 0x116B0, 0x116B7 }, { 0x1171D, 0x1171D },
	{ 0x1171F, 0x1171F }, { 0x11722, 0x11725 }, { 0x11727, 0x1172B },
	{ 0x1182F, 0x11837 }, { 0x11839, 0x1183A }, { 0x11930, 0x11930 },
	{ 0x1193B, 0x1193E }, { 0x11943, 0x11943 }, { 0x119D4, 0x119D7 },
	{ 0x119DA, 0x119DB }, { 0x119E0, 0x119E0 }, { 0x11A01, 0x11A0A },
	{ 0x11A33, 0x11A38 }, { 0x11A3B, 0x11A3E }, { 0x11A47, 0x11A47 },
	{ 0x11A51, 0x11A56 }, { 0x11A59, 0x11A5B }, { 0x11A8A, 0x11A96 },
	{ 0x11A98, 0x11A99 }, { 0x11C30, 0x11C36 }, { 0x11C38, 0x11C3D },
	{ 0x11C3F, 0x11C3F }, { 0x11C92, 0x11CA7 }, { 0x11CAA, 0x11CB0 },
	{ 0x11CB2, 0x11CB3 }, { 0x11CB5, 0x11CB6 }, { 0x11D31, 0x11D36 },
	{ 0x11D3A, 0x11D3A }, { 0x11D3C, 0x11D3D }, { 0x11D3F, 0x11D45 },
	{ 0x11D47, 0x11D47 }, { 0x11D90, 0x11D91 }, { 0x11D95, 0x11D95 },
	{ 0x11D97, 0x11D97 }, { 0x11EF3, 0x11EF4 }, { 0x11F00, 0x11F01 },
	{ 0x11F36, 0x11F3A }, { 0x11F40, 0x11F42 }, { 0x11F5A, 0x11F5A },
	{ 0x13440, 0x13440 }, { 0x13447, 0x13455 }, { 0x1611E, 0x16129 },
	{ 0x1612D, 0x1612F }, { 0x16AF0, 0x16AF4 }, { 0x16B30, 0x16B36 },
	{ 0x16F4F, 0x16F4F }, { 0x16F8F, 0x16F92 }, { 0x16FE4, 0x16FE4 },
	{ 0x16FF0, 0x16FF1 }, { 0x1BC9D, 0x1BC9E }, { 0x1CF00, 0x1CF2D },
	{ 0x1CF30, 0x1CF46 }, { 0x1D165, 0x1D169 }, { 0x1D16D, 0x1D172 },
	{ 0x1D17B, 0x1D182 }, { 0x1D185, 0x1D18B }, { 0x1D1AA, 0x1D1AD },
	{ 0x1D242, 0x1D244 }, { 0x1DA00, 0x1DA36 }, { 0x1DA3B, 0x1DA6C },
	{ 0x1DA75, 0x1DA75 }, { 0x1DA84, 0x1DA84 }, { 0x1DA9B, 0x1DA9F },
	{ 0x1DAA1, 0x1DAAF }, { 0x1E000, 0x1E006 }, { 0x1E008, 0x1E018 },
	{ 0x1E01B, 0x1E021 }, { 0x1E023, 0x1E024 }, { 0x1E026, 0x1E02A },
	{ 0x1E08F, 0x1E08F }, { 0x1E130, 0x1E136 }, { 0x1E2AE, 0x1E2AE },
	{ 0x1E2EC, 0x1E2EF }, { 0x1E4EC, 0x1E4EF }, { 0x1E5EE, 0x1E5EF },
	{ 0x1E8D0, 0x1E8D6 }, { 0x1E944, 0x1E94A }, { 0x1F3FB, 0x1F3FF },
	{ 0xE0020, 0xE007F }, { 0xE0100, 0xE01EF }
};

/* Indic spacing marks (General_Category=Mc, U+0900 to U+0D7F). */
static const struct utf8_combined_range utf8_indic_spacing_marks[] = {
	{ 0x0903, 0x0903 }, { 0x093B, 0x093B }, { 0x093E, 0x0940 },
	{ 0x0949, 0x094C }, { 0x094E, 0x094F }, { 0x0982, 0x0983 },
	{ 0x09BE, 0x09C0 }, { 0x09C7, 0x09C8 }, { 0x09CB, 0x09CC },
	{ 0x09D7, 0x09D7 }, { 0x0A03, 0x0A03 }, { 0x0A3E, 0x0A40 },
	{ 0x0A83, 0x0A83 }, { 0x0ABE, 0x0AC0 }, { 0x0AC9, 0x0AC9 },
	{ 0x0ACB, 0x0ACC }, { 0x0B02, 0x0B03 }, { 0x0B3E, 0x0B3E },
	{ 0x0B40, 0x0B40 }, { 0x0B47, 0x0B48 }, { 0x0B4B, 0x0B4C },
	{ 0x0B57, 0x0B57 }, { 0x0BBE, 0x0BBF }, { 0x0BC1, 0x0BC2 },
	{ 0x0BC6, 0x0BC8 }, { 0x0BCA, 0x0BCC }, { 0x0BD7, 0x0BD7 },
	{ 0x0C01, 0x0C03 }, { 0x0C41, 0x0C44 }, { 0x0C82, 0x0C83 },
	{ 0x0CBE, 0x0CBE }, { 0x0CC0, 0x0CC4 }, { 0x0CC7, 0x0CC8 },
	{ 0x0CCA, 0x0CCB }, { 0x0CD5, 0x0CD6 }, { 0x0CF3, 0x0CF3 },
	{ 0x0D02, 0x0D03 }, { 0x0D3E, 0x0D40 }, { 0x0D46, 0x0D48 },
	{ 0x0D4A, 0x0D4C }, { 0x0D57, 0x0D57 }
};

/* Compare a character with a range for bsearch. */
static int
utf8_range_cmp(const void *key, const void *value)
{
	int					 wc = *(const int *)key;
	const struct utf8_combined_range	*range = value;

	if (wc < range->first)
		return (-1);
	if (wc > range->last)
		return (1);
	return (0);
}

/* Is this character in a sorted range table? */
static int
utf8_in_ranges(const struct utf8_data *ud,
    const struct utf8_combined_range *table, u_int n)
{
	int	wc;

	if (utf8_towc(ud, &wc) != UTF8_DONE)
		return (0);
	return (bsearch(&wc, table, n, sizeof *table, utf8_range_cmp) != NULL);
}

/* Is this an Indic spacing mark? */
static int
utf8_is_indic_spacing_mark(const struct utf8_data *ud)
{
	return (utf8_in_ranges(ud, utf8_indic_spacing_marks,
	    nitems(utf8_indic_spacing_marks)));
}

/* Is this an Indic extend (Indic_Conjunct_Break=Extend)? */
static int
utf8_is_indic_extend(const struct utf8_data *ud)
{
	return (utf8_in_ranges(ud, utf8_indic_extends,
	    nitems(utf8_indic_extends)));
}

/* Is this an Indic linker (Indic_Conjunct_Break=Linker)? */
static int
utf8_is_indic_linker(const struct utf8_data *ud)
{
	int	wc;

	if (ud->size != 3 || utf8_towc(ud, &wc) != UTF8_DONE)
		return (0);
	switch (wc) {
	case 0x094D:	/* Devanagari */
	case 0x09CD:	/* Bengali */
	case 0x0ACD:	/* Gujarati */
	case 0x0B4D:	/* Oriya */
	case 0x0C4D:	/* Telugu */
	case 0x0D4D:	/* Malayalam */
		return (1);
	}
	return (0);
}

/* Get the next character from a cluster. Return 0 at the end. */
static int
utf8_next_char(const struct utf8_data *ud, u_int *off, struct utf8_data *one)
{
	enum utf8_state	state = UTF8_MORE;
	u_int		i;

	if (*off >= ud->size || utf8_open(one, ud->data[*off]) != UTF8_MORE)
		return (0);
	for (i = 1; i < one->size && *off + i < ud->size; i++)
		state = utf8_append(one, ud->data[*off + i]);
	if (state != UTF8_DONE)
		return (0);
	*off += one->size;
	return (1);
}

/* Is this character from U+0900 to U+0D7F? */
static int
utf8_in_indic_block(const struct utf8_data *ud)
{
	return (ud->size == 3 && ud->data[0] == 0xe0 &&
	    ud->data[1] >= 0xa4 && ud->data[1] <= 0xb5);
}

/* Does this start with an Indic letter (a character which is not a mark)? */
static int
utf8_is_indic_letter(const struct utf8_data *ud)
{
	struct utf8_data	one;
	u_int			off = 0;

	if (!utf8_next_char(ud, &off, &one) || !utf8_in_indic_block(&one))
		return (0);
	return (!utf8_is_indic_linker(&one) && !utf8_is_indic_extend(&one) &&
	    !utf8_is_indic_spacing_mark(&one));
}

/*
 * Should this consonant join the previous character as an Indic conjunct
 * (UAX #29 rule GB9c)? It does if the previous character is a sequence of
 * consonants each followed only by extend characters (such as a nukta or zero
 * width joiner) or linkers, and there is a linker after the last consonant.
 */
static int
utf8_is_indic_conjunct(const struct utf8_data *last,
    const struct utf8_data *ud)
{
	struct utf8_data	one;
	u_int			off = 0;
	int			linked = 0, broken = 0;

	if (!utf8_in_ranges(ud, utf8_indic_consonants,
	    nitems(utf8_indic_consonants)))
		return (0);

	while (utf8_next_char(last, &off, &one)) {
		if (utf8_in_ranges(&one, utf8_indic_consonants,
		    nitems(utf8_indic_consonants))) {
			if (off != one.size && !linked)
				return (0);
			linked = 0;
		} else if (off == one.size)
			return (0);
		else if (utf8_is_indic_linker(&one))
			linked = 1;
		else if (!utf8_is_indic_extend(&one))
			broken = 1;
	}
	return (off == last->size && linked && !broken);
}

/* The unicode-cluster-width option, kept here as it is needed so often. */
static int	utf8_cluster_mode_value = UNICODE_CLUSTER_SEPARATE;

/* Update the unicode-cluster-width option when it changes. */
void
utf8_update_cluster_mode(void)
{
	utf8_cluster_mode_value = options_get_number(global_options,
	    "unicode-cluster-width");
}

/* Get the unicode-cluster-width option. */
int
utf8_cluster_mode(void)
{
	return (utf8_cluster_mode_value);
}

/* Could this character start an Indic cluster? */
int
utf8_starts_cluster(const struct utf8_data *ud)
{
	return (utf8_cluster_mode() != UNICODE_CLUSTER_SEPARATE &&
	    utf8_is_indic_letter(ud));
}

/*
 * Should this character (or cluster, which is joined by its first character)
 * join the previous cluster as an Indic conjunct or as a spacing mark after an
 * Indic letter? If so, return the width of the joined cluster.
 */
int
utf8_join(const struct utf8_data *last, const struct utf8_data *ud,
    u_int *width)
{
	struct utf8_data	one;
	u_int			off = 0;
	int			mode;

	mode = utf8_cluster_mode();
	if (mode == UNICODE_CLUSTER_SEPARATE)
		return (0);
	if (!utf8_next_char(ud, &off, &one) || !utf8_in_indic_block(&one))
		return (0);
	if (!utf8_is_indic_conjunct(last, &one) &&
	    (!utf8_is_indic_spacing_mark(&one) || !utf8_is_indic_letter(last)))
		return (0);
	*width = last->width;
	if (*width == 1 && mode == UNICODE_CLUSTER_WIDE)
		*width = 2;
	return (1);
}

/*
 * Append to a character the characters following it in a string which go
 * into the same cell when they are written to a screen: characters which
 * join it into an Indic cluster, and zero width characters other than
 * variation selectors after them. Return a pointer to the first character not
 * appended.
 */
const char *
utf8_join_cluster(struct utf8_data *ud, const char *s)
{
	struct utf8_data	 next;
	enum utf8_state		 more;
	const char		*cp;
	u_int			 width;
	int			 joined;

	if (!utf8_starts_cluster(ud))
		return (s);
	while (utf8_open(&next, *s) == UTF8_MORE) {
		cp = s;
		more = UTF8_MORE;
		while (*++cp != '\0' && more == UTF8_MORE)
			more = utf8_append(&next, *cp);
		if (more != UTF8_DONE)
			break;
		joined = utf8_join(ud, &next, &width);
		if (!joined) {
			if (next.width != 0 || utf8_is_vs(&next))
				break;
			width = ud->width;
		}

		/*
		 * Like screen_write_combine, drop a zero width character which
		 * does not fit, but start a new cell for anything else.
		 */
		if (ud->size + next.size > sizeof ud->data) {
			if (joined)
				break;
			s = cp;
			continue;
		}
		memcpy(ud->data + ud->size, next.data, next.size);
		ud->size += next.size;
		ud->have = ud->size;
		ud->width = width;
		s = cp;
	}
	return (s);
}

/* Has this got a zero width joiner at the end? */
int
utf8_has_zwj(const struct utf8_data *ud)
{
	if (ud->size < 3)
		return (0);
	return (memcmp(ud->data + ud->size - 3, "\342\200\215", 3) == 0);
}

/* Is this zero width joiner U+200D? */
int
utf8_is_zwj(const struct utf8_data *ud)
{
	if (ud->size != 3)
		return (0);
	return (memcmp(ud->data, "\342\200\215", 3) == 0);
}

/* Is this variation selector U+FE0F? */
int
utf8_is_vs(const struct utf8_data *ud)
{
	if (ud->size != 3)
		return (0);
	return (memcmp(ud->data, "\357\270\217", 3) == 0);
}

/* Is this Hangul filler U+3164? */
int
utf8_is_hangul_filler(const struct utf8_data *ud)
{
	if (ud->size != 3)
		return (0);
	return (memcmp(ud->data, "\343\205\244", 3) == 0);
}

/* Count regional indicator characters. */
static u_int
utf8_regional_count(const struct utf8_data *ud)
{
	u_int	count = 0, i;

	for (i = 0; i + 4 <= ud->size; i++) {
		if (ud->data[i] == 0xf0 &&
		    ud->data[i + 1] == 0x9f &&
		    ud->data[i + 2] == 0x87 &&
		    ud->data[i + 3] >= 0xa6 &&
		    ud->data[i + 3] <= 0xbf)
			count++;
	}
	return (count);
}

/* Should these two characters combine? */
int
utf8_should_combine(const struct utf8_data *with, const struct utf8_data *add)
{
	int	w, a;

	/* Only regional indicators or skin tone modifiers matter. */
	if (with->size < 4 ||
	    with->data[0] != 0xf0 ||
	    with->data[1] != 0x9f ||
	    (with->data[2] != 0x87 && with->data[2] != 0x8f))
		return (0);

	/* Convert to Unicode. */
	if (utf8_towc(with, &w) != UTF8_DONE)
		return (0);
	if (utf8_towc(add, &a) != UTF8_DONE)
		return (0);

	/* Regional indicators. */
	if ((a >= 0x1F1E6 && a <= 0x1F1FF) && (w >= 0x1F1E6 && w <= 0x1F1FF)) {
		if (utf8_regional_count(with) != 1)
			return (0);
		if (utf8_regional_count(add) != 1)
			return (0);
		return (1);
	}

	/* Emoji modifier bases. */
	switch (a) {
	case 0x0261D:
	case 0x026F9:
	case 0x0270A:
	case 0x0270B:
	case 0x0270C:
	case 0x0270D:
	case 0x1F385:
	case 0x1F3C2:
	case 0x1F3C3:
	case 0x1F3C4:
	case 0x1F3C7:
	case 0x1F3CA:
	case 0x1F3CB:
	case 0x1F3CC:
	case 0x1F442:
	case 0x1F443:
	case 0x1F446:
	case 0x1F447:
	case 0x1F448:
	case 0x1F449:
	case 0x1F44A:
	case 0x1F44B:
	case 0x1F44C:
	case 0x1F44D:
	case 0x1F44E:
	case 0x1F44F:
	case 0x1F450:
	case 0x1F466:
	case 0x1F467:
	case 0x1F468:
	case 0x1F469:
	case 0x1F46A:
	case 0x1F46B:
	case 0x1F46C:
	case 0x1F46D:
	case 0x1F46E:
	case 0x1F46F:
	case 0x1F470:
	case 0x1F471:
	case 0x1F472:
	case 0x1F473:
	case 0x1F474:
	case 0x1F475:
	case 0x1F476:
	case 0x1F477:
	case 0x1F478:
	case 0x1F47C:
	case 0x1F481:
	case 0x1F482:
	case 0x1F483:
	case 0x1F485:
	case 0x1F486:
	case 0x1F487:
	case 0x1F48F:
	case 0x1F491:
	case 0x1F4AA:
	case 0x1F574:
	case 0x1F575:
	case 0x1F57A:
	case 0x1F590:
	case 0x1F595:
	case 0x1F596:
	case 0x1F645:
	case 0x1F646:
	case 0x1F647:
	case 0x1F64B:
	case 0x1F64C:
	case 0x1F64D:
	case 0x1F64E:
	case 0x1F64F:
	case 0x1F6A3:
	case 0x1F6B4:
	case 0x1F6B5:
	case 0x1F6B6:
	case 0x1F6C0:
	case 0x1F6CC:
	case 0x1F90C:
	case 0x1F90F:
	case 0x1F918:
	case 0x1F919:
	case 0x1F91A:
	case 0x1F91B:
	case 0x1F91C:
	case 0x1F91D:
	case 0x1F91E:
	case 0x1F91F:
	case 0x1F926:
	case 0x1F930:
	case 0x1F931:
	case 0x1F932:
	case 0x1F933:
	case 0x1F934:
	case 0x1F935:
	case 0x1F936:
	case 0x1F937:
	case 0x1F938:
	case 0x1F939:
	case 0x1F93C:
	case 0x1F93D:
	case 0x1F93E:
	case 0x1F977:
	case 0x1F9B5:
	case 0x1F9B6:
	case 0x1F9B8:
	case 0x1F9B9:
	case 0x1F9BB:
	case 0x1F9CD:
	case 0x1F9CE:
	case 0x1F9CF:
	case 0x1F9D1:
	case 0x1F9D2:
	case 0x1F9D3:
	case 0x1F9D4:
	case 0x1F9D5:
	case 0x1F9D6:
	case 0x1F9D7:
	case 0x1F9D8:
	case 0x1F9D9:
	case 0x1F9DA:
	case 0x1F9DB:
	case 0x1F9DC:
	case 0x1F9DD:
	case 0x1FAC3:
	case 0x1FAC4:
	case 0x1FAC5:
	case 0x1FAF0:
	case 0x1FAF1:
	case 0x1FAF2:
	case 0x1FAF3:
	case 0x1FAF4:
	case 0x1FAF5:
	case 0x1FAF6:
	case 0x1FAF7:
	case 0x1FAF8:
	case 0x1FAF9:
	case 0x1FAFA:
		/* Emoji skin tone modifiers. */
		if (w >= 0x1F3FB && w <= 0x1F3FF)
			return (1);
		break;
	}
	return (0);
}

static enum hanguljamo_subclass
hanguljamo_get_subclass(const u_char *s)
{
	switch (s[0]) {
	case 0xE1:
		switch (s[1]) {
		case 0x84:
			if (s[2] >= 0x80 && s[2] <= 0x92)
				return (HANGULJAMO_SUBCLASS_CHOSEONG);
			if (s[2] >= 0x93 && s[2] <= 0xBF)
				return (HANGULJAMO_SUBCLASS_OLD_CHOSEONG);
			break;
		case 0x85:
			if (s[2] == 0x9F)
				return (HANGULJAMO_SUBCLASS_CHOSEONG_FILLER);
			if (s[2] == 0xA0)
				return (HANGULJAMO_SUBCLASS_JUNGSEONG_FILLER);
			if (s[2] >= 0x80 && s[2] <= 0x9E)
				return (HANGULJAMO_SUBCLASS_OLD_CHOSEONG);
			if (s[2] >= 0xA1 && s[2] <= 0xB5)
				return (HANGULJAMO_SUBCLASS_JUNGSEONG);
			if (s[2] >= 0xB6 && s[2] <= 0xBF)
				return (HANGULJAMO_SUBCLASS_OLD_JUNGSEONG);
			break;
		case 0x86:
			if (s[2] >= 0x80 && s[2] <= 0xA7)
				return (HANGULJAMO_SUBCLASS_OLD_JUNGSEONG);
			if (s[2] >= 0xA8 && s[2] <= 0xBF)
				return (HANGULJAMO_SUBCLASS_JONGSEONG);
			break;
		case 0x87:
			if (s[2] >= 0x80 && s[2] <= 0x82)
				return (HANGULJAMO_SUBCLASS_JONGSEONG);
			if (s[2] >= 0x83 && s[2] <= 0xBF)
				return (HANGULJAMO_SUBCLASS_OLD_JONGSEONG);
			break;
		}
		break;
	case 0xEA:
		if (s[1] == 0xA5 && s[2] >= 0xA0 && s[2] <= 0xBC)
			return (HANGULJAMO_SUBCLASS_EXTENDED_OLD_CHOSEONG);
		break;
	case 0xED:
		if (s[1] == 0x9E && s[2] >= 0xB0 && s[2] <= 0xBF)
			return (HANGULJAMO_SUBCLASS_EXTENDED_OLD_JUNGSEONG);
		if (s[1] != 0x9F)
			break;
		if (s[2] >= 0x80 && s[2] <= 0x86)
			return (HANGULJAMO_SUBCLASS_EXTENDED_OLD_JUNGSEONG);
		if (s[2] >= 0x8B && s[2] <= 0xBB)
			return (HANGULJAMO_SUBCLASS_EXTENDED_OLD_JONGSEONG);
		break;
	}
	return (HANGULJAMO_SUBCLASS_NOT_HANGULJAMO);
}

static enum hanguljamo_class
hanguljamo_get_class(const u_char *s)
{
	switch (hanguljamo_get_subclass(s)) {
	case HANGULJAMO_SUBCLASS_CHOSEONG:
	case HANGULJAMO_SUBCLASS_CHOSEONG_FILLER:
	case HANGULJAMO_SUBCLASS_OLD_CHOSEONG:
	case HANGULJAMO_SUBCLASS_EXTENDED_OLD_CHOSEONG:
		return (HANGULJAMO_CLASS_CHOSEONG);
	case HANGULJAMO_SUBCLASS_JUNGSEONG:
	case HANGULJAMO_SUBCLASS_JUNGSEONG_FILLER:
	case HANGULJAMO_SUBCLASS_OLD_JUNGSEONG:
	case HANGULJAMO_SUBCLASS_EXTENDED_OLD_JUNGSEONG:
		return (HANGULJAMO_CLASS_JUNGSEONG);
	case HANGULJAMO_SUBCLASS_JONGSEONG:
	case HANGULJAMO_SUBCLASS_OLD_JONGSEONG:
	case HANGULJAMO_SUBCLASS_EXTENDED_OLD_JONGSEONG:
		return (HANGULJAMO_CLASS_JONGSEONG);
	case HANGULJAMO_SUBCLASS_NOT_HANGULJAMO:
		return (HANGULJAMO_CLASS_NOT_HANGULJAMO);
	}
	return (HANGULJAMO_CLASS_NOT_HANGULJAMO);
}

enum hanguljamo_state
hanguljamo_check_state(const struct utf8_data *p_ud, const struct utf8_data *ud)
{
	const u_char	*s;

	if (ud->size != 3)
		return (HANGULJAMO_STATE_NOT_HANGULJAMO);

	switch (hanguljamo_get_class(ud->data)) {
	case HANGULJAMO_CLASS_CHOSEONG:
		return (HANGULJAMO_STATE_CHOSEONG);
	case HANGULJAMO_CLASS_JUNGSEONG:
		if (p_ud->size < 3)
			return (HANGULJAMO_STATE_NOT_COMPOSABLE);
		s = p_ud->data + p_ud->size - 3;
		if (hanguljamo_get_class(s) == HANGULJAMO_CLASS_CHOSEONG)
			return (HANGULJAMO_STATE_COMPOSABLE);
		return (HANGULJAMO_STATE_NOT_COMPOSABLE);
	case HANGULJAMO_CLASS_JONGSEONG:
		if (p_ud->size < 3)
			return (HANGULJAMO_STATE_NOT_COMPOSABLE);
		s = p_ud->data + p_ud->size - 3;
		if (hanguljamo_get_class(s) == HANGULJAMO_CLASS_JUNGSEONG)
			return (HANGULJAMO_STATE_COMPOSABLE);
		return (HANGULJAMO_STATE_NOT_COMPOSABLE);
	case HANGULJAMO_CLASS_NOT_HANGULJAMO:
		return (HANGULJAMO_STATE_NOT_HANGULJAMO);
	}
	return (HANGULJAMO_STATE_NOT_HANGULJAMO);
}
