#include "main_window.h"

#include <commctrl.h>
#include <shellapi.h>
#include <uxtheme.h>
#include <windowsx.h>

#include <algorithm>
#include <cwchar>
#include <cwctype>
#include <map>
#include <set>
#include <utility>
#include <vector>

#include "resource.h"
#include "util.h"

namespace {

constexpr UINT kMessageTray = WM_APP + 1;
constexpr UINT kMessageLog = WM_APP + 2;
constexpr UINT kMessageStart = WM_APP + 4;
constexpr UINT kMessageExit = WM_APP + 5;
constexpr UINT kMessageConfigError = WM_APP + 6;

constexpr int kHeaderHeight = 104;
constexpr int kMargin = 20;
constexpr int kLogMinHeight = 110;
constexpr int kLogMaxHeight = 170;

constexpr COLORREF kBackground = RGB(244, 246, 250);
constexpr COLORREF kHeader = RGB(15, 23, 42);
constexpr COLORREF kAccent = RGB(59, 130, 246);
constexpr COLORREF kPill = RGB(30, 41, 59);
constexpr COLORREF kText = RGB(15, 23, 42);
constexpr COLORREF kMuted = RGB(100, 116, 139);
constexpr COLORREF kGreen = RGB(34, 197, 94);
constexpr COLORREF kRed = RGB(239, 68, 68);
constexpr COLORREF kAmber = RGB(245, 158, 11);

enum : WORD {
    IDC_START = 2001,
    IDC_STOP,
    IDC_SAVE,
    IDC_OPEN_CONFIG,
    IDC_TOOLBAR_HINT,
    IDC_SETTINGS_GROUP,
    IDC_BIND_LABEL,
    IDC_BIND,
    IDC_ALLOW_LABEL,
    IDC_ALLOW,
    IDC_QUIET,
    IDC_AUTOSTART,
    IDC_ALLOW_HINT,
    IDC_ROUTES_GROUP,
    IDC_ROUTE_LIST,
    IDC_ADD,
    IDC_EDIT,
    IDC_DELETE,
    IDC_LOG_GROUP,
    IDC_LOG,
    IDC_FOOTER,
};

enum : UINT {
    ID_TRAY_SHOW = 3001,
    ID_TRAY_TOGGLE,
    ID_TRAY_EXIT,
};

std::wstring ControlText(HWND control)
{
    const int length = GetWindowTextLengthW(control);
    if (length <= 0) {
        return {};
    }
    std::vector<wchar_t> buffer(static_cast<size_t>(length) + 1, L'\0');
    GetWindowTextW(control, buffer.data(), length + 1);
    return buffer.data();
}

std::wstring DialogItemText(HWND dialog, int id)
{
    wchar_t buffer[512]{};
    const int length = GetDlgItemTextW(dialog, id, buffer, 512);
    return std::wstring(buffer, static_cast<size_t>(length > 0 ? length : 0));
}

void SetControlText(HWND control, const std::wstring& text)
{
    SetWindowTextW(control, text.c_str());
}

bool ContainsWhitespace(const std::wstring& text)
{
    for (const wchar_t ch : text) {
        if (iswspace(ch) != 0) {
            return true;
        }
    }
    return false;
}

bool ParsePortText(const std::wstring& text, int& port)
{
    const std::wstring trimmed = Trim(text);
    if (trimmed.empty()) {
        return false;
    }
    wchar_t* end = nullptr;
    const long value = wcstol(trimmed.c_str(), &end, 10);
    if (end == trimmed.c_str() || *end != L'\0' || value < 1 || value > 65535) {
        return false;
    }
    port = static_cast<int>(value);
    return true;
}

std::vector<std::wstring> SplitAllowList(const std::wstring& text)
{
    std::wstring normalized = text;
    std::replace(normalized.begin(), normalized.end(), L'，', L',');
    std::replace(normalized.begin(), normalized.end(), L'；', L',');
    std::replace(normalized.begin(), normalized.end(), L';', L',');

    std::vector<std::wstring> result;
    size_t start = 0;
    while (start <= normalized.size()) {
        const size_t comma = normalized.find(L',', start);
        const std::wstring item = Trim(normalized.substr(
            start, comma == std::wstring::npos ? std::wstring::npos : comma - start));
        if (!item.empty()) {
            result.push_back(item);
        }
        if (comma == std::wstring::npos) {
            break;
        }
        start = comma + 1;
    }
    return result;
}

std::wstring JoinAllowList(const std::vector<std::wstring>& items)
{
    std::wstring result;
    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0) {
            result += L", ";
        }
        result += items[i];
    }
    return result;
}

