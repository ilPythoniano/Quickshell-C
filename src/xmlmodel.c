// xmlmodel: QtQml.XmlListModel, and the small XML reader behind it. The reader does not validate, never opens
// another file and never expands what a DTD declares.
#include "model.h"
#include "loop.h"
#include "net.h"
#include <errno.h>
#include <iconv.h>
#include <sys/stat.h>

enum { MAX_XML = 64 << 20, MAX_DEPTH = 512, MAX_ATTRS = 1024, MAX_NS = 1024, MAX_ROWS = 500000 };

// ---- Reader ----------------------------------------------------------------------------
typedef enum { X_START, X_END, X_TEXT, X_EOF, X_ERROR } XTok;
typedef struct { const char* s; int n; } Sl;
typedef struct { Sl name, val; } XAttr; // val: as written
typedef struct {
	const char *p, *end;
	Vec(Sl) open;                          // qualified names of the open elements
	Vec(struct { Sl prefix; int depth; }) ns;
	Vec(XAttr) at;                         // of the last X_START
	Buf text;                              // of the last X_TEXT
	bool empty;                            // <a/>: its end is still to be reported
	bool rooted;
	const char* err;
	const char* stop;                      // what is wrong after the text just reported
} Xml;

static bool sl_eq(Sl a, Sl b) { return a.n == b.n && !memcmp(a.s, b.s, (size_t) a.n); }
static bool sl_is(Sl a, const char* s) { return (size_t) a.n == strlen(s) && !memcmp(a.s, s, (size_t) a.n); }
static Sl sl_local(Sl a) {
	const char* c = memchr(a.s, ':', (size_t) a.n);
	return c ? (Sl) {c + 1, (int) (a.s + a.n - c - 1)} : a;
}
static bool is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
static bool name_start(unsigned char c) { return (unsigned) ((c | 32) - 'a') < 26 || c == '_' || c >= 0x80; }
static bool name_char(unsigned char c) { return name_start(c) || (unsigned) (c - '0') < 10 || c == '-' || c == '.'; }
static XTok fail(Xml* x, const char* why) {
	if (!x->err) x->err = why;
	x->p = x->end;
	return X_ERROR;
}
static bool looking(const Xml* x, const char* s) { return (size_t) (x->end - x->p) >= strlen(s) && !memcmp(x->p, s, strlen(s)); }
static bool space(Xml* x) {
	const char* p = x->p;
	while (x->p < x->end && is_space(*x->p)) x->p++;
	return x->p > p;
}
static bool name(Xml* x, Sl* out) { // one colon at most, with something on both sides
	const char* s = x->p;
	for (int part = 0; part < 2; part++) {
		if (x->p >= x->end || !name_start((unsigned char) *x->p)) return false;
		while (x->p < x->end && name_char((unsigned char) *x->p)) x->p++;
		if (x->p >= x->end || *x->p != ':') break;
		if (part) return false;
		x->p++;
	}
	if (x->p[-1] == ':') return false;
	*out = (Sl) {s, (int) (x->p - s)};
	return true;
}
static bool until(Xml* x, const char* s) { // to behind the next `s`
	const char* p = memmem(x->p, (size_t) (x->end - x->p), s, strlen(s));
	if (p) x->p = p + strlen(s);
	return p;
}
// &...; at *p, inside [*p, end). 1: appended; 0: a name nobody defined; -1: malformed
static int entity(const char** p, const char* end, Buf* out) {
	static const struct { const char* n; char c; } known[] = {{"amp;", '&'}, {"lt;", '<'}, {"gt;", '>'}, {"quot;", '"'}, {"apos;", '\''}};
	const char* s = *p + 1;
	if (s < end && *s == '#') {
		uint32_t v = 0;
		bool hex = ++s < end && *s == 'x';
		const char* first = s += hex;
		for (; s < end && *s != ';'; s++) {
			int d = *s >= '0' && *s <= '9' ? *s - '0' : hex && (*s | 32) >= 'a' && (*s | 32) <= 'f' ? (*s | 32) - 'a' + 10 : -1;
			if (d < 0 || (v = v * (hex ? 16 : 10) + (uint32_t) d) > 0x10ffff) return -1;
		}
		if (s == end || s == first || (v < 32 && v != 9 && v != 10 && v != 13) || (v >= 0xd800 && v < 0xe000) || v == 0xfffe || v == 0xffff) return -1;
		char u[8];
		buf_add(out, u, (size_t) utf8_put(u, v));
		*p = s + 1;
		return 1;
	}
	for (int i = 0; i < LEN(known); i++) {
		size_t n = strlen(known[i].n);
		if ((size_t) (end - s) >= n && !memcmp(s, known[i].n, n)) {
			buf_putc(out, known[i].c);
			*p = s + n;
			return 1;
		}
	}
	if (s >= end || !name_start((unsigned char) *s)) return -1;
	while (s < end && (name_char((unsigned char) *s) || *s == ':')) s++;
	return s < end && *s == ';' ? 0 : -1;
}
static bool attr_text(Sl v, Buf* out) { // false: malformed
	for (const char *p = v.s, *end = v.s + v.n; p < end;) {
		if (*p == '&') {
			if (entity(&p, end, out) != 1) return false;
			continue;
		}
		if (*p == '\r' && p + 1 < end && p[1] == '\n') p++;
		buf_putc(out, is_space(*p) ? ' ' : *p);
		p++;
	}
	return true;
}
static bool bound(const Xml* x, Sl q) { // is the prefix of this name declared?
	Sl l = sl_local(q), pre = {q.s, q.n - l.n - 1};
	if (l.n == q.n || sl_is(pre, "xml")) return true;
	for (int i = x->ns.n - 1; i >= 0; i--)
		if (sl_eq(x->ns.d[i].prefix, pre)) return true;
	return false;
}
static XTok start_tag(Xml* x) {
	Sl n;
	x->p++;
	if (!name(x, &n)) return fail(x, "Expected an element name.");
	if (x->open.n >= MAX_DEPTH) return fail(x, "The elements are nested too deeply.");
	x->at.n = 0;
	int depth = x->open.n + 1;
	Buf t = {0};
	const char* bad = NULL;
	while (!bad) {
		bool sp = space(x);
		if (x->p >= x->end) bad = "Premature end of document.";
		else if (*x->p == '>') break;
		else if (looking(x, "/>")) {
			x->empty = true;
			x->p++;
			break;
		}
		XAttr a;
		if (bad) break;
		if (!sp || !name(x, &a.name)) {
			bad = "Expected an attribute.";
			break;
		}
		space(x);
		if (x->p >= x->end || *x->p++ != '=') {
			bad = "Expected '=' after an attribute name.";
			break;
		}
		space(x);
		char q = x->p < x->end ? *x->p : 0;
		const char* e = q == '"' || q == '\'' ? memchr(x->p + 1, q, (size_t) (x->end - x->p - 1)) : NULL;
		if (!e) {
			bad = "Expected a quoted attribute value.";
			break;
		}
		a.val = (Sl) {x->p + 1, (int) (e - x->p - 1)};
		x->p = e + 1;
		t.n = 0;
		if (memchr(a.val.s, '<', (size_t) a.val.n) || !attr_text(a.val, &t)) bad = "Invalid attribute value.";
		for (int i = 0; i < x->at.n && !bad; i++)
			if (sl_eq(x->at.d[i].name, a.name)) bad = "An attribute is defined twice.";
		if (x->at.n >= MAX_ATTRS) bad = "Too many attributes.";
		vec_push(&x->at, a);
		if (!bad && a.name.n > 6 && !memcmp(a.name.s, "xmlns:", 6)) {
			if (x->ns.n >= MAX_NS) bad = "Too many namespaces.";
			typeof(*x->ns.d) d = {sl_local(a.name), depth};
			vec_push(&x->ns, d);
		}
	}
	buf_free(&t);
	for (int i = 0; i < x->at.n && !bad; i++)
		if (memcmp(x->at.d[i].name.s, "xmlns:", (size_t) MIN(6, x->at.d[i].name.n)) && !bound(x, x->at.d[i].name)) bad = "Namespace prefix not declared.";
	if (!bad && !bound(x, n)) bad = "Namespace prefix not declared.";
	if (bad) return fail(x, bad);
	x->p++;
	x->rooted = true;
	vec_push(&x->open, n);
	return X_START;
}
static XTok closed(Xml* x) {
	while (x->ns.n && x->ns.d[x->ns.n - 1].depth >= x->open.n) x->ns.n--;
	x->open.n--;
	x->empty = false;
	return X_END;
}
static bool doctype(Xml* x) { // skipped, declarations included
	for (int depth = 0; x->p < x->end;) {
		if (looking(x, "<!--")) {
			x->p += 4;
			if (!until(x, "-->")) return false;
			continue;
		}
		if (looking(x, "<?")) {
			if (!until(x, "?>")) return false;
			continue;
		}
		char c = *x->p++;
		if (c == '"' || c == '\'') {
			if (!until(x, (char[]) {c, 0})) return false;
		} else if (c == '[') {
			if (depth++) return false;
		} else if (c == ']') {
			if (!depth--) return false;
		} else if (c == '>' && !depth) return true;
	}
	return false;
}
static void add_text(Buf* b, const char* s, const char* e) { // line ends become \n
	for (const char* p = s; p < e; p++) {
		if (*p != '\r') continue;
		buf_add(b, s, (size_t) (p - s));
		buf_putc(b, '\n');
		if (p + 1 < e && p[1] == '\n') p++;
		s = p + 1;
	}
	if (s < e) buf_add(b, s, (size_t) (e - s));
}
static XTok xml_next(Xml* x) {
	if (x->stop) return fail(x, x->stop);
	if (x->empty) return closed(x);
	for (;;) {
		if (x->err) return X_ERROR;
		if (x->p >= x->end) return x->open.n || !x->rooted ? fail(x, "Premature end of document.") : X_EOF;
		if (*x->p != '<') {
			x->text.n = 0;
			if (!x->open.n) {
				if (!space(x)) return fail(x, x->rooted ? "Extra content at end of document." : "Start tag expected.");
				continue;
			}
			while (x->p < x->end && *x->p != '<') {
				const char *s = x->p, *e = s;
				while (e < x->end && *e != '<' && *e != '&') e++;
				if (memmem(s, (size_t) (e - s), "]]>", 3)) return fail(x, "Sequence ']]>' not allowed in content.");
				add_text(&x->text, s, e);
				x->p = e;
				if (e == x->end || *e == '<') break;
				int r = entity(&x->p, x->end, &x->text);
				if (r < 0) return fail(x, "Invalid entity.");
				if (!r) {
					x->stop = "Entity not declared, or declared by a DTD.";
					break;
				}
			}
			if (x->p >= x->end) return fail(x, "Premature end of document.");
			return X_TEXT;
		}
		if (looking(x, "</")) {
			Sl n;
			x->p += 2;
			bool ok = name(x, &n);
			space(x);
			if (!ok || x->p >= x->end || *x->p != '>') return fail(x, "Invalid end tag.");
			if (!x->open.n || !sl_eq(n, x->open.d[x->open.n - 1])) return fail(x, "Opening and ending tag mismatch.");
			x->p++;
			return closed(x);
		}
		if (looking(x, "<?")) {
			if (!until(x, "?>")) return fail(x, "Premature end of document.");
			continue;
		}
		if (looking(x, "<!--")) {
			x->p += 4;
			if (!until(x, "--") || x->p >= x->end || *x->p++ != '>') return fail(x, "Invalid comment.");
			continue;
		}
		if (x->open.n && looking(x, "<![CDATA[")) {
			const char* s = x->p += 9;
			if (!until(x, "]]>")) return fail(x, "Premature end of document.");
			x->text.n = 0;
			add_text(&x->text, s, x->p - 3);
			return X_TEXT;
		}
		if (!x->rooted && looking(x, "<!DOCTYPE")) {
			x->p += 9;
			if (!doctype(x)) return fail(x, "Invalid document type declaration.");
			continue;
		}
		if (!x->open.n && x->rooted) return fail(x, "Extra content at end of document.");
		return start_tag(x);
	}
}

