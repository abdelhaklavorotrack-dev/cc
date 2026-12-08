#!/usr/bin/env bash
# Fails on wall-clock assertions that are not gated behind NOVA_PERF_ASSERTS.
# Absolute timing budgets fail on slow, shared or sanitizer CI runners and say nothing about correctness.
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"

# A CHECK/REQUIRE comparing a *ms / *_ms / elapsed value against a literal with < or <=.
pattern='(CHECK|REQUIRE|EXPECT)[A-Z_]*\(.*\b[A-Za-z_.()]*(ms|_ms|msec|elapsed|seconds)[A-Za-z_]*(\(\))? *(<|<=) *[0-9]'
hits=$(git grep -nIE "$pattern" -- '*.cpp' '*.hpp' '*.inl' | grep -v 'NOVA_PERF_ASSERTS' || true)
if [[ -n "$hits" ]]; then
    echo "$hits"
    echo 'error: gate wall-clock budgets with: if (std::getenv("NOVA_PERF_ASSERTS")) CHECK(...)' >&2
    exit 1
fi
echo "no ungated timing assertions"