void CenterDialogOnParent(HWND dialog)
{
    HWND parent = GetParent(dialog);
    if (parent == nullptr) {
        return;
    }
    RECT parentRect{};
    RECT dialogRect{};
    GetWindowRect(parent, &parentRect);
    GetWindowRect(dialog, &dialogRect);
    const int width = dialogRect.right - dialogRect.left;
    const int height = dialogRect.bottom - dialogRect.top;
    const int x = parentRect.left + ((parentRect.right - parentRect.left) - width) / 2;
    const int y = parentRect.top + ((parentRect.bottom - parentRect.top) - height) / 2;
    SetWindowPos(dialog, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

struct RouteDialogContext {
    RouteConfig route;
    std::vector<RouteConfig> existing;
    bool adding = false;
};

// 标准 GroupBox 的背景是透明的，窗口缩放后会在内部残留旧像素。
// 子类化后强制用主背景色擦除，避免出现重影。
LRESULT CALLBACK GroupBoxSubclassProc(
    HWND hwnd,
    UINT message,
    WPARAM wParam,
    LPARAM lParam,
    UINT_PTR,
    DWORD_PTR referenceData)
{
    if (message == WM_ERASEBKGND) {
        HDC dc = reinterpret_cast<HDC>(wParam);
        RECT client{};
        GetClientRect(hwnd, &client);
        FillRect(dc, &client, reinterpret_cast<HBRUSH>(referenceData));
        return 1;
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

INT_PTR CALLBACK RouteDialogProc(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam)
{
    auto* context = reinterpret_cast<RouteDialogContext*>(
        GetWindowLongPtrW(dialog, DWLP_USER));

    switch (message) {
    case WM_INITDIALOG: {
        context = reinterpret_cast<RouteDialogContext*>(lParam);
        SetWindowLongPtrW(dialog, DWLP_USER, reinterpret_cast<LONG_PTR>(context));
        SetWindowTextW(dialog, context->adding ? L"添加端口映射" : L"编辑端口映射");
        SetDlgItemTextW(dialog, IDC_ROUTE_NOTE, context->route.note.c_str());
        SetDlgItemInt(dialog, IDC_ROUTE_LISTEN, static_cast<UINT>(context->route.listenPort), FALSE);
        SetDlgItemTextW(dialog, IDC_ROUTE_HOST, context->route.targetHost.c_str());
        SetDlgItemInt(dialog, IDC_ROUTE_TARGET, static_cast<UINT>(context->route.targetPort), FALSE);
        CenterDialogOnParent(dialog);
        SetFocus(GetDlgItem(dialog, IDC_ROUTE_NOTE));
        return FALSE;
    }
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDOK: {
            if (context == nullptr) {
                EndDialog(dialog, IDCANCEL);
                return TRUE;
            }

            const std::wstring listenText = DialogItemText(dialog, IDC_ROUTE_LISTEN);
            const std::wstring hostText = Trim(DialogItemText(dialog, IDC_ROUTE_HOST));
            const std::wstring targetText = DialogItemText(dialog, IDC_ROUTE_TARGET);
            const std::wstring noteText = DialogItemText(dialog, IDC_ROUTE_NOTE);

            int listenPort = 0;
            if (!ParsePortText(listenText, listenPort)) {
                MessageBoxW(dialog, L"监听端口必须是 1-65535 的整数。", L"输入有误", MB_OK | MB_ICONWARNING);
                SetFocus(GetDlgItem(dialog, IDC_ROUTE_LISTEN));
                return TRUE;
            }

            int targetPort = 0;
            if (!ParsePortText(targetText, targetPort)) {
                MessageBoxW(dialog, L"目标端口必须是 1-65535 的整数。", L"输入有误", MB_OK | MB_ICONWARNING);
                SetFocus(GetDlgItem(dialog, IDC_ROUTE_TARGET));
                return TRUE;
            }

            if (hostText.empty() || ContainsWhitespace(hostText) ||
                hostText.find(L'/') != std::wstring::npos) {
                MessageBoxW(dialog, L"目标地址不能为空，也不能包含空格或斜杠。", L"输入有误", MB_OK | MB_ICONWARNING);
                SetFocus(GetDlgItem(dialog, IDC_ROUTE_HOST));
                return TRUE;
            }
            if (hostText.find(L':') != std::wstring::npos) {
                MessageBoxW(dialog, L"目标地址暂不支持 IPv6，请填写 IPv4 或主机名。", L"输入有误", MB_OK | MB_ICONWARNING);
                SetFocus(GetDlgItem(dialog, IDC_ROUTE_HOST));
                return TRUE;
            }

            for (const RouteConfig& existing : context->existing) {
                if (existing.listenPort == listenPort) {
                    MessageBoxW(
                        dialog,
                        L"这个监听端口已经被另一条映射占用，请换一个。",
                        L"端口重复",
                        MB_OK | MB_ICONWARNING);
                    SetFocus(GetDlgItem(dialog, IDC_ROUTE_LISTEN));
                    return TRUE;
                }
            }

            if (IsLoopbackHost(hostText) && listenPort == targetPort) {
                MessageBoxW(
                    dialog,
                    L"监听端口和目标端口相同会造成回环，请修改其中一个。",
                    L"输入有误",
                    MB_OK | MB_ICONWARNING);
                SetFocus(GetDlgItem(dialog, IDC_ROUTE_LISTEN));
                return TRUE;
            }

            context->route.note = Trim(noteText);
            context->route.listenPort = listenPort;
            context->route.targetHost = hostText;
            context->route.targetPort = targetPort;
            EndDialog(dialog, IDOK);
            return TRUE;
        }
        case IDCANCEL:
            EndDialog(dialog, IDCANCEL);
            return TRUE;
        default:
            break;
        }
        break;
    case WM_CLOSE:
        EndDialog(dialog, IDCANCEL);
        return TRUE;
    default:
        break;
    }
    return FALSE;
}

} // namespace

MainWindow::MainWindow() = default;

MainWindow::~MainWindow() = default;

bool MainWindow::RegisterWindowClass(HINSTANCE instance)
{
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.style = CS_HREDRAW | CS_VREDRAW;
    windowClass.lpfnWndProc = WindowProc;
    windowClass.hInstance = instance;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.lpszClassName = kWindowClassName;

    if (RegisterClassExW(&windowClass) != 0) {
        return true;
    }
    return GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

bool MainWindow::Create(HINSTANCE instance, const std::wstring& configPath)
{
    instance_ = instance;
    configPath_ = configPath;

    UINT systemDpi = GetDpiForSystem();
    if (systemDpi == 0) {
        systemDpi = 96;
    }
    RECT initialRect{0, 0, MulDiv(1000, systemDpi, 96), MulDiv(760, systemDpi, 96)};
    AdjustWindowRectEx(&initialRect, WS_OVERLAPPEDWINDOW, FALSE, 0);

    hwnd_ = CreateWindowExW(
        0,
        kWindowClassName,
        L"端口转发",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        initialRect.right - initialRect.left,
        initialRect.bottom - initialRect.top,
        nullptr,
        nullptr,
        instance,
        this);
    return hwnd_ != nullptr;
}

LRESULT CALLBACK MainWindow::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    MainWindow* self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* createStruct = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<MainWindow*>(createStruct->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        if (self != nullptr) {
            self->hwnd_ = hwnd;
        }
    }
    if (self != nullptr) {
        return self->HandleMessage(message, wParam, lParam);
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT MainWindow::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message) {
    case WM_CREATE:
        return OnCreate() ? 0 : -1;
    case WM_SIZE:
        Layout();
        return 0;
    case WM_DPICHANGED:
        OnDpiChanged(wParam, lParam);
        return 0;
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
        info->ptMinTrackSize.x = Scale(900);
        info->ptMinTrackSize.y = Scale(640);
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(hwnd_, &paint);
        RECT client{};
        GetClientRect(hwnd_, &client);
        Paint(dc, client);
        EndPaint(hwnd_, &paint);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        const int id = GetDlgCtrlID(reinterpret_cast<HWND>(lParam));
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, (id == IDC_FOOTER || id == IDC_TOOLBAR_HINT || id == IDC_ALLOW_HINT)
                             ? kMuted
                             : kText);
        return reinterpret_cast<LRESULT>(backgroundBrush_);
    }
    case WM_CTLCOLORBTN: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetBkMode(dc, OPAQUE);
        SetBkColor(dc, kBackground);
        SetTextColor(dc, kText);
        return reinterpret_cast<LRESULT>(backgroundBrush_);
    }
    case WM_CTLCOLOREDIT: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetTextColor(dc, kText);
        SetBkColor(dc, RGB(255, 255, 255));
        return reinterpret_cast<LRESULT>(whiteBrush_);
    }
    case WM_COMMAND:
        OnCommand(LOWORD(wParam), HIWORD(wParam), reinterpret_cast<HWND>(lParam));
        return 0;
    case WM_NOTIFY:
        return OnNotify(lParam);
    case WM_TIMER:
        OnTimer();
        return 0;
    case WM_CLOSE:
        if (exiting_) {
            DestroyWindow(hwnd_);
        } else {
            ShowWindow(hwnd_, SW_HIDE);
            if (!firstTrayHintShown_) {
                firstTrayHintShown_ = true;
                ShowBalloon(L"端口转发仍在托盘运行", L"双击右下角托盘图标可重新打开窗口。");
            }
        }
        return 0;
    case WM_DESTROY:
        OnDestroy();
        return 0;
    case kMessageTray:
        OnTray(lParam);
        return 0;
    case kMessageLog: {
        auto* text = reinterpret_cast<std::wstring*>(lParam);
        if (text != nullptr) {
            AppendLog(*text);
            delete text;
        }
        return 0;
    }
    case kMessageShowWindow:
        ShowMainWindow();
        return 0;
    case kMessageStart:
        if (config_.autoStart && !running_) {
            StartForwarding();
        }
        return 0;
    case kMessageExit:
        RequestExit();
        return 0;
    case kMessageConfigError:
        if (!pendingConfigError_.empty()) {
            MessageBoxW(hwnd_, pendingConfigError_.c_str(), L"配置加载失败", MB_OK | MB_ICONERROR);
            pendingConfigError_.clear();
        }
        return 0;
    case WM_QUERYENDSESSION:
        return TRUE;
    case WM_ENDSESSION:
        if (wParam != 0) {
            exiting_ = true;
            RemoveTrayIcon();
            forwarder_.Stop();
            DestroyWindow(hwnd_);
        }
        return 0;
    default:
        return DefWindowProcW(hwnd_, message, wParam, lParam);
    }
}

