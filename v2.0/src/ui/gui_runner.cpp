#include "ui/gui_win32.h"
#include "ui/gui_state.h"
#include <commdlg.h>
#include "contracts/sha256.h"
#include "core/bench_config.h"
#include "core/bvh_builder.h"
#include "core/cpu_topology.h"
#include "core/io_export.h"
#include "core/scene_generator.h"
#include "core/thread_scheduler.h"
#include "guard/verify_guard.h"
#include "guard/verify_parity.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <exception>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace zapt::ui {

void start_benchmark(AppState& app) {
    if (app.running.load()) {
        app.cancel_flag.store(true);
        {
            std::lock_guard<std::mutex> lk(app.result_mutex);
            app.status_text = "Cancelling active worker threads...";
        }
        sync_control_locks(app);
        InvalidateRect(app.hwnd, nullptr, FALSE);
        return;
    }
    if (app.worker.joinable()) app.worker.join();

    const BenchRequest req = read_request_from_ui(app);
    const uint64_t fb_bytes = estimate_framebuffer_bytes(req.cfg.width, req.cfg.height);
    const uint64_t fb_mb = fb_bytes / (1024ull * 1024ull);
    MEMORYSTATUSEX mem{};
    mem.dwLength = sizeof(mem);
    if (GlobalMemoryStatusEx(&mem)) {
        const uint64_t avail_mb = static_cast<uint64_t>(mem.ullAvailPhys / (1024ull * 1024ull));
        const uint64_t scene_est_mb = (req.cfg.scene_detail >= 4u) ? 1600ull : 64ull;
        if (fb_mb + scene_est_mb > avail_mb) {
            char msg[256]{};
            std::snprintf(msg, sizeof(msg),
                "Preset requires ~%llu MB RAM (FB %llu MB + Scene), available RAM is %llu MB.\n\nContinue anyway?",
                static_cast<unsigned long long>(fb_mb + scene_est_mb),
                static_cast<unsigned long long>(fb_mb),
                static_cast<unsigned long long>(avail_mb));
            if (MessageBoxA(app.hwnd, msg, "Zeo_Acinuz Path Tracer V2.0 Memory Warning", MB_YESNO | MB_ICONWARNING) != IDYES) {
                return;
            }
        }
    }

    uint32_t cores_used = 1u;
    std::vector<ThreadSlot> slots = resolve_thread_slots(app.cpu, req, cores_used);
    const IsaPath used_isa = resolve_isa(req, app.cpu);
    const uint32_t bucket_size = resolve_bucket_size(req, app.cpu, static_cast<uint32_t>(slots.size()));
    const uint32_t tiles_x = (req.cfg.width + bucket_size - 1u) / bucket_size;
    const uint32_t tiles_y = (req.cfg.height + bucket_size - 1u) / bucket_size;
    const uint32_t total_buckets = tiles_x * tiles_y;

    try {
        std::lock_guard<std::mutex> lk(app.fb_mutex);
        app.fb_ready = false;
        app.rgb24.assign(static_cast<size_t>(fb_bytes), 0u);
        app.bucket_states.assign(total_buckets, 0u);
        app.fb_w = req.cfg.width;
        app.fb_h = req.cfg.height;
        app.fb_bucket_size = bucket_size;
        app.fb_tiles_x = tiles_x;
        app.fb_tiles_y = tiles_y;
        app.fb_total_buckets = total_buckets;
        app.fb_ready = true;
    } catch (...) {
        MessageBoxA(app.hwnd, "Failed to allocate framebuffer memory.", "Zeo_Acinuz Path Tracer V2.0 OOM", MB_OK | MB_ICONERROR);
        return;
    }

    app.completed_buckets.store(0u);
    app.current_pass.store(1u);
    app.active_duration_sec.store(req.duration_sec);
    app.live_sha_mismatches.store(0u);
    app.cancel_flag.store(false);
    const uint64_t this_run = app.run_seq.fetch_add(1u, std::memory_order_acq_rel) + 1u;
    app.phase_pre_or_post.store(true);
    app.running.store(true);
    app.run_start_ns.store(steady_now_ns(), std::memory_order_release);
    {
        std::lock_guard<std::mutex> lk(app.result_mutex);
        char st[256]{};
        std::snprintf(st, sizeof(st), "Running Golden Sentinel + building Detail %u SAH BVH...", req.cfg.scene_detail);
        app.status_text = st;
    }
    sync_control_locks(app);
    SetTimer(app.hwnd, kTimerIdPreview, 125u, nullptr);
    InvalidateRect(app.hwnd, nullptr, FALSE);

    app.worker = std::thread([&app, this_run, req, used_isa, cores_used, bucket_size, slots = std::move(slots)]() {
      try {
        std::string sentinel_sha;
        double sentinel_ms = 0.0;
        bool sentinel_ok = false;
        double gen_ms = 0.0;
        double bvh_ms = 0.0;
        Scene scene{};

        if (!app.cancel_flag.load()) {
            sentinel_ok = run_golden_sentinel(used_isa, sentinel_sha, sentinel_ms);
        }
        if (!app.cancel_flag.load()) {
            scene = generate_benchmark_geometry(req.cfg.scene_detail, gen_ms);
        }
        if (!app.cancel_flag.load()) {
            build_scene_bvh(scene, bvh_ms);
        }

        app.run_start_ns.store(steady_now_ns(), std::memory_order_release);
        app.phase_pre_or_post.store(false, std::memory_order_release);

        uint32_t first_pts = 0u;
        uint32_t last_pts = 0u;
        SoakRenderResult soak{};
        bool cancelled = app.cancel_flag.load();
        if (!cancelled) {
            soak = render_soak_mt(
                scene, req.cfg, used_isa, slots, app.rgb24,
                req.duration_sec, req.ramp_ms,
                &app.completed_buckets, &app.bucket_states, &app.cancel_flag, bucket_size,
                &app.current_pass, &app.live_sha_mismatches,
                [&](uint32_t pass_idx, const BucketRenderStats& pst, double, uint32_t) {
                    const double pass_mrays = (pst.render_ms > 0.0)
                        ? (static_cast<double>(pst.primary_rays) / (pst.render_ms / 1000.0)) / 1.0e6
                        : 0.0;
                    const uint32_t pass_pts = compute_score_pts(pass_mrays, req.cfg.scene_detail, req.cfg.max_bounces);
                    if (pass_idx == 1u) first_pts = pass_pts;
                    last_pts = pass_pts;
                });
            cancelled = soak.cancelled || app.cancel_flag.load();
        }

        if (first_pts == 0u && soak.first_pass_ms > 0.0) {
            const double mr1 = (static_cast<double>(soak.agg_stats.primary_rays) / (soak.first_pass_ms / 1000.0)) / 1.0e6;
            first_pts = compute_score_pts(mr1, req.cfg.scene_detail, req.cfg.max_bounces);
        }
        if (last_pts == 0u && soak.last_pass_ms > 0.0) {
            const double mrn = (static_cast<double>(soak.agg_stats.primary_rays) / (soak.last_pass_ms / 1000.0)) / 1.0e6;
            last_pts = compute_score_pts(mrn, req.cfg.scene_detail, req.cfg.max_bounces);
        }

        SpotVerifyStats spot{};
        bool dbg_post = false;
        if (!cancelled) {
            app.phase_pre_or_post.store(true);
            {
                std::lock_guard<std::mutex> lk(app.result_mutex);
                app.status_text = "Verifying 64-pixel Scalar Spot-Check + SHA-256 + QPC Anti-Skew...";
            }
            spot = spot_verify_framebuffer(scene, req.cfg, app.rgb24, 8u);
            dbg_post = check_debugger_live();
        }

        BenchResult res = finalize_bench_result(
            app.cpu, req, used_isa, cores_used, bucket_size, scene, gen_ms, bvh_ms, soak.agg_stats,
            app.rgb24, cancelled, sentinel_ok, sentinel_sha, sentinel_ms, spot, dbg_post,
            std::max(1u, soak.passes_completed), soak.total_wall_ms, first_pts, last_pts, soak.sha_mismatches);
        {
            std::lock_guard<std::mutex> lk(app.result_mutex);
            app.last_result = std::move(res);
            app.has_result = true;
            if (cancelled) {
                app.status_text = "Render cancelled.";
            } else if (!app.last_result.valid_score) {
                app.status_text = app.last_result.status_badge;
            } else {
                char st[256]{};
                std::snprintf(st, sizeof(st),
                    "%s | %u pts | %.2f MRays/s | %.2f s QPC | Spot %u/%u | SHA %.14s...",
                    app.last_result.status_badge.c_str(),
                    app.last_result.score_pts,
                    app.last_result.primary_mrays_s,
                    app.last_result.render_ms / 1000.0,
                    app.last_result.verify.spot.pixels_checked - app.last_result.verify.spot.pixels_mismatched,
                    app.last_result.verify.spot.pixels_checked,
                    app.last_result.frame_sha256.c_str());
                app.status_text = st;
            }
        }
      } catch (const std::exception& e) {
        std::lock_guard<std::mutex> lk(app.result_mutex);
        app.status_text = std::string("Out of Memory / Engine Error: ") + e.what();
      } catch (...) {
        std::lock_guard<std::mutex> lk(app.result_mutex);
        app.status_text = "Out of Memory / Engine Error (allocation failed).";
      }
      app.running.store(false, std::memory_order_release);
      PostMessageA(app.hwnd, WM_BENCH_DONE, static_cast<WPARAM>(this_run), 0);
    });
}

