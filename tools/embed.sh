#!/bin/sh
# Emits a C table of every file under $1.
root=$1
echo '#include <stddef.h>'
echo 'typedef struct { const char* path; const unsigned char* data; size_t len; } EmbedFile;'
i=0
find "$root" -type f | LC_ALL=C sort | while read -r f; do
	echo "static const unsigned char f$i[] = {"
	od -An -v -tu1 "$f" | sed 's/[0-9][0-9]*/&,/g'
	echo '0};'
	i=$((i + 1))
done
echo 'const EmbedFile embed_files[] = {'
i=0
find "$root" -type f | LC_ALL=C sort | while read -r f; do
	echo "{\"${f#"$root"/}\", f$i, sizeof f$i - 1},"
	i=$((i + 1))
done
echo '{NULL, NULL, 0}};'