// The document as UTF-8 with only the characters XML allows; NULL and *err when that is not possible.
static char* xml_decode(const char* d, size_t n, size_t* len, const char** err) {
	char enc[41] = "";
	const unsigned char* u = (const unsigned char*) d;
	if (n > MAX_XML) return *err = "The document is too large.", NULL;
	if (n >= 2 && ((u[0] == 0xff && u[1] == 0xfe) || (u[0] == 0xfe && u[1] == 0xff))) strcpy(enc, "UTF-16");
	else if (n >= 3 && !memcmp(d, "\xef\xbb\xbf", 3)) d += 3, n -= 3;
	else if (n > 5 && !memcmp(d, "<?xml", 5)) {
		const char *e = memmem(d, n, "?>", 2), *p = e ? memmem(d, (size_t) (e - d), "encoding", 8) : NULL;
		if (p) {
			for (p += 8; p < e && (is_space(*p) || *p == '='); p++) {}
			size_t k = 0;
			for (p++; p < e && k < sizeof enc - 1 && (name_char((unsigned char) *p) && (unsigned char) *p < 0x80); p++) enc[k++] = *p;
			enc[k] = 0;
		}
	}
	char* out;
	if (!*enc || !strcasecmp(enc, "UTF-8") || !strcasecmp(enc, "UTF8")) out = xstrndup(d, n), *len = n;
	else {
		iconv_t c = iconv_open("UTF-8", enc);
		if (c == (iconv_t) -1) return *err = "The encoding is not supported.", NULL;
		size_t in = n, cap = n * 3 + 16, left = cap;
		char *ip = (char*) d, *op = out = xmalloc(cap + 1);
		size_t r = iconv(c, &ip, &in, &op, &left);
		iconv_close(c);
		if (r == (size_t) -1) return free(out), *err = "Encountered incorrectly encoded content.", NULL;
		*len = cap - left;
		out[*len] = 0;
	}
	for (const char *p = out, *end = out + *len; p < end;) {
		const char* s = p;
		if ((unsigned char) *p < 0x80) {
			if ((unsigned char) *p < 32 && !is_space(*p)) return free(out), *err = "Invalid character.", NULL;
			p++;
		} else if ((utf8_next(&p, end) == 0xfffd && (p - s != 3 || memcmp(s, "\xef\xbf\xbd", 3))) || (*s == '\xed' && (unsigned char) s[1] >= 0xa0)) return free(out), *err = "Encountered incorrectly encoded content.", NULL;
	}
	return out;
}

