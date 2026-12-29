#!/usr/bin/env python3
"""parity.py DUMP -o missing.md: what the reference QML API has and our types (tools/dump_types.c) lack.

Reference: the installed *.qmltypes and, for types written in QML, the installed .qml files.
"""
import argparse, collections, json, os, re, sys

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
QML = '/usr/lib/qt6/qml'
METATYPES = '/usr/lib/qt6/metatypes'
UPSTREAM = os.environ.get('UPSTREAM') or os.path.normpath(os.path.join(HERE, '..', 'quickshell'))  # sources of the original
CORPUS = [UPSTREAM] + [p for p in os.environ.get('CORPUS', '').split(':') if p]  # more QML to count uses in

# In every object without being in any table: engine.c handles them by name.
BUILTIN = {'objectName', 'objectNameChanged', 'destroy', 'toString', 'deleteLater'}
# Styles and private halves of the Qt modules.
SKIP_MODULE = re.compile(r'\.impl$|\.quickimpl$|\.DesignHelpers$|\.Helpers$|DesignSupport$|\.(Material|Universal|Imagine|Fusion|FluentWinUI3|Basic)(\.|$)|tooling')
FOLD = {'QML': 'QtQml', 'QtQuick.Window': 'QtQuick', 'QtQuick.Controls.Fusion': 'QtQuick.Controls', 'QtQuick.Controls.Basic': 'QtQuick.Controls'}
AUTO = {'QtQuick': ['QtQuick', 'QtQml', 'QtQml.Models', 'QtQml.WorkerScript'], 'QtQml': ['QtQml', 'QtQml.Models', 'QtQml.WorkerScript']}


def fold(m):
    if m.startswith('Quickshell'):
        return re.sub(r'\._\w+', '', m)
    return FOLD.get(m, m)


# ---- Reference ------------------------------------------------------------------------------------------
TOK = re.compile(r'\s+|//[^\n]*|/\*.*?\*/|("(?:[^"\\]|\\.)*")|([A-Za-z_][\w.]*)|(-?\d[\w.]*)|(.)', re.S)


def parse_qmltypes(path):
    toks = []
    for m in TOK.finditer(open(path, encoding='utf-8').read()):
        if m.lastindex:
            toks.append(m.group(m.lastindex))
    i = toks.index('Module') if 'Module' in toks else len(toks)
    if i == len(toks):
        return []
    pos = [i]

    def value():
        t = toks[pos[0]]
        pos[0] += 1
        if t == '[':
            out = []
            while toks[pos[0]] != ']':
                if toks[pos[0]] == ',':
                    pos[0] += 1
                    continue
                out.append(value())
            pos[0] += 1
            return out
        if t == '{':  # enum values as an object literal
            out = []
            while toks[pos[0]] != '}':
                if toks[pos[0] + 1] == ':':
                    out.append(value())
                    pos[0] += 1
                    value()
                else:
                    pos[0] += 1
            pos[0] += 1
            return out
        if t[0] == '"':
            return json.loads(t)
        return {'true': True, 'false': False}.get(t, t)

    def obj():
        kind = toks[pos[0]]
        assert toks[pos[0] + 1] == '{', (path, toks[pos[0]:pos[0] + 3])
        pos[0] += 2
        o = {'kind': kind, 'kids': []}
        while toks[pos[0]] != '}':
            if toks[pos[0]] == ';':
                pos[0] += 1
            elif toks[pos[0] + 1] == ':':
                k = toks[pos[0]]
                pos[0] += 2
                o[k] = value()
            else:
                o['kids'].append(obj())
        pos[0] += 1
        return o
    return obj()['kids']


class Cls:
    def __init__(s, name, src):
        s.name, s.src, s.proto, s.ext, s.att, s.file = name, src, None, None, None, None
        s.exports = []  # (module, name)
        s.props, s.sigs, s.meths, s.enums = {}, {}, {}, {}
        s.singleton = False
        s.creatable = True


