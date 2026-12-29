#include "qml_parse.h"
#include <ctype.h>

typedef enum { T_EOF, T_ID, T_NUM, T_STR, T_TPL, T_RE, T_PUNCT } TokT;
typedef struct { TokT t; const char *s, *e; int line; bool nl; /* newline before */ } Tok;
typedef struct {
	const char *src, *end;
	Vec(Tok) toks;
	int p;
	char* error;
	int error_line;
	int depth, nested;
} P;

static void fail(P* p, int line, const char* fmt, ...) PRINTF(3, 4);
static void fail(P* p, int line, const char* fmt, ...) {
	if (p->error) return;
	va_list ap;
	va_start(ap, fmt);
	if (vasprintf(&p->error, fmt, ap) < 0) p->error = NULL;
	va_end(ap);
	p->error_line = line;
}

static bool idstart(unsigned char c) { return isalpha(c) || c == '_' || c == '$' || c >= 0x80; }
static bool idpart(unsigned char c) { return idstart(c) || isdigit(c); }
static bool tis(const Tok* t, const char* s) {
	size_t n = strlen(s);
	return t->t != T_STR && t->t != T_TPL && (size_t) (t->e - t->s) == n && !memcmp(t->s, s, n);
}

// A '/' starts a regex unless the previous token ends an operand.
static bool regex_ok(const Tok* t) {
	if (!t) return true;
	if (t->t == T_NUM || t->t == T_STR || t->t == T_TPL || t->t == T_RE) return false;
	if (t->t == T_ID) {
		static const char* kw[] = {"return", "typeof", "case", "in", "of", "delete", "void", "throw", "new", "else", "do", "instanceof"};
		for (int i = 0; i < LEN(kw); i++)
			if (tis(t, kw[i])) return true;
		return false;
	}
	return !(tis(t, ")") || tis(t, "]") || tis(t, "}") || tis(t, "++") || tis(t, "--"));
}

static const char* skip_regex(P* p, const char* s) { // from its '/' to behind its flags
	bool cls = false;
	const char* e = s + 1;
	while (e < p->end && *e != '\n' && (cls || *e != '/')) {
		if (*e == '\\' && e + 1 < p->end) e++;
		else if (*e == '[') cls = true;
		else if (*e == ']') cls = false;
		e++;
	}
	if (e < p->end) e++;
	while (e < p->end && idpart((unsigned char) *e)) e++;
	return e;
}
// Returns the end of a template literal starting at '`', skipping nested ${...}.
static const char* skip_template(P* p, const char* s, int* line);
static const char* lex_code(P* p, const char* s, int* line, bool inner);
static const char* skip_string(P* p, const char* s, int* line) {
	char q = *s++;
	while (s < p->end && *s != q) {
		if (*s == '\\' && s + 1 < p->end) s++;
		if (*s == '\n') ++*line;
		s++;
	}
	return s < p->end ? s + 1 : s;
}
static const char* skip_template(P* p, const char* s, int* line) {
	s++;
	while (s < p->end && *s != '`') {
		if (*s == '\n') ++*line;
		if (*s == '\\' && s + 1 < p->end) {
			*line += s[1] == '\n';
			s += 2;
			continue;
		}
		if (*s == '$' && s + 1 < p->end && s[1] == '{') {
			s = lex_code(p, s + 2, line, true);
			continue;
		}
		s++;
	}
	return s < p->end ? s + 1 : s;
}

