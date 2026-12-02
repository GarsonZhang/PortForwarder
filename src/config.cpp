#include "config.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <algorithm>
#include <cstdlib>
#include <cwchar>
#include <cwctype>
#include <initializer_list>
#include <set>
#include <sstream>
#include <utility>

#include "json.h"
#include "util.h"

namespace {

std::wstring ParentDirectory(const std::wstring& path)
{
    const size_t slash = path.find_last_of(L"\\/");
    if (slash == std::wstring::npos) {
        return {};
    }
    if (slash == 0) {
        return path.substr(0, 1);
    }
    return path.substr(0, slash);
}

bool FileExists(const std::wstring& path)
{
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

std::wstring AbsolutePath(const std::wstring& path)
{
    if (path.empty()) {
        return path;
    }
    DWORD needed = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
    if (needed == 0) {
        return path;
    }
    std::wstring result(needed, L'\0');
    const DWORD written = GetFullPathNameW(path.c_str(), needed, result.data(), nullptr);
    if (written == 0 || written >= needed) {
        return path;
    }
    result.resize(written);
    return result;
}

bool AllowedKey(const std::string& key, std::initializer_list<const char*> allowed)
{
    for (const char* item : allowed) {
        if (key == item) {
            return true;
        }
    }
    return false;
}

bool ReadWideString(const mini_json::Value& value, const wchar_t* field, std::wstring& output, std::wstring& error)
{
    if (value.type != mini_json::Type::String) {
        error = FormatString(L"%s 必须是字符串", field);
        return false;
    }
    output = Utf8ToWide(value.string);
    if (!value.string.empty() && output.empty()) {
        error = FormatString(L"%s 不是合法的 UTF-8 字符串", field);
        return false;
    }
    return true;
}

bool ReadPort(const mini_json::Value& value, const wchar_t* field, int& port, std::wstring& error)
{
    if (!value.AsInt(port) || port < 1 || port > 65535) {
        error = FormatString(L"%s 必须是 1-65535 的整数", field);
        return false;
    }
    return true;
}

bool HasWhitespace(const std::wstring& text)
{
    for (const wchar_t ch : text) {
        if (iswspace(ch) != 0) {
            return true;
        }
    }
    return false;
}

} // namespace

bool ParseIpv4Range(const std::wstring& text, Ipv4Range& range, std::wstring& error)
{
    const std::wstring trimmed = Trim(text);
    if (trimmed.empty()) {
        error = L"允许来源不能为空";
        return false;
    }

    const std::wstring lower = ToLower(trimmed);
    if (lower == L"localhost") {
        range.network = 0x7F000000U;
        range.mask = 0xFF000000U;
        return true;
    }

    std::wstring addressText = trimmed;
    int prefix = 32;
    const size_t slash = trimmed.find(L'/');
    if (slash != std::wstring::npos) {
        addressText = Trim(trimmed.substr(0, slash));
        const std::wstring prefixText = Trim(trimmed.substr(slash + 1));
        if (prefixText.empty()) {
            error = L"CIDR 前缀不能为空，例如 192.168.1.0/24";
            return false;
        }
        wchar_t* end = nullptr;
        const unsigned long parsed = wcstoul(prefixText.c_str(), &end, 10);
        if (end == prefixText.c_str() || *end != L'\0' || parsed > 32) {
            error = L"CIDR 前缀必须是 0-32 的整数";
            return false;
        }
        prefix = static_cast<int>(parsed);
    }

    IN_ADDR address{};
    if (InetPtonW(AF_INET, addressText.c_str(), &address) != 1) {
        error = L"允许来源必须是 IPv4 地址、CIDR 或 localhost";
        return false;
    }

    const uint32_t ip = ntohl(address.S_un.S_addr);
    const uint32_t mask = prefix == 0 ? 0U : (0xFFFFFFFFU << (32 - prefix));
    range.network = ip & mask;
    range.mask = mask;
    return true;
}

bool IsLoopbackHost(const std::wstring& host)
{
    const std::wstring lower = ToLower(Trim(host));
    if (lower == L"localhost") {
        return true;
    }

    IN_ADDR address{};
    if (InetPtonW(AF_INET, lower.c_str(), &address) == 1) {
        const uint32_t ip = ntohl(address.S_un.S_addr);
        return (ip & 0xFF000000U) == 0x7F000000U;
    }
    return false;
}

bool ValidateConfig(const AppConfig& config, std::wstring& error)
{
    error.clear();

    IN_ADDR bindAddress{};
    if (Trim(config.bindAddress).empty() ||
        InetPtonW(AF_INET, Trim(config.bindAddress).c_str(), &bindAddress) != 1) {
        error = L"监听地址必须是 IPv4 地址，例如 0.0.0.0 或 192.168.1.20";
        return false;
    }

    for (const std::wstring& entry : config.allow) {
        Ipv4Range range;
        std::wstring rangeError;
        if (!ParseIpv4Range(entry, range, rangeError)) {
            error = L"允许来源“" + entry + L"”无效：" + rangeError;
            return false;
        }
    }

    if (config.routes.empty()) {
        error = L"至少需要一条端口映射";
        return false;
    }

    std::set<int> usedPorts;
    for (size_t index = 0; index < config.routes.size(); ++index) {
        const RouteConfig& route = config.routes[index];
        const std::wstring position = FormatString(L"第 %zu 条映射", index + 1);

        if (route.listenPort < 1 || route.listenPort > 65535) {
            error = position + L"的监听端口必须是 1-65535";
            return false;
        }
        if (!usedPorts.insert(route.listenPort).second) {
            error = position + L"的监听端口与前面的映射重复";
            return false;
        }

        const std::wstring targetHost = Trim(route.targetHost);
        if (targetHost.empty() || HasWhitespace(targetHost) || targetHost.find(L'/') != std::wstring::npos) {
            error = position + L"的目标地址无效";
            return false;
        }
        if (targetHost.find(L':') != std::wstring::npos) {
            error = position + L"的目标地址暂不支持 IPv6，请填写 IPv4 或主机名";
            return false;
        }
        if (route.targetPort < 1 || route.targetPort > 65535) {
            error = position + L"的目标端口必须是 1-65535";
            return false;
        }
        if (IsLoopbackHost(targetHost) && route.listenPort == route.targetPort) {
            error = position + L"的监听端口与目标端口相同，会造成回环";
            return false;
        }
    }

    return true;
}

bool LoadConfig(const std::wstring& path, AppConfig& config, std::wstring& error)
{
    error.clear();
    std::string text;
    if (!ReadFileUtf8(path, text, error)) {
        return false;
    }

    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF) {
        text.erase(0, 3);
    }

