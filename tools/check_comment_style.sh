#!/usr/bin/env bash
# Checks only lines ADDED relative to a base ref for promotional wording in C++/Slang comments
# (docs/COMMENT_STYLE.md). Existing comments are cleaned up gradually, not in one sweep.
# Usage: tools/check_comment_style.sh [base-ref]   (default: origin/$GITHUB_BASE_REF or HEAD~1)
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"

base="${1:-}"
if [[ -z "$base" ]]; then
    if [[ -n "${GITHUB_BASE_REF:-}" ]]; then base="origin/${GITHUB_BASE_REF}"; else base="HEAD~1"; fi
fi
merge_base=$(git merge-base "$base" HEAD)

# Only the comment part of added lines: text after // or inside /* ... */ on that line.
banned='\b(AAA|MegaLights|next-?gen|world-?class|cutting-?edge|state-of-the-art|blazing|insanely|effortless(ly)?|revolutionary|ultimate|god-?tier)\b|!{1,}[[:space:]]*$'

bad=$(git diff -U0 "$merge_base" HEAD -- '*.cpp' '*.hpp' '*.h' '*.inl' '*.slang' |
    awk '/^\+\+\+ b\//{file=substr($0,7)} /^@@/{split($3,a,","); line=substr(a[1],2)-1} /^\+[^+]/{line++; print file ":" line ":" substr($0,2)} /^ /{line++}' |
    grep -E '//|/\*' |
    sed -E 's#^([^:]+:[0-9]+:).*(//|/\*)(.*)$#\1\3#' |
    grep -iE "$banned" || true)

if [[ -n "$bad" ]]; then
    echo "$bad"
    echo "error: added comments use promotional wording or exclamation marks (see docs/COMMENT_STYLE.md)" >&2
    exit 1
fi
echo "added comments follow docs/COMMENT_STYLE.md"