class Ref:
    def __init__(s):
        s.by_name = collections.defaultdict(list)
        s.exported = {}  # (module, name) -> Cls
        s.unresolved = collections.Counter()
        s.private = s.qt_private()
        s.headers = {}
        for d, _, fs in os.walk(QML):
            for f in sorted(fs):
                if f.endswith('.qmltypes') and f != 'jsroot.qmltypes':
                    rel = os.path.relpath(d, QML)
                    if rel == '.' or rel.split('/')[0] in ('Quickshell', 'QtQml', 'QtQuick', 'QtCore') or rel == 'Qt/labs/folderlistmodel':
                        s.load(os.path.join(d, f))
        s.qml_types()

    @staticmethod
    def qt_private():
        out = collections.defaultdict(set)
        public = collections.defaultdict(set)
        for f in sorted(os.listdir(METATYPES)) if os.path.isdir(METATYPES) else []:
            if not re.match(r'qt6(core|gui|qml|quick|labsfolder)', f):
                continue
            for unit in json.load(open(os.path.join(METATYPES, f))):
                for c in unit.get('classes', []):
                    for m in c.get('slots', []) + c.get('methods', []):
                        for n in {c['className'], c.get('qualifiedClassName', c['className'])}:
                            (public if m.get('access') == 'public' else out)[n].add(m['name'])
        return {k: v - public[k] for k, v in out.items()}

    def hidden_slots(s, header):  # Quickshell ships no metatypes: read the access sections of the header
        base = os.path.basename(header or '')
        if not s.headers:
            for d, _, fs in os.walk(os.path.join(UPSTREAM, 'src')):
                for f in fs:
                    if f.endswith('.hpp'):
                        s.headers.setdefault(f, []).append(os.path.join(d, f))
        hidden, shown = set(), set()
        for p in s.headers.get(base, []):
            private = False
            for l in open(p, encoding='utf-8'):
                m = re.match(r'\s*(public|private|protected|signals|Q_SIGNALS)\b[^:;(]*:\s*$', l)
                if m:
                    private = m.group(1) in ('private', 'protected')
                    continue
                m = re.search(r'\b(\w+)\s*\(', l)
                if m and not l.strip().startswith('//'):
                    (hidden if private and 'Q_INVOKABLE' not in l else shown).add(m.group(1))
        return hidden - shown

    def load(s, path):
        quickshell = '/Quickshell' in path
        for o in parse_qmltypes(path):
            if o['kind'] != 'Component':
                continue
            c = Cls(o['name'], path)
            c.proto, c.att, c.file = o.get('prototype'), o.get('attachedType'), o.get('file')
            c.ext = None if o.get('extensionIsJavaScript') else o.get('extension')
            c.singleton = bool(o.get('isSingleton'))
            c.creatable = o.get('isCreatable', True)
            for e in o.get('exports', []):
                m, n = e.split(' ')[0].rsplit('/', 1)
                if (fold(m), n) not in c.exports:
                    c.exports.append((fold(m), n))
            hidden = s.hidden_slots(c.file) if quickshell else s.private.get(c.name, set())
            for k in o['kids']:
                n = k.get('name', '')
                if n.startswith('_') or k['kind'] == 'Enum' and not k.get('values'):
                    continue
                ps = [p.get('name', '') for p in k['kids'] if p['kind'] == 'Parameter']
                if k['kind'] == 'Property':
                    c.props[n] = {'type': k.get('type', ''), 'list': k.get('isList', False), 'ptr': k.get('isPointer', False), 'ro': k.get('isReadonly', False) or 'read' in k and 'write' not in k}
                elif k['kind'] == 'Signal':
                    if n not in c.sigs or not k.get('isCloned') and len(ps) > len(c.sigs[n]):
                        c.sigs[n] = ps
                elif k['kind'] == 'Method':
                    if n not in hidden and not k.get('isConstructor'):
                        c.meths[n] = ps
                elif k['kind'] == 'Enum':
                    for v in k['values']:
                        c.enums.setdefault(v, k['name'])
                    c.enums.setdefault('', set()).update({k['name'], k.get('alias', k['name'])})
            s.by_name[c.name].append(c)
            for e in c.exports:
                s.exported.setdefault(e, c)

    def find(s, name, near=None):
        got = s.by_name.get(name)
        if not got and name:  # moc writes the name as the source does, without the enclosing namespaces
            got = next((v for n, v in s.by_name.items() if n.endswith('::' + name)), None)
        if not got:
            if name:
                s.unresolved[name] += 1
            return None
        for c in got:
            if near and c.src == near.src:
                return c
        return max(got, key=lambda c: len(c.props) + len(c.meths) + len(c.exports))

    def qml_types(s):
        """Types that a module's qmldir maps to .qml files; Controls has one set per style, Basic is the plainest."""
        todo = []
        for d, _, fs in os.walk(QML):
            rel = os.path.relpath(d, QML)
            if 'qmldir' not in fs or not (rel.startswith('Quickshell') or rel == 'QtQuick/Controls/Basic'):
                continue
            for l in open(os.path.join(d, 'qmldir'), encoding='utf-8'):
                w = l.split()
                if w and w[0] == 'singleton':
                    w = w[1:]
                if len(w) == 3 and w[2].endswith('.qml') and os.path.exists(os.path.join(d, w[2])):
                    todo.append((fold(rel.replace('/', '.')), w[0], os.path.join(d, w[2])))
        todo = {(m, n): p for m, n, p in todo}
        parsed = {k: qml_decl(open(p, encoding='utf-8').read()) for k, p in todo.items()}
        for (m, n), q in parsed.items():
            if (m, n) in s.exported:
                continue
            c = Cls('qml:%s/%s' % (m, n), todo[m, n])
            c.exports = [(m, n)]
            c.props, c.sigs, c.meths, c.enums = q['props'], q['sigs'], q['meths'], q['enums']
            s.by_name[c.name].append(c)
            s.exported[m, n] = c
        for (m, n), q in parsed.items():
            c = s.exported[m, n]
            if not c.name.startswith('qml:'):
                continue
            base = q['base'].split('.')[-1]
            mods = [m] + [x for i in reversed(q['imports']) for x in AUTO.get(fold(i), [fold(i)])]
            if q['base'].startswith('T.'):
                mods = ['QtQuick.Templates']
            hit = next((s.exported[x, base] for x in mods if (x, base) in s.exported and s.exported[x, base] is not c), None)
            if hit:
                c.proto = hit.name
            else:
                s.unresolved['%s (base of %s)' % (q['base'], n)] += 1

    def chain(s, c):
        out, todo = [], [c]
        while todo:
            c = todo.pop(0)
            if not c or c in out:
                continue
            out.append(c)
            todo += [s.find(c.ext, c)] if c.ext else []
            todo += [s.find(c.proto, c)] if c.proto else []
        return out

    def flat(s, c):
        """kind -> member -> (info, declaring class); nearest declaration wins."""
        if hasattr(c, '_flat'):
            return c._flat
        f = {'props': {}, 'sigs': {}, 'meths': {}, 'enums': {}}
        for k in s.chain(c):
            for kind in f:
                for n, i in getattr(k, kind).items():
                    if n:
                        f[kind].setdefault(n, (i, k))
        for p in f['props']:  # exists for every property on both sides
            f['sigs'].pop(p + 'Changed', None)
        c._flat = f
        return f

    def enum_names(s, c):
        return set().union(*[k.enums.get('', set()) for k in s.chain(c)])


