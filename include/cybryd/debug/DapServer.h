// CyBryd - debug/DapServer.h
// A Debug Adapter Protocol server over the runtimes of a BrydHost (CyBryd::Debug): VS Code, or any DAP client,
// sets breakpoints, steps, pauses and reads variables of Luau, AngelScript and nodal scripts.
//
// The server is the host's debug hook for the length of a session (asynchronous model of CySigyr: a script thread
// that stops stays parked until the client resumes it, while the application and the other threads go on). Requests
// are answered on the thread that calls serve(); events (stopped, continued, output) are sent from the script
// threads.
//
//     auto listener = cybryd::debug::DapListener::listen(4711).value();
//     cybryd::debug::DapServer server(host);
//     std::thread([&] { auto stream = listener->accept(); if (stream.ok()) (void)server.serve(*stream.value()); }).detach();
//     ... the application runs its scripts as usual ...
//
// Requests: initialize, launch, attach, setBreakpoints, setExceptionBreakpoints ("uncaught", "all"),
// configurationDone, threads, stackTrace, scopes, variables, evaluate (names and fields: no code runs), continue,
// next, stepIn, stepOut, pause, disconnect, and cybryd/setNodeBreakpoints { source: { path }, nodes: ["node id"] }
// for graphs. Events: initialized, stopped, continued, output (the runtimes' diagnostics), terminated.
//
// Paths: a runtime knows a script by its virtual path ("scripts/player.luau"), the editor by a file path. With a
// source root ("sourceRoot" in the launch / attach arguments, or DapServerOptions), a file under that folder maps to
// the virtual path relative to it, and back; otherwise paths pass as they are ('\' turned into '/').
//
// Thread 1 ("scripts") stands for every script thread: pausing it pauses the next script line or node to run. A
// thread that stops gets its own id.
//
// Runtimes without AsyncDebugging (blocking model) are not debugged by this server: their breakpoints continue.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/BrydHost.h"
#include "cybryd/core/Config.h"
#include "cybryd/debug/DapTransport.h"

#include "cysigyr/script/ScriptDebug.h"

#include <atomic>
#include <functional>
#include <map>
#include <optional>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

CYBRYD_DLL_CLASSES_BEGIN
namespace cybryd::debug {

/// What the client asked for in launch or attach (the members CyBryd reads; the application gets the rest raw).
struct DapSession {
    std::string request;     ///< "launch" or "attach".
    std::string program;     ///< "program": the script to run (launch), as a file path.
    std::string entry;       ///< "entry": the export to call, if any.
    std::string sourceRoot;  ///< "sourceRoot": the folder virtual paths are relative to.
    bool stopOnEntry = false;
    bool noDebug = false;
    std::string argumentsJson; ///< The request's whole "arguments" object.
};

struct DapServerOptions {
    std::string sourceRoot;      ///< Used when the client gives none.
    std::string adapterId = "cybryd";
    /// Gets the diagnostics and limit reports too (the hook the host had before; restored after a session).
    cysigyr::IScriptDebugHook* forward = nullptr;
    /// Called on the serving thread once the client finished configuring (configurationDone): the application
    /// starts what the client launched. Must not block (start a thread); call terminated() when it ends.
    std::function<Status(const DapSession&)> onConfigured;
};

class CYBRYD_DEBUG_API DapServer final : public cysigyr::IScriptDebugHook {
public:
    explicit DapServer(BrydHost& host, DapServerOptions options = {});
    ~DapServer() override;
    DapServer(const DapServer&) = delete;
    DapServer& operator=(const DapServer&) = delete;

    /// Serves one client until it disconnects or the stream ends (one session at a time). On return every
    /// breakpoint the client set is cleared, stopped threads continue and the previous hook is back.
    [[nodiscard]] Status serve(IDapStream& stream);
    /// Ends the session being served (closes its stream). Any thread.
    void stop() noexcept;

