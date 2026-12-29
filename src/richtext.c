#include "font_int.h"
#include "image.h"
#include <ctype.h>
#include <math.h>
#include <strings.h>

enum { MAX_DEPTH = 64, MAX_IMGS = 32, MAX_IMG_PX = 2048 };
typedef struct { char name[12]; Style s; int align; } Open;
typedef struct {
	Doc* d;
	const TextOpts* o;
	bool css, md; // css: block margins of the document engine (FMT_RICH, markdown)
	Open st[MAX_DEPTH];
	int depth, skipped, pre, list[8], nlist, quote;
	bool space; // collapsed whitespace pending, in style sp
	Style sp;
	Para p;
	uint32_t link_color;
} P;

static const char* const known = " a address b big blockquote body br center cite code dd dfn div dl dt em font h1 h2 h3 h4 h5 h6 head hr html i "
	"img kbd li meta nobr ol p pre qt s samp small span strong style sub sup table tbody td tfoot th thead title tr tt u ul var ";
static bool is_known(const char* n) {
	char k[16];
	snprintf(k, sizeof k, " %s ", n);
	return *n && strstr(known, k);
}
bool might_be_rich(const char* s, int len) { // Qt::mightBeRichText
	int i = 0;
	while (i < len && isspace((unsigned char) s[i])) i++;
	if (len - i >= 5 && !strncasecmp(s + i, "<?xml", 5)) return true;
	for (; i < len && s[i] != '<' && s[i] != '\n'; i++)
		if (s[i] == '&' && len - i >= 4 && !memcmp(s + i, "&lt;", 4)) return true;
	if (i >= len || s[i] != '<') return false;
	const char* e = memchr(s + i, '>', (size_t) (len - i));
	if (!e) return false;
	char tag[12];
	int n = 0;
	for (const char* p = s + i + 1; p < e; p++) {
		if (isalnum((unsigned char) *p)) {
			if (n >= LEN(tag) - 1) return false;
			tag[n++] = (char) tolower((unsigned char) *p);
		} else if (n && (isspace((unsigned char) *p) || (*p == '/' && p + 1 == e))) break;
		else if (!isspace((unsigned char) *p) && (n || *p != '!')) return false;
	}
	tag[n] = 0;
	return is_known(tag);
}

static bool color_parse(const char* s, uint32_t* out) {
	static const struct { const char* n; uint32_t c; } names[] = {{"black", 0}, {"white", 0xffffff}, {"red", 0xff0000}, {"green", 0x8000}, {"blue", 0xff},
		{"yellow", 0xffff00}, {"cyan", 0xffff}, {"aqua", 0xffff}, {"magenta", 0xff00ff}, {"fuchsia", 0xff00ff}, {"gray", 0x808080}, {"grey", 0x808080},
		{"lightgray", 0xd3d3d3}, {"lightgrey", 0xd3d3d3}, {"darkgray", 0xa9a9a9}, {"darkgrey", 0xa9a9a9}, {"silver", 0xc0c0c0}, {"maroon", 0x800000},
		{"olive", 0x808000}, {"lime", 0xff00}, {"teal", 0x8080}, {"navy", 0x80}, {"purple", 0x800080}, {"orange", 0xffa500}, {"pink", 0xffc0cb},
		{"brown", 0xa52a2a}, {"gold", 0xffd700}, {"violet", 0xee82ee}, {"indigo", 0x4b0082}, {"coral", 0xff7f50}, {"salmon", 0xfa8072}, {"tomato", 0xff6347},
		{"crimson", 0xdc143c}, {"skyblue", 0x87ceeb}, {"steelblue", 0x4682b4}, {"lightblue", 0xadd8e6}, {"lightgreen", 0x90ee90}, {"darkred", 0x8b0000},
		{"darkgreen", 0x6400}, {"darkblue", 0x8b}, {"dodgerblue", 0x1e90ff}, {"orangered", 0xff4500}, {"turquoise", 0x40e0d0}, {"khaki", 0xf0e68c}};
	while (isspace((unsigned char) *s)) s++;
	if (*s == '#') {
		int n = 0;
		uint32_t v = 0;
		for (s++; isxdigit((unsigned char) *s) && n < 9; s++, n++) v = v << 4 | (uint32_t) (*s <= '9' ? *s - '0' : (*s | 32) - 'a' + 10);
		if (n == 3) v = (v >> 8 & 15) * 0x110000 | (v >> 4 & 15) * 0x1100 | (v & 15) * 0x11;
		else if (n != 6 && n != 8) return false;
		*out = n == 8 ? v : v | 0xff000000;
		return true;
	}
	int n = (int) strcspn(s, " ;\t\n");
	if (n == 11 && !strncasecmp(s, "transparent", 11)) return *out = 0, true;
	for (int i = 0; i < LEN(names); i++)
		if ((int) strlen(names[i].n) == n && !strncasecmp(s, names[i].n, (size_t) n)) return *out = names[i].c | 0xff000000, true;
	return false;
}

