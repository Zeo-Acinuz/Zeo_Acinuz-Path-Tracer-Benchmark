#include "ui/gui_win32.h"
#include "ui/gui_state.h"
#include "core/bench_config.h"
#include "core/cpu_topology.h"
#include "core/io_export.h"
#include "core/thread_scheduler.h"
#include "guard/verify_guard.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace zapt::ui {
namespace {

void pump_messages_ms(int ms) {
    const auto end_t = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    for (;;) {
        MSG msg{};
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) return;
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        if (std::chrono::steady_clock::now() >= end_t) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

bool wait_for_idle_pumping(AppState& app, int timeout_sec) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeout_sec);
    while (std::chrono::steady_clock::now() < deadline) {
        MSG msg{};
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) return false;
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        if (!app.running.load(std::memory_order_acquire)) {
            // Pump one more cycle so WM_BENCH_DONE is guaranteed delivered & processed
            pump_messages_ms(120);
            if (!app.worker.joinable()) {
                return true;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return false;
}

void select_combo(HWND parent, HWND cb, int id, int idx) {
    SendMessageA(cb, CB_SETCURSEL, static_cast<WPARAM>(idx), 0);
    SendMessageA(parent, WM_COMMAND, MAKEWPARAM(id, CBN_SELCHANGE), reinterpret_cast<LPARAM>(cb));
    pump_messages_ms(15);
}

void set_edit_text_notify(HWND parent, HWND ed, int id, const char* text) {
    (void)parent;
    (void)id;
    // SetWindowTextA synchronously dispatches EN_CHANGE on Win32 EDIT controls
    SetWindowTextA(ed, text);
    pump_messages_ms(15);
}

void click_button(HWND parent, HWND btn, int id) {
    SendMessageA(parent, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), reinterpret_cast<LPARAM>(btn));
    pump_messages_ms(20);
}

std::string get_window_str(HWND hw) {
    const int len = GetWindowTextLengthA(hw);
    if (len <= 0) return "";
    std::string out(static_cast<size_t>(len) + 1u, '\0');
    const int got = GetWindowTextA(hw, out.data(), len + 1);
    if (got <= 0) return "";
    out.resize(static_cast<size_t>(got));
    return out;
}

std::string read_clipboard_text(HWND owner) {
    std::string out;
    for (int attempt = 0; attempt < 5; ++attempt) {
        if (OpenClipboard(owner) != FALSE) {
            HANDLE h = GetClipboardData(CF_TEXT);
            if (h != nullptr) {
                const char* p = static_cast<const char*>(GlobalLock(h));
                if (p != nullptr) {
                    out = p;
                    GlobalUnlock(h);
                }
            }
            CloseClipboard();
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return out;
}

bool check_official_controls_locked(const AppState& app, bool expect_enabled) {
    const BOOL exp = expect_enabled ? TRUE : FALSE;
    const HWND ctrls[12] = {
        app.cb_res, app.ed_width, app.ed_height, app.ed_cores, app.ed_threads,
        app.cb_isa, app.cb_bucket, app.ed_spp, app.cb_detail, app.cb_bounce,
        app.ed_duration, app.ed_ramp
    };
    for (HWND h : ctrls) {
        if (IsWindowEnabled(h) != exp) return false;
    }
    return true;
}

std::string resolve_selftest_dir() {
    std::string p(MAX_PATH, '\0');
    while (true) {
        const DWORD cap = static_cast<DWORD>(p.size());
        const DWORD len = GetModuleFileNameA(nullptr, p.data(), cap);
        if (len == 0u) return ".";
        if (len < cap) {
            p.resize(static_cast<size_t>(len));
            const size_t pos = p.find_last_of("\\/");
            if (pos != std::string::npos) return p.substr(0u, pos);
            return ".";
        }
        if (p.size() >= 32768u) return ".";
        p.resize(p.size() * 2u, '\0');
    }
}

std::string join_win_path(const std::string& dir, const char* filename) {
    if (dir.empty()) return std::string(filename);
    if (dir.back() == '\\' || dir.back() == '/') return dir + filename;
    return dir + "\\" + filename;
}

} // namespace
} // namespace zapt::ui

namespace zapt {

int run_gui_selftest(const CpuInfo& cpu, bool quick_mode) {
    using namespace zapt::ui;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);

    AppState app{};
    app.cpu = cpu;
    app.autotest_active = true;
    init_gui_resources(app);