bool MainWindow::OnCreate()
{
    dpi_ = GetDpiForWindow(hwnd_);
    if (dpi_ == 0) {
        dpi_ = 96;
    }

    CreateFonts();

    backgroundBrush_ = CreateSolidBrush(kBackground);
    headerBrush_ = CreateSolidBrush(kHeader);
    whiteBrush_ = CreateSolidBrush(RGB(255, 255, 255));
    accentBrush_ = CreateSolidBrush(kAccent);
    pillBrush_ = CreateSolidBrush(kPill);
    greenBrush_ = CreateSolidBrush(kGreen);
    redBrush_ = CreateSolidBrush(kRed);
    amberBrush_ = CreateSolidBrush(kAmber);

    CreateControls();
    ApplyFonts();

    iconRunning_ = CreateStatusIcon(kGreen);
    iconStopped_ = CreateStatusIcon(kRed);
    iconPartial_ = CreateStatusIcon(kAmber);
    if (iconStopped_ != nullptr) {
        SendMessageW(hwnd_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(iconStopped_));
        SendMessageW(hwnd_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(iconStopped_));
    }

    forwarder_.SetLogCallback([this](const std::wstring& message) {
        auto* copy = new std::wstring(message);
        if (!PostMessageW(hwnd_, kMessageLog, 0, reinterpret_cast<LPARAM>(copy))) {
            delete copy;
        }
    });

    bool loadOk = true;
    std::wstring loadError;
    const DWORD attributes = GetFileAttributesW(configPath_.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        config_ = DefaultConfig();
        if (!SaveConfig(configPath_, config_, loadError)) {
            loadOk = false;
            config_.autoStart = false;
            pendingConfigError_ = L"无法创建默认配置文件：" + loadError;
        }
        AppendLog(L"未找到配置文件，已生成默认配置");
    } else if (!LoadConfig(configPath_, config_, loadError)) {
        loadOk = false;
        config_ = DefaultConfig();
        config_.autoStart = false;
        pendingConfigError_ = loadError;
    }

    LoadUiFromConfig();
    RebuildRouteList();

    AddTrayIcon();
    SetTimer(hwnd_, 1, 1000, nullptr);

    AppendLog(L"配置文件：" + configPath_);
    if (!loadOk) {
        AppendLog(loadError.empty() ? pendingConfigError_ : loadError);
    }

    UpdateUiState();
    SetDirty(false);
    UpdateWindowTitle();

    if (!pendingConfigError_.empty()) {
        PostMessageW(hwnd_, kMessageConfigError, 0, 0);
    }
    if (config_.autoStart && loadOk) {
        PostMessageW(hwnd_, kMessageStart, 0, 0);
    }
    return true;
}

void MainWindow::OnDestroy()
{
    KillTimer(hwnd_, 1);
    forwarder_.Stop();
    RemoveTrayIcon();

    DeleteFonts();
    if (backgroundBrush_ != nullptr) {
        DeleteObject(backgroundBrush_);
        backgroundBrush_ = nullptr;
    }
    if (headerBrush_ != nullptr) {
        DeleteObject(headerBrush_);
        headerBrush_ = nullptr;
    }
    if (whiteBrush_ != nullptr) {
        DeleteObject(whiteBrush_);
        whiteBrush_ = nullptr;
    }
    if (accentBrush_ != nullptr) {
        DeleteObject(accentBrush_);
        accentBrush_ = nullptr;
    }
    if (pillBrush_ != nullptr) {
        DeleteObject(pillBrush_);
        pillBrush_ = nullptr;
    }
    if (greenBrush_ != nullptr) {
        DeleteObject(greenBrush_);
        greenBrush_ = nullptr;
    }
    if (redBrush_ != nullptr) {
        DeleteObject(redBrush_);
        redBrush_ = nullptr;
    }
    if (amberBrush_ != nullptr) {
        DeleteObject(amberBrush_);
        amberBrush_ = nullptr;
    }
    if (iconRunning_ != nullptr) {
        DestroyIcon(iconRunning_);
        iconRunning_ = nullptr;
    }
    if (iconStopped_ != nullptr) {
        DestroyIcon(iconStopped_);
        iconStopped_ = nullptr;
    }
    if (iconPartial_ != nullptr) {
        DestroyIcon(iconPartial_);
        iconPartial_ = nullptr;
    }

    PostQuitMessage(0);
}

void MainWindow::CreateControls()
{
    auto create = [this](
                      const wchar_t* className,
                      const wchar_t* text,
                      DWORD style,
                      DWORD extendedStyle,
                      int id) -> HWND {
        return CreateWindowExW(
            extendedStyle,
            className,
            text,
            WS_CHILD | WS_VISIBLE | style,
            0,
            0,
            0,
            0,
            hwnd_,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
            instance_,
            nullptr);
    };

    startButton_ = create(L"BUTTON", L"启动转发", BS_PUSHBUTTON | WS_TABSTOP, 0, IDC_START);
    stopButton_ = create(L"BUTTON", L"停止转发", BS_PUSHBUTTON | WS_TABSTOP, 0, IDC_STOP);
    saveButton_ = create(L"BUTTON", L"保存配置", BS_PUSHBUTTON | WS_TABSTOP, 0, IDC_SAVE);
    openConfigButton_ = create(L"BUTTON", L"打开配置文件", BS_PUSHBUTTON | WS_TABSTOP, 0, IDC_OPEN_CONFIG);
    toolbarHint_ = create(L"STATIC", L"停止后可修改配置", SS_RIGHT | SS_CENTERIMAGE | SS_NOPREFIX, 0, IDC_TOOLBAR_HINT);

    settingsGroup_ = create(L"BUTTON", L"监听与访问控制", BS_GROUPBOX, 0, IDC_SETTINGS_GROUP);
    bindLabel_ = create(L"STATIC", L"监听地址", SS_LEFT | SS_NOPREFIX, 0, IDC_BIND_LABEL);
    bindEdit_ = create(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, WS_EX_CLIENTEDGE, IDC_BIND);
    allowLabel_ = create(L"STATIC", L"允许来源", SS_LEFT | SS_NOPREFIX, 0, IDC_ALLOW_LABEL);
    allowEdit_ = create(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, WS_EX_CLIENTEDGE, IDC_ALLOW);
    quietCheck_ = create(L"BUTTON", L"不记录逐条连接日志", BS_AUTOCHECKBOX | WS_TABSTOP, 0, IDC_QUIET);
    autoStartCheck_ = create(L"BUTTON", L"启动程序时自动开始转发", BS_AUTOCHECKBOX | WS_TABSTOP, 0, IDC_AUTOSTART);
    allowHint_ = create(
        L"STATIC",
        L"允许来源留空 = 不限制；支持 IPv4 / CIDR，例如 192.168.1.0/24",
        SS_LEFT | SS_NOPREFIX,
        0,
        IDC_ALLOW_HINT);

    routesGroup_ = create(L"BUTTON", L"端口映射", BS_GROUPBOX, 0, IDC_ROUTES_GROUP);
    routeList_ = create(
        WC_LISTVIEWW,
        L"",
        LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_TABSTOP,
        WS_EX_CLIENTEDGE,
        IDC_ROUTE_LIST);
    addButton_ = create(L"BUTTON", L"添加", BS_PUSHBUTTON | WS_TABSTOP, 0, IDC_ADD);
    editButton_ = create(L"BUTTON", L"编辑", BS_PUSHBUTTON | WS_TABSTOP, 0, IDC_EDIT);
    deleteButton_ = create(L"BUTTON", L"删除", BS_PUSHBUTTON | WS_TABSTOP, 0, IDC_DELETE);

    logGroup_ = create(L"BUTTON", L"运行日志", BS_GROUPBOX, 0, IDC_LOG_GROUP);
    logEdit_ = create(
        L"EDIT",
        L"",
        ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY | WS_VSCROLL | WS_TABSTOP,
        WS_EX_CLIENTEDGE,
        IDC_LOG);
    footer_ = create(
        L"STATIC",
        L"",
        SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS | SS_NOPREFIX,
        0,
        IDC_FOOTER);

    SetWindowSubclass(
        settingsGroup_,
        GroupBoxSubclassProc,
        1,
        reinterpret_cast<DWORD_PTR>(backgroundBrush_));
    SetWindowSubclass(
        routesGroup_,
        GroupBoxSubclassProc,
        2,
        reinterpret_cast<DWORD_PTR>(backgroundBrush_));
    SetWindowSubclass(
        logGroup_,
        GroupBoxSubclassProc,
        3,
        reinterpret_cast<DWORD_PTR>(backgroundBrush_));

    SetWindowTheme(routeList_, L"Explorer", nullptr);
    SetWindowTheme(logEdit_, L"Explorer", nullptr);
    SetWindowTheme(bindEdit_, L"Explorer", nullptr);
    SetWindowTheme(allowEdit_, L"Explorer", nullptr);
    SetWindowTheme(quietCheck_, L"Explorer", nullptr);
    SetWindowTheme(autoStartCheck_, L"Explorer", nullptr);

    ListView_SetExtendedListViewStyle(
        routeList_,
        LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_HEADERDRAGDROP);
    ListView_SetBkColor(routeList_, RGB(255, 255, 255));
    ListView_SetTextBkColor(routeList_, RGB(255, 255, 255));
    ListView_SetTextColor(routeList_, kText);

    auto addColumn = [this](int index, int width, const wchar_t* text) {
        LVCOLUMNW column{};
        column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        column.pszText = const_cast<LPWSTR>(text);
        column.cx = Scale(width);
        column.iSubItem = index;
        ListView_InsertColumn(routeList_, index, &column);
    };
    addColumn(0, 84, L"状态");
    addColumn(1, 140, L"备注");
    addColumn(2, 96, L"监听端口");
    addColumn(3, 220, L"目标地址");
    addColumn(4, 86, L"当前连接");
    addColumn(5, 86, L"累计连接");
}

