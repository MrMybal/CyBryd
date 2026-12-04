// CyBryd - sdk/DebugAdapter.cpp
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/sdk/DebugAdapter.h"

#include <algorithm>

namespace cybryd {

using cysigyr::ScriptDebugAction;
using cysigyr::ScriptStackFrame;

DebugAdapter::DebugAdapter(std::string runtimeName) : runtimeName_(std::move(runtimeName)) {}

DebugAdapter::~DebugAdapter() { close(); }

ScriptThreadId DebugAdapter::currentThread() noexcept {
    static std::atomic<ScriptThreadId> next{1};
    thread_local const ScriptThreadId id = next.fetch_add(1, std::memory_order_relaxed);
    return id;
}

void DebugAdapter::setHook(cysigyr::IScriptDebugHook* hook) noexcept { hook_.store(hook, std::memory_order_release); }

// --- Breakpoints --------------------------------------------------------------------------------------------------

void DebugAdapter::addBreakpoint(const cysigyr::ScriptBreakpoint& bp) {
    if (!bp.enabled || (bp.line == 0 && bp.nodeId.empty())) {
        return;
    }
    std::scoped_lock lock(mutex_);
    breakpoints_.push_back(Line{bp.virtualPath, bp.line, bp.nodeId, bp.id, false});
    rearm();
}

void DebugAdapter::clearBreakpoints() noexcept {
    std::scoped_lock lock(mutex_);
    breakpoints_.clear();
    step_ = Step::None;
    rearm();
}

std::vector<cysigyr::ScriptBreakpointStatus> DebugAdapter::setSourceBreakpoints(
    std::string_view virtualPath, cysokl::Span<const cysigyr::ScriptBreakpoint> breakpoints,
    cysokl::FunctionRef<u32(u32)> bindLine, cysokl::FunctionRef<bool(std::string_view)> bindNode) {
    std::vector<cysigyr::ScriptBreakpointStatus> out;
    out.reserve(breakpoints.size());
    std::vector<Line> lines;
    for (const cysigyr::ScriptBreakpoint& bp : breakpoints) {
        cysigyr::ScriptBreakpointStatus s{};
        s.id = bp.id;
        s.line = bp.line;
        if (!bp.condition.empty() || !bp.hitCondition.empty() || !bp.logMessage.empty()) {
            s.message = runtimeName_ + " does not support conditions, hit counts or log points";
            out.push_back(std::move(s));
            continue;
        }
        if (!bp.nodeId.empty()) {
            s.verified = bindNode ? bindNode(bp.nodeId) : false;
            if (!s.verified) {
                s.message = "no node '" + bp.nodeId + "' in a loaded graph '" + std::string(virtualPath) + "'";
            }
            if (bp.enabled) {
                lines.push_back(Line{std::string(virtualPath), 0, bp.nodeId, bp.id, true});
            }
        } else if (bp.line != 0) {
            const u32 bound = bindLine ? bindLine(bp.line) : 0;
            s.verified = bound != 0;
            s.line = bound != 0 ? bound : bp.line;
            if (!s.verified) {
                s.message = "no code at line " + std::to_string(bp.line) + " in a loaded script '" +
                            std::string(virtualPath) + "'";
            }
            if (bp.enabled) {
                lines.push_back(Line{std::string(virtualPath), s.line, {}, bp.id, true});
            }
        } else {
            s.message = "a breakpoint needs a line or a node";
        }
        out.push_back(std::move(s));
    }
    std::scoped_lock lock(mutex_);
    std::erase_if(breakpoints_, [&](const Line& l) { return l.fromSource && l.path == virtualPath; });
    breakpoints_.insert(breakpoints_.end(), lines.begin(), lines.end());
    rearm();
    return out;
}

std::vector<u32> DebugAdapter::lines(std::string_view virtualPath) const {
    std::vector<u32> out;
    std::scoped_lock lock(mutex_);
    for (const Line& l : breakpoints_) {
        if (l.line != 0 && (l.path.empty() || l.path == virtualPath)) {
            out.push_back(l.line);
        }
    }
    return out;
}

void DebugAdapter::setExceptionBreakMode(cysigyr::ScriptExceptionBreakMode mode) noexcept {
    exceptionMode_.store(mode, std::memory_order_relaxed);
}

bool DebugAdapter::breaksOnErrors() const noexcept {
    return exceptionBreakMode() != cysigyr::ScriptExceptionBreakMode::Never && hook() != nullptr;
}

// --- Script thread ------------------------------------------------------------------------------------------------

void DebugAdapter::rearm() noexcept {
    armed_.store(!breakpoints_.empty() || step_ != Step::None || pausePending_.load(std::memory_order_relaxed),
                 std::memory_order_relaxed);
}

std::optional<DebugStop> DebugAdapter::check(ScriptThreadId thread, const DebugLocation& where) {
    if (hook() == nullptr) {
        return std::nullopt;
    }
    if (pausePending_.load(std::memory_order_relaxed) && gate_.consumePauseRequest(thread)) {
        std::scoped_lock lock(mutex_);
        pausePending_.store(false, std::memory_order_relaxed);
        rearm();
        return DebugStop{cysigyr::ScriptStopReason::Pause, 0, {}};
    }
    std::scoped_lock lock(mutex_);
    const auto same = [&](std::string_view path, u32 line, std::string_view node) {
        return path == where.virtualPath && line == where.line && node == where.nodeId;
    };
    // Still where this thread last stopped: neither a breakpoint nor a step stops it again before it moves.
    if (anchored_ && anchorThread_ == thread) {
        if (same(anchorPath_, anchorLine_, anchorNode_) && anchorDepth_ == where.depth) {
            return std::nullopt;
        }
        anchored_ = false;
    }
    for (const Line& l : breakpoints_) {
        if (!l.path.empty() && l.path != where.virtualPath) {
            continue;
        }
        if ((!l.nodeId.empty() && l.nodeId == where.nodeId) || (l.nodeId.empty() && l.line != 0 && l.line == where.line)) {
            return DebugStop{cysigyr::ScriptStopReason::Breakpoint, l.id, {}};
        }
    }
    if (step_ != Step::None && stepThread_ == thread) {
        const bool moved = !same(stepPath_, stepLine_, stepNode_) || where.depth != stepDepth_;
        bool stop = false;
        switch (step_) {
        case Step::Into:
            stop = moved;
            break;
        case Step::Over:
            stop = where.depth < stepDepth_ || (where.depth == stepDepth_ && moved);
            break;
        case Step::Out:
            stop = where.depth < stepDepth_;
            break;
        case Step::None:
            break;
        }
        if (stop) {
            return DebugStop{cysigyr::ScriptStopReason::Step, 0, {}};
        }
    }
    return std::nullopt;
}

ScriptDebugAction DebugAdapter::stop(ScriptThreadId thread, const DebugLocation& where, const DebugStop& why,
                                     cysokl::FunctionRef<std::vector<ScriptStackFrame>()> frames) {
    cysigyr::IScriptDebugHook* hook = this->hook();
    if (hook == nullptr) {
        return ScriptDebugAction::Continue;
    }
    std::vector<ScriptStackFrame> stack = frames();
    if (stack.empty()) {
        ScriptStackFrame top{};
        top.virtualPath = std::string(where.virtualPath);
        top.line = where.line;
        top.nodeId = std::string(where.nodeId);
        stack.push_back(std::move(top));
    }
    {
        std::scoped_lock lock(mutex_);
        for (u32 level = 0; level < stack.size(); ++level) {
            const u64 id = nextFrame_++;
            stack[level].frameId = id;
            stack[level].threadId = thread;
            frames_.emplace(id, std::make_pair(thread, level));
        }
        stopped_[thread] = stack;
        if (std::find(seen_.begin(), seen_.end(), thread) == seen_.end()) {
            seen_.push_back(thread);
        }
    }
    ScriptDebugAction action = ScriptDebugAction::Continue;
    if (hook->supportsAsyncStops()) {
        cysigyr::ScriptStopEvent event{};
        event.runtimeName = runtimeName_;
        event.thread = thread;
        event.reason = why.reason;
        event.breakpointId = why.breakpointId;
        event.message = why.message;
        action = gate_.park(thread, [&] { hook->onStopped(event); });
        hook->onContinued(runtimeName_, thread);
    } else {
        action = hook->onBreakpoint(runtimeName_, stack.front(),
                                    cysokl::Span<const ScriptStackFrame>(stack.data(), stack.size()));
    }
    forget(thread);
    apply(thread, action, where);
    return action;
}

void DebugAdapter::apply(ScriptThreadId thread, ScriptDebugAction action, const DebugLocation& where) {
    std::scoped_lock lock(mutex_);
    switch (action) {
    case ScriptDebugAction::StepInto:
        step_ = Step::Into;
        break;
    case ScriptDebugAction::StepOver:
        step_ = Step::Over;
        break;
    case ScriptDebugAction::StepOut:
        step_ = Step::Out;
        break;
    case ScriptDebugAction::Continue:
    case ScriptDebugAction::Abort:
        if (stepThread_ == thread) {
            step_ = Step::None;
        }
        break;
    }
    if (step_ != Step::None && (action != ScriptDebugAction::Continue && action != ScriptDebugAction::Abort)) {
        stepThread_ = thread;
        stepPath_ = std::string(where.virtualPath);
        stepLine_ = where.line;
        stepNode_ = std::string(where.nodeId);
        stepDepth_ = where.depth;
    }
    anchored_ = action != ScriptDebugAction::Abort;
    anchorThread_ = thread;
    anchorPath_ = std::string(where.virtualPath);
    anchorLine_ = where.line;
    anchorNode_ = std::string(where.nodeId);
    anchorDepth_ = where.depth;
    rearm();
}

void DebugAdapter::finished(ScriptThreadId thread) noexcept {
    if (!armed()) {
        return;
    }
    std::scoped_lock lock(mutex_);
    if (stepThread_ == thread) {
        step_ = Step::None;
    }
    if (anchorThread_ == thread) {
        anchored_ = false;
    }
    rearm();
}

void DebugAdapter::forget(ScriptThreadId thread) {
    std::scoped_lock lock(mutex_);
    stopped_.erase(thread);
    std::erase_if(frames_, [thread](const auto& f) { return f.second.first == thread; });
    std::erase_if(references_, [thread](const auto& r) { return r.second.thread == thread; });
}

// --- Debugger side ------------------------------------------------------------------------------------------------

Status DebugAdapter::resume(ScriptThreadId thread, ScriptDebugAction action) { return gate_.resume(thread, action); }

Status DebugAdapter::pause(ScriptThreadId thread) {
    {
        std::scoped_lock lock(mutex_);
        pausePending_.store(true, std::memory_order_relaxed);
        rearm();
    }
    gate_.requestPause(thread);
    return Status::success();
}

std::vector<cysigyr::ScriptDebugThread> DebugAdapter::threads() const {
    std::vector<cysigyr::ScriptDebugThread> out;
    std::scoped_lock lock(mutex_);
    for (const ScriptThreadId t : seen_) {
        cysigyr::ScriptDebugThread d{};
        d.id = t;
        d.name = runtimeName_ + " thread " + std::to_string(t);
        d.stopped = stopped_.contains(t);
        out.push_back(std::move(d));
    }
    if (out.empty()) {
        // No script thread has stopped yet: one entry stands for all of them (a pause stops the first to run).
        cysigyr::ScriptDebugThread d{};
        d.id = cysigyr::kAllScriptThreads;
        d.name = runtimeName_;
        out.push_back(std::move(d));
    }
    return out;
}

Result<std::vector<ScriptStackFrame>> DebugAdapter::stackTrace(ScriptThreadId thread, u32 startFrame,
                                                               u32 maxFrames) const {
    std::scoped_lock lock(mutex_);
    const auto it = stopped_.find(thread);
    if (it == stopped_.end()) {
        return Status(ErrorCode::NotFound, "The thread is not stopped");
    }
    const std::vector<ScriptStackFrame>& all = it->second;
    std::vector<ScriptStackFrame> out;
    for (usize i = startFrame; i < all.size() && (maxFrames == 0 || out.size() < maxFrames); ++i) {
        out.push_back(all[i]);
    }
    return out;
}

Result<std::pair<ScriptThreadId, u32>> DebugAdapter::frame(u64 frameId) const {
    std::scoped_lock lock(mutex_);
    const auto it = frames_.find(frameId);
    if (it == frames_.end()) {
        return Status(ErrorCode::NotFound, "Unknown frame (the thread resumed)");
    }
    return it->second;
}

Status DebugAdapter::runOnStopped(ScriptThreadId thread, cysokl::FunctionRef<void()> task) {
    return gate_.runOnStoppedThread(thread, task);
}

u64 DebugAdapter::addReference(DebugReference ref) {
    std::scoped_lock lock(mutex_);
    const u64 id = nextReference_++;
    references_.emplace(id, std::move(ref));
    return id;
}

std::optional<DebugReference> DebugAdapter::reference(u64 id) const {
    std::scoped_lock lock(mutex_);
    const auto it = references_.find(id);
    if (it == references_.end()) {
        return std::nullopt;
    }
    return it->second;
}

void DebugAdapter::close() noexcept { gate_.close(); }

} // namespace cybryd
