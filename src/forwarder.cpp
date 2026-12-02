#include "forwarder.h"

#include <ws2tcpip.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "util.h"

namespace {

constexpr int kConnectTimeoutMs = 5000;
constexpr int kSelectTickMs = 200;
constexpr size_t kRelayBufferSize = 64 * 1024;

std::wstring SocketErrorText(int error)
{
    return FormatString(L"%s（Winsock %d）", Win32ErrorText(static_cast<DWORD>(error)).c_str(), error);
}

std::wstring IpText(const sockaddr_in& address)
{
    wchar_t buffer[INET_ADDRSTRLEN]{};
    if (InetNtopW(AF_INET, &address.sin_addr, buffer, INET_ADDRSTRLEN) == nullptr) {
        return L"未知地址";
    }
    return buffer;
}

std::wstring EndpointText(const sockaddr_in& address)
{
    return FormatString(L"%s:%u", IpText(address).c_str(), ntohs(address.sin_port));
}

void SendHttpError(SOCKET socket, const char* status, const char* body)
{
    const std::string bodyText = body;
    const std::string response = std::string("HTTP/1.1 ") + status +
        "\r\nContent-Type: application/json\r\nContent-Length: " +
        std::to_string(bodyText.size()) + "\r\nConnection: close\r\n\r\n" + bodyText;

    size_t offset = 0;
    const ULONGLONG deadline = GetTickCount64() + 500;
    while (offset < response.size() && GetTickCount64() < deadline) {
        const int sent = send(
            socket, response.data() + offset, static_cast<int>(response.size() - offset), 0);
        if (sent > 0) {
            offset += static_cast<size_t>(sent);
            continue;
        }
        if (sent == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK) {
            fd_set writeSet;
            FD_ZERO(&writeSet);
            FD_SET(socket, &writeSet);
            timeval timeout{0, 50 * 1000};
            select(0, nullptr, &writeSet, nullptr, &timeout);
            continue;
        }
        break;
    }
}

class Connection {
public:
    Connection(uint64_t id, SOCKET client, const sockaddr_in& remote)
        : id_(id), client_(client), remote_(remote), remoteText_(EndpointText(remote))
    {
    }

    uint64_t Id() const { return id_; }
    const std::wstring& RemoteText() const { return remoteText_; }

    void SetUpstream(SOCKET socket)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        upstream_ = socket;
        if (closing_.load() && socket != INVALID_SOCKET) {
            shutdown(socket, SD_BOTH);
        }
    }

    SOCKET Upstream()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return upstream_;
    }

    void CloseUpstream()
    {
        SOCKET socket = INVALID_SOCKET;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            socket = upstream_;
            upstream_ = INVALID_SOCKET;
        }
        if (socket != INVALID_SOCKET) {
            closesocket(socket);
        }
    }

    // 停止时只做 shutdown，真正 closesocket 留给连接线程，避免句柄被重复关闭。
    void Shutdown()
    {
        closing_.store(true);
        std::lock_guard<std::mutex> lock(mutex_);
        if (client_ != INVALID_SOCKET) {
            shutdown(client_, SD_BOTH);
        }
        if (upstream_ != INVALID_SOCKET) {
            shutdown(upstream_, SD_BOTH);
        }
    }

    void CloseSockets()
    {
        closing_.store(true);
        std::lock_guard<std::mutex> lock(mutex_);
        if (client_ != INVALID_SOCKET) {
            closesocket(client_);
            client_ = INVALID_SOCKET;
        }
        if (upstream_ != INVALID_SOCKET) {
            closesocket(upstream_);
            upstream_ = INVALID_SOCKET;
        }
    }

    bool IsClosing() const { return closing_.load(); }
    SOCKET Client() const { return client_; }

private:
    uint64_t id_ = 0;
    SOCKET client_ = INVALID_SOCKET;
    SOCKET upstream_ = INVALID_SOCKET;
    sockaddr_in remote_{};
    std::wstring remoteText_;
    std::atomic<bool> closing_{false};
    std::mutex mutex_;
};