// Adds the tokens from `s` on. `inner`: the code of a `${...}`, whose tokens are only looked at; stops behind its '}'.
static const char* lex_code(P* p, const char* s, int* line_, bool inner) {
	int line = *line_, first = p->toks.n, depth = 0;
	bool nl = true;
	if (inner && ++p->nested > 100) {
		fail(p, line, "templates nested too deeply");
		return p->end;
	}
	while (s < p->end) {
		unsigned char c = (unsigned char) *s;
		if (c == '\n') {
			line++;
			nl = true;
			s++;
			continue;
		}
		if (isspace(c)) {
			s++;
			continue;
		}
		if (c == '/' && s + 1 < p->end && s[1] == '/') {
			while (s < p->end && *s != '\n') s++;
			continue;
		}
		if (c == '/' && s + 1 < p->end && s[1] == '*') {
			s += 2;
			while (s + 1 < p->end && !(s[0] == '*' && s[1] == '/')) {
				if (*s == '\n') {
					line++;
					nl = true;
				}
				s++;
			}
			s = MIN(s + 2, p->end);
			continue;
		}
		Tok t = {T_PUNCT, s, s + 1, line, nl};
		nl = false;
		if (idstart(c)) {
			t.t = T_ID;
			while (t.e < p->end && idpart((unsigned char) *t.e)) t.e++;
		} else if (isdigit(c) || (c == '.' && s + 1 < p->end && isdigit((unsigned char) s[1]))) {
			t.t = T_NUM;
			while (t.e < p->end
			       && (idpart((unsigned char) *t.e) || *t.e == '.'
			           || ((*t.e == '+' || *t.e == '-') && (t.e[-1] == 'e' || t.e[-1] == 'E') && !(s[0] == '0' && (s[1] | 32) == 'x'))))
				t.e++;
		} else if (c == '"' || c == '\'') {
			t.t = T_STR;
			t.e = skip_string(p, s, &line);
			if (t.e[-1] != (char) c || t.e == s + 1) fail(p, t.line, "unterminated string");
		} else if (c == '`') {
			t.t = T_TPL;
			t.e = skip_template(p, s, &line);
		} else if (c == '/' && regex_ok(p->toks.n > first ? &p->toks.d[p->toks.n - 1] : NULL)) {
			t.t = T_RE;
			t.e = skip_regex(p, s);
		} else {
			static const char* ops[] = {">>>=", "...", "===", "!==", "**=", "<<=", ">>=", ">>>", "&&=", "||=", "??=", "=>",
			    "==", "!=", "<=", ">=", "&&", "||", "??", "?.", "++", "--", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=",
			    "<<", ">>", "**"};
			for (int i = 0; i < LEN(ops); i++) {
				size_t n = strlen(ops[i]);
				if ((size_t) (p->end - s) >= n && !memcmp(s, ops[i], n)) {
					if (!strcmp(ops[i], "?.") && s + 2 < p->end && isdigit((unsigned char) s[2])) continue;
					t.e = s + n;
					break;
				}
			}
		}
		s = t.e;
		if (inner && c == '{') depth++;
		if (inner && c == '}' && !depth--) break;
		vec_push(&p->toks, t);
	}
	if (inner) p->toks.n = first, p->nested--;
	*line_ = line;
	return s;
}
static void lex(P* p) {
	const char* s = p->src;
	int line = 1;
	if (p->end - s >= 3 && !memcmp(s, "\xef\xbb\xbf", 3)) s += 3;
	lex_code(p, s, &line, false);
	Tok e = {T_EOF, p->end, p->end, line, true};
	vec_push(&p->toks, e);
}


static Tok* cur(P* p) { return &p->toks.d[MIN(p->p, p->toks.n - 1)]; } // the last one is T_EOF
static Tok* peek(P* p, int n) { return &p->toks.d[MIN(p->p + n, p->toks.n - 1)]; }
static bool is(P* p, const char* s) { return tis(cur(p), s); }
static bool eat(P* p, const char* s) {
	if (!is(p, s)) return false;
	p->p++;
	return true;
}
static bool expect(P* p, const char* s) {
	if (eat(p, s)) return true;
	Tok* t = cur(p);
	fail(p, t->line, "expected '%s' but found '%.*s'", s, t->t == T_EOF ? 11 : (int) MIN(t->e - t->s, 30), t->t == T_EOF ? "end of file" : t->s);
	return false;
}
static char* tstr(const Tok* t) { return xstrndup(t->s, (size_t) (t->e - t->s)); }
static char* ident(P* p) {
	if (cur(p)->t != T_ID) {
		Tok* t = cur(p);
		fail(p, t->line, "expected an identifier but found '%.*s'", (int) MIN(t->e - t->s, 30), t->s);
		return xstrdup("");
	}
	return tstr(&p->toks.d[p->p++]);
}
static char* dotted(P* p) {
	Buf b = {0};
	char* s = ident(p);
	buf_puts(&b, s);
	free(s);
	while (is(p, ".") && peek(p, 1)->t == T_ID) {
		p->p++;
		s = ident(p);
		buf_putc(&b, '.');
		buf_puts(&b, s);
		free(s);
	}
	return b.d;
}

// ---- JS delimiting -------------------------------------------------------

