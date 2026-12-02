#include "Window.h"
#include "WindowExports.h"

#include "WindowRenderer.h"
#include "WindowSession.h"
#include "WindowStyle.h"
#include "WindowView.h"
#include "Hdr/DisplayInfo.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#include "imgui_internal.h"

#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <optional>
#include <utility>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace Stack::BurstEngine {
namespace {

constexpr wchar_t WindowClass[] = L"StackBurstWindow";
constexpr wchar_t Title[] = L"Stack Burst";
constexpr DWORD WindowFlags = WS_OVERLAPPEDWINDOW;
constexpr UINT TrayMessage = WM_APP + 1;
constexpr UINT PreviewMessage = WM_APP + 2;
constexpr UINT TrayIcon = 1;
constexpr UINT OpenCommand = 100;
constexpr UINT ExitCommand = 101;
constexpr UINT SystemExitCommand = 0x1F10;

std::vector<std::filesystem::path> DroppedPaths(HDROP drop)
{
    struct FinishDrop {
        HDROP handle;
        ~FinishDrop() { DragFinish(handle); }
    } finish{drop};

    const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    if (count > 100000)
        throw std::runtime_error("Drop up to 100,000 files at a time.");

    std::vector<std::filesystem::path> paths;
    paths.reserve(count);
    for (UINT index = 0; index < count; ++index) {
        const UINT length = DragQueryFileW(drop, index, nullptr, 0);
        if (length == 0)
            throw std::runtime_error("Windows could not read one of the dropped paths.");
        std::wstring path(length + 1, L'\0');
        if (DragQueryFileW(drop, index, path.data(), length + 1) != length)
            throw std::runtime_error("Windows could not read one of the dropped paths.");
        path.resize(length);
        paths.emplace_back(std::move(path));
    }
    return paths;
}

class WindowHost {
public:
    ~WindowHost();
    void Initialize();
    int Run(std::vector<std::filesystem::path> paths);

private:
    static LRESULT CALLBACK Procedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);

    void Draw();
    void Open();
    void HideToTray();
    void Exit();
    void FinishExit();
    void OnFilesDropped(HDROP drop);
    bool AddTrayIcon();
    void UpdateTrayIcon();
    void ShowTrayMenu(LPARAM lParam, WPARAM wParam);
    void OnJobUpdate();

    NOTIFYICONDATAW TrayData() const;
    unsigned Dpi() const;
    bool CanDraw() const { return visible_ && !minimized_ && !quitting_; }

    HWND window_ = nullptr;
    HINSTANCE instance_ = GetModuleHandleW(nullptr);
    HICON icon_ = nullptr;
    UINT taskbarCreated_ = 0;
    bool classRegistered_ = false;
    bool platformReady_ = false;
    bool rendererReady_ = false;
    bool trayAdded_ = false;
    bool trayVersion4_ = false;
    bool trayExitPending_ = false;
    bool visible_ = false;
    bool maximized_ = false;
    bool minimized_ = false;
    bool redraw_ = true;
    bool appearanceChanged_ = true;
    bool displayChanged_=false, monitorMoved_=false;
    std::shared_ptr<std::atomic<bool>> colorChanged_=std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<void> displayWatch_;
    bool exitPending_ = false;
    bool quitting_ = false;
    unsigned inputFrames_ = 0;
    unsigned resizeWidth_ = 0;
    unsigned resizeHeight_ = 0;
    WindowPhase trayPhase_ = WindowPhase::Empty;
    std::string notice_;
    ImGuiContext* imgui_ = nullptr;
    WindowRenderer renderer_;
    WindowSession session_;
    std::optional<WindowView> view_{std::in_place};
};

WindowHost::~WindowHost()
{
    displayWatch_.reset();
    view_.reset();
    if (trayAdded_) {
        auto tray = TrayData();
        Shell_NotifyIconW(NIM_DELETE, &tray);
    }
    if (rendererReady_)
        ImGui_ImplDX11_Shutdown();
    if (platformReady_)
        ImGui_ImplWin32_Shutdown();
    platformReady_ = false;
    if (imgui_)
        ImGui::DestroyContext(imgui_);
    if (window_)
        DestroyWindow(window_);
    if (classRegistered_)
        UnregisterClassW(WindowClass, instance_);
}

