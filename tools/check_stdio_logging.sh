#!/usr/bin/env bash
# Engine and app code reports through nova::log (spec P1-11), so output can be filtered per channel, sent to
# the log file and silenced in shipping builds. Fails on direct console output outside tests and tools.
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"

pattern='std::(cout|cerr|clog)|fprintf\((stdout|stderr)|std::printf\(|(^|[^A-Za-z0-9_:.>])printf\(|(^|[^A-Za-z0-9_:.>])puts\('
hits=$(git grep -nIE "$pattern" -- 'engine/*.cpp' 'engine/*.hpp' 'engine/*.inl' 'apps/*.cpp' 'apps/*.hpp' 'apps/*.inl' \
    ':!engine/*/tests/*' ':!apps/*/tests/*' || true)
if [[ -n "$hits" ]]; then
    echo "$hits"
    echo "error: use NOVA_INFO/NOVA_WARN/... (nova/core/log.hpp) instead of printing to the console" >&2
    exit 1
fi
echo "no direct console output in engine/app code"
