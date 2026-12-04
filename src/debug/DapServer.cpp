// CyBryd - debug/DapServer.cpp
// The Debug Adapter Protocol server: requests answered on the serving thread, events from the script threads, ids
// of the runtimes (threads, frames, variable references) mapped to the small integers DAP uses.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/debug/DapServer.h"

#include "../core/Json.h"

#include "cysigyr/script/ScriptHost.h"
#include "cysigyr/script/ScriptRuntime.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace cybryd::debug {

namespace {

// --- JSON out ---------------------------------------------------------------------------------------------------------

std::string quote(std::string_view text) {
    std::string out;
    out.reserve(text.size() + 2);
    out.push_back('"');
    for (const char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char escaped[8];
                std::snprintf(escaped, sizeof escaped, "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(c)));
                out += escaped;
            } else {
                out.push_back(c);
            }
            break;
        }
    }
    out.push_back('"');
    return out;
}

/// Builds a JSON object member by member.
class Obj {
public:
    Obj& raw(std::string_view key, std::string_view json) {
        if (s_.size() > 1) {
            s_.push_back(',');
        }
        s_ += quote(key);
        s_.push_back(':');
        s_ += json;
        return *this;
    }
    Obj& str(std::string_view key, std::string_view value) { return raw(key, quote(value)); }
    Obj& num(std::string_view key, i64 value) { return raw(key, std::to_string(value)); }
    Obj& flag(std::string_view key, bool value) { return raw(key, value ? "true" : "false"); }
    [[nodiscard]] std::string done() const { return s_ + "}"; }

private:
    std::string s_ = "{";
};

std::string array(const std::vector<std::string>& items) {
    std::string out = "[";
    for (usize i = 0; i < items.size(); ++i) {
        if (i != 0) {
            out.push_back(',');
        }
        out += items[i];
    }
    out.push_back(']');
    return out;
}

std::string serialize(const json::Value& v) {
    switch (v.kind) {
    case json::Value::Kind::Null: return "null";
    case json::Value::Kind::Bool: return v.boolean ? "true" : "false";
    case json::Value::Kind::Number: {
        char text[40];
        std::snprintf(text, sizeof text, "%.17g", v.number);
        return text;
    }
    case json::Value::Kind::String: return quote(v.string);
    case json::Value::Kind::Array: {
        std::vector<std::string> items;
        for (const json::Value& item : v.array) {
            items.push_back(serialize(item));
        }
        return array(items);
    }
    case json::Value::Kind::Object: {
        Obj o;
        for (const auto& [key, member] : v.object) {
            o.raw(key, serialize(member));
        }
        return o.done();
    }
    }
    return "null";
}

// --- JSON in ----------------------------------------------------------------------------------------------------------

std::string text(const json::Value& v, std::string_view key) {
    const json::Value* m = v.find(key);
    return m != nullptr && m->isString() ? m->string : std::string();
}

std::optional<i64> integer(const json::Value& v, std::string_view key) {
    const json::Value* m = v.find(key);
    if (m == nullptr || m->kind != json::Value::Kind::Number || !std::isfinite(m->number)) {
        return std::nullopt;
    }
    return static_cast<i64>(m->number);
}

bool boolean(const json::Value& v, std::string_view key) {
    const json::Value* m = v.find(key);
    return m != nullptr && m->kind == json::Value::Kind::Bool && m->boolean;
}

std::string_view reasonName(cysigyr::ScriptStopReason reason) {
    switch (reason) {
    case cysigyr::ScriptStopReason::Breakpoint: return "breakpoint";
    case cysigyr::ScriptStopReason::Step: return "step";
    case cysigyr::ScriptStopReason::Pause: return "pause";
    case cysigyr::ScriptStopReason::Exception: return "exception";
    case cysigyr::ScriptStopReason::Entry: return "entry";
    }
    return "pause";
}

std::string normalized(std::string_view path) {
    std::string out(path);
    std::replace(out.begin(), out.end(), '\\', '/');
    return out;
}

bool absolute(std::string_view path) {
    return path.starts_with('/') || (path.size() > 1 && path[1] == ':');
}

