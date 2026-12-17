//---------------------------------------------
// @file: platform/windows/src/main_win32.cpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Native Windows 10/11 dark-themed Win32 + Direct2D/Direct3D11 GUI host for KiloCW (3-pane waterfall, chat-room RX/TX with Ctrl+I SAIT bar, and ADIF 3.1.4 QSL logger).
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------
// Copyright (c) 2026 John Durham (KD8UFZ)

#if !defined(_WIN32)
// Non-Windows stub so cross-platform linters parse this translation unit.
int main() { return 0; }
#else

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <d2d1.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <dwmapi.h>
#include <dwrite.h>
#include <dxgi1_2.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "kilocw/engine.hpp"
#include "kilocw_windows/audio_wasapi.hpp"
#include "kilocw_windows/serial_win32.hpp"

namespace {

// Resource & Win32 Control Identifiers
constexpr UINT kIconResourceId = 101;
constexpr UINT kTimerPollId = 1;
constexpr UINT kTimerWatchdogId = 2;
constexpr UINT kMsgAudioHotPlug = WM_APP + 1;

// Top Bar Control IDs
constexpr int kIdComboAudio = 1001;
constexpr int kIdBtnAudioStart = 1002;
constexpr int kIdBtnMonitor = 1003;
constexpr int kIdSliderMonVol = 1004;
constexpr int kIdComboPitch = 1005;
constexpr int kIdBtnTestSignal = 1006;
constexpr int kIdComboComPort = 1007;
constexpr int kIdBtnConnectKeyer = 1008;
constexpr int kIdBtnSimKeyer = 1009;
constexpr int kIdBtnToggleQsl = 1010;
constexpr int kIdBtnSnapPitch = 1011;
constexpr int kIdComboOutput = 1012;

// Chat & Inline TX Bar Control IDs
constexpr int kIdEditTxInput = 1101;
constexpr int kIdChkSait = 1102;
constexpr int kIdBtnTxSend = 1103;
constexpr int kIdBtnTxAbort = 1104;
constexpr int kIdBtnClearChat = 1105;
constexpr int kIdBtnPrintPdf = 1106;

// Right-Hand QSL / ADIF 3.1.4 Logger Control IDs
constexpr int kIdEditCallsign = 1201;
constexpr int kIdEditFreq = 1202;
constexpr int kIdEditRstSent = 1203;
constexpr int kIdEditRstRcvd = 1204;
constexpr int kIdEditContest = 1205;
constexpr int kIdEditNotes = 1206;
constexpr int kIdBtnLogQso = 1207;
constexpr int kIdBtnExportAll = 1208;
constexpr int kIdBtnExportContest = 1209;
constexpr int kIdBtnExportDate = 1210;
constexpr int kIdListQsos = 1211;
constexpr int kIdEditDateFrom = 1212;
constexpr int kIdEditDateTo = 1213;

// Menu Command IDs
constexpr int kIdMenuToggleTx = 2001;
constexpr int kIdMenuToggleQsl = 2002;
constexpr int kIdMenuExportAdif = 2003;
constexpr int kIdMenuPrintPdf = 2004;
constexpr int kIdMenuReportGitHub = 2005;
constexpr int kIdMenuEmailMaintainer = 2006;
constexpr int kIdMenuExit = 2007;

// Waterfall Geometry & Color Palette Constants
constexpr int kWfWidth = static_cast<int>(kilocw::kWaterfallBins);  // 256 bins across 200..1200 Hz
constexpr int kWfHeight = 180;
constexpr int kTopBarHeight = 46;
constexpr int kLevelStripWidth = 22;
constexpr int kQslPaneWidth = 310;
constexpr int kTxBarHeight = 36;
constexpr int kChatToolbarHeight = 30;
constexpr int kStatusBarHeight = 24;

// Dark Theme GDI Colors
constexpr COLORREF kColBgWindow = RGB(12, 16, 24);
constexpr COLORREF kColBgPanel = RGB(18, 24, 36);
constexpr COLORREF kColBgInput = RGB(24, 32, 48);
constexpr COLORREF kColFgText = RGB(226, 236, 248);
constexpr COLORREF kColFgAccent = RGB(56, 210, 245);

/// @brief Converts UTF-8 `std::string` to UTF-16 `std::wstring` for Win32 Unicode APIs.
std::wstring to_wide(const std::string& s) {
    if (s.empty()) {
        return {};
    }
    const int n = ::MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (n <= 1) {
        return {};
    }
    std::wstring out(static_cast<size_t>(n - 1), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), n);
    return out;
}

/// @brief Converts UTF-16 `std::wstring` to UTF-8 `std::string`.
std::string to_utf8(const std::wstring& w) {
    if (w.empty()) {
        return {};
    }
    const int n = ::WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) {
        return {};
    }
    std::string out(static_cast<size_t>(n - 1), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, out.data(), n, nullptr, nullptr);
    return out;
}

/// @brief Reads the UTF-8 text currently entered in a Win32 edit control.
std::string get_edit_text_utf8(HWND hEdit) {
    const int len = ::GetWindowTextLengthW(hEdit);
    if (len <= 0) {
        return {};
    }
    std::wstring buf(static_cast<size_t>(len + 1), L'\0');
    ::GetWindowTextW(hEdit, buf.data(), len + 1);
    buf.resize(static_cast<size_t>(len));
    return to_utf8(buf);
}

/// @brief Maps a normalized waterfall intensity `[0.0, 1.0]` to KiloCW's BGRA thermal/cyan/amber palette.
uint32_t waterfall_bgra(float norm) {
    const float v = std::clamp(norm, 0.0f, 1.0f);
    float r = 0.0f, g = 0.0f, b = 0.0f;
    if (v < 0.25f) {
        const float t = v / 0.25f;
        r = 0.03f + 0.02f * t;
        g = 0.05f + 0.14f * t;
        b = 0.10f + 0.26f * t;
    } else if (v < 0.55f) {
        const float t = (v - 0.25f) / 0.30f;
        r = 0.05f + 0.12f * t;
        g = 0.19f + 0.56f * t;
        b = 0.36f + 0.52f * t;
    } else if (v < 0.82f) {
        const float t = (v - 0.55f) / 0.27f;
        r = 0.17f + 0.81f * t;
        g = 0.75f + 0.10f * t;
        b = 0.88f - 0.74f * t;
    } else {
        const float t = (v - 0.82f) / 0.18f;
        r = 0.98f + 0.02f * t;
        g = 0.85f + 0.15f * t;
        b = 0.14f + 0.86f * t;
    }
    const auto B = static_cast<uint32_t>(std::clamp(b * 255.0f, 0.0f, 255.0f));
    const auto G = static_cast<uint32_t>(std::clamp(g * 255.0f, 0.0f, 255.0f));
    const auto R = static_cast<uint32_t>(std::clamp(r * 255.0f, 0.0f, 255.0f));
    return (0xFFu << 24) | (R << 16) | (G << 8) | B;
}

/// @brief Resolves `%USERPROFILE%\Documents\KiloCW\kilocw_log.adi` for persistent ADIF 3.1.4 logging.
std::string default_windows_log_path() {
    PWSTR docs = nullptr;
    std::filesystem::path base;
    if (SUCCEEDED(::SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &docs)) && docs) {
        base = std::filesystem::path(docs);
        ::CoTaskMemFree(docs);
    } else if (const char* profile = std::getenv("USERPROFILE")) {
        base = std::filesystem::path(profile) / "Documents";
    } else {
        base = std::filesystem::current_path();
    }
    const auto dir = base / "KiloCW";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return (dir / "kilocw_log.adi").string();
}

/// @brief Main application controller owning the C++20 engine, WASAPI/Serial HALs, Direct2D/D3D11 renderer, and Win32 controls.
class KiloCwWin32App {
public:
    KiloCwWin32App() : engine_(kilocw::kDefaultSampleRate) {
        wf_pixels_.assign(static_cast<size_t>(kWfWidth * kWfHeight), waterfall_bgra(0.0f));
    }

    ~KiloCwWin32App() {
        shutdown();
    }

    /// @brief Creates the main window, Direct2D/Direct3D11 resources, native controls, and auto-starts highest-priority audio.
    bool init(HINSTANCE hInst, int nCmdShow) {
        hinst_ = hInst;
        engine_.set_log_path(default_windows_log_path());
        engine_.set_lock_frequency(lock_hz_);
        engine_.set_sidetone_frequency(lock_hz_);

        INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_BAR_CLASSES | ICC_STANDARD_CLASSES | ICC_LISTVIEW_CLASSES };
        ::InitCommonControlsEx(&icc);

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = &KiloCwWin32App::static_wnd_proc;
        wc.hInstance = hInst;
        wc.hIcon = static_cast<HICON>(::LoadImageW(hInst, MAKEINTRESOURCEW(kIconResourceId), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE | LR_SHARED));
        wc.hIconSm = static_cast<HICON>(::LoadImageW(hInst, MAKEINTRESOURCEW(kIconResourceId), IMAGE_ICON, 16, 16, LR_SHARED));
        wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = ::CreateSolidBrush(kColBgWindow);
        wc.lpszClassName = L"KiloCWMainWindowClass";
        if (!::RegisterClassExW(&wc)) {
            return false;
        }