    HINSTANCE h_inst = GetModuleHandleA(nullptr);
    const char* kClassName = "ZeoAcinuzPathTracerV20GuiSelfTest";
    WNDCLASSEXA wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = main_wnd_proc;
    wc.hInstance = h_inst;
    wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
    wc.hbrBackground = app.br_sidebar;
    wc.lpszClassName = kClassName;
    RegisterClassExA(&wc);

    const int init_w = 960;
    const int init_h = 648;
    const int sx = std::max(0, (GetSystemMetrics(SM_CXSCREEN) - init_w) / 2);
    const int sy = std::max(0, (GetSystemMetrics(SM_CYSCREEN) - init_h) / 2);
    char title[192]{};
    std::snprintf(title, sizeof(title), "%s %s [GUI SELF-TEST %s]",
                  kBenchName, kBenchVersion, quick_mode ? "QUICK" : "FULL");

    HWND hwnd = CreateWindowExA(0, kClassName, title, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                sx, sy, init_w, init_h, nullptr, nullptr, h_inst, &app);
    if (hwnd == nullptr) {
        std::fprintf(stderr, "[FAIL] Could not create Win32 GUI window for self-test.\n");
        destroy_gui_resources(app);
        return 1;
    }

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    pump_messages_ms(100);

    std::ostringstream rep;
    rep << "========================================================================\n";
    rep << " Zeo_Acinuz Path Tracer " << kBenchVersion << " - Win32 GUI 10-Gate Self-Test ("
        << (quick_mode ? "QUICK" : "FULL") << ")\n";
    rep << " CPU  : " << cpu.brand << " (" << cpu.topology_summary << ")\n";
    rep << " Guard: " << cpu.guard.env_summary << "\n";
    rep << "========================================================================\n";

    std::printf("%s", rep.str().c_str());
    std::fflush(stdout);

    int passed = 0;
    int failed = 0;
    auto record_gate = [&](int num, const char* name, bool ok, const std::string& detail) {
        char line[320]{};
        std::snprintf(line, sizeof(line), "[GUI Gate %2d/10] %-44s : %s%s%s\n",
                      num, name, ok ? "PASS" : "FAIL",
                      detail.empty() ? "" : " | ", detail.c_str());
        std::printf("%s", line);
        std::fflush(stdout);
        rep << line;
        if (ok) ++passed; else ++failed;
    };

    // -------------------------------------------------------------------------
    // GUI Gate 1: All 23 Win32 Controls Created + Resize + Paint + Initial Locks
    // -------------------------------------------------------------------------
    {
        const HWND all_ctrls[23] = {
            app.cb_preset, app.cb_tmode, app.cb_res, app.ed_width, app.ed_height,
            app.st_fbmem, app.ed_cores, app.ed_threads, app.cb_isa, app.cb_bucket,
            app.ed_spp, app.cb_detail, app.cb_bounce, app.ed_duration, app.ed_ramp,
            app.btn_pin, app.st_pin, app.btn_start, app.btn_verify_isa, app.btn_copy,
            app.btn_bmp, app.btn_json, app.ed_result
        };
        bool all_ok = true;
        for (HWND h : all_ctrls) {
            if (h == nullptr || !IsWindow(h)) all_ok = false;
        }
        // Test window resize (min size & back to default) + paint
        MoveWindow(hwnd, sx, sy, 820, 608, TRUE);
        pump_messages_ms(50);
        MoveWindow(hwnd, sx, sy, init_w, init_h, TRUE);
        InvalidateRect(hwnd, nullptr, TRUE);
        UpdateWindow(hwnd);
        pump_messages_ms(50);

        const bool exports_disabled = (IsWindowEnabled(app.btn_bmp) == FALSE) && (IsWindowEnabled(app.btn_json) == FALSE);
        const bool top_enabled = (IsWindowEnabled(app.btn_start) == TRUE) &&
                                 (IsWindowEnabled(app.btn_verify_isa) == TRUE) &&
                                 (IsWindowEnabled(app.btn_copy) == TRUE) &&
                                 (IsWindowEnabled(app.btn_pin) == TRUE);
        const bool ok = all_ok && exports_disabled && top_enabled && check_official_controls_locked(app, false);
        record_gate(1, "23 Win32 Controls, Resize, Paint & Init Locks", ok,
                    ok ? "23/23 HWNDs valid" : "Missing HWND or wrong initial lock state");
    }