static Style* cur(P* p) { return &p->st[p->depth].s; }
static void put(P* p, const char* s, int n) { // appends text in the current style
	Doc* d = p->d;
	int at = (int) d->text.n;
	if (!d->st.n || memcmp(&d->st.d[d->st.n - 1].s, cur(p), sizeof(Style))) {
		if (d->st.n && d->st.d[d->st.n - 1].at == at) d->st.n--;
		vec_grow(&d->st, 1);
		d->st.d[d->st.n].at = at;
		memcpy(&d->st.d[d->st.n++].s, cur(p), sizeof(Style));
	}
	buf_add(&d->text, s, (size_t) n);
}
static void para_end(P* p) {
	Doc* d = p->d;
	put(p, "\n", 1);
	p->p.end = (int) d->text.n - 1;
	vec_push(&d->pa, p->p);
	p->p = (Para) {.start = (int) d->text.n, .indent = (float) (p->nlist + p->quote) * 40, .rindent = (float) p->quote * 40, .marker = -1, .align = p->st[p->depth].align};
	p->space = false;
}
static void put_space(P* p) {
	if (!p->space) return;
	Style keep;
	memcpy(&keep, cur(p), sizeof keep);
	memcpy(cur(p), &p->sp, sizeof keep);
	put(p, " ", 1);
	memcpy(cur(p), &keep, sizeof keep);
	p->space = false;
}
static bool at_start(P* p) { return (int) p->d->text.n == p->p.start; }
// Starts a block. The empty paragraph left by a closed block is reused.
static void block(P* p, float top) {
	if (!at_start(p) || p->p.marker >= 0) {
		if (at_start(p) && p->p.marker >= 0) return; // <li><p>
		para_end(p);
	}
	p->p.indent = (float) (p->nlist + p->quote) * 40;
	p->p.rindent = (float) p->quote * 40;
	p->p.align = p->st[p->depth].align;
	if (p->css) p->p.top = MAX(p->p.top, top);
}
static void block_end(P* p, float bottom) {
	if (at_start(p) && p->p.marker < 0) return;
	if (p->css) p->p.bottom = bottom;
	para_end(p);
}