def strip_js(t, keep_alias=False):
    """Blanks comments and strings, keeping line structure."""
    if keep_alias:
        t = re.sub(r'/\*(\w+)\*/\s*alias\b', r'alias__\1', t)
    return re.sub(r'//[^\n]*|/\*.*?\*/|"(?:[^"\\\n]|\\.)*"|\'(?:[^\'\\\n]|\\.)*\'', lambda m: '""' if m.group()[0] in '"\'' else re.sub(r'[^\n]', ' ', m.group()), t, flags=re.S)


def qml_decl(text):
    """Declarations at the root object of a QML file."""
    t = strip_js(text, True)
    q = {'imports': re.findall(r'^\s*import\s+([A-Za-z][\w.]*)', t, re.M), 'props': {}, 'sigs': {}, 'meths': {}, 'enums': {}}
    m = re.search(r'^\s*([A-Z][\w.]*)\s*\{', t, re.M)
    q['base'] = m.group(1)
    depth, body = 0, []
    for ch in t[m.end() - 1:]:  # keep only depth 1
        depth += ch in '{([' or 0
        if depth <= 1 or depth == 2 and ch == '(' or depth == 2 and body and '(' in ''.join(body).rsplit('\n', 1)[-1]:
            body.append(ch)
        depth -= ch in '})]' or 0
    body = ''.join(body)
    for ro, typ, n in re.findall(r'^\s*(?:default\s+|required\s+|(readonly)\s+)*property\s+([\w.<>]+)\s+(\w+)', body, re.M):
        if n[0] == '_':
            continue
        al = typ.startswith('alias')
        typ = typ[7:] if typ.startswith('alias__') else typ
        lst = typ.startswith('list<')
        q['props'][n] = {'type': 'alias' if typ == 'alias' else typ, 'list': lst, 'ptr': typ[0].isupper(), 'ro': bool(ro), 'alias': al}
    for n, ps in re.findall(r'^\s*signal\s+(\w+)\s*(?:\(([^)]*)\))?', body, re.M):
        q['sigs'][n] = [re.sub(r':.*|^\w+\s+', '', p.strip()) for p in ps.split(',') if p.strip()]
    for n in re.findall(r'^\s*function\s+(\w+)', body, re.M):
        if n[0] != '_':
            q['meths'][n] = []
    return q


# ---- Ours ------------------------------------------------------------------------------------------------
class Our:
    def __init__(s, id, module, name, base, att):
        s.id, s.module, s.name, s.base, s.att = id, module, name, base, att
        s.props, s.sigs, s.meths, s.enums = {}, {}, {}, {}