    // -------------------------------------------------------------------------
    // GUI Gate 2: All 5 Official Presets Lockout + Custom Unlock + Reset
    // -------------------------------------------------------------------------
    {
        struct PresetExpect { int idx; uint32_t w; uint32_t h; uint32_t spp; };
        const PresetExpect exps[5] = {
            {0, 3840u,  2160u,  512u},
            {1, 7680u,  4320u, 1024u},
            {2, 15360u, 8640u, 2048u},
            {3, 30720u, 17280u, 4096u},
            {4, 1920u,  1080u,   16u}
        };
        bool ok = true;
        for (const PresetExpect& pe : exps) {
            select_combo(hwnd, app.cb_preset, IDC_CB_PRESET, pe.idx);
            if (!check_official_controls_locked(app, false)) ok = false;
            if (read_edit_u32(app.ed_width, 0u) != pe.w) ok = false;
            if (read_edit_u32(app.ed_height, 0u) != pe.h) ok = false;
            if (read_edit_u32(app.ed_spp, 0u) != pe.spp) ok = false;
        }
        // Switch to Custom (5) -> verify all 12 controls unlock
        select_combo(hwnd, app.cb_preset, IDC_CB_PRESET, 5);
        if (!check_official_controls_locked(app, true)) ok = false;
        set_edit_text_notify(hwnd, app.ed_spp, IDC_ED_SPP, "7");
        set_edit_text_notify(hwnd, app.ed_ramp, IDC_ED_RAMP, "0");
        // Switch back to Classic 1080p (4) -> verify reset & re-lock
        select_combo(hwnd, app.cb_preset, IDC_CB_PRESET, 4);
        if (!check_official_controls_locked(app, false)) ok = false;
        if (read_edit_u32(app.ed_spp, 0u) != 16u || read_edit_u32(app.ed_ramp, 999u) != kDefaultRampMs ||
            SendMessageA(app.cb_bounce, CB_GETCURSEL, 0, 0) != 1) ok = false;
        record_gate(2, "Official Presets (4K..32K+Classic) Lock/Reset", ok,
                    ok ? "5 Official + Custom verified" : "Preset lock/reset mismatch");
    }

    // -------------------------------------------------------------------------
    // GUI Gate 3: Topology Dropdown & Live Width/Height/Core/Thread Auto-Switch
    // -------------------------------------------------------------------------
    {
        bool ok = true;
        select_combo(hwnd, app.cb_preset, IDC_CB_PRESET, 4); // Classic
        select_combo(hwnd, app.cb_tmode, IDC_CB_TMODE, 1);   // Single-Core
        if (read_edit_u32(app.ed_cores, 0u) != 1u ||
            read_edit_u32(app.ed_threads, 0u) != std::max(1u, cpu.single_core_threads)) ok = false;

        select_combo(hwnd, app.cb_tmode, IDC_CB_TMODE, 2);   // Single-Thread
        if (read_edit_u32(app.ed_cores, 0u) != 1u || read_edit_u32(app.ed_threads, 0u) != 1u) ok = false;

        select_combo(hwnd, app.cb_tmode, IDC_CB_TMODE, 3);   // Custom -> must auto-switch preset to Custom
        if (get_selected_preset(app) != OfficialPreset::Custom) ok = false;

        // Edit width -> cb_res auto-switches to Custom (6) & st_fbmem updates
        set_edit_text_notify(hwnd, app.ed_width, IDC_ED_WIDTH, "2048");
        set_edit_text_notify(hwnd, app.ed_height, IDC_ED_HEIGHT, "1152");
        if (SendMessageA(app.cb_res, CB_GETCURSEL, 0, 0) != static_cast<LRESULT>(ResPreset::Custom)) ok = false;
        const std::string fb_lbl = get_window_str(app.st_fbmem);
        if (fb_lbl.find("2048x1152") == std::string::npos) ok = false;

        // Exercise Resolution Preset dropdown (1080p -> 2K -> 4K) and verify FB label & edits
        select_combo(hwnd, app.cb_res, IDC_CB_RES, 0); // 1080p
        if (read_edit_u32(app.ed_width, 0u) != 1920u || read_edit_u32(app.ed_height, 0u) != 1080u) ok = false;
        select_combo(hwnd, app.cb_res, IDC_CB_RES, 1); // 2K
        if (read_edit_u32(app.ed_width, 0u) != 2560u || read_edit_u32(app.ed_height, 0u) != 1440u) ok = false;
        select_combo(hwnd, app.cb_res, IDC_CB_RES, 2); // 4K
        if (read_edit_u32(app.ed_width, 0u) != 3840u || read_edit_u32(app.ed_height, 0u) != 2160u) ok = false;

        // Exercise IDC_ED_CORES & IDC_ED_THREADS EN_CHANGE -> auto-switch cb_tmode to Custom & clear manual pin
        select_combo(hwnd, app.cb_tmode, IDC_CB_TMODE, 0); // All-Core
        app.pin_mode = PinMode::Cores;
        app.pinned_indices = {0u};
        set_edit_text_notify(hwnd, app.ed_cores, IDC_ED_CORES, "1");
        if (SendMessageA(app.cb_tmode, CB_GETCURSEL, 0, 0) != static_cast<LRESULT>(ThreadMode::Custom) ||
            app.pin_mode != PinMode::Auto) ok = false;

        select_combo(hwnd, app.cb_tmode, IDC_CB_TMODE, 0); // All-Core
        app.pin_mode = PinMode::Threads;
        app.pinned_indices = {0u};
        set_edit_text_notify(hwnd, app.ed_threads, IDC_ED_THREADS, "1");
        if (SendMessageA(app.cb_tmode, CB_GETCURSEL, 0, 0) != static_cast<LRESULT>(ThreadMode::Custom) ||
            app.pin_mode != PinMode::Auto) ok = false;

        // Reset to All-Core
        select_combo(hwnd, app.cb_tmode, IDC_CB_TMODE, 0);
        if (read_edit_u32(app.ed_cores, 0u) != cpu.physical_cores ||
            read_edit_u32(app.ed_threads, 0u) != cpu.logical_threads) ok = false;

        record_gate(3, "Topology, Res Presets & Live Edit Handlers", ok,
                    ok ? "All/1C/1T/Custom + 1080p/2K/4K + C/T EN_CHANGE OK" : "Topology/edit handler mismatch");
    }

