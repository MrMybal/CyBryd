// CyBryd - debug/DapTransport.cpp
// Memory, stdio and loopback TCP streams, and the Content-Length framing of DAP messages.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/debug/DapTransport.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <fcntl.h>
#include <io.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace cybryd::debug {

namespace {

// --- Memory -----------------------------------------------------------------------------------------------------------

struct Channel {
    std::mutex mutex;
    std::condition_variable ready;
    std::deque<char> bytes;
    bool closed = false;
};

struct MemoryShared {
    Channel toFirst;
    Channel toSecond;

    void closeAll() noexcept {
        for (Channel* c : {&toFirst, &toSecond}) {
            {
                std::scoped_lock lock(c->mutex);
                c->closed = true;
            }
            c->ready.notify_all();
        }
    }
};

class MemoryStream final : public IDapStream {
public:
    MemoryStream(std::shared_ptr<MemoryShared> shared, Channel& in, Channel& out)
        : shared_(std::move(shared)), in_(in), out_(out) {}
    ~MemoryStream() override { close(); }

    Result<usize> read(void* data, usize size) override {
        std::unique_lock lock(in_.mutex);
        in_.ready.wait(lock, [&] { return !in_.bytes.empty() || in_.closed; });
        const usize n = std::min(size, in_.bytes.size());
        std::copy_n(in_.bytes.begin(), n, static_cast<char*>(data));
        in_.bytes.erase(in_.bytes.begin(), in_.bytes.begin() + static_cast<std::ptrdiff_t>(n));
        return n;
    }

    Status write(const void* data, usize size) override {
        {
            std::scoped_lock lock(out_.mutex);
            if (out_.closed) {
                return Status(ErrorCode::InvalidState, "The DAP stream is closed");
            }
            const auto* bytes = static_cast<const char*>(data);
            out_.bytes.insert(out_.bytes.end(), bytes, bytes + size);
        }
        out_.ready.notify_all();
        return Status::success();
    }

    void close() noexcept override { shared_->closeAll(); }

private:
    std::shared_ptr<MemoryShared> shared_;
    Channel& in_;
    Channel& out_;
};

// --- Stdio ------------------------------------------------------------------------------------------------------------

class StdioStream final : public IDapStream {
public:
    StdioStream() {
#if defined(_WIN32)
        (void)_setmode(_fileno(stdin), _O_BINARY);
        (void)_setmode(_fileno(stdout), _O_BINARY);
#endif
    }

    Result<usize> read(void* data, usize size) override {
        if (closed_.load(std::memory_order_acquire)) {
            return usize{0};
        }
#if defined(_WIN32)
        const int n = _read(0, data, static_cast<unsigned>(std::min<usize>(size, 1u << 20)));
#else
        const ssize_t n = ::read(0, data, size);
#endif
        if (n < 0) {
            return Status(ErrorCode::IoError, "Could not read the standard input");
        }
        return static_cast<usize>(n);
    }

    Status write(const void* data, usize size) override {
        const auto* bytes = static_cast<const char*>(data);
        while (size != 0) {
            if (closed_.load(std::memory_order_acquire)) {
                return Status(ErrorCode::InvalidState, "The DAP stream is closed");
            }
#if defined(_WIN32)
            const int n = _write(1, bytes, static_cast<unsigned>(std::min<usize>(size, 1u << 20)));
#else
            const ssize_t n = ::write(1, bytes, size);
#endif
            if (n <= 0) {
                return Status(ErrorCode::IoError, "Could not write the standard output");
            }
            bytes += n;
            size -= static_cast<usize>(n);
        }
        return Status::success();
    }

