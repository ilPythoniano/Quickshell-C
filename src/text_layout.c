#include "font_int.h"
#include <hb-ot.h>
#include <locale.h>
#include <math.h>
#include <wctype.h>

typedef struct { uint32_t gid; Font* f; float dx, dy, adv; } Glyph;
enum { CL_SPACE = 1, CL_BREAK = 2, CL_TAB = 4, CL_IMG = 8 };
typedef struct { int s, e, g0, line; float x, adv; uint16_t gn, st; uint8_t lvl, fl; } Clus; // logical order; x is absolute within the layout
typedef struct { int c0, c1, vis, s, e; float x, y, w, h, base; } Line; // clusters [c0,c1); [vis,c1) hang
typedef struct { int line, g0, gn, st; float x; } Extra; // ellipses and list markers
typedef struct { GlyphRun* r; int st; } Drawn;
struct TextLayout {
	Doc d;
	Vec(Glyph) g;
	Vec(Clus) c;
	Vec(Line) l;
	Vec(Extra) x;
	Vec(Font*) fonts; // one reference each
	Vec(struct { float y; float x; float w; }) rules;
	TextInfo info;
	Vec(Drawn) cache; // for (cs, px, py)
	float cs, px, py;
};
typedef struct { uint32_t cp; int off, st; Font* f; hb_script_t sc; uint8_t lvl, ty; bool cut; } Ch;

static hb_buffer_t* hbuf;
static locale_t uloc;

static Font* own(TextLayout* t, Font* f) { // keeps a single reference per layout
	for (int i = t->fonts.n - 1; f && i >= 0; i--)
		if (t->fonts.d[i] == f) return font_unref(f), f;
	if (f) vec_push(&t->fonts, f);
	return f;
}
static Font* style_font(TextLayout* t, const Style* s, uint32_t cp, bool emoji, bool small) {
	FontSpec q = {.px = small ? roundf(s->px * 0.7f) : s->px};
	return own(t, fontset_font(fontset_get(str_c(s->family), s->weight, s->italic), cp, emoji, spec_px64(&q)));
}

static bool ignorable(uint32_t c) { return (c >= 0x200b && c <= 0x200f) || (c >= 0xfe00 && c <= 0xfe0f) || (c >= 0x202a && c <= 0x202e) || (c >= 0x2060 && c <= 0x206f) || c == 0xfeff || c == 0xad || (c >= 0xe0000 && c <= 0xe0fff); }
static bool joins(uint32_t c) { // stays in the font of the preceding character
	return ignorable(c) || (c >= 0x1f3fb && c <= 0x1f3ff) || c == 0x20e3;
}
static bool ideo(uint32_t c) { return (c >= 0x2e80 && c <= 0xa4cf && !(c >= 0x3001 && c <= 0x3002)) || (c >= 0xac00 && c <= 0xd7a3) || (c >= 0xf900 && c <= 0xfaff) || (c >= 0xff66 && c <= 0xff9f) || (c >= 0x20000 && c <= 0x3ffff) || (c >= 0x1f300 && c <= 0x1faff); }
enum { T_N, T_L, T_R, T_EN };
static int bidi_type(uint32_t c, hb_script_t s, hb_unicode_general_category_t g) {
	if (c == 0x200e) return T_L;
	if (c == 0x200f) return T_R;
	if ((c >= '0' && c <= '9') || (c >= 0x660 && c <= 0x669) || (c >= 0x6f0 && c <= 0x6f9)) return T_EN;
	if (s != HB_SCRIPT_COMMON && s != HB_SCRIPT_INHERITED && s != HB_SCRIPT_UNKNOWN) return hb_script_get_horizontal_direction(s) == HB_DIRECTION_RTL ? T_R : T_L;
	return g == HB_UNICODE_GENERAL_CATEGORY_PRIVATE_USE || g == HB_UNICODE_GENERAL_CATEGORY_OTHER_LETTER ? T_L : T_N;
}
static bool bidi(Ch* c, int n) { // simplified UAX #9 without explicit embeddings; returns the base direction
	bool base = false, any = false;
	for (int i = 0; i < n; i++)
		if (c[i].ty == T_L || c[i].ty == T_R) {
			base = c[i].ty == T_R;
			break;
		}
	int last = base ? T_R : T_L;
	for (int i = 0; i < n; i++) {
		if (c[i].ty == T_EN) c[i].lvl = last == T_R ? 2 : 0;
		else if (c[i].ty) last = c[i].ty, c[i].lvl = last == T_R ? 1 : base ? 2 : 0;
		any |= c[i].ty == T_R;
	}
	if (!any) return base;
	for (int i = 0; i < n;) {
		if (c[i].ty) { i++; continue; }
		int j = i;
		while (j < n && !c[j].ty) j++;
		bool l = i ? c[i - 1].lvl > 0 && !(c[i - 1].ty == T_L) : base, r = j < n ? c[j].lvl > 0 && !(c[j].ty == T_L) : base; // numbers act as R here
		uint8_t v = l == r ? (l ? 1 : base ? 2 : 0) : base;
		while (i < j) c[i++].lvl = v;
	}
	return base;
}