    // -------------------------------------------------------------------------
    // GUI Gate 4: Real Affinity Picker Dialog (IDC_BTN_PIN -> All/Clear/NoSMT/OK/Cancel/Auto)
    // -------------------------------------------------------------------------
    {
        bool ok = true;
        select_combo(hwnd, app.cb_preset, IDC_CB_PRESET, 4); // Classic 1080p (Official)

        // Action 0: Click Pin Cores/Threads... -> dialog pins Core 0 -> auto-switches Preset & Topo to Custom
        app.autotest_pin_action = 0;
        app.autotest_pin_dlg_ok = false;
        click_button(hwnd, app.btn_pin, IDC_BTN_PIN);
        const std::string pin_c = get_window_str(app.st_pin);
        BenchRequest rc = read_request_from_ui(app);
        if (!app.autotest_pin_dlg_ok || get_selected_preset(app) != OfficialPreset::Custom ||
            pin_c.find("Cores") == std::string::npos || rc.pin_mode != PinMode::Cores || rc.requested_cores != 1u) {
            ok = false;
        }

        // Action 1: Click Pin Cores/Threads... -> dialog pins Thread 0
        app.autotest_pin_action = 1;
        app.autotest_pin_dlg_ok = false;
        click_button(hwnd, app.btn_pin, IDC_BTN_PIN);
        const std::string pin_t = get_window_str(app.st_pin);
        BenchRequest rt = read_request_from_ui(app);
        if (!app.autotest_pin_dlg_ok || pin_t.find("Threads") == std::string::npos ||
            rt.pin_mode != PinMode::Threads || rt.requested_threads != 1u) {
            ok = false;
        }

        // Action 3: Click Pin Cores/Threads... -> Cancel must preserve Thread 0 pin state
        app.autotest_pin_action = 3;
        app.autotest_pin_dlg_ok = false;
        click_button(hwnd, app.btn_pin, IDC_BTN_PIN);
        if (!app.autotest_pin_dlg_ok || app.pin_mode != PinMode::Threads || app.pinned_indices.size() != 1u) {
            ok = false;
        }

        // Action 2: Click Pin Cores/Threads... -> Reset to Auto must clear manual pin
        app.autotest_pin_action = 2;
        app.autotest_pin_dlg_ok = false;
        click_button(hwnd, app.btn_pin, IDC_BTN_PIN);
        if (!app.autotest_pin_dlg_ok || app.pin_mode != PinMode::Auto || !app.pinned_indices.empty()) {
            ok = false;
        }
        select_combo(hwnd, app.cb_tmode, IDC_CB_TMODE, 0);
        record_gate(4, "Affinity Picker Dialog (Cores/Threads/Cancel/Auto)", ok,
                    ok ? "IDC_BTN_PIN + All/Clear/NoSMT/Core0/Thread0/Cancel/Auto OK" : "Affinity dialog check failed");
    }