static void skip_group(P* p) { // at an opening bracket; stops after its match
	int d = 0;
	int line = cur(p)->line;
	do {
		if (cur(p)->t == T_EOF) {
			fail(p, line, "unbalanced bracket");
			return;
		}
		if (is(p, "(") || is(p, "[") || is(p, "{")) d++;
		else if (is(p, ")") || is(p, "]") || is(p, "}")) d--;
		p->p++;
	} while (d > 0);
}
static bool binary_kw(const Tok* t) { return tis(t, "in") || tis(t, "instanceof") || tis(t, "as") || tis(t, "of"); }
// Can this token not end an expression (so the next line continues it)?
static bool needs_more(const Tok* t) {
	if (t->t == T_ID)
		return binary_kw(t) || tis(t, "typeof") || tis(t, "new") || tis(t, "delete") || tis(t, "void") || tis(t, "await");
	return t->t == T_PUNCT && !tis(t, ")") && !tis(t, "]") && !tis(t, "}") && !tis(t, "++") && !tis(t, "--");
}
// Can this token, on a new line, only continue the previous expression?
static bool continues(const Tok* t) {
	if (t->t == T_ID) return tis(t, "in") || tis(t, "instanceof") || tis(t, "as");
	if (t->t == T_TPL) return true;
	if (t->t != T_PUNCT) return false;
	static const char* no[] = {"++", "--", "!", "~", "}", ")", "]", ";", "{", "@", "..."};
	for (int i = 0; i < LEN(no); i++)
		if (tis(t, no[i])) return false;
	return true;
}
static void skip_expr(P* p) {
	int start = p->p;
	while (cur(p)->t != T_EOF) {
		Tok* t = cur(p);
		if (p->p > start) {
			if (is(p, ";") || is(p, "}") || is(p, ")") || is(p, "]") || is(p, ",")) return;
			bool ends = t->nl || (tis(t - 1, "}") && t->t == T_ID); // Qt takes a closing brace for the end as well: `f: () => { } property int a`
			if (ends && !needs_more(t - 1) && !continues(t)) return;
		}
		if (is(p, "(") || is(p, "[") || is(p, "{")) skip_group(p);
		else p->p++;
		if (p->error) return;
	}
}
static void skip_stmt(P* p) {
	if (++p->depth > 200) {
		fail(p, cur(p)->line, "statement nesting too deep");
		p->depth--;
		return;
	}
	if (is(p, "{")) skip_group(p);
	else if (eat(p, ";")) {
	} else if (eat(p, "if")) {
		skip_group(p);
		skip_stmt(p);
		if (is(p, ";") && tis(peek(p, 1), "else")) p->p++;
		if (eat(p, "else")) skip_stmt(p);
	} else if (is(p, "for") || is(p, "while")) {
		p->p++;
		skip_group(p);
		skip_stmt(p);
	} else if (eat(p, "do")) {
		skip_stmt(p);
		eat(p, "while");
		skip_group(p);
	} else if (eat(p, "switch")) {
		skip_group(p);
		skip_group(p);
	} else if (eat(p, "try")) {
		skip_group(p);
		if (eat(p, "catch")) {
			if (is(p, "(")) skip_group(p);
			skip_group(p);
		}
		if (eat(p, "finally")) skip_group(p);
	} else {
		do {
			skip_expr(p);
		} while (!p->error && eat(p, ","));
		eat(p, ";");
	}
	p->depth--;
}

