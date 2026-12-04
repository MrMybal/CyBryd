// CyBryd - debug/DapTransport.h
// The byte streams a Debug Adapter Protocol session runs over (CyBryd::Debug), and the protocol's framing: each
// message is a JSON body after a "Content-Length: N\r\n\r\n" header.
//
//   createMemoryStreams()  two connected in-process streams (tests, an editor hosted in the same process)
//   DapListener            a TCP port on the loopback interface (127.0.0.1 only): VS Code's debugServer / an
//                          extension's DebugAdapterServer connects to it
//   connectTcp()           the client side of a loopback connection (tests, tools)
//   stdioStream()          the process's standard input and output (an adapter launched by the editor)
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/Config.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

CYBRYD_DLL_CLASSES_BEGIN
namespace cybryd::debug {

/// A blocking, bidirectional byte stream. read and write may run on different threads at the same time; writes
/// are serialized by the caller (DapServer does).
class IDapStream {
public:
    virtual ~IDapStream() = default;
    /// Reads up to `size` bytes, at least one; 0 once the stream ended or was closed.
    [[nodiscard]] virtual Result<usize> read(void* data, usize size) = 0;
    /// Writes all `size` bytes.
    [[nodiscard]] virtual Status write(const void* data, usize size) = 0;
    /// Ends the stream: a pending read returns 0, writes fail. Any thread, idempotent.
    virtual void close() noexcept = 0;
};

struct DapStreamPair {
    std::unique_ptr<IDapStream> first;  ///< What it writes, `second` reads.
    std::unique_ptr<IDapStream> second; ///< What it writes, `first` reads.
};

/// Two connected in-process streams. Closing either ends both.
[[nodiscard]] CYBRYD_DEBUG_API DapStreamPair createMemoryStreams();

/// The process's stdin / stdout (binary mode on Windows). Do not print anything else to stdout while it serves.
[[nodiscard]] CYBRYD_DEBUG_API std::unique_ptr<IDapStream> stdioStream();

/// A listening TCP socket on 127.0.0.1.
class CYBRYD_DEBUG_API DapListener {
public:
    /// `port` 0 picks a free port (see port()).
    [[nodiscard]] static Result<std::unique_ptr<DapListener>> listen(u16 port);
    ~DapListener();
    DapListener(const DapListener&) = delete;
    DapListener& operator=(const DapListener&) = delete;

    [[nodiscard]] u16 port() const noexcept { return port_; }
    /// Waits for a client. Cancelled (ErrorCode::Cancelled) once close() was called.
    [[nodiscard]] Result<std::unique_ptr<IDapStream>> accept();
    /// Stops listening; a pending accept() returns. Any thread.
    void close() noexcept;

private:
    DapListener() = default;
    std::atomic<std::intptr_t> socket_{-1};
    u16 port_ = 0;
};

/// Connects to a DapListener of this machine.
[[nodiscard]] CYBRYD_DEBUG_API Result<std::unique_ptr<IDapStream>> connectTcp(u16 port);

/// Writes one framed message.
[[nodiscard]] CYBRYD_DEBUG_API Status writeDapMessage(IDapStream& stream, std::string_view body);

/// Reads framed messages from a stream.
class CYBRYD_DEBUG_API DapReader {
public:
    static constexpr usize kMaxMessageBytes = 16u << 20;

    explicit DapReader(IDapStream& stream) noexcept : stream_(stream) {}
    /// The body of the next message; nullopt at the end of the stream. InvalidData on a malformed header or a
    /// message larger than kMaxMessageBytes.
    [[nodiscard]] Result<std::optional<std::string>> next();

private:
    [[nodiscard]] Result<bool> fill(); ///< false at the end of the stream

    IDapStream& stream_;
    std::string buffer_;
};

} // namespace cybryd::debug
CYBRYD_DLL_CLASSES_END