void WindowHost::Initialize()
{
    icon_ = LoadIconW(instance_, MAKEINTRESOURCEW(1));
    taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
    WNDCLASSEXW type{sizeof(type)};
    type.lpfnWndProc = Procedure;
    type.hInstance = instance_;
    type.hCursor = LoadCursor(nullptr, IDC_ARROW);
    type.hIcon = icon_;
    type.lpszClassName = WindowClass;
    classRegistered_ = RegisterClassExW(&type) != 0;
    if (!classRegistered_)
        throw std::runtime_error(WindowsError("Register Stack Burst window"));

    const unsigned dpi = GetDpiForSystem();
    RECT size{0, 0, MulDiv(1100, dpi, 96), MulDiv(740, dpi, 96)};

    int width = size.right - size.left;
    int height = size.bottom - size.top;
    RECT area{};
    if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0)) {
        width = std::min(width, static_cast<int>(area.right - area.left));
        height = std::min(height, static_cast<int>(area.bottom - area.top));
    }
    if (!CreateWindowExW(0, WindowClass, Title, WindowFlags, CW_USEDEFAULT, CW_USEDEFAULT,
        width, height, nullptr, nullptr, instance_, this)) {
        window_ = nullptr;
        throw std::runtime_error(WindowsError("Open Stack Burst window"));
    }
    const COLORREF border = DWMWA_COLOR_NONE;
    DwmSetWindowAttribute(window_, DWMWA_BORDER_COLOR, &border, sizeof(border));
    DragAcceptFiles(window_, TRUE);
    if (HMENU menu = GetSystemMenu(window_, FALSE)) {
        InsertMenuW(menu, SC_CLOSE, MF_BYCOMMAND | MF_SEPARATOR, 0, nullptr);
        InsertMenuW(menu, SC_CLOSE, MF_BYCOMMAND | MF_STRING, SystemExitCommand, L"E&xit Stack Burst");
    }

    renderer_.Initialize(window_);
    bool advancedEvents=false;
    displayWatch_=Hdr::WatchDisplay(window_,colorChanged_,advancedEvents);
    resizeWidth_ = resizeHeight_ = 0;
    IMGUI_CHECKVERSION();
    imgui_ = ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    WindowStyle::ConfigureFont();

    platformReady_ = ImGui_ImplWin32_Init(window_);
    if (!platformReady_)
        throw std::runtime_error("Could not initialize input for the Stack Burst window.");
    rendererReady_ = ImGui_ImplDX11_Init(renderer_.Device(), renderer_.Context());
    if (!rendererReady_)
        throw std::runtime_error("Could not initialize Dear ImGui for Stack Burst.");

    view_->SetWake([window=window_]{ PostMessageW(window, PreviewMessage, 0, 0); });
    Open();
    AddTrayIcon();
}