bool startsWithPath(std::string_view path, std::string_view prefix) {
    if (path.size() < prefix.size()) {
        return false;
    }
#if defined(_WIN32)
    return std::equal(prefix.begin(), prefix.end(), path.begin(), [](char a, char b) {
        return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
    });
#else
    return path.starts_with(prefix);
#endif
}

} // namespace

struct DapServer::Request {
    i64 seq = 0;
    std::string command;
    json::Value arguments;
};

DapServer::DapServer(BrydHost& host, DapServerOptions options) : host_(host), options_(std::move(options)) {}

DapServer::~DapServer() { stop(); }

// --- Session ----------------------------------------------------------------------------------------------------------

Status DapServer::serve(IDapStream& stream) {
    if (serving_.exchange(true, std::memory_order_acq_rel)) {
        return Status(ErrorCode::InvalidState, "This DAP server already serves a client");
    }
    {
        std::scoped_lock lock(mutex_);
        session_ = DapSession{};
        session_.sourceRoot = options_.sourceRoot;
        configured_ = false;
        entryPending_ = false;
        ending_ = false;
        threadIds_.clear();
        threads_.clear();
        stopped_.clear();
        resuming_.clear();
        resetReferences();
        lineBreakpoints_.clear();
        nodeBreakpoints_.clear();
    }
    {
        std::scoped_lock write(writeMutex_);
        stream_ = &stream;
        seq_ = 1;
    }
    host_.scriptHost().setDebugHook(this);

    DapReader reader(stream);
    Status result = Status::success();
    for (;;) {
        auto message = reader.next();
        if (message.failed()) {
            result = message.status();
            break;
        }
        if (!message.value()) {
            break; // the client went away
        }
        auto doc = json::parse(*message.value(), nullptr, json::Limits{DapReader::kMaxMessageBytes, 64});
        if (doc.failed() || !doc.value().isObject() || text(doc.value(), "type") != "request") {
            continue;
        }
        Request request;
        request.seq = integer(doc.value(), "seq").value_or(0);
        request.command = text(doc.value(), "command");
        if (const json::Value* args = doc.value().find("arguments"); args != nullptr && args->isObject()) {
            request.arguments = *args;
        } else {
            request.arguments.kind = json::Value::Kind::Object;
        }
        handle(request);
        if (request.command == "disconnect") {
            break;
        }
    }
    endSession();
    serving_.store(false, std::memory_order_release);
    return result;
}

void DapServer::stop() noexcept {
    std::scoped_lock write(writeMutex_);
    if (stream_ != nullptr) {
        stream_->close();
    }
}

void DapServer::endSession() noexcept {
    std::vector<ThreadKey> parked;
    std::vector<std::string> paths;
    {
        std::scoped_lock lock(mutex_);
        ending_ = true;
        parked.assign(stopped_.begin(), stopped_.end());
        for (const auto& [path, list] : lineBreakpoints_) {
            paths.push_back(path);
        }
        for (const auto& [path, list] : nodeBreakpoints_) {
            if (std::find(paths.begin(), paths.end(), path) == paths.end()) {
                paths.push_back(path);
            }
        }
        lineBreakpoints_.clear();
        nodeBreakpoints_.clear();
    }
    cysigyr::ScriptHost& scripts = host_.scriptHost();
    for (const std::string& path : paths) {
        (void)scripts.setSourceBreakpoints(path, {});
    }
    scripts.setExceptionBreakMode(cysigyr::ScriptExceptionBreakMode::Never);
    scripts.setDebugHook(options_.forward);
    for (const ThreadKey& key : parked) {
        if (cysigyr::IScriptRuntime* runtime = scripts.findRuntime(key.runtime)) {
            (void)runtime->debugResume(key.thread, cysigyr::ScriptDebugAction::Continue);
        }
    }
    std::scoped_lock write(writeMutex_);
    stream_ = nullptr;
}

void DapServer::terminated(int exitCode) {
    if (exitCode >= 0) {
        event("exited", Obj().num("exitCode", exitCode).done());
    }
    event("terminated");
}

void DapServer::output(std::string_view message, std::string_view category) {
    event("output", Obj().str("category", category).str("output", message).done());
}

