// icon: freedesktop icon theme lookup. Used from the main thread and from the image workers.
#include "image.h"
#include <limits.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>

enum { MAX_THEMES = 64, MAX_DIRS = 4096, MAX_DIM = 1 << 14, MAX_INDEX = 4 << 20 };
typedef enum { DIR_FIXED, DIR_SCALABLE, DIR_THRESHOLD } DirType;
typedef struct { char* path; int size, scale, min, max, thr; DirType type; } Dir;
typedef Vec(char*) StrVec;
typedef struct {
	char* name;
	StrVec roots; // every <base>/<name> that exists
	StrVec parents;
	Vec(Dir) dirs;
} Theme;

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static bool ready;
static StrVec bases, pixmaps;
static Vec(Theme*) themes;
static char* current;
static const char* const exts[] = {".png", ".svg"}; // no .xpm: nothing here can decode it

static void strs_free(StrVec* v) {
	for (int i = 0; i < v->n; i++) free(v->d[i]);
	vec_free(v);
}

// Adds the path (taking ownership) unless it is missing or already there.
static void add_dir(StrVec* v, char* p) {
	bool skip = !is_dir(p);
	for (int i = 0; !skip && i < v->n; i++) skip = !strcmp(v->d[i], p);
	if (skip) free(p);
	else vec_push(v, p);
}

static bool safe_component(const char* s) { return *s && *s != '.' && !strchr(s, '/') && strlen(s) < NAME_MAX; }
static bool safe_subdir(const char* s) {
	if (!*s || *s == '/' || strlen(s) > 512) return false;
	for (const char* p = s; (p = strstr(p, "..")); p += 2)
		if ((p == s || p[-1] == '/') && (!p[2] || p[2] == '/')) return false;
	return true;
}

// ---- key files -----------------------------------------------------------------
typedef void (*IniFn)(void* ud, const char* section, const char* key, char* val);
static bool ini_parse(const char* path, IniFn fn, void* ud) {
	char* data = read_regular(path, MAX_INDEX, NULL);
	if (!data) return false;
	const char* section = "";
	for (char *line = data, *next; line; line = next) {
		if ((next = strchr(line, '\n'))) *next++ = 0;
		line += strspn(line, " \t");
		size_t n = strlen(line);
		while (n && strchr(" \t\r", line[n - 1])) line[--n] = 0;
		if (*line == '[' && n > 1 && line[n - 1] == ']') {
			line[n - 1] = 0;
			section = line + 1;
			continue;
		}
		char* eq = *line == '#' || *line == ';' ? NULL : strchr(line, '=');
		if (!eq) continue;
		char* val = eq + 1 + strspn(eq + 1, " \t");
		while (eq > line && strchr(" \t", eq[-1])) eq--;
		*eq = 0;
		fn(ud, section, line, val);
	}
	free(data);
	return true;
}

static void split_list(char* val, bool (*ok)(const char*), StrVec* out) {
	char* save;
	for (char* s = strtok_r(val, ",", &save); s && out->n < MAX_DIRS; s = strtok_r(NULL, ",", &save)) {
		s += strspn(s, " \t");
		size_t n = strlen(s);
		while (n && strchr(" \t", s[n - 1])) s[--n] = 0;
		if (ok(s)) vec_push(out, xstrdup(s));
	}
}

// ---- themes --------------------------------------------------------------------
static int dir_cmp(const void* a, const void* b) { return strcmp((*(Dir* const*) a)->path, (*(Dir* const*) b)->path); }
typedef struct { Theme* t; StrVec names; Dir** sorted; int n; const char* section; Dir* cur; } ThemeCtx;

// Two passes, because Directories may come after the sections it lists.
static void theme_head(void* ud, const char* section, const char* key, char* val) {
	ThemeCtx* c = ud;
	if (strcmp(section, "Icon Theme")) return;
	if (!strcmp(key, "Inherits")) split_list(val, safe_component, &c->t->parents);
	else if (!strcmp(key, "Directories") || !strcmp(key, "ScaledDirectories")) split_list(val, safe_subdir, &c->names);
}
static void theme_dir(void* ud, const char* section, const char* key, char* val) {
	ThemeCtx* c = ud;
	if (section != c->section) {
		Dir want = {.path = (char*) section}, *wp = &want;
		Dir** hit = c->n ? bsearch(&wp, c->sorted, (size_t) c->n, sizeof(wp), dir_cmp) : NULL;
		c->section = section;
		c->cur = hit ? *hit : NULL;
	}
	Dir* d = c->cur;
	if (!d) return;
	int v = (int) CLAMP(strtol(val, NULL, 10), 0, MAX_DIM);
	if (!strcmp(key, "Size")) d->size = v;
	else if (!strcmp(key, "Scale")) d->scale = CLAMP(v, 1, 64);
	else if (!strcmp(key, "MinSize")) d->min = v;
	else if (!strcmp(key, "MaxSize")) d->max = v;
	else if (!strcmp(key, "Threshold")) d->thr = v;
	else if (!strcmp(key, "Type")) d->type = !strcmp(val, "Fixed") ? DIR_FIXED : !strcmp(val, "Scalable") ? DIR_SCALABLE : DIR_THRESHOLD;
}