    void close() noexcept override { closed_.store(true, std::memory_order_release); }

private:
    std::atomic<bool> closed_{false};
};

// --- Sockets ----------------------------------------------------------------------------------------------------------

#if defined(_WIN32)
using Socket = SOCKET;
using IoLength = int; // recv / send take an int length
constexpr int kSendFlags = 0;
constexpr Socket kNoSocket = INVALID_SOCKET;
void closeSocket(Socket s) noexcept { (void)::closesocket(s); }
void shutdownSocket(Socket s) noexcept { (void)::shutdown(s, SD_BOTH); }
bool startSockets() {
    static const bool ok = [] {
        WSADATA data{};
        return ::WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    return ok;
}
#else
using Socket = int;
using IoLength = size_t;
constexpr int kSendFlags = MSG_NOSIGNAL; // a closed peer is an error, not SIGPIPE
constexpr Socket kNoSocket = -1;
void closeSocket(Socket s) noexcept { (void)::close(s); }
void shutdownSocket(Socket s) noexcept { (void)::shutdown(s, SHUT_RDWR); }
bool startSockets() { return true; }
#endif

std::intptr_t toBits(Socket s) noexcept { return s == kNoSocket ? -1 : static_cast<std::intptr_t>(s); }
Socket fromBits(std::intptr_t bits) noexcept { return bits == -1 ? kNoSocket : static_cast<Socket>(bits); }

void noDelay(Socket s) noexcept {
    int one = 1;
    (void)::setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&one), sizeof one);
}

sockaddr_in loopback(u16 port) noexcept {
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return address;
}

class SocketStream final : public IDapStream {
public:
    explicit SocketStream(Socket s) : socket_(s) { noDelay(s); }
    ~SocketStream() override {
        close();
        closeSocket(socket_);
    }

    Result<usize> read(void* data, usize size) override {
        if (closed_.load(std::memory_order_acquire)) {
            return usize{0};
        }
        const auto n = ::recv(socket_, static_cast<char*>(data), static_cast<IoLength>(std::min<usize>(size, 1u << 20)), 0);
        if (n < 0) {
            if (closed_.load(std::memory_order_acquire)) {
                return usize{0};
            }
            return Status(ErrorCode::IoError, "Could not read the DAP connection");
        }
        return static_cast<usize>(n);
    }

    Status write(const void* data, usize size) override {
        const auto* bytes = static_cast<const char*>(data);
        while (size != 0) {
            if (closed_.load(std::memory_order_acquire)) {
                return Status(ErrorCode::InvalidState, "The DAP stream is closed");
            }
            const auto n = ::send(socket_, bytes, static_cast<IoLength>(std::min<usize>(size, 1u << 20)), kSendFlags);
            if (n <= 0) {
                return Status(ErrorCode::IoError, "Could not write the DAP connection");
            }
            bytes += n;
            size -= static_cast<usize>(n);
        }
        return Status::success();
    }

    void close() noexcept override {
        if (!closed_.exchange(true, std::memory_order_acq_rel)) {
            shutdownSocket(socket_); // a pending recv returns; the socket is closed by the destructor
        }
    }

private:
    Socket socket_;
    std::atomic<bool> closed_{false};
};

} // namespace

DapStreamPair createMemoryStreams() {
    auto shared = std::make_shared<MemoryShared>();
    DapStreamPair pair;
    pair.first = std::make_unique<MemoryStream>(shared, shared->toFirst, shared->toSecond);
    pair.second = std::make_unique<MemoryStream>(shared, shared->toSecond, shared->toFirst);
    return pair;
}

std::unique_ptr<IDapStream> stdioStream() { return std::make_unique<StdioStream>(); }

// --- DapListener ------------------------------------------------------------------------------------------------------

Result<std::unique_ptr<DapListener>> DapListener::listen(u16 port) {
    if (!startSockets()) {
        return Status(ErrorCode::IoError, "Could not start the socket library");
    }
    const Socket s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == kNoSocket) {
        return Status(ErrorCode::IoError, "Could not create a socket");
    }
    sockaddr_in address = loopback(port);
    if (::bind(s, reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0 || ::listen(s, 1) != 0) {
        closeSocket(s);
        return Status(ErrorCode::IoError, "Could not listen on that loopback port (in use?)");
    }
#if defined(_WIN32)
    int length = sizeof address;
#else
    socklen_t length = sizeof address;
#endif
    if (::getsockname(s, reinterpret_cast<sockaddr*>(&address), &length) != 0) {
        closeSocket(s);
        return Status(ErrorCode::IoError, "Could not read the listening port");
    }
    std::unique_ptr<DapListener> listener(new DapListener());
    listener->socket_.store(toBits(s));
    listener->port_ = ntohs(address.sin_port);
    return listener;
}

DapListener::~DapListener() { close(); }