// --- Messages ---------------------------------------------------------------------------------------------------------

void DapServer::send(std::string fields) {
    std::scoped_lock write(writeMutex_);
    if (stream_ == nullptr) {
        return;
    }
    std::string message = "{\"seq\":" + std::to_string(seq_++) + "," + fields + "}";
    if (writeDapMessage(*stream_, message).failed()) {
        stream_->close(); // the client is gone: serve() returns
    }
}

void DapServer::respond(const Request& request, std::string body) {
    send("\"type\":\"response\",\"request_seq\":" + std::to_string(request.seq) +
         ",\"success\":true,\"command\":" + quote(request.command) + ",\"body\":" + body);
}

void DapServer::fail(const Request& request, std::string_view message) {
    send("\"type\":\"response\",\"request_seq\":" + std::to_string(request.seq) +
         ",\"success\":false,\"command\":" + quote(request.command) + ",\"message\":" + quote(message) +
         ",\"body\":{\"error\":{\"id\":1,\"format\":" + quote(message) + "}}");
}

void DapServer::event(std::string_view name, std::string body) {
    send("\"type\":\"event\",\"event\":" + quote(name) + ",\"body\":" + body);
}

// --- Ids and paths ----------------------------------------------------------------------------------------------------

i64 DapServer::threadId(const ThreadKey& key) {
    if (const auto it = threadIds_.find(key); it != threadIds_.end()) {
        return it->second;
    }
    const i64 id = nextThread_++;
    threadIds_.emplace(key, id);
    threads_.emplace(id, key);
    return id;
}

const DapServer::ThreadKey* DapServer::threadOf(i64 id) const {
    const auto it = threads_.find(id);
    return it != threads_.end() ? &it->second : nullptr;
}

void DapServer::resetReferences() {
    frames_.clear();
    references_.clear();
}

std::string DapServer::toVirtual(std::string_view path) const {
    std::string root;
    {
        std::scoped_lock lock(mutex_);
        root = normalized(session_.sourceRoot);
    }
    const std::string p = normalized(path);
    if (root.empty()) {
        return p;
    }
    if (!root.ends_with('/')) {
        root.push_back('/');
    }
    return startsWithPath(p, root) ? p.substr(root.size()) : p;
}

std::string DapServer::toLocal(std::string_view virtualPath) const {
    std::string root;
    {
        std::scoped_lock lock(mutex_);
        root = normalized(session_.sourceRoot);
    }
    if (root.empty() || absolute(virtualPath)) {
        return std::string(virtualPath);
    }
    if (!root.ends_with('/')) {
        root.push_back('/');
    }
    return root + std::string(virtualPath);
}

std::vector<std::string> DapServer::applyBreakpoints(const std::string& virtualPath, bool nodes) {
    std::vector<cysigyr::ScriptBreakpoint> all;
    std::vector<u32> reported;
    {
        std::scoped_lock lock(mutex_);
        for (const auto* map : {&lineBreakpoints_, &nodeBreakpoints_}) {
            if (const auto it = map->find(virtualPath); it != map->end()) {
                for (const cysigyr::ScriptBreakpoint& bp : it->second) {
                    all.push_back(bp);
                    if ((map == &nodeBreakpoints_) == nodes) {
                        reported.push_back(bp.id);
                    }
                }
            }
        }
    }
    auto statuses = host_.scriptHost().setSourceBreakpoints(
        virtualPath, cysokl::Span<const cysigyr::ScriptBreakpoint>(all.data(), all.size()));
    std::vector<std::string> out;
    for (const cysigyr::ScriptBreakpoint& bp : all) {
        if (std::find(reported.begin(), reported.end(), bp.id) == reported.end()) {
            continue;
        }
        Obj o;
        o.num("id", bp.id);
        if (statuses.failed()) {
            o.flag("verified", false).str("message", statuses.status().message());
            if (bp.line != 0) {
                o.num("line", bp.line);
            }
        } else {
            const auto& list = statuses.value();
            const auto s = std::find_if(list.begin(), list.end(), [&](const auto& x) { return x.id == bp.id; });
            if (s == list.end()) {
                o.flag("verified", false).str("message", "The runtime did not report this breakpoint");
            } else {
                o.flag("verified", s->verified);
                if (s->line != 0) {
                    o.num("line", s->line);
                }
                if (s->column != 0) {
                    o.num("column", s->column);
                }
                if (!s->message.empty()) {
                    o.str("message", s->message);
                }
            }
        }
        out.push_back(o.done());
    }
    return out;
}