int WindowHost::Run(std::vector<std::filesystem::path> paths)
{
    view_->OpenPaths(session_,std::move(paths));
    UpdateTrayIcon();
    const HANDLE event = session_.UpdateEvent();

    while (!quitting_) {
        MSG message{};
        while (!quitting_ && PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT)
                return static_cast<int>(message.wParam);
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        view_->ReceiveEditorWork(session_);
        if(exitPending_) FinishExit();
        if (quitting_)
            break;
        if(colorChanged_->exchange(false)) displayChanged_=redraw_=true;
        if (CanDraw() && (redraw_ || inputFrames_ != 0))
            Draw();

        const bool animate = CanDraw() && view_->NeedsFrame();
        const bool modelProgress = CanDraw() && view_->NeedsModelRefresh();
        const DWORD timeout = CanDraw() && (redraw_ || inputFrames_ != 0) ? 0
            // Present(1) already paces visible animation to this output's refresh.
            : animate ? (renderer_.Occluded() ? 100 : 0) : modelProgress ? 250 : INFINITE;
        const DWORD result = MsgWaitForMultipleObjectsEx(1, &event, timeout, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (result == WAIT_OBJECT_0)
            OnJobUpdate();
        else if (result == WAIT_TIMEOUT && (animate || modelProgress))
            redraw_ = true;
        else if (result == WAIT_FAILED)
            throw std::runtime_error(WindowsError("Wait for Stack Burst events"));
    }
    return 0;
}

void WindowHost::Draw()
{
    redraw_ = false;
    if (inputFrames_ > 0)
        --inputFrames_;
    if (resizeWidth_ && resizeHeight_) {
        renderer_.Resize(resizeWidth_, resizeHeight_);
        resizeWidth_ = resizeHeight_ = 0;
    }
    if (appearanceChanged_) {
        const bool highContrast = WindowStyle::HighContrast();
        WindowStyle::Apply(static_cast<float>(Dpi()) / 96.0f, highContrast);
        const BOOL dark = !highContrast;
        DwmSetWindowAttribute(window_, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
        appearanceChanged_ = false;
    }
    if(displayChanged_ || monitorMoved_) {
        renderer_.DisplayChanged(displayChanged_);
        displayChanged_=monitorMoved_=false;
    }

    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    renderer_.BeginFrame();
    const auto action = view_->Draw(session_, notice_, maximized_, renderer_);
    ImGui::Render();

    const auto& background = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
    const float clear[]{background.x, background.y, background.z, background.w};
    renderer_.Present(ImGui::GetDrawData(), clear);

    // ImGui can defer part of a burst of input events to the next frame. Drain
    // that queue while visible, then return to waiting for native events.
    if (imgui_->InputEventsQueue.Size > 0)
        inputFrames_ = std::max(inputFrames_, 2u);

    UpdateTrayIcon();
    if (action == WindowAction::Minimize)
        ShowWindow(window_, SW_MINIMIZE);
    else if (action == WindowAction::ToggleMaximize)
        ShowWindow(window_, maximized_ ? SW_RESTORE : SW_MAXIMIZE);
    else if (action == WindowAction::ShowOutputFolder) {
        const auto& folder = session_.State().outputFolder;
        if (reinterpret_cast<INT_PTR>(ShellExecuteW(window_, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32) {
            notice_ = "Windows could not open the output folder.";
            redraw_ = true;
        }
    } else if (action == WindowAction::OpenWith || action == WindowAction::RevealFile) {
        const auto& paths = view_->ActionPaths();
        notice_ = action == WindowAction::OpenWith ? OpenExportsWith(window_, paths)
            : paths.empty() ? "" : RevealExport(paths.front());
        redraw_ = true;
    } else if (action == WindowAction::HideToTray) {
        HideToTray();
    }
}

unsigned WindowHost::Dpi() const
{
    const auto dpi = GetDpiForWindow(window_);
    return dpi == 0 ? 96 : dpi;
}

void WindowHost::Open()
{
    visible_ = true;
    ShowWindow(window_, minimized_ ? SW_RESTORE : SW_SHOW);
    redraw_ = true;
    SetForegroundWindow(window_);
}

void WindowHost::HideToTray()
{
    if (!trayAdded_ && !AddTrayIcon()) {
        notice_ = "The system tray is unavailable. Use Exit Stack Burst in the window menu.";
        redraw_ = true;
        return;
    }
    view_->HideGallery();
    if (GetCapture() == window_)
        ReleaseCapture();
    visible_ = false;
    ShowWindow(window_, SW_HIDE);
}

void WindowHost::Exit()
{
    if (exitPending_)
        return;
    if (WaitForSingleObject(session_.UpdateEvent(), 0) == WAIT_OBJECT_0)
        OnJobUpdate();
    if (session_.Busy() || view_->EditorBusy()) {
        if (MessageBoxW(window_, L"Cancel active operations and queued bursts and exit Stack Burst? Completed files will be kept.",
            Title, MB_OKCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2 | MB_SETFOREGROUND) != IDOK)
            return;
        session_.CancelAll();
        view_->CancelEditorOperation();
    }
    exitPending_ = true;
    redraw_ = true;
    UpdateTrayIcon();
}
void WindowHost::FinishExit()
{
    if(session_.Busy() || view_->EditorBusy() || view_->EditorSaving() || view_->MovingFiles()) return;
    if(view_->EditorSaveFailed() && MessageBoxW(window_,
        L"A look or preset could not be saved. Exit anyway? Choose Cancel to keep Burst open.",
        Title, MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2 | MB_SETFOREGROUND)!=IDOK) {
        exitPending_=false;
        Open();
        UpdateTrayIcon();
        return;
    }
    quitting_=true;
}

void WindowHost::OnFilesDropped(HDROP drop)
{
    if (exitPending_) { DragFinish(drop); return; }
    if (view_->HasFileDialog()) {
        DragFinish(drop);
        notice_="Finish the current file action, then drop the files again.";
        redraw_=true;
        return;
    }
    try {
        auto paths = DroppedPaths(drop);
        if (!paths.empty()) {
            notice_.clear();
            view_->OpenDroppedPaths(session_,std::move(paths));
            UpdateTrayIcon();
        }
    } catch (const std::exception& error) {
        notice_ = error.what();
    }
    redraw_ = true;
}

NOTIFYICONDATAW WindowHost::TrayData() const
{
    NOTIFYICONDATAW data{sizeof(data)};
    data.hWnd = window_;
    data.uID = TrayIcon;
    return data;
}

bool WindowHost::AddTrayIcon()
{
    auto data = TrayData();
    data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    data.uCallbackMessage = TrayMessage;
    data.hIcon = icon_;
    wcscpy_s(data.szTip, Title);
    trayAdded_ = Shell_NotifyIconW(NIM_ADD, &data) != FALSE;
    if (trayAdded_) {
        data.uVersion = NOTIFYICON_VERSION_4;
        trayVersion4_ = Shell_NotifyIconW(NIM_SETVERSION, &data) != FALSE;
        trayPhase_ = WindowPhase::Empty;
        trayExitPending_ = false;
        UpdateTrayIcon();
    }
    return trayAdded_;
}

void WindowHost::UpdateTrayIcon()
{
    const auto phase = session_.WorkPhase();
    if (!trayAdded_ || (phase == trayPhase_ && exitPending_ == trayExitPending_))
        return;

    auto data = TrayData();
    data.uFlags = NIF_TIP | NIF_SHOWTIP;
    const wchar_t* description = Title;
    if (exitPending_)
        description = L"Stack Burst - Cleaning up";
    else if (phase == WindowPhase::Analyzing)
        description = L"Stack Burst - Reading selected images";
    else if (phase == WindowPhase::Processing)
        description = L"Stack Burst - Merging captures";
    else if (phase == WindowPhase::WaitingForMemory)
        description = L"Stack Burst - Waiting for memory";
    else if (phase == WindowPhase::Queued)
        description = L"Stack Burst - Jobs queued";
    else if (phase == WindowPhase::Failed)
        description = L"Stack Burst - Check project details";
    else if (phase == WindowPhase::Finished)
        description = L"Stack Burst - Batch finished";
    wcscpy_s(data.szTip, description);
    Shell_NotifyIconW(NIM_MODIFY, &data);
    trayPhase_ = phase;
    trayExitPending_ = exitPending_;
}

void WindowHost::ShowTrayMenu(LPARAM lParam, WPARAM wParam)
{
    const auto event = LOWORD(lParam);
    if (event == NIN_SELECT || event == NIN_KEYSELECT || event == WM_LBUTTONUP) {
        Open();
        return;
    }
    if (event != WM_CONTEXTMENU && event != WM_RBUTTONUP)
        return;

    HMENU menu = CreatePopupMenu();
    if (!menu)
        return;
    AppendMenuW(menu, MF_STRING, OpenCommand, L"Open Stack Burst");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ExitCommand, L"Exit");
    SetMenuDefaultItem(menu, OpenCommand, FALSE);
    POINT cursor{};
    if (trayVersion4_)
        cursor = {GET_X_LPARAM(wParam), GET_Y_LPARAM(wParam)};
    else
        GetCursorPos(&cursor);
    SetForegroundWindow(window_);
    const auto command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
        cursor.x, cursor.y, 0, window_, nullptr);
    DestroyMenu(menu);
    PostMessageW(window_, WM_NULL, 0, 0);
    if (command == OpenCommand)
        Open();
    else if (command == ExitCommand)
        Exit();
}

void WindowHost::OnJobUpdate()
{
    session_.ReceiveUpdates();
    if (!session_.Busy())
        notice_.clear();
    redraw_ = true;
    UpdateTrayIcon();
}

LRESULT CALLBACK WindowHost::Procedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    auto* host = reinterpret_cast<WindowHost*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* creation = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        host = static_cast<WindowHost*>(creation->lpCreateParams);
        host->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(host));
    }
    if (!host)
        return DefWindowProcW(window, message, wParam, lParam);
    return host->HandleMessage(message, wParam, lParam);
}