    // -------------------------------------------------------------------------
    // GUI Gate 5: GUI "Verify All ISAs" Button (CLASSIC-1080P, 0-Byte Parity)
    // -------------------------------------------------------------------------
    {
        select_combo(hwnd, app.cb_preset, IDC_CB_PRESET, 4); // Classic 1080p
        select_combo(hwnd, app.cb_tmode, IDC_CB_TMODE, 0);   // All-Core
        click_button(hwnd, app.btn_verify_isa, IDC_BTN_VERIFY_ISA);
        const bool locked_while_running = app.running.load() ? (IsWindowEnabled(app.cb_preset) == FALSE) : true;
        const bool finished = wait_for_idle_pumping(app, 240);
        const std::string log_txt = get_window_str(app.ed_result);
        const bool ok = finished && locked_while_running &&
                        (log_txt.find("PASS (ALL ISAs 0-BYTE IDENTICAL)") != std::string::npos) &&
                        (log_txt.find("EXACT 0-BYTE MATCH") != std::string::npos) &&
                        (log_txt.find(kGoldenClassic1080pSha256) != std::string::npos) &&
                        (IsWindowEnabled(app.btn_bmp) == TRUE) &&
                        (IsWindowEnabled(app.btn_json) == TRUE);
        record_gate(5, "GUI Verify All ISAs Button (CLASSIC 0-Byte)", ok,
                    ok ? "All ISAs PASS + Golden SHA + Exports unlocked" : "Verify All ISAs button check failed");
    }

    // -------------------------------------------------------------------------
    // GUI Gate 6: GUI "Copy Report" Button -> Live Windows Clipboard Verification
    // -------------------------------------------------------------------------
    {
        click_button(hwnd, app.btn_copy, IDC_BTN_COPY);
        const std::string clip = read_clipboard_text(hwnd);
        const std::string ed = get_window_str(app.ed_result);
        const bool ok = !clip.empty() && (clip == ed) &&
                        (clip.find(kGoldenClassic1080pSha256) != std::string::npos);
        record_gate(6, "GUI Copy Report Button (Clipboard Readback)", ok,
                    ok ? "Exact clipboard match" : "Clipboard text mismatch or empty");
    }

