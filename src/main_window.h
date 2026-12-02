#pragma once

#include <windows.h>
#include <shellapi.h>

#include <string>

#include "config.h"
#include "forwarder.h"

constexpr wchar_t kWindowClassName[] = L"NativePortForwarderMainWindow";
constexpr UINT kMessageShowWindow = WM_APP + 3;

class MainWindow {
public:
    MainWindow();
    ~MainWindow();

    MainWindow(const MainWindow&) = delete;
    MainWindow& operator=(const MainWindow&) = delete;

    static bool RegisterWindowClass(HINSTANCE instance);

    bool Create(HINSTANCE instance, const std::wstring& configPath);
    HWND Handle() const { return hwnd_; }

private:
    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);

    bool OnCreate();
    void OnDestroy();
    void CreateControls();
    void CreateFonts();
    void DeleteFonts();
    void ApplyFonts();
    void Layout();
    void Paint(HDC dc, const RECT& client);
    void PaintHeader(HDC dc, const RECT& client);

    void OnCommand(WORD id, WORD notificationCode, HWND control);
    LRESULT OnNotify(LPARAM lParam);
    void OnTimer();
    void OnTray(LPARAM event);
    void OnDpiChanged(WPARAM wParam, LPARAM lParam);
    void ShowTrayMenu();
    void AddTrayIcon();
    void RemoveTrayIcon();
    void UpdateTray();
    void ShowBalloon(const wchar_t* title, const wchar_t* text);

    void LoadUiFromConfig();
    void SyncConfigFromUi();
    bool SaveCurrentConfig(bool showErrors);
    bool StartForwarding();
    void StopForwarding();
    void ShowRouteDialog(bool add);
    int SelectedRouteIndex() const;
    void DeleteSelectedRoute();
    void RebuildRouteList(int selectedIndex = -1);
    void UpdateRouteStatuses();
    void UpdateRouteButtons();
    void SetControlsEnabled(bool enabled);
    void UpdateUiState();
    void SetDirty(bool dirty);
    void UpdateWindowTitle();
    void RefreshStatuses();
    void AppendLog(const std::wstring& message);
    void ShowMainWindow();
    void RequestExit();
    void CenterDialog(HWND dialog) const;
    HICON CreateStatusIcon(COLORREF color) const;

    int Scale(int value) const;
    int Dpi() const { return dpi_; }

    HINSTANCE instance_ = nullptr;
    HWND hwnd_ = nullptr;

    HWND startButton_ = nullptr;
    HWND stopButton_ = nullptr;
    HWND saveButton_ = nullptr;
    HWND openConfigButton_ = nullptr;
    HWND toolbarHint_ = nullptr;

    HWND settingsGroup_ = nullptr;
    HWND bindLabel_ = nullptr;
    HWND bindEdit_ = nullptr;
    HWND allowLabel_ = nullptr;
    HWND allowEdit_ = nullptr;
    HWND quietCheck_ = nullptr;
    HWND autoStartCheck_ = nullptr;
    HWND allowHint_ = nullptr;

    HWND routesGroup_ = nullptr;
    HWND routeList_ = nullptr;
    HWND addButton_ = nullptr;
    HWND editButton_ = nullptr;
    HWND deleteButton_ = nullptr;

    HWND logGroup_ = nullptr;
    HWND logEdit_ = nullptr;
    HWND footer_ = nullptr;

    HFONT normalFont_ = nullptr;
    HFONT boldFont_ = nullptr;
    HFONT titleFont_ = nullptr;
    HFONT subtitleFont_ = nullptr;
    HFONT monoFont_ = nullptr;
    HFONT smallFont_ = nullptr;

    HBRUSH backgroundBrush_ = nullptr;
    HBRUSH headerBrush_ = nullptr;
    HBRUSH whiteBrush_ = nullptr;
    HBRUSH accentBrush_ = nullptr;
    HBRUSH pillBrush_ = nullptr;
    HBRUSH greenBrush_ = nullptr;
    HBRUSH redBrush_ = nullptr;
    HBRUSH amberBrush_ = nullptr;

    HICON iconRunning_ = nullptr;
    HICON iconStopped_ = nullptr;
    HICON iconPartial_ = nullptr;

    NOTIFYICONDATAW tray_{};
    bool trayAdded_ = false;
    bool firstTrayHintShown_ = false;

    int dpi_ = 96;
    bool running_ = false;
    bool dirty_ = false;
    bool loadingUi_ = false;
    bool exiting_ = false;

    std::wstring configPath_;
    std::wstring lastWindowTitle_;
    std::wstring pendingConfigError_;
    AppConfig config_;
    Forwarder forwarder_;
};
