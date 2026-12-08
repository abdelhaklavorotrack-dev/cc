#!/usr/bin/env python3
"""Fail when an engine module includes another module's headers without linking it (ADR 0017).

CMake's layer check (cmake/NovaLayerCheck.cmake) only sees link edges. Include paths can leak past it,
e.g. through a dependency's transitive include directories. This script reads every
`#include "nova/<module>/..."` under engine/<m>/ and requires <module> to be in m's transitive link closure,
taken from the Nova::<x> references in engine/<m>/CMakeLists.txt.

Edges marked WARN_ONLY in cmake/NovaLayers.cmake are reported but do not fail.
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
ENGINE = ROOT / "engine"
INCLUDE_RE = re.compile(r'^\s*#\s*include\s*"(nova/[^"]+)"', re.M)
SOURCE_SUFFIXES = {".h", ".hpp", ".inl", ".cpp", ".cc"}

# Header-only files that knowingly sit in a lower module while depending on a higher one. Each entry names
# the roadmap item that moves it; the file is skipped, every other file in the module is still checked.
KNOWN_EXCEPTIONS = {
    "engine/editor/include/nova/editor/thumbnail_cache.hpp":
        "renderer-backed thumbnail cache, header-only and used only by the Studio app; moves out of editor in P1-12",
}


def header_owners() -> dict[str, str]:
    """Map 'nova/x/y.hpp' to the module whose include/ directory holds it (the path prefix can differ)."""
    owners: dict[str, str] = {}
    for header in ENGINE.glob("*/include/nova/**/*"):
        if header.is_file():
            module = header.relative_to(ENGINE).parts[0]
            owners[header.relative_to(ENGINE / module / "include").as_posix()] = module
    return owners


def direct_deps() -> dict[str, set[str]]:
    deps: dict[str, set[str]] = {}
    for cmake in sorted(ENGINE.glob("*/CMakeLists.txt")):
        module = cmake.parent.name
        text = cmake.read_text(encoding="utf-8")
        deps[module] = {d for d in re.findall(r"Nova::([a-z_]+)", text) if d != module}
    return deps


def closure(deps: dict[str, set[str]], module: str) -> set[str]:
    seen: set[str] = set()
    stack = list(deps.get(module, ()))
    while stack:
        cur = stack.pop()
        if cur in seen:
            continue
        seen.add(cur)
        stack.extend(deps.get(cur, ()))
    return seen


def warn_only_edges() -> set[tuple[str, str]]:
    text = (ROOT / "cmake" / "NovaLayers.cmake").read_text(encoding="utf-8")
    return set(re.findall(r"nova_forbid_dependency\((\w+)\s+(\w+)\s+WARN_ONLY", text))


def main() -> int:
    deps = direct_deps()
    modules = set(deps)
    owners = header_owners()
    warn_only = warn_only_edges()
    errors, warnings = [], []
    for module in sorted(modules):
        allowed = closure(deps, module) | {module}
        for path in sorted((ENGINE / module).rglob("*")):
            if path.suffix not in SOURCE_SUFFIXES or not path.is_file():
                continue
            rel = path.relative_to(ROOT).as_posix()
            if rel in KNOWN_EXCEPTIONS:
                warnings.append(f"{rel}: skipped ({KNOWN_EXCEPTIONS[rel]})")
                continue
            text = path.read_text(encoding="utf-8", errors="replace")
            for match in INCLUDE_RE.finditer(text):
                target = owners.get(match.group(1))
                if target is None or target in allowed:
                    continue
                line = text.count("\n", 0, match.start()) + 1
                msg = f"{rel}:{line}: {module} includes {match.group(1)} from {target} but does not link Nova::{target}"
                (warnings if (module, target) in warn_only else errors).append(msg)
    for w in warnings:
        print(f"warning: {w}")
    for e in errors:
        print(f"error: {e}", file=sys.stderr)
    if errors:
        print(f"{len(errors)} cross-module include(s) without a link dependency (ADR 0017)", file=sys.stderr)
        return 1
    print(f"module includes match link dependencies ({len(modules)} modules)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