void MainWindow::CreateFonts()
{
    auto makeFont = [this](int points, int weight, const wchar_t* face) -> HFONT {
        return CreateFontW(
            -MulDiv(points, dpi_, 72),
            0,
            0,
            0,
            weight,
            FALSE,
            FALSE,
            FALSE,
            DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS,
            CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_DONTCARE,
            face);
    };

    normalFont_ = makeFont(9, FW_NORMAL, L"Microsoft YaHei UI");
    boldFont_ = makeFont(9, FW_SEMIBOLD, L"Microsoft YaHei UI");
    titleFont_ = makeFont(22, FW_BOLD, L"Microsoft YaHei UI");
    subtitleFont_ = makeFont(10, FW_NORMAL, L"Microsoft YaHei UI");
    monoFont_ = makeFont(9, FW_NORMAL, L"Consolas");
    smallFont_ = makeFont(8, FW_NORMAL, L"Microsoft YaHei UI");
}

void MainWindow::DeleteFonts()
{
    HFONT* fonts[] = {
        &normalFont_, &boldFont_, &titleFont_, &subtitleFont_, &monoFont_, &smallFont_};
    for (HFONT* font : fonts) {
        if (*font != nullptr) {
            DeleteObject(*font);
            *font = nullptr;
        }
    }
}

void MainWindow::ApplyFonts()
{
    const HWND normalControls[] = {
        startButton_,
        stopButton_,
        saveButton_,
        openConfigButton_,
        settingsGroup_,
        bindLabel_,
        bindEdit_,
        allowLabel_,
        allowEdit_,
        quietCheck_,
        autoStartCheck_,
        routesGroup_,
        routeList_,
        addButton_,
        editButton_,
        deleteButton_,
        logGroup_,
    };
    for (HWND control : normalControls) {
        if (control != nullptr) {
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(normalFont_), TRUE);
        }
    }

    const HWND smallControls[] = {toolbarHint_, allowHint_, footer_};
    for (HWND control : smallControls) {
        if (control != nullptr) {
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(smallFont_), TRUE);
        }
    }
    if (logEdit_ != nullptr) {
        SendMessageW(logEdit_, WM_SETFONT, reinterpret_cast<WPARAM>(monoFont_), TRUE);
    }
}

int MainWindow::Scale(int value) const
{
    return MulDiv(value, dpi_, 96);
}