void DapServer::refreshBreakpoints() {
    std::vector<std::string> paths;
    {
        std::scoped_lock lock(mutex_);
        for (const auto* map : {&lineBreakpoints_, &nodeBreakpoints_}) {
            for (const auto& [path, list] : *map) {
                if (!list.empty() && std::find(paths.begin(), paths.end(), path) == paths.end()) {
                    paths.push_back(path);
                }
            }
        }
    }
    for (const std::string& path : paths) {
        for (const bool nodes : {false, true}) {
            for (const std::string& bp : applyBreakpoints(path, nodes)) {
                event("breakpoint", Obj().str("reason", "changed").raw("breakpoint", bp).done());
            }
        }
    }
}

// --- Requests ---------------------------------------------------------------------------------------------------------

void DapServer::handle(const Request& request) {
    cysigyr::ScriptHost& scripts = host_.scriptHost();
    const json::Value& args = request.arguments;
    const std::string& command = request.command;

    const auto runtimeOf = [&](const RuntimeRef& ref) { return scripts.findRuntime(ref.runtime); };
    const auto resume = [&](cysigyr::ScriptDebugAction action) {
        const i64 id = integer(args, "threadId").value_or(1);
        std::vector<ThreadKey> keys;
        {
            std::scoped_lock lock(mutex_);
            if (id == 1) {
                keys.assign(stopped_.begin(), stopped_.end());
            } else if (const ThreadKey* key = threadOf(id); key != nullptr && stopped_.contains(*key)) {
                keys.push_back(*key);
            }
            for (const ThreadKey& key : keys) {
                resuming_.insert(key);
            }
            resetReferences();
        }
        if (keys.empty()) {
            fail(request, "That thread is not stopped");
            return;
        }
        Status status = Status::success();
        for (const ThreadKey& key : keys) {
            cysigyr::IScriptRuntime* runtime = scripts.findRuntime(key.runtime);
            const Status s = runtime != nullptr ? runtime->debugResume(key.thread, action)
                                                : Status(ErrorCode::NotFound, "The runtime is gone");
            if (s.failed()) {
                std::scoped_lock lock(mutex_);
                resuming_.erase(key);
                status = s;
            }
        }
        if (status.failed()) {
            fail(request, status.message());
        } else if (command == "continue") {
            respond(request, Obj().flag("allThreadsContinued", id == 1).done());
        } else {
            respond(request);
        }
    };

    if (command == "initialize") {
        std::vector<std::string> filters = {
            Obj().str("filter", "uncaught").str("label", "Uncaught script errors").flag("default", false).done(),
            Obj().str("filter", "all").str("label", "All script errors").flag("default", false).done()};
        respond(request, Obj()
                             .flag("supportsConfigurationDoneRequest", true)
                             .flag("supportsEvaluateForHovers", true)
                             .flag("supportsSetVariable", false)
                             .flag("supportsConditionalBreakpoints", false)
                             .flag("supportsTerminateRequest", false)
                             .raw("exceptionBreakpointFilters", array(filters))
                             .done());
        event("initialized");
    } else if (command == "launch" || command == "attach") {
        std::scoped_lock lock(mutex_);
        session_.request = command;
        session_.program = text(args, "program");
        session_.entry = text(args, "entry");
        if (std::string root = text(args, "sourceRoot"); !root.empty()) {
            session_.sourceRoot = std::move(root);
        }
        session_.stopOnEntry = boolean(args, "stopOnEntry");
        session_.noDebug = boolean(args, "noDebug");
        session_.argumentsJson = serialize(args);
        respond(request);
    } else if (command == "setBreakpoints") {
        const json::Value* source = args.find("source");
        const std::string path = source != nullptr ? text(*source, "path") : std::string();
        if (path.empty()) {
            fail(request, "setBreakpoints needs source.path");
            return;
        }
        const std::string virtualPath = toVirtual(path);
        std::vector<cysigyr::ScriptBreakpoint> list;
        {
            std::scoped_lock lock(mutex_);
            if (const json::Value* bps = args.find("breakpoints"); bps != nullptr && bps->isArray()) {
                for (const json::Value& b : bps->array) {
                    cysigyr::ScriptBreakpoint bp{};
                    bp.virtualPath = virtualPath;
                    bp.line = static_cast<u32>(std::max<i64>(0, integer(b, "line").value_or(0)));
                    bp.column = static_cast<u32>(std::max<i64>(0, integer(b, "column").value_or(0)));
                    bp.condition = text(b, "condition");
                    bp.hitCondition = text(b, "hitCondition");
                    bp.logMessage = text(b, "logMessage");
                    bp.id = nextBreakpoint_++;
                    list.push_back(std::move(bp));
                }
            } else if (const json::Value* lines = args.find("lines"); lines != nullptr && lines->isArray()) {
                for (const json::Value& l : lines->array) {
                    cysigyr::ScriptBreakpoint bp{};
                    bp.virtualPath = virtualPath;
                    bp.line = static_cast<u32>(std::max(0.0, l.number));
                    bp.id = nextBreakpoint_++;
                    list.push_back(std::move(bp));
                }
            }
            lineBreakpoints_[virtualPath] = std::move(list);
        }
        respond(request, Obj().raw("breakpoints", array(applyBreakpoints(virtualPath, false))).done());
    } else if (command == "cybryd/setNodeBreakpoints") {
        const json::Value* source = args.find("source");
        const std::string path = source != nullptr ? text(*source, "path") : std::string();
        if (path.empty()) {
            fail(request, "cybryd/setNodeBreakpoints needs source.path");
            return;
        }
        const std::string virtualPath = toVirtual(path);
        {
            std::scoped_lock lock(mutex_);
            std::vector<cysigyr::ScriptBreakpoint> list;
            if (const json::Value* nodes = args.find("nodes"); nodes != nullptr && nodes->isArray()) {
                for (const json::Value& n : nodes->array) {
                    cysigyr::ScriptBreakpoint bp{};
                    bp.virtualPath = virtualPath;
                    bp.nodeId = n.isString() ? n.string : text(n, "nodeId");
                    bp.id = nextBreakpoint_++;
                    list.push_back(std::move(bp));
                }
            }
            nodeBreakpoints_[virtualPath] = std::move(list);
        }
        respond(request, Obj().raw("breakpoints", array(applyBreakpoints(virtualPath, true))).done());
    } else if (command == "setExceptionBreakpoints") {
        cysigyr::ScriptExceptionBreakMode mode = cysigyr::ScriptExceptionBreakMode::Never;
        if (const json::Value* filters = args.find("filters"); filters != nullptr && filters->isArray()) {
            for (const json::Value& f : filters->array) {
                if (f.isString() && f.string == "all") {
                    mode = cysigyr::ScriptExceptionBreakMode::All;
                } else if (f.isString() && f.string == "uncaught" && mode == cysigyr::ScriptExceptionBreakMode::Never) {
                    mode = cysigyr::ScriptExceptionBreakMode::Uncaught;
                }
            }
        }
        scripts.setExceptionBreakMode(mode);
        respond(request);
    } else if (command == "configurationDone") {
        DapSession session;
        {
            std::scoped_lock lock(mutex_);
            configured_ = true;
            session = session_;
            entryPending_ = session.stopOnEntry && !session.noDebug;
        }
        respond(request);
        if (session.stopOnEntry && !session.noDebug) {
            for (const std::string& name : scripts.runtimeNames()) {
                if (cysigyr::IScriptRuntime* runtime = scripts.findRuntime(name)) {
                    (void)runtime->debugPause(cysigyr::kAllScriptThreads);
                }
            }
        }
        if (options_.onConfigured) {
            if (const Status s = options_.onConfigured(session); s.failed()) {
                output("cybryd: " + std::string(s.message()) + "\n", "stderr");
                terminated();
            }
        }
    } else if (command == "threads") {
        std::vector<std::string> list = {Obj().num("id", 1).str("name", "scripts").done()};
        {
            std::scoped_lock lock(mutex_);
            for (const auto& [key, id] : threadIds_) {
                list.push_back(Obj().num("id", id).str("name", key.runtime + " thread " + std::to_string(id)).done());
            }
        }
        respond(request, Obj().raw("threads", array(list)).done());
    } else if (command == "stackTrace") {
        const i64 id = integer(args, "threadId").value_or(0);
        const u32 start = static_cast<u32>(std::max<i64>(0, integer(args, "startFrame").value_or(0)));
        const u32 levels = static_cast<u32>(std::max<i64>(0, integer(args, "levels").value_or(0)));
        ThreadKey key;
        {
            std::scoped_lock lock(mutex_);
            const ThreadKey* k = threadOf(id);
            if (k == nullptr) {
                respond(request, Obj().raw("stackFrames", "[]").num("totalFrames", 0).done());
                return;
            }
            key = *k;
        }
        cysigyr::IScriptRuntime* runtime = scripts.findRuntime(key.runtime);
        if (runtime == nullptr) {
            fail(request, "The runtime is gone");
            return;
        }
        auto frames = runtime->stackTrace(key.thread, start, levels);
        if (frames.failed()) {
            fail(request, frames.status().message());
            return;
        }
        auto total = runtime->stackTrace(key.thread, 0, 0);
        std::vector<std::string> list;
        for (const cysigyr::ScriptStackFrame& f : frames.value()) {
            i64 frameId = 0;
            {
                std::scoped_lock lock(mutex_);
                frameId = nextFrame_++;
                frames_.emplace(frameId, RuntimeRef{key.runtime, f.frameId});
            }
            std::string name = f.functionName.empty() ? std::string("?") : f.functionName;
            if (!f.nodeId.empty()) {
                name += " [" + f.nodeId + "]";
            }
            const std::string local = toLocal(f.virtualPath);
            const usize slash = local.find_last_of('/');
            Obj source;
            source.str("name", slash == std::string::npos ? local : local.substr(slash + 1)).str("path", local);
            list.push_back(Obj()
                               .num("id", frameId)
                               .str("name", name)
                               .raw("source", source.done())
                               .num("line", f.line)
                               .num("column", std::max<u32>(1, f.column))
                               .done());
        }
        respond(request, Obj()
                             .raw("stackFrames", array(list))
                             .num("totalFrames", total.ok() ? static_cast<i64>(total.value().size())
                                                            : static_cast<i64>(list.size()))
                             .done());
    } else if (command == "scopes") {
        RuntimeRef frame;
        {
            std::scoped_lock lock(mutex_);
            const auto it = frames_.find(integer(args, "frameId").value_or(0));
            if (it == frames_.end()) {
                fail(request, "Unknown frame (the thread resumed)");
                return;
            }
            frame = it->second;
        }
        cysigyr::IScriptRuntime* runtime = runtimeOf(frame);
        auto scopes = runtime != nullptr ? runtime->scopes(frame.id)
                                         : Result<std::vector<cysigyr::ScriptDebugScope>>(
                                               Status(ErrorCode::NotFound, "The runtime is gone"));
        if (scopes.failed()) {
            fail(request, scopes.status().message());
            return;
        }
        std::vector<std::string> list;
        for (const cysigyr::ScriptDebugScope& s : scopes.value()) {
            i64 ref = 0;
            if (s.variablesReference != 0) {
                std::scoped_lock lock(mutex_);
                ref = nextReference_++;
                references_.emplace(ref, RuntimeRef{frame.runtime, s.variablesReference});
            }
            list.push_back(Obj().str("name", s.name).num("variablesReference", ref).flag("expensive", s.expensive).done());
        }
        respond(request, Obj().raw("scopes", array(list)).done());
    } else if (command == "variables") {
        RuntimeRef ref;
        {
            std::scoped_lock lock(mutex_);
            const auto it = references_.find(integer(args, "variablesReference").value_or(0));
            if (it == references_.end()) {
                fail(request, "Unknown variables reference (the thread resumed)");
                return;
            }
            ref = it->second;
        }
        cysigyr::IScriptRuntime* runtime = runtimeOf(ref);
        const u32 start = static_cast<u32>(std::max<i64>(0, integer(args, "start").value_or(0)));
        const u32 count = static_cast<u32>(std::max<i64>(0, integer(args, "count").value_or(0)));
        auto variables = runtime != nullptr ? runtime->variables(ref.id, start, count)
                                            : Result<std::vector<cysigyr::ScriptDebugVariable>>(
                                                  Status(ErrorCode::NotFound, "The runtime is gone"));
        if (variables.failed()) {
            fail(request, variables.status().message());
            return;
        }
        std::vector<std::string> list;
        for (const cysigyr::ScriptDebugVariable& v : variables.value()) {
            i64 child = 0;
            if (v.variablesReference != 0) {
                std::scoped_lock lock(mutex_);
                child = nextReference_++;
                references_.emplace(child, RuntimeRef{ref.runtime, v.variablesReference});
            }
            list.push_back(Obj()
                               .str("name", v.name)
                               .str("value", v.value)
                               .str("type", v.typeName)
                               .num("variablesReference", child)
                               .done());
        }
        respond(request, Obj().raw("variables", array(list)).done());
    } else if (command == "evaluate") {
        RuntimeRef frame;
        {
            std::scoped_lock lock(mutex_);
            const auto it = frames_.find(integer(args, "frameId").value_or(0));
            if (it == frames_.end()) {
                fail(request, "Evaluation needs a frame of a stopped thread");
                return;
            }
            frame = it->second;
        }
        cysigyr::IScriptRuntime* runtime = runtimeOf(frame);
        auto result = runtime != nullptr ? runtime->evaluate(frame.id, text(args, "expression"))
                                         : Result<cysigyr::ScriptDebugVariable>(
                                               Status(ErrorCode::NotFound, "The runtime is gone"));
        if (result.failed()) {
            fail(request, result.status().message());
            return;
        }
        i64 child = 0;
        if (result.value().variablesReference != 0) {
            std::scoped_lock lock(mutex_);
            child = nextReference_++;
            references_.emplace(child, RuntimeRef{frame.runtime, result.value().variablesReference});
        }
        respond(request, Obj()
                             .str("result", result.value().value)
                             .str("type", result.value().typeName)
                             .num("variablesReference", child)
                             .done());
    } else if (command == "continue") {
        resume(cysigyr::ScriptDebugAction::Continue);
    } else if (command == "next") {
        resume(cysigyr::ScriptDebugAction::StepOver);
    } else if (command == "stepIn") {
        resume(cysigyr::ScriptDebugAction::StepInto);
    } else if (command == "stepOut") {
        resume(cysigyr::ScriptDebugAction::StepOut);
    } else if (command == "pause") {
        const i64 id = integer(args, "threadId").value_or(1);
        std::optional<ThreadKey> key;
        {
            std::scoped_lock lock(mutex_);
            if (const ThreadKey* k = threadOf(id)) {
                key = *k;
            }
        }
        if (key) {
            cysigyr::IScriptRuntime* runtime = scripts.findRuntime(key->runtime);
            const Status s = runtime != nullptr ? runtime->debugPause(key->thread)
                                                : Status(ErrorCode::NotFound, "The runtime is gone");
            if (s.failed()) {
                fail(request, s.message());
                return;
            }
        } else {
            for (const std::string& name : scripts.runtimeNames()) {
                if (cysigyr::IScriptRuntime* runtime = scripts.findRuntime(name)) {
                    (void)runtime->debugPause(cysigyr::kAllScriptThreads);
                }
            }
        }
        respond(request);
    } else if (command == "disconnect" || command == "terminate") {
        respond(request);
    } else {
        fail(request, "Unsupported request '" + command + "'");
    }
}

