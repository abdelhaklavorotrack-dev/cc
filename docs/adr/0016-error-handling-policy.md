# 16. Error-handling policy

- Status: Accepted
- Date: 2026-12-08

## Context
Before this decision the engine reported failures in at least four ways: `bool` with a `std::string* out_err`
(`pak_archive`, `fs_atomic`), `std::optional<T>` with an error string (`model`), report structs carrying an
`error` field next to a `bool` (`ActorLoadReport`), and assertions. Callers could ignore errors silently, messages
often lacked the file or entry they were about, and no two loaders could be composed without glue code.
The engine itself does not throw. The 23 `catch` blocks all wrap standard-library or OS calls.
ADR 0002 already allows `std::expected` (C++23).

## Decision
1. **Expected failures return `nova::Result<T>`** (`std::expected<T, nova::Error>`, `nova/core/result.hpp`).
   Expected means the cause is outside the program: a missing file, corrupt or truncated data, an unsupported
   version, a full disk, or invalid user input.
2. **`nova::Error` = `Errc` code + `message` + `context`.** The code is for programs to branch on (`NotFound`,
   `Io`, `Parse`, `Version`, `InvalidArgument`, `Unsupported`). The message is for people. The context says
   *where*: a path, an archive entry, a byte offset. `Error::describe()` formats all three for logs and toasts.
3. **Programming errors are not `Result`s.** Broken invariants and impossible states use `NOVA_VERIFY` /
   `NOVA_ASSERT` (`nova/core/assert.hpp`), never for bad user data.
4. **No exception crosses a module boundary.** Code that calls a throwing library catches at that call site and
   converts to `Result`. Engine code does not throw.
5. **Propagation** uses `NOVA_TRY(expr);` (statement form, portable to MSVC). Where a value is needed, write
   `auto r = f(); if (!r) return std::unexpected(r.error());`.
6. **All `Result`-returning functions are `[[nodiscard]]`**, and clang-tidy `bugprone-unused-return-value`
   stays on.

## Migration
One module per pull request. The old signature stays for one release as a `[[deprecated]]` wrapper, so
out-of-tree code keeps compiling. In-tree callers migrate in the same PR, because `-Werror` turns the
deprecation into a build error.
- Done: `core::write_file_atomic`, `pak::PakArchive::mount` / `read_file`.
- Next: `actor_io` (`load_actor_file`, which keeps `ActorLoadReport` for warnings), `anim_io`, `audio_file`
  decoders, `model` loaders.

## Consequences
- Call sites that used to `return write_file_atomic(...)` from a `bool` function now write `.has_value()` or
  forward the `Error`.
- Error text shown to users now always includes the path or entry it is about.
- `Result<void>` cannot be converted to `bool` implicitly, so stored results are explicit (`if (r)`,
  `r.has_value()`).