Result<std::unique_ptr<IDapStream>> DapListener::accept() {
    const Socket s = fromBits(socket_.load(std::memory_order_acquire));
    if (s == kNoSocket) {
        return Status(ErrorCode::Cancelled, "The DAP listener is closed");
    }
    const Socket client = ::accept(s, nullptr, nullptr);
    if (client == kNoSocket) {
        if (socket_.load(std::memory_order_acquire) == -1) {
            return Status(ErrorCode::Cancelled, "The DAP listener is closed");
        }
        return Status(ErrorCode::IoError, "Could not accept a DAP connection");
    }
    return std::unique_ptr<IDapStream>(std::make_unique<SocketStream>(client));
}

void DapListener::close() noexcept {
    const Socket s = fromBits(socket_.exchange(-1, std::memory_order_acq_rel));
    if (s != kNoSocket) {
        shutdownSocket(s);
        closeSocket(s); // a pending accept returns
    }
}

Result<std::unique_ptr<IDapStream>> connectTcp(u16 port) {
    if (!startSockets()) {
        return Status(ErrorCode::IoError, "Could not start the socket library");
    }
    const Socket s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == kNoSocket) {
        return Status(ErrorCode::IoError, "Could not create a socket");
    }
    const sockaddr_in address = loopback(port);
    if (::connect(s, reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0) {
        closeSocket(s);
        return Status(ErrorCode::IoError, "Could not connect to the DAP port");
    }
    return std::unique_ptr<IDapStream>(std::make_unique<SocketStream>(s));
}

// --- Framing ----------------------------------------------------------------------------------------------------------

Status writeDapMessage(IDapStream& stream, std::string_view body) {
    std::string message = "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n";
    message.append(body);
    return stream.write(message.data(), message.size());
}

Result<bool> DapReader::fill() {
    char chunk[4096];
    CY_TRY_ASSIGN(const usize n, stream_.read(chunk, sizeof chunk));
    if (n == 0) {
        return false;
    }
    buffer_.append(chunk, n);
    return true;
}

Result<std::optional<std::string>> DapReader::next() {
    usize end = 0;
    while ((end = buffer_.find("\r\n\r\n")) == std::string::npos) {
        if (buffer_.size() > 4096) {
            return Status(ErrorCode::InvalidData, "DAP header too long");
        }
        CY_TRY_ASSIGN(const bool more, fill());
        if (!more) {
            if (!buffer_.empty()) {
                return Status(ErrorCode::InvalidData, "DAP stream ended inside a header");
            }
            return std::optional<std::string>();
        }
    }
    std::optional<usize> length;
    for (usize line = 0; line < end;) {
        usize stop = buffer_.find("\r\n", line);
        if (stop == std::string::npos || stop > end) {
            stop = end;
        }
        const std::string_view header(buffer_.data() + line, stop - line);
        constexpr std::string_view kName = "content-length:";
        if (header.size() > kName.size() &&
            std::equal(kName.begin(), kName.end(), header.begin(),
                       [](char a, char b) { return a == std::tolower(static_cast<unsigned char>(b)); })) {
            std::string_view value = header.substr(kName.size());
            while (!value.empty() && value.front() == ' ') {
                value.remove_prefix(1);
            }
            usize n = 0;
            const auto r = std::from_chars(value.data(), value.data() + value.size(), n);
            if (r.ec != std::errc() || r.ptr != value.data() + value.size()) {
                return Status(ErrorCode::InvalidData, "Malformed DAP Content-Length");
            }
            length = n;
        }
        line = stop + 2;
    }
    if (!length) {
        return Status(ErrorCode::InvalidData, "DAP message without Content-Length");
    }
    if (*length > kMaxMessageBytes) {
        return Status(ErrorCode::InvalidData, "DAP message too large");
    }
    const usize start = end + 4;
    while (buffer_.size() < start + *length) {
        CY_TRY_ASSIGN(const bool more, fill());
        if (!more) {
            return Status(ErrorCode::InvalidData, "DAP stream ended inside a message");
        }
    }
    std::string body = buffer_.substr(start, *length);
    buffer_.erase(0, start + *length);
    return std::optional<std::string>(std::move(body));
}

} // namespace cybryd::debug
