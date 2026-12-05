// CyBryd - sdk/CallingScript.h
// Which script context is calling into C++ on this thread. Binder::call and Binder::callFast set it around the C++
// method they run, for every runtime, so a reflected C++ function can tell which profile called it (CyBryd::Interop
// checks the caller's rights this way). Calls nest: a script calling C++ that runs another script that calls C++
// sees the innermost caller; the outer one comes back when the inner call returns.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/Config.h"

#include <optional>

namespace cybryd {

class BrydHost;

struct CallingScript {
    BrydHost* host = nullptr;
    ScriptContextId context = kDefaultContext;
};

/// The script context whose call into C++ is running on this thread; nullopt when C++ was not called by a script
/// (through a Binder).
[[nodiscard]] CYBRYD_SDK_API std::optional<CallingScript> callingScript() noexcept;

/// Marks a call from a script context into C++ on this thread, for its lifetime (what Binder does). A runtime that
/// calls reflected C++ without a Binder uses one around the call.
class CallingScriptScope {
public:
    CYBRYD_SDK_API CallingScriptScope(BrydHost& host, ScriptContextId context) noexcept;
    CYBRYD_SDK_API ~CallingScriptScope();
    CallingScriptScope(const CallingScriptScope&) = delete;
    CallingScriptScope& operator=(const CallingScriptScope&) = delete;

private:
    CallingScript previous_{};
    bool hadPrevious_ = false;
};

} // namespace cybryd