    mini_json::Value root;
    std::string parseError;
    if (!mini_json::Parse(text, root, parseError)) {
        std::wstring wideError = Utf8ToWide(parseError);
        if (wideError.empty()) {
            wideError = L"JSON 语法错误";
        }
        error = L"配置文件不是合法 JSON：" + wideError;
        return false;
    }

    if (root.type != mini_json::Type::Object) {
        error = L"配置文件顶层必须是 JSON 对象";
        return false;
    }

    for (const auto& entry : root.object) {
        if (!AllowedKey(entry.first, {"bind", "allow", "quiet", "autoStart", "routes"})) {
            error = L"顶层存在无法识别的字段“" + Utf8ToWide(entry.first) + L"”";
            return false;
        }
    }

    AppConfig parsed;
    if (const mini_json::Value* bind = root.Find("bind")) {
        if (!ReadWideString(*bind, L"bind", parsed.bindAddress, error)) {
            return false;
        }
        parsed.bindAddress = Trim(parsed.bindAddress);
    }
    if (const mini_json::Value* allow = root.Find("allow")) {
        if (allow->type != mini_json::Type::Array) {
            error = L"allow 必须是字符串数组";
            return false;
        }
        for (const mini_json::Value& item : allow->array) {
            std::wstring entry;
            if (!ReadWideString(item, L"allow 中的元素", entry, error)) {
                return false;
            }
            parsed.allow.push_back(entry);
        }
    }
    if (const mini_json::Value* quiet = root.Find("quiet")) {
        if (quiet->type != mini_json::Type::Bool) {
            error = L"quiet 必须是 true 或 false";
            return false;
        }
        parsed.quiet = quiet->boolean;
    }
    if (const mini_json::Value* autoStart = root.Find("autoStart")) {
        if (autoStart->type != mini_json::Type::Bool) {
            error = L"autoStart 必须是 true 或 false";
            return false;
        }
        parsed.autoStart = autoStart->boolean;
    }

    const mini_json::Value* routes = root.Find("routes");
    if (routes == nullptr || routes->type != mini_json::Type::Array) {
        error = L"routes 必须是数组";
        return false;
    }
    if (routes->array.empty()) {
        error = L"routes 至少需要一条端口映射";
        return false;
    }

