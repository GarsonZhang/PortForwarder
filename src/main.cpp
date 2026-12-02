#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>

#include <string>

#include "config.h"
#include "main_window.h"

namespace {

std::wstring ReadConfigOverride()
{
    int argumentCount = 0;
    LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &argumentCount);
    if (arguments == nullptr) {
        return {};
    }

    std::wstring configPath;
    for (int i = 1; i + 1 < argumentCount; ++i) {
        if (wcscmp(arguments[i], L"--config") == 0) {
            configPath = arguments[i + 1];
            break;
        }
    }
    LocalFree(arguments);
    return configPath;
}

void EnablePerMonitorDpi()
{
    using SetDpiAwarenessContextFn = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32 == nullptr) {
        return;
    }
    const auto function = reinterpret_cast<SetDpiAwarenessContextFn>(
        GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
    if (function != nullptr) {
        function(reinterpret_cast<DPI_AWARENESS_CONTEXT>(-4)); // PerMonitorV2
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int)
{
    EnablePerMonitorDpi();

    INITCOMMONCONTROLSEX commonControls{};
    commonControls.dwSize = sizeof(commonControls);
    commonControls.dwICC = ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES | ICC_BAR_CLASSES;
    InitCommonControlsEx(&commonControls);

    if (!MainWindow::RegisterWindowClass(instance)) {
        MessageBoxW(nullptr, L"无法注册主窗口类。", L"端口转发", MB_OK | MB_ICONERROR);
        return 1;
    }

    HANDLE instanceMutex = CreateMutexW(
        nullptr, TRUE, L"Local\\NativePortForwarder_1.0_SingleInstance");
    const bool alreadyRunning = instanceMutex != nullptr && GetLastError() == ERROR_ALREADY_EXISTS;
    if (alreadyRunning) {
        HWND existing = FindWindowW(kWindowClassName, nullptr);
        if (existing != nullptr) {
            PostMessageW(existing, kMessageShowWindow, 0, 0);
        }
        CloseHandle(instanceMutex);
        return 0;
    }

    const std::wstring configPath = ResolveConfigPath(ReadConfigOverride());

    MainWindow window;
    if (!window.Create(instance, configPath)) {
        MessageBoxW(nullptr, L"无法创建主窗口。", L"端口转发", MB_OK | MB_ICONERROR);
        if (instanceMutex != nullptr) {
            CloseHandle(instanceMutex);
        }
        return 1;
    }

    ShowWindow(window.Handle(), SW_SHOW);
    UpdateWindow(window.Handle());

    MSG message{};
    int result = 0;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    result = static_cast<int>(message.wParam);

    if (instanceMutex != nullptr) {
        CloseHandle(instanceMutex);
    }
    return result;
}
