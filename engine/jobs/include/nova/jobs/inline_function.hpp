#pragma once

// Move-only callable with small-buffer storage (spec P1-04). Callables up to `Capacity` bytes live inside the
// object, so submitting a typical job lambda does not allocate; larger ones fall back to the heap.

#include "nova/core/types.hpp"

#include <cstddef>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>

namespace nova::jobs {

template <class Signature, usize Capacity = 64>
class InlineFunction;

template <class R, class... Args, usize Capacity>
class InlineFunction<R(Args...), Capacity> {
public:
    InlineFunction() noexcept = default;
    InlineFunction(std::nullptr_t) noexcept {}

    template <class F, class D = std::decay_t<F>>
        requires(!std::is_same_v<D, InlineFunction> && std::is_invocable_r_v<R, D&, Args...>)
    InlineFunction(F&& f) { // NOLINT(google-explicit-constructor): mirrors std::function
        if constexpr (kFitsInline<D>) {
            ::new (static_cast<void*>(storage_)) D(std::forward<F>(f));
            ops_ = &kInlineOps<D>;
        } else {
            *reinterpret_cast<D**>(storage_) = new D(std::forward<F>(f));
            ops_ = &kHeapOps<D>;
        }
    }

    InlineFunction(InlineFunction&& other) noexcept { move_from(other); }
    InlineFunction& operator=(InlineFunction&& other) noexcept {
        if (this != &other) {
            reset();
            move_from(other);
        }
        return *this;
    }
    InlineFunction& operator=(std::nullptr_t) noexcept {
        reset();
        return *this;
    }
    InlineFunction(const InlineFunction&) = delete;
    InlineFunction& operator=(const InlineFunction&) = delete;
    ~InlineFunction() { reset(); }

    R operator()(Args... args) { return ops_->invoke(storage_, std::forward<Args>(args)...); }
    explicit operator bool() const noexcept { return ops_ != nullptr; }

private:
    struct Ops {
        R (*invoke)(void* storage, Args&&... args);
        void (*move)(void* dst, void* src) noexcept; // move-constructs into dst and destroys src
        void (*destroy)(void* storage) noexcept;
    };

    template <class D>
    static constexpr bool kFitsInline = sizeof(D) <= Capacity && alignof(D) <= alignof(std::max_align_t) &&
                                        std::is_nothrow_move_constructible_v<D>;

    template <class D>
    static constexpr Ops kInlineOps{
        [](void* s, Args&&... a) -> R { return (*static_cast<D*>(s))(std::forward<Args>(a)...); },
        [](void* dst, void* src) noexcept {
            ::new (dst) D(std::move(*static_cast<D*>(src)));
            std::destroy_at(static_cast<D*>(src));
        },
        [](void* s) noexcept { std::destroy_at(static_cast<D*>(s)); },
    };

    template <class D>
    static constexpr Ops kHeapOps{
        [](void* s, Args&&... a) -> R { return (**static_cast<D**>(s))(std::forward<Args>(a)...); },
        [](void* dst, void* src) noexcept { *static_cast<D**>(dst) = *static_cast<D**>(src); },
        [](void* s) noexcept { delete *static_cast<D**>(s); },
    };

    void move_from(InlineFunction& other) noexcept {
        if (other.ops_) {
            other.ops_->move(storage_, other.storage_);
            ops_ = other.ops_;
            other.ops_ = nullptr;
        }
    }

    void reset() noexcept {
        if (ops_) {
            ops_->destroy(storage_);
            ops_ = nullptr;
        }
    }

    alignas(std::max_align_t) std::byte storage_[Capacity];
    const Ops* ops_ = nullptr;

public:
    // True when a callable of type F is stored without a heap allocation.
    template <class F>
    static constexpr bool stores_inline = kFitsInline<std::decay_t<F>>;
};

} // namespace nova::jobs
