
#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cwchar>
#include <mutex>
#include <string>
#include <thread>

namespace vhbt::dashboard {

struct DashboardData {
    double speed_kmh = 0.0;
    double rpm = 0.0;
    double fuel_liters = 0.0;
    double adblue_liters = 0.0;
    double average_consumption = 0.0;
    double odometer_km = 0.0;
    double trip_km = 0.0;
    double fuel_range_km = 0.0;
    double oil_temp_c = 0.0;
    double water_temp_c = 0.0;

    int gear = 0;

    bool speed_valid = false;
    bool rpm_valid = false;
    bool gear_valid = false;
    bool consumption_valid = false;
    bool fuel_valid = false;
    bool adblue_valid = false;
    bool odometer_valid = false;
    bool trip_valid = false;
    bool range_valid = false;
    bool oil_valid = false;
    bool water_valid = false;

    bool low_beam = false;
    bool high_beam = false;
    bool parking_brake = false;
    bool seatbelt_fastened = false;
};

namespace detail {

inline constexpr wchar_t kWindowClass[] = L"VHBT_DigitalDashboard_Window";
inline constexpr UINT kRefreshMessage = WM_APP + 40;
inline constexpr UINT_PTR kTimerId = 40;
inline constexpr UINT_PTR kRenderTimerId = 41;

inline std::mutex g_dataMutex;
inline std::mutex g_lifecycleMutex;
inline DashboardData g_data{};
inline HWND g_window = nullptr;
inline HANDLE g_readyEvent = nullptr;
inline DWORD g_threadId = 0;
inline bool g_visible = true;
inline bool g_startSucceeded = false;
inline std::atomic<bool> g_running{ false };
inline std::thread g_thread;

inline COLORREF blue()   { return RGB(0, 125, 255); }
inline COLORREF bright() { return RGB(65, 165, 255); }
inline COLORREF white()  { return RGB(238, 245, 255); }
inline COLORREF muted()  { return RGB(135, 155, 180); }
inline COLORREF green()  { return RGB(30, 230, 100); }
inline COLORREF red()    { return RGB(255, 55, 65); }
inline COLORREF dark()   { return RGB(5, 12, 22); }

inline std::wstring number(double value, int decimals = 0) {
    wchar_t buffer[64]{};
    std::swprintf(buffer, 64, decimals == 0 ? L"%.0f" : L"%.1f", value);
    return buffer;
}

inline void draw_text(
    HDC dc,
    const std::wstring& value,
    RECT rect,
    int size,
    COLORREF color,
    UINT alignment = DT_CENTER,
    bool bold = true) {

    HFONT font = CreateFontW(
        -size, 0, 0, 0,
        bold ? FW_BOLD : FW_NORMAL,
        FALSE, FALSE, FALSE,
        DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE,
        L"Segoe UI"
    );

    HGDIOBJ oldFont = SelectObject(dc, font);

    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);

    DrawTextW(
        dc,
        value.c_str(),
        static_cast<int>(value.size()),
        &rect,
        alignment | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS
    );