static bool has_dir(const Theme* t, const char* sub) {
	for (int i = 0; i < t->roots.n; i++) {
		char* p = path_join(t->roots.d[i], sub);
		bool yes = is_dir(p);
		free(p);
		if (yes) return true;
	}
	return false;
}

// NULL when no base directory has it. Failed lookups are remembered too (a Theme without roots).
static Theme* theme_get(const char* name) {
	for (int i = 0; i < themes.n; i++)
		if (!strcmp(themes.d[i]->name, name)) return themes.d[i]->roots.n ? themes.d[i] : NULL;
	if (themes.n >= MAX_THEMES || !safe_component(name)) return NULL;
	Theme* t = xcalloc(1, sizeof(*t));
	t->name = xstrdup(name);
	vec_push(&themes, t);
	for (int i = 0; i < bases.n; i++) add_dir(&t->roots, path_join(bases.d[i], name));
	ThemeCtx c = {.t = t};
	char* index = NULL;
	for (int i = 0; i < t->roots.n; i++) {
		index = path_join(t->roots.d[i], "index.theme");
		if (ini_parse(index, theme_head, &c)) break;
		free(index);
		index = NULL;
	}
	for (int i = 0; i < c.names.n; i++) {
		// Most themes list far more directories than are installed; hicolor alone has hundreds.
		if (!has_dir(t, c.names.d[i])) free(c.names.d[i]);
		else vec_push(&t->dirs, ((Dir) {.path = c.names.d[i], .scale = 1, .min = -1, .max = -1, .thr = 2, .type = DIR_THRESHOLD}));
	}
	vec_free(&c.names);
	if (index && t->dirs.n) {
		c.n = t->dirs.n;
		c.sorted = xmalloc((size_t) c.n * sizeof(Dir*));
		for (int i = 0; i < c.n; i++) c.sorted[i] = &t->dirs.d[i];
		qsort(c.sorted, (size_t) c.n, sizeof(Dir*), dir_cmp);
		ini_parse(index, theme_dir, &c);
		free(c.sorted);
	}
	free(index);
	for (int i = 0; i < t->dirs.n; i++) {
		Dir* d = &t->dirs.d[i];
		if (d->min < 0) d->min = d->size;
		if (d->max < 0) d->max = d->size;
	}
	return t->roots.n ? t : NULL;
}

static void themes_clear(void) {
	for (int i = 0; i < themes.n; i++) {
		Theme* t = themes.d[i];
		for (int k = 0; k < t->dirs.n; k++) free(t->dirs.d[k].path);
		vec_free(&t->dirs);
		strs_free(&t->roots);
		strs_free(&t->parents);
		free(t->name);
		free(t);
	}
	vec_free(&themes);
}

static bool matches(const Dir* d, int size, int scale) {
	if (d->scale != scale) return false;
	if (d->type == DIR_FIXED) return d->size == size;
	if (d->type == DIR_SCALABLE) return size >= d->min && size <= d->max;
	return size >= d->size - d->thr && size <= d->size + d->thr;
}
static int distance(const Dir* d, int size, int scale) {
	int want = size * scale, lo = d->size, hi = d->size;
	if (d->type == DIR_SCALABLE) lo = d->min, hi = d->max;
	else if (d->type == DIR_THRESHOLD) lo = d->size - d->thr, hi = d->size + d->thr;
	lo *= d->scale, hi *= d->scale;
	return want < lo ? lo - want : want > hi ? want - hi : 0;
}

static char* find_ext(const char* dir, const char* name) {
	for (int i = 0; i < LEN(exts); i++) {
		char* p = xasprintf("%s/%s%s", dir, name, exts[i]);
		if (!access(p, R_OK)) return p;
		free(p);
	}
	return NULL;
}
static char* find_in_dir(const Theme* t, const Dir* d, const char* name) {
	for (int i = 0; i < t->roots.n; i++) {
		char* dir = path_join(t->roots.d[i], d->path);
		char* p = find_ext(dir, name);
		free(dir);
		if (p) return p;
	}
	return NULL;
}
static char* find_in_theme(const Theme* t, const char* name, int size, int scale) {
	for (int i = 0; i < t->dirs.n; i++) {
		char* p = matches(&t->dirs.d[i], size, scale) ? find_in_dir(t, &t->dirs.d[i], name) : NULL;
		if (p) return p;
	}
	char* best = NULL;
	int bd = INT_MAX;
	for (int i = 0; i < t->dirs.n; i++) {
		int d = distance(&t->dirs.d[i], size, scale);
		char* p = d < bd ? find_in_dir(t, &t->dirs.d[i], name) : NULL;
		if (!p) continue;
		free(best);
		best = p;
		bd = d;
	}
	return best;
}