class Ours:
    def __init__(s, path):
        s.t = {}
        rows = [l.rstrip('\n').split('\t') for l in open(path, encoding='utf-8')]
        for r in rows:
            if r[0] == 'type':
                s.t[r[1]] = Our(r[1], r[2], r[3], r[4], r[5])
        for r in rows:
            o = s.t.get(r[1])
            if not o:
                continue
            if r[0] == 'prop':
                o.props[r[2]] = (r[3], r[4])
            elif r[0] == 'signal':
                o.sigs[r[2]] = [p.strip() for p in r[3].split(',') if p.strip()]
            elif r[0] == 'method':
                o.meths[r[2]] = r[3]
            elif r[0] == 'enum':
                o.enums[r[2]] = r[3]
        extra = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'src', 'enums_extra.h')
        text = ''.join(re.findall(r'"((?:[^"\\]|\\.)*)"', open(extra).read())).replace('\\n', '\n') if os.path.exists(extra) else ''
        for part in text.split('\n#'):
            name, *vals = part.split('\n')
            for o in s.t.values():
                if o.name == name:
                    for v in vals:
                        if ' ' in v:
                            o.enums.setdefault(*v.split(' '))
        s.named = {(o.module, o.name): o for o in s.t.values() if o.module != '-'}

    def find(s, module, name):  # as module_type() in qml_load.c
        tries = [module]
        if module.startswith('QtQuick') or module.startswith('QtQml.'):
            tries.append('QtQml')
        if module in ('QtQml.Models', 'QtQml'):  # nobody imports QtQml alone: QtQuick brings it
            tries.append('QtQuick')
        return next((s.named[m, name] for m in tries if (m, name) in s.named), None)

    def attached(s, name):  # as attached_type() in engine.c: by name, in any module
        for o in s.named.values():
            if o.name == name and o.att != '-':
                return s.t.get(o.att)

    def flat(s, o):
        if hasattr(o, '_flat'):
            return o._flat
        f = {'props': {}, 'sigs': {}, 'meths': {}, 'enums': {}}
        k = o
        while k:
            for kind in f:
                for n, i in getattr(k, kind).items():
                    f[kind].setdefault(n, i)
            k = s.t.get(k.base)
        o._flat = f
        return f

    def isa(s, o, id):
        while o:
            if o.id == id:
                return True
            o = s.t.get(o.base)
        return False


# ---- Types -----------------------------------------------------------------------------------------------
NUM_INT = {'int', 'short', 'ushort', 'qint32', 'qint16', 'quint16', 'quint8', 'uchar', 'uint8_t', 'uint16_t', 'int32_t', 'qsizetype'}
NUM_BIG = {'uint', 'quint32', 'uint32_t', 'qint64', 'quint64', 'qlonglong', 'qulonglong', 'longlong', 'ulonglong', 'long', 'ulong', 'uint64_t', 'int64_t', 'size_t'}


def ref_class(ref, cls, p):
    t = p['type']
    if p['list'] or t.startswith('QQmlListProperty') or t.startswith('list<'):
        return {'list', 'var'}
    if t in ('alias', '', 'QQmlScriptString'):
        return None
    if t == 'bool':
        return {'bool'}
    if t in NUM_INT:
        return {'int'}
    if t in NUM_BIG:
        return {'int', 'real'}
    if t in ('double', 'float', 'qreal', 'real'):
        return {'real'}
    if t in ('QString', 'string', 'QByteArray', 'QChar'):
        return {'string'}
    if t in ('QUrl', 'url'):
        return {'url'}
    if t in ('QColor', 'color'):
        return {'color'}
    if t == 'QQuickAnchorLine':
        return {'anchor'}
    if t in ('QQmlComponent', 'Component'):
        return {'component'}
    if t.startswith(('QList<', 'QVector<', 'QVariantList')):
        return {'list', 'var'}
    if p['ptr']:
        return {'object', 'component'} if t == 'QObject' else {'object'}
    c = ref.by_name.get(t)
    enums = ref.enum_names(cls)
    if '::' in t or t in enums or not c and (t.startswith('Q') is False and t[:1].isupper()):
        return {'int'}
    return {'var'}  # QVariant, containers, value types


def our_class(t):
    if t.startswith('list:'):
        return 'list'
    if t.startswith('qml:'):
        t = t[4:]
        return {'double': 'real', 'Component': 'component', 'date': 'var', 'font': 'var', 'point': 'var', 'size': 'var', 'rect': 'var', 'QtObject': 'object'}.get(t, 'object' if t[0].isupper() else t)
    return t