// Copies tokens [a,b) preserving newlines (line numbers matter), dropping TS-style annotations and
// turning `x as T` into `x?.__as(T)`.
static void skip_type(P* p, int* i, int b) {
	int d = 0;
	while (*i < b) {
		Tok* t = &p->toks.d[*i];
		if (tis(t, "<")) d++;
		else if (tis(t, ">")) {
			(*i)++;
			if (--d <= 0) return;
			continue;
		} else if (t->t == T_ID || tis(t, ".") || (d && tis(t, ","))) {
		} else return;
		(*i)++;
		if (!d && *i < b && !tis(&p->toks.d[*i], ".") && !tis(&p->toks.d[*i], "<") && !tis(&p->toks.d[*i - 1], ".")) return;
	}
}
static void emit(P* p, Buf* o, int a, int b) {
	int line = a < p->toks.n ? p->toks.d[a].line : 1;
	// Parameter lists whose annotations must go: stack of paren depths.
	int depth = 0, fn_paren[64], nfn = 0;
	bool expect_params = false;
	int obj_colon = 0; // '?' nesting inside parameter defaults
	const char* prev_end = NULL;
	for (int i = a; i < b; i++) {
		Tok* t = &p->toks.d[i];
		bool space = prev_end && prev_end != t->s;
		int before = line;
		while (line < t->line) {
			buf_putc(o, '\n');
			line++;
		}
		if (space && before == t->line) buf_putc(o, ' ');
		prev_end = t->e;
		if (tis(t, "function")) expect_params = true;
		else if (tis(t, "(")) {
			depth++;
			if (expect_params && nfn < LEN(fn_paren)) {
				fn_paren[nfn++] = depth;
				obj_colon = 0;
			}
			expect_params = false;
		} else if (tis(t, ")")) {
			bool was = nfn && fn_paren[nfn - 1] == depth;
			if (was) nfn--;
			depth--;
			if (was && i + 1 < b && tis(&p->toks.d[i + 1], ":")) { // return type
				buf_putc(o, ')');
				i += 2;
				skip_type(p, &i, b);
				i--;
				continue;
			}
		} else if (tis(t, "[") || tis(t, "{")) depth++;
		else if (tis(t, "]") || tis(t, "}")) depth--;
		else if (nfn && fn_paren[nfn - 1] == depth && tis(t, "?")) obj_colon++;
		else if (nfn && fn_paren[nfn - 1] == depth && tis(t, ":")) {
			if (obj_colon) obj_colon--;
			else {
				i++;
				skip_type(p, &i, b);
				i--;
				continue;
			}
		} else if (tis(t, "as") && i > a && i + 1 < b && t[1].t == T_ID && !tis(t - 1, ".") && !needs_more(t - 1)
		           && !tis(t - 1, "{") && !tis(t - 1, ",") && !tis(t - 1, "(") && isupper((unsigned char) *t[1].s)) {
			i++;
			buf_puts(o, "?.__as(");
			int j = i;
			skip_type(p, &j, b);
			for (; i < j; i++) buf_add(o, p->toks.d[i].s, (size_t) (p->toks.d[i].e - p->toks.d[i].s));
			buf_putc(o, ')');
			i--;
			prev_end = p->toks.d[i].e;
			continue;
		}
		if (t->t == T_STR && memchr(t->s, '\n', (size_t) (t->e - t->s))) { // QML lets a string run over the end of a line
			for (const char* c = t->s; c < t->e; c++) {
				if (*c == '\\' && c + 1 < t->e) buf_putc(o, *c++);
				else if (*c == '\n') buf_puts(o, "\\n\\");
				buf_putc(o, *c);
			}
		} else buf_add(o, t->s, (size_t) (t->e - t->s));
		if (t->t == T_STR || t->t == T_TPL)
			for (const char* c = t->s; c < t->e; c++) line += *c == '\n';
	}
}

static bool strstr_n(const char* s, const char* e, const char* w) { return memmem(s, (size_t) (e - s), w, strlen(w)); }
static char* decode_string(const char* s, const char* e) { // without quotes
	Buf b = {0};
	buf_add(&b, "", 0);
	uint32_t hi = 0;
	while (s < e) {
		if (*s != '\\') {
			buf_putc(&b, *s++);
			continue;
		}
		if (++s >= e) break;
		char c = *s++;
		uint32_t cp = 0;
		int n = c == 'u' ? 4 : c == 'x' ? 2 : 0;
		switch (c) {
		case 'n': buf_putc(&b, '\n'); continue;
		case 't': buf_putc(&b, '\t'); continue;
		case 'r': buf_putc(&b, '\r'); continue;
		case 'b': buf_putc(&b, '\b'); continue;
		case 'f': buf_putc(&b, '\f'); continue;
		case 'v': buf_putc(&b, '\v'); continue;
		case '0': buf_putc(&b, 0); continue;
		case '\n': continue;
		case 'u': case 'x': break;
		default: buf_putc(&b, c); continue;
		}
		if (c == 'u' && s < e && *s == '{') {
			for (s++; s < e && *s != '}'; s++) cp = cp * 16 + (uint32_t) (isdigit((unsigned char) *s) ? *s - '0' : (*s | 32) - 'a' + 10);
			if (s < e) s++;
		} else
			for (int i = 0; i < n && s < e && isxdigit((unsigned char) *s); i++, s++)
				cp = cp * 16 + (uint32_t) (isdigit((unsigned char) *s) ? *s - '0' : (*s | 32) - 'a' + 10);
		if (cp >= 0xd800 && cp < 0xdc00) {
			hi = cp;
			continue;
		}
		if (cp >= 0xdc00 && cp < 0xe000 && hi) cp = 0x10000 + ((hi - 0xd800) << 10) + (cp - 0xdc00);
		hi = 0;
		char o[4];
		buf_add(&b, o, (size_t) utf8_put(o, cp > 0x10ffff ? 0xfffd : cp));
	}
	return b.d;
}

