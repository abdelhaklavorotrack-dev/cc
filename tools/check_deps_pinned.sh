#!/usr/bin/env bash
# Fails when a FetchContent dependency is not pinned to immutable content:
# every URL needs a URL_HASH SHA256 within its declaration, every GIT_TAG must be a full 40-char commit.
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"

status=0
while IFS= read -r file; do
    # One record per FetchContent_Declare(...) block; the block ends at the first line containing ')' at depth 0.
    awk -v file="$file" '
        function flush() {
            if (!inblock) return
            if (block ~ /(^|[[:space:]])URL[[:space:]]/ && block !~ /URL_HASH[[:space:]]+SHA256=/) {
                printf "%s:%d: FetchContent_Declare(%s) has URL without URL_HASH SHA256\n", file, start, name; bad = 1
            }
            if (match(block, /GIT_TAG[[:space:]]+[^[:space:])]+/)) {
                tag = substr(block, RSTART, RLENGTH); sub(/GIT_TAG[[:space:]]+/, "", tag)
                if (tag !~ /^[0-9a-f]{40}$/) {
                    printf "%s:%d: FetchContent_Declare(%s) GIT_TAG %s is not a 40-char commit\n", file, start, name, tag; bad = 1
                }
            }
            inblock = 0; block = ""
        }
        {
            line = $0; sub(/#.*/, "", line)
            if (!inblock && match(line, /FetchContent_Declare\([[:space:]]*[A-Za-z0-9_]+/)) {
                inblock = 1; start = NR; depth = 0
                name = substr(line, RSTART, RLENGTH); sub(/FetchContent_Declare\([[:space:]]*/, "", name)
            }
            if (inblock) {
                block = block " " line
                n = split(line, ch, "")
                for (i = 1; i <= n; ++i) { if (ch[i] == "(") ++depth; else if (ch[i] == ")") --depth }
                if (depth <= 0) flush()
            }
        }
        END { flush(); exit bad }
    ' "$file" || status=1
done < <(git ls-files '*.cmake' '*CMakeLists.txt')

if [[ $status -ne 0 ]]; then
    echo "error: pin every dependency (see docs/DEPENDENCIES.md)" >&2
    exit 1
fi
echo "all FetchContent dependencies are pinned"