    SelectObject(dc, oldFont);
    DeleteObject(font);
}

inline void draw_line(
    HDC dc, int x1, int y1, int x2, int y2,
    COLORREF color, int thickness = 1) {

    HPEN pen = CreatePen(PS_SOLID, thickness, color);
    HGDIOBJ oldPen = SelectObject(dc, pen);

    MoveToEx(dc, x1, y1, nullptr);
    LineTo(dc, x2, y2);

    SelectObject(dc, oldPen);
    DeleteObject(pen);
}

inline void draw_status(
    HDC dc,
    int x, int y, int width, int height,
    const wchar_t* label,
    bool active,
    COLORREF activeColor, COLORREF inactiveColor = muted()) {

    RECT r{ x, y, x + width, y + height };

    HBRUSH brush = CreateSolidBrush(
        active ? RGB(12, 35, 57) : RGB(13, 19, 29)
    );
    HPEN pen = CreatePen(
        PS_SOLID, 1,
        active ? activeColor : RGB(48, 65, 83)
    );

    HGDIOBJ oldBrush = SelectObject(dc, brush);
    HGDIOBJ oldPen = SelectObject(dc, pen);

    RoundRect(dc, r.left, r.top, r.right, r.bottom, 8, 8);

    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(brush);
    DeleteObject(pen);

    draw_text(
        dc, label, r, 9,
        active ? activeColor : inactiveColor,
        DT_CENTER
    );
}

inline void draw_bar(
    HDC dc, int x, int y, int width, int height,
    double fraction, COLORREF color) {

    RECT background{ x, y, x + width, y + height };
    HBRUSH bg = CreateSolidBrush(RGB(23, 35, 49));
    FillRect(dc, &background, bg);
    DeleteObject(bg);

    fraction = std::clamp(fraction, 0.0, 1.0);

    RECT foreground{
        x, y,
        x + static_cast<int>(width * fraction),
        y + height
    };

    HBRUSH fg = CreateSolidBrush(color);
    FillRect(dc, &foreground, fg);
    DeleteObject(fg);
}

inline void render(HDC dc, const RECT& client) {
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    if (width <= 0 || height <= 0) return;

    DashboardData data;
    {
        std::lock_guard<std::mutex> lock(g_dataMutex);
        data = g_data;
    }

    const double scale = std::clamp(height / 135.0, 0.72, 1.25);
    const auto px = [scale](double value) {
        return std::max(1, static_cast<int>(value * scale));
    };

    const int centerY = height * 40 / 100;
    const int radius = std::min(px(52), std::min(centerY - px(7), height - centerY - px(25)));
    const int leftCenterX = width * 11 / 100;
    const int rightCenterX = width * 89 / 100;

    RECT background{ 0, 0, width, height };
    HBRUSH bg = CreateSolidBrush(dark());
    FillRect(dc, &background, bg);
    DeleteObject(bg);

    RECT frame{ 3, 3, width - 3, height - 3 };
    HBRUSH frameBrush = CreateSolidBrush(RGB(9, 17, 29));
    HPEN framePen = CreatePen(PS_SOLID, px(2), blue());
    HGDIOBJ oldBrush = SelectObject(dc, frameBrush);
    HGDIOBJ oldPen = SelectObject(dc, framePen);
    RoundRect(dc, frame.left, frame.top, frame.right, frame.bottom, px(16), px(16));
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(frameBrush);
    DeleteObject(framePen);

    draw_line(dc, px(12), px(5), width - px(12), px(5), bright(), px(2));

    // Bal oldali sebességmérő.
    {
        const int cx = leftCenterX;
        const int cy = centerY;
        const int r = radius;

        HBRUSH dialBrush = CreateSolidBrush(RGB(5, 10, 18));
        HPEN dialPen = CreatePen(PS_SOLID, px(2), blue());
        HGDIOBJ ob = SelectObject(dc, dialBrush);
        HGDIOBJ op = SelectObject(dc, dialPen);
        Ellipse(dc, cx - r, cy - r, cx + r, cy + r);
        SelectObject(dc, ob);
        SelectObject(dc, op);
        DeleteObject(dialBrush);
        DeleteObject(dialPen);

        for (int i = 0; i <= 12; ++i) {
            const double angle = (-225.0 + i * 22.5) * 3.141592653589793 / 180.0;
            const int x1 = cx + static_cast<int>(std::cos(angle) * (r - px(5)));
            const int y1 = cy + static_cast<int>(std::sin(angle) * (r - px(5)));
            const int x2 = cx + static_cast<int>(std::cos(angle) * (r - px(12)));
            const int y2 = cy + static_cast<int>(std::sin(angle) * (r - px(12)));
            draw_line(dc, x1, y1, x2, y2, bright(), px(2));
        }

        const double speed = data.speed_valid ? std::fabs(data.speed_kmh) : 0.0;
        const double fraction = std::clamp(speed / 240.0, 0.0, 1.0);
        const double needleAngle = (-225.0 + fraction * 270.0) * 3.141592653589793 / 180.0;
        const int nx = cx + static_cast<int>(std::cos(needleAngle) * (r - px(17)));
        const int ny = cy + static_cast<int>(std::sin(needleAngle) * (r - px(17)));

        draw_line(dc, cx, cy, nx, ny, bright(), px(3));

        HBRUSH hub = CreateSolidBrush(white());
        HGDIOBJ old = SelectObject(dc, hub);
        Ellipse(dc, cx - px(4), cy - px(4), cx + px(4), cy + px(4));
        SelectObject(dc, old);
        DeleteObject(hub);

        draw_text(dc,
            data.speed_valid ? number(speed) : L"--",
            RECT{ cx - r + px(5), cy - px(19), cx + r - px(5), cy + px(9) },
            px(23), white());

        draw_text(dc, L"km/h",
            RECT{ cx - r + px(5), cy + px(8), cx + r - px(5), cy + px(25) },
            px(10), bright());
    }

    // Középső fedélzeti információs panel.
    const int panelLeft = width * 23 / 100;
    const int panelRight = width * 77 / 100;
    const int panelTop = px(7);
    const int panelBottom = height - px(29);

    RECT panel{ panelLeft, panelTop, panelRight, panelBottom };
    HBRUSH panelBrush = CreateSolidBrush(RGB(8, 16, 27));
    HPEN panelPen = CreatePen(PS_SOLID, px(1), RGB(0, 90, 165));
    oldBrush = SelectObject(dc, panelBrush);
    oldPen = SelectObject(dc, panelPen);
    RoundRect(dc, panel.left, panel.top, panel.right, panel.bottom, px(10), px(10));
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(panelBrush);
    DeleteObject(panelPen);

    draw_text(dc, L"VH-BT DIGITAL DRIVER ASSISTANT",
        RECT{ panelLeft + px(8), panelTop, panelRight - px(8), panelTop + px(13) },
        px(9), bright(), DT_LEFT);

    const int col1 = panelLeft + px(9);
    const int col2 = panelLeft + (panelRight - panelLeft) / 3;
    const int col3 = panelLeft + (panelRight - panelLeft) * 2 / 3;
    const int row1 = panelTop + px(15);
    const int row2 = panelTop + px(42);

    draw_text(dc, L"ÜZEMANYAG",
        RECT{ col1, row1, col2 - px(3), row1 + px(10) }, px(8), muted(), DT_LEFT);
    draw_text(dc, data.fuel_valid ? number(data.fuel_liters, 1) + L" L" : L"--",
        RECT{ col1, row1 + px(9), col2 - px(3), row1 + px(23) }, px(12), white(), DT_LEFT);

    draw_text(dc, L"ADBLUE",
        RECT{ col2, row1, col3 - px(3), row1 + px(10) }, px(8), muted(), DT_LEFT);
    draw_text(dc, data.adblue_valid ? number(data.adblue_liters, 1) + L" L" : L"--",
        RECT{ col2, row1 + px(9), col3 - px(3), row1 + px(23) }, px(12), bright(), DT_LEFT);

    draw_text(dc, L"HATÓTÁV",
        RECT{ col3, row1, panelRight - px(7), row1 + px(10) }, px(8), muted(), DT_LEFT);
    draw_text(dc, data.range_valid ? number(data.fuel_range_km) + L" km" : L"--",
        RECT{ col3, row1 + px(9), panelRight - px(7), row1 + px(23) }, px(12), white(), DT_LEFT);

    draw_line(dc, panelLeft + px(7), row2 - px(3), panelRight - px(7), row2 - px(3),
        RGB(0, 65, 115), px(1));

    draw_text(dc, L"FOGYASZTÁS",
        RECT{ col1, row2, col2 - px(3), row2 + px(9) }, px(8), muted(), DT_LEFT);
    draw_text(dc, data.consumption_valid
        ? number(data.average_consumption * 100.0, 1)
        : L"--",
        RECT{ col1, row2 + px(8), col2 - px(3), row2 + px(17) }, px(11), white(), DT_LEFT);
    draw_text(dc, L"L/100 km",
        RECT{ col1, row2 + px(17), col2 - px(3), row2 + px(25) }, px(7), muted(), DT_LEFT);

    draw_text(dc, L"OLAJHŐFOK",
        RECT{ col2, row2, col3 - px(3), row2 + px(9) }, px(8), muted(), DT_LEFT);
    draw_text(dc, data.oil_valid ? number(data.oil_temp_c) + L" °C" : L"--",
        RECT{ col2, row2 + px(8), col3 - px(3), row2 + px(17) }, px(10), white(), DT_LEFT);

    draw_text(dc, L"VÍZHŐFOK",
        RECT{ col3, row2, panelRight - px(7), row2 + px(9) }, px(8), muted(), DT_LEFT);
    draw_text(dc, data.water_valid ? number(data.water_temp_c) + L" °C" : L"--",
        RECT{ col3, row2 + px(8), panelRight - px(7), row2 + px(17) }, px(10), white(), DT_LEFT);

    // Alsó visszajelzők.
    const int statusY = panelBottom - px(16);
    const int statusGap = px(3);
    const int statusWidth = (panelRight - panelLeft - px(20) - statusGap * 3) / 4;
    draw_status(dc, panelLeft + px(7), statusY, statusWidth, px(12),
        L"TÁV", data.high_beam, bright());
    draw_status(dc, panelLeft + px(7) + statusWidth + statusGap, statusY,
        statusWidth, px(12), L"TOMP", data.low_beam, green());
    draw_status(dc, panelLeft + px(7) + (statusWidth + statusGap) * 2, statusY,
        statusWidth, px(12), L"ÖV", data.seatbelt_fastened, green(), red());
    draw_status(dc, panelLeft + px(7) + (statusWidth + statusGap) * 3, statusY,
        statusWidth, px(12), L"PARK", data.parking_brake, bright());

    // Jobb oldali fordulatszámmérő.
    {
        const int cx = rightCenterX;
        const int cy = centerY;
        const int r = radius;

        HBRUSH dialBrush = CreateSolidBrush(RGB(5, 10, 18));
        HPEN dialPen = CreatePen(PS_SOLID, px(2), blue());
        HGDIOBJ ob = SelectObject(dc, dialBrush);
        HGDIOBJ op = SelectObject(dc, dialPen);
        Ellipse(dc, cx - r, cy - r, cx + r, cy + r);
        SelectObject(dc, ob);
        SelectObject(dc, op);
        DeleteObject(dialBrush);
        DeleteObject(dialPen);

        for (int i = 0; i <= 10; ++i) {
            const double angle = (-225.0 + i * 27.0) * 3.141592653589793 / 180.0;
            const int x1 = cx + static_cast<int>(std::cos(angle) * (r - px(5)));
            const int y1 = cy + static_cast<int>(std::sin(angle) * (r - px(5)));
            const int x2 = cx + static_cast<int>(std::cos(angle) * (r - px(12)));
            const int y2 = cy + static_cast<int>(std::sin(angle) * (r - px(12)));
            draw_line(dc, x1, y1, x2, y2, bright(), px(2));
        }

        const double rpm = data.rpm_valid ? data.rpm : 0.0;
        const double fraction = std::clamp(rpm / 3000.0, 0.0, 1.0);
        const double angle = (-225.0 + fraction * 270.0) * 3.141592653589793 / 180.0;
        const int nx = cx + static_cast<int>(std::cos(angle) * (r - px(17)));
        const int ny = cy + static_cast<int>(std::sin(angle) * (r - px(17)));
        draw_line(dc, cx, cy, nx, ny, bright(), px(3));

        HBRUSH hub = CreateSolidBrush(white());
        HGDIOBJ old = SelectObject(dc, hub);
        Ellipse(dc, cx - px(4), cy - px(4), cx + px(4), cy + px(4));
        SelectObject(dc, old);
        DeleteObject(hub);

        draw_text(dc, data.rpm_valid ? number(rpm) : L"--",
            RECT{ cx - r + px(5), cy - px(19), cx + r - px(5), cy + px(7) },
            px(20), white());

        std::wstring gearText = L"--";
        if (data.gear_valid) {
            if (data.gear == 0) gearText = L"N";
            else if (data.gear < 0) gearText = L"R";
            else gearText = L"D" + std::to_wstring(data.gear);
        }

        draw_text(dc, gearText,
            RECT{ cx - r + px(5), cy + px(17), cx + r - px(5), cy + r - px(3) },
            px(13), bright());
    }

    // Alsó VH-BT márkajelzés.
    const int stripY = height - px(22);
    draw_line(dc, px(12), stripY - px(4), width - px(12), stripY - px(4),
        RGB(0, 75, 145), px(1));

    draw_text(dc, L"VH-BT TRANSPORT",
        RECT{ px(15), stripY - px(1), width / 3, height - px(5) },
        px(9), bright(), DT_LEFT);

    draw_text(dc, data.odometer_valid
        ? L"ÓRA: " + number(data.odometer_km) + L" km" : L"ÓRA: --",
        RECT{ width / 3, stripY - px(1), width * 2 / 3, height - px(5) },
        px(9), white());

    draw_text(dc, data.trip_valid
        ? L"MENET: " + number(data.trip_km, 1) + L" km" : L"MENET: --",
        RECT{ width * 2 / 3, stripY - px(1), width - px(15), height - px(5) },
        px(9), bright(), DT_RIGHT);
}

struct WindowSearch {
    DWORD processId = 0;
    HWND best = nullptr;
    long long bestArea = 0;
};

inline BOOL CALLBACK enum_game_window(HWND hwnd, LPARAM parameter) {
    auto* search = reinterpret_cast<WindowSearch*>(parameter);

    if (!IsWindowVisible(hwnd)) return TRUE;
    if (hwnd == g_window) return TRUE;
    if (GetWindow(hwnd, GW_OWNER) != nullptr) return TRUE;

    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((style & WS_EX_TOOLWINDOW) != 0) return TRUE;

    DWORD processId = 0;
    GetWindowThreadProcessId(hwnd, &processId);

    if (processId != search->processId) return TRUE;

    RECT rect{};
    if (!GetWindowRect(hwnd, &rect)) return TRUE;

    const long long area =
        static_cast<long long>(rect.right - rect.left) *
        static_cast<long long>(rect.bottom - rect.top);

    if (area > search->bestArea) {
        search->bestArea = area;
        search->best = hwnd;
    }

    return TRUE;
}

inline HWND find_game_window() {
    WindowSearch search{};
    search.processId = GetCurrentProcessId();
    EnumWindows(enum_game_window, reinterpret_cast<LPARAM>(&search));
    return search.best;
}

inline void update_position_and_visibility(HWND hwnd) {
    bool wanted = false;
    {
        std::lock_guard<std::mutex> lock(g_dataMutex);
        wanted = g_visible;
    }

    HWND gameWindow = find_game_window();
    HWND foreground = GetForegroundWindow();

    const bool gameActive =
        wanted &&
        gameWindow != nullptr &&
        foreground == gameWindow &&
        !IsIconic(gameWindow);

    if (!gameActive) {
        ShowWindow(hwnd, SW_HIDE);
        return;
    }

    RECT client{};
    if (!GetClientRect(gameWindow, &client)) {
        ShowWindow(hwnd, SW_HIDE);
        return;
    }

    POINT origin{ 0, 0 };
    if (!ClientToScreen(gameWindow, &origin)) {
        ShowWindow(hwnd, SW_HIDE);
        return;
    }

    const int clientWidth = client.right - client.left;
    const int clientHeight = client.bottom - client.top;

    const int overlayHeight = std::clamp(
        static_cast<int>(clientHeight * 0.13),
        96,
        175
    );

    SetWindowPos(
        hwnd,
        HWND_TOPMOST,
        origin.x,
        origin.y + clientHeight - overlayHeight,
        clientWidth,
        overlayHeight,
        SWP_NOACTIVATE | SWP_SHOWWINDOW
    );

    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
}

inline LRESULT CALLBACK window_proc(
    HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {

    switch (message) {
    case WM_CREATE:
        SetTimer(hwnd, kTimerId, 250, nullptr);
        return 0;

    case WM_TIMER:
        if (wParam == kTimerId) {
            update_position_and_visibility(hwnd);
        }
        return 0;

    case kRefreshMessage:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_NCHITTEST:
        return HTTRANSPARENT;

    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;

    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(hwnd, &paint);

        RECT client{};
        GetClientRect(hwnd, &client);
        render(dc, client);

        EndPaint(hwnd, &paint);
        return 0;
    }

    case WM_DESTROY:
        KillTimer(hwnd, kTimerId);
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(hwnd, message, wParam, lParam);
}

inline void window_thread() noexcept {
    g_threadId = GetCurrentThreadId();
    HWND hwnd = nullptr;
    bool readySignaled = false;

    try {
        MSG initialMessage{};
        PeekMessageW(&initialMessage, nullptr, WM_USER, WM_USER, PM_NOREMOVE);

        HINSTANCE instance = GetModuleHandleW(nullptr);
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = window_proc;
        wc.hInstance = instance;
        wc.lpszClassName = kWindowClass;

        // Javítva: Unicode-kompatibilis kurzorbetöltés.
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));

        if (!RegisterClassExW(&wc) &&
            GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            g_startSucceeded = false;
            SetEvent(g_readyEvent);
            readySignaled = true;
        }
        else {
            hwnd = CreateWindowExW(
                WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW |
                WS_EX_NOACTIVATE | WS_EX_TOPMOST,
                kWindowClass,
                L"VH-BT Digital Dashboard",
                WS_POPUP,
                0, 0, 800, 120,
                nullptr, nullptr, instance, nullptr
            );

            {
                std::lock_guard<std::mutex> lock(g_dataMutex);
                g_window = hwnd;
            }

            g_startSucceeded = hwnd != nullptr;

            if (hwnd) {
                SetLayeredWindowAttributes(hwnd, 0, 242, LWA_ALPHA);
                ShowWindow(hwnd, SW_HIDE);
            }

            SetEvent(g_readyEvent);
            readySignaled = true;

            if (hwnd) {
                MSG message{};
                while (GetMessageW(&message, nullptr, 0, 0) > 0) {
                    TranslateMessage(&message);
                    DispatchMessageW(&message);
                }
                if (IsWindow(hwnd)) DestroyWindow(hwnd);
            }
        }
    }
    catch (...) {
        g_startSucceeded = false;
        if (hwnd && IsWindow(hwnd)) DestroyWindow(hwnd);
        if (!readySignaled && g_readyEvent) {
            SetEvent(g_readyEvent);
            readySignaled = true;
        }
    }

