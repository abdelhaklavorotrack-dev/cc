# NOVA-LuminaRT 1.0 roadmap

This is the single source of truth for what is planned, in progress and done. It replaces the numbered list
that used to be in the README and the phase list in the old handoff document
([`docs/archive/PROJECT_HANDOFF_AND_PLAN.md`](archive/PROJECT_HANDOFF_AND_PLAN.md)). Those two disagreed with
each other, for example on whether Phases D and E were done.

Phase and item IDs (`P0`, `P1-04`, `P5C-03`, …) come from the NOVA 1.0 technical specification. Every pull
request names the item it works on in the **Roadmap item** field of the PR template. CI checks that the ID
exists in this file.

Status: **done** · **in review** (open PR) · **in progress** · **planned** · **deferred** (after 1.0)

## P0 — Stabilise and clean up

| ID | Item | Status |
|----|------|--------|
| P0-01 | Remove personal absolute paths; shared asset-root resolver | done |
| P0-02 | Pin every dependency (SHA-256 / full commit), pin check in CI | in review |
| P0-03 | Test counts from CTest JUnit output, not hand-written | in review |
| P0-04 | One roadmap (this file), archived handoff plan, PR template | in review |
| P0-05 | Restore ADR 0010, mark ADR 0011 withdrawn, sequence check | in review |
| P0-06 | `.clang-tidy`, format/tidy check on changed files, PR trigger | in review |
| P0-07 | Wall-clock budgets opt-in (`NOVA_PERF_ASSERTS`), timing-assert check | in review |
| P0-08 | Comment style guide, check on added lines | in review |
| P0-09 | Unified error policy (`Result<T>` / `Error`, no exceptions across modules); core done, loaders next | in progress |
| P0-10 | Coverage report (gcovr, Cobertura + summary) | in review |

## P1 — Architecture foundation

| ID | Item | Status |
|----|------|--------|
| P1-01 | Separate gameplay from renderer | planned |
| P1-02 | Move Actor commands into `engine/world` | planned |
| P1-03 | Enforce module layering in CMake (ADR 0017) | in review |
| P1-04 | Work-stealing job system (priorities, dependencies, async; Jolt bridge is P1-05) | in review |
| P1-05 | One thread pool for Jolt and the renderer | planned |
| P1-06 | Memory: frame arena and tagged allocation (consumers migrate with P3/P5) | in review |
| P1-07 | SIMD / SoA math layer | planned |
| P1-08 | Lightweight `TypeRegistry` reflection | planned |
| P1-09 | Hybrid ECS decision and crowd model | planned |
| P1-10 | `format_version` and migrations | planned |
| P1-11 | Unified logging: channel levels, NOVA_LOG, rotating file sink, stdio check | in review |
| P1-12 | Split oversized source files | planned |

## Later phases

Each phase is broken into items in its chapter of the specification. Items get rows here when work on the
phase starts.

| Phase | Scope | Status |
|-------|-------|--------|
| P2 | Runtime/editor split, asset pipeline, packaging and shipping | planned |
| P3 | Graphics (plus the graphics items of P11) | planned |
| P4 | Physics and simulation (P4-01 … P4-09) | planned |
| P5 | Animation and characters (P5-01 … P5-08; P5-09 motion matching deferred) | planned |
| P5C | Character cloth and secondary motion (P5C-01 … P5C-09) | planned |
| P6 | Gameplay framework (P6-01 … P6-07) | planned |
| P7 | Lua and visual scripting | planned |
| P8 | Editor and user experience | planned |
| P9 | Quality and release (coverage threshold, release gates) | planned |
| P11 | Advanced features beyond the 1.0 core | deferred |

## Earlier milestones

Work finished before this roadmap existed is summarised in the archived handoff document. That covers the
foundation, the Vulkan RHI, hybrid RT lighting (ADR 0009), Jolt physics, the Actor system and Actor Studio. New
work is tracked only here.