    // -------------------------------------------------------------------------
    // GUI Gate 7: Custom GUI Controls (Odd 1921x1081, Bucket 16 vs 64, D1/D3, 10b)
    // -------------------------------------------------------------------------
    {
        bool ok = true;
        select_combo(hwnd, app.cb_preset, IDC_CB_PRESET, 5); // Custom
        select_combo(hwnd, app.cb_tmode, IDC_CB_TMODE, 0);   // All-Core
        set_edit_text_notify(hwnd, app.ed_width, IDC_ED_WIDTH, "1921");
        set_edit_text_notify(hwnd, app.ed_height, IDC_ED_HEIGHT, "1081");
        set_edit_text_notify(hwnd, app.ed_spp, IDC_ED_SPP, "1");
        set_edit_text_notify(hwnd, app.ed_duration, IDC_ED_DUR, "0");
        set_edit_text_notify(hwnd, app.ed_ramp, IDC_ED_RAMP, "0");
        select_combo(hwnd, app.cb_detail, IDC_CB_DETAIL, 1); // D2
        select_combo(hwnd, app.cb_bounce, IDC_CB_BOUNCE, 3); // 10 Bounces
        select_combo(hwnd, app.cb_isa, IDC_CB_ISA, 0);       // Auto ISA

        select_combo(hwnd, app.cb_bucket, IDC_CB_BUCKET, 2); // 16x16
        click_button(hwnd, app.btn_start, IDC_BTN_START);
        ok = ok && wait_for_idle_pumping(app, 120);
        std::string sha16;
        {
            std::lock_guard<std::mutex> lk(app.result_mutex);
            ok = ok && app.has_result && app.last_result.valid_score;
            sha16 = app.last_result.frame_sha256;
        }

        select_combo(hwnd, app.cb_bucket, IDC_CB_BUCKET, 4); // 64x64
        click_button(hwnd, app.btn_start, IDC_BTN_START);
        ok = ok && wait_for_idle_pumping(app, 120);
        std::string sha64;
        {
            std::lock_guard<std::mutex> lk(app.result_mutex);
            ok = ok && app.has_result && app.last_result.valid_score;
            sha64 = app.last_result.frame_sha256;
        }
        if (sha16.empty() || sha16 != sha64) ok = false;

        // Also test D1 + 1 Bounce + Scalar via dropdowns (last index in cb_isa)
        const int isa_count = static_cast<int>(SendMessageA(app.cb_isa, CB_GETCOUNT, 0, 0));
        select_combo(hwnd, app.cb_detail, IDC_CB_DETAIL, 0); // D1
        select_combo(hwnd, app.cb_bounce, IDC_CB_BOUNCE, 0); // 1 Bounce
        select_combo(hwnd, app.cb_isa, IDC_CB_ISA, std::max(0, isa_count - 1)); // Scalar
        select_combo(hwnd, app.cb_res, IDC_CB_RES, 0); // 1080p
        click_button(hwnd, app.btn_start, IDC_BTN_START);
        ok = ok && wait_for_idle_pumping(app, 120);
        {
            std::lock_guard<std::mutex> lk(app.result_mutex);
            ok = ok && app.has_result && app.last_result.valid_score &&
                 app.last_result.geometry_hash == kExpectedGeomHash[0];
        }

        // Also test D3 + 8 Bounces + Auto ISA via dropdowns
        select_combo(hwnd, app.cb_detail, IDC_CB_DETAIL, 2); // D3
        select_combo(hwnd, app.cb_bounce, IDC_CB_BOUNCE, 2); // 8 Bounces
        select_combo(hwnd, app.cb_isa, IDC_CB_ISA, 0);       // Auto ISA
        click_button(hwnd, app.btn_start, IDC_BTN_START);
        ok = ok && wait_for_idle_pumping(app, 120);
        {
            std::lock_guard<std::mutex> lk(app.result_mutex);
            ok = ok && app.has_result && app.last_result.valid_score &&
                 app.last_result.geometry_hash == kExpectedGeomHash[2];
        }

        // Also test D2 + 16 Bounces via dropdown (covers full 1b/6b/8b/10b/16b bounce ladder)
        select_combo(hwnd, app.cb_detail, IDC_CB_DETAIL, 1); // D2
        select_combo(hwnd, app.cb_bounce, IDC_CB_BOUNCE, 4); // 16 Bounces
        click_button(hwnd, app.btn_start, IDC_BTN_START);
        ok = ok && wait_for_idle_pumping(app, 120);
        {
            std::lock_guard<std::mutex> lk(app.result_mutex);
            ok = ok && app.has_result && app.last_result.valid_score &&
                 app.last_result.max_bounces == 16u;
        }
        record_gate(7, "GUI Custom Controls (Odd Res, Bkts, D1/D3, 1b..16b)", ok,
                    ok ? "1921x1081 Bkt16==Bkt64 + D1 1b Scalar + D3 8b + D2 16b OK" : "Custom GUI run failed");
    }

    // -------------------------------------------------------------------------
    // GUI Gate 8: Cancel Stress (Benchmark + Verify All ISAs) & Export Lockout
    // -------------------------------------------------------------------------
    {
        bool ok = true;
        // Cycle 1: Start a 15s Custom soak benchmark and cancel mid-run
        select_combo(hwnd, app.cb_preset, IDC_CB_PRESET, 5); // Custom
        select_combo(hwnd, app.cb_res, IDC_CB_RES, 0);       // 1080p
        select_combo(hwnd, app.cb_detail, IDC_CB_DETAIL, 1); // D2
        select_combo(hwnd, app.cb_bounce, IDC_CB_BOUNCE, 1); // 6b
        select_combo(hwnd, app.cb_isa, IDC_CB_ISA, 0);       // Auto
        select_combo(hwnd, app.cb_bucket, IDC_CB_BUCKET, 0); // Auto
        set_edit_text_notify(hwnd, app.ed_spp, IDC_ED_SPP, "4");
        set_edit_text_notify(hwnd, app.ed_duration, IDC_ED_DUR, "15");
        set_edit_text_notify(hwnd, app.ed_ramp, IDC_ED_RAMP, "160");

        click_button(hwnd, app.btn_start, IDC_BTN_START);
        pump_messages_ms(350);
        if (app.running.load()) {
            click_button(hwnd, app.btn_start, IDC_BTN_START); // Cancel Render
        }
        ok = ok && wait_for_idle_pumping(app, 30);
        if (IsWindowEnabled(app.btn_bmp) != FALSE || IsWindowEnabled(app.btn_json) != FALSE) {
            ok = false;
        }

        // Cycle 2: Start a heavy Verify All ISAs sweep (Classic 1080p 16 spp x4 ISAs) and cancel mid-run
        select_combo(hwnd, app.cb_preset, IDC_CB_PRESET, 4); // Classic 1080p
        select_combo(hwnd, app.cb_tmode, IDC_CB_TMODE, 0);   // All-Core
        click_button(hwnd, app.btn_verify_isa, IDC_BTN_VERIFY_ISA);
        pump_messages_ms(200);
        if (app.running.load()) {
            click_button(hwnd, app.btn_start, IDC_BTN_START); // Cancel Render
        }
        ok = ok && wait_for_idle_pumping(app, 30);
        if (IsWindowEnabled(app.btn_bmp) != FALSE || IsWindowEnabled(app.btn_json) != FALSE) {
            ok = false;
        }
        record_gate(8, "GUI Cancel (Bench + VerifyISA) & Export Lock", ok,
                    ok ? "Bench + VerifyISA cancel clean, BMP/JSON locked" : "Cancel or export lockout failed");
    }