// ---- Query ------------------------------------------------------------------------------
typedef struct {
	Xml x;
	const char *const *elem, *const *attr;
	int nr;
	char** val; // of the current row
	Buf path;   // element path below the row
} Query;
static void skip(Xml* x) { // to the end of the current element
	for (int depth = x->open.n; x->open.n >= depth;)
		if (xml_next(x) >= X_EOF) return;
}
static void take_attrs(Query* q, const char* path) {
	for (int i = 0; i < q->nr; i++) {
		if (!*q->attr[i] || strcmp(q->elem[i], path)) continue;
		Buf b = {0};
		for (int k = 0; k < q->x.at.n; k++)
			if (sl_is(q->x.at.d[k].name, q->attr[i])) attr_text(q->x.at.d[k].val, &b);
		free(q->val[i]);
		q->val[i] = b.d ? b.d : xstrdup(""); // a later element without the attribute clears it
	}
}
static void children(Query* q) { // recursion is bounded by MAX_DEPTH
	size_t len = q->path.n;
	for (;;) {
		XTok t = xml_next(&q->x);
		if (t == X_TEXT) continue;
		if (t != X_START) return;
		Sl n = sl_local(q->x.open.d[q->x.open.n - 1]);
		if (len) buf_putc(&q->path, '/');
		buf_add(&q->path, n.s, (size_t) n.n);
		take_attrs(q, q->path.d);
		bool text = false;
		for (int i = 0; i < q->nr; i++) text |= !*q->attr[i] && !strcmp(q->elem[i], q->path.d);
		if (!text) children(q);
		else {
			Buf b = {0};
			for (int depth = q->x.open.n; q->x.open.n >= depth && (t = xml_next(&q->x)) < X_EOF;)
				if (t == X_TEXT) buf_add(&b, q->x.text.d ? q->x.text.d : "", q->x.text.n);
			for (int i = 0; i < q->nr; i++)
				if (!*q->attr[i] && !strcmp(q->elem[i], q->path.d)) free(q->val[i]), q->val[i] = xstrdup(b.d ? b.d : "");
			buf_free(&b);
		}
		q->path.n = len;
		q->path.d[len] = 0;
	}
}
// Calls `row` with one string per role for every element that `query` ("/a/b/c") leads to. Returns what is wrong
// with the document or NULL; rows found before the mistake are reported all the same, as Qt does.
const char* xml_query(const char* data, size_t len, const char* query, const char* const* elem, const char* const* attr, int nroles, void (*row)(void* ud, char** val), void* ud);
const char* xml_query(const char* data, size_t len, const char* query, const char* const* elem, const char* const* attr, int nroles, void (*row)(void* ud, char** val), void* ud) {
	const char* err = NULL;
	char* doc = xml_decode(data, len, &len, &err);
	if (!doc) return err;
	Query q = {.x = {.p = doc, .end = doc + len}, .elem = elem, .attr = attr, .nr = nroles, .val = xcalloc((size_t) nroles + 1, sizeof(char*))};
	Vec(Sl) want = {0};
	for (const char* p = query; *p;) {
		size_t n = strcspn(p, "/");
		if (n) vec_push(&want, ((Sl) {p, (int) n}));
		p += n + (p[n] == '/');
	}
	int at = 0, rows = 0;
	for (XTok t; (t = xml_next(&q.x)) < X_EOF;) {
		if (t != X_START) continue;
		if (at >= want.n || !sl_eq(sl_local(q.x.open.d[q.x.open.n - 1]), want.d[at])) skip(&q.x);
		else if (at < want.n - 1) at++; // and never back: only the first match of each outer step counts
		else if (rows++ >= MAX_ROWS) fail(&q.x, "Too many rows.");
		else {
			q.path.n = 0;
			take_attrs(&q, "");
			children(&q);
			for (int i = 0; i < nroles; i++)
				if (!q.val[i]) q.val[i] = xstrdup("");
			row(ud, q.val);
			for (int i = 0; i < nroles; i++) free(q.val[i]), q.val[i] = NULL;
		}
	}
	err = q.x.err;
	vec_free(&want);
	free(q.val);
	buf_free(&q.path);
	buf_free(&q.x.text);
	vec_free(&q.x.open);
	vec_free(&q.x.ns);
	vec_free(&q.x.at);
	free(doc);
	return err;
}