        hwnd_ = ::CreateWindowExW(
            0,
            wc.lpszClassName,
            L"KiloCW v1.0.0-Alpha — Native CW Decoder, Keyer & ADIF 3.1.4 Logger",
            WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
            CW_USEDEFAULT, CW_USEDEFAULT, 1280, 760,
            nullptr, create_menu_bar(), hInst, this);
        if (!hwnd_) {
            return false;
        }

        // DWMWA_USE_IMMERSIVE_DARK_MODE (20) enables the dark title bar on Windows 10 20H1+ / 11.
        BOOL dark_mode = TRUE;
        ::DwmSetWindowAttribute(hwnd_, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark_mode, sizeof(dark_mode));

        brush_bg_ = ::CreateSolidBrush(kColBgWindow);
        brush_panel_ = ::CreateSolidBrush(kColBgPanel);
        brush_input_ = ::CreateSolidBrush(kColBgInput);
        ui_font_ = ::CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                 DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        mono_font_ = ::CreateFontW(-14, 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                   OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                   FIXED_PITCH | FF_MODERN, L"Consolas");

        create_controls();
        init_graphics_factories();
        layout_controls();

        refresh_audio_devices(true);
        refresh_com_ports(true);
        refresh_qso_list();

        audio_.start_device_change_monitoring([this]() {
            if (hwnd_) {
                ::PostMessageW(hwnd_, kMsgAudioHotPlug, 0, 0);
            }
        });

        // 60 Hz UI/waterfall poll timer and 500 ms audio stall watchdog.
        ::SetTimer(hwnd_, kTimerPollId, 16, nullptr);
        ::SetTimer(hwnd_, kTimerWatchdogId, 500, nullptr);

        ::ShowWindow(hwnd_, nCmdShow);
        ::UpdateWindow(hwnd_);
        return true;
    }

    /// @brief Runs the Win32 message loop with global keyboard accelerators (`Ctrl+I`, `Ctrl+L`, `Esc`, arrows).
    int run() {
        MSG msg{};
        while (::GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (msg.message == WM_KEYDOWN) {
                const bool ctrl = (::GetKeyState(VK_CONTROL) & 0x8000) != 0;
                if (ctrl && msg.wParam == 'I') {
                    toggle_tx_bar();
                    continue;
                }
                if (ctrl && msg.wParam == 'L') {
                    toggle_qsl_pane();
                    continue;
                }
                if (msg.wParam == VK_ESCAPE) {
                    if (handle_escape_key()) {
                        continue;
                    }
                }
                if (msg.hwnd != edit_tx_ && msg.hwnd != edit_call_ && msg.hwnd != edit_freq_ &&
                    msg.hwnd != edit_notes_ && msg.hwnd != edit_contest_ &&
                    msg.hwnd != edit_rst_s_ && msg.hwnd != edit_rst_r_) {
                    if (msg.wParam == VK_LEFT) {
                        set_lock_frequency(lock_hz_ - 5.0f);
                        continue;
                    }
                    if (msg.wParam == VK_RIGHT) {
                        set_lock_frequency(lock_hz_ + 5.0f);
                        continue;
                    }
                }
            }
            ::TranslateMessage(&msg);
            ::DispatchMessageW(&msg);
        }
        return static_cast<int>(msg.wParam);
    }

    /// @brief Releases audio/serial handles, timers, Direct2D/Direct3D11 devices, and GDI objects cleanly.
    void shutdown() {
        audio_.stop_device_change_monitoring();
        audio_.stop_input();
        audio_.stop_output();
        engine_.set_external_keyer(nullptr);
        serial_keyer_.close();

        release_render_target();
        if (d3d_ctx_) { d3d_ctx_->Release(); d3d_ctx_ = nullptr; }
        if (d3d_dev_) { d3d_dev_->Release(); d3d_dev_ = nullptr; }
        if (dwrite_fmt_) { dwrite_fmt_->Release(); dwrite_fmt_ = nullptr; }
        if (dwrite_mono_) { dwrite_mono_->Release(); dwrite_mono_ = nullptr; }
        if (dwrite_factory_) { dwrite_factory_->Release(); dwrite_factory_ = nullptr; }
        if (d2d_factory_) { d2d_factory_->Release(); d2d_factory_ = nullptr; }

        if (ui_font_) { ::DeleteObject(ui_font_); ui_font_ = nullptr; }
        if (mono_font_) { ::DeleteObject(mono_font_); mono_font_ = nullptr; }
        if (brush_bg_) { ::DeleteObject(brush_bg_); brush_bg_ = nullptr; }
        if (brush_panel_) { ::DeleteObject(brush_panel_); brush_panel_ = nullptr; }
        if (brush_input_) { ::DeleteObject(brush_input_); brush_input_ = nullptr; }
    }