# ---- Usage in real configurations ---------------------------------------------------------------------------
class Usage:
    def __init__(s, ref):
        s.ref = ref
        s.typed = collections.Counter()   # (declaring class name, member)
        s.attached = collections.Counter()  # (type's class name, member), used as Type.member
        s.types = collections.Counter()   # class name -> instances and Type.x references
        s.dotted = collections.Counter()  # any ".name"
        s.bare = collections.Counter()    # any "name:" binding
        s.nfiles = 0
        files = [os.path.join(d, f) for root in CORPUS for d, _, fs in os.walk(root) for f in sorted(fs) if f.endswith('.qml')]
        s.local = collections.defaultdict(dict)  # directory -> component name -> root type and file
        texts = {}
        for f in files:
            t = texts[f] = strip_js(open(f, encoding='utf-8', errors='replace').read())
            m = re.search(r'^\s*([A-Z][\w.]*)\s*\{', t, re.M)
            if m:
                s.local[os.path.dirname(f)][os.path.basename(f)[:-4]] = (m.group(1), f)
        s.imports = {f: s.mods(texts[f]) for f in files}
        s.by_local = {}
        for d in s.local.values():
            for n, v in d.items():
                s.by_local.setdefault(n, v)
        for f in files:
            s.nfiles += 1
            s.scan(f, texts[f])

    @staticmethod
    def mods(t):
        out = []
        for m in reversed(re.findall(r'^\s*import\s+([A-Za-z][\w.]*)', t, re.M)):
            for x in AUTO.get(fold(m), [fold(m)]):
                if x not in out:
                    out.append(x)
        return out + ['QtQml']

    def resolve(s, f, name, seen=()):
        name = name.split('.')[-1]
        here = s.local.get(os.path.dirname(f), {})
        if name in here and name not in seen:
            return s.resolve(here[name][1], here[name][0], seen + (name,))
        for m in s.imports[f]:
            if (m, name) in s.ref.exported:
                return s.ref.exported[m, name]
        if name in s.by_local and name not in seen:  # `import "../widgets"` and `import qs.widgets`
            return s.resolve(s.by_local[name][1], s.by_local[name][0], seen + (name,))

    def hit(s, c, member, owner=None):
        """Counts one use of c.member; True when the class has it."""
        fl = s.ref.flat(c)
        for kind, n in (('props', member), ('sigs', member), ('meths', member), ('enums', member)):
            if n in fl[kind]:
                if owner:
                    s.attached[owner.name, n] += 1
                else:
                    s.typed[fl[kind][n][1].name, n] += 1
                return True
        return False

    def grouped(s, c, path):  # anchors.left, border.width
        parts = path.split('.')
        for i, p in enumerate(parts):
            s.hit(c, p)
            i = s.ref.flat(c)['props'].get(p)
            c = i and s.ref.by_name.get(i[0]['type']) and s.ref.find(i[0]['type'], i[1])
            if not c:
                return

    def handler(s, c, name, owner=None):  # onClicked, onWidthChanged
        n = name[2:]
        n = n[0].lower() + n[1:]
        if not s.hit(c, n, owner) and n.endswith('Changed'):
            s.hit(c, n[:-7], owner)

    def scan(s, f, t):
        for n in re.findall(r'\.\s*([a-z]\w*)', t):
            s.dotted[n] += 1
        for n in re.findall(r'^\s*(?:[\w.]+\.)?([a-z]\w*)\s*:', t, re.M):
            s.bare[n] += n != 'id'
        ids, stack = {}, []
        tok = re.compile(r'\bcomponent\s+(\w+)\s*:\s*|((?:[A-Z]\w*\.)*[A-Z]\w*)(?:\s+on\s+[\w.]+)?\s*\{|([a-z][\w.]*|[A-Z]\w*\.[a-z][\w.]*)\s*:(?!:)|([a-z][\w.]*)\s*\{|([{}])|([(\[])|([)\]])|;|\n')
        pos, line = 0, True  # `line`: at the start of a statement
        inline = {}
        for m in re.finditer(r'\bcomponent\s+(\w+)\s*:\s*([A-Z][\w.]*)', t):
            inline[m.group(1)] = m.group(2)
        def res(n):
            for _ in range(8):
                if n not in inline:
                    break
                n = inline[n]
            return s.resolve(f, n)
        for m in re.finditer(r'((?:[A-Z]\w*\.)*[A-Z]\w*)(\s+on\s+[\w.]+)?\s*\{|\{|\}|(?:(?<=[\n;{])|^)[ \t]*(?:(?:default|readonly|required)\s+)*(?:property\s+[\w.<>]+\s+)?((?:[A-Z]\w*\.)?[a-z][\w.]*)\s*(:|\{)', t):
            g = m.group()
            if g == '}':
                if stack:
                    stack.pop()
                continue
            if g == '{':
                stack.append(None)
                continue
            top = stack[-1] if stack else None
            if m.group(1):
                c = res(m.group(1))
                if c:
                    s.types[c.name] += 1
                stack.append(c and (c, '') or None)
                continue
            name, end = m.group(3), m.group(4)
            if top and 'property' not in g:
                c, pre = top
                if name == 'id' and end == ':' and not pre:
                    i = re.match(r'\s*(\w+)', t[m.end():])
                    if i:
                        ids[i.group(1)] = c
                elif name[0].isupper():
                    pass  # attached: counted below
                elif re.match(r'on[A-Z]\w*$', name):
                    s.handler(c, name)
                else:
                    s.grouped(c, pre + name)
            if end == '{':
                stack.append(top and not name[0].isupper() and not re.match(r'on[A-Z]', name) and (top[0], top[1] + name + '.') or None)
        for a, b in re.findall(r'(?<![\w.])([a-zA-Z_]\w*)\s*\??\.\s*(\w+)', t):
            if a in ids:
                s.hit(ids[a], b)
            elif a[0].isupper():
                c = res(a)
                if not c:
                    continue
                s.types[c.name] += 1
                att = c.att and s.ref.find(c.att, c)
                if att and re.match(r'on[A-Z]', b):
                    s.handler(att, b, c)
                elif not (att and s.hit(att, b, c)):
                    s.hit(c, b)

    def of(s, cls, name, owner=None):
        return s.attached[owner.name, name] if owner else s.typed[cls.name, name]