    try {
        std::lock_guard<std::mutex> lock(g_dataMutex);
        g_window = nullptr;
    }
    catch (...) {
    }

    g_threadId = 0;
}

} // namespace detail

inline bool start() {
    std::lock_guard<std::mutex> lifecycle(detail::g_lifecycleMutex);

    if (detail::g_running.load()) return true;

    detail::g_readyEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!detail::g_readyEvent) return false;

    detail::g_startSucceeded = false;
    detail::g_running.store(true);

    try {
        detail::g_thread = std::thread(detail::window_thread);
    }
    catch (...) {
        detail::g_running.store(false);
        CloseHandle(detail::g_readyEvent);
        detail::g_readyEvent = nullptr;
        return false;
    }

    const DWORD waitResult = WaitForSingleObject(detail::g_readyEvent, INFINITE);

    CloseHandle(detail::g_readyEvent);
    detail::g_readyEvent = nullptr;

    if (waitResult != WAIT_OBJECT_0 || !detail::g_startSucceeded) {
        detail::g_running.store(false);

        if (detail::g_thread.joinable()) {
            if (detail::g_threadId != 0) {
                PostThreadMessageW(detail::g_threadId, WM_QUIT, 0, 0);
            }
            detail::g_thread.join();
        }

        return false;
    }

    return true;
}

