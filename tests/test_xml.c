// The XML reader behind XmlListModel: what it refuses, its limits, and random damage to documents.
#include "host.h"
#include <assert.h>
void reg_xmlmodel(void);
void item_shutdown(void);
const char* xml_query(const char* data, size_t len, const char* query, const char* const* elem, const char* const* attr, int nroles, void (*row)(void* ud, char** val), void* ud);
static const char* const elem[] = {"", "t", "t", "s/a", "s"};
static const char* const attr[] = {"a", "", "k", "", "w"};
static int rows, failed, checks;
static Buf got;
static void on_row(void* ud, char** val) {
	rows++;
	for (int i = 0; i < LEN(elem); i++) {
		for (const char *p = val[i], *end = p + strlen(p); p < end;) { // whatever comes out is UTF-8
			const char* s = p;
			if (utf8_next(&p, end) == 0xfffd && memcmp(s, "\xef\xbf\xbd", 3)) failed++;
		}
		if (ud) buf_printf(&got, "%s%s", val[i], i < LEN(elem) - 1 ? "|" : ";");
	}
}
static const char* run(const char* d, size_t n, bool keep) { // from an allocation of the exact size: ASan sees every overrun
	char* c = xmalloc(n ? n : 1);
	if (n) memcpy(c, d, n);
	rows = 0;
	got.n = 0;
	const char* e = xml_query(c, n, "/r/i", elem, attr, LEN(elem), on_row, keep ? &got : NULL);
	free(c);
	return e;
}
static void check(const char* what, const char* d, size_t n, bool ok, const char* want) {
	const char *e = run(d, n, true), *have = got.n ? got.d : "";
	checks++;
	if (!e == ok && !strcmp(have, want)) return;
	failed++;
	printf("FAIL %s: error %s, rows [%s], expected [%s]\n", what, e ? e : "none", have, want);
}
#define OK(d, want) check(d, d, sizeof(d) - 1, true, want)
#define BAD(d, want) check(d, d, sizeof(d) - 1, false, want)
static uint32_t seed = 12345;
static uint32_t rnd(uint32_t n) {
	seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5;
	return seed % n;
}
static void nested(int depth, bool ok) {
	Buf b = {0};
	buf_puts(&b, "<r><i>");
	for (int i = 0; i < depth; i++) buf_puts(&b, "<s>");
	for (int i = 0; i < depth; i++) buf_puts(&b, "</s>");
	buf_puts(&b, "</i></r>");
	checks++;
	const char* e = run(b.d, b.n, false);
	if (!e != ok) failed++, printf("FAIL %d levels: %s\n", depth, e ? e : "accepted");
	buf_free(&b);
}
static const char* const docs[] = {
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?><!DOCTYPE r [<!ENTITY e \"x\"><!-- ' -->]><r xmlns:n=\"u\"><!-- c --><i a=\"1 &amp; 2\"><t k='v'>one &#x20AC; &lt;</t><s w=\"3\"><a>\xc3\xa8</a></s></i><x><y/></x><i n:a=\"5\"><t><![CDATA[<b>]]> tail</t></i></r>\n",
    "\xef\xbb\xbf<r><i a='1'><t>x</t></i><i a=\"2\"><s><a>1</a><a>2</a></s><n:q xmlns:n='z' n:k='1'/></i><?pi some thing?></r><!-- end -->",
    "<?xml version='1.0' encoding='ISO-8859-1'?><r><i a='\xe8'><t>\xe8\r\n\r</t></i></r>"};
static const char scene[] = "import QtQuick\nimport QtQml.XmlListModel\nItem { id: root; property var results: []\n"
    "component M: XmlListModel { query: '/r/i'; XmlListModelRole { name: 'a'; attributeName: 'a' } }\n"
    "M { id: bad; source: 'bad.xml' } M { id: gone; source: 'missing.xml' } M { id: dir; source: '.' } M { id: refused; source: 'http://127.0.0.1:1/x' } M { id: fixed; source: 'bad.xml' } M { id: lost; source: 'good.xml' }\n"
    "Component { id: c; M { source: 'bad.xml' } }\n"
    "Component.onCompleted: { for (let i = 0; i < 20; i++) { const m = c.createObject(root); m.reload(); m.destroy() } }\n"
    "Timer { interval: 100; running: true; onTriggered: { fixed.source = 'good.xml'; root.had = lost.count; lost.source = 'http://127.0.0.1:1/x' } }\n"
    "property int had\n"
    "Timer { interval: 300; running: true; onTriggered: root.results = [bad, gone, dir, refused, fixed].map(m => [m.status, m.count, m.progress, m.errorString() != ''].join()).concat([had, lost.status, lost.count].join()) } }\n";
static void model(void) { // status and errors of the QML type
	char dir[] = "/tmp/test-xml-XXXXXX", p[64];
	assert(mkdtemp(dir));
	const struct { const char *n, *d; } f[] = {{"bad.xml", "<r><i a='1'/><i a='2'></j></r>"}, {"good.xml", "<r><i/></r>"}, {"Scene.qml", scene}};
	for (int i = 0; i < LEN(f); i++) {
		snprintf(p, sizeof p, "%s/%s", dir, f[i].n);
		assert(!write_file(p, f[i].d, strlen(f[i].d), false));
	}
	loop_init();
	engine_init();
	reg_qtcore();
	reg_item();
	reg_xmlmodel();
	QObj* o = host_load(p);
	host_run(500);
	JSValue r = obj_get(o, "results");
	const char* want[] = {"3,2,1,true", "1,0,1,false", "1,0,1,false", "3,0,0,true", "1,1,1,false", "1,3,0"}; // the last one had a row, which a failed reply takes away
	if (js_len(r) != LEN(want)) failed++, puts("FAIL no results");
	else for (int i = 0; i < LEN(want); i++) {
		JSValue v = js_at(r, i);
		char* s = js_cstr(v);
		checks++;
		if (strcmp(s, want[i])) failed++, printf("FAIL model %d: %s, expected %s\n", i, s, want[i]);
		free(s);
		JS_FreeValue(js, v);
	}
	JS_FreeValue(js, r);
	obj_destroy(o);
	item_shutdown();
	engine_shutdown();
	for (int i = 0; i < LEN(f); i++) {
		snprintf(p, sizeof p, "%s/%s", dir, f[i].n);
		unlink(p);
	}
	rmdir(dir);
}
int main(void) {
	(void) host_int, (void) host_print_results;
	model();
	OK("<r><i a='1'><t>x</t></i><i/></r>", "1|x|||;||||;");
	OK("<r><i><t k='1'>p<b>q</b>&#65;&amp;</t><s w='2'/></i></r> ", "|pqA&|1||2;");
	OK("<r><i a='x\r\n\ty'><t>a\r\nb\rc</t></i></r>", "x  y|a\nb\nc|||;");
	OK("<r><i><t><![CDATA[a]]]]><![CDATA[>&amp;]]></t></i></r>", "|a]]>&amp;|||;");
	OK("<!DOCTYPE r SYSTEM 'file:///etc/passwd' [<!ENTITY x '>]'><!-- ]> --><?p ]> ?>]><r><i a='1'/></r>", "1||||;");
	OK("\xff\xfe<\0r\0/\0>\0", "");
	OK("<?xml version='1.0' encoding='ISO-8859-1'?><r><i a='\xe8'/></r>", "\xc3\xa8||||;");
	OK("<r>\xef\xbf\xbd</r>", ""); // a genuine U+FFFD
	BAD("", "");
	BAD("  ", "");
	BAD("plain", "");
	BAD("<r><i a='1'><t>x</t></i><i a='2'><t>y", "1|x|||;2||||;");
	BAD("<r><i a='1'><t>x</t></i><i a='2'></j></r>", "1|x|||;2||||;");
	BAD("<r><i/></r><r/>", "||||;");
	BAD("<r><i/></r> junk", "||||;");
	BAD("<r><i a='1' a='2'/></r>", "");
	BAD("<r><i a='1'b='2'/></r>", "");
	BAD("<r><i a=1/></r>", "");
	BAD("<r><i a='<'/></r>", "");
	BAD("<r><i a='&no;'/></r>", "");
	BAD("<r><n:i/></r>", "");
	BAD("<r><x xmlns:n='u'/><i n:a='1'/></r>", ""); // out of scope again
	BAD("<r><i><t>a &no; b</t></i></r>", "|a |||;");
	BAD("<!DOCTYPE r [<!ENTITY e SYSTEM 'file:///etc/passwd'>]><r><i><t>[&e;]</t></i></r>", "|[|||;");
	BAD("<!DOCTYPE r [<!ENTITY a 'xx'><!ENTITY b '&a;&a;'>]><r><i><t>&b;</t></i></r>", "||||;");
	BAD("<r><i><t>&#0;</t></i></r>", "||||;");
	BAD("<r><i><t>&#xD800;</t></i></r>", "||||;");
	BAD("<r><i><t>&#4294967361;</t></i></r>", "||||;"); // 65 after an overflow
	BAD("<r><i><t>&#x110000;</t></i></r>", "||||;");
	BAD("<r><i><t>\xff</t></i></r>", "");
	BAD("<r><i><t>\xc0\xaf</t></i></r>", "");
	BAD("<r><i><t>\xed\xa0\x80</t></i></r>", "");
	BAD("<r><i>\x01</i></r>", "");
	BAD("<r><i>\0</i></r>", "");
	BAD("<!DOCTYPE r [", "");
	BAD("<!DOCTYPE r [[]]><r/>", "");
	BAD("<r><!-- a -- b --></r>", "");
	BAD("<?xml version='1.0' encoding='no-such'?><r/>", "");
	BAD("<?xml version='1.0' encoding='../../x'?><r/>", "");
	BAD("\xff\xfe<", "");
	nested(500, true);
	nested(600, false);
	nested(200000, false);
	for (int i = 0; i < LEN(docs); i++) {
		size_t n = strlen(docs[i]);
		checks++;
		if (run(docs[i], n, false)) failed++, printf("FAIL document %d is refused\n", i);
		for (size_t k = 0; k <= n; k++) run(docs[i], k, false), checks++; // cut anywhere
	}
	static const char* const bits[] = {"<", ">", "&", "\"", "'", "]]>", "<![CDATA[", "<!--", "-->", "<?", "?>", "/>", "</", "&#x", "&#", ";", "<i>", "</i>", "<!DOCTYPE", "[", "xmlns:", ":", "=", "\xe2\x82", "\xff\xfe", "encoding='UTF-16'"};
	int fuzz = 150000, clean = 0, some = 0;
	for (int it = 0; it < fuzz && !failed; it++) {
		char b[1024];
		size_t n;
		n = rnd(300);
		if (it % 10 == 0) for (size_t i = 0; i < n; i++) b[i] = (char) ("<>/&;'\"= ri[]!-?"[rnd(16)] ^ (rnd(4) ? 0 : (int) rnd(256)));
		else {
			const char* d = docs[rnd(LEN(docs))];
			memcpy(b, d, n = strlen(d));
			for (uint32_t k = 1 + rnd(5); k-- && n;) {
				size_t at = rnd((uint32_t) n), want = 1 + rnd(12), len = MIN(want, n - at);
				const char* x = bits[rnd(LEN(bits))];
				switch (rnd(5)) {
				case 0: b[at] = (char) rnd(256); break;
				case 1: b[at] ^= (char) (1 << rnd(8)); break;
				case 2: memmove(b + at, b + at + len, n - at - len), n -= len; break;
				case 3: memmove(b + at + len, b + at, n - at), n += len; break;
				case 4: memmove(b + at + strlen(x), b + at, n - at), memcpy(b + at, x, strlen(x)), n += strlen(x); break;
				}
			}
		}
		clean += !run(b, n, false);
		some += rows > 0;
	}
	printf("%d checks, %d mutations (%d still well-formed, %d with rows), %d failures\n", checks, fuzz, clean, some, failed);
	fflush(stdout);
	if (!failed) assert(clean > 1000 && some > clean && clean < fuzz / 2); // the damage reaches past the first tag, and is damage
	buf_free(&got);
	return failed != 0;
}
