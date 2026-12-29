#!/bin/bash
# writes src/locale_data.h from the locales of a real Qt
cd "$(dirname "$0")/.."
bash tests/qt-oracle.sh tools/Locales.qml | python3 -I -c '
import json,sys
print("""// locale_data: the locales Qt.locale() knows without asking the C library, generated from Qt by tools/gen_locales.sh.
#pragma once
enum { LN_DAYS, LN_MONTHS = 6, LN_N = 12 }; // name lists: formatting long, short, narrow, then the same standalone
typedef struct LocaleData {
	const char *name, *script, *lang, *territory; // names in the language itself
	const char *dlong, *dshort, *tlong, *tshort;  // Qt date format language
	const char *and2, *and3, *comma;              // joining two items, the last of several, the others
	const char *dec, *group, *minus, *exp, *am, *pm;
	const char *iso, *symbol, *currency, *before, *after; // around an amount; the symbol is $
	int mingroup, first, measure, workdays;       // digits before the first separator; bits from Sunday
	const char* names[LN_N];                      // items split by |, NULL: like the formatting ones
} LocaleData;
static const LocaleData locale_data[] = {""")
q=lambda s: "NULL" if s is None else json.dumps(s,ensure_ascii=False)
for l in sys.stdin:
    r=json.loads(l); n=r.pop()
    for i in (3,4,5,9,10,11):
        if n[i]==n[i-3]: n[i]=None
    print("    {"+", ".join(q(x) if isinstance(x,str) else str(x) for x in r)+",\n        {"+", ".join(map(q,n))+"}},")
print("};")' > tools/locale_data.h && [ "$(wc -l < tools/locale_data.h)" -gt 50 ] && mv tools/locale_data.h src/locale_data.h
