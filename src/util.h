#pragma once

#include <windows.h>

#include <cstdint>
#include <string>

// UTF-8 与 UTF-16 互转。输入非法时返回空字符串，调用方负责报错。
std::wstring Utf8ToWide(const std::string& text);
std::string WideToUtf8(const std::wstring& text);

std::wstring FormatString(const wchar_t* format, ...);
std::wstring Win32ErrorText(DWORD error);
std::wstring Trim(const std::wstring& text);
std::wstring ToLower(std::wstring text);
std::wstring GetExeDirectory();
std::wstring JoinPath(const std::wstring& directory, const std::wstring& name);
std::wstring TimestampNow();
std::wstring FormatBytes(uint64_t bytes);

bool ReadFileUtf8(const std::wstring& path, std::string& content, std::wstring& error);
bool WriteFileUtf8Atomic(const std::wstring& path, const std::string& content, std::wstring& error);