class RouteRuntime : public std::enable_shared_from_this<RouteRuntime> {
public:
    RouteRuntime(
        const RouteConfig& config,
        const std::wstring& bindAddress,
        const std::vector<Ipv4Range>& allow,
        bool quiet,
        Forwarder::LogCallback log)
        : config_(config),
          bindAddress_(bindAddress),
          allow_(allow),
          quiet_(quiet),
          log_(std::move(log))
    {
    }

    ~RouteRuntime()
    {
        Stop();
    }

    bool Start(std::wstring& error)
    {
        if (running_.load()) {
            return true;
        }

        const std::wstring bindText = Trim(bindAddress_);
        IN_ADDR bindAddress{};
        if (InetPtonW(AF_INET, bindText.c_str(), &bindAddress) != 1) {
            error = FormatString(L"[%d] 监听地址无效：%s", config_.listenPort, bindText.c_str());
            SetError(error);
            return false;
        }

        SOCKET socket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (socket == INVALID_SOCKET) {
            error = FormatString(
                L"[%d] 创建监听套接字失败：%s",
                config_.listenPort,
                SocketErrorText(WSAGetLastError()).c_str());
            SetError(error);
            return false;
        }

        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(static_cast<u_short>(config_.listenPort));
        address.sin_addr = bindAddress;

        if (bind(socket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == SOCKET_ERROR) {
            const int code = WSAGetLastError();
            error = FormatString(
                L"[%d] 监听 %s:%d 失败：%s",
                config_.listenPort,
                bindText.c_str(),
                config_.listenPort,
                SocketErrorText(code).c_str());
            closesocket(socket);
            SetError(error);
            return false;
        }

        if (listen(socket, SOMAXCONN) == SOCKET_ERROR) {
            const int code = WSAGetLastError();
            error = FormatString(
                L"[%d] 启动监听失败：%s", config_.listenPort, SocketErrorText(code).c_str());
            closesocket(socket);
            SetError(error);
            return false;
        }

        {
            std::lock_guard<std::mutex> lock(mutex_);
            error_.clear();
        }
        state_.store(RouteState::Listening);
        listenSocket_.store(socket);
        running_.store(true);

        try {
            auto self = shared_from_this();
            acceptThread_ = std::thread([self]() { self->AcceptLoop(); });
        } catch (...) {
            running_.store(false);
            closesocket(socket);
            listenSocket_.store(INVALID_SOCKET);
            error = FormatString(L"[%d] 创建监听线程失败", config_.listenPort);
            SetError(error);
            return false;
        }

        const std::wstring noteSuffix =
            config_.note.empty() ? std::wstring() : (L"（" + config_.note + L"）");
        Log(FormatString(
            L"[%d] 正在监听 %s:%d → %s:%d%s",
            config_.listenPort,
            bindText.c_str(),
            config_.listenPort,
            config_.targetHost.c_str(),
            config_.targetPort,
            noteSuffix.c_str()));
        return true;
    }

    void Stop()
    {
        running_.store(false);
        const SOCKET socket = listenSocket_.exchange(INVALID_SOCKET);
        if (socket != INVALID_SOCKET) {
            closesocket(socket);
        }
        if (acceptThread_.joinable()) {
            acceptThread_.join();
        }

        std::vector<std::shared_ptr<Connection>> connections;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            connections.reserve(connections_.size());
            for (const auto& entry : connections_) {
                connections.push_back(entry.second);
            }
        }
        for (const auto& connection : connections) {
            connection->Shutdown();
        }

        {
            std::unique_lock<std::mutex> lock(mutex_);
            condition_.wait(lock, [this]() { return activeThreads_ == 0; });
        }

        activeConnections_.store(0);
        state_.store(RouteState::Stopped);
    }