// ---- QML structure -------------------------------------------------------

static QNode* parse_obj(P* p, char* type);
static void parse_body(P* p, QNode* n, const char* prefix);

// At a value position: is this `Type {` or `Type on prop {`?
static bool at_object(P* p) {
	int i = p->p;
	if (p->toks.d[i].t != T_ID) return false;
	int last = i;
	for (i++; tis(&p->toks.d[i], ".") && p->toks.d[i + 1].t == T_ID; i += 2) last = i + 1;
	if (!isupper((unsigned char) *p->toks.d[last].s)) return false;
	if (tis(&p->toks.d[i], "on") && p->toks.d[i + 1].t == T_ID) {
		for (i += 2; tis(&p->toks.d[i], ".") && p->toks.d[i + 1].t == T_ID;) i += 2;
	}
	return tis(&p->toks.d[i], "{");
}
static QNode* parse_typed_obj(P* p) {
	char* t = dotted(p);
	char* on = NULL;
	if (eat(p, "on")) on = dotted(p);
	QNode* n = parse_obj(p, t);
	n->on = on;
	return n;
}

static QValue parse_value(P* p) {
	QValue v = {.line = cur(p)->line, .fn = -1};
	if (at_object(p)) {
		v.kind = V_OBJ;
		v.obj = parse_typed_obj(p);
		return v;
	}
	if (is(p, "[")) { // object list, or a plain JS array
		int save = p->p;
		p->p++;
		if (at_object(p)) {
			v.kind = V_LIST;
			while (!p->error && !is(p, "]")) {
				if (!at_object(p)) {
					fail(p, cur(p)->line, "expected an object in list");
					break;
				}
				QNode* n = parse_typed_obj(p);
				vec_push(&v.list, n);
				if (!eat(p, ",")) break;
			}
			expect(p, "]");
			return v;
		}
		p->p = save;
	}
	int a = p->p;
	Tok* t = cur(p);
	if (t->t == T_EOF || is(p, "}") || is(p, ";")) {
		fail(p, t->line, "expected a value");
		return v;
	}
	skip_stmt(p);
	int b = p->p;
	if (tis(&p->toks.d[b - 1], ";")) b--;
	if (b <= a) return v;
	Tok* z = &p->toks.d[a];
	bool neg = b - a == 2 && tis(z, "-") && z[1].t == T_NUM;
	if (b - a == 1 || neg) {
		Tok* k = neg ? z + 1 : z;
		if (k->t == T_NUM) {
			char* s = tstr(k);
			char* end;
			v.num = (s[0] == '0' && (s[1] | 32) == 'x') ? (double) strtoull(s, &end, 16) : strtod(s, &end);
			bool ok = !*end;
			free(s);
			if (ok) {
				if (neg) v.num = -v.num;
				v.kind = V_NUM;
				return v;
			}
		}
		if (z->t == T_STR && !strstr_n(z->s, z->e, "\\u0000") && !strstr_n(z->s, z->e, "\\0") && !strstr_n(z->s, z->e, "\\x00")) { // with a NUL inside: left to the script engine
			v.kind = V_STR;
			v.str = decode_string(z->s + 1, z->e - 1);
			return v;
		}
		if (tis(z, "true") || tis(z, "false")) {
			v.kind = V_BOOL;
			v.num = tis(z, "true");
			return v;
		}
		if (tis(z, "null")) {
			v.kind = V_NULL;
			return v;
		}
	}
	v.kind = V_SCRIPT;
	static const char* st[] = {"{", "if", "for", "while", "do", "switch", "try", "let", "const", "var", "return", "throw"};
	for (int i = 0; i < LEN(st); i++) v.is_stmt |= tis(z, st[i]);
	if (b - a > 3 && tis(z, "{") && (z[1].t == T_STR || z[1].t == T_NUM) && tis(&z[2], ":")) v.is_stmt = false; // { "a": 1 } is no label
	if (!v.is_stmt) { // function literal: `function`, `x =>`, `(...) =>`, optionally async
		int i = a + (tis(z, "async") && b - a > 1);
		if (tis(&p->toks.d[i], "function")) v.is_func = true;
		else if (p->toks.d[i].t == T_ID) v.is_func = tis(&p->toks.d[i + 1], "=>") && i + 1 < b;
		else if (tis(&p->toks.d[i], "(")) {
			int save = p->p;
			p->p = i;
			skip_group(p);
			v.is_func = p->p < b && is(p, "=>");
			p->p = save;
		}
	}
	Buf o = {0};
	emit(p, &o, a, b);
	v.str = o.d;
	return v;
}