    // -------------------------------------------------------------------------
    // GUI Gate 9: GUI 3s Persistent Soak + JSON & 24-bit BMP Export Verification
    // -------------------------------------------------------------------------
    {
        select_combo(hwnd, app.cb_preset, IDC_CB_PRESET, 5); // Custom
        select_combo(hwnd, app.cb_res, IDC_CB_RES, 0);       // 1080p
        select_combo(hwnd, app.cb_detail, IDC_CB_DETAIL, 1); // D2
        select_combo(hwnd, app.cb_bounce, IDC_CB_BOUNCE, 1); // 6b
        select_combo(hwnd, app.cb_isa, IDC_CB_ISA, 0);       // Auto
        select_combo(hwnd, app.cb_bucket, IDC_CB_BUCKET, 0); // Auto
        set_edit_text_notify(hwnd, app.ed_spp, IDC_ED_SPP, "2");
        set_edit_text_notify(hwnd, app.ed_duration, IDC_ED_DUR, "3");
        set_edit_text_notify(hwnd, app.ed_ramp, IDC_ED_RAMP, "160");

        click_button(hwnd, app.btn_start, IDC_BTN_START);
        bool ok = wait_for_idle_pumping(app, 120);

        char tmp_dir[MAX_PATH]{};
        const DWORD tlen = GetTempPathA(MAX_PATH, tmp_dir);
        const std::string base_dir = (tlen > 0u && tlen < MAX_PATH) ? std::string(tmp_dir, tlen) : ".";
        const std::string jpath = join_win_path(base_dir, "_zapt_gui_selftest.json");
        const std::string bpath = join_win_path(base_dir, "_zapt_gui_selftest.bmp");

        bool j_ok = false, b_ok = false;
        std::streamoff bmp_sz = 0;
        std::string jtxt;
        {
            std::lock_guard<std::mutex> lk1(app.result_mutex);
            std::lock_guard<std::mutex> lk2(app.fb_mutex);
            ok = ok && app.has_result && app.last_result.valid_score &&
                 (app.last_result.sha_mismatches == 0u) &&
                 (IsWindowEnabled(app.btn_bmp) == TRUE) &&
                 (IsWindowEnabled(app.btn_json) == TRUE);
            if (ok) {
                j_ok = write_result_json(jpath, app.cpu, app.last_result);
                b_ok = write_bmp24(bpath, app.fb_w, app.fb_h, app.rgb24);
            }
        }
        if (j_ok) {
            std::ifstream jfs(jpath);
            std::ostringstream js;
            js << jfs.rdbuf();
            jtxt = js.str();
        }
        char bmp_magic[2]{};
        if (b_ok) {
            std::ifstream bfs(bpath, std::ios::binary | std::ios::ate);
            if (bfs) {
                bmp_sz = bfs.tellg();
                bfs.seekg(0, std::ios::beg);
                bfs.read(bmp_magic, 2);
            }
        }
        (void)std::remove(jpath.c_str());
        (void)std::remove(bpath.c_str());

        const bool j_valid = j_ok &&
            (jtxt.find("\"valid_score\": true") != std::string::npos) &&
            (jtxt.find(kGoldenSentinelSha256) != std::string::npos) &&
            (jtxt.find("\"sha_mismatches\": 0") != std::string::npos);
        const bool b_valid = b_ok && (bmp_sz == 6220854) && (bmp_magic[0] == 'B' && bmp_magic[1] == 'M');
        ok = ok && j_valid && b_valid;
        record_gate(9, "GUI 3s Soak + JSON & 24-bit BMP Export", ok,
                    ok ? "0 SHA-Diff | JSON OK | BMP 6220854B" : "Soak or export verification failed");
    }