// ---- XmlListModelRole ----------------------------------------------------------------------
enum { XR_NAME, XR_ELEM, XR_ATTR, XR_NSLOTS };
static bool set_elem(QObj* o, int slot, const Val* v) {
	const char* s = str_c(v->s);
	if (*s == '/' || ends_with(s, "/")) return warn("QML XmlListModelRole: An XML element must not %s with '/'", *s == '/' ? "start" : "end"), false;
	if (str_eq(v->s, o->v[slot].s)) return true;
	slot_store(o, slot, v_str(str_ref(v->s)));
	slot_notify(o, slot);
	return true;
}
static const PropDef xr_props[] = {{XR_NAME, "name", T_STR}, {XR_ELEM, "elementName", T_STR, .set = set_elem}, {XR_ATTR, "attributeName", T_STR}};
static TypeDef t_xmlrole = {.name = "XmlListModelRole", .module = "QtQml.XmlListModel", .size = sizeof(QObj), .nslots = XR_NSLOTS, PROPS(xr_props)};

// ---- XmlListModel --------------------------------------------------------------------------
enum { XM_STATUS = RM_NSLOTS, XM_PROGRESS, XM_SOURCE, XM_QUERY, XM_ROLES, XM_NSLOTS };
enum { ST_NULL, ST_READY, ST_LOADING, ST_ERROR };
typedef struct {
	RowModel m;
	NetReq* net;
	char* data; size_t len; // waiting for the next loop iteration
	bool absent;            // there was nothing to read, which is not a mistake in the document
	char pending;           // its address identifies the deferred call
	char* error;
	Vec(JSAtom) names;
	Vec(JSValue) rows;      // being read
} XmlModel;

