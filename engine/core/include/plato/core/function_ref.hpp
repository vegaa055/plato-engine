// FunctionRef: a non-owning reference to something callable, for passing a callback that
// is only called during the call it is passed to (an integrator's acceleration function).
// It never allocates and costs one indirect call, unlike std::function.
//
// It does not extend the life of what it refers to: hold one only as a parameter.
#pragma once

#include <plato/core/assert.hpp>

#include <functional>
#include <memory>
#include <type_traits>
#include <utility>

namespace plato {

template <class Signature>
class FunctionRef;

template <class R, class... Args>
class FunctionRef<R(Args...)> {
public:
    /// Refers to `callable` (a lambda, a function object): it must outlive every call.
    template <class F>
        requires(!std::is_same_v<std::remove_cvref_t<F>, FunctionRef> &&
                 !std::is_function_v<std::remove_reference_t<F>> &&
                 std::is_invocable_r_v<R, F&, Args...>)
    FunctionRef(F&& callable) noexcept // NOLINT(google-explicit-constructor): by design
        : target_{.object = const_cast<void*>(static_cast<const void*>(std::addressof(callable)))}
        , call_([](Target target, Args... args) -> R {
            using Pointer = std::add_pointer_t<std::remove_reference_t<F>>;
            return std::invoke(*static_cast<Pointer>(target.object), std::forward<Args>(args)...);
        }) {}

    /// Refers to a plain function.
    FunctionRef(R (*function)(Args...)) noexcept // NOLINT(google-explicit-constructor)
        : target_{.function = function}
        , call_([](Target target, Args... args) -> R {
            return target.function(std::forward<Args>(args)...);
        }) {
        PLATO_ASSERT(function != nullptr);
    }

    R operator()(Args... args) const { return call_(target_, std::forward<Args>(args)...); }

private:
    // A function pointer need not fit in a void*: each has its own member.
    union Target {
        void* object;
        R (*function)(Args...);
    };

    Target target_;
    R (*call_)(Target, Args...);
};

} // namespace plato