static int entity(const char* s, const char* e, char* out) { // bytes consumed, 0 if not an entity
	static const struct { const char* n; uint32_t c; } t[] = {{"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}, {"nbsp", 0xa0},
		{"copy", 0xa9}, {"reg", 0xae}, {"trade", 0x2122}, {"hellip", 0x2026}, {"mdash", 0x2014}, {"ndash", 0x2013}, {"lsquo", 0x2018}, {"rsquo", 0x2019},
		{"ldquo", 0x201c}, {"rdquo", 0x201d}, {"laquo", 0xab}, {"raquo", 0xbb}, {"bull", 0x2022}, {"middot", 0xb7}, {"deg", 0xb0}, {"euro", 0x20ac},
		{"pound", 0xa3}, {"yen", 0xa5}, {"cent", 0xa2}, {"sect", 0xa7}, {"times", 0xd7}, {"divide", 0xf7}, {"plusmn", 0xb1}, {"larr", 0x2190}, {"uarr", 0x2191},
		{"rarr", 0x2192}, {"darr", 0x2193}, {"agrave", 0xe0}, {"aacute", 0xe1}, {"acirc", 0xe2}, {"atilde", 0xe3}, {"auml", 0xe4}, {"ccedil", 0xe7},
		{"egrave", 0xe8}, {"eacute", 0xe9}, {"ecirc", 0xea}, {"igrave", 0xec}, {"iacute", 0xed}, {"ograve", 0xf2}, {"oacute", 0xf3}, {"ouml", 0xf6},
		{"ugrave", 0xf9}, {"uacute", 0xfa}, {"uuml", 0xfc}, {"ntilde", 0xf1}, {"szlig", 0xdf}, {"Agrave", 0xc0}, {"Egrave", 0xc8}, {"Eacute", 0xc9},
		{"Auml", 0xc4}, {"Ouml", 0xd6}, {"Uuml", 0xdc}, {"zwnj", 0x200c}, {"zwj", 0x200d}};
	const char* q = memchr(s, ';', (size_t) MIN(e - s, 12));
	if (!q || q < s + 2) return 0;
	uint32_t c = 0;
	if (s[1] == '#') {
		bool hex = (s[2] | 32) == 'x';
		const char* k = s + 2 + hex;
		if (k == q) return 0;
		for (; k < q; k++) {
			if (hex ? !isxdigit((unsigned char) *k) : !isdigit((unsigned char) *k)) return 0;
			c = MIN(c, 0x1000000u) * (hex ? 16 : 10) + (uint32_t) (*k <= '9' ? *k - '0' : (*k | 32) - 'a' + 10);
		}
		if (!c || c > 0x10ffff || (c >= 0xd800 && c < 0xe000)) c = 0xfffd;
	} else
		for (int i = 0; i < LEN(t) && !c; i++)
			if ((int) strlen(t[i].n) == q - s - 1 && !memcmp(t[i].n, s + 1, strlen(t[i].n))) c = t[i].c;
	return c ? (out[utf8_put(out, c)] = 0, (int) (q - s) + 1) : 0;
}

// Attribute value (entities decoded) into out; false if absent.
static bool attr(const char* s, const char* e, const char* name, char* out, int cap) {
	size_t nl = strlen(name);
	while (s < e) {
		while (s < e && (isspace((unsigned char) *s) || *s == '/')) s++;
		const char* n = s;
		while (s < e && *s != '=' && !isspace((unsigned char) *s)) s++;
		size_t l = (size_t) (s - n);
		while (s < e && isspace((unsigned char) *s)) s++;
		if (s >= e || *s != '=') {
			if (s == n) s++;
			continue;
		}
		for (s++; s < e && isspace((unsigned char) *s);) s++;
		char q = s < e && (*s == '"' || *s == '\'') ? *s++ : 0;
		const char* v = s;
		while (s < e && (q ? *s != q : !isspace((unsigned char) *s))) s++;
		if (l == nl && !strncasecmp(n, name, nl)) {
			int k = 0;
			while (v < s && k < cap - 5) {
				int c = *v == '&' ? entity(v, s, out + k) : 0;
				if (c) k += (int) strlen(out + k), v += c;
				else out[k++] = *v++;
			}
			out[k] = 0;
			return true;
		}
		if (q && s < e) s++;
	}
	return false;
}
static float base_px(P* p) { return p->st[0].s.px; }
static void set_family(P* p, const char* f) {
	Str* s = str_new(f);
	vec_push(&p->d->strs, s);
	cur(p)->family = s;
}
static void css(P* p, char* v) {
	Style* s = cur(p);
	char* save = NULL;
	for (char* d = strtok_r(v, ";", &save); d; d = strtok_r(NULL, ";", &save)) {
		char* c = strchr(d, ':');
		if (!c) continue;
		*c++ = 0;
		while (isspace((unsigned char) *d)) d++;
		while (isspace((unsigned char) *c)) c++;
		size_t n = strcspn(d, " \t\n");
		d[n] = 0;
		if (!strcasecmp(d, "color")) s->has_color |= color_parse(c, &s->color);
		else if (!strcasecmp(d, "font-weight")) s->weight = !strncasecmp(c, "bold", 4) ? 700 : isdigit((unsigned char) *c) ? CLAMP(atoi(c), 1, 1000) : 400;
		else if (!strcasecmp(d, "font-style")) s->italic = !strncasecmp(c, "italic", 6) || !strncasecmp(c, "oblique", 7);
		else if (!strcasecmp(d, "font-family")) set_family(p, c);
		else if (!strcasecmp(d, "text-decoration")) s->deco = (uint8_t) ((strcasestr(c, "underline") ? DECO_UL : 0) | (strcasestr(c, "line-through") ? DECO_ST : 0) | (strcasestr(c, "overline") ? DECO_OL : 0));
		else if (!strcasecmp(d, "font-size")) {
			char* u;
			float f = strtof(c, &u);
			if (!(f > 0)) continue;
			s->px = CLAMP(!strncasecmp(u, "pt", 2) ? f * 96 / 72 : !strncasecmp(u, "em", 2) ? f * s->px : *u == '%' ? f * s->px / 100 : f, 1, 512);
		}
	}
}
static int align_of(const char* v) { return !strcasecmp(v, "center") ? ALIGN_HCENTER : !strcasecmp(v, "right") ? ALIGN_RIGHT : !strcasecmp(v, "justify") ? ALIGN_JUSTIFY : ALIGN_LEFT; }

static void image(P* p, const char* a, const char* e) {
	Doc* d = p->d;
	char v[4096], n[16];
	if (d->imgs.n >= MAX_IMGS || !attr(a, e, "src", v, sizeof v)) return;
	float w = attr(a, e, "width", n, sizeof n) ? CLAMP(strtof(n, NULL), 0, MAX_IMG_PX) : 0, h = attr(a, e, "height", n, sizeof n) ? CLAMP(strtof(n, NULL), 0, MAX_IMG_PX) : 0;
	char* path = url_to_path(v);
	if (!path && !strstr(v, ":/") && p->o->base_dir) path = path_join(p->o->base_dir, v);
	ImgFrames* f = NULL;
	if (path) {
		f = img_decode_file(path, 0, 0, false, NULL);
		if (f && f->n && (f->w > MAX_IMG_PX || f->h > MAX_IMG_PX)) img_frames_free(f), f = NULL;
	}
	free(path);
	if (!f || f->n < 1) return img_frames_free(f);
	if (!(w > 0) && !(h > 0)) w = (float) f->w, h = (float) f->h;
	else if (!(w > 0)) w = h * (float) f->w / (float) MAX(f->h, 1);
	else if (!(h > 0)) h = w * (float) f->h / (float) MAX(f->w, 1);
	vec_push(&d->imgs, ((DocImg) {tex_ref(f->f[0]), MIN(w, MAX_IMG_PX), MIN(h, MAX_IMG_PX)}));
	img_frames_free(f);
	put_space(p);
	int keep = cur(p)->img;
	cur(p)->img = d->imgs.n - 1;
	put(p, "\xef\xbf\xbc", 3);
	cur(p)->img = keep;
}

static void close_tag(P* p, const char* t) {
	int i = p->depth;
	while (i > 0 && strcmp(p->st[i].name, t)) i--;
	bool h = t[0] == 'h' && t[1] >= '1' && t[1] <= '6';
	if (!i) return;
	float m = p->md ? 6 : 12;
	if (h) block_end(p, t[1] >= '5' ? 4 : m);
	else if (!strcmp(t, "p")) block_end(p, m);
	else if (!strcmp(t, "div") || !strcmp(t, "center") || !strcmp(t, "li")) block_end(p, p->md ? 6 : 0);
	else if (!strcmp(t, "pre")) {
		p->pre = MAX(0, p->pre - 1);
		block_end(p, m);
	} else if (!strcmp(t, "ul") || !strcmp(t, "ol") || !strcmp(t, "blockquote")) {
		block_end(p, m);
		if (t[0] == 'b') p->quote = MAX(0, p->quote - 1);
		else p->nlist = MAX(0, p->nlist - 1);
		p->p.indent = (float) (p->nlist + p->quote) * 40, p->p.rindent = (float) p->quote * 40;
		if (p->css && p->d->pa.n) p->d->pa.d[p->d->pa.n - 1].bottom = MAX(p->d->pa.d[p->d->pa.n - 1].bottom, p->nlist ? 0 : m);
	}
	p->depth = i - 1;
	p->p.align = at_start(p) ? p->st[p->depth].align : p->p.align;
}
static void tag(P* p, const char* t, const char* a, const char* e) {
	static const float sizes[] = {0.7f, 0.8f, 1, 1.2f, 1.5f, 2, 2.4f};
	char v[1024];
	if (!strcmp(t, "br")) {
		p->p.br = true;
		return para_end(p);
	}
	if (!strcmp(t, "img")) return image(p, a, e);
	if (!strcmp(t, "hr")) {
		block(p, 0);
		p->p.rule = true;
		return para_end(p);
	}
	if (!is_known(t)) return;
	if (!strcmp(t, "li") || !strcmp(t, "p"))
		for (int i = p->depth; i > 0 && strcmp(p->st[i].name, "ul") && strcmp(p->st[i].name, "ol"); i--)
			if (!strcmp(p->st[i].name, t)) { // implied end tag
				close_tag(p, t);
				break;
			}
	if (p->depth + 1 >= MAX_DEPTH) return;
	p->st[p->depth + 1] = p->st[p->depth];
	p->depth++;
	snprintf(p->st[p->depth].name, sizeof p->st[0].name, "%s", t);
	Style* s = cur(p);
	if (attr(a, e, "align", v, sizeof v)) p->st[p->depth].align = align_of(v);
	float m = p->md ? 0 : 12;
	if (!strcmp(t, "b") || !strcmp(t, "strong") || !strcmp(t, "th")) s->weight = 700;
	else if (!strcmp(t, "i") || !strcmp(t, "em") || !strcmp(t, "cite") || !strcmp(t, "var") || !strcmp(t, "dfn")) s->italic = true;
	else if (!strcmp(t, "u")) s->deco |= DECO_UL;
	else if (!strcmp(t, "s")) s->deco |= DECO_ST;
	else if (!strcmp(t, "code") || !strcmp(t, "tt") || !strcmp(t, "kbd") || !strcmp(t, "samp")) set_family(p, "monospace");
	else if (!strcmp(t, "big") || !strcmp(t, "small")) s->px = CLAMP(s->px * (t[0] == 'b' ? 1.2f : 0.8f), 1, 512);
	else if (!strcmp(t, "font")) {
		if (attr(a, e, "color", v, sizeof v)) s->has_color |= color_parse(v, &s->color);
		if (attr(a, e, "face", v, sizeof v)) set_family(p, v);
		if (attr(a, e, "size", v, sizeof v)) {
			int n = CLAMP(atoi(v), -7, 7);
			s->px = base_px(p) * sizes[CLAMP(v[0] == '+' || v[0] == '-' ? n + 2 : n - 1, 0, 6)];
		}
	} else if (!strcmp(t, "a")) {
		if (attr(a, e, "href", v, sizeof v)) {
			vec_push(&p->d->links, xstrdup(v));
			s->link = p->d->links.n - 1;
			s->deco |= DECO_UL;
			s->color = p->link_color;
			s->has_color = true;
		}
	} else if (t[0] == 'h' && t[1] >= '1' && t[1] <= '6') {
		static const float hs[] = {2, 1.5f, 1.2f, 1, 0.8f, 0.7f}, top[] = {18, 16, 14, 12, 12, 12};
		s->px = base_px(p) * hs[t[1] - '1'];
		s->weight = 700;
		block(p, p->md ? 0 : top[t[1] - '1']);
	} else if (!strcmp(t, "p")) block(p, m);
	else if (!strcmp(t, "div") || !strcmp(t, "center")) {
		if (t[0] == 'c') p->st[p->depth].align = ALIGN_HCENTER;
		block(p, 0);
	} else if (!strcmp(t, "pre")) {
		set_family(p, "monospace");
		block(p, m);
		p->pre++;
	} else if (!strcmp(t, "blockquote")) {
		if (!at_start(p)) para_end(p);
		p->quote = MIN(p->quote + 1, 8);
		block(p, m);
	} else if (!strcmp(t, "ul") || !strcmp(t, "ol")) {
		if (!at_start(p)) para_end(p);
		if (p->nlist < LEN(p->list)) p->list[p->nlist++] = t[0] == 'o' ? 1 : 0;
		block(p, p->nlist == 1 ? m : 0);
	} else if (!strcmp(t, "li")) {
		if (p->p.marker >= 0) para_end(p);
		block(p, 0);
		int* l = p->nlist ? &p->list[p->nlist - 1] : NULL;
		p->p.marker = l && *l ? (*l)++ : 0;
	} else if (!strcmp(t, "tr")) block(p, 0);
	else if (!strcmp(t, "td")) p->space = !at_start(p), memcpy(&p->sp, cur(p), sizeof(Style));
	if (attr(a, e, "style", v, sizeof v)) css(p, v);
}

static void html(P* p, const char* s, const char* e) {
	while (s < e && p->d->text.n < 1u << 22) {
		char c = *s, ent[8];
		int n;
		if (c == '<') {
			if (e - s >= 4 && !memcmp(s, "<!--", 4)) {
				const char* q = memmem(s + 4, (size_t) (e - s - 4), "-->", 3);
				s = q ? q + 3 : e;
				continue;
			}
			bool close = s + 1 < e && s[1] == '/';
			const char* a = s + 1 + close;
			char name[12];
			for (n = 0; a < e && isalnum((unsigned char) *a) && n < LEN(name) - 1; a++) name[n++] = (char) tolower((unsigned char) *a);
			name[n] = 0;
			if (n || (a < e && (*a == '!' || *a == '?'))) {
				char q = 0;
				const char* z = a;
				for (; z < e && (q || *z != '>'); z++)
					if (q ? *z == q : *z == '"' || *z == '\'') q = q ? 0 : *z;
				if (z == e && q && !(z = memchr(a, '>', (size_t) (e - a)))) z = e; // unbalanced quote
				if (close) close_tag(p, name);
				else tag(p, name, a, z);
				s = z < e ? z + 1 : e;
				if (!close && (!strcmp(name, "style") || !strcmp(name, "title") || !strcmp(name, "script"))) {
					const char* k = memmem(s, (size_t) (e - s), "</", 2);
					s = k ? k : e;
				}
				continue;
			}
		}
		if (c == '\n' && p->pre) {
			para_end(p);
			s++;
			continue;
		}
		if ((c == ' ' || c == '\n' || c == '\t' || c == '\r') && !p->pre) {
			if (!p->space && !at_start(p)) p->space = true, memcpy(&p->sp, cur(p), sizeof(Style));
			s++;
			continue;
		}
		put_space(p);
		if (c == '&' && (n = entity(s, e, ent))) {
			put(p, ent, (int) strlen(ent));
			s += n;
			continue;
		}
		const char* q = s + 1;
		while (q < e && !strchr("<& \n\t\r", *q)) q++;
		put(p, s, (int) (q - s));
		s = q;
	}
}

// Markdown is rewritten to the HTML above.
static void md_inline(Buf* b, const char* s, const char* e, int depth) {
	static const struct { const char *m, *t; } em[] = {{"**", "b"}, {"__", "b"}, {"~~", "s"}, {"*", "i"}, {"_", "i"}};
	const char* start = s;
	while (s < e) {
		const char* q;
		if (*s == '\\' && s + 1 < e && ispunct((unsigned char) s[1])) {
			if (s[1] == '<') buf_puts(b, "&lt;");
			else if (s[1] == '&') buf_puts(b, "&amp;");
			else buf_putc(b, s[1]);
			s += 2;
			continue;
		}
		if (*s == '`' && (q = memchr(s + 1, '`', (size_t) (e - s - 1)))) {
			buf_puts(b, "<code>");
			for (s++; s < q; s++)
				if (*s == '<') buf_puts(b, "&lt;");
				else if (*s == '&') buf_puts(b, "&amp;");
				else buf_putc(b, *s);
			buf_puts(b, "</code>");
			s = q + 1;
			continue;
		}
		bool img = *s == '!' && s + 1 < e && s[1] == '[';
		if (*s == '[' || img) {
			const char *t = s + 1 + img, *m = memmem(t, (size_t) (e - t), "](", 2), *z = m ? memchr(m, ')', (size_t) (e - m)) : NULL;
			if (z && depth < 8) {
				buf_puts(b, img ? "<img src=\"" : "<a href=\"");
				for (const char* k = m + 2; k < z && *k != ' ' && *k != '"'; k++) buf_putc(b, *k);
				buf_puts(b, "\">");
				if (!img) {
					md_inline(b, t, m, depth + 1);
					buf_puts(b, "</a>");
				}
				s = z + 1;
				continue;
			}
		}
		int i = 0;
		for (; i < LEN(em); i++) {
			size_t n = strlen(em[i].m);
			if ((size_t) (e - s) <= 2 * n || memcmp(s, em[i].m, n) || isspace((unsigned char) s[n])) continue;
			if (*s == '_' && s > start && isalnum((unsigned char) s[-1])) continue; // snake_case
			for (q = s + n; (q = memmem(q, (size_t) (e - q), em[i].m, n)) && (q == s + n || isspace((unsigned char) q[-1]));) q++;
			if (!q || depth >= 8) continue;
			buf_printf(b, "<%s>", em[i].t);
			md_inline(b, s + n, q, depth + 1);
			buf_printf(b, "</%s>", em[i].t);
			s = q + n;
			break;
		}
		if (i < LEN(em)) continue;
		if (*s == '<' && !(s + 1 < e && (isalpha((unsigned char) s[1]) || s[1] == '/'))) buf_puts(b, "&lt;");
		else buf_putc(b, *s);
		s++;
	}
}
static void markdown(Buf* b, const char* s, const char* e) {
	const char* open = NULL; // block being continued
	Buf para = {0};
	bool fence = false;
	for (; s <= e && b->n < 1u << 22;) {
		const char* nl = s < e ? memchr(s, '\n', (size_t) (e - s)) : NULL;
		const char *z = nl ? nl : e, *t = s;
		while (t < z && (*t == ' ' || *t == '\t')) t++;
		int h = 0, d = 0;
		while (t + h < z && t[h] == '#') h++;
		while (t + d < z && isdigit((unsigned char) t[d]) && d < 9) d++;
		bool ul = z - t >= 2 && strchr("-*+", *t) && t[1] == ' ', ol = d && z - t > d + 1 && (t[d] == '.' || t[d] == ')') && t[d + 1] == ' ';
		bool code = z - t >= 3 && !memcmp(t, "```", 3), hd = h && h <= 6 && t + h < z && t[h] == ' ', q = t < z && *t == '>';
		bool rule = z - t >= 3 && (*t == '-' || *t == '*' || *t == '_');
		for (const char* k = t; rule && k < z; k++) rule = *k == *t || *k == ' ';
		if (!fence && (t == z || ul || ol || code || hd || rule || (q && !para.n))) { // flush
			if (para.n) md_inline(b, para.d, para.d + para.n, 0), buf_printf(b, "</%s>", open && *open == 'l' ? "li" : "p");
			para.n = 0;
			if (open && (*open == 'q' || (*open == 'l' && !(ul && open[1] == 'u') && !(ol && open[1] == 'o') && t != z))) buf_puts(b, *open == 'q' ? "</blockquote>" : open[1] == 'u' ? "</ul>" : "</ol>"), open = NULL;
		}
		if (code) buf_puts(b, (fence = !fence) ? "<pre>" : "</pre>");
		else if (fence) {
			for (; s < z; s++)
				if (*s == '<') buf_puts(b, "&lt;");
				else if (*s == '&') buf_puts(b, "&amp;");
				else buf_putc(b, *s);
			if (nl && !(e - nl > 3 && !memcmp(nl + 1, "```", 3))) buf_putc(b, '\n');
		} else if (rule) buf_puts(b, "<hr>");
		else if (hd) {
			buf_printf(b, "<h%d>", h);
			md_inline(b, t + h + 1, z, 0);
			buf_printf(b, "</h%d>", h);
		} else if (t < z) {
			if (ul || ol) {
				if (!open) buf_puts(b, ul ? "<ul>" : "<ol>");
				open = ul ? "lu" : "lo";
				buf_puts(b, "<li>");
				t += ul ? 2 : d + 2;
			} else if (q) {
				if (!open) buf_puts(b, "<blockquote><p>");
				open = "q";
				for (t++; t < z && *t == ' ';) t++;
			} else if (!para.n) buf_puts(b, "<p>");
			if (para.n) buf_putc(&para, ' ');
			buf_add(&para, t, (size_t) (z - t));
		}
		if (!nl) break;
		s = nl + 1;
	}
	if (para.n) md_inline(b, para.d, para.d + para.n, 0);
	buf_free(&para);
}

void doc_parse(Doc* d, const char* s, int len, TextFmt fmt, const TextOpts* o, const Style* base) {
	P* p = xcalloc(1, sizeof *p);
	p->d = d, p->o = o, p->p.marker = -1;
	p->link_color = o->link_color ? o->link_color : 0xff0000ff;
	memcpy(&p->st[0].s, base, sizeof(Style));
	d->rich = fmt != FMT_PLAIN;
	Buf b = {0};
	if (fmt == FMT_PLAIN) {
		for (const char *e = s + len, *q; s <= e; s = q + 1) {
			q = s < e ? memchr(s, '\n', (size_t) (e - s)) : NULL;
			if (!q) {
				put(p, s, (int) (e - s));
				break;
			}
			put(p, s, (int) (q - s));
			para_end(p);
		}
	} else {
		p->css = fmt != FMT_STYLED;
		if ((p->md = fmt == FMT_MARKDOWN)) {
			markdown(&b, s, s + len);
			s = b.d ? b.d : "", len = (int) b.n;
		}
		html(p, s, s + len);
	}
	// A closed last block leaves an empty paragraph: Qt's StyledText shows it, the document engine does not.
	if (!(p->css && at_start(p) && d->pa.n && !p->p.rule && p->p.marker < 0)) {
		p->p.end = (int) d->text.n;
		vec_push(&d->pa, p->p);
	}
	if (!d->st.n) put(p, "", 0);
	buf_add(&d->text, "", 0);
	buf_free(&b);
	free(p);
}