static char* parse_type(P* p, bool* is_list) {
	char* t = dotted(p);
	*is_list = false;
	if (!strcmp(t, "list") && eat(p, "<")) {
		free(t);
		t = dotted(p);
		expect(p, ">");
		*is_list = true;
	}
	return t;
}

static void parse_params(P* p, QMember* m) {
	expect(p, "(");
	while (!p->error && !is(p, ")")) {
		QParam q = {0};
		eat(p, "...");
		if (is(p, "{") || is(p, "[")) { // destructuring: only the source text matters
			skip_group(p);
			q.name = xstrdup("");
		} else q.name = ident(p);
		if (eat(p, ":")) {
			bool l;
			q.type = parse_type(p, &l);
		} else if (m->kind == M_SIGNAL && cur(p)->t == T_ID) { // `signal foo(int x)`
			q.type = q.name;
			q.name = ident(p);
		} else if (m->kind == M_SIGNAL && eat(p, "<")) {
			free(ident(p));
			expect(p, ">");
			q.type = q.name;
			q.name = ident(p);
		}
		if (m->kind == M_FUNC && eat(p, "=")) skip_expr(p);
		vec_push(&m->params, q);
		if (!eat(p, ",")) break;
	}
	expect(p, ")");
}

static void push(QNode* n, QMember m) { vec_push(&n->mem, m); }

static void parse_member(P* p, QNode* n, const char* prefix) {
	QMember m = {.line = cur(p)->line};
	m.val.fn = -1;
	Tok* nx = peek(p, 1);
	bool kw_ok = !tis(nx, ":") && !tis(nx, ".") && !tis(nx, "{");
	while (kw_ok && (is(p, "default") || is(p, "readonly") || is(p, "required"))) {
		if (eat(p, "default")) m.is_default = true;
		else if (eat(p, "readonly")) m.readonly = true;
		else {
			p->p++;
			m.required = true;
			if (!is(p, "property") && !is(p, "default") && !is(p, "readonly")) { // `required foo`
				m.kind = M_REQUIRED;
				m.name = ident(p);
				eat(p, ";");
				push(n, m);
				return;
			}
		}
	}
	nx = peek(p, 1);
	kw_ok = nx->t == T_ID;
	if (kw_ok && eat(p, "property")) {
		if (is(p, "alias") && peek(p, 1)->t == T_ID) {
			p->p++;
			m.kind = M_ALIAS;
			m.name = ident(p);
			expect(p, ":");
			m.val.str = dotted(p);
			eat(p, ";");
			push(n, m);
			return;
		}
		m.kind = M_PROP;
		m.type = parse_type(p, &m.is_list);
		m.name = ident(p);
		if (eat(p, ":")) m.val = parse_value(p);
		eat(p, ";");
		push(n, m);
		return;
	}
	if (kw_ok && eat(p, "signal")) {
		m.kind = M_SIGNAL;
		m.name = ident(p);
		if (is(p, "(")) parse_params(p, &m);
		eat(p, ";");
		push(n, m);
		return;
	}
	if ((kw_ok || tis(nx, "*")) && (is(p, "function") || (is(p, "async") && tis(nx, "function")))) {
		int a = p->p;
		eat(p, "async");
		p->p++;
		eat(p, "*");
		m.kind = M_FUNC;
		m.name = ident(p);
		parse_params(p, &m);
		if (eat(p, ":")) {
			bool l;
			m.type = parse_type(p, &l);
		}
		if (!is(p, "{")) expect(p, "{");
		else skip_group(p);
		if (p->error) {
			push(n, m);
			return;
		}
		Buf o = {0};
		emit(p, &o, a, p->p);
		m.val.kind = V_SCRIPT;
		m.val.str = o.d;
		m.val.line = m.line;
		m.val.is_func = true;
		eat(p, ";");
		push(n, m);
		return;
	}
	if (kw_ok && is(p, "enum") && tis(peek(p, 2), "{")) {
		p->p++;
		m.kind = M_ENUM;
		m.name = ident(p);
		expect(p, "{");
		double next = 0;
		while (!p->error && !is(p, "}")) {
			QParam q = {.name = ident(p)};
			if (eat(p, "=")) {
				bool neg = eat(p, "-");
				char* s = tstr(cur(p));
				next = strtod(s, NULL);
				if (s[0] == '0' && (s[1] | 32) == 'x') next = (double) strtoull(s, NULL, 16);
				if (neg) next = -next;
				free(s);
				p->p++;
			}
			vec_push(&m.params, q);
			vec_push(&m.evals, next);
			next++;
			if (!eat(p, ",")) break;
		}
		expect(p, "}");
		push(n, m);
		return;
	}
	if (kw_ok && is(p, "component") && tis(peek(p, 2), ":")) {
		p->p++;
		m.kind = M_COMP;
		m.name = ident(p);
		expect(p, ":");
		m.obj = parse_typed_obj(p);
		push(n, m);
		return;
	}
	if (at_object(p)) {
		m.kind = M_CHILD;
		m.obj = parse_typed_obj(p);
		push(n, m);
		return;
	}
	if (cur(p)->t != T_ID) {
		fail(p, cur(p)->line, "unexpected token '%.*s'", (int) MIN(cur(p)->e - cur(p)->s, 30), cur(p)->s);
		return;
	}
	char* name = dotted(p);
	char* full = prefix ? xasprintf("%s.%s", prefix, name) : xstrdup(name);
	free(name);
	if (eat(p, "{")) { // grouped property block
		parse_body(p, n, full);
		free(full);
		return;
	}
	if (!expect(p, ":")) {
		free(full);
		return;
	}
	if (!strcmp(full, "id")) {
		free(full);
		if (n->id) fail(p, m.line, "duplicate id");
		free(n->id);
		n->id = ident(p);
		eat(p, ";");
		return;
	}
	m.kind = M_BIND;
	m.name = full;
	m.val = parse_value(p);
	eat(p, ";");
	push(n, m);
}
static void parse_body(P* p, QNode* n, const char* prefix) {
	if (++p->depth > 200) fail(p, cur(p)->line, "object nesting too deep");
	while (!p->error && !is(p, "}")) {
		if (cur(p)->t == T_EOF) {
			fail(p, cur(p)->line, "unexpected end of file, missing '}'");
			break;
		}
		if (eat(p, ";") || eat(p, ",")) continue;
		parse_member(p, n, prefix);
	}
	p->depth--;
	expect(p, "}");
}
static QNode* parse_obj(P* p, char* type) {
	QNode* n = xcalloc(1, sizeof *n);
	n->type = type;
	n->line = cur(p)->line;
	if (expect(p, "{")) parse_body(p, n, NULL);
	return n;
}