void MainWindow::Layout()
{
    RECT client{};
    GetClientRect(hwnd_, &client);
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    if (width <= 0 || height <= 0) {
        return;
    }

    const int margin = Scale(kMargin);
    const int contentWidth = width - margin * 2;
    const int headerHeight = Scale(kHeaderHeight);
    const int buttonHeight = Scale(30);
    const int toolbarY = headerHeight + Scale(14);
    const int settingsY = toolbarY + buttonHeight + Scale(14);
    const int settingsHeight = Scale(96);
    const int footerHeight = Scale(26);
    const int footerY = height - footerHeight;
    const int logHeight = std::clamp(height / 5, Scale(kLogMinHeight), Scale(kLogMaxHeight));
    const int logY = footerY - margin - logHeight;
    const int routesY = settingsY + settingsHeight + Scale(12);
    const int routesHeight = std::max(Scale(120), logY - Scale(12) - routesY);

    // SWP_NOCOPYBITS 让控件移动后强制重绘新旧区域，避免调整窗口尺寸时残留旧位置像素。
    auto place = [this](HWND control, int x, int y, int width, int height, BOOL) {
        SetWindowPos(
            control,
            nullptr,
            x,
            y,
            width,
            height,
            SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
    };

    int x = margin;
    place(startButton_, x, toolbarY, Scale(92), buttonHeight, TRUE);
    x += Scale(92) + Scale(8);
    place(stopButton_, x, toolbarY, Scale(92), buttonHeight, TRUE);
    x += Scale(92) + Scale(8);
    place(saveButton_, x, toolbarY, Scale(104), buttonHeight, TRUE);
    x += Scale(104) + Scale(8);
    place(openConfigButton_, x, toolbarY, Scale(116), buttonHeight, TRUE);

    place(toolbarHint_, width - margin - Scale(280), toolbarY, Scale(280), buttonHeight, TRUE);

    place(settingsGroup_, margin, settingsY, contentWidth, settingsHeight, TRUE);
    const int settingsLeft = margin + Scale(14);
    const int settingsTop = settingsY + Scale(26);
    place(bindLabel_, settingsLeft, settingsTop + Scale(4), Scale(60), Scale(18), TRUE);
    place(bindEdit_, settingsLeft + Scale(62), settingsTop, Scale(140), Scale(24), TRUE);
    const int allowLabelX = settingsLeft + Scale(62) + Scale(140) + Scale(24);
    place(allowLabel_, allowLabelX, settingsTop + Scale(4), Scale(60), Scale(18), TRUE);
    const int allowEditX = allowLabelX + Scale(62);
    const int allowEditWidth = std::max(Scale(120), (margin + contentWidth - Scale(14)) - allowEditX);
    place(allowEdit_, allowEditX, settingsTop, allowEditWidth, Scale(24), TRUE);

    const int settingsRow2 = settingsY + Scale(60);
    place(quietCheck_, settingsLeft, settingsRow2, Scale(150), Scale(22), TRUE);
    place(autoStartCheck_, settingsLeft + Scale(160), settingsRow2, Scale(210), Scale(22), TRUE);
    place(
        allowHint_,
        settingsLeft + Scale(380),
        settingsRow2 + Scale(2),
        std::max(Scale(80), (margin + contentWidth - Scale(14)) - (settingsLeft + Scale(380))),
        Scale(18),
        TRUE);

    place(routesGroup_, margin, routesY, contentWidth, routesHeight, TRUE);
    const int listX = margin + Scale(14);
    const int listY = routesY + Scale(26);
    const int listRight = margin + contentWidth - Scale(14);
    const int buttonWidth = Scale(96);
    const int buttonX = listRight - buttonWidth;
    const int listWidth = std::max(Scale(200), buttonX - Scale(12) - listX);
    const int listHeight = std::max(Scale(80), routesHeight - Scale(26) - Scale(12));
    place(routeList_, listX, listY, listWidth, listHeight, TRUE);
    InvalidateRect(routeList_, nullptr, TRUE);
    if (HWND header = ListView_GetHeader(routeList_)) {
        RedrawWindow(
            header,
            nullptr,
            nullptr,
            RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW);
    }

    int buttonY = listY;
    place(addButton_, buttonX, buttonY, buttonWidth, Scale(28), TRUE);
    buttonY += Scale(28) + Scale(8);
    place(editButton_, buttonX, buttonY, buttonWidth, Scale(28), TRUE);
    buttonY += Scale(28) + Scale(8);
    place(deleteButton_, buttonX, buttonY, buttonWidth, Scale(28), TRUE);

    int totalFixed = Scale(84 + 140 + 96 + 86 + 86);
    int targetWidth = listWidth - totalFixed - Scale(8);
    targetWidth = std::max(Scale(120), targetWidth);
    ListView_SetColumnWidth(routeList_, 0, Scale(84));
    ListView_SetColumnWidth(routeList_, 1, Scale(140));
    ListView_SetColumnWidth(routeList_, 2, Scale(96));
    ListView_SetColumnWidth(routeList_, 3, targetWidth);
    ListView_SetColumnWidth(routeList_, 4, Scale(86));
    ListView_SetColumnWidth(routeList_, 5, Scale(86));

    place(logGroup_, margin, logY, contentWidth, logHeight, TRUE);
    place(
        logEdit_,
        margin + Scale(14),
        logY + Scale(26),
        contentWidth - Scale(28),
        std::max(Scale(50), logHeight - Scale(26) - Scale(12)),
        TRUE);

    place(footer_, margin, footerY, contentWidth, footerHeight, TRUE);

    InvalidateRect(hwnd_, nullptr, TRUE);
}

void MainWindow::Paint(HDC dc, const RECT& client)
{
    if (client.right <= 0 || client.bottom <= 0) {
        return;
    }

    HDC memoryDc = CreateCompatibleDC(dc);
    HBITMAP bitmap = CreateCompatibleBitmap(dc, client.right, client.bottom);
    HBITMAP oldBitmap = static_cast<HBITMAP>(SelectObject(memoryDc, bitmap));

    FillRect(memoryDc, &client, backgroundBrush_);
    PaintHeader(memoryDc, client);
    BitBlt(dc, 0, 0, client.right, client.bottom, memoryDc, 0, 0, SRCCOPY);

    SelectObject(memoryDc, oldBitmap);
    DeleteObject(bitmap);
    DeleteDC(memoryDc);
}

void MainWindow::PaintHeader(HDC dc, const RECT& client)
{
    RECT header{0, 0, client.right, Scale(kHeaderHeight)};
    FillRect(dc, &header, headerBrush_);

    RECT accent{0, header.bottom - Scale(3), client.right, header.bottom};
    FillRect(dc, &accent, accentBrush_);

    SetBkMode(dc, TRANSPARENT);

    SelectObject(dc, titleFont_);
    SetTextColor(dc, RGB(255, 255, 255));
    RECT titleRect{Scale(24), Scale(16), client.right - Scale(300), Scale(58)};
    DrawTextW(
        dc,
        L"端口转发",
        -1,
        &titleRect,
        DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);

    SelectObject(dc, subtitleFont_);
    SetTextColor(dc, RGB(148, 163, 184));
    RECT subtitleRect{Scale(24), Scale(64), client.right - Scale(300), Scale(90)};
    DrawTextW(
        dc,
        L"TCP 端口转发 · 让局域网设备访问本机服务",
        -1,
        &subtitleRect,
        DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);

    const std::vector<RouteStatus> statuses = forwarder_.GetStatus();
    int listening = 0;
    int active = 0;
    for (const RouteStatus& status : statuses) {
        if (status.state == RouteState::Listening) {
            ++listening;
        }
        active += status.activeConnections;
    }
    const size_t total = config_.routes.size();
    const bool running = forwarder_.IsRunning();
    const bool partial = running && listening < static_cast<int>(total);

    std::wstring statusText;
    COLORREF dotColor = kRed;
    if (running && !partial) {
        statusText = FormatString(L"运行中 · %zu 条映射 · %d 个连接", total, active);
        dotColor = kGreen;
    } else if (running) {
        statusText = FormatString(
            L"部分运行 %d/%zu · %d 个连接", listening, total, active);
        dotColor = kAmber;
    } else {
        statusText = L"已停止";
        dotColor = kRed;
    }

    SelectObject(dc, normalFont_);
    SIZE textSize{};
    GetTextExtentPoint32W(dc, statusText.c_str(), static_cast<int>(statusText.size()), &textSize);

    const int pillHeight = Scale(34);
    const int pillWidth = textSize.cx + Scale(48);
    const int pillX = client.right - Scale(24) - pillWidth;
    const int pillY = (header.bottom - pillHeight) / 2;

    HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
    HGDIOBJ oldBrush = SelectObject(dc, pillBrush_);
    RoundRect(
        dc,
        pillX,
        pillY,
        pillX + pillWidth,
        pillY + pillHeight,
        Scale(17),
        Scale(17));

    HBRUSH dotBrush = dotColor == kGreen ? greenBrush_ : (dotColor == kAmber ? amberBrush_ : redBrush_);
    SelectObject(dc, dotBrush);
    const int dotSize = Scale(8);
    const int dotX = pillX + Scale(14);
    const int dotY = pillY + (pillHeight - dotSize) / 2;
    Ellipse(dc, dotX, dotY, dotX + dotSize, dotY + dotSize);

    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);

    SetTextColor(dc, RGB(226, 232, 240));
    RECT statusRect{pillX + Scale(28), pillY, pillX + pillWidth - Scale(10), pillY + pillHeight};
    DrawTextW(
        dc,
        statusText.c_str(),
        -1,
        &statusRect,
        DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

void MainWindow::OnCommand(WORD id, WORD notificationCode, HWND control)
{
    if ((id == IDC_BIND || id == IDC_ALLOW) && notificationCode == EN_CHANGE) {
        if (!loadingUi_) {
            SetDirty(true);
        }
        return;
    }
    if ((id == IDC_QUIET || id == IDC_AUTOSTART) && notificationCode == BN_CLICKED) {
        if (!loadingUi_) {
            SetDirty(true);
        }
        return;
    }

    switch (id) {
    case IDC_START:
        StartForwarding();
        break;
    case IDC_STOP:
        StopForwarding();
        break;
    case IDC_SAVE:
        SaveCurrentConfig(true);
        break;
    case IDC_OPEN_CONFIG: {
        HINSTANCE result = ShellExecuteW(
            hwnd_, L"open", configPath_.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(result) <= 32) {
            MessageBoxW(hwnd_, L"无法打开配置文件，请检查默认编辑器是否可用。", L"打开失败", MB_OK | MB_ICONWARNING);
        }
        break;
    }
    case IDC_ADD:
        ShowRouteDialog(true);
        break;
    case IDC_EDIT:
        ShowRouteDialog(false);
        break;
    case IDC_DELETE:
        DeleteSelectedRoute();
        break;
    case ID_TRAY_SHOW:
        ShowMainWindow();
        break;
    case ID_TRAY_TOGGLE:
        if (running_) {
            StopForwarding();
        } else {
            StartForwarding();
        }
        break;
    case ID_TRAY_EXIT:
        RequestExit();
        break;
    default:
        break;
    }
    (void)control;
}

LRESULT MainWindow::OnNotify(LPARAM lParam)
{
    const auto* header = reinterpret_cast<NMHDR*>(lParam);
    if (header->hwndFrom != routeList_) {
        return 0;
    }

    switch (header->code) {
    case LVN_ITEMCHANGED:
        UpdateRouteButtons();
        return 0;
    case NM_DBLCLK:
        if (!running_) {
            ShowRouteDialog(false);
        }
        return 0;
    case LVN_KEYDOWN: {
        const auto* key = reinterpret_cast<NMLVKEYDOWN*>(lParam);
        if (key->wVKey == VK_DELETE && !running_) {
            DeleteSelectedRoute();
        }
        return 0;
    }
    case NM_CUSTOMDRAW: {
        auto* draw = reinterpret_cast<NMLVCUSTOMDRAW*>(lParam);
        if (draw->nmcd.dwDrawStage == CDDS_PREPAINT) {
            return CDRF_NOTIFYITEMDRAW;
        }
        if (draw->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
            return CDRF_NOTIFYSUBITEMDRAW;
        }
        if (draw->nmcd.dwDrawStage == (CDDS_ITEMPREPAINT | CDDS_SUBITEM)) {
            if (draw->iSubItem == 0) {
                wchar_t text[64]{};
                ListView_GetItemText(
                    routeList_, static_cast<int>(draw->nmcd.dwItemSpec), 0, text, 64);
                if (wcscmp(text, L"运行中") == 0) {
                    draw->clrText = kGreen;
                    return CDRF_NEWFONT;
                }
                if (wcscmp(text, L"启动失败") == 0) {
                    draw->clrText = kRed;
                    return CDRF_NEWFONT;
                }
                draw->clrText = kMuted;
                return CDRF_NEWFONT;
            }
            return CDRF_DODEFAULT;
        }
        return CDRF_DODEFAULT;
    }
    default:
        return 0;
    }
}

void MainWindow::OnTimer()
{
    RefreshStatuses();
}

void MainWindow::OnTray(LPARAM event)
{
    switch (event) {
    case WM_LBUTTONDBLCLK:
        ShowMainWindow();
        break;
    case WM_RBUTTONUP:
    case WM_CONTEXTMENU:
        ShowTrayMenu();
        break;
    default:
        break;
    }
}

void MainWindow::OnDpiChanged(WPARAM wParam, LPARAM lParam)
{
    dpi_ = HIWORD(wParam);
    if (dpi_ == 0) {
        dpi_ = 96;
    }
    DeleteFonts();
    CreateFonts();
    ApplyFonts();

    const auto* suggested = reinterpret_cast<const RECT*>(lParam);
    SetWindowPos(
        hwnd_,
        nullptr,
        suggested->left,
        suggested->top,
        suggested->right - suggested->left,
        suggested->bottom - suggested->top,
        SWP_NOZORDER | SWP_NOACTIVATE);
    Layout();
    InvalidateRect(hwnd_, nullptr, TRUE);
}

void MainWindow::ShowTrayMenu()
{
    HMENU menu = CreatePopupMenu();
    if (menu == nullptr) {
        return;
    }

    AppendMenuW(menu, MF_STRING, ID_TRAY_SHOW, L"打开主界面");
    SetMenuDefaultItem(menu, ID_TRAY_SHOW, FALSE);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(
        menu,
        MF_STRING,
        ID_TRAY_TOGGLE,
        running_ ? L"停止转发" : L"启动转发");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_TRAY_EXIT, L"退出");

    POINT point{};
    GetCursorPos(&point);
    SetForegroundWindow(hwnd_);
    const UINT command = TrackPopupMenu(
        menu,
        TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
        point.x,
        point.y,
        0,
        hwnd_,
        nullptr);
    DestroyMenu(menu);
    PostMessageW(hwnd_, WM_NULL, 0, 0);

    if (command != 0) {
        SendMessageW(hwnd_, WM_COMMAND, command, 0);
    }
}

void MainWindow::AddTrayIcon()
{
    tray_ = NOTIFYICONDATAW{};
    tray_.cbSize = sizeof(tray_);
    tray_.hWnd = hwnd_;
    tray_.uID = 1;
    tray_.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    tray_.uCallbackMessage = kMessageTray;
    tray_.hIcon = iconStopped_ != nullptr ? iconStopped_ : LoadIconW(nullptr, IDI_APPLICATION);
    wcsncpy_s(tray_.szTip, L"端口转发 - 已停止", _TRUNCATE);

    trayAdded_ = Shell_NotifyIconW(NIM_ADD, &tray_) != FALSE;
    if (!trayAdded_) {
        AppendLog(L"托盘图标创建失败");
    }
}

void MainWindow::RemoveTrayIcon()
{
    if (trayAdded_) {
        Shell_NotifyIconW(NIM_DELETE, &tray_);
        trayAdded_ = false;
    }
}

void MainWindow::UpdateTray()
{
    if (!trayAdded_) {
        return;
    }

    const std::vector<RouteStatus> statuses = forwarder_.GetStatus();
    int listening = 0;
    int active = 0;
    for (const RouteStatus& status : statuses) {
        if (status.state == RouteState::Listening) {
            ++listening;
        }
        active += status.activeConnections;
    }
    const size_t total = config_.routes.size();
    const bool running = forwarder_.IsRunning();
    const bool partial = running && listening < static_cast<int>(total);

    HICON icon = iconStopped_;
    std::wstring tip;
    if (running && !partial) {
        icon = iconRunning_;
        tip = FormatString(L"端口转发 - 运行中 | %zu 条映射 | %d 个连接", total, active);
    } else if (running) {
        icon = iconPartial_;
        tip = FormatString(L"端口转发 - 部分运行 %d/%zu | %d 个连接", listening, total, active);
    } else {
        icon = iconStopped_;
        tip = L"端口转发 - 已停止";
    }

    if (icon == nullptr) {
        icon = LoadIconW(nullptr, IDI_APPLICATION);
    }
    tray_.uFlags = NIF_ICON | NIF_TIP;
    tray_.hIcon = icon;
    wcsncpy_s(tray_.szTip, tip.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &tray_);

    SendMessageW(hwnd_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon));
    SendMessageW(hwnd_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon));
}