# ---- Comparison ---------------------------------------------------------------------------------------------
class Gap:
    def __init__(s, module, typ, kind, name, used, weak, note=''):
        s.module, s.type, s.kind, s.name, s.used, s.weak, s.note = module, typ, kind, name, used, weak, note


class Compare:
    def __init__(s, ref, ours, use):
        s.ref, s.ours, s.use = ref, ours, use
        s.gaps, s.absent, s.loose, s.extra_rw, s.helpers = [], [], collections.Counter(), [], set()
        s.count = collections.defaultdict(collections.Counter)
        s.known = {}
        types = {}
        for (m, n), c in sorted(ref.exported.items()):
            if SKIP_MODULE.search(m) or n.endswith('Internal') and m.startswith('Quickshell'):
                continue
            types[m, n] = c
        for (m, n), c in types.items():
            if n[0].isupper():
                if m == 'QtQuick.Templates':  # its members are reported under the control of that name
                    m = 'QtQuick.Controls'
                    if (m, n) not in types:
                        continue
                s.known[c.name] = ours.find(m, n)
        # A class exported by two modules is reported once: QtQuick.Controls speaks for QtQuick.Templates.
        for (m, n), c in types.items():
            if not n[0].isupper():
                s.value_type(m, n, c)
                continue
            if m == 'QtQuick.Templates':
                s.count[m]['types'] += 1
                if not ours.find(m, n) and ('QtQuick.Controls', n) not in types:
                    s.gone(m, n, c)
                elif not ours.find(m, n):
                    s.count[m]['absent'] += 1
                continue
            s.count[m]['types'] += 1
            o = ours.find(m, n)
            if o:
                s.count[m]['found'] += 1
                s.one(m, n, c, o)
            else:
                s.gone(m, n, c)

    def gone(s, m, n, c):
        s.count[m]['absent'] += 1
        s.absent.append((m, n, s.use.types[c.name]))
        if not c.creatable and not c.singleton and not c.att:
            s.helpers.add((m, n))

    def value_type(s, m, n, c):
        o = s.ours.named.get(('value', n))
        if not o:
            return
        s.count['value types']['types'] += 1
        s.count['value types']['found'] += 1
        f, of = s.ref.flat(c), s.ours.flat(o)
        for kind, label in (('props', 'property'), ('meths', 'method')):
            for k in f[kind]:
                if k not in of['props'] and k not in of['meths'] and k != 'toString':
                    s.add('value types', n, label, k, f[kind][k][1])

    def add(s, m, n, kind, name, cls, note=''):
        last, owner = name.split('.')[-1], s.ref.exported.get((m, n[:-11])) if n.endswith(' (attached)') else None
        s.gaps.append(Gap(m, n, kind, name, s.use.of(cls, last, owner), s.use.dotted[last] + s.use.bare[last], note))
        s.count[m][kind] += 1

    def ancestors(s, c):
        mine = {n for m, n in c.exports}
        for a in s.ref.chain(c)[1:]:
            o = s.known.get(a.name)
            if o and not (c.name.startswith('qml:') and any(x == ('QtQuick.Templates', n) for x in a.exports for n in mine)):  # not its own template
                yield a, o

    def above(s, c, has):
        """An exported ancestor of ours that lacks the member too: the gap is reported there."""
        for a, o in s.ancestors(c):
            if not has(a, o) is None and has(a, o) is False:
                return True
        return False

    def one(s, m, n, c, o, att=False):
        ref, ours, of = s.ref, s.ours, s.ours.flat(o)
        f = ref.flat(c)
        if not att and c.att and not c.creatable and not c.singleton:  # Keys, Layout: only the attached object matters
            f = {'props': {}, 'sigs': {}, 'meths': {}, 'enums': {k: v for k, v in f['enums'].items() if v[1] is c}}
        label = n + ' (attached)' if att else n

        def lacks(kind, k, test):
            def has(a, ao):
                return None if k not in ref.flat(a)[kind] else test(ours.flat(ao))
            return not test(of) and not (not att and s.above(c, has))
        groups = collections.defaultdict(set)
        for p in of['props']:
            if '.' in p:
                groups[p.split('.')[0]].add(p)
        for k, (p, d) in f['props'].items():
            if k in BUILTIN:
                continue
            if k in of['props']:
                s.prop(m, label, c, k, p, d, of['props'][k], o, att)
            elif k in groups:
                g = ref.by_name.get(p['type']) and ref.find(p['type'], d)
                if g:
                    s.group(m, label, c, k, g, d, of['props'], lacks, k + '.', p['ro'] and not p['ptr'])
            elif lacks('props', k, lambda x: k in x['props'] or any(q.startswith(k + '.') for q in x['props'])):
                s.add(m, label, 'property', k, d, p['type'] + (' (read-only)' if p['ro'] else ''))
        for k, (ps, d) in f['sigs'].items():
            if k in BUILTIN:
                continue
            changed = k[:-7] if k.endswith('Changed') else None
            if k in of['sigs']:
                mine = of['sigs'][k]
                if any(p and (mine[i:i + 1] or [''])[0] != p for i, p in enumerate(ps)) and not s.above(c, lambda a, ao: None if k not in ref.flat(a)['sigs'] else ours.flat(ao)['sigs'].get(k) == ps):
                    s.add(m, label, 'signature', k, d, '(%s), ours (%s)' % (', '.join(ps), ', '.join(mine)))
            elif not (changed and changed in of['props']) and lacks('sigs', k, lambda x: k in x['sigs']):
                s.add(m, label, 'signal', k, d, '(%s)' % ', '.join(ps))
        for k, (ps, d) in f['meths'].items():
            if k not in BUILTIN and k not in of['props'] and lacks('meths', k, lambda x: k in x['meths'] or k in x['props']):
                s.add(m, label, 'method', k, d, '(%s)' % ', '.join(ps))
        for k, (e, d) in f['enums'].items():
            if lacks('enums', k, lambda x: k in x['enums']):
                s.add(m, label, 'enum value', k, d, e)
        if not att and c.att:
            a = ref.find(c.att, c)
            if a:
                ao = ours.attached(n)
                if ao:
                    if a is not c:
                        s.one(m, n, a, ao, True)
                    elif ao is not o:
                        s.one(m, n, a, ao, True)
                else:
                    s.add(m, n, 'attached object', n, a, ', '.join(sorted(ref.flat(a)['props'])[:8]))

    def group(s, m, label, c, k, g, d, mine, lacks, pre, ro=False):
        for q, (p, gd) in s.ref.flat(g)['props'].items():
            if q in BUILTIN:
                continue
            full = pre + q
            p = dict(p, ro=p['ro'] or ro)  # members of a read-only value cannot be written
            if full in mine:
                s.prop(m, label, c, full, p, gd, mine[full], None, True)
            elif any(x.startswith(full + '.') for x in mine):
                h = s.ref.by_name.get(p['type']) and s.ref.find(p['type'], gd)
                if h:
                    s.group(m, label, c, k, h, gd, mine, lacks, full + '.', p['ro'] and not p['ptr'])
            elif lacks('props', k, lambda x: full in x['props'] or any(y.startswith(full + '.') for y in x['props'])):
                s.add(m, label, 'property', full, gd, p['type'])

    def prop(s, m, label, c, k, p, d, mine, o, att):
        want, have = ref_class(s.ref, d, p), our_class(mine[0])
        if not att:  # reported on the ancestor when that one has the same declaration
            for a, ao in s.ancestors(c):
                if s.ours.flat(ao)['props'].get(k) == mine and s.ref.flat(a)['props'].get(k, (0, 0))[1] is d:
                    return
        if want and have != 'alias' and have not in want:
            if have == 'var':
                s.loose[m] += 1
            elif not (have == 'list' and want == {'var'}) and not (have == 'object' and want == {'var'}):
                s.add(m, label, 'type', k, d, '%s, ours %s' % (p['type'], mine[0].replace('qml:', '')))
        if have != 'list' and not (want and 'list' in want) and 'alias' not in (have, p['type']) and not p.get('alias'):
            if mine[1] == 'ro' and not p['ro']:
                s.add(m, label, 'read-only', k, d, 'writable in the reference')
            elif mine[1] == 'rw' and p['ro']:
                s.extra_rw.append('%s/%s.%s' % (m, label, k))


