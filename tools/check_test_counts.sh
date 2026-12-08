#!/usr/bin/env bash
# Fails when docs or workflows hard-code a test count ("93 tests", "316 test cases").
# Counts come from CTest's JUnit output in CI; hand-written numbers go stale.
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"

pattern='\b[0-9]{2,}\+? *(unit |doctest |gpu )?(tests|test cases)\b'
if git grep -nIiE "$pattern" -- 'README.md' 'docs/*.md' '.github/*.yml' ':!docs/archive/*'; then
    echo "error: hard-coded test counts; link the CI test summary instead" >&2
    exit 1
fi
echo "no hard-coded test counts"