    RouteStatus Snapshot() const
    {
        RouteStatus status;
        status.config = config_;
        status.state = state_.load();
        {
            std::lock_guard<std::mutex> lock(mutex_);
            status.error = error_;
        }
        status.activeConnections = activeConnections_.load();
        status.totalConnections = totalConnections_.load();
        status.bytesUp = bytesUp_.load();
        status.bytesDown = bytesDown_.load();
        return status;
    }

private:
    void SetError(const std::wstring& error)
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            error_ = error;
        }
        state_.store(RouteState::Error);
        Log(error);
    }

    bool IsAllowed(uint32_t hostOrderIp) const
    {
        if (allow_.empty()) {
            return true;
        }
        for (const Ipv4Range& range : allow_) {
            if (range.Contains(hostOrderIp)) {
                return true;
            }
        }
        return false;
    }

    void AcceptLoop()
    {
        while (running_.load()) {
            sockaddr_in remote{};
            int remoteLength = sizeof(remote);
            SOCKET client = accept(
                listenSocket_.load(),
                reinterpret_cast<sockaddr*>(&remote),
                &remoteLength);
            if (client == INVALID_SOCKET) {
                if (!running_.load()) {
                    break;
                }
                const int code = WSAGetLastError();
                if (code != WSAEINTR) {
                    Log(FormatString(
                        L"[%d] 接受连接失败：%s",
                        config_.listenPort,
                        SocketErrorText(code).c_str()));
                    Sleep(100);
                }
                continue;
            }

            if (!running_.load()) {
                closesocket(client);
                break;
            }

            u_long nonBlocking = 1;
            ioctlsocket(client, FIONBIO, &nonBlocking);

            const uint32_t remoteIp = ntohl(remote.sin_addr.S_un.S_addr);
            if (!IsAllowed(remoteIp)) {
                Log(FormatString(
                    L"[%d] 拒绝来源 %s（不在允许列表）",
                    config_.listenPort,
                    EndpointText(remote).c_str()));
                SendHttpError(client, "403 Forbidden", "{\"error\":\"forbidden\"}");
                closesocket(client);
                continue;
            }

            StartConnection(client, remote);
        }
    }

    void StartConnection(SOCKET client, const sockaddr_in& remote)
    {
        const uint64_t id = nextConnectionId_.fetch_add(1);
        auto connection = std::make_shared<Connection>(id, client, remote);

        activeConnections_.fetch_add(1);
        totalConnections_.fetch_add(1);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            connections_[id] = connection;
            ++activeThreads_;
        }

        LogConnection(FormatString(
            L"[%d] 接受连接 %s", config_.listenPort, connection->RemoteText().c_str()));

        try {
            auto self = shared_from_this();
            std::thread([self, connection]() { self->RunConnection(connection); }).detach();
        } catch (...) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                connections_.erase(id);
                --activeThreads_;
            }
            activeConnections_.fetch_sub(1);
            connection->CloseSockets();
            condition_.notify_all();
            Log(FormatString(L"[%d] 创建连接线程失败", config_.listenPort));
        }
    }

    void RunConnection(const std::shared_ptr<Connection>& connection)
    {
        uint64_t bytesUp = 0;
        uint64_t bytesDown = 0;

        try {
            std::wstring targetError;
            SOCKET upstream = INVALID_SOCKET;
            if (!ConnectToTarget(connection, upstream, targetError)) {
                if (!connection->IsClosing()) {
                    Log(FormatString(
                        L"[%d] 连接 %s → %s:%d 失败：%s",
                        config_.listenPort,
                        connection->RemoteText().c_str(),
                        config_.targetHost.c_str(),
                        config_.targetPort,
                        targetError.c_str()));
                    SendHttpError(
                        connection->Client(),
                        "502 Bad Gateway",
                        "{\"error\":\"upstream_unreachable\"}");
                }
            } else if (!connection->IsClosing()) {
                LogConnection(FormatString(
                    L"[%d] 已连接 %s → %s:%d",
                    config_.listenPort,
                    connection->RemoteText().c_str(),
                    config_.targetHost.c_str(),
                    config_.targetPort));
                Relay(connection, upstream, bytesUp, bytesDown);
            }
        } catch (...) {
            Log(FormatString(
                L"[%d] 连接 %s 处理异常",
                config_.listenPort,
                connection->RemoteText().c_str()));
        }

        connection->CloseSockets();
        FinishConnection(connection, bytesUp, bytesDown);
    }

    bool ConnectToTarget(
        const std::shared_ptr<Connection>& connection,
        SOCKET& connectedSocket,
        std::wstring& error)
    {
        ADDRINFOW hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_protocol = IPPROTO_TCP;

        wchar_t portText[16]{};
        swprintf_s(portText, L"%d", config_.targetPort);

        PADDRINFOW result = nullptr;
        const int resolveCode = GetAddrInfoW(config_.targetHost.c_str(), portText, &hints, &result);
        if (resolveCode != 0) {
            error = FormatString(L"目标地址解析失败（%d）", resolveCode);
            return false;
        }

        int lastError = 0;
        bool connected = false;
        for (PADDRINFOW address = result; address != nullptr; address = address->ai_next) {
            if (connection->IsClosing()) {
                break;
            }

            SOCKET socket = ::socket(address->ai_family, address->ai_socktype, address->ai_protocol);
            if (socket == INVALID_SOCKET) {
                lastError = WSAGetLastError();
                continue;
            }

            u_long nonBlocking = 1;
            ioctlsocket(socket, FIONBIO, &nonBlocking);
            connection->SetUpstream(socket);

            const int connectResult = connect(
                socket, address->ai_addr, static_cast<int>(address->ai_addrlen));
            if (connectResult == 0) {
                connected = true;
                break;
            }

            int code = WSAGetLastError();
            if (code == WSAEWOULDBLOCK) {
                const ULONGLONG deadline = GetTickCount64() + kConnectTimeoutMs;
                bool writable = false;
                while (!connection->IsClosing() && GetTickCount64() < deadline) {
                    fd_set writeSet;
                    FD_ZERO(&writeSet);
                    FD_SET(socket, &writeSet);
                    timeval timeout{0, 100 * 1000};
                    const int selected = select(0, nullptr, &writeSet, nullptr, &timeout);
                    if (selected > 0 && FD_ISSET(socket, &writeSet)) {
                        writable = true;
                        break;
                    }
                    if (selected == SOCKET_ERROR && WSAGetLastError() != WSAEINTR) {
                        break;
                    }
                }

                if (writable) {
                    int socketError = 0;
                    int length = sizeof(socketError);
                    if (getsockopt(
                            socket,
                            SOL_SOCKET,
                            SO_ERROR,
                            reinterpret_cast<char*>(&socketError),
                            &length) == 0 &&
                        socketError == 0) {
                        connected = true;
                        break;
                    }
                    code = socketError != 0 ? socketError : WSAGetLastError();
                }
            }

            lastError = code;
            connection->CloseUpstream();
            if (connection->IsClosing()) {
                break;
            }
        }

        FreeAddrInfoW(result);

        if (!connected) {
            if (connection->IsClosing()) {
                error = L"连接已取消";
            } else if (lastError != 0) {
                error = SocketErrorText(lastError);
            } else {
                error = L"没有可用的目标地址";
            }
            return false;
        }

        connectedSocket = connection->Upstream();
        return true;
    }

    void Relay(
        const std::shared_ptr<Connection>& connection,
        SOCKET upstream,
        uint64_t& bytesUp,
        uint64_t& bytesDown)
    {
        const SOCKET client = connection->Client();
        std::vector<char> clientBuffer(kRelayBufferSize);
        std::vector<char> upstreamBuffer(kRelayBufferSize);
        size_t clientLength = 0;
        size_t clientOffset = 0;
        size_t upstreamLength = 0;
        size_t upstreamOffset = 0;

        bool clientReadOpen = true;
        bool upstreamReadOpen = true;
        bool upstreamSendClosed = false;
        bool clientSendClosed = false;

        while (!connection->IsClosing()) {
            if (!clientReadOpen && !upstreamReadOpen && clientLength == 0 && upstreamLength == 0) {
                break;
            }

            fd_set readSet;
            fd_set writeSet;
            FD_ZERO(&readSet);
            FD_ZERO(&writeSet);

            if (clientReadOpen && clientLength == 0) {
                FD_SET(client, &readSet);
            }
            if (upstreamReadOpen && upstreamLength == 0) {
                FD_SET(upstream, &readSet);
            }
            if (clientLength > 0) {
                FD_SET(upstream, &writeSet);
            }
            if (upstreamLength > 0) {
                FD_SET(client, &writeSet);
            }

            timeval timeout{0, kSelectTickMs * 1000};
            const int selected = select(0, &readSet, &writeSet, nullptr, &timeout);
            if (selected == SOCKET_ERROR) {
                if (WSAGetLastError() == WSAEINTR) {
                    continue;
                }
                break;
            }
            if (selected == 0) {
                continue;
            }

            bool failed = false;

            if (clientReadOpen && clientLength == 0 && FD_ISSET(client, &readSet)) {
                const int received = recv(
                    client, clientBuffer.data(), static_cast<int>(clientBuffer.size()), 0);
                if (received > 0) {
                    clientLength = static_cast<size_t>(received);
                    clientOffset = 0;
                    bytesUp += static_cast<uint64_t>(received);
                } else if (received == 0) {
                    clientReadOpen = false;
                } else if (WSAGetLastError() != WSAEWOULDBLOCK) {
                    failed = true;
                }
            }

            if (!failed && upstreamReadOpen && upstreamLength == 0 && FD_ISSET(upstream, &readSet)) {
                const int received = recv(
                    upstream, upstreamBuffer.data(), static_cast<int>(upstreamBuffer.size()), 0);
                if (received > 0) {
                    upstreamLength = static_cast<size_t>(received);
                    upstreamOffset = 0;
                    bytesDown += static_cast<uint64_t>(received);
                } else if (received == 0) {
                    upstreamReadOpen = false;
                } else if (WSAGetLastError() != WSAEWOULDBLOCK) {
                    failed = true;
                }
            }

            if (!failed && clientLength > 0 && FD_ISSET(upstream, &writeSet)) {
                const int sent = send(
                    upstream,
                    clientBuffer.data() + clientOffset,
                    static_cast<int>(clientLength - clientOffset),
                    0);
                if (sent > 0) {
                    clientOffset += static_cast<size_t>(sent);
                    if (clientOffset == clientLength) {
                        clientLength = 0;
                        clientOffset = 0;
                    }
                } else if (sent == SOCKET_ERROR && WSAGetLastError() != WSAEWOULDBLOCK) {
                    failed = true;
                }
            }

            if (!failed && upstreamLength > 0 && FD_ISSET(client, &writeSet)) {
                const int sent = send(
                    client,
                    upstreamBuffer.data() + upstreamOffset,
                    static_cast<int>(upstreamLength - upstreamOffset),
                    0);
                if (sent > 0) {
                    upstreamOffset += static_cast<size_t>(sent);
                    if (upstreamOffset == upstreamLength) {
                        upstreamLength = 0;
                        upstreamOffset = 0;
                    }
                } else if (sent == SOCKET_ERROR && WSAGetLastError() != WSAEWOULDBLOCK) {
                    failed = true;
                }
            }

            if (failed) {
                break;
            }

            if (clientLength == 0 && !clientReadOpen && !upstreamSendClosed) {
                shutdown(upstream, SD_SEND);
                upstreamSendClosed = true;
            }
            if (upstreamLength == 0 && !upstreamReadOpen && !clientSendClosed) {
                shutdown(client, SD_SEND);
                clientSendClosed = true;
            }
        }
    }

    void FinishConnection(
        const std::shared_ptr<Connection>& connection,
        uint64_t bytesUp,
        uint64_t bytesDown)
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            connections_.erase(connection->Id());
            if (activeThreads_ > 0) {
                --activeThreads_;
            }
        }
        activeConnections_.fetch_sub(1);
        bytesUp_.fetch_add(bytesUp);
        bytesDown_.fetch_add(bytesDown);
        condition_.notify_all();

        LogConnection(FormatString(
            L"[%d] 连接关闭 %s，上行 %s / 下行 %s",
            config_.listenPort,
            connection->RemoteText().c_str(),
            FormatBytes(bytesUp).c_str(),
            FormatBytes(bytesDown).c_str()));
    }

    void Log(const std::wstring& message) const
    {
        if (log_) {
            log_(message);
        }
    }

    void LogConnection(const std::wstring& message) const
    {
        if (!quiet_) {
            Log(message);
        }
    }

    RouteConfig config_;
    std::wstring bindAddress_;
    std::vector<Ipv4Range> allow_;
    bool quiet_ = false;
    Forwarder::LogCallback log_;

    std::atomic<bool> running_{false};
    std::atomic<RouteState> state_{RouteState::Stopped};
    std::atomic<SOCKET> listenSocket_{INVALID_SOCKET};
    std::thread acceptThread_;

    mutable std::mutex mutex_;
    std::wstring error_;
    std::unordered_map<uint64_t, std::shared_ptr<Connection>> connections_;
    std::condition_variable condition_;
    int activeThreads_ = 0;

    std::atomic<int> activeConnections_{0};
    std::atomic<uint64_t> totalConnections_{0};
    std::atomic<uint64_t> bytesUp_{0};
    std::atomic<uint64_t> bytesDown_{0};
    std::atomic<uint64_t> nextConnectionId_{1};
};

} // namespace

