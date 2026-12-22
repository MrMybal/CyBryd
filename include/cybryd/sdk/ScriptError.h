// CyBryd - sdk/ScriptError.h
// Which failure ends a call into a script. A refusal of C++ becomes an error of the script, and the runtime keeps its
// Status for the host, which decides by its code; but a script may catch that error, go on, and fail later for a reason
// of its own. The text of the error that ended the call tells them apart: it holds the message of the refusal when the
// script did not catch it, threw it again or wrapped it.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/Config.h"

#include <string_view>

namespace cybryd {

/// Whether `error`, the text of the error that ended a call, comes from `failure`.
[[nodiscard]] inline bool comesFrom(std::string_view error, const Status& failure) noexcept {
    return failure.failed() && error.find(failure.message()) != std::string_view::npos;
}

} // namespace cybryd
