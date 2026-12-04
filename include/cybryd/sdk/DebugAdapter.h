// CyBryd - sdk/DebugAdapter.h
// The debugging logic a runtime shares with the others (CyBryd::SDK): breakpoints by line or by node, stepping,
// pause requests, both stop models of CySigyr (blocking onBreakpoint, or asynchronous onStopped with the thread
// parked in a cysigyr::ScriptDebugGate), the frames of a stop and the variable references handed to a debugger.
// The runtime keeps what only it knows: where its script threads are (line, node, call depth), how to collect their
// frames and how to read their variables (on the stopped thread, through runOnStopped).
//
// On the script thread, where a line or a node starts:
//     if (adapter.armed()) {
//         if (auto why = adapter.check(thread, where)) {
//             const auto action = adapter.stop(thread, where, *why, [&] { return collectFrames(); });
//             if (action == ScriptDebugAction::Abort) { ... fail the call with Cancelled ... }
//         }
//     }
// From the debugger (any thread), the runtime forwards debugResume, debugPause, debugThreads, stackTrace,
// setSourceBreakpoints and setExceptionBreakMode to the adapter, and runs scopes / variables / evaluate on the
// stopped thread with runOnStopped.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/Config.h"

#include "cysigyr/script/ScriptDebug.h"
#include "cysigyr/script/ScriptDebugGate.h"
#include "cysokl/types/Delegate.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

CYBRYD_DLL_CLASSES_BEGIN
namespace cybryd {

using cysigyr::ScriptThreadId;

/// Where a script thread is about to run: a line of a text script or a node of a graph.
struct DebugLocation {
    std::string_view virtualPath;
    u32 line = 0;
    std::string_view nodeId;
    u32 depth = 0; ///< Script call depth of the thread (1 = the outermost script frame).
};

struct DebugStop {
    cysigyr::ScriptStopReason reason = cysigyr::ScriptStopReason::Breakpoint;
    u32 breakpointId = 0;
    std::string message; ///< Exception text (ScriptStopReason::Exception).
};

/// A value a debugger may expand, as the runtime describes it (`a`, `b` and `c` are the runtime's own).
struct DebugReference {
    ScriptThreadId thread = 0;
    u64 a = 0;
    u64 b = 0;
    std::string c;
};

class CYBRYD_SDK_API DebugAdapter {
public:
    explicit DebugAdapter(std::string runtimeName);
    ~DebugAdapter();
    DebugAdapter(const DebugAdapter&) = delete;
    DebugAdapter& operator=(const DebugAdapter&) = delete;

    /// The id of the calling OS thread as a script thread (stable, unique in the process, never 0).
    [[nodiscard]] static ScriptThreadId currentThread() noexcept;

    void setHook(cysigyr::IScriptDebugHook* hook) noexcept;
    [[nodiscard]] cysigyr::IScriptDebugHook* hook() const noexcept { return hook_.load(std::memory_order_acquire); }

    /// Whether check() can stop now (breakpoints, a step or a pause pending). One relaxed load: call it first.
    [[nodiscard]] bool armed() const noexcept { return armed_.load(std::memory_order_relaxed); }

    // --- Breakpoints ----------------------------------------------------------------------------------------------
    /// IScriptRuntime::addBreakpoint (blocking model): kept beside those of setSourceBreakpoints.
    void addBreakpoint(const cysigyr::ScriptBreakpoint& bp);
    void clearBreakpoints() noexcept;
    /// Replaces the breakpoints of `virtualPath` (DAP setBreakpoints). A line breakpoint binds to `bindLine(line)`
    /// (the executable line it moves to, 0 when there is none); a node breakpoint binds when `bindNode(nodeId)`.
    /// A missing binder leaves that kind unverified. Conditions, hit counts and log messages are refused
    /// (unverified with a message): the runtimes built on this adapter do not advertise them.
    [[nodiscard]] std::vector<cysigyr::ScriptBreakpointStatus> setSourceBreakpoints(
        std::string_view virtualPath, cysokl::Span<const cysigyr::ScriptBreakpoint> breakpoints,
        cysokl::FunctionRef<u32(u32)> bindLine, cysokl::FunctionRef<bool(std::string_view)> bindNode);
    /// The lines of the breakpoints that apply to `virtualPath`: a runtime binds them when it loads that script.
    [[nodiscard]] std::vector<u32> lines(std::string_view virtualPath) const;
    void setExceptionBreakMode(cysigyr::ScriptExceptionBreakMode mode) noexcept;
    [[nodiscard]] cysigyr::ScriptExceptionBreakMode exceptionBreakMode() const noexcept {
        return exceptionMode_.load(std::memory_order_relaxed);
    }
    /// Whether a script error should stop the thread (exception break mode set and a hook attached).
    [[nodiscard]] bool breaksOnErrors() const noexcept;