// --- IScriptDebugHook -------------------------------------------------------------------------------------------------

cysigyr::ScriptDebugAction DapServer::onBreakpoint(std::string_view runtimeName, const cysigyr::ScriptStackFrame& topFrame,
                                                   cysokl::Span<const cysigyr::ScriptStackFrame>) noexcept {
    try {
        output(std::string(runtimeName) + ": breakpoint at " + toLocal(topFrame.virtualPath) + ":" +
                   std::to_string(topFrame.line) + " not debugged (this runtime has no asynchronous debugging)\n",
               "console");
    } catch (...) {
    }
    return cysigyr::ScriptDebugAction::Continue;
}

void DapServer::onDiagnostic(const cysigyr::ScriptDiagnostic& d) noexcept {
    if (options_.forward != nullptr) {
        options_.forward->onDiagnostic(d);
    }
    try {
        std::string line = "[" + d.runtimeName + "] ";
        if (!d.virtualPath.empty()) {
            line += d.virtualPath;
            if (d.line != 0) {
                line += ":" + std::to_string(d.line);
            }
            if (!d.nodeId.empty()) {
                line += " (node " + d.nodeId + ")";
            }
            line += ": ";
        }
        line += d.message + "\n";
        Obj body;
        body.str("category", d.severity == cysigyr::ScriptDiagnosticSeverity::Error ? "stderr" : "console")
            .str("output", line);
        if (!d.virtualPath.empty()) {
            body.raw("source", Obj().str("path", toLocal(d.virtualPath)).done());
            if (d.line != 0) {
                body.num("line", d.line);
            }
        }
        event("output", body.done());
    } catch (...) {
    }
}