typedef Vec(const Theme*) Chain;
static void chain_add(Chain* c, const char* name, int depth) {
	Theme* t = depth < 16 && strcmp(name, "hicolor") ? theme_get(name) : NULL;
	for (int i = 0; t && i < c->n; i++)
		if (c->d[i] == t) return;
	if (!t) return;
	vec_push(c, t);
	for (int i = 0; i < t->parents.n; i++) chain_add(c, t->parents.d[i], depth + 1);
}

static void init(void) {
	if (ready) return;
	ready = true;
	add_dir(&bases, path_join(home_dir(), ".icons"));
	char* data = xdg_dir("XDG_DATA_HOME", ".local/share");
	add_dir(&bases, path_join(data, "icons"));
	free(data);
	const char* env = getenv("XDG_DATA_DIRS");
	char *dirs = xstrdup(env && *env ? env : "/usr/local/share:/usr/share"), *save;
	for (char* s = strtok_r(dirs, ":", &save); s; s = strtok_r(NULL, ":", &save)) {
		if (*s != '/') continue;
		add_dir(&bases, path_join(s, "icons"));
		add_dir(&pixmaps, path_join(s, "pixmaps"));
	}
	free(dirs);
	add_dir(&pixmaps, xstrdup("/usr/share/pixmaps"));
}

typedef struct { const char *section, *key; char* val; } IniGet;
static void ini_get_cb(void* ud, const char* section, const char* key, char* val) {
	IniGet* g = ud;
	if (g->val || strcmp(section, g->section) || strcmp(key, g->key)) return;
	size_t n = strlen(val);
	if (n > 1 && *val == '"' && val[n - 1] == '"') val[n - 1] = 0, val++;
	if (safe_component(val)) g->val = xstrdup(val);
}
static char* default_theme(void) {
	const char* env = getenv("QS_ICON_THEME");
	if (env && safe_component(env)) return xstrdup(env);
	static const struct { const char *file, *section, *key; } src[] = {
		{"gtk-3.0/settings.ini", "Settings", "gtk-icon-theme-name"},
		{"gtk-4.0/settings.ini", "Settings", "gtk-icon-theme-name"},
		{"kdeglobals", "Icons", "Theme"},
	};
	char *conf = xdg_dir("XDG_CONFIG_HOME", ".config"), *found = NULL;
	for (int i = 0; !found && i < LEN(src); i++) {
		IniGet g = {.section = src[i].section, .key = src[i].key};
		char* p = path_join(conf, src[i].file);
		ini_parse(p, ini_get_cb, &g);
		free(p);
		found = g.val;
	}
	free(conf);
	return found ? found : xstrdup("hicolor");
}

void icon_set_theme(const char* name) {
	pthread_mutex_lock(&mu);
	char* next = name && *name ? xstrdup(name) : NULL; // `name` may be icon_theme()'s own result
	free(current);
	current = next;
	themes_clear(); // also picks up themes installed since
	pthread_mutex_unlock(&mu);
}

const char* icon_theme(void) {
	pthread_mutex_lock(&mu);
	init();
	if (!current) current = default_theme();
	const char* r = current;
	pthread_mutex_unlock(&mu);
	return r;
}

char* icon_find(const char* name, int size, int scale) {
	if (!name || !*name) return NULL;
	if (*name == '/') return file_exists(name) && !is_dir(name) ? xstrdup(name) : NULL;
	if (strchr(name, '/') || strlen(name) > NAME_MAX - 4) return NULL;
	size = CLAMP(size, 1, MAX_DIM);
	scale = CLAMP(scale, 1, 64);
	icon_theme();
	pthread_mutex_lock(&mu);
	Chain chain = {0};
	if (current) chain_add(&chain, current, 0);
	Theme* hicolor = theme_get("hicolor");
	if (hicolor) vec_push(&chain, hicolor);
	char *hit = NULL, *base = xstrdup(name);
	for (int i = 0; !hit && i < chain.n; i++) hit = find_in_theme(chain.d[i], base, size, scale);
	for (int i = 0; !hit && i < bases.n; i++) hit = find_ext(bases.d[i], base);
	for (int i = 0; !hit && i < pixmaps.n; i++) {
		hit = find_ext(pixmaps.d[i], base);
		// Old desktop entries name the file: Icon=foo.png.
		if (hit || (!ends_with(name, ".png") && !ends_with(name, ".svg"))) continue;
		hit = path_join(pixmaps.d[i], base);
		if (access(hit, R_OK)) free(hit), hit = NULL;
	}
	// Only when the full name is nowhere: "a-b-c" falls back to "a-b", then "a", theme by theme.
	for (int i = 0; !hit && i < chain.n; i++) {
		strcpy(base, name);
		for (char* dash; !hit && (dash = strrchr(base, '-')) && dash > base;) {
			*dash = 0;
			hit = find_in_theme(chain.d[i], base, size, scale);
		}
	}
	free(base);
	vec_free(&chain);
	pthread_mutex_unlock(&mu);
	return hit;
}
