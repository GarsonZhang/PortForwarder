#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct RouteConfig {
    int listenPort = 0;
    std::wstring targetHost = L"127.0.0.1";
    int targetPort = 0;
    std::wstring note;
};

struct AppConfig {
    std::wstring bindAddress = L"0.0.0.0";
    std::vector<std::wstring> allow;
    bool quiet = false;
    bool autoStart = true;
    std::vector<RouteConfig> routes;
};

struct Ipv4Range {
    uint32_t network = 0;
    uint32_t mask = 0;

    bool Contains(uint32_t hostOrderIp) const
    {
        return (hostOrderIp & mask) == network;
    }
};

bool ParseIpv4Range(const std::wstring& text, Ipv4Range& range, std::wstring& error);
bool IsLoopbackHost(const std::wstring& host);

bool ValidateConfig(const AppConfig& config, std::wstring& error);
bool LoadConfig(const std::wstring& path, AppConfig& config, std::wstring& error);
bool SaveConfig(const std::wstring& path, const AppConfig& config, std::wstring& error);

AppConfig DefaultConfig();
std::wstring ResolveConfigPath(const std::wstring& commandLineOverride);
