// CyBryd - sdk/ScriptLink.h
// How a script function given to C++ reaches the script it belongs to, on any thread, whatever happened to it.
//
// A cysigyr::ScriptCallable is invalidated when its script goes away, but a call that began just before may be waiting
// for the script lock while another thread unloads the script: by the time it has the lock, the script is freed. So
// the target of a callable never holds a pointer to its script (or runtime): it holds a ScriptLink::Ref, which looks
// the script up under the lock and answers InvalidState once it is gone.
//
//     struct MyScript { explicit MyScript(ScriptMutex m) : link(std::move(m), *this) {}  ScriptLink<MyScript> link; };
//     struct MyTarget { ScriptLink<MyScript>::Ref script; int function; };          // made with script.link.ref()
//     Result<Variant> call(void* target, Span<const Variant> args) noexcept {      // ScriptCallableOps::call
//         const auto& t = *static_cast<const MyTarget*>(target);
//         return t.script.use("The script of this function is gone", [&](MyScript& s) { return run(s, t, args); });
//     }
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/Config.h"

#include <memory>
#include <mutex>
#include <utility>

namespace cybryd {

/// The lock scripts run under: recursive, for scripts call C++ which may call scripts again. Shared, for a call that
/// waits for it may outlive the runtime.
using ScriptMutex = std::shared_ptr<std::recursive_mutex>;

/// A member of what the functions belong to (a version of a script, a runtime). Destroy it under the lock.
template <typename Owner>
class ScriptLink {
    struct State {
        ScriptMutex mutex;
        Owner* owner; ///< read and written under `mutex`; nullptr once it is gone
    };

public:
    class Ref {
    public:
        /// `call(Owner&)` under the script lock, or InvalidState with the message `gone` (a literal).
        template <typename Call>
        Result<Variant> use(const char* gone, Call&& call) const {
            const std::scoped_lock lock(*state_->mutex);
            if (state_->owner == nullptr) {
                return Status(ErrorCode::InvalidState, gone);
            }
            return std::forward<Call>(call)(*state_->owner);
        }

    private:
        friend class ScriptLink;
        explicit Ref(std::shared_ptr<const State> state) noexcept : state_(std::move(state)) {}
        std::shared_ptr<const State> state_;
    };

    ScriptLink(ScriptMutex mutex, Owner& owner) : state_(std::make_shared<State>(State{std::move(mutex), &owner})) {}
    ~ScriptLink() { state_->owner = nullptr; }
    ScriptLink(const ScriptLink&) = delete;
    ScriptLink& operator=(const ScriptLink&) = delete;

    [[nodiscard]] Ref ref() const noexcept { return Ref(state_); }

private:
    std::shared_ptr<State> state_;
};

} // namespace cybryd