    for (size_t index = 0; index < routes->array.size(); ++index) {
        const mini_json::Value& item = routes->array[index];
        const std::wstring position = FormatString(L"第 %zu 条映射", index + 1);
        if (item.type != mini_json::Type::Object) {
            error = position + L"必须是对象";
            return false;
        }
        for (const auto& field : item.object) {
            if (!AllowedKey(field.first, {"listen", "target", "targetHost", "targetPort", "note"})) {
                error = position + L"存在无法识别的字段“" + Utf8ToWide(field.first) + L"”";
                return false;
            }
        }

        RouteConfig route;
        const mini_json::Value* listen = item.Find("listen");
        if (listen == nullptr || !ReadPort(*listen, L"listen", route.listenPort, error)) {
            if (listen == nullptr) {
                error = position + L"缺少 listen";
            }
            return false;
        }

        const mini_json::Value* target = item.Find("target");
        const mini_json::Value* targetPort = item.Find("targetPort");
        if (targetPort != nullptr) {
            if (!ReadPort(*targetPort, L"targetPort", route.targetPort, error)) {
                return false;
            }
        } else if (target != nullptr) {
            if (!ReadPort(*target, L"target", route.targetPort, error)) {
                return false;
            }
        } else {
            error = position + L"缺少 target 或 targetPort";
            return false;
        }

        if (target != nullptr && targetPort != nullptr) {
            int legacyPort = 0;
            if (!target->AsInt(legacyPort)) {
                error = position + L"的 target 必须是整数";
                return false;
            }
            if (legacyPort != route.targetPort) {
                error = position + L"的 target 与 targetPort 不一致";
                return false;
            }
        }

        if (const mini_json::Value* host = item.Find("targetHost")) {
            if (!ReadWideString(*host, L"targetHost", route.targetHost, error)) {
                return false;
            }
        }
        route.targetHost = Trim(route.targetHost);
        if (const mini_json::Value* note = item.Find("note")) {
            if (!ReadWideString(*note, L"note", route.note, error)) {
                return false;
            }
        }
        parsed.routes.push_back(std::move(route));
    }

    if (!ValidateConfig(parsed, error)) {
        return false;
    }
    config = std::move(parsed);
    return true;
}

bool SaveConfig(const std::wstring& path, const AppConfig& config, std::wstring& error)
{
    error.clear();
    if (!ValidateConfig(config, error)) {
        return false;
    }

    auto quoteWide = [&](const std::wstring& value, std::string& output) {
        const std::string utf8 = WideToUtf8(value);
        if (!value.empty() && utf8.empty()) {
            error = L"配置中包含无法转换为 UTF-8 的字符";
            return false;
        }
        output = mini_json::Quote(utf8);
        return true;
    };

    std::ostringstream out;
    out << "{\r\n";
    std::string quoted;
    if (!quoteWide(Trim(config.bindAddress), quoted)) {
        return false;
    }
    out << "  \"bind\": " << quoted << ",\r\n";

    out << "  \"allow\": [";
    if (!config.allow.empty()) {
        out << "\r\n";
        for (size_t i = 0; i < config.allow.size(); ++i) {
            if (!quoteWide(config.allow[i], quoted)) {
                return false;
            }
            out << "    " << quoted << (i + 1 < config.allow.size() ? "," : "") << "\r\n";
        }
        out << "  ";
    }
    out << "],\r\n";

    out << "  \"quiet\": " << (config.quiet ? "true" : "false") << ",\r\n";
    out << "  \"autoStart\": " << (config.autoStart ? "true" : "false") << ",\r\n";
    out << "  \"routes\": [\r\n";
    for (size_t i = 0; i < config.routes.size(); ++i) {
        const RouteConfig& route = config.routes[i];
        std::string hostQuoted;
        std::string noteQuoted;
        if (!quoteWide(Trim(route.targetHost), hostQuoted) || !quoteWide(route.note, noteQuoted)) {
            return false;
        }
        out << "    { \"listen\": " << route.listenPort
            << ", \"targetHost\": " << hostQuoted
            << ", \"targetPort\": " << route.targetPort
            << ", \"note\": " << noteQuoted << " }"
            << (i + 1 < config.routes.size() ? "," : "") << "\r\n";
    }
    out << "  ]\r\n";
    out << "}\r\n";

    return WriteFileUtf8Atomic(path, out.str(), error);
}

AppConfig DefaultConfig()
{
    AppConfig config;
    config.bindAddress = L"0.0.0.0";
    config.allow.clear();
    config.quiet = false;
    config.autoStart = true;

    RouteConfig route;
    route.listenPort = 17899;
    route.targetHost = L"127.0.0.1";
    route.targetPort = 53683;
    route.note = L"默认映射";
    config.routes.push_back(route);
    return config;
}

std::wstring ResolveConfigPath(const std::wstring& commandLineOverride)
{
    if (!commandLineOverride.empty()) {
        return AbsolutePath(commandLineOverride);
    }

    const std::wstring exeDirectory = GetExeDirectory();
    const std::wstring fileName = L"proxy.config.json";

    std::vector<std::wstring> candidates;
    candidates.push_back(JoinPath(exeDirectory, fileName));

    const std::wstring parent = ParentDirectory(exeDirectory);
    if (!parent.empty()) {
        candidates.push_back(JoinPath(parent, fileName));
        const std::wstring grandParent = ParentDirectory(parent);
        if (!grandParent.empty()) {
            candidates.push_back(JoinPath(grandParent, fileName));
        }
    }

    wchar_t currentDirectory[MAX_PATH]{};
    if (GetCurrentDirectoryW(MAX_PATH, currentDirectory) > 0) {
        candidates.push_back(JoinPath(currentDirectory, fileName));
    }

    for (const std::wstring& candidate : candidates) {
        if (FileExists(candidate)) {
            return candidate;
        }
    }
    return candidates.front();
}