QDoc* qml_parse(const char* src, size_t len) {
	P p = {.src = src, .end = src + len};
	QDoc* d = xcalloc(1, sizeof *d);
	lex(&p);
	while (!p.error) {
		if (eat(&p, ";")) continue;
		if (is(&p, "pragma")) {
			p.p++;
			char* s = ident(&p);
			if (eat(&p, ":")) {
				char* v = ident(&p);
				char* j = xasprintf("%s:%s", s, v);
				while (eat(&p, ",")) free(ident(&p));
				free(s);
				free(v);
				s = j;
			}
			vec_push(&d->pragmas, s);
			continue;
		}
		if (is(&p, "import")) {
			QImport im = {.line = cur(&p)->line};
			p.p++;
			if (cur(&p)->t == T_STR) {
				im.uri = decode_string(cur(&p)->s + 1, cur(&p)->e - 1);
				im.is_path = true;
				p.p++;
			} else im.uri = dotted(&p);
			if (cur(&p)->t == T_NUM && !cur(&p)->nl) p.p++;
			if (eat(&p, "as")) im.as = ident(&p);
			vec_push(&d->imports, im);
			continue;
		}
		break;
	}
	if (!p.error) {
		if (!at_object(&p)) fail(&p, cur(&p)->line, "expected a root object");
		else {
			d->root = parse_typed_obj(&p);
			while (eat(&p, ";")) {}
			if (!p.error && cur(&p)->t != T_EOF) fail(&p, cur(&p)->line, "unexpected content after the root object");
		}
	}
	d->error = p.error;
	d->error_line = p.error_line;
	vec_free(&p.toks);
	return d;
}

