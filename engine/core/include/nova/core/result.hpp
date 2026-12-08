#pragma once

// Error-handling vocabulary (ADR 0016). Expected failures — a missing file, corrupt data, an unsupported
// version — are returned as Result<T>. NOVA_VERIFY/NOVA_ASSERT stay reserved for programming errors.

#include "nova/core/types.hpp"

#include <expected>
#include <string>
#include <string_view>
#include <utility>

namespace nova {

enum class Errc : u16 {
    Unknown,
    NotFound,
    Io,
    Parse,
    Version,
    InvalidArgument,
    Unsupported,
};

[[nodiscard]] constexpr std::string_view to_string(Errc c) noexcept {
    switch (c) {
    case Errc::NotFound: return "not found";
    case Errc::Io: return "I/O error";
    case Errc::Parse: return "parse error";
    case Errc::Version: return "unsupported version";
    case Errc::InvalidArgument: return "invalid argument";
    case Errc::Unsupported: return "unsupported";
    case Errc::Unknown: break;
    }
    return "unknown error";
}

struct Error {
    Errc code = Errc::Unknown;
    std::string message{}; // what went wrong, for humans
    std::string context{}; // where: path, entry name, byte offset

    // "message (context)", or just the message when there is no context.
    [[nodiscard]] std::string describe() const {
        if (context.empty()) return message.empty() ? std::string(to_string(code)) : message;
        return (message.empty() ? std::string(to_string(code)) : message) + " (" + context + ")";
    }
};

template <class T>
using Result = std::expected<T, Error>;

[[nodiscard]] inline std::unexpected<Error> fail(Errc code, std::string message, std::string context = {}) {
    return std::unexpected<Error>(Error{code, std::move(message), std::move(context)});
}

} // namespace nova

// Propagates the error of a Result-returning expression from the enclosing function.
// Expression-statement form only (no value), because statement-expressions are not portable to MSVC:
//   NOVA_TRY(pak.mount(path));
#define NOVA_TRY(expr)                                                                                       \
    do {                                                                                                     \
        if (auto&& nova_try_result_ = (expr); !nova_try_result_) {                                           \
            return std::unexpected(std::move(nova_try_result_).error());                                     \
        }                                                                                                    \
    } while (false)
