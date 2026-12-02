#pragma once

#include <winsock2.h>
#include <windows.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "config.h"

enum class RouteState {
    Stopped,
    Listening,
    Error,
};

struct RouteStatus {
    RouteConfig config;
    RouteState state = RouteState::Stopped;
    std::wstring error;
    int activeConnections = 0;
    uint64_t totalConnections = 0;
    uint64_t bytesUp = 0;
    uint64_t bytesDown = 0;
};

class Forwarder {
public:
    using LogCallback = std::function<void(const std::wstring&)>;

    Forwarder();
    ~Forwarder();

    Forwarder(const Forwarder&) = delete;
    Forwarder& operator=(const Forwarder&) = delete;

    void SetLogCallback(LogCallback callback);

    // 启动全部映射。只要有一条成功监听就返回 true；失败详情写入日志和状态快照。
    bool Start(const AppConfig& config, std::wstring& error);
    void Stop();

    bool IsRunning() const;
    std::vector<RouteStatus> GetStatus() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