void save_bmp_dialog(AppState& app) {
    if (app.running.load()) return;
    char filename[MAX_PATH]{};
    {
        std::lock_guard<std::mutex> lk(app.result_mutex);
        if (!app.has_result || app.last_result.cancelled) return;
        std::snprintf(filename, sizeof(filename), "ZeoAcinuzPathTracer_V20_%s_%uC%uT.bmp",
                      app.last_result.preset_code.c_str(), app.last_result.cores_used, app.last_result.threads_used);
    }
    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = app.hwnd;
    ofn.lpstrFilter = "24-bit Bitmap (*.bmp)\0*.bmp\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = filename;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = "bmp";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (GetSaveFileNameA(&ofn)) {
        bool ok = false;
        {
            std::lock_guard<std::mutex> lk(app.fb_mutex);
            ok = write_bmp24(filename, app.fb_w, app.fb_h, app.rgb24);
        }
        if (ok) {
            std::lock_guard<std::mutex> lk(app.result_mutex);
            app.status_text = std::string("Saved BMP: ") + filename;
        } else {
            MessageBoxA(app.hwnd, "Failed to write BMP file.", "Save Error", MB_OK | MB_ICONERROR);
        }
        InvalidateRect(app.hwnd, nullptr, FALSE);
    }
}

void export_json_dialog(AppState& app) {
    if (app.running.load()) return;
    char filename[MAX_PATH]{};
    {
        std::lock_guard<std::mutex> lk(app.result_mutex);
        if (!app.has_result || app.last_result.cancelled) return;
        std::snprintf(filename, sizeof(filename), "ZeoAcinuzPathTracer_V20_%s_%upts.json",
                      app.last_result.preset_code.c_str(), app.last_result.score_pts);
    }
    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = app.hwnd;
    ofn.lpstrFilter = "JSON Verification (*.json)\0*.json\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = filename;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = "json";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (GetSaveFileNameA(&ofn)) {
        bool ok = false;
        {
            std::lock_guard<std::mutex> lk(app.result_mutex);
            ok = write_result_json(filename, app.cpu, app.last_result);
            if (ok) app.status_text = std::string("Exported JSON: ") + filename;
        }
        if (!ok) MessageBoxA(app.hwnd, "Failed to write JSON file.", "Export Error", MB_OK | MB_ICONERROR);
        InvalidateRect(app.hwnd, nullptr, FALSE);
    }
}

