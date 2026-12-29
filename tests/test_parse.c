// test_parse: the QML parser on damaged files. Run from the project directory: every scene, control and JS file there is the seed.
#include "base.h"
#include "engine.h"
#include "qml_parse.h"
#include <glob.h>

static uint32_t seed = 12345;
static uint32_t rnd(uint32_t n) {
	seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5;
	return seed % n;
}
static int parsed, rejected;
static void try_qml(const char* s, size_t n) {
	QDoc* d = qml_parse(s, n);
	if (d->error) rejected++;
	else parsed++;
	qml_doc_free(d);
}
static void try_js(const char* s, size_t n) {
	NameList names = {0};
	bool lib = false;
	QDoc* d = qml_parse("", 0); // takes the imports
	free(js_prepare_file(s, n, &names, &lib, d));
	qml_doc_free(d);
	for (int i = 0; i < names.n; i++) free(names.d[i]);
	vec_free(&names);
}
static void damage(const char* s, size_t n, void (*fn)(const char*, size_t), int rounds) {
	static const char* const bits[] = {"{", "}", "(", ")", "[", "]", "\"", "'", "`", "${", "/*", "*/", "//", "\\", "\n", ":", ";", ",", "=>", "/", "import ", "property ", "signal ", "function ", "component ", "enum ", "on ", "\xff", "\xe2\x82", "<", ">", "?", ".", "as ", "\n.import ", ".pragma library\n"};
	for (int k = 0; k < rounds && n; k++) {
		char* b = xmalloc(n + 64); // exact sizes, so that reading past the end is seen
		memcpy(b, s, n);
		size_t m = n;
		for (uint32_t i = 1 + rnd(4); i--;) {
			size_t at = rnd((uint32_t) m);
			switch (rnd(4)) {
			case 0: b[at] = (char) rnd(256); break;
			case 1: { // a piece is missing
				size_t cut = 1 + rnd(40);
				cut = MIN(cut, m - at);
				memmove(b + at, b + at + cut, m - at - cut);
				if (!(m -= cut)) b[m++] = ' ';
				break;
			}
			case 2: { // something is there twice or in excess
				const char* x = bits[rnd(LEN(bits))];
				size_t l = strlen(x);
				if (m + l > n + 48) break;
				memmove(b + at + l, b + at, m - at);
				memcpy(b + at, x, l), m += l;
				break;
			}
			default: m = MAX(at, 1); // the file ends here
			}
		}
		char* e = xmalloc(m + 1);
		memcpy(e, b, m), e[m] = 0;
		fn(e, m);
		free(e), free(b);
	}
}
static void deep(const char* open, const char* close, int n) { // nesting must not exhaust the stack
	size_t a = strlen(open), c = strlen(close), at = 0;
	char* s = xmalloc((a + c) * (size_t) n + 1);
	for (int i = 0; i < n; i++) memcpy(s + at, open, a), at += a;
	for (int i = 0; i < n; i++) memcpy(s + at, close, c), at += c;
	s[at] = 0;
	try_qml(s, at);
	free(s);
}
int main(int argc, char** argv) {
	int rounds = argc > 1 ? atoi(argv[1]) : 60, files = 0;
	static const char* const where[] = {"tests/qml/*.qml", "qml/*/*.qml", "qml/*/*/*.qml", "tests/qml/*.js", "tests/qml/*.mjs"};
	for (int i = 0; i < LEN(where); i++) {
		glob_t g;
		if (!glob(where[i], 0, NULL, &g))
			for (size_t k = 0; k < g.gl_pathc; k++) {
				size_t n;
				char* s = read_file(g.gl_pathv[k], &n);
				if (!s) continue;
				bool js_file = i > 2;
				(js_file ? try_js : try_qml)(s, n);
				damage(s, n, js_file ? try_js : try_qml, rounds);
				free(s), files++;
			}
		globfree(&g);
	}
	deep("Item { ", "}", 100000), deep("Item { a: ", "}", 100000), deep("Item { a: [", "]}", 50000), deep("Item { a: (", ")}", 100000), deep("Item { a: {", "}}", 100000), deep("Item { a: `${", "}`}", 50000);
	for (int i = 0; i < 300; i++) { // the last token is looked at once more, whatever room its array has left
		static const char* const ends[] = {"enum A { B =", "enum A { B = -", "property var a: [", "component C:", "function f(", "signal s(", "a.b", "property", "readonly", "id:"};
		char* t = xasprintf("Item { %*s %s", i, "", ends[i % LEN(ends)]);
		memset(t + 7, ';', (size_t) i);
		for (int k = 0; k < LEN(ends); k++) {
			char* u = xasprintf("%.*s %s", i + 7, t, ends[k]);
			try_qml(u, strlen(u));
			free(u);
		}
		free(t);
	}
	printf("%d files, %d damaged copies parsed, %d rejected\n", files, parsed, rejected);
	return files < 50 || parsed < 1000 || rejected < 1000;
}