void MainWindow::ShowBalloon(const wchar_t* title, const wchar_t* text)
{
    if (!trayAdded_) {
        return;
    }
    tray_.uFlags = NIF_INFO;
    tray_.dwInfoFlags = NIIF_INFO;
    tray_.uTimeout = 5000;
    wcsncpy_s(tray_.szInfoTitle, title, _TRUNCATE);
    wcsncpy_s(tray_.szInfo, text, _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &tray_);
}

HICON MainWindow::CreateStatusIcon(COLORREF color) const
{
    constexpr int size = 32;
    HDC screenDc = GetDC(nullptr);
    if (screenDc == nullptr) {
        return nullptr;
    }

    HDC colorDc = CreateCompatibleDC(screenDc);
    HBITMAP colorBitmap = CreateCompatibleBitmap(screenDc, size, size);
    HBITMAP oldColorBitmap = static_cast<HBITMAP>(SelectObject(colorDc, colorBitmap));

    RECT full{0, 0, size, size};
    FillRect(colorDc, &full, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));

    HBRUSH colorBrush = CreateSolidBrush(color);
    HGDIOBJ oldBrush = SelectObject(colorDc, colorBrush);
    HGDIOBJ oldPen = SelectObject(colorDc, GetStockObject(NULL_PEN));
    Ellipse(colorDc, 3, 3, size - 3, size - 3);

    HBRUSH whiteBrush = CreateSolidBrush(RGB(255, 255, 255));
    SelectObject(colorDc, whiteBrush);
    Rectangle(colorDc, 9, 14, size - 9, 18);
    SelectObject(colorDc, oldBrush);
    SelectObject(colorDc, oldPen);
    DeleteObject(whiteBrush);
    DeleteObject(colorBrush);

    SelectObject(colorDc, oldColorBitmap);
    DeleteDC(colorDc);

    HDC maskDc = CreateCompatibleDC(screenDc);
    HBITMAP maskBitmap = CreateBitmap(size, size, 1, 1, nullptr);
    HBITMAP oldMaskBitmap = static_cast<HBITMAP>(SelectObject(maskDc, maskBitmap));
    FillRect(maskDc, &full, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
    HGDIOBJ oldMaskBrush = SelectObject(maskDc, GetStockObject(BLACK_BRUSH));
    HGDIOBJ oldMaskPen = SelectObject(maskDc, GetStockObject(NULL_PEN));
    Ellipse(maskDc, 3, 3, size - 3, size - 3);
    SelectObject(maskDc, oldMaskBrush);
    SelectObject(maskDc, oldMaskPen);
    SelectObject(maskDc, oldMaskBitmap);
    DeleteDC(maskDc);
    ReleaseDC(nullptr, screenDc);

    ICONINFO info{};
    info.fIcon = TRUE;
    info.hbmMask = maskBitmap;
    info.hbmColor = colorBitmap;
    HICON icon = CreateIconIndirect(&info);

    DeleteObject(colorBitmap);
    DeleteObject(maskBitmap);
    return icon;
}