static void node_free(QNode* n);
static void val_free(QValue* v) {
	free(v->str);
	node_free(v->obj);
	for (int i = 0; i < v->list.n; i++) node_free(v->list.d[i]);
	vec_free(&v->list);
}
static void node_free(QNode* n) {
	if (!n) return;
	for (int i = 0; i < n->mem.n; i++) {
		QMember* m = &n->mem.d[i];
		free(m->name);
		free(m->type);
		for (int j = 0; j < m->params.n; j++) {
			free(m->params.d[j].name);
			free(m->params.d[j].type);
		}
		vec_free(&m->params);
		vec_free(&m->evals);
		val_free(&m->val);
		node_free(m->obj);
	}
	vec_free(&n->mem);
	free(n->type);
	free(n->on);
	free(n->id);
	free(n);
}
void qml_doc_free(QDoc* d) {
	if (!d) return;
	for (int i = 0; i < d->imports.n; i++) {
		free(d->imports.d[i].uri);
		free(d->imports.d[i].as);
	}
	vec_free(&d->imports);
	for (int i = 0; i < d->pragmas.n; i++) free(d->pragmas.d[i]);
	vec_free(&d->pragmas);
	node_free(d->root);
	free(d->error);
	free(d);
}

static void js_import(QDoc* d, char* s, int line) { // .import "file.js" as Name, .import Module.Name 2.0 as Name
	P p = {.src = s, .end = s + strlen(s)};
	lex(&p);
	QImport im = {.line = line};
	if (cur(&p)->t == T_STR) {
		im.uri = decode_string(cur(&p)->s + 1, cur(&p)->e - 1);
		im.is_path = true;
		p.p++;
	} else if (cur(&p)->t == T_ID) im.uri = dotted(&p);
	if (cur(&p)->t == T_NUM) p.p++;
	if (im.uri && eat(&p, "as")) im.as = ident(&p);
	if (im.as) vec_push(&d->imports, im);
	else free(im.uri);
	vec_free(&p.toks);
	free(p.error);
}
char* js_prepare_file(const char* src, size_t len, NameList* names, bool* lib, QDoc* imports) {
	char* copy = xstrndup(src, len);
	*lib = false;
	int line = 0;
	for (char* l = copy; l && *l;) { // directives are only valid at line starts
		char* e = strchr(l, '\n');
		line++;
		char* s = l;
		while (*s == ' ' || *s == '\t') s++;
		if (starts_with(s, ".pragma")) {
			*lib |= strstr(s, "library") && (!e || strstr(s, "library") < e);
			memcpy(s, "//", 2);
		} else if (starts_with(s, ".import") && (s[7] == ' ' || s[7] == '\t')) {
			char* rest = xstrndup(s + 8, strcspn(s + 8, "\n"));
			js_import(imports, rest, line);
			free(rest);
			memcpy(s, "//", 2);
		}
		l = e ? e + 1 : NULL;
	}
	P p = {.src = copy, .end = copy + strlen(copy)};
	lex(&p);
	int d = 0;
	for (int i = 0; i + 1 < p.toks.n; i++) {
		Tok* t = &p.toks.d[i];
		if (tis(t, "(") || tis(t, "[") || tis(t, "{")) d++;
		else if (tis(t, ")") || tis(t, "]") || tis(t, "}")) d--;
		else if (!d && t->t == T_ID && (i == 0 || t->nl || tis(t - 1, ";") || tis(t - 1, "}") || tis(t - 1, "async"))) {
			bool fn = tis(t, "function"), cls = tis(t, "class");
			if (!fn && !cls && !tis(t, "var") && !tis(t, "let") && !tis(t, "const")) continue;
			int j = i + 1 + (fn && tis(t + 1, "*"));
			if (p.toks.d[j].t == T_ID) vec_push(names, tstr(&p.toks.d[j]));
			if (fn || cls) continue;
			int dd = 0; // further declarators: `var a = 1, b`
			for (j++; j < p.toks.n - 1; j++) {
				Tok* k = &p.toks.d[j];
				if (tis(k, "(") || tis(k, "[") || tis(k, "{")) dd++;
				else if (tis(k, ")") || tis(k, "]") || tis(k, "}")) dd--;
				else if (!dd && (tis(k, ";") || (k->nl && !needs_more(k - 1) && !continues(k)))) break;
				else if (!dd && tis(k, ",") && k[1].t == T_ID) vec_push(names, tstr(k + 1));
			}
		}
	}
	Buf o = {0};
	for (int i = 1; i < p.toks.d[0].line; i++) buf_putc(&o, '\n');
	emit(&p, &o, 0, p.toks.n - 1);
	if (!o.d) buf_puts(&o, "");
	vec_free(&p.toks);
	free(p.error);
	free(copy);
	return o.d;
}
