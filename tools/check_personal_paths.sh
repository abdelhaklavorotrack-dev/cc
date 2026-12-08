#!/usr/bin/env bash
# Fails when tracked source files contain absolute paths into a user's home directory.
# Such paths only work on one machine and leak the author's account name.
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"

pattern='([A-Za-z]:[\\/]+Users[\\/]+[A-Za-z0-9._-]+|/Users/[A-Za-z0-9._-]+/|/home/[A-Za-z0-9._-]+/)'

if git grep -nIE "$pattern" -- \
    '*.c' '*.cc' '*.cpp' '*.h' '*.hpp' '*.inl' '*.mm' '*.slang' '*.hlsl' '*.glsl' \
    '*.cmake' '*CMakeLists.txt' '*.py' '*.sh' '*.bat' '*.ps1' '*.json' '*.yml' '*.yaml'; then
    echo "error: personal absolute paths found; resolve assets via nova::core::resolve_asset / NOVA_ASSETS_DIR" >&2
    exit 1
fi
echo "no personal paths found"