inline void stop() {
    std::lock_guard<std::mutex> lifecycle(detail::g_lifecycleMutex);

    if (!detail::g_running.exchange(false)) return;

    if (detail::g_threadId != 0) {
        PostThreadMessageW(detail::g_threadId, WM_QUIT, 0, 0);
    }

    if (detail::g_thread.joinable()) {
        detail::g_thread.join();
    }
}

inline void update(const DashboardData& data) {
    HWND hwnd = nullptr;

    {
        std::lock_guard<std::mutex> lock(detail::g_dataMutex);
        detail::g_data = data;
        hwnd = detail::g_window;
    }

    if (hwnd) {
        PostMessageW(hwnd, detail::kRefreshMessage, 0, 0);
    }
}

inline void set_visible(bool visible) {
    HWND hwnd = nullptr;

    {
        std::lock_guard<std::mutex> lock(detail::g_dataMutex);
        detail::g_visible = visible;
        hwnd = detail::g_window;
    }

    if (hwnd) {
        PostMessageW(hwnd, detail::kRefreshMessage, 0, 0);
    }
}

inline void toggle_visible() {
    HWND hwnd = nullptr;

    {
        std::lock_guard<std::mutex> lock(detail::g_dataMutex);
        detail::g_visible = !detail::g_visible;
        hwnd = detail::g_window;
    }

    if (hwnd) {
        PostMessageW(hwnd, detail::kRefreshMessage, 0, 0);
    }
}

} // namespace vhbt::dashboard