    // -------------------------------------------------------------------------
    // GUI Gate 10: GUI Official Preset End-to-End (CLASSIC-1080P or XTREME-4K)
    // -------------------------------------------------------------------------
    {
        const int target_preset = quick_mode ? 4 : 0;
        const char* expected_sha = quick_mode ? kGoldenClassic1080pSha256 : kGoldenXtreme4kD2Sha256;
        select_combo(hwnd, app.cb_preset, IDC_CB_PRESET, target_preset);
        select_combo(hwnd, app.cb_tmode, IDC_CB_TMODE, 0);
        click_button(hwnd, app.btn_start, IDC_BTN_START);
        bool ok = wait_for_idle_pumping(app, quick_mode ? 180 : 1200);
        std::string det;
        {
            std::lock_guard<std::mutex> lk(app.result_mutex);
            const bool math_ok = app.has_result && !app.last_result.cancelled &&
                app.last_result.verify.canonical_frame_ok &&
                app.last_result.verify.sentinel_ok &&
                app.last_result.verify.spot.passed &&
                app.last_result.verify.geom_hash_ok &&
                app.last_result.verify.tiles_complete_ok &&
                (app.last_result.frame_sha256 == expected_sha);
            ok = ok && math_ok;
            char db[160]{};
            std::snprintf(db, sizeof(db), "%s | %u pts | %.2f MRays/s | SHA %.12s...",
                          app.last_result.preset_code.c_str(), app.last_result.score_pts,
                          app.last_result.primary_mrays_s, app.last_result.frame_sha256.c_str());
            det = db;
        }
        record_gate(10, quick_mode ? "GUI Official CLASSIC-1080P (Canonical SHA)" : "GUI Official XTREME-4K (Canonical SHA)",
                    ok, det);
    }

    // Cancel & join any lingering worker BEFORE destroying the window to prevent PostMessageA to dead HWND
    app.cancel_flag.store(true, std::memory_order_release);
    KillTimer(hwnd, kTimerIdPreview);
    if (app.worker.joinable()) {
        app.worker.join();
    }
    DestroyWindow(hwnd);
    pump_messages_ms(50);
    destroy_gui_resources(app);
    UnregisterClassA(kClassName, h_inst);

    const bool all_ok = (failed == 0 && passed == 10);
    rep << "========================================================================\n";
    rep << " WIN32 GUI SELF-TEST RESULT: " << (all_ok ? "ALL 10/10 GATES PASSED (EXIT=0)" : "FAILED")
        << " (" << passed << "/10 passed, " << failed << " failed)\n";
    rep << "========================================================================\n";

    std::vector<std::string> save_candidates;
    save_candidates.push_back(join_win_path(resolve_selftest_dir(), "v20_win_gui_selftest_report.txt"));
    save_candidates.push_back("v20_win_gui_selftest_report.txt");
    {
        const DWORD need_tmp = GetTempPathA(0u, nullptr);
        if (need_tmp > 0u && need_tmp <= 32768u) {
            std::string tmp_dir(static_cast<size_t>(need_tmp), '\0');
            const DWORD tlen = GetTempPathA(need_tmp, tmp_dir.data());
            if (tlen > 0u && tlen < need_tmp) {
                save_candidates.push_back(join_win_path(std::string(tmp_dir.data(), static_cast<size_t>(tlen)), "v20_win_gui_selftest_report.txt"));
            }
        }
    }
    std::string saved_path = "(write failed)";
    for (const std::string& cand : save_candidates) {
        std::ofstream ofs(cand, std::ios::binary | std::ios::trunc);
        if (ofs) {
            ofs << rep.str();
            if (ofs.good()) {
                saved_path = cand;
                break;
            }
        }
    }
    std::printf("========================================================================\n");
    std::printf(" WIN32 GUI SELF-TEST RESULT: %s (%d/10 passed, %d failed)\n",
                all_ok ? "ALL 10/10 GATES PASSED (EXIT=0)" : "FAILED", passed, failed);
    std::printf(" Report: %s\n", saved_path.c_str());
    std::printf("========================================================================\n");
    return all_ok ? 0 : 1;
}

} // namespace zapt