void MainWindow::LoadUiFromConfig()
{
    loadingUi_ = true;
    SetControlText(bindEdit_, config_.bindAddress);
    SetControlText(allowEdit_, JoinAllowList(config_.allow));
    Button_SetCheck(quietCheck_, config_.quiet ? BST_CHECKED : BST_UNCHECKED);
    Button_SetCheck(autoStartCheck_, config_.autoStart ? BST_CHECKED : BST_UNCHECKED);
    loadingUi_ = false;

    SetControlText(footer_, L"配置文件：" + configPath_);
}

void MainWindow::SyncConfigFromUi()
{
    config_.bindAddress = Trim(ControlText(bindEdit_));
    config_.allow = SplitAllowList(ControlText(allowEdit_));
    config_.quiet = Button_GetCheck(quietCheck_) == BST_CHECKED;
    config_.autoStart = Button_GetCheck(autoStartCheck_) == BST_CHECKED;
}

bool MainWindow::SaveCurrentConfig(bool showErrors)
{
    SyncConfigFromUi();

    std::wstring error;
    if (!ValidateConfig(config_, error)) {
        if (showErrors) {
            MessageBoxW(hwnd_, error.c_str(), L"配置有误", MB_OK | MB_ICONWARNING);
        }
        return false;
    }
    if (!SaveConfig(configPath_, config_, error)) {
        if (showErrors) {
            MessageBoxW(hwnd_, error.c_str(), L"保存失败", MB_OK | MB_ICONERROR);
        }
        return false;
    }

    SetDirty(false);
    AppendLog(L"配置已保存");
    return true;
}

bool MainWindow::StartForwarding()
{
    if (running_) {
        return true;
    }

    SyncConfigFromUi();
    std::wstring validationError;
    if (!ValidateConfig(config_, validationError)) {
        MessageBoxW(hwnd_, validationError.c_str(), L"配置有误", MB_OK | MB_ICONWARNING);
        return false;
    }
    if (!SaveCurrentConfig(true)) {
        return false;
    }

    HCURSOR oldCursor = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    std::wstring error;
    const bool started = forwarder_.Start(config_, error);
    SetCursor(oldCursor);

    if (!started) {
        AppendLog(error.empty() ? L"启动失败" : error);
        MessageBoxW(
            hwnd_,
            error.empty() ? L"没有端口成功启动，请查看运行日志。" : error.c_str(),
            L"启动失败",
            MB_OK | MB_ICONERROR);
        running_ = false;
        UpdateUiState();
        return false;
    }

    running_ = true;
    UpdateUiState();
    AppendLog(L"转发已启动");

    if (!error.empty()) {
        AppendLog(error);
        MessageBoxW(hwnd_, error.c_str(), L"部分端口未启动", MB_OK | MB_ICONWARNING);
    }

    RefreshStatuses();
    return true;
}

void MainWindow::StopForwarding()
{
    if (!forwarder_.IsRunning() && !running_) {
        return;
    }

    HCURSOR oldCursor = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    forwarder_.Stop();
    SetCursor(oldCursor);

    running_ = false;
    UpdateUiState();
    AppendLog(L"转发已停止");
    RefreshStatuses();
}

void MainWindow::ShowRouteDialog(bool add)
{
    if (running_) {
        return;
    }

    RouteDialogContext context;
    context.adding = add;
    int selected = -1;
    if (add) {
        std::set<int> used;
        for (const RouteConfig& route : config_.routes) {
            used.insert(route.listenPort);
        }
        int port = 18000;
        while (used.count(port) != 0 && port < 65535) {
            ++port;
        }
        context.route.listenPort = port;
        context.route.targetHost = L"127.0.0.1";
        context.route.targetPort = 53683;
        context.existing = config_.routes;
    } else {
        selected = SelectedRouteIndex();
        if (selected < 0 || static_cast<size_t>(selected) >= config_.routes.size()) {
            return;
        }
        context.route = config_.routes[static_cast<size_t>(selected)];
        for (size_t i = 0; i < config_.routes.size(); ++i) {
            if (static_cast<int>(i) != selected) {
                context.existing.push_back(config_.routes[i]);
            }
        }
    }

    const INT_PTR result = DialogBoxParamW(
        instance_,
        MAKEINTRESOURCEW(IDD_ROUTE_DIALOG),
        hwnd_,
        RouteDialogProc,
        reinterpret_cast<LPARAM>(&context));
    if (result != IDOK) {
        return;
    }

    if (add) {
        config_.routes.push_back(context.route);
        selected = static_cast<int>(config_.routes.size()) - 1;
    } else {
        config_.routes[static_cast<size_t>(selected)] = context.route;
    }

    RebuildRouteList(selected);
    SetDirty(true);
    UpdateRouteStatuses();
}

int MainWindow::SelectedRouteIndex() const
{
    return ListView_GetNextItem(routeList_, -1, LVNI_SELECTED);
}

void MainWindow::DeleteSelectedRoute()
{
    if (running_) {
        return;
    }
    if (config_.routes.size() <= 1) {
        MessageBoxW(hwnd_, L"至少需要保留一条端口映射。", L"无法删除", MB_OK | MB_ICONINFORMATION);
        return;
    }
    const int selected = SelectedRouteIndex();
    if (selected < 0 || static_cast<size_t>(selected) >= config_.routes.size()) {
        return;
    }

    const RouteConfig& route = config_.routes[static_cast<size_t>(selected)];
    const std::wstring message = FormatString(
        L"确定删除这条端口映射吗？\r\n\r\n监听 %d → %s:%d%s%s",
        route.listenPort,
        route.targetHost.c_str(),
        route.targetPort,
        route.note.empty() ? L"" : L"\r\n备注：",
        route.note.c_str());
    if (MessageBoxW(hwnd_, message.c_str(), L"删除映射", MB_YESNO | MB_ICONWARNING) != IDYES) {
        return;
    }

    config_.routes.erase(config_.routes.begin() + selected);
    const int nextSelection = std::min(
        selected, static_cast<int>(config_.routes.size()) - 1);
    RebuildRouteList(nextSelection);
    SetDirty(true);
    UpdateRouteStatuses();
}