static int shape(TextLayout* t, const Ch* c, int n, const FontSpec* fs, float* adv) { // appends glyphs; returns the first
	int g0 = t->g.n;
	*adv = 0;
	if (!c->f) return g0;
	if (!hbuf) hbuf = hb_buffer_create();
	hb_buffer_clear_contents(hbuf);
	for (int i = 0; i < n; i++) hb_buffer_add(hbuf, c[i].cp, (unsigned) c[i].off);
	hb_buffer_set_content_type(hbuf, HB_BUFFER_CONTENT_TYPE_UNICODE);
	hb_buffer_set_direction(hbuf, c->lvl & 1 ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
	hb_buffer_set_script(hbuf, c->sc);
	hb_buffer_set_language(hbuf, hb_language_get_default());
	hb_feature_t ft[16];
	unsigned nf = 0;
	if (fs->letter_spacing != 0)
		for (int i = 0; i < 2; i++) hb_feature_from_string(i ? "clig=0" : "liga=0", 6, &ft[nf++]);
	for (const char* p = str_c(fs->features); *p && nf < LEN(ft);) {
		int k = (int) strcspn(p, ",");
		if (hb_feature_from_string(p, k, &ft[nf])) nf++;
		p += k + (p[k] == ',');
	}
	hb_shape(c->f->hb, hbuf, ft, nf);
	unsigned ng;
	hb_glyph_info_t* gi = hb_buffer_get_glyph_infos(hbuf, &ng);
	hb_glyph_position_t* gp = hb_buffer_get_glyph_positions(hbuf, &ng);
	for (unsigned i = 0; i < ng; i++) {
		Glyph g = {gi[i].codepoint, c->f, (float) gp[i].x_offset / 64, (float) -gp[i].y_offset / 64, (float) gp[i].x_advance / 64};
		*adv += g.adv;
		vec_push(&t->g, g);
	}
	return g0;
}
static Extra extra(TextLayout* t, const char* s, int st, const FontSpec* fs, float* adv) {
	Ch c[16];
	int n = 0;
	const char* e = s + strlen(s);
	while (s < e && n < LEN(c)) c[n] = (Ch) {.cp = utf8_next(&s, e), .off = n, .sc = HB_SCRIPT_COMMON}, n++;
	c[0].f = style_font(t, &t->d.st.d[st].s, c[0].cp, false, false);
	int g = shape(t, c, n, fs, adv);
	return (Extra) {.g0 = g, .gn = t->g.n - g, .st = st};
}

// Shapes one paragraph into clusters.
static void shape_para(TextLayout* t, Para* pa, const TextOpts* o, int* sti) {
	const FontSpec* fs = &o->font;
	hb_unicode_funcs_t* u = hb_unicode_funcs_get_default();
	Vec(Ch) v = {0};
	const char *b = t->d.text.d, *p = b + pa->start, *e = b + pa->end;
	bool word = true;
	while (p < e) {
		Ch c = {.off = (int) (p - b)};
		while (*sti + 1 < t->d.st.n && t->d.st.d[*sti + 1].at <= c.off) ++*sti;
		c.st = *sti;
		c.cp = utf8_next(&p, e);
		if (c.cp < 32 && c.cp != '\t') c.cp = 0x200b;
		const Style* s = &t->d.st.d[c.st].s;
		bool small = false;
		if (fs->caps) {
			uint32_t up = (uint32_t) towupper_l((wint_t) c.cp, uloc);
			c.cut = fs->caps == 4 && word; // Qt shapes the capital on its own
			if (fs->caps == 1 || c.cut) c.cp = up;
			else if (fs->caps == 2) c.cp = (uint32_t) towlower_l((wint_t) c.cp, uloc);
			else if (fs->caps == 3 && up != c.cp) c.cp = up, small = true;
			word = iswspace_l((wint_t) c.cp, uloc);
		}
		hb_unicode_general_category_t gc = hb_unicode_general_category(u, c.cp);
		c.sc = hb_unicode_script(u, c.cp);
		c.ty = (uint8_t) bidi_type(c.cp, c.sc, gc);
		bool mark = gc == HB_UNICODE_GENERAL_CATEGORY_NON_SPACING_MARK || gc == HB_UNICODE_GENERAL_CATEGORY_ENCLOSING_MARK || joins(c.cp);
		Ch* l = v.n ? &v.d[v.n - 1] : NULL;
		if (l && l->cp == 0x200d && l->st == c.st) mark = true; // ZWJ sequence
		if (l && c.sc == HB_SCRIPT_INHERITED) c.ty = l->ty;
		if (l && (c.sc == HB_SCRIPT_COMMON || c.sc == HB_SCRIPT_INHERITED)) c.sc = l->sc;
		if (l && l->sc == HB_SCRIPT_COMMON && c.sc != HB_SCRIPT_COMMON)
			for (int i = v.n - 1; i >= 0 && v.d[i].sc == HB_SCRIPT_COMMON; i--) v.d[i].sc = c.sc;
		const char* q = p;
		bool vs16 = p < e && utf8_next(&q, e) == 0xfe0f;
		bool emoji = vs16 || (c.cp >= 0x1f000 && c.cp <= 0x1faff);
		uint32_t want = c.cp == '\t' ? ' ' : c.cp;
		if (l && mark && l->f && l->st == c.st) c.f = l->f;
		else if (l && l->st == c.st && l->f && !small && !fs->caps && want == ' ') c.f = style_font(t, s, ' ', false, false);
		else c.f = style_font(t, s, ignorable(want) || s->img >= 0 ? 0 : want, emoji, small);
		vec_push(&v, c);
	}
	pa->rtl = bidi(v.d, v.n);
	for (int i = 0; i < v.n;) {
		Ch* c = &v.d[i];
		bool img = t->d.st.d[c->st].s.img >= 0;
		int j = i + 1;
		if (c->cp == '\t' || img) {
			vec_push(&t->c, ((Clus) {.s = c->off, .e = j < v.n ? v.d[j].off : pa->end, .g0 = t->g.n, .st = (uint16_t) MIN(c->st, 65535), .lvl = c->lvl,
				.adv = img ? t->d.imgs.d[t->d.st.d[c->st].s.img].w + 2 : 0, .fl = img ? CL_IMG | CL_BREAK : CL_TAB | CL_SPACE | CL_BREAK}));
			i = j;
			continue;
		}
		while (j < v.n && v.d[j].f == c->f && v.d[j].lvl == c->lvl && v.d[j].st == c->st && v.d[j].sc == c->sc && v.d[j].cut == c->cut && v.d[j].cp != '\t') j++;
		float adv;
		int g0 = shape(t, c, j - i, fs, &adv), ng = t->g.n - g0, first = t->c.n;
		bool rtl = c->lvl & 1;
		hb_glyph_info_t* gi = c->f ? hb_buffer_get_glyph_infos(hbuf, NULL) : NULL;
		for (int k = rtl ? ng - 1 : 0, ci = i; k >= 0 && k < ng;) { // glyphs → clusters, logical order
			int m = k, s = (int) gi[k].cluster;
			while (m >= 0 && m < ng && (int) gi[m].cluster == s) m += rtl ? -1 : 1;
			int end = m >= 0 && m < ng ? (int) gi[m].cluster : j < v.n ? v.d[j].off : pa->end;
			Clus cl = {.s = s, .e = end, .g0 = g0 + (rtl ? m + 1 : k), .gn = (uint16_t) MIN(abs(m - k), 65535), .st = (uint16_t) MIN(c->st, 65535), .lvl = c->lvl};
			while (ci < j - 1 && v.d[ci].off < s) ci++;
			uint32_t cp = v.d[ci].cp;
			int li = ci;
			while (li + 1 < v.n && v.d[li + 1].off < end) li++;
			uint32_t last = v.d[li].cp, next = li + 1 < v.n ? v.d[li + 1].cp : 0, prev = ci ? v.d[ci - 1].cp : 0;
			if (cp == ' ' || (cp >= 0x2000 && cp <= 0x200a && cp != 0x2007) || cp == 0x3000 || cp == 0x1680) cl.fl = CL_SPACE | CL_BREAK;
			else if (cp == 0x200b || last == 0x2014 || last == 0xad || (last == '-' && prev && prev != ' ' && !(next >= '0' && next <= '9')) || (last == '/' && iswalpha_l((wint_t) next, uloc))) cl.fl = CL_BREAK;
			else if ((ideo(last) && next != 0xa0 && !ignorable(next) && !iswpunct_l((wint_t) next, uloc)) || (ideo(next) && last != 0xa0 && !iswpunct_l((wint_t) last, uloc))) cl.fl = CL_BREAK;
			for (int g = cl.g0; g < cl.g0 + cl.gn; g++) cl.adv += t->g.d[g].adv;
			cl.adv += fs->letter_spacing + (cl.fl & CL_SPACE ? fs->word_spacing : 0);
			vec_push(&t->c, cl);
			k = m;
		}
		if (t->c.n > first) t->c.d[first].s = c->off;
		i = j;
	}
	vec_free(&v);
}

// Negative right bearing of the last glyph: Qt adds it to the line's width.
static float overhang(TextLayout* t, const Clus* c) {
	if (!c->gn || c->lvl & 1 || c->fl & CL_SPACE) return 0;
	const Glyph* g = &t->g.d[c->g0 + c->gn - 1];
	float x0, y0, x1, y1;
	return font_bounds(g->f, g->gid, &x0, &y0, &x1, &y1) ? MAX(0, x1 - roundf(g->adv)) : 0;
}

static void place(TextLayout* t, Line* l, const Para* pa, float width, bool snap, HAlign al, float gap0, float gapw, int skip0, int skip1, Extra* el) {
	int n = l->c1 - l->c0, li = (int) (l - t->l.d);
	// L2 reordering over cluster levels, with the ellipsis standing in for the skipped range.
	int* ord = xmalloc((size_t) (n + 1) * sizeof *ord);
	int m = 0, spaces = 0, maxl = 0;
	for (int i = l->c0; i < l->c1; i++) {
		if (el && i >= skip0 && i < skip1) {
			t->c.d[i].line = -1;
			if (i == skip0) ord[m++] = -1;
			continue;
		}
		if (i >= l->vis) t->c.d[i].lvl = pa->rtl;
		t->c.d[i].line = li;
		maxl = MAX(maxl, t->c.d[i].lvl);
		spaces += i < l->vis && t->c.d[i].fl & CL_SPACE;
		ord[m++] = i;
	}
	if (el && skip0 >= l->c1) ord[m++] = -1;
	#define LV(k) (ord[k] < 0 ? (int) pa->rtl : t->c.d[ord[k]].lvl)
	for (int v = MAX(maxl, pa->rtl); v > 0; v--)
		for (int i = 0; i < m; i++) {
			if (LV(i) < v) continue;
			int j = i;
			while (j < m && LV(j) >= v) j++;
			for (int a = i, z = j - 1; a < z; a++, z--) {
				int k = ord[a];
				ord[a] = ord[z], ord[z] = k;
			}
			i = j;
		}
	#undef LV
	float room = width >= 0 ? width - pa->indent - pa->rindent - l->w : 0, just = 0, x = pa->rtl ? pa->rindent : pa->indent;
	if (width >= 0) {
		if (al == ALIGN_JUSTIFY && l->c1 < gap0 && spaces && room > 0) just = room / (float) spaces, l->w += room;
		else if (al == ALIGN_HCENTER) x += room / 2;
		else if (al == ALIGN_RIGHT || (!al && pa->rtl) || (al == ALIGN_JUSTIFY && pa->rtl)) x += room;
	}
	if (snap) x = floorf(x * 64) / 64;
	l->x = x;
	if (pa->rtl) // hanging spaces sit left of the visible text
		for (int i = l->vis; i < l->c1; i++)
			if (width >= 0) x -= t->c.d[i].adv;
	for (int i = 0; i < m; i++) {
		if (ord[i] < 0) {
			el->x = x, el->line = li;
			vec_push(&t->x, *el);
			x += gapw;
			continue;
		}
		Clus* c = &t->c.d[ord[i]];
		c->x = x;
		if (ord[i] < l->vis && c->fl & CL_SPACE) c->adv += just;
		x += c->adv;
	}
	free(ord);
}

TextLayout* text_layout(const char* s, int len, const TextOpts* o) {
	if (!uloc) uloc = newlocale(LC_CTYPE_MASK, "C.UTF-8", (locale_t) 0);
	if (!uloc) uloc = newlocale(LC_CTYPE_MASK, "C", (locale_t) 0);
	TextLayout* t = xcalloc(1, sizeof *t);
	if (len < 0) len = s ? (int) MIN(strlen(s), 1u << 24) : 0;
	len = MIN(len, 1 << 22);
	const FontSpec* fs = &o->font;
	Style base;
	memset(&base, 0, sizeof base); // compared bytewise
	base.family = fs->family, base.px = (float) spec_px64(fs) / 64, base.weight = fs->weight > 0 ? fs->weight : 400, base.italic = fs->italic;
	base.link = base.img = -1;
	base.deco = (uint8_t) ((fs->underline ? DECO_UL : 0) | (fs->strikeout ? DECO_ST : 0) | (fs->overline ? DECO_OL : 0));
	TextFmt fmt = o->fmt == FMT_AUTO ? (might_be_rich(s ? s : "", len) ? FMT_STYLED : FMT_PLAIN) : o->fmt;
	doc_parse(&t->d, s ? s : "", len, fmt, o, &base);
	bool lim = o->width >= 0, wrap = lim && o->wrap != WRAP_NONE, elide = lim && o->elide != ELIDE_NONE;
	float tab = o->tab > 0 ? o->tab : 80, y = 0, margin = 0, lh = o->line_height > 0 ? o->line_height : 1;
	int sti = 0;
	bool stop = false;
	for (int pi = 0; pi < t->d.pa.n && !stop; pi++) {
		Para* pa = &t->d.pa.d[pi];
		int c0 = t->c.n;
		shape_para(t, pa, o, &sti);
		int end = t->c.n;
		if (pi) y += MAX(margin, pa->top);
		margin = pa->bottom;
		float avail = lim ? MAX(0, o->width - pa->indent - pa->rindent) : 0;
		HAlign al = pa->align ? (HAlign) pa->align : o->align;
		int c = c0;
		do {
			Line l = {.c0 = c, .s = c < end ? t->c.d[c].s : pa->end};
			float w = 0, bw = 0;
			int brk = -1, i = c;
			for (; i < end; i++) {
				Clus* k = &t->c.d[i];
				if (k->fl & CL_TAB) k->adv = (floorf(w / tab) + 1) * tab - w;
				if (wrap && !(k->fl & CL_SPACE) && w + k->adv + (o->editor ? overhang(t, k) : 0) > avail && i > c) {
					if (o->wrap == WRAP_ANYWHERE) break;
					if (brk > 0) {
						i = brk, w = bw;
						break;
					}
					if (o->wrap == WRAP_AUTO) break;
				}
				w += k->adv;
				if (k->fl & CL_BREAK) brk = i + 1, bw = w;
			}
			l.c1 = l.vis = i;
			if (wrap)
				while (l.vis > l.c0 && t->c.d[l.vis - 1].fl & CL_SPACE) w -= t->c.d[--l.vis].adv;
			int st = MIN(sti, t->d.st.n - 1);
			if (l.c0 < l.c1) st = t->c.d[l.c0].st;
			float asc = 0, desc = 0;
			Font* last = NULL;
			for (int k = l.c0; k < l.c1 || k == l.c0; k++) {
				const Clus* q = k < end ? &t->c.d[k] : NULL;
				if (k < l.c1 && q->fl & CL_IMG) continue;
				if (k == l.c0 || q->st != q[-1].st) {
					Font* f = style_font(t, &t->d.st.d[k < l.c1 ? q->st : st].s, 0, false, false);
					if (f) asc = MAX(asc, f->asc), desc = MAX(desc, f->desc);
				}
				for (int g = q && k < l.c1 ? q->g0 : 0; q && k < l.c1 && g < q->g0 + q->gn; g++)
					if (t->g.d[g].f != last) last = t->g.d[g].f, asc = MAX(asc, last->asc), desc = MAX(desc, last->desc);
			}
			for (int k = l.c0; k < l.c1; k++) // images stand on the descent line
				if (t->c.d[k].fl & CL_IMG) asc = MAX(asc, t->d.imgs.d[t->d.st.d[t->c.d[k].st].s.img].h - desc);
			l.h = o->line_height_fixed ? lh : ceilf(asc + desc) * lh;
			l.y = y, l.base = y + asc;
			bool more = l.c1 < end || pi + 1 < t->d.pa.n;
			bool lastl = (o->max_lines > 0 && t->l.n + 1 >= o->max_lines) || (elide && o->elide == ELIDE_RIGHT && o->height >= 0 && y + 2 * l.h > o->height);
			Extra el = {0};
			float ew = 0;
			int s0 = 0, s1 = 0;
			bool cut = false;
			float over = 0;
			if (lastl && more) t->info.truncated = stop = true;
			if (elide && (w > avail || (stop && o->elide == ELIDE_RIGHT))) {
				cut = t->info.truncated = true;
				l.c1 = l.vis = stop ? end : l.c1;
				el = extra(t, "…", st, fs, &ew);
				ew += fs->letter_spacing;
				float a = 0, z = 0, budget = avail - ew;
				s0 = l.c0, s1 = l.c1;
				float bs = o->elide == ELIDE_RIGHT ? 0 : o->elide == ELIDE_LEFT ? budget : budget / 2;
				while (s1 > s0 && z + t->c.d[s1 - 1].adv <= bs) z += t->c.d[--s1].adv;
				while (o->elide != ELIDE_LEFT && s0 < s1 && a + z + t->c.d[s0].adv <= budget) a += t->c.d[s0++].adv;
				if (s0 == s1) s0 = s1 = l.c1;
				w = a + z + ew;
			} else if (l.vis > l.c0) w += over = overhang(t, &t->c.d[l.vis - 1]);
			l.w = w;
			l.e = l.c1 < end ? t->c.d[l.c1].s : pa->end;
			vec_push(&t->l, l);
			place(t, &t->l.d[t->l.n - 1], pa, o->editor && lim ? o->width + over : o->width, o->editor, al, (float) (cut ? 0 : end), ew, s0, s1, cut ? &el : NULL);
			if (pa->marker >= 0 && c == c0) {
				char m[16];
				snprintf(m, sizeof m, pa->marker ? "%d." : "•", pa->marker);
				float mw;
				Extra x = extra(t, m, st, fs, &mw);
				x.line = t->l.n - 1;
				x.x = pa->rtl ? (lim ? o->width : w) - pa->rindent + 8 : pa->indent - 8 - mw;
				vec_push(&t->x, x);
			}
			if (pa->rule) {
				vec_grow(&t->rules, 1);
				t->rules.d[t->rules.n].x = pa->indent;
				t->rules.d[t->rules.n].y = y + floorf(l.h / 2);
				t->rules.d[t->rules.n++].w = lim ? avail : 0;
			}
			y += l.h;
			t->info.width = MAX(t->info.width, t->l.d[t->l.n - 1].w + pa->indent + pa->rindent);
			c = cut && !stop ? end : i;
		} while (c < end && !stop);
	}
	t->info.height = y;
	t->info.lines = t->l.n;
	t->info.baseline = t->l.n ? t->l.d[0].base : 0;
	return t;
}
static void cache_drop(TextLayout* t) {
	for (int i = 0; i < t->cache.n; i++) run_unref(t->cache.d[i].r);
	t->cache.n = 0;
}
void text_layout_free(TextLayout* t) {
	if (!t) return;
	cache_drop(t);
	vec_free(&t->cache);
	for (int i = 0; i < t->fonts.n; i++) font_unref(t->fonts.d[i]);
	for (int i = 0; i < t->d.links.n; i++) free(t->d.links.d[i]);
	for (int i = 0; i < t->d.imgs.n; i++) tex_unref(t->d.imgs.d[i].t);
	for (int i = 0; i < t->d.strs.n; i++) str_unref(t->d.strs.d[i]);
	vec_free(&t->fonts); vec_free(&t->d.links); vec_free(&t->d.imgs); vec_free(&t->d.strs); vec_free(&t->d.st); vec_free(&t->d.pa);
	vec_free(&t->g); vec_free(&t->c); vec_free(&t->l); vec_free(&t->x); vec_free(&t->rules);
	buf_free(&t->d.text);
	free(t);
}
TextInfo text_info(const TextLayout* t) { return t->info; }
const char* text_plain(const TextLayout* t, int* len) {
	*len = t->d.pa.n ? t->d.pa.d[t->d.pa.n - 1].end : 0;
	return t->d.text.d ? t->d.text.d : "";
}
bool text_is_br(const TextLayout* t, int off) {
	for (int i = 0; i < t->d.pa.n; i++)
		if (t->d.pa.d[i].end == off) return t->d.pa.d[i].br;
	return false;
}
static void html_text(Buf* b, const char* s, int n) {
	for (; n > 0; s++, n--) {
		const char* e = *s == '<' ? "&lt;" : *s == '>' ? "&gt;" : *s == '&' ? "&amp;" : *s == '"' ? "&quot;" : NULL;
		if (e) buf_puts(b, e);
		else buf_putc(b, *s);
	}
}
static void html_run(Buf* b, const TextLayout* t, const Style* s, const Style* base, int from, int to) {
	const char* link = s->link >= 0 ? t->d.links.d[s->link] : NULL;
	size_t at = b->n;
	if (link) buf_puts(b, "<a href=\""), html_text(b, link, (int) strlen(link)), buf_puts(b, "\">");
	size_t open = b->n;
	buf_puts(b, "<span style=\"");
	size_t none = b->n;
	if (strcmp(str_c(s->family), str_c(base->family))) buf_puts(b, " font-family:'"), html_text(b, str_c(s->family), (int) strlen(str_c(s->family))), buf_puts(b, "';");
	if (s->px != base->px) buf_printf(b, " font-size:%gpt;", s->px * .75);
	if (s->weight != base->weight) buf_printf(b, " font-weight:%d;", s->weight);
	if (s->italic != base->italic) buf_printf(b, " font-style:%s;", s->italic ? "italic" : "normal");
	if (s->deco != base->deco) buf_printf(b, " text-decoration:%s%s%s%s;", s->deco & DECO_UL ? " underline" : "", s->deco & DECO_OL ? " overline" : "", s->deco & DECO_ST ? " line-through" : "", s->deco ? "" : " none");
	if (s->has_color) buf_printf(b, " color:#%06x;", s->color & 0xffffff);
	bool span = b->n > none;
	if (span) buf_puts(b, "\">");
	else b->n = open;
	size_t body = b->n;
	if (s->img < 0) html_text(b, t->d.text.d + from, to - from);
	if (b->n == body) {
		b->n = at;
		return;
	}
	if (span) buf_puts(b, "</span>");
	if (link) buf_puts(b, "</a>");
}
char* text_html(const TextLayout* t, const FontSpec* f, int a, int b, bool part) {
	Buf o = {0};
	Style base = {.family = f->family, .px = (float) spec_px64(f) / 64, .weight = f->weight > 0 ? f->weight : 400, .italic = f->italic,
	    .deco = (uint8_t) ((f->underline ? DECO_UL : 0) | (f->strikeout ? DECO_ST : 0) | (f->overline ? DECO_OL : 0))};
	buf_puts(&o, "<!DOCTYPE HTML PUBLIC \"-//W3C//DTD HTML 4.0//EN\" \"http://www.w3.org/TR/REC-html40/strict.dtd\">\n<html><head><meta name=\"qrichtext\" content=\"1\" /><meta charset=\"utf-8\" /><style type=\"text/css\">\n"
	    "p, li { white-space: pre-wrap; }\nhr { height: 1px; border-width: 0; }\nli.unchecked::marker { content: \"\\2610\"; }\nli.checked::marker { content: \"\\2612\"; }\n</style></head><body");
	if (!part) buf_printf(&o, " style=\" font-family:'%s'; font-size:%gpt; font-weight:%d; font-style:%s;\"", f->family ? str_c(f->family) : "Sans Serif", base.px * .75, base.weight, base.italic ? "italic" : "normal");
	buf_puts(&o, ">");
	const char* list = NULL;
	bool inside = false, started = false;
	int n = t->d.pa.n, last = n - 1;
	while (last > 0 && t->d.pa.d[last].start > b) last--;
	for (int i = 0, si = 0; i <= last; i++) {
		const Para* p = &t->d.pa.d[i];
		if (p->end < a) continue;
		int from = MAX(p->start, a), to = MIN(p->end, b);
		if (!inside) {
			int j = i;
			while (j < last && t->d.pa.d[j].br) j++;
			const char* want = p->marker < 0 ? NULL : p->marker ? "ol" : "ul";
			if (list && list != want) buf_printf(&o, "</%s>", list), list = NULL;
			if (want && !list)
				buf_printf(&o, "\n<%s style=\"margin-top: 0px; margin-bottom: 0px; margin-left: 0px; margin-right: 0px; -qt-list-indent: %d;\">", want, MAX(1, (int) (p->indent / 40))), list = want;
			bool empty = p->start == p->end && !p->br && !p->rule;
			if (p->rule) buf_puts(&o, "\n<hr />");
			else {
				buf_printf(&o, "\n<%s%s style=\"%s margin-top:%gpx; margin-bottom:%gpx; margin-left:%gpx; margin-right:%gpx; -qt-block-indent:0; text-indent:0px;\">", list ? "li" : "p",
				    p->align == ALIGN_HCENTER ? " align=\"center\"" : p->align == ALIGN_RIGHT ? " align=\"right\"" : p->align == ALIGN_JUSTIFY ? " align=\"justify\"" : "",
				    empty ? "-qt-paragraph-type:empty;" : "", p->top, t->d.pa.d[j].bottom, list ? 0 : p->indent, p->rindent);
				if (part && !started) buf_puts(&o, "<!--StartFragment-->"), started = true;
				if (empty) buf_puts(&o, "<br />");
			}
		}
		for (; si < t->d.st.n; si++) {
			int s0 = MAX(from, t->d.st.d[si].at), s1 = si + 1 < t->d.st.n ? MIN(to, t->d.st.d[si + 1].at) : to;
			if (s0 < s1) html_run(&o, t, &t->d.st.d[si].s, &base, s0, s1);
			if (si + 1 >= t->d.st.n || t->d.st.d[si + 1].at > to) break;
		}
		inside = p->br && i < last;
		if (inside) buf_puts(&o, "<br />");
		else {
			if (part && i == last && started) buf_puts(&o, "<!--EndFragment-->");
			if (!p->rule) buf_puts(&o, list ? "</li>" : "</p>");
		}
	}
	if (list) buf_printf(&o, "</%s>", list);
	buf_puts(&o, "</body></html>");
	buf_putc(&o, 0);
	return o.d;
}
LineInfo text_line(const TextLayout* t, int i) {
	if (i < 0 || i >= t->l.n) return (LineInfo) {0};
	const Line* l = &t->l.d[i];
	return (LineInfo) {l->s, l->e, l->x, l->y, l->w, l->h, l->base};
}

// Glyph runs are kept in the layout: an unchanged text yields the same run ids, hence no damage.
typedef Vec(GlyphPos) PosVec;
static void add_glyphs(TextLayout* t, PosVec* v, int g0, int gn, float x, float base, float scale, RectF* b) {
	for (int i = g0; i < g0 + gn; i++) {
		const Glyph* g = &t->g.d[i];
		float dx = t->px + (x + g->dx) * scale, q = floorf(dx * 4 + 0.5f) / 4, ix = floorf(q);
		float by = roundf(t->py + base * scale) + roundf(g->dy * scale);
		Mask m = font_mask(g->f, g->gid, scale, g->f->color ? 0 : (int) ((q - ix) * 4));
		x += g->adv;
		if (!m.tex) continue;
		GlyphPos p = {tex_ref(m.tex), ix + (float) m.left - t->px, by - (float) m.top - t->py};
		float x0 = p.x / scale, y0 = p.y / scale, x1 = x0 + (float) m.tex->w / scale, y1 = y0 + (float) m.tex->h / scale;
		if (b->w > 0) x1 = MAX(x1, b->x + b->w), y1 = MAX(y1, b->y + b->h), x0 = MIN(x0, b->x), y0 = MIN(y0, b->y);
		*b = (RectF) {x0, y0, x1 - x0, y1 - y0};
		vec_push(v, p);
	}
}
static void flush(TextLayout* t, PosVec* v, RectF* b, float scale, int st) {
	if (v->n) {
		GlyphRun* r = run_new(v->n);
		memcpy(r->g, v->d, (size_t) v->n * sizeof *v->d);
		r->scale = scale, r->bounds = *b;
		vec_push(&t->cache, ((Drawn) {r, st}));
	}
	v->n = 0;
	*b = (RectF) {0};
}
void text_draw(TextLayout* t, DList* l, float x, float y, float scale, uint32_t color) {
	if (!(scale > 0)) scale = 1;
	float px = x * scale - floorf(x * scale), py = y * scale - floorf(y * scale);
	#define COL(k) (t->d.st.d[k].s.has_color ? t->d.st.d[k].s.color : color)
	#define SAME(a, b) (t->d.st.d[a].s.has_color == t->d.st.d[b].s.has_color && t->d.st.d[a].s.color == t->d.st.d[b].s.color)
	if (!t->cache.n || t->cs != scale || t->px != px || t->py != py) {
		cache_drop(t);
		t->cs = scale, t->px = px, t->py = py;
		PosVec v = {0};
		RectF b = {0};
		int st = -1;
		for (int i = 0; i < t->c.n; i++) {
			const Clus* c = &t->c.d[i];
			if (c->line < 0 || !c->gn || c->line >= t->l.n) continue;
			if (st >= 0 && st != c->st && !SAME(st, c->st)) flush(t, &v, &b, scale, st);
			st = c->st;
			add_glyphs(t, &v, c->g0, c->gn, c->x, t->l.d[c->line].base, scale, &b);
		}
		for (int i = 0; i < t->x.n; i++) {
			const Extra* c = &t->x.d[i];
			if (st >= 0 && st != c->st && !SAME(st, c->st)) flush(t, &v, &b, scale, st);
			st = c->st;
			add_glyphs(t, &v, c->g0, c->gn, c->x, t->l.d[c->line].base, scale, &b);
		}
		flush(t, &v, &b, scale, st);
		vec_free(&v);
	}
	for (int i = 0; i < t->cache.n; i++) dl_glyphs(l, t->cache.d[i].r, x, y, COL(t->cache.d[i].st));
	static const float r0[4];
	for (int i = 0; i < t->c.n; i++) { // images and decorations, merged over neighbouring clusters
		const Clus* c = &t->c.d[i];
		if (c->line < 0 || c->line >= t->l.n) continue;
		const Style* s = &t->d.st.d[c->st].s;
		float base = t->l.d[c->line].base;
		if (c->fl & CL_IMG) {
			const DocImg* m = &t->d.imgs.d[s->img];
			Font* f = style_font(t, s, 0, false, false);
			dl_image(l, m->t, (RectF) {0, 0, (float) m->t->w, (float) m->t->h}, (RectF) {x + c->x + 1, y + base + (f ? f->desc : 0) - m->h, m->w, m->h}, 1, FILTER_LINEAR);
		}
		if (!s->deco) continue;
		float a = c->x, z = c->x + c->adv;
		int st = c->st;
		while (i + 1 < t->c.n && t->c.d[i + 1].st == st && t->c.d[i + 1].line == c->line) i++, a = MIN(a, t->c.d[i].x), z = MAX(z, t->c.d[i].x + t->c.d[i].adv);
		Font* f = style_font(t, s, 0, false, false);
		if (!f) continue;
		float up, th;
		font_lines(f, &up, &th);
		th = MAX(1, roundf(th * scale)) / scale;
		float at[3] = {MAX(up, 1), -f->asc / 3, -f->asc};
		for (int k = 0; k < 3; k++)
			if (s->deco >> k & 1) dl_rrect(l, (RectF) {x + a, roundf((y + base + at[k]) * scale) / scale, z - a, th}, r0, COL(st), NULL, 0, 0);
	}
	for (int i = 0; i < t->rules.n; i++)
		dl_rrect(l, (RectF) {x + t->rules.d[i].x, y + t->rules.d[i].y, t->rules.d[i].w > 0 ? t->rules.d[i].w : t->info.width, 1}, r0, (color & 0xffffff) | (color >> 25) << 24, NULL, 0, 0);
	#undef COL
	#undef SAME
}

static int line_at(const TextLayout* t, float y) {
	int i = 0;
	while (i + 1 < t->l.n && y >= t->l.d[i + 1].y) i++;
	return i;
}
int text_hit(const TextLayout* t, float x, float y) {
	if (!t->l.n) return 0;
	int li = line_at(t, y), r = t->l.d[li].s;
	const Line* l = &t->l.d[li];
	float best = INFINITY;
	for (int i = l->c0; i < l->c1; i++) {
		const Clus* c = &t->c.d[i];
		if (c->line != li) continue;
		bool wrapped = i + 1 == l->c1 && c->fl & CL_SPACE && i + 1 < t->c.n && l->e == t->c.d[i + 1].s; // its end belongs to the next line
		for (int k = 0; k < 2 - wrapped; k++) {
			float d = fabsf(x - (c->x + ((k ^ (c->lvl & 1)) ? c->adv : 0)));
			if (d < best) best = d, r = k ? c->e : c->s;
		}
	}
	return r;
}
RectF text_cursor_rect(const TextLayout* t, int off) {
	if (!t->l.n) return (RectF) {0, 0, 1, 0};
	int li = t->l.n - 1;
	while (li > 0 && t->l.d[li].s > off) li--;
	const Line* l = &t->l.d[li];
	float x = l->x;
	for (int i = l->c0; i < l->c1; i++) {
		const Clus* c = &t->c.d[i];
		if (c->line != li) continue;
		bool rtl = c->lvl & 1;
		if (off >= c->s && off < c->e) {
			x = rtl ? c->x + c->adv : c->x;
			break;
		}
		if (off >= c->e) x = rtl ? c->x : c->x + c->adv;
	}
	return (RectF) {x, l->y, 1, l->h};
}
void text_selection_rects(const TextLayout* t, int a, int b, void (*fn)(void*, RectF), void* ud) {
	if (a > b) {
		int k = a;
		a = b, b = k;
	}
	for (int li = 0; li < t->l.n; li++) {
		const Line* l = &t->l.d[li];
		RectF r = {0};
		bool open = false;
		for (int i = l->c0; i < l->c1; i++) {
			const Clus* c = &t->c.d[i];
			if (c->line != li || c->e <= a || c->s >= b) continue;
			if (open && fabsf(c->x - (r.x + r.w)) < 0.01f) r.w += c->adv;
			else if (open && fabsf(c->x + c->adv - r.x) < 0.01f) r.x = c->x, r.w += c->adv;
			else {
				if (open) fn(ud, r);
				r = (RectF) {c->x, l->y, c->adv, l->h};
				open = true;
			}
		}
		if (open) fn(ud, r);
	}
}
const char* text_link_at(const TextLayout* t, float x, float y) {
	if (!t->l.n || y < 0 || y >= t->info.height) return NULL;
	int li = line_at(t, y);
	for (int i = t->l.d[li].c0; i < t->l.d[li].c1; i++) {
		const Clus* c = &t->c.d[i];
		if (c->line == li && x >= c->x && x < c->x + c->adv) return t->d.st.d[c->st].s.link >= 0 ? t->d.links.d[t->d.st.d[c->st].s.link] : NULL;
	}
	return NULL;
}
float text_advance(const FontSpec* f, const char* s, int len) {
	TextLayout* t = text_layout(s, len, &(TextOpts) {.font = *f, .width = -1, .height = -1, .elide = ELIDE_NONE});
	float w = 0;
	for (int i = 0; i < t->l.n; i++) {
		float k = 0;
		for (int c = t->l.d[i].c0; c < t->l.d[i].c1; c++) k += t->c.d[c].adv;
		w = MAX(w, k);
	}
	text_layout_free(t);
	return w;
}
RectF text_tight_bounds(const FontSpec* f, const char* s, int len) { // relative to the baseline origin
	TextLayout* t = text_layout(s, len, &(TextOpts) {.font = *f, .width = -1, .height = -1, .elide = ELIDE_NONE});
	float a = INFINITY, b = INFINITY, c = -INFINITY, d = -INFINITY;
	for (int i = 0; i < t->c.n; i++) {
		const Clus* k = &t->c.d[i];
		float x = k->x, y = t->l.d[k->line].base - t->info.baseline;
		for (int g = k->g0; g < k->g0 + k->gn; g++) {
			const Glyph* q = &t->g.d[g];
			float x0, y0, x1, y1;
			if (font_bounds(q->f, q->gid, &x0, &y0, &x1, &y1))
				a = MIN(a, x + q->dx + x0), b = MIN(b, y + q->dy + y0), c = MAX(c, x + q->dx + x1), d = MAX(d, y + q->dy + y1);
			x += q->adv;
		}
	}
	text_layout_free(t);
	return c > a ? (RectF) {a, b, c - a, d - b} : (RectF) {0};
}