private:
    /// @brief Constructs the Win32 menu bar (File, CW, Help with GitHub Issues & Maintainer Email).
    HMENU create_menu_bar() {
        HMENU bar = ::CreateMenu();
        HMENU file_m = ::CreatePopupMenu();
        ::AppendMenuW(file_m, MF_STRING, kIdMenuExportAdif, L"Export All ADIF 3.1.4…");
        ::AppendMenuW(file_m, MF_STRING, kIdMenuPrintPdf, L"Print / Export Chat Transcript (PDF)…");
        ::AppendMenuW(file_m, MF_SEPARATOR, 0, nullptr);
        ::AppendMenuW(file_m, MF_STRING, kIdMenuExit, L"E&xit");
        ::AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(file_m), L"&File");

        HMENU cw_m = ::CreatePopupMenu();
        ::AppendMenuW(cw_m, MF_STRING, kIdMenuToggleTx, L"Toggle Inline TX Bar\tCtrl+I");
        ::AppendMenuW(cw_m, MF_STRING, kIdMenuToggleQsl, L"Toggle QSL Logger Pane\tCtrl+L");
        ::AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(cw_m), L"&CW");

        HMENU help_m = ::CreatePopupMenu();
        ::AppendMenuW(help_m, MF_STRING, kIdMenuReportGitHub, L"Report Issue on GitHub…");
        ::AppendMenuW(help_m, MF_STRING, kIdMenuEmailMaintainer, L"Email Error Report (kilo.kilo.delta8@gmail.com)…");
        ::AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(help_m), L"&Help");
        return bar;
    }

    /// @brief Creates all native Win32 child controls for the top bar, inline TX bar, and QSL logger pane.
    void create_controls() {
        auto make_ctrl = [&](LPCWSTR cls, LPCWSTR text, DWORD style, int id, HFONT font) -> HWND {
            HWND h = ::CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style,
                                       0, 0, 10, 10, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hinst_, nullptr);
            if (h && font) {
                ::SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
            }
            return h;
        };

        // Top audio & keyer bar controls
        combo_audio_ = make_ctrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, kIdComboAudio, ui_font_);
        btn_audio_ = make_ctrl(L"BUTTON", L"Stop Audio", BS_PUSHBUTTON, kIdBtnAudioStart, ui_font_);
        btn_mon_ = make_ctrl(L"BUTTON", L"MON OFF", BS_PUSHBUTTON, kIdBtnMonitor, ui_font_);
        combo_output_ = make_ctrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, kIdComboOutput, ui_font_);
        slider_mon_ = make_ctrl(TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_NOTICKS, kIdSliderMonVol, ui_font_);
        ::SendMessageW(slider_mon_, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
        ::SendMessageW(slider_mon_, TBM_SETPOS, TRUE, 65);

        combo_pitch_ = make_ctrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, kIdComboPitch, ui_font_);
        for (int hz : { 200, 300, 400, 500, 600, 650, 700, 750 }) {
            wchar_t lbl[16];
            std::swprintf(lbl, 16, L"%d Hz", hz);
            ::SendMessageW(combo_pitch_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(lbl));
        }
        ::SendMessageW(combo_pitch_, CB_SETCURSEL, 6, 0);  // 700 Hz default

        btn_snap_ = make_ctrl(L"BUTTON", L"SNAP", BS_PUSHBUTTON, kIdBtnSnapPitch, ui_font_);
        btn_test_ = make_ctrl(L"BUTTON", L"Test Sig", BS_PUSHBUTTON, kIdBtnTestSignal, ui_font_);
        combo_com_ = make_ctrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, kIdComboComPort, ui_font_);
        btn_keyer_ = make_ctrl(L"BUTTON", L"Connect COM", BS_PUSHBUTTON, kIdBtnConnectKeyer, ui_font_);
        btn_sim_keyer_ = make_ctrl(L"BUTTON", L"Sim Keyer", BS_PUSHBUTTON, kIdBtnSimKeyer, ui_font_);
        btn_qsl_toggle_ = make_ctrl(L"BUTTON", L"Hide QSL", BS_PUSHBUTTON, kIdBtnToggleQsl, ui_font_);

        // Chat toolbar buttons
        btn_clear_chat_ = make_ctrl(L"BUTTON", L"Clear Chat", BS_PUSHBUTTON, kIdBtnClearChat, ui_font_);
        btn_print_pdf_ = make_ctrl(L"BUTTON", L"Export PDF / Print", BS_PUSHBUTTON, kIdBtnPrintPdf, ui_font_);

        // Bottom TX bar stays visible but disabled until a USB or simulated keyer connects.
        edit_tx_ = make_ctrl(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, kIdEditTxInput, mono_font_);
        orig_tx_edit_proc_ = reinterpret_cast<WNDPROC>(
            ::SetWindowLongPtrW(edit_tx_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&KiloCwWin32App::tx_edit_subclass_proc)));
        ::SetWindowLongPtrW(edit_tx_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        chk_sait_ = make_ctrl(L"BUTTON", L"SAIT", BS_AUTOCHECKBOX, kIdChkSait, ui_font_);
        btn_tx_send_ = make_ctrl(L"BUTTON", L"Send", BS_PUSHBUTTON, kIdBtnTxSend, ui_font_);
        btn_tx_abort_ = make_ctrl(L"BUTTON", L"ABORT (Esc)", BS_PUSHBUTTON, kIdBtnTxAbort, ui_font_);
        update_tx_bar_enabled();

        // Right-hand QSL & ADIF 3.1.4 logger controls
        lbl_qsl_title_ = make_ctrl(L"STATIC", L"QSL / ADIF 3.1.4 LOGGER", 0, 0, ui_font_);
        edit_call_ = make_ctrl(L"EDIT", L"", WS_BORDER | ES_UPPERCASE | ES_AUTOHSCROLL, kIdEditCallsign, mono_font_);
        ::SendMessageW(edit_call_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"CALLSIGN (e.g. W1AW)"));
        edit_freq_ = make_ctrl(L"EDIT", L"7.030", WS_BORDER | ES_AUTOHSCROLL, kIdEditFreq, mono_font_);
        edit_rst_r_ = make_ctrl(L"EDIT", L"599", WS_BORDER | ES_AUTOHSCROLL, kIdEditRstRcvd, mono_font_);
        edit_rst_s_ = make_ctrl(L"EDIT", L"599", WS_BORDER | ES_AUTOHSCROLL, kIdEditRstSent, mono_font_);
        orig_rst_proc_ = reinterpret_cast<WNDPROC>(
            ::SetWindowLongPtrW(edit_rst_r_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&KiloCwWin32App::smart_rst_subclass_proc)));
        ::SetWindowLongPtrW(edit_rst_r_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        (void)::SetWindowLongPtrW(edit_rst_s_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&KiloCwWin32App::smart_rst_subclass_proc));
        ::SetWindowLongPtrW(edit_rst_s_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        edit_contest_ = make_ctrl(L"EDIT", L"", WS_BORDER | ES_UPPERCASE | ES_AUTOHSCROLL, kIdEditContest, mono_font_);
        ::SendMessageW(edit_contest_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"CONTEST / POTA (optional)"));
        edit_notes_ = make_ctrl(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, kIdEditNotes, ui_font_);
        ::SendMessageW(edit_notes_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Name / QTH / Comment"));
        btn_log_qso_ = make_ctrl(L"BUTTON", L"Log QSO (ADIF 3.1.4)", BS_DEFPUSHBUTTON, kIdBtnLogQso, ui_font_);

        edit_date_from_ = make_ctrl(L"EDIT", to_wide(kilocw::adif::AdifLogger::current_utc_date()).c_str(), WS_BORDER | ES_AUTOHSCROLL, kIdEditDateFrom, mono_font_);
        edit_date_to_ = make_ctrl(L"EDIT", to_wide(kilocw::adif::AdifLogger::current_utc_date()).c_str(), WS_BORDER | ES_AUTOHSCROLL, kIdEditDateTo, mono_font_);
        btn_export_all_ = make_ctrl(L"BUTTON", L"Export All", BS_PUSHBUTTON, kIdBtnExportAll, ui_font_);
        btn_export_contest_ = make_ctrl(L"BUTTON", L"Contest ADIF", BS_PUSHBUTTON, kIdBtnExportContest, ui_font_);
        btn_export_date_ = make_ctrl(L"BUTTON", L"Date Range", BS_PUSHBUTTON, kIdBtnExportDate, ui_font_);
        list_qsos_ = make_ctrl(L"LISTBOX", L"", WS_BORDER | WS_VSCROLL | LBS_NOINTEGRALHEIGHT, kIdListQsos, mono_font_);
    }

    /// @brief Initializes Direct3D11, Direct2D factory, and DirectWrite text formats.
    void init_graphics_factories() {
        // Try hardware D3D11 first; fall back to WARP software rasterizer on headless/VM hosts.
        const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
        HRESULT hr = ::D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                         D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, 2,
                                         D3D11_SDK_VERSION, &d3d_dev_, nullptr, &d3d_ctx_);
        if (FAILED(hr)) {
            (void)::D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr,
                                      D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, 2,
                                      D3D11_SDK_VERSION, &d3d_dev_, nullptr, &d3d_ctx_);
        }

        (void)::D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2d_factory_);
        (void)::DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                    reinterpret_cast<IUnknown**>(&dwrite_factory_));
        if (dwrite_factory_) {
            (void)dwrite_factory_->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                                    DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                                    12.0f, L"en-us", &dwrite_fmt_);
            (void)dwrite_factory_->CreateTextFormat(L"Consolas", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                                    DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                                    14.0f, L"en-us", &dwrite_mono_);
        }
    }

    /// @brief Lazily creates the HWND Direct2D render target and scrolling waterfall bitmap.
    bool ensure_render_target() {
        if (render_target_) {
            return true;
        }
        if (!d2d_factory_ || !hwnd_) {
            return false;
        }
        RECT rc{};
        ::GetClientRect(hwnd_, &rc);
        const D2D1_SIZE_U sz = D2D1::SizeU(
            static_cast<UINT32>(std::max<LONG>(1, rc.right - rc.left)),
            static_cast<UINT32>(std::max<LONG>(1, rc.bottom - rc.top)));
        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
        if (FAILED(d2d_factory_->CreateHwndRenderTarget(props, D2D1::HwndRenderTargetProperties(hwnd_, sz), &render_target_))) {
            return false;
        }
        D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
        (void)render_target_->CreateBitmap(D2D1::SizeU(kWfWidth, kWfHeight), wf_pixels_.data(),
                                           kWfWidth * 4, bp, &wf_bitmap_);
        return true;
    }

    /// @brief Releases HWND-bound Direct2D render target resources (e.g., on `D2DERR_RECREATE_TARGET`).
    void release_render_target() {
        if (wf_bitmap_) { wf_bitmap_->Release(); wf_bitmap_ = nullptr; }
        if (render_target_) { render_target_->Release(); render_target_ = nullptr; }
    }

    /// @brief Computes responsive 3-pane geometry and repositions all Win32 child controls.
    void layout_controls() {
        RECT rc{};
        ::GetClientRect(hwnd_, &rc);
        const int w = std::max<int>(640, rc.right - rc.left);
        const int h = std::max<int>(480, rc.bottom - rc.top);

        // Top bar (fixed 46x26 SNAP button; level meter sits beside the waterfall).
        int x = 10;
        ::MoveWindow(combo_audio_, x, 9, 175, 260, TRUE); x += 181;
        ::MoveWindow(btn_audio_, x, 9, 72, 26, TRUE); x += 78;
        ::MoveWindow(btn_mon_, x, 9, 68, 26, TRUE); x += 72;
        ::MoveWindow(combo_output_, x, 9, 140, 260, TRUE); x += 146;
        ::MoveWindow(slider_mon_, x, 9, 60, 26, TRUE); x += 66;
        ::MoveWindow(combo_pitch_, x, 9, 70, 220, TRUE); x += 74;
        ::MoveWindow(btn_snap_, x, 9, 46, 26, TRUE); x += 52;
        ::MoveWindow(btn_test_, x, 9, 64, 26, TRUE); x += 70;
        ::MoveWindow(combo_com_, x, 9, 114, 220, TRUE); x += 120;
        ::MoveWindow(btn_keyer_, x, 9, 86, 26, TRUE); x += 92;
        ::MoveWindow(btn_sim_keyer_, x, 9, 74, 26, TRUE);
        ::MoveWindow(btn_qsl_toggle_, std::max(x + 80, w - 90), 9, 80, 26, TRUE);

        const int qsl_w = qsl_visible_ ? kQslPaneWidth : 0;
        const int left_w = std::max(360, w - qsl_w - 16);

        // Waterfall and vertical audio level strip to its right.
        wf_rect_ = { 8, kTopBarHeight + 6, left_w - kLevelStripWidth - 6, kTopBarHeight + 6 + kWfHeight };
        level_rect_ = { wf_rect_.right + 6, kTopBarHeight + 6, left_w, kTopBarHeight + 6 + kWfHeight };

        const int chat_tb_y = wf_rect_.bottom + 6;
        ::MoveWindow(btn_clear_chat_, 8, chat_tb_y, 88, 24, TRUE);
        ::MoveWindow(btn_print_pdf_, 102, chat_tb_y, 136, 24, TRUE);

        const int chat_top = chat_tb_y + kChatToolbarHeight;
        const int chat_bottom = std::max(chat_top + 80, h - kStatusBarHeight - kTxBarHeight - 8);
        chat_rect_ = { 8, chat_top, left_w, chat_bottom };

        // Bottom TX bar.
        const int ty = chat_bottom + 4;
        const int edit_w = std::max(140, left_w - 246);
        ::MoveWindow(edit_tx_, 8, ty, edit_w, 28, TRUE);
        ::MoveWindow(chk_sait_, 14 + edit_w, ty + 2, 58, 24, TRUE);
        ::MoveWindow(btn_tx_send_, 76 + edit_w, ty, 64, 28, TRUE);
        ::MoveWindow(btn_tx_abort_, 144 + edit_w, ty, 102, 28, TRUE);

        // Collapsible QSL / ADIF logger pane.
        const int qx = left_w + 10;
        const int qw = kQslPaneWidth - 14;
        const int sw = qsl_visible_ ? SW_SHOW : SW_HIDE;
        for (HWND c : { lbl_qsl_title_, edit_call_, edit_freq_, edit_rst_s_, edit_rst_r_, edit_contest_,
                        edit_notes_, btn_log_qso_, edit_date_from_, edit_date_to_, btn_export_all_,
                        btn_export_contest_, btn_export_date_, list_qsos_ }) {
            ::ShowWindow(c, sw);
        }
        if (qsl_visible_) {
            int qy = kTopBarHeight + 8;
            ::MoveWindow(lbl_qsl_title_, qx, qy, qw, 20, TRUE); qy += 24;
            ::MoveWindow(edit_call_, qx, qy, qw, 26, TRUE); qy += 32;
            ::MoveWindow(edit_freq_, qx, qy, 92, 24, TRUE);
            ::MoveWindow(edit_rst_s_, qx + 98, qy, 56, 24, TRUE);
            ::MoveWindow(edit_rst_r_, qx + 160, qy, 56, 24, TRUE); qy += 30;
            ::MoveWindow(edit_contest_, qx, qy, qw, 24, TRUE); qy += 30;
            ::MoveWindow(edit_notes_, qx, qy, qw, 24, TRUE); qy += 30;
            ::MoveWindow(btn_log_qso_, qx, qy, qw, 28, TRUE); qy += 34;

            const int bw = (qw - 8) / 3;
            ::MoveWindow(btn_export_all_, qx, qy, bw, 24, TRUE);
            ::MoveWindow(btn_export_contest_, qx + bw + 4, qy, bw, 24, TRUE);
            ::MoveWindow(btn_export_date_, qx + 2 * (bw + 4), qy, bw, 24, TRUE); qy += 28;
            ::MoveWindow(edit_date_from_, qx, qy, (qw - 6) / 2, 22, TRUE);
            ::MoveWindow(edit_date_to_, qx + (qw - 6) / 2 + 6, qy, (qw - 6) / 2, 22, TRUE); qy += 28;

            const int list_h = std::max(80, h - kStatusBarHeight - qy - 8);
            ::MoveWindow(list_qsos_, qx, qy, qw, list_h, TRUE);
        }

        if (render_target_) {
            render_target_->Resize(D2D1::SizeU(static_cast<UINT32>(w), static_cast<UINT32>(h)));
        }
    }

    /// @brief Refreshes WASAPI playback (Monitor Output) endpoints, defaulting to built-in speakers.
    void refresh_output_devices() {
        output_devices_ = audio_.list_output_devices();
        ::SendMessageW(combo_output_, CB_RESETCONTENT, 0, 0);
        for (const auto& d : output_devices_) {
            ::SendMessageW(combo_output_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(to_wide(d.name).c_str()));
        }
        if (!output_devices_.empty()) {
            selected_output_idx_ = 0;
            ::SendMessageW(combo_output_, CB_SETCURSEL, 0, 0);
            audio_.set_output_device(output_devices_[0].id);
        }
    }

    /// @brief Starts or tears down WASAPI output playback cleanly based on Mon, Test, and TX activity.
    void sync_output_stream() {
        const bool need_out = monitor_on_ || engine_.is_test_signal_enabled() || engine_.tx_is_transmitting();
        if (need_out) {
            if (!audio_.is_output_running()) {
                (void)audio_.start_output(kilocw::kDefaultSampleRate, [this](float* out, size_t n, int sr) {
                    engine_.render_tx_audio(out, n, sr);
                });
            }
        } else if (audio_.is_output_running()) {
            audio_.stop_output();
        }
    }

    /// @brief Refreshes WASAPI audio endpoints and optionally auto-starts the highest-priority device.
    void refresh_audio_devices(bool auto_start) {
        refresh_output_devices();
        audio_devices_ = audio_.list_classified_input_devices();
        ::SendMessageW(combo_audio_, CB_RESETCONTENT, 0, 0);
        for (const auto& d : audio_devices_) {
            const std::string label = "[" + d.badge_label + "] " + d.info.name;
            ::SendMessageW(combo_audio_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(to_wide(label).c_str()));
        }
        const int best = kilocw::windows_hal::WasapiAudioHAL::preferred_device_index(audio_devices_);
        if (best >= 0) {
            selected_audio_idx_ = best;
            ::SendMessageW(combo_audio_, CB_SETCURSEL, static_cast<WPARAM>(best), 0);
            const auto& dev = audio_devices_[static_cast<size_t>(best)];
            // Default speaker monitor off for internal mics to avoid acoustic feedback.
            set_speaker_monitor(!dev.is_internal_mic);
            if (auto_start) {
                start_selected_audio();
            }
        } else {
            status_text_ = "No WASAPI audio capture device detected";
        }
    }

    /// @brief Starts shared-mode WASAPI capture and synchronizes speaker output stream.
    void start_selected_audio() {
        sync_output_stream();
        std::string dev_id;
        std::string badge = "DEFAULT";
        if (selected_audio_idx_ >= 0 && selected_audio_idx_ < static_cast<int>(audio_devices_.size())) {
            dev_id = audio_devices_[static_cast<size_t>(selected_audio_idx_)].info.id;
            badge = audio_devices_[static_cast<size_t>(selected_audio_idx_)].badge_label;
        }
        const bool ok = audio_.start_input(dev_id, kilocw::kDefaultSampleRate, [this](const float* pcm, size_t n, int sr) {
            engine_.set_sample_rate(sr);
            engine_.process_rx_audio(pcm, n);
        });
        if (ok) {
            ::SetWindowTextW(btn_audio_, L"Stop Audio");
            status_text_ = "Audio Active (" + badge + ", " + std::to_string(audio_.active_input_sample_rate()) + " Hz)";
            engine_.mark_audio_stream_started();
        } else {
            ::SetWindowTextW(btn_audio_, L"Start Audio");
            status_text_ = "WASAPI Error: " + audio_.last_error();
            engine_.report_error("WASAPI", audio_.last_error(), "Device: " + badge, "Windows");
        }
    }

    /// @brief Refreshes SetupAPI COM ports and auto-probes Espressif ESP32-S3 (`VID_303A`) KiloCW Keyer Hubs.
    void refresh_com_ports(bool auto_probe_esp32) {
        com_ports_ = kilocw::windows_hal::list_win32_com_ports();
        ::SendMessageW(combo_com_, CB_RESETCONTENT, 0, 0);
        for (const auto& p : com_ports_) {
            const std::string lbl = p.is_espressif_esp32s3
                ? (p.port_name + " (ESP32-S3 KiloCW)")
                : (p.port_name + " " + p.friendly_name);
            ::SendMessageW(combo_com_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(to_wide(lbl).c_str()));
        }
        if (!com_ports_.empty()) {
            ::SendMessageW(combo_com_, CB_SETCURSEL, 0, 0);
            if (auto_probe_esp32 && !serial_keyer_.is_open()) {
                for (const auto& p : com_ports_) {
                    if (p.is_espressif_esp32s3 && serial_keyer_.open_port(p.port_name, true, 115200)) {
                        engine_.set_external_keyer(&serial_keyer_);
                        ::SetWindowTextW(btn_keyer_, L"Disconnect");
                        update_tx_bar_enabled();
                        status_text_ = "Connected: " + serial_keyer_.firmware_banner() + " (" + p.port_name + ")";
                        break;
                    }
                }
            }
        }
    }

    /// @brief Updates Speaker Monitor ON/OFF state, button caption, and tears down output stream when OFF (and TX/Test idle).
    void set_speaker_monitor(bool on) {
        monitor_on_ = on;
        engine_.set_speaker_monitor_enabled(on);
        ::SetWindowTextW(btn_mon_, on ? L"MON ON" : L"MON OFF");
        sync_output_stream();
    }

    /// @brief Clamps and updates both RX decoder lock frequency and TX sidetone pitch (`200–1,200 Hz`).
    void set_lock_frequency(float hz) {
        lock_hz_ = std::clamp(hz, kilocw::kWaterfallMinHz, kilocw::kWaterfallMaxHz);
        engine_.set_lock_frequency(lock_hz_);
        engine_.set_sidetone_frequency(lock_hz_);
        ::InvalidateRect(hwnd_, &wf_rect_, FALSE);
    }

    /// @brief Enables or grays out the permanent bottom TX entry bar based on USB/Simulated keyer presence.
    void update_tx_bar_enabled() {
        const BOOL unlocked = engine_.is_text_tx_unlocked() ? TRUE : FALSE;
        ::EnableWindow(edit_tx_, unlocked);
        ::EnableWindow(chk_sait_, unlocked);
        ::EnableWindow(btn_tx_send_, unlocked);
        ::EnableWindow(btn_tx_abort_, (unlocked || engine_.tx_is_transmitting()) ? TRUE : FALSE);
        ::SendMessageW(
            edit_tx_, EM_SETCUEBANNER, TRUE,
            reinterpret_cast<LPARAM>(unlocked
                ? L"Type CW text and press Enter to transmit / stack FIFO…"
                : L"Connect USB Keyer to Enable Text TX"));
    }

    /// @brief Focuses the cursor inside the permanent bottom TX entry bar (`Ctrl+I`).
    void toggle_tx_bar() {
        update_tx_bar_enabled();
        if (!engine_.is_text_tx_unlocked()) {
            status_text_ = "Connect USB Keyer to Enable Text TX (or toggle Sim Keyer)";
            ::InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }
        ::SetFocus(edit_tx_);
    }

    /// @brief Toggles the collapsible right-hand QSL / ADIF 3.1.4 logger pane (`Ctrl+L`).
    void toggle_qsl_pane() {
        qsl_visible_ = !qsl_visible_;
        ::SetWindowTextW(btn_qsl_toggle_, qsl_visible_ ? L"Hide QSL" : L"Show QSL");
        layout_controls();
        ::InvalidateRect(hwnd_, nullptr, FALSE);
    }

    /// @brief Dual-stage `Esc`: releases TX field focus first (letting FIFO finish), or aborts TX immediately.
    bool handle_escape_key() {
        if (::GetFocus() == edit_tx_) {
            ::SetFocus(hwnd_);
            return true;
        }
        if (engine_.tx_is_transmitting()) {
            engine_.tx_abort();
            status_text_ = "TX Aborted (0x18 hardware flush)";
            ::InvalidateRect(hwnd_, nullptr, FALSE);
            return true;
        }
        return false;
    }

    /// @brief Sends the current line from the inline TX bar into the C++ FIFO transmit queue.
    void submit_tx_line() {
        const std::string line = get_edit_text_utf8(edit_tx_);
        if (line.empty()) {
            return;
        }
        if (!audio_.is_output_running()) {
            (void)audio_.start_output(kilocw::kDefaultSampleRate, [this](float* out, size_t n, int sr) {
                engine_.render_tx_audio(out, n, sr);
            });
        }
        if (engine_.tx_enqueue_line(line) > 0) {
            ::SetWindowTextW(edit_tx_, L"");
        }
    }

    /// @brief Commits a QSO record to `%USERPROFILE%\Documents\KiloCW\kilocw_log.adi` and refreshes grouped QSL list.
    void commit_qso() {
        const std::string call = get_edit_text_utf8(edit_call_);
        if (call.empty()) {
            return;
        }
        kilocw::QsoRecord rec{};
        rec.callsign = call;
        rec.qso_date = kilocw::adif::AdifLogger::current_utc_date();
        rec.time_on = kilocw::adif::AdifLogger::current_utc_time();
        rec.time_off = rec.time_on;
        rec.freq_mhz = get_edit_text_utf8(edit_freq_);
        rec.band = kilocw::adif::AdifLogger::derive_band_from_freq_mhz(std::atof(rec.freq_mhz.c_str()));
        rec.mode = "CW";
        rec.rst_sent = get_edit_text_utf8(edit_rst_s_);
        rec.rst_rcvd = get_edit_text_utf8(edit_rst_r_);
        rec.contest_id = get_edit_text_utf8(edit_contest_);
        rec.comment = get_edit_text_utf8(edit_notes_);
        if (engine_.log_qso(rec)) {
            ::SetWindowTextW(edit_call_, L"");
            ::SetWindowTextW(edit_notes_, L"");
            ::SetFocus(edit_call_);
            status_text_ = "Logged QSO: " + call + " -> " + engine_.log_path();
            refresh_qso_list();
        } else {
            status_text_ = "Failed writing ADIF 3.1.4 log";
            engine_.report_error("ADIF", "Failed writing QSO record", "Path: " + engine_.log_path(), "Windows");
        }
    }

    /// @brief Populates the QSL ListBox grouped cleanly by UTC Date & Contest ID headers.
    void refresh_qso_list() {
        ::SendMessageW(list_qsos_, LB_RESETCONTENT, 0, 0);
        auto qsos = engine_.recent_qsos();
        if (qsos.size() > 200) {
            qsos.erase(qsos.begin(), qsos.end() - 200);
        }
        std::map<std::string, std::vector<kilocw::QsoRecord>, std::greater<>> groups;
        for (const auto& q : qsos) {
            const std::string key = q.qso_date + " | " + (q.contest_id.empty() ? "GENERAL" : q.contest_id);
            groups[key].push_back(q);
        }
        for (const auto& [header, list] : groups) {
            const std::string hdr = "--- " + header + " (" + std::to_string(list.size()) + ") ---";
            ::SendMessageW(list_qsos_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(to_wide(hdr).c_str()));
            for (const auto& q : list) {
                const std::string row = "  " + q.time_on.substr(0, 4) + "Z  " + q.callsign +
                                        "  " + q.band + "  " + q.rst_rcvd + "/" + q.rst_sent;
                ::SendMessageW(list_qsos_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(to_wide(row).c_str()));
            }
        }
    }

    /// @brief Prompts with Win32 `GetSaveFileNameW` and exports All / Contest / Date-Range ADIF 3.1.4 files.
    void export_adif_dialog(int mode) {
        wchar_t path[MAX_PATH] = L"kilocw_export.adi";
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = hwnd_;
        ofn.lpstrFilter = L"ADIF 3.1.4 Logbook (*.adi)\0*.adi\0All Files (*.*)\0*.*\0";
        ofn.lpstrFile = path;
        ofn.nMaxFile = MAX_PATH;
        ofn.lpstrDefExt = L"adi";
        ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
        if (!::GetSaveFileNameW(&ofn)) {
            return;
        }
        const std::string dest = to_utf8(path);
        bool ok = false;
        if (mode == 0) {
            ok = engine_.export_adif(dest);
        } else if (mode == 1) {
            const std::string cid = get_edit_text_utf8(edit_contest_);
            ok = !cid.empty() && engine_.export_adif_by_contest(dest, cid);
        } else {
            ok = engine_.export_adif_by_date_range(dest, get_edit_text_utf8(edit_date_from_),
                                                   get_edit_text_utf8(edit_date_to_));
        }
        status_text_ = ok ? ("Exported ADIF 3.1.4 -> " + dest) : "ADIF export failed (check filter/path)";
        ::InvalidateRect(hwnd_, nullptr, FALSE);
    }

    /// @brief Prints or exports the current ephemeral chat transcript to PDF via Win32 `PrintDlgW` (e.g. Microsoft Print to PDF).
    void print_or_export_chat_pdf() {
        PRINTDLGW pd{};
        pd.lStructSize = sizeof(pd);
        pd.hwndOwner = hwnd_;
        pd.Flags = PD_RETURNDC | PD_NOPAGENUMS | PD_NOSELECTION;
        if (!::PrintDlgW(&pd) || !pd.hDC) {
            return;
        }
        DOCINFOW di{};
        di.cbSize = sizeof(di);
        di.lpszDocName = L"KiloCW Session Transcript";
        if (::StartDocW(pd.hDC, &di) > 0 && ::StartPage(pd.hDC) > 0) {
            HFONT pf = ::CreateFontW(-44, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                     OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                                     FIXED_PITCH | FF_MODERN, L"Consolas");
            HGDIOBJ old_f = ::SelectObject(pd.hDC, pf);
            int y = 120;
            const std::wstring title = L"KiloCW v1.0.0-Alpha — Session RX/TX Transcript";
            ::TextOutW(pd.hDC, 120, y, title.c_str(), static_cast<int>(title.size()));
            y += 90;
            for (const auto& m : engine_.chat_snapshot()) {
                const std::string line = "[" + m.utc_time + "] " +
                                         (m.direction == kilocw::ChatDirection::Tx ? "TX: " : "RX: ") + m.text;
                const std::wstring wline = to_wide(line);
                ::TextOutW(pd.hDC, 120, y, wline.c_str(), static_cast<int>(wline.size()));
                y += 58;
                if (y > ::GetDeviceCaps(pd.hDC, VERTRES) - 200) {
                    ::EndPage(pd.hDC);
                    ::StartPage(pd.hDC);
                    y = 120;
                }
            }
            ::SelectObject(pd.hDC, old_f);
            ::DeleteObject(pf);
            ::EndPage(pd.hDC);
            ::EndDoc(pd.hDC);
            status_text_ = "Sent session transcript to Windows Print / PDF";
        }
        ::DeleteDC(pd.hDC);
    }

    /// @brief 60 Hz UI timer draining waterfall rows, polling hardware TX echo, and repainting Direct2D canvas.
    void on_poll_timer() {
        const auto rows = engine_.drain_waterfall_rows();
        if (!rows.empty()) {
            const int shift = std::min<int>(static_cast<int>(rows.size()), kWfHeight);
            if (shift < kWfHeight) {
                std::memmove(wf_pixels_.data() + static_cast<size_t>(shift * kWfWidth),
                             wf_pixels_.data(),
                             static_cast<size_t>((kWfHeight - shift) * kWfWidth) * sizeof(uint32_t));
            }
            for (int r = 0; r < shift; ++r) {
                const auto& src = rows[rows.size() - 1 - static_cast<size_t>(r)];
                uint32_t* dst = wf_pixels_.data() + static_cast<size_t>(r * kWfWidth);
                for (int x = 0; x < kWfWidth; ++x) {
                    const float norm = (src[static_cast<size_t>(x)] + 75.0f) / 65.0f;
                    dst[x] = waterfall_bgra(norm);
                }
            }
            if (wf_bitmap_) {
                (void)wf_bitmap_->CopyFromMemory(nullptr, wf_pixels_.data(), kWfWidth * 4);
            }
        }

        // Drain \x03<char> hand-keyed paddle echo from a connected KiloCW Keyer Hub.
        if (serial_keyer_.is_open()) {
            const std::string paddle_echo = serial_keyer_.poll_paddle_echo();
            if (!paddle_echo.empty()) {
                engine_.inject_paddle_echo_text(paddle_echo);
            }
        }
        ::InvalidateRect(hwnd_, nullptr, FALSE);
    }

    /// @brief 500 ms watchdog detecting stalled WASAPI streams and triggering self-healing recovery.
    void on_watchdog_timer() {
        if (audio_.is_input_running() && !engine_.is_test_signal_enabled() && engine_.check_audio_stall_ms(1200)) {
            audio_.stop_input();
            start_selected_audio();
            engine_.record_audio_watchdog_recovery();
        }
    }

    /// @brief Direct2D hardware-accelerated renderer drawing waterfall, vertical level strip, chat stream, and status bar.
    void on_paint() {
        PAINTSTRUCT ps{};
        ::BeginPaint(hwnd_, &ps);
        if (!ensure_render_target()) {
            ::EndPaint(hwnd_, &ps);
            return;
        }

        render_target_->BeginDraw();
        render_target_->Clear(D2D1::ColorF(0.047f, 0.063f, 0.094f, 1.0f));

        ID2D1SolidColorBrush* br_panel = nullptr;
        ID2D1SolidColorBrush* br_cyan = nullptr;
        ID2D1SolidColorBrush* br_amber = nullptr;
        ID2D1SolidColorBrush* br_green = nullptr;
        ID2D1SolidColorBrush* br_red = nullptr;
        ID2D1SolidColorBrush* br_text = nullptr;
        ID2D1SolidColorBrush* br_dim = nullptr;
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0.07f, 0.095f, 0.14f, 1.0f), &br_panel);
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0.22f, 0.84f, 0.98f, 1.0f), &br_cyan);
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0.98f, 0.72f, 0.20f, 1.0f), &br_amber);
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0.22f, 0.88f, 0.48f, 1.0f), &br_green);
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0.96f, 0.25f, 0.28f, 1.0f), &br_red);
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0.90f, 0.94f, 0.98f, 1.0f), &br_text);
        render_target_->CreateSolidColorBrush(D2D1::ColorF(0.55f, 0.64f, 0.76f, 1.0f), &br_dim);

        // 1. Vertical Peak/RMS Audio Level Strip beside Waterfall
        const auto m = engine_.audio_metrics();
        const D2D1_RECT_F lvl_bg = D2D1::RectF(
            static_cast<float>(level_rect_.left), static_cast<float>(level_rect_.top),
            static_cast<float>(level_rect_.right), static_cast<float>(level_rect_.bottom));
        render_target_->FillRectangle(lvl_bg, br_panel);
        const float peak_frac = std::clamp((m.peak_db + 60.0f) / 60.0f, 0.0f, 1.0f);
        const float bar_h = (lvl_bg.bottom - lvl_bg.top - 4.0f) * peak_frac;
        const D2D1_RECT_F lvl_fill = D2D1::RectF(lvl_bg.left + 3.0f, lvl_bg.bottom - 2.0f - bar_h,
                                                 lvl_bg.right - 3.0f, lvl_bg.bottom - 2.0f);
        render_target_->FillRectangle(lvl_fill, m.clipping ? br_red : (peak_frac > 0.75f ? br_amber : br_green));

        // 2. Hardware-Accelerated 200-1200 Hz Scrolling Waterfall + Click-to-Lock Reticle + HUD
        const D2D1_RECT_F wf_dst = D2D1::RectF(
            static_cast<float>(wf_rect_.left), static_cast<float>(wf_rect_.top),
            static_cast<float>(wf_rect_.right), static_cast<float>(wf_rect_.bottom));
        if (wf_bitmap_) {
            render_target_->DrawBitmap(wf_bitmap_, wf_dst, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
        render_target_->DrawRectangle(wf_dst, br_dim, 1.0f);

        const float span = kilocw::kWaterfallMaxHz - kilocw::kWaterfallMinHz;
        const float lock_x = wf_dst.left + ((lock_hz_ - kilocw::kWaterfallMinHz) / span) * (wf_dst.right - wf_dst.left);
        render_target_->DrawLine(D2D1::Point2F(lock_x, wf_dst.top), D2D1::Point2F(lock_x, wf_dst.bottom), br_amber, 2.0f);

        const auto tel = engine_.telemetry();
        if (dwrite_fmt_) {
            for (int hz = 200; hz <= 1200; hz += 200) {
                const float tx = wf_dst.left + (static_cast<float>(hz - 200) / span) * (wf_dst.right - wf_dst.left);
                wchar_t tick[16];
                std::swprintf(tick, 16, L"%d", hz);
                render_target_->DrawTextW(tick, static_cast<UINT32>(std::wcslen(tick)), dwrite_fmt_,
                                          D2D1::RectF(tx + 2.0f, wf_dst.bottom - 18.0f, tx + 44.0f, wf_dst.bottom), br_dim);
            }
            wchar_t hud[128];
            std::swprintf(hud, 128, L"LOCK %.0f Hz  |  %.0f WPM  |  SNR %.1f dB  |  %s",
                          lock_hz_, tel.estimated_wpm, tel.snr_db,
                          tel.key_down ? L"MARK ●" : L"SPACE");
            render_target_->DrawTextW(hud, static_cast<UINT32>(std::wcslen(hud)), dwrite_fmt_,
                                      D2D1::RectF(wf_dst.left + 8.0f, wf_dst.top + 4.0f, wf_dst.right - 8.0f, wf_dst.top + 24.0f),
                                      tel.key_down ? br_amber : br_cyan);
        }

        // 3. Bottom-Left Chat-Room RX/TX Stream Panel
        const D2D1_RECT_F chat_dst = D2D1::RectF(
            static_cast<float>(chat_rect_.left), static_cast<float>(chat_rect_.top),
            static_cast<float>(chat_rect_.right), static_cast<float>(chat_rect_.bottom));
        render_target_->FillRectangle(chat_dst, br_panel);
        render_target_->DrawRectangle(chat_dst, br_dim, 1.0f);

        if (dwrite_mono_) {
            const auto msgs = engine_.chat_snapshot();
            float cy = chat_dst.top + 8.0f;
            const size_t max_lines = static_cast<size_t>(std::max<int>(1, static_cast<int>((chat_dst.bottom - chat_dst.top - 16.0f) / 22.0f)));
            const size_t start = msgs.size() > max_lines ? (msgs.size() - max_lines) : 0;
            for (size_t i = start; i < msgs.size(); ++i) {
                const auto& msg = msgs[i];
                const bool is_tx = (msg.direction == kilocw::ChatDirection::Tx);
                const std::string line = "[" + msg.utc_time + "] " + (is_tx ? "TX › " : "RX ‹ ") + msg.text;
                const std::wstring wline = to_wide(line);
                render_target_->DrawTextW(wline.c_str(), static_cast<UINT32>(wline.size()), dwrite_mono_,
                                          D2D1::RectF(chat_dst.left + 10.0f, cy, chat_dst.right - 10.0f, cy + 20.0f),
                                          is_tx ? br_amber : br_cyan);
                cy += 22.0f;
            }
        }

        // 4. Bottom Status Bar
        RECT rc{};
        ::GetClientRect(hwnd_, &rc);
        if (dwrite_fmt_) {
            const std::wstring st = to_wide(status_text_ + "  |  Ctrl+I: Inline TX  |  Ctrl+L: QSL Pane  |  Scroll Waterfall: +/- 5 Hz");
            render_target_->DrawTextW(st.c_str(), static_cast<UINT32>(st.size()), dwrite_fmt_,
                                      D2D1::RectF(10.0f, static_cast<float>(rc.bottom - kStatusBarHeight + 3),
                                                  static_cast<float>(rc.right - 10), static_cast<float>(rc.bottom)),
                                      br_dim);
        }

        for (auto* b : { br_panel, br_cyan, br_amber, br_green, br_red, br_text, br_dim }) {
            if (b) b->Release();
        }

        if (render_target_->EndDraw() == D2DERR_RECREATE_TARGET) {
            release_render_target();
        }
        ::EndPaint(hwnd_, &ps);
    }

    /// @brief Maps a horizontal mouse click on the waterfall into a `200–1,200 Hz` lock pitch.
    void lock_from_waterfall_point(int x, int y) {
        if (x < wf_rect_.left || x > wf_rect_.right || y < wf_rect_.top || y > wf_rect_.bottom) {
            return;
        }
        const float frac = static_cast<float>(x - wf_rect_.left) /
                           static_cast<float>(std::max<LONG>(1, wf_rect_.right - wf_rect_.left));
        const float hz = kilocw::kWaterfallMinHz + frac * (kilocw::kWaterfallMaxHz - kilocw::kWaterfallMinHz);
        set_lock_frequency(hz);
    }

    /// @brief Opens a pre-filled GitHub Issue or maintainer email draft via Windows `ShellExecuteW`.
    void open_error_report(bool github) {
        if (!engine_.has_error_report()) {
            engine_.report_error("Diagnostic", "Windows user diagnostic report",
                                 "Submitted manually from KiloCW Win32 Help menu.", "Windows");
        }
        const std::string url = github ? engine_.latest_error_github_url() : engine_.latest_error_mailto_url();
        ::ShellExecuteW(hwnd_, L"open", to_wide(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    /// @brief Subclass procedure for RST Rcvd & RST Sent providing N/n->9 cut numbers, digit-by-digit selection, and auto-tabbing.
    static LRESULT CALLBACK smart_rst_subclass_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<KiloCwWin32App*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (self) {
            const bool is_rcvd = (hwnd == self->edit_rst_r_);
            int& idx = is_rcvd ? self->rst_r_idx_ : self->rst_s_idx_;
            HWND next_ctrl = is_rcvd ? self->edit_rst_s_ : self->edit_notes_;
            if (msg == WM_SETFOCUS) {
                LRESULT r = ::CallWindowProcW(self->orig_rst_proc_, hwnd, msg, wp, lp);
                idx = 0;
                ::SendMessageW(hwnd, EM_SETSEL, 0, 1);
                return r;
            }
            if (msg == WM_CHAR) {
                wchar_t ch = static_cast<wchar_t>(wp);
                if (ch == L'n' || ch == L'N') ch = L'9';
                if (ch >= L'1' && ch <= L'9') {
                    std::wstring cur = to_wide(get_edit_text_utf8(hwnd));
                    if (cur.size() < 3) cur = L"599";
                    idx = std::clamp(idx, 0, 2);
                    cur[static_cast<size_t>(idx)] = ch;
                    ::SetWindowTextW(hwnd, cur.c_str());
                    if (idx < 2) {
                        ++idx;
                        ::SendMessageW(hwnd, EM_SETSEL, idx, idx + 1);
                    } else {
                        idx = 0;
                        ::SetFocus(next_ctrl);
                    }
                    return 0;
                }
            }
            return ::CallWindowProcW(self->orig_rst_proc_, hwnd, msg, wp, lp);
        }
        return ::DefWindowProcW(hwnd, msg, wp, lp);
    }

    /// @brief Subclass procedure for the inline TX Edit control supporting Enter FIFO send and SAIT live character TX.
    static LRESULT CALLBACK tx_edit_subclass_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<KiloCwWin32App*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (self) {
            if (msg == WM_KEYDOWN && wp == VK_RETURN) {
                self->submit_tx_line();
                return 0;
            }
            if (msg == WM_CHAR && self->sait_enabled_ && wp >= 32 && wp < 127) {
                const char ch = static_cast<char>(wp);
                if (!self->audio_.is_output_running()) {
                    (void)self->audio_.start_output(kilocw::kDefaultSampleRate, [self](float* out, size_t n, int sr) {
                        self->engine_.render_tx_audio(out, n, sr);
                    });
                }
                (void)self->engine_.tx_append_live_char(ch);
                if (self->serial_keyer_.is_kilocw_native()) {
                    (void)self->serial_keyer_.send_live_char(ch);
                }
            }
            return ::CallWindowProcW(self->orig_tx_edit_proc_, hwnd, msg, wp, lp);
        }
        return ::DefWindowProcW(hwnd, msg, wp, lp);
    }

    /// @brief Static Win32 WndProc trampolining messages to the owning `KiloCwWin32App` instance.
    static LRESULT CALLBACK static_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        KiloCwWin32App* self = nullptr;
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            self = static_cast<KiloCwWin32App*>(cs->lpCreateParams);
            ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            self->hwnd_ = hwnd;
        } else {
            self = reinterpret_cast<KiloCwWin32App*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }
        return self ? self->wnd_proc(hwnd, msg, wp, lp) : ::DefWindowProcW(hwnd, msg, wp, lp);
    }

    /// @brief Instance Win32 message handler driving controls, waterfall mouse tuning, timers, and dark theme brushes.
    LRESULT wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
            case WM_SIZE:
                layout_controls();
                return 0;

            case WM_TIMER:
                if (wp == kTimerPollId) on_poll_timer();
                else if (wp == kTimerWatchdogId) on_watchdog_timer();
                return 0;

            case kMsgAudioHotPlug:
                refresh_audio_devices(true);
                refresh_com_ports(true);
                return 0;

            case WM_PAINT:
                on_paint();
                return 0;

            case WM_ERASEBKGND:
                return 1;

            case WM_LBUTTONDOWN:
                dragging_wf_ = true;
                lock_from_waterfall_point(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
                return 0;

            case WM_MOUSEMOVE:
                if (dragging_wf_) {
                    lock_from_waterfall_point(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
                }
                return 0;

            case WM_LBUTTONUP:
                dragging_wf_ = false;
                return 0;

            case WM_MOUSEWHEEL: {
                const int delta = GET_WHEEL_DELTA_WPARAM(wp);
                set_lock_frequency(lock_hz_ + (delta > 0 ? 5.0f : -5.0f));
                return 0;
            }

            case WM_HSCROLL:
                if (reinterpret_cast<HWND>(lp) == slider_mon_) {
                    const int pos = static_cast<int>(::SendMessageW(slider_mon_, TBM_GETPOS, 0, 0));
                    engine_.set_speaker_monitor_volume(static_cast<float>(pos) / 100.0f);
                }
                return 0;

            case WM_CTLCOLORSTATIC:
            case WM_CTLCOLORBTN: {
                HDC hdc = reinterpret_cast<HDC>(wp);
                ::SetTextColor(hdc, kColFgText);
                ::SetBkColor(hdc, kColBgWindow);
                return reinterpret_cast<LRESULT>(brush_bg_);
            }

            case WM_CTLCOLOREDIT:
            case WM_CTLCOLORLISTBOX: {
                HDC hdc = reinterpret_cast<HDC>(wp);
                ::SetTextColor(hdc, kColFgText);
                ::SetBkColor(hdc, kColBgInput);
                return reinterpret_cast<LRESULT>(brush_input_);
            }

            case WM_COMMAND: {
                const int id = LOWORD(wp);
                const int code = HIWORD(wp);
                if (id == kIdComboAudio && code == CBN_SELCHANGE) {
                    const int sel = static_cast<int>(::SendMessageW(combo_audio_, CB_GETCURSEL, 0, 0));
                    if (sel >= 0 && sel < static_cast<int>(audio_devices_.size())) {
                        selected_audio_idx_ = sel;
                        set_speaker_monitor(!audio_devices_[static_cast<size_t>(sel)].is_internal_mic);
                        start_selected_audio();
                    }
                } else if (id == kIdBtnAudioStart) {
                    if (audio_.is_input_running()) {
                        audio_.stop_input();
                        ::SetWindowTextW(btn_audio_, L"Start Audio");
                        status_text_ = "Audio Stopped";
                    } else {
                        start_selected_audio();
                    }
                } else if (id == kIdBtnMonitor) {
                    set_speaker_monitor(!monitor_on_);
                } else if (id == kIdComboOutput && code == CBN_SELCHANGE) {
                    const int sel = static_cast<int>(::SendMessageW(combo_output_, CB_GETCURSEL, 0, 0));
                    if (sel >= 0 && sel < static_cast<int>(output_devices_.size())) {
                        selected_output_idx_ = sel;
                        audio_.set_output_device(output_devices_[static_cast<size_t>(sel)].id);
                        if (audio_.is_output_running()) {
                            audio_.stop_output();
                            sync_output_stream();
                        }
                    }
                } else if (id == kIdComboPitch && code == CBN_SELCHANGE) {
                    static constexpr float kPresets[] = { 200, 300, 400, 500, 600, 650, 700, 750 };
                    const int sel = static_cast<int>(::SendMessageW(combo_pitch_, CB_GETCURSEL, 0, 0));
                    if (sel >= 0 && sel < 8) {
                        set_lock_frequency(kPresets[sel]);
                    }
                } else if (id == kIdBtnSnapPitch) {
                    static constexpr float kPresets[] = { 200, 300, 400, 500, 600, 650, 700, 750 };
                    const int sel = static_cast<int>(::SendMessageW(combo_pitch_, CB_GETCURSEL, 0, 0));
                    if (sel >= 0 && sel < 8) {
                        set_lock_frequency(kPresets[sel]);
                    }
                } else if (id == kIdBtnTestSignal) {
                    const bool next = !engine_.is_test_signal_enabled();
                    if (next) {
                        engine_.configure_test_signal(lock_hz_, 20.0f, "CQ CQ DE KD8UFZ KD8UFZ K   ");
                        if (!audio_.is_output_running()) {
                            (void)audio_.start_output(kilocw::kDefaultSampleRate, [this](float* out, size_t n, int sr) {
                                engine_.render_tx_audio(out, n, sr);
                            });
                        }
                    }
                    engine_.set_test_signal_enabled(next);
                    sync_output_stream();
                    ::SetWindowTextW(btn_test_, next ? L"Test ON" : L"Test Sig");
                } else if (id == kIdBtnConnectKeyer) {
                    if (serial_keyer_.is_open()) {
                        engine_.set_external_keyer(nullptr);
                        serial_keyer_.close();
                        ::SetWindowTextW(btn_keyer_, L"Connect COM");
                        update_tx_bar_enabled();
                        status_text_ = "COM Keyer Disconnected";
                    } else {
                        const int sel = static_cast<int>(::SendMessageW(combo_com_, CB_GETCURSEL, 0, 0));
                        if (sel >= 0 && sel < static_cast<int>(com_ports_.size())) {
                            const auto& port = com_ports_[static_cast<size_t>(sel)];
                            if (serial_keyer_.open_port(port.port_name, false, 115200)) {
                                engine_.set_external_keyer(&serial_keyer_);
                                ::SetWindowTextW(btn_keyer_, L"Disconnect");
                                update_tx_bar_enabled();
                                status_text_ = "Keyer Connected: " + serial_keyer_.firmware_banner();
                            } else {
                                status_text_ = "COM Error: " + serial_keyer_.last_error();
                                engine_.report_error("SerialKeyer", serial_keyer_.last_error(), port.port_name, "Windows");
                            }
                        }
                    }
                } else if (id == kIdBtnSimKeyer) {
                    const bool next = !engine_.is_simulated_kilocw_keyer();
                    engine_.set_simulated_kilocw_keyer(next);
                    ::SetWindowTextW(btn_sim_keyer_, next ? L"Sim ON" : L"Sim Keyer");
                    update_tx_bar_enabled();
                    status_text_ = next ? "Simulated KiloCW Keyer Active (Text TX unlocked)" : "Simulated Keyer Disabled";
                } else if (id == kIdBtnToggleQsl || id == kIdMenuToggleQsl) {
                    toggle_qsl_pane();
                } else if (id == kIdMenuToggleTx) {
                    toggle_tx_bar();
                } else if (id == kIdChkSait) {
                    sait_enabled_ = (::SendMessageW(chk_sait_, BM_GETCHECK, 0, 0) == BST_CHECKED);
                    engine_.set_tx_mode(sait_enabled_ ? kilocw::TxSendMode::SendAsYouType
                                                      : kilocw::TxSendMode::SendOnEnter);
                } else if (id == kIdBtnTxSend) {
                    submit_tx_line();
                } else if (id == kIdBtnTxAbort) {
                    engine_.tx_abort();
                } else if (id == kIdBtnClearChat) {
                    engine_.clear_chat();
                } else if (id == kIdBtnPrintPdf || id == kIdMenuPrintPdf) {
                    print_or_export_chat_pdf();
                } else if (id == kIdBtnLogQso) {
                    commit_qso();
                } else if (id == kIdBtnExportAll || id == kIdMenuExportAdif) {
                    export_adif_dialog(0);
                } else if (id == kIdBtnExportContest) {
                    export_adif_dialog(1);
                } else if (id == kIdBtnExportDate) {
                    export_adif_dialog(2);
                } else if (id == kIdMenuReportGitHub) {
                    open_error_report(true);
                } else if (id == kIdMenuEmailMaintainer) {
                    open_error_report(false);
                } else if (id == kIdMenuExit) {
                    ::DestroyWindow(hwnd_);
                }
                return 0;
            }

            case WM_DESTROY:
                ::KillTimer(hwnd_, kTimerPollId);
                ::KillTimer(hwnd_, kTimerWatchdogId);
                shutdown();
                ::PostQuitMessage(0);
                return 0;

            default:
                return ::DefWindowProcW(hwnd, msg, wp, lp);
        }
    }

    // Core C++20 Engine & Windows HALs
    kilocw::KiloCWEngine engine_;
    kilocw::windows_hal::WasapiAudioHAL audio_;
    kilocw::windows_hal::Win32SerialKeyer serial_keyer_;
    std::vector<kilocw::windows_hal::WasapiDeviceDescriptor> audio_devices_;
    std::vector<kilocw::hal::AudioDeviceInfo> output_devices_;
    std::vector<kilocw::windows_hal::Win32SerialPortInfo> com_ports_;

    // Win32 Window & GDI Handles
    HINSTANCE hinst_ = nullptr;
    HWND hwnd_ = nullptr;
    HFONT ui_font_ = nullptr;
    HFONT mono_font_ = nullptr;
    HBRUSH brush_bg_ = nullptr;
    HBRUSH brush_panel_ = nullptr;
    HBRUSH brush_input_ = nullptr;
    WNDPROC orig_tx_edit_proc_ = nullptr;
    WNDPROC orig_rst_proc_ = nullptr;
    int rst_r_idx_ = 0;
    int rst_s_idx_ = 0;

    // Controls
    HWND combo_audio_ = nullptr, btn_audio_ = nullptr, btn_mon_ = nullptr, combo_output_ = nullptr, slider_mon_ = nullptr;
    HWND combo_pitch_ = nullptr, btn_snap_ = nullptr, btn_test_ = nullptr, combo_com_ = nullptr, btn_keyer_ = nullptr;
    HWND btn_sim_keyer_ = nullptr, btn_qsl_toggle_ = nullptr;
    HWND btn_clear_chat_ = nullptr, btn_print_pdf_ = nullptr;
    HWND edit_tx_ = nullptr, chk_sait_ = nullptr, btn_tx_send_ = nullptr, btn_tx_abort_ = nullptr;
    HWND lbl_qsl_title_ = nullptr, edit_call_ = nullptr, edit_freq_ = nullptr;
    HWND edit_rst_s_ = nullptr, edit_rst_r_ = nullptr, edit_contest_ = nullptr, edit_notes_ = nullptr;
    HWND btn_log_qso_ = nullptr, edit_date_from_ = nullptr, edit_date_to_ = nullptr;
    HWND btn_export_all_ = nullptr, btn_export_contest_ = nullptr, btn_export_date_ = nullptr, list_qsos_ = nullptr;

    // Direct3D11 / Direct2D / DirectWrite Objects
    ID3D11Device* d3d_dev_ = nullptr;
    ID3D11DeviceContext* d3d_ctx_ = nullptr;
    ID2D1Factory* d2d_factory_ = nullptr;
    ID2D1HwndRenderTarget* render_target_ = nullptr;
    ID2D1Bitmap* wf_bitmap_ = nullptr;
    IDWriteFactory* dwrite_factory_ = nullptr;
    IDWriteTextFormat* dwrite_fmt_ = nullptr;
    IDWriteTextFormat* dwrite_mono_ = nullptr;

    // Layout & Live State
    RECT level_rect_{}, wf_rect_{}, chat_rect_{};
    std::vector<uint32_t> wf_pixels_;
    int selected_audio_idx_ = -1;
    int selected_output_idx_ = -1;
    float lock_hz_ = kilocw::kDefaultSidetoneHz;
    bool monitor_on_ = false;
    bool qsl_visible_ = true;
    bool tx_bar_open_ = false;
    bool sait_enabled_ = false;
    bool dragging_wf_ = false;
    std::string status_text_ = "KiloCW Windows Ready";
};

}  // namespace

/// @brief Native Win32 GUI application entry point (`WIN32` subsystem).
int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int nCmdShow) {
    (void)::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    KiloCwWin32App app;
    int rc = 1;
    if (app.init(hInstance, nCmdShow)) {
        rc = app.run();
    }
    ::CoUninitialize();
    return rc;
}

#endif  // defined(_WIN32)