void DapServer::onLimitExceeded(std::string_view runtimeName, std::string_view reason) noexcept {
    if (options_.forward != nullptr) {
        options_.forward->onLimitExceeded(runtimeName, reason);
    }
    try {
        output("[" + std::string(runtimeName) + "] limit exceeded: " + std::string(reason) + "\n", "stderr");
    } catch (...) {
    }
}

void DapServer::onStopped(const cysigyr::ScriptStopEvent& e) noexcept {
    try {
        const ThreadKey key{std::string(e.runtimeName), e.thread};
        i64 id = 0;
        bool fresh = false;
        bool release = false;
        std::string_view reason = reasonName(e.reason);
        {
            std::scoped_lock lock(mutex_);
            if (ending_ || !serving_.load(std::memory_order_acquire)) {
                release = true;
            } else {
                fresh = !threadIds_.contains(key);
                id = threadId(key);
                stopped_.insert(key);
                if (entryPending_ && e.reason == cysigyr::ScriptStopReason::Pause) {
                    entryPending_ = false;
                    reason = "entry";
                }
            }
        }
        if (release) { // no session any more: a resume from here is not lost (ScriptDebugGate::park)
            if (cysigyr::IScriptRuntime* runtime = host_.scriptHost().findRuntime(e.runtimeName)) {
                (void)runtime->debugResume(e.thread, cysigyr::ScriptDebugAction::Continue);
            }
            return;
        }
        if (fresh) {
            event("thread", Obj().str("reason", "started").num("threadId", id).done());
        }
        Obj body;
        body.str("reason", reason).num("threadId", id).flag("allThreadsStopped", false);
        if (e.breakpointId != 0) {
            body.raw("hitBreakpointIds", "[" + std::to_string(e.breakpointId) + "]");
        }
        if (!e.message.empty()) {
            body.str("text", e.message).str("description", e.message);
        }
        event("stopped", body.done());
    } catch (...) {
        if (cysigyr::IScriptRuntime* runtime = host_.scriptHost().findRuntime(e.runtimeName)) {
            (void)runtime->debugResume(e.thread, cysigyr::ScriptDebugAction::Continue);
        }
    }
}

void DapServer::onContinued(std::string_view runtimeName, cysigyr::ScriptThreadId thread) noexcept {
    try {
        const ThreadKey key{std::string(runtimeName), thread};
        i64 id = 0;
        bool announce = false;
        {
            std::scoped_lock lock(mutex_);
            stopped_.erase(key);
            announce = resuming_.erase(key) == 0 && !ending_ && threadIds_.contains(key);
            if (announce) {
                id = threadIds_[key];
                resetReferences();
            }
        }
        if (announce) {
            event("continued", Obj().num("threadId", id).flag("allThreadsContinued", false).done());
        }
    } catch (...) {
    }
}

} // namespace cybryd::debug