LRESULT WindowHost::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam)
{
    if (platformReady_) {
        if ((message >= WM_MOUSEFIRST && message <= WM_MOUSELAST)
            || (message >= WM_KEYFIRST && message <= WM_KEYLAST)
            || message == WM_MOUSELEAVE || message == WM_NCMOUSELEAVE
            || message == WM_SETFOCUS || message == WM_KILLFOCUS || message == WM_CAPTURECHANGED)
            inputFrames_ = 2;
        if (const LRESULT handled = ImGui_ImplWin32_WndProcHandler(window_, message, wParam, lParam))
            return handled;
    }

    if (taskbarCreated_ && message == taskbarCreated_) {
        trayAdded_ = false;
        if (!AddTrayIcon() && !visible_)
            Open();
        return 0;
    }
    switch (message) {
    case WM_NCCALCSIZE:
        // The client owns the whole surface. Keep a maximized window inside its monitor work area.
        if (wParam && IsZoomed(window_)) {
            MONITORINFO monitor{sizeof(monitor)};
            if (GetMonitorInfoW(MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST), &monitor))
                reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam)->rgrc[0] = monitor.rcWork;
        }
        return 0;
    case WM_NCHITTEST: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(window_, &pt);
        RECT client{};
        GetClientRect(window_, &client);
        const auto dpi = Dpi();
        if (!IsZoomed(window_)) {
            const int grip = MulDiv(6, dpi, 96);
            const bool left = pt.x < grip, right = pt.x >= client.right - grip;
            if (pt.y < grip)
                return left ? HTTOPLEFT : right ? HTTOPRIGHT : HTTOP;
            if (pt.y >= client.bottom - grip)
                return left ? HTBOTTOMLEFT : right ? HTBOTTOMRIGHT : HTBOTTOM;
            if (left || right)
                return left ? HTLEFT : HTRIGHT;
        }
        if (pt.y < MulDiv(CaptionHeight, dpi, 96)
            && (!view_ || pt.x >= view_->CaptionLeftWidth())
            && (!imgui_ || !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId|ImGuiPopupFlags_AnyPopupLevel))
            && pt.x < client.right - MulDiv(3 * CaptionButtonWidth, dpi, 96))
            return HTCAPTION;
        return HTCLIENT;
    }
    case PreviewMessage:
        redraw_ = true;
        return 0;
    case WM_MOVE:
        monitorMoved_=redraw_=true;
        break;
    case WM_DISPLAYCHANGE:
        displayChanged_=redraw_=true;
        break;
    case WM_DROPFILES:
        OnFilesDropped(reinterpret_cast<HDROP>(wParam));
        return 0;
    case TrayMessage:
        ShowTrayMenu(lParam, wParam);
        return 0;
    case WM_SYSCOMMAND:
        if (wParam == SystemExitCommand) {
            Exit();
            return 0;
        }
        break;
    case WM_CLOSE:
        HideToTray();
        return 0;
    case WM_SIZE:
        maximized_ = wParam == SIZE_MAXIMIZED;
        minimized_ = wParam == SIZE_MINIMIZED;
        if (minimized_ && view_) view_->HideGallery();
        if (!minimized_) {
            resizeWidth_ = LOWORD(lParam);
            resizeHeight_ = HIWORD(lParam);
            redraw_ = true;
        }
        return 0;
    case WM_GETMINMAXINFO: {
        auto* size = reinterpret_cast<MINMAXINFO*>(lParam);
        const auto dpi = static_cast<int>(Dpi());
        RECT minimum{0, 0, MulDiv(443, dpi, 96), MulDiv(390, dpi, 96)};

        size->ptMinTrackSize.x = minimum.right - minimum.left;
        size->ptMinTrackSize.y = minimum.bottom - minimum.top;
        return 0;
    }
    case WM_DPICHANGED: {
        const auto* suggested = reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(window_, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
            suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
        appearanceChanged_ = redraw_ = true;
        return 0;
    }
    case WM_SETTINGCHANGE:
        displayChanged_=true;
        [[fallthrough]];
    case WM_THEMECHANGED:
    case WM_SYSCOLORCHANGE:
        appearanceChanged_ = redraw_ = true;
        break;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        BeginPaint(window_, &paint);
        EndPaint(window_, &paint);
        redraw_ = true;
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_ENDSESSION:
        if (wParam) {
            session_.CancelAll();
            quitting_ = true;
        }
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window_, message, wParam, lParam);
}

} // namespace

int RunWindow(std::vector<std::filesystem::path> paths)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WindowHost host;
    host.Initialize();
    return host.Run(std::move(paths));
}

} // namespace Stack::BurstEngine
