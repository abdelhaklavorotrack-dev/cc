#!/usr/bin/env bash
# Fails when docs/adr has a gap or duplicate in its 4-digit numbering.
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"

mapfile -t nums < <(git ls-files 'docs/adr/[0-9][0-9][0-9][0-9]-*.md' | sed -E 's#docs/adr/([0-9]{4})-.*#\1#' | sort)
if [[ ${#nums[@]} -eq 0 ]]; then
    echo "error: no ADRs found in docs/adr" >&2
    exit 1
fi

status=0
expected=1
prev=""
for n in "${nums[@]}"; do
    if [[ "$n" == "$prev" ]]; then
        echo "error: duplicate ADR number $n" >&2
        status=1
        continue
    fi
    value=$((10#$n))
    if [[ $value -ne $expected ]]; then
        printf 'error: ADR numbering gap: expected %04d, found %s\n' "$expected" "$n" >&2
        status=1
    fi
    expected=$((value + 1))
    prev="$n"
done
[[ $status -eq 0 ]] && echo "ADR sequence 0001..${prev} is contiguous"
exit $status