    // --- Script thread ----------------------------------------------------------------------------------------
    /// Whether to stop at `where`: a breakpoint there, the step in progress reaching it, or a pause request.
    [[nodiscard]] std::optional<DebugStop> check(ScriptThreadId thread, const DebugLocation& where);
    /// Stops the thread: with an asynchronous hook it parks until debugResume, otherwise it calls onBreakpoint.
    /// `frames` gives the call stack, innermost first (frameId and threadId are filled here). Returns the action,
    /// already applied to the stepping state (Continue with no hook attached).
    [[nodiscard]] cysigyr::ScriptDebugAction stop(ScriptThreadId thread, const DebugLocation& where, const DebugStop& why,
                                                  cysokl::FunctionRef<std::vector<cysigyr::ScriptStackFrame>()> frames);
    /// The outermost script frame of `thread` returned: a step in progress ends there.
    void finished(ScriptThreadId thread) noexcept;

    // --- Debugger side (any thread) ---------------------------------------------------------------------------
    [[nodiscard]] Status resume(ScriptThreadId thread, cysigyr::ScriptDebugAction action);
    [[nodiscard]] Status pause(ScriptThreadId thread);
    [[nodiscard]] std::vector<cysigyr::ScriptDebugThread> threads() const;
    [[nodiscard]] Result<std::vector<cysigyr::ScriptStackFrame>> stackTrace(ScriptThreadId thread, u32 startFrame,
                                                                            u32 maxFrames) const;
    /// The stopped thread and frame level (0 = innermost) of a frame id. NotFound once the thread resumed.
    [[nodiscard]] Result<std::pair<ScriptThreadId, u32>> frame(u64 frameId) const;
    /// Runs `task` on the stopped `thread` (inline when called from it). NotFound when it is not stopped.
    [[nodiscard]] Status runOnStopped(ScriptThreadId thread, cysokl::FunctionRef<void()> task);
    /// A reference for ScriptDebugVariable::variablesReference, valid until `ref.thread` resumes (never 0).
    [[nodiscard]] u64 addReference(DebugReference ref);
    [[nodiscard]] std::optional<DebugReference> reference(u64 id) const;

    /// Releases every parked thread with Abort and stops parking (runtime shutdown).
    void close() noexcept;

private:
    struct Line {
        std::string path;
        u32 line = 0;
        std::string nodeId;
        u32 id = 0;
        bool fromSource = false; ///< set by setSourceBreakpoints (replaced per path), else by addBreakpoint
    };
    enum class Step : u8 { None, Into, Over, Out };

    void rearm() noexcept;
    void apply(ScriptThreadId thread, cysigyr::ScriptDebugAction action, const DebugLocation& where);
    void forget(ScriptThreadId thread);

    std::string runtimeName_;
    std::atomic<cysigyr::IScriptDebugHook*> hook_{nullptr};
    std::atomic<bool> armed_{false};
    std::atomic<cysigyr::ScriptExceptionBreakMode> exceptionMode_{cysigyr::ScriptExceptionBreakMode::Never};
    cysigyr::ScriptDebugGate gate_;

    mutable std::mutex mutex_;
    std::vector<Line> breakpoints_;
    // The step in progress (one thread at a time).
    Step step_ = Step::None;
    ScriptThreadId stepThread_ = 0;
    std::string stepPath_;
    std::string stepNode_;
    u32 stepLine_ = 0;
    u32 stepDepth_ = 0;
    std::atomic<bool> pausePending_{false};
    // Where each thread last stopped: it does not stop there again before it moves.
    bool anchored_ = false;
    ScriptThreadId anchorThread_ = 0;
    std::string anchorPath_;
    std::string anchorNode_;
    u32 anchorLine_ = 0;
    u32 anchorDepth_ = 0;
    // The frames of each stopped thread, and the references handed out while it is stopped.
    std::unordered_map<ScriptThreadId, std::vector<cysigyr::ScriptStackFrame>> stopped_;
    std::unordered_map<u64, std::pair<ScriptThreadId, u32>> frames_;
    std::unordered_map<u64, DebugReference> references_;
    std::vector<ScriptThreadId> seen_;
    u64 nextFrame_ = 1;
    u64 nextReference_ = 1;
};

} // namespace cybryd
CYBRYD_DLL_CLASSES_END