# ---- Report --------------------------------------------------------------------------------------------------
KINDS = ['property', 'signal', 'method', 'enum value', 'attached object', 'type', 'read-only', 'signature']
TITLE = {'property': 'properties', 'signal': 'signals', 'method': 'methods', 'enum value': 'enum values', 'attached object': 'attached object',
         'type': 'type differs', 'read-only': 'read-only here', 'signature': 'signal parameters differ'}


def is_qt(m):
    return not m.startswith('Quickshell')


def report(cmp, use, ours):
    out = ['# Missing API', '']
    out += ['Generated by `tools/parity/run.sh`. Do not edit.', '',
            'Usage numbers come from %d QML files. *uses*: occurrences attributed to that type (bindings, handlers, `id.member`, `Type.member`).' % use.nfiles,
            '*weak*: every `.name` and `name:` whatever the object, an upper bound. An inherited member is listed once, on the topmost type that lacks it.', '']
    mods = sorted(cmp.count, key=lambda m: (is_qt(m), m))
    cols = ['property', 'signal', 'method', 'enum value', 'attached object', 'type', 'read-only', 'signature']
    out += ['## Summary', '', '| module | types | found | missing | ' + ' | '.join(TITLE[c] for c in cols) + ' |', '|---' * (4 + len(cols)) + '|']
    for m in mods:
        c = cmp.count[m]
        out.append('| %s | %d | %d | %d | %s |' % (m, c['types'], c['types'] - c['absent'], c['absent'], ' | '.join(str(c[k]) for k in cols)))
    tot = collections.Counter()
    for m in mods:
        tot.update(cmp.count[m])
    out.append('| **total** | %d | %d | %d | %s |' % (tot['types'], tot['types'] - tot['absent'], tot['absent'], ' | '.join(str(tot[k]) for k in cols)))
    for qt, title in ((True, 'Qt gaps by use'), (False, 'Quickshell gaps by use')):
        rows = [(g.used, g.weak, '%s.%s' % (g.type, g.name) if g.kind != 'attached object' else g.type, g.module, g.kind, g.note) for g in cmp.gaps if is_qt(g.module) == qt and g.used]
        rows += [(n, n, t, m, 'whole type', '') for m, t, n in cmp.absent if is_qt(m) == qt and n]
        out += ['', '## ' + title, '', '| uses | weak | item | module | what | detail |', '|---|---|---|---|---|---|']
        out += ['| %d | %d | `%s` | %s | %s | %s |' % (r[0], r[1], r[2], r[3], r[4], r[5].replace('|', '\\|')) for r in sorted(rows, key=lambda r: (-r[0], -r[1], r[2]))]
        if len(rows) == 0:
            out.append('| - | - | none used | | | |')
    rows = [(g.weak, '%s.%s' % (g.type, g.name), g.module, g.kind) for g in cmp.gaps if is_qt(g.module) and not g.used and g.weak and g.kind in ('property', 'signal', 'method')]
    out += ['', '## Qt gaps whose name occurs, on an object that could not be identified', '', 'Mostly other objects\' members of the same name.', '',
            ', '.join('`%s` %d' % (t, n) for n, t, m, k in sorted(rows, key=lambda r: (-r[0], r[1])))]
    out += ['', '## Per module', '', 'A number in brackets is the count of uses.']
    for m in mods:
        gone = sorted([(-n, t) for x, t, n in cmp.absent if x == m])
        by = collections.defaultdict(lambda: collections.defaultdict(list))
        for g in cmp.gaps:
            if g.module == m:
                by[g.type][g.kind].append(g)
        out += ['', '### ' + m, '']
        if not gone and not by:
            out.append('Nothing missing.')
            continue
        if gone:
            for title, some in (('Missing types', [g for g in gone if (m, g[1]) not in cmp.helpers]), ('Missing, not creatable from QML (values, events, base classes)', [g for g in gone if (m, g[1]) in cmp.helpers])):
                if some:
                    out += ['%s (%d): ' % (title, len(some)) + ', '.join('`%s`' % t + (' (%d)' % -n if n else '') for n, t in some), '']
        for t in sorted(by):
            out.append('- **%s**' % t)
            for k in KINDS:
                gs = sorted(by[t][k], key=lambda g: (-g.used, g.name))
                if not gs:
                    continue
                if k == 'enum value':  # by enum; whole enums are one item
                    e = collections.defaultdict(list)
                    for g in gs:
                        e[g.note].append(g.name + (' (%d)' % g.used if g.used else ''))
                    txt = '; '.join('%s: %s' % (n, ', '.join(v)) for n, v in e.items())
                elif k in ('type', 'read-only', 'signature'):
                    txt = ', '.join('`%s`%s' % (g.name, '' if k == 'read-only' else ' ' + g.note) + (' (%d)' % g.used if g.used else '') for g in gs)
                else:
                    txt = ', '.join('`%s`' % g.name + (' (%d)' % g.used if g.used else '') for g in gs)
                out.append('  - %s: %s' % (TITLE[k], txt))
    out += ['', '## Notes', '', '- Writable here but read-only in the reference (%d): %s' % (len(cmp.extra_rw), ', '.join(cmp.extra_rw) or 'none'),
            '- Typed `var` here while the reference has a precise type: %s' % (', '.join('%s %d' % x for x in sorted(cmp.loose.items())) or 'none'),
            '- Base types that no .qmltypes file describes (their members are not compared): %s' % (', '.join(sorted(cmp.ref.unresolved)) or 'none')]
    return '\n'.join(out) + '\n'


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('dump')
    ap.add_argument('-o', default='-')
    a = ap.parse_args()
    ref, ours = Ref(), Ours(a.dump)
    if not ref.exported:
        sys.exit('no reference types under ' + QML)
    use = Usage(ref)
    c = Compare(ref, ours, use)
    text = report(c, use, ours)
    if a.o == '-':
        print(text)
        return
    with open(a.o, 'w', encoding='utf-8') as f:
        f.write(text)
    t = collections.Counter()
    for v in c.count.values():
        t.update(v)
    print('%d reference types, %d missing; %d member gaps in %s' % (t['types'], t['absent'], len(c.gaps), a.o))


main()