static void put(QObj* o, int slot, Val v) { // signals even without a change, like Qt
	slot_store(o, slot, v);
	slot_notify(o, slot);
}
static void run(void* ud);
static void drop(XmlModel* x) {
	net_cancel(x->net);
	x->net = NULL;
	loop_defer_cancel(run, &x->pending);
	free(x->data);
	x->data = NULL;
	x->len = 0;
}
static void set_error(XmlModel* x, const char* s) {
	free(x->error);
	x->error = s ? xstrdup(s) : NULL;
}
static void on_row(void* ud, char** val) {
	XmlModel* x = ud;
	JSValue r = JS_NewObject(js);
	for (int i = 0; i < x->names.n; i++) JS_SetProperty(js, r, x->names.d[i], js_str(val[i]));
	vec_push(&x->rows, r);
}
static void apply(XmlModel* x) { // everything goes, then everything comes; the count is signalled once
	RowModel* m = &x->m;
	QObj* o = obj_ref(&m->o);
	mwatch_tell(&m->w);
	typeof(m->rows) old = m->rows, new = {x->rows.d, x->rows.n, x->rows.cap};
	int had = old.n;
	x->rows = (typeof(x->rows)) {0};
	if (obj_alive(o) && had) {
		m->rows = (typeof(m->rows)) {0};
		row_note(m, MC_REMOVED, 0, had);
		o->v[RM_COUNT].i = had; // still the old one here, as in Qt
		mwatch_tell(&m->w);
		for (int i = 0; i < had; i++) JS_FreeValue(js, old.d[i]);
		vec_free(&old);
	}
	if (obj_alive(o)) {
		vec_free(&m->rows);
		m->rows = new;
		if (new.n) {
			row_note(m, MC_INSERTED, 0, new.n);
			mwatch_tell(&m->w);
		} else o->v[RM_COUNT].i = 0;
		if (had != new.n) row_counted(m);
	} else {
		for (int i = 0; i < new.n; i++) JS_FreeValue(js, new.d[i]);
		vec_free(&new);
	}
	obj_unref(o);
}
static void run(void* ud) {
	XmlModel* x = container_of(ud, XmlModel, pending);
	QObj* o = &x->m.o;
	bool null = !str_len(o->v[XM_SOURCE].s);
	const char* bad = NULL;
	if (!x->absent) {
		ObjList* l = o->v[XM_ROLES].l;
		Vec(const char*) elem = {0}, attr = {0};
		x->names.n = 0;
		for (int i = 0; l && i < l->n; i++) {
			QObj* r = l->d[i];
			if (!obj_alive(r) || !obj_isa(r, &t_xmlrole) || !str_len(r->v[XR_NAME].s)) continue;
			JSAtom a = atom_of(str_c(r->v[XR_NAME].s));
			bool dup = false;
			for (int k = 0; k < x->names.n; k++) dup |= x->names.d[k] == a;
			if (dup) continue;
			vec_push(&x->names, a);
			vec_push(&elem, str_c(r->v[XR_ELEM].s));
			vec_push(&attr, str_c(r->v[XR_ATTR].s));
		}
		bad = xml_query(x->data ? x->data : "", x->len, str_c(o->v[XM_QUERY].s), elem.d, attr.d, x->names.n, on_row, x);
		vec_free(&elem);
		vec_free(&attr);
	}
	free(x->data);
	x->data = NULL;
	obj_ref(o);
	apply(x);
	if (obj_alive(o)) {
		if (bad) set_error(x, bad);
		put(o, XM_STATUS, v_int(null ? ST_NULL : bad ? ST_ERROR : ST_READY)); // Qt says Ready for a malformed document too
	}
	obj_unref(o);
}
static void query(XmlModel* x) {
	if (str_len(x->m.o.v[XM_QUERY].s)) loop_defer(run, &x->pending); // without a query it stays Loading
}
static void on_reply(void* ud, const NetReply* r) {
	XmlModel* x = ud;
	QObj* o = obj_ref(&x->m.o);
	x->net = NULL;
	if (r->error || r->status >= 400) {
		char* s = r->error ? xstrdup(r->error) : xasprintf("Error transferring %s - server replied: %d", r->url ? r->url : str_c(o->v[XM_SOURCE].s), r->status);
		set_error(x, s);
		free(s);
		apply(x); // no rows
		if (obj_alive(o)) put(o, XM_STATUS, v_int(ST_ERROR));
	} else {
		x->data = xstrndup(r->data, r->len);
		x->len = r->len;
		query(x);
		put(o, XM_PROGRESS, v_real(1));
	}
	obj_unref(o);
}
static void reload(XmlModel* x) {
	QObj* o = &x->m.o;
	if (!(o->fl & OF_COMPLETE)) return;
	drop(x);
	const char* src = str_c(o->v[XM_SOURCE].s);
	bool remote = !strncasecmp(src, "http://", 7) || !strncasecmp(src, "https://", 8);
	x->absent = !*src;
	set_error(x, NULL);
	if (remote) x->net = net_start("GET", src, NULL, NULL, 0, MAX_XML, on_reply, x);
	else {
		if (*src) {
			char* p = url_to_path(src);
			const char* why = p ? NULL : "unsupported URL";
			if (p && !(x->data = read_regular(p, MAX_XML, &x->len))) why = errno == EINVAL ? "not a regular file" : errno == EFBIG ? "too large" : strerror(errno);
			if (why) warn("XmlListModel: Failed to open file %s: %s", p ? p : src, why), x->absent = true;
			free(p);
		}
		if (*src) query(x);
		else loop_defer(run, &x->pending);
	}
	obj_ref(o);
	put(o, XM_PROGRESS, v_real(!remote));
	if (obj_alive(o)) put(o, XM_STATUS, v_int(ST_LOADING));
	obj_unref(o);
}
static void xm_changed(QObj* o, int slot) { reload((XmlModel*) o); }
static bool set_text(QObj* o, int slot, const Val* v) {
	if (slot == XM_QUERY && *str_c(v->s) != '/') return warn("QML XmlListModel: An XmlListModel query must start with '/'"), false;
	if (!str_eq(v->s, o->v[slot].s)) put(o, slot, val_dup(*v));
	return true;
}
static JSValue xm_reload(QObj* o, int argc, JSValueConst* argv) { return reload((XmlModel*) o), JS_UNDEFINED; }
static JSValue xm_error(QObj* o, int argc, JSValueConst* argv) { return js_str(((XmlModel*) o)->error ? ((XmlModel*) o)->error : ""); }
static void xm_init(QObj* o) { ((XmlModel*) o)->m.roles = true; }
static void xm_complete(QObj* o) {
	ObjList* l = o->v[XM_ROLES].l;
	for (int i = 0; l && i < l->n; i++) {
		QObj* r = l->d[i];
		if (!obj_alive(r) || !obj_isa(r, &t_xmlrole)) continue;
		const char* n = str_c(r->v[XR_NAME].s);
		if (!*n) continue;
		for (int k = 0; k < i; k++)
			if (obj_alive(l->d[k]) && obj_isa(l->d[k], &t_xmlrole) && str_eq(l->d[k]->v[XR_NAME].s, r->v[XR_NAME].s)) warn("QML XmlListModelRole: \"%s\" duplicates a previous role name and will be disabled.", n);
		row_role((RowModel*) o, n);
	}
	reload((XmlModel*) o);
}
static void xm_destroy(QObj* o) {
	XmlModel* x = (XmlModel*) o;
	drop(x);
	free(x->error);
	vec_free(&x->names);
}
static const PropDef xm_props[] = {{XM_STATUS, "status", T_INT, PF_RO}, {XM_PROGRESS, "progress", T_REAL, PF_RO}, {XM_SOURCE, "source", T_URL, .set = set_text, .changed = xm_changed}, {XM_QUERY, "query", T_STR, .set = set_text, .changed = xm_changed},
    {XM_ROLES, "roles", T_LIST}};
static const MethodDef xm_methods[] = {{"reload", xm_reload, 0}, {"errorString", xm_error, 0}};
static const EnumDef xm_enums[] = {{"Null", ST_NULL}, {"Ready", ST_READY}, {"Loading", ST_LOADING}, {"Error", ST_ERROR}};
static TypeDef t_xmlmodel = {.name = "XmlListModel", .module = "QtQml.XmlListModel", .super = &t_rowmodel, .size = sizeof(XmlModel), .nslots = XM_NSLOTS, PROPS(xm_props), METHODS(xm_methods), ENUMS(xm_enums),
    .default_prop = "roles", .init = xm_init, .complete = xm_complete, .destroy = xm_destroy};
void reg_xmlmodel(void);
void reg_xmlmodel(void) {
	type_register(&t_xmlrole);
	type_register(&t_xmlmodel);
}
