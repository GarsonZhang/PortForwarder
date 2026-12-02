#include "util.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cwctype>
#include <vector>

std::wstring Utf8ToWide(const std::string& text)
{
    if (text.empty()) {
        return {};
    }

    const int length = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (length <= 0) {
        return {};
    }

    std::wstring result(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), result.data(), length);
    return result;
}

std::string WideToUtf8(const std::wstring& text)
{
    if (text.empty()) {
        return {};
    }

    const int length = WideCharToMultiByte(
        CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (length <= 0) {
        return {};
    }

    std::string result(static_cast<size_t>(length), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), length, nullptr, nullptr);
    return result;
}

std::wstring FormatString(const wchar_t* format, ...)
{
    va_list args;
    va_start(args, format);

    va_list countArgs;
    va_copy(countArgs, args);
    const int needed = _vscwprintf(format, countArgs);
    va_end(countArgs);

    if (needed < 0) {
        va_end(args);
        return {};
    }

    std::vector<wchar_t> buffer(static_cast<size_t>(needed) + 1, L'\0');
    _vsnwprintf_s(buffer.data(), buffer.size(), _TRUNCATE, format, args);
    va_end(args);
    return std::wstring(buffer.data(), static_cast<size_t>(needed));
}

std::wstring Win32ErrorText(DWORD error)
{
    wchar_t* buffer = nullptr;
    const DWORD length = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr,
        error,
        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<wchar_t*>(&buffer),
        0,
        nullptr);

    std::wstring message;
    if (length > 0 && buffer != nullptr) {
        message.assign(buffer, length);
        LocalFree(buffer);
    } else {
        message = FormatString(L"错误码 %lu", static_cast<unsigned long>(error));
    }
    return Trim(message);
}

std::wstring Trim(const std::wstring& text)
{
    size_t begin = 0;
    while (begin < text.size() && iswspace(text[begin]) != 0) {
        ++begin;
    }

    size_t end = text.size();
    while (end > begin && iswspace(text[end - 1]) != 0) {
        --end;
    }
    return text.substr(begin, end - begin);
}

std::wstring ToLower(std::wstring text)
{
    for (wchar_t& ch : text) {
        ch = static_cast<wchar_t>(towlower(ch));
    }
    return text;
}

std::wstring GetExeDirectory()
{
    std::vector<wchar_t> buffer(512);
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0) {
            return L".";
        }
        if (length < buffer.size()) {
            std::wstring path(buffer.data(), length);
            const size_t slash = path.find_last_of(L"\\/");
            return slash == std::wstring::npos ? L"." : path.substr(0, slash);
        }
        buffer.resize(buffer.size() * 2);
    }
}

std::wstring JoinPath(const std::wstring& directory, const std::wstring& name)
{
    if (directory.empty()) {
        return name;
    }
    if (directory.back() == L'\\' || directory.back() == L'/') {
        return directory + name;
    }
    return directory + L"\\" + name;
}

std::wstring TimestampNow()
{
    SYSTEMTIME localTime{};
    GetLocalTime(&localTime);
    return FormatString(
        L"%02u:%02u:%02u", localTime.wHour, localTime.wMinute, localTime.wSecond);
}

std::wstring FormatBytes(uint64_t bytes)
{
    constexpr double kb = 1024.0;
    constexpr double mb = kb * 1024.0;
    constexpr double gb = mb * 1024.0;

    wchar_t buffer[64]{};
    if (bytes >= static_cast<uint64_t>(gb)) {
        swprintf_s(buffer, L"%.1f GB", static_cast<double>(bytes) / gb);
    } else if (bytes >= static_cast<uint64_t>(mb)) {
        swprintf_s(buffer, L"%.1f MB", static_cast<double>(bytes) / mb);
    } else if (bytes >= static_cast<uint64_t>(kb)) {
        swprintf_s(buffer, L"%.1f KB", static_cast<double>(bytes) / kb);
    } else {
        swprintf_s(buffer, L"%llu B", static_cast<unsigned long long>(bytes));
    }
    return buffer;
}

bool ReadFileUtf8(const std::wstring& path, std::string& content, std::wstring& error)
{
    content.clear();
    HANDLE file = CreateFileW(
        path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        error = FormatString(L"无法读取文件：%s", Win32ErrorText(GetLastError()).c_str());
        return false;
    }

    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size)) {
        error = FormatString(L"无法获取文件大小：%s", Win32ErrorText(GetLastError()).c_str());
        CloseHandle(file);
        return false;
    }

    constexpr LONGLONG maxConfigSize = 64LL * 1024 * 1024;
    if (size.QuadPart < 0 || size.QuadPart > maxConfigSize) {
        error = L"配置文件过大或大小无效";
        CloseHandle(file);
        return false;
    }

    content.resize(static_cast<size_t>(size.QuadPart));
    size_t offset = 0;
    while (offset < content.size()) {
        const DWORD chunk = static_cast<DWORD>(
            (std::min)(static_cast<size_t>(1U << 20), content.size() - offset));
        DWORD read = 0;
        if (!ReadFile(file, content.data() + offset, chunk, &read, nullptr)) {
            error = FormatString(L"读取文件失败：%s", Win32ErrorText(GetLastError()).c_str());
            CloseHandle(file);
            return false;
        }
        if (read == 0) {
            break;
        }
        offset += read;
    }
    content.resize(offset);
    CloseHandle(file);
    return true;
}

bool WriteFileUtf8Atomic(const std::wstring& path, const std::string& content, std::wstring& error)
{
    const std::wstring tempPath = path + L".tmp";
    HANDLE file = CreateFileW(
        tempPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        error = FormatString(L"无法写入临时文件：%s", Win32ErrorText(GetLastError()).c_str());
        return false;
    }

    size_t offset = 0;
    bool ok = true;
    while (offset < content.size()) {
        const DWORD chunk = static_cast<DWORD>(
            (std::min)(static_cast<size_t>(1U << 20), content.size() - offset));
        DWORD written = 0;
        if (!WriteFile(file, content.data() + offset, chunk, &written, nullptr)) {
            error = FormatString(L"写入文件失败：%s", Win32ErrorText(GetLastError()).c_str());
            ok = false;
            break;
        }
        if (written == 0) {
            error = L"写入文件失败：磁盘未写入任何数据";
            ok = false;
            break;
        }
        offset += written;
    }

    if (ok) {
        FlushFileBuffers(file);
    }
    CloseHandle(file);

    if (!ok) {
        DeleteFileW(tempPath.c_str());
        return false;
    }

    if (!MoveFileExW(tempPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        error = FormatString(L"无法替换配置文件：%s", Win32ErrorText(GetLastError()).c_str());
        DeleteFileW(tempPath.c_str());
        return false;
    }
    return true;
}
