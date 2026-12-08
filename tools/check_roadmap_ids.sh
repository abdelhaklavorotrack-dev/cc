#!/usr/bin/env bash
# Every roadmap ID (P<n>[C]-<nn>) referenced from docs, the README or a PR body must exist in docs/ROADMAP.md
# (phase-level IDs like "P4" are always allowed). Usage: tools/check_roadmap_ids.sh [file-with-pr-body]
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"

roadmap=docs/ROADMAP.md
id_re='P[0-9]{1,2}C?-[0-9]{2}'
known=$(grep -oE "$id_re" "$roadmap" | sort -u)

# Item ranges written as "P4-01 … P4-09" in the roadmap count as declaring every ID in between.
while read -r first last; do
    prefix=${first%-*}
    a=$((10#${first##*-})); b=$((10#${last##*-}))
    for ((i = a; i <= b; ++i)); do known+=$'\n'"$(printf '%s-%02d' "$prefix" "$i")"; done
done < <(grep -oE "($id_re) … ($id_re)" "$roadmap" | sed -E 's/ … / /')

sources=(README.md)
mapfile -t -O 1 sources < <(git ls-files 'docs/*.md' ':!docs/archive/*' ':!docs/ROADMAP.md')
[[ $# -ge 1 ]] && sources+=("$1")

status=0
for f in "${sources[@]}"; do
    [[ -f "$f" ]] || continue
    while IFS= read -r id; do
        if ! grep -qx "$id" <<<"$known"; then
            echo "$f: unknown roadmap item $id (add it to $roadmap)" >&2
            status=1
        fi
    done < <(grep -oE "$id_re" "$f" | sort -u)
done
[[ $status -eq 0 ]] && echo "all roadmap IDs resolve"
exit $status