namespace {

LRESULT CALLBACK main_wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* app = reinterpret_cast<AppState*>(GetWindowLongPtrA(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_NCCREATE: {
            const auto* cs = reinterpret_cast<const CREATESTRUCTA*>(lParam);
            SetWindowLongPtrA(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return TRUE;
        }
        case WM_CREATE: {
            if (app != nullptr) {
                app->hwnd = hwnd;
                create_sidebar_controls(*app, hwnd);
            }
            return 0;
        }
        case WM_ERASEBKGND: {
            return 1;
        }
        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            mmi->ptMinTrackSize.x = 820;
            mmi->ptMinTrackSize.y = 580;
            return 0;
        }
        case WM_SIZE: {
            if (app != nullptr) {
                layout_sidebar_result_box(*app, static_cast<int>(HIWORD(lParam)));
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_CTLCOLORSTATIC: {
            if (app != nullptr) {
                HDC hdc = reinterpret_cast<HDC>(wParam);
                HWND h_ctrl = reinterpret_cast<HWND>(lParam);
                if (h_ctrl == app->ed_result) {
                    SetTextColor(hdc, RGB(218, 228, 242));
                    SetBkColor(hdc, RGB(20, 23, 30));
                    return reinterpret_cast<LRESULT>(app->br_edit);
                }
                if (h_ctrl == app->st_pin && app->pin_mode != PinMode::Auto && !app->pinned_indices.empty()) {
                    SetTextColor(hdc, RGB(242, 186, 62));
                    SetBkColor(hdc, RGB(28, 31, 39));
                    return reinterpret_cast<LRESULT>(app->br_sidebar);
                }
                SetTextColor(hdc, RGB(224, 230, 240));
                SetBkColor(hdc, RGB(28, 31, 39));
                return reinterpret_cast<LRESULT>(app->br_sidebar);
            }
            break;
        }
        case WM_COMMAND: {
            if (app == nullptr) break;
            const int id = LOWORD(wParam);
            const int code = HIWORD(wParam);
            if (id == IDC_CB_PRESET && code == CBN_SELCHANGE) {
                apply_preset_to_ui(*app, get_selected_preset(*app));
                return 0;
            }
            if (id == IDC_CB_TMODE && code == CBN_SELCHANGE) {
                const int sel = static_cast<int>(SendMessageA(app->cb_tmode, CB_GETCURSEL, 0, 0));
                if (sel == 3 && get_selected_preset(*app) != OfficialPreset::Custom) {
                    SendMessageA(app->cb_preset, CB_SETCURSEL, static_cast<WPARAM>(OfficialPreset::Custom), 0);
                    sync_control_locks(*app);
                }
                if (sel >= 0 && sel <= 3) apply_thread_mode_to_edits(*app, static_cast<ThreadMode>(sel));
                InvalidateRect(app->st_pin, nullptr, TRUE);
                return 0;
            }
            if (id == IDC_CB_RES && code == CBN_SELCHANGE) {
                const int sel = static_cast<int>(SendMessageA(app->cb_res, CB_GETCURSEL, 0, 0));
                if (sel >= 0 && sel <= 6) apply_res_preset_to_edits(*app, static_cast<ResPreset>(sel));
                return 0;
            }
            if ((id == IDC_ED_WIDTH || id == IDC_ED_HEIGHT) && code == EN_CHANGE && !app->updating_controls) {
                SendMessageA(app->cb_res, CB_SETCURSEL, static_cast<WPARAM>(ResPreset::Custom), 0);
                update_fb_mem_label(*app);
                return 0;
            }
            if ((id == IDC_ED_CORES || id == IDC_ED_THREADS) && code == EN_CHANGE && !app->updating_controls) {
                app->pin_mode = PinMode::Auto;
                app->pinned_indices.clear();
                SendMessageA(app->cb_tmode, CB_SETCURSEL, static_cast<WPARAM>(ThreadMode::Custom), 0);
                update_pin_status_label(*app);
                InvalidateRect(app->st_pin, nullptr, TRUE);
                return 0;
            }
            if (id == IDC_BTN_PIN && code == BN_CLICKED) {
                if (!app->running.load() && show_affinity_picker_dialog(*app)) {
                    if (app->pin_mode != PinMode::Auto && !app->pinned_indices.empty()) {
                        uint32_t c_used = 1u;
                        const std::vector<ThreadSlot> slots =
                            build_manual_thread_slots(app->cpu, app->pin_mode, app->pinned_indices, c_used);
                        app->updating_controls = true;
                        SendMessageA(app->cb_preset, CB_SETCURSEL, static_cast<WPARAM>(OfficialPreset::Custom), 0);
                        SendMessageA(app->cb_tmode, CB_SETCURSEL, static_cast<WPARAM>(ThreadMode::Custom), 0);
                        set_edit_u32(app->ed_cores, c_used);
                        set_edit_u32(app->ed_threads, static_cast<uint32_t>(slots.size()));
                        app->updating_controls = false;
                    } else {
                        const int tm_sel = static_cast<int>(SendMessageA(app->cb_tmode, CB_GETCURSEL, 0, 0));
                        if (tm_sel >= 0 && tm_sel <= 2) {
                            apply_thread_mode_to_edits(*app, static_cast<ThreadMode>(tm_sel));
                        }
                    }
                    update_pin_status_label(*app);
                    sync_control_locks(*app);
                    InvalidateRect(app->st_pin, nullptr, TRUE);
                }
                return 0;
            }
            if (id == IDC_BTN_START && code == BN_CLICKED) { start_benchmark(*app); return 0; }
            if (id == IDC_BTN_BMP   && code == BN_CLICKED) { save_bmp_dialog(*app); return 0; }
            if (id == IDC_BTN_JSON  && code == BN_CLICKED) { export_json_dialog(*app); return 0; }
            break;
        }
        case WM_TIMER: {
            if (app != nullptr && wParam == kTimerIdPreview) {
                RECT rc{};
                GetClientRect(hwnd, &rc);
                RECT vp{kSidebarWidth, 0, rc.right, rc.bottom};
                InvalidateRect(hwnd, &vp, FALSE);
                return 0;
            }
            break;
        }
        case WM_BENCH_DONE: {
            if (app != nullptr) {
                const uint64_t msg_run = static_cast<uint64_t>(wParam);
                if (msg_run != app->run_seq.load(std::memory_order_acquire)) {
                    return 0;
                }
                KillTimer(hwnd, kTimerIdPreview);
                if (app->worker.joinable()) app->worker.join();
                std::string summary;
                {
                    std::lock_guard<std::mutex> lk(app->result_mutex);
                    summary = format_result_summary(app->cpu, app->last_result);
                }
                SetWindowTextA(app->ed_result, summary.c_str());
                sync_control_locks(*app);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            if (app != nullptr) {
                RECT rc{};
                GetClientRect(hwnd, &rc);
                paint_viewport(*app, hdc, rc);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_CLOSE: {
            if (app != nullptr) {
                app->cancel_flag.store(true);
                KillTimer(hwnd, kTimerIdPreview);
                if (app->worker.joinable()) app->worker.join();
            }
            DestroyWindow(hwnd);
            return 0;
        }
        case WM_DESTROY: {
            PostQuitMessage(0);
            return 0;
        }
        default: break;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

} // namespace
} // namespace zapt::ui

namespace zapt {

int run_gui(const CpuInfo& cpu) {
    // Keep Win32 UI message pump responsive above BELOW_NORMAL worker threads
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    ui::AppState app{};
    app.cpu = cpu;
    app.font_ui = CreateFontA(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, "Segoe UI");
    app.font_bold = CreateFontA(-13, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, "Segoe UI");
    app.font_score = CreateFontA(-26, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, "Segoe UI");
    app.font_mono = CreateFontA(-11, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, "Consolas");
    app.br_sidebar = CreateSolidBrush(RGB(28, 31, 39));
    app.br_edit = CreateSolidBrush(RGB(20, 23, 30));

    HINSTANCE h_inst = GetModuleHandleA(nullptr);
    const char* kClassName = "ZeoAcinuzPathTracerV20Window";
    WNDCLASSEXA wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = ui::main_wnd_proc;
    wc.hInstance = h_inst;
    wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
    wc.hbrBackground = app.br_sidebar;
    wc.lpszClassName = kClassName;
    RegisterClassExA(&wc);

    // Compact screenshot-friendly window layout
    const int init_w = 960;
    const int init_h = 620;
    const int sx = std::max(0, (GetSystemMetrics(SM_CXSCREEN) - init_w) / 2);
    const int sy = std::max(0, (GetSystemMetrics(SM_CYSCREEN) - init_h) / 2);
    char title[180]{};
    std::snprintf(title, sizeof(title), "%s %s - %s", kBenchName, kBenchVersion, cpu.brand.c_str());

    HWND hwnd = CreateWindowExA(0, kClassName, title, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                sx, sy, init_w, init_h, nullptr, nullptr, h_inst, &app);
    if (hwnd != nullptr) {
        ShowWindow(hwnd, SW_SHOW);
        UpdateWindow(hwnd);
        MSG msg{};
        while (GetMessageA(&msg, nullptr, 0, 0) > 0) {
            if (!IsDialogMessageA(hwnd, &msg)) {
                TranslateMessage(&msg);
                DispatchMessageA(&msg);
            }
        }
    }

    if (app.worker.joinable()) {
        app.cancel_flag.store(true);
        app.worker.join();
    }
    if (app.font_ui) DeleteObject(app.font_ui);
    if (app.font_bold) DeleteObject(app.font_bold);
    if (app.font_score) DeleteObject(app.font_score);
    if (app.font_mono) DeleteObject(app.font_mono);
    if (app.br_sidebar) DeleteObject(app.br_sidebar);
    if (app.br_edit) DeleteObject(app.br_edit);
    return 0;
}

} // namespace zapt