struct Forwarder::Impl {
    Impl()
    {
        WSADATA data{};
        const int result = WSAStartup(MAKEWORD(2, 2), &data);
        winsockReady = result == 0;
        if (!winsockReady) {
            winsockError = FormatString(L"Winsock 初始化失败（%d）", result);
        }
    }

    ~Impl()
    {
        Stop();
        if (winsockReady) {
            WSACleanup();
        }
    }

    bool Start(const AppConfig& config, std::wstring& error)
    {
        Stop();

        if (!winsockReady) {
            error = winsockError;
            return false;
        }

        std::wstring validationError;
        if (!ValidateConfig(config, validationError)) {
            error = validationError;
            return false;
        }

        std::vector<Ipv4Range> allowRanges;
        for (const std::wstring& entry : config.allow) {
            Ipv4Range range;
            std::wstring rangeError;
            if (ParseIpv4Range(entry, range, rangeError)) {
                allowRanges.push_back(range);
            }
        }

        int started = 0;
        for (const RouteConfig& route : config.routes) {
            auto runtime = std::make_shared<RouteRuntime>(
                route, config.bindAddress, allowRanges, config.quiet, logCallback);
            std::wstring routeError;
            if (runtime->Start(routeError)) {
                ++started;
            }
            routes.push_back(runtime);
        }

        running = started > 0;
        if (!running) {
            routes.clear();
            error = L"没有端口成功启动，请查看运行日志";
            return false;
        }

        if (started < static_cast<int>(routes.size())) {
            error = FormatString(
                L"%d/%zu 条映射启动成功，部分端口失败，请查看运行日志",
                started,
                routes.size());
        }
        return true;
    }

    void Stop()
    {
        running = false;
        for (const auto& runtime : routes) {
            runtime->Stop();
        }
        routes.clear();
    }

    std::vector<std::shared_ptr<RouteRuntime>> routes;
    Forwarder::LogCallback logCallback;
    std::atomic<bool> running{false};
    bool winsockReady = false;
    std::wstring winsockError;
};

Forwarder::Forwarder() : impl_(std::make_unique<Impl>()) {}

Forwarder::~Forwarder() = default;

void Forwarder::SetLogCallback(LogCallback callback)
{
    impl_->logCallback = std::move(callback);
}

bool Forwarder::Start(const AppConfig& config, std::wstring& error)
{
    error.clear();
    return impl_->Start(config, error);
}

void Forwarder::Stop()
{
    impl_->Stop();
}

bool Forwarder::IsRunning() const
{
    return impl_->running.load();
}

std::vector<RouteStatus> Forwarder::GetStatus() const
{
    std::vector<RouteStatus> result;
    result.reserve(impl_->routes.size());
    for (const auto& runtime : impl_->routes) {
        result.push_back(runtime->Snapshot());
    }
    return result;
}