void MainWindow::RebuildRouteList(int selectedIndex)
{
    ListView_DeleteAllItems(routeList_);

    for (size_t i = 0; i < config_.routes.size(); ++i) {
        const RouteConfig& route = config_.routes[i];
        const std::wstring listen = std::to_wstring(route.listenPort);
        const std::wstring target = FormatString(
            L"%s:%d", route.targetHost.c_str(), route.targetPort);

        LVITEMW item{};
        item.mask = LVIF_TEXT;
        item.iItem = static_cast<int>(i);
        item.iSubItem = 0;
        item.pszText = const_cast<LPWSTR>(L"已停止");
        ListView_InsertItem(routeList_, &item);
        ListView_SetItemText(routeList_, static_cast<int>(i), 1, const_cast<LPWSTR>(route.note.c_str()));
        ListView_SetItemText(routeList_, static_cast<int>(i), 2, const_cast<LPWSTR>(listen.c_str()));
        ListView_SetItemText(routeList_, static_cast<int>(i), 3, const_cast<LPWSTR>(target.c_str()));
        ListView_SetItemText(routeList_, static_cast<int>(i), 4, const_cast<LPWSTR>(L"0"));
        ListView_SetItemText(routeList_, static_cast<int>(i), 5, const_cast<LPWSTR>(L"0"));
    }

    if (selectedIndex >= 0 && static_cast<size_t>(selectedIndex) < config_.routes.size()) {
        ListView_SetItemState(
            routeList_,
            selectedIndex,
            LVIS_SELECTED | LVIS_FOCUSED,
            LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(routeList_, selectedIndex, FALSE);
    }

    UpdateRouteStatuses();
    UpdateRouteButtons();
}

void MainWindow::UpdateRouteStatuses()
{
    const std::vector<RouteStatus> statuses = forwarder_.GetStatus();
    std::map<int, const RouteStatus*> byPort;
    for (const RouteStatus& status : statuses) {
        byPort[status.config.listenPort] = &status;
    }

    if (ListView_GetItemCount(routeList_) != static_cast<int>(config_.routes.size())) {
        return;
    }

    for (size_t i = 0; i < config_.routes.size(); ++i) {
        const RouteConfig& route = config_.routes[i];
        const auto found = byPort.find(route.listenPort);
        const RouteStatus* status = found == byPort.end() ? nullptr : found->second;

        const wchar_t* stateText = L"已停止";
        int active = 0;
        uint64_t total = 0;
        if (running_ && status != nullptr) {
            if (status->state == RouteState::Listening) {
                stateText = L"运行中";
            } else if (status->state == RouteState::Error) {
                stateText = L"启动失败";
            }
            active = status->activeConnections;
            total = status->totalConnections;
        }

        wchar_t activeText[32]{};
        wchar_t totalText[32]{};
        swprintf_s(activeText, L"%d", active);
        swprintf_s(totalText, L"%llu", static_cast<unsigned long long>(total));

        ListView_SetItemText(
            routeList_, static_cast<int>(i), 0, const_cast<LPWSTR>(stateText));
        ListView_SetItemText(
            routeList_, static_cast<int>(i), 4, activeText);
        ListView_SetItemText(
            routeList_, static_cast<int>(i), 5, totalText);
    }
}

void MainWindow::UpdateRouteButtons()
{
    const bool editable = !running_;
    EnableWindow(addButton_, editable);
    const int selected = SelectedRouteIndex();
    EnableWindow(editButton_, editable && selected >= 0);
    EnableWindow(deleteButton_, editable && selected >= 0);
}

void MainWindow::SetControlsEnabled(bool enabled)
{
    EnableWindow(bindEdit_, enabled);
    EnableWindow(allowEdit_, enabled);
    EnableWindow(quietCheck_, enabled);
    EnableWindow(autoStartCheck_, enabled);
    EnableWindow(routeList_, enabled);
    EnableWindow(saveButton_, enabled);
    EnableWindow(startButton_, enabled);
    EnableWindow(stopButton_, !enabled);
    UpdateRouteButtons();
}

void MainWindow::SetDirty(bool dirty)
{
    if (dirty_ == dirty) {
        return;
    }
    dirty_ = dirty;
    UpdateWindowTitle();
}

void MainWindow::UpdateWindowTitle()
{
    const std::vector<RouteStatus> statuses = forwarder_.GetStatus();
    int listening = 0;
    for (const RouteStatus& status : statuses) {
        if (status.state == RouteState::Listening) {
            ++listening;
        }
    }
    const bool partial = running_ && listening < static_cast<int>(config_.routes.size());
    std::wstring state = running_ ? (partial ? L"部分运行" : L"运行中") : L"已停止";
    std::wstring title = L"端口转发 - " + state;
    if (dirty_) {
        title += L" *";
    }
    if (title != lastWindowTitle_) {
        lastWindowTitle_ = title;
        SetWindowTextW(hwnd_, title.c_str());
    }
}

void MainWindow::RefreshStatuses()
{
    const bool wasRunning = running_;
    running_ = forwarder_.IsRunning();
    if (wasRunning != running_) {
        UpdateUiState();
        return;
    }

    UpdateRouteStatuses();
    UpdateTray();
    UpdateWindowTitle();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::UpdateUiState()
{
    running_ = forwarder_.IsRunning();
    SetControlsEnabled(!running_);
    if (toolbarHint_ != nullptr) {
        SetWindowTextW(
            toolbarHint_,
            running_ ? L"转发运行中；停止后可修改配置" : L"修改后点击“保存配置”，或直接启动自动保存");
    }
    UpdateRouteStatuses();
    UpdateTray();
    UpdateWindowTitle();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::AppendLog(const std::wstring& message)
{
    if (logEdit_ == nullptr) {
        return;
    }

    std::wstring line = L"[" + TimestampNow() + L"] " + message + L"\r\n";
    const int length = GetWindowTextLengthW(logEdit_);
    if (length > 200000) {
        SendMessageW(logEdit_, EM_SETSEL, 0, 50000);
        SendMessageW(logEdit_, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(L""));
    }
    SendMessageW(logEdit_, EM_SETSEL, static_cast<WPARAM>(-1), static_cast<LPARAM>(-1));
    SendMessageW(logEdit_, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(line.c_str()));
    SendMessageW(logEdit_, EM_SCROLLCARET, 0, 0);
}

void MainWindow::ShowMainWindow()
{
    ShowWindow(hwnd_, SW_SHOW);
    ShowWindow(hwnd_, SW_RESTORE);
    SetForegroundWindow(hwnd_);
}

void MainWindow::RequestExit()
{
    if (dirty_) {
        const int answer = MessageBoxW(
            hwnd_,
            L"配置已修改，退出前保存吗？",
            L"端口转发",
            MB_YESNOCANCEL | MB_ICONQUESTION);
        if (answer == IDCANCEL) {
            return;
        }
        if (answer == IDYES && !SaveCurrentConfig(true)) {
            return;
        }
    }

    exiting_ = true;
    RemoveTrayIcon();
    forwarder_.Stop();
    DestroyWindow(hwnd_);
}

void MainWindow::CenterDialog(HWND dialog) const
{
    CenterDialogOnParent(dialog);
}