    /// Tells the client the program ended (terminated event; `exitCode` >= 0 also sends exited).
    void terminated(int exitCode = -1);
    /// Binds the client's breakpoints again (call it after loading scripts: a breakpoint set before its script
    /// loaded becomes verified) and tells the client (breakpoint events).
    void refreshBreakpoints();
    /// Prints to the client's debug console ("console", "stdout", "stderr").
    void output(std::string_view text, std::string_view category = "console");

    /// The virtual path a runtime knows the editor's file `path` by (the session's source root applied).
    [[nodiscard]] std::string toVirtual(std::string_view path) const;
    /// The editor's file path of a script's virtual path.
    [[nodiscard]] std::string toLocal(std::string_view virtualPath) const;

    // --- IScriptDebugHook --------------------------------------------------------------------------------------
    cysigyr::ScriptDebugAction onBreakpoint(std::string_view runtimeName, const cysigyr::ScriptStackFrame& topFrame,
                                            cysokl::Span<const cysigyr::ScriptStackFrame> callstack) noexcept override;
    void onDiagnostic(const cysigyr::ScriptDiagnostic& diagnostic) noexcept override;
    void onLimitExceeded(std::string_view runtimeName, std::string_view reason) noexcept override;
    [[nodiscard]] bool supportsAsyncStops() const noexcept override { return true; }
    void onStopped(const cysigyr::ScriptStopEvent& event) noexcept override;
    void onContinued(std::string_view runtimeName, cysigyr::ScriptThreadId thread) noexcept override;

private:
    struct Request;
    struct ThreadKey {
        std::string runtime;
        cysigyr::ScriptThreadId thread = 0;
        auto operator<=>(const ThreadKey&) const = default;
    };
    struct RuntimeRef {
        std::string runtime;
        u64 id = 0;
    };

    void handle(const Request& request);
    void respond(const Request& request, std::string body = "{}");
    void fail(const Request& request, std::string_view message);
    void event(std::string_view name, std::string body = "{}");
    void send(std::string json);

    [[nodiscard]] i64 threadId(const ThreadKey& key); ///< under mutex_
    [[nodiscard]] const ThreadKey* threadOf(i64 id) const; ///< under mutex_
    void resetReferences(); ///< under mutex_
    /// Sends the breakpoints of `virtualPath` to its runtime; the statuses of the node or line ones (JSON objects).
    [[nodiscard]] std::vector<std::string> applyBreakpoints(const std::string& virtualPath, bool nodes);
    void endSession() noexcept;

    BrydHost& host_;
    DapServerOptions options_;

    std::mutex writeMutex_;
    IDapStream* stream_ = nullptr;
    i64 seq_ = 1;
    std::atomic<bool> serving_{false};

    mutable std::mutex mutex_;
    DapSession session_;
    bool configured_ = false;
    bool ending_ = false;
    bool entryPending_ = false; ///< stopOnEntry: the next pause stop is reported as "entry"
    std::map<ThreadKey, i64> threadIds_;
    std::unordered_map<i64, ThreadKey> threads_;
    std::set<ThreadKey> stopped_;
    std::set<ThreadKey> resuming_; ///< resumed by a request: no continued event
    i64 nextThread_ = 2;
    std::unordered_map<i64, RuntimeRef> frames_;
    std::unordered_map<i64, RuntimeRef> references_;
    i64 nextFrame_ = 1;
    i64 nextReference_ = 1;
    // Breakpoints by virtual path: lines (setBreakpoints) and nodes (cybryd/setNodeBreakpoints), applied together.
    std::map<std::string, std::vector<cysigyr::ScriptBreakpoint>> lineBreakpoints_;
    std::map<std::string, std::vector<cysigyr::ScriptBreakpoint>> nodeBreakpoints_;
    u32 nextBreakpoint_ = 1;
};

} // namespace cybryd::debug
CYBRYD_DLL_CLASSES_END
