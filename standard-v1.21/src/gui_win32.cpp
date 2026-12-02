#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commdlg.h>
#include "gui_win32.h"
#include "sha256.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace zapt {
namespace {

constexpr UINT WM_BENCH_DONE = WM_APP + 1;
constexpr UINT_PTR kTimerIdPreview = 1;
constexpr int kSidebarWidth = 344;
constexpr int kFooterHeight = 38;

enum ControlId : int {
    IDC_CB_RES = 1001,
    IDC_ED_WIDTH = 1002,
    IDC_ED_HEIGHT = 1003,
    IDC_ST_FBMEM = 1004,
    IDC_CB_TMODE = 1005,
    IDC_ED_CORES = 1006,
    IDC_ED_THREADS = 1007,
    IDC_CB_ISA = 1008,
    IDC_CB_BUCKET = 1009,
    IDC_ED_SPP = 1010,
    IDC_CB_DETAIL = 1011,
    IDC_CB_DURATION = 1012,
    IDC_BTN_START = 1013,
    IDC_BTN_BMP = 1014,
    IDC_BTN_JSON = 1015,
    IDC_ED_RESULT = 1016
};

struct AppState {
    CpuInfo cpu{};
    HWND hwnd = nullptr;
    HFONT font_ui = nullptr;
    HFONT font_bold = nullptr;
    HFONT font_mono = nullptr;
    HBRUSH br_sidebar = nullptr;
    HBRUSH br_edit = nullptr;
    HWND cb_res = nullptr;
    HWND ed_width = nullptr;
    HWND ed_height = nullptr;
    HWND st_fbmem = nullptr;
    HWND cb_tmode = nullptr;
    HWND ed_cores = nullptr;
    HWND ed_threads = nullptr;
    HWND cb_isa = nullptr;
    HWND cb_bucket = nullptr;
    HWND ed_spp = nullptr;
    HWND cb_detail = nullptr;
    HWND cb_duration = nullptr;
    HWND btn_start = nullptr;
    HWND btn_bmp = nullptr;
    HWND btn_json = nullptr;
    HWND ed_result = nullptr;
    bool updating_controls = false;

    std::mutex fb_mutex;
    std::vector<uint8_t> rgb24;
    std::vector<uint8_t> bucket_states;
    uint32_t fb_w = 0;
    uint32_t fb_h = 0;
    uint32_t fb_bucket_size = 32;
    uint32_t fb_tiles_x = 0;
    uint32_t fb_tiles_y = 0;
    uint32_t fb_total_buckets = 0;
    bool fb_ready = false;

    std::atomic<uint32_t> completed_buckets{0};
    std::atomic<uint32_t> current_pass{1};
    std::atomic<uint32_t> active_duration_sec{0};
    std::atomic<uint32_t> live_sha_mismatches{0};
    std::atomic<bool> cancel_flag{false};
    std::atomic<bool> running{false};
    std::atomic<bool> building_scene{false};
    std::chrono::steady_clock::time_point run_start{};

    std::mutex result_mutex;
    BenchResult last_result{};
    bool has_result = false;
    std::string status_text = "Ready. Configure resolution (1080p-32K), cores/threads, and duration, then click Start.";
    std::thread worker;
    std::vector<uint8_t> preview_bgra;
};

uint32_t read_edit_u32(HWND h_edit, uint32_t fallback) {
    char buf[64]{};
    GetWindowTextA(h_edit, buf, static_cast<int>(sizeof(buf)));
    char* end_ptr = nullptr;
    const unsigned long val = std::strtoul(buf, &end_ptr, 10);
    if (end_ptr == buf) {
        return fallback;
    }
    return static_cast<uint32_t>(val);
}

void set_edit_u32(HWND h_edit, uint32_t value) {
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%u", value);
    SetWindowTextA(h_edit, buf);
}

void update_fb_mem_label(AppState& app) {
    const uint32_t w = std::clamp(read_edit_u32(app.ed_width, kMinRenderWidth), kMinRenderWidth, kMaxRenderWidth);
    const uint32_t h = std::clamp(read_edit_u32(app.ed_height, kMinRenderHeight), kMinRenderHeight, kMaxRenderHeight);
    const double mb = static_cast<double>(estimate_framebuffer_bytes(w, h)) / (1024.0 * 1024.0);
    char buf[96]{};
    if (mb >= 1024.0) {
        std::snprintf(buf, sizeof(buf), "Framebuffer: %.2f GB (%ux%u)", mb / 1024.0, w, h);
    } else {
        std::snprintf(buf, sizeof(buf), "Framebuffer: %.1f MB (%ux%u)", mb, w, h);
    }
    SetWindowTextA(app.st_fbmem, buf);
}

void apply_res_preset_to_edits(AppState& app, ResPreset preset) {
    if (preset == ResPreset::Custom) {
        update_fb_mem_label(app);
        return;
    }
    uint32_t w = kMinRenderWidth;
    uint32_t h = kMinRenderHeight;
    res_preset_dimensions(preset, w, h);
    app.updating_controls = true;
    set_edit_u32(app.ed_width, w);
    set_edit_u32(app.ed_height, h);
    app.updating_controls = false;
    update_fb_mem_label(app);
}

void apply_thread_mode_to_edits(AppState& app, ThreadMode mode) {
    if (mode == ThreadMode::Custom) {
        return;
    }
    app.updating_controls = true;
    if (mode == ThreadMode::AllCore) {
        set_edit_u32(app.ed_cores, app.cpu.physical_cores);
        set_edit_u32(app.ed_threads, app.cpu.logical_threads);
    } else if (mode == ThreadMode::SingleCore) {
        set_edit_u32(app.ed_cores, 1u);
        set_edit_u32(app.ed_threads, std::max(1u, app.cpu.single_core_threads));
    } else if (mode == ThreadMode::SingleThread) {
        set_edit_u32(app.ed_cores, 1u);
        set_edit_u32(app.ed_threads, 1u);
    }
    app.updating_controls = false;
}

BenchRequest read_request_from_ui(AppState& app) {
    BenchRequest req = make_default_request(app.cpu);
    const int res_sel = static_cast<int>(SendMessageA(app.cb_res, CB_GETCURSEL, 0, 0));
    req.res_preset = (res_sel >= 0 && res_sel <= 6) ? static_cast<ResPreset>(res_sel) : ResPreset::Res1080p;
    req.cfg.width = read_edit_u32(app.ed_width, kMinRenderWidth);
    req.cfg.height = read_edit_u32(app.ed_height, kMinRenderHeight);
    req.cfg.spp = read_edit_u32(app.ed_spp, 16u);
    req.cfg.max_bounces = 6u;
    const int det_sel = static_cast<int>(SendMessageA(app.cb_detail, CB_GETCURSEL, 0, 0));
    req.cfg.scene_detail = (det_sel >= 0 && det_sel <= 2) ? static_cast<uint32_t>(det_sel + 1) : 1u;
    const int tm_sel = static_cast<int>(SendMessageA(app.cb_tmode, CB_GETCURSEL, 0, 0));
    req.thread_mode = (tm_sel >= 0 && tm_sel <= 3) ? static_cast<ThreadMode>(tm_sel) : ThreadMode::AllCore;
    req.requested_cores = read_edit_u32(app.ed_cores, app.cpu.physical_cores);
    req.requested_threads = read_edit_u32(app.ed_threads, app.cpu.logical_threads);
    const int isa_sel = static_cast<int>(SendMessageA(app.cb_isa, CB_GETCURSEL, 0, 0));
    if (isa_sel <= 0) {
        req.auto_isa = true;
        req.isa = app.cpu.best_isa;
    } else {
        req.auto_isa = false;
        switch (isa_sel) {
            case 1: req.isa = IsaPath::AVX512; break;
            case 2: req.isa = IsaPath::AVX2;   break;
            case 3: req.isa = IsaPath::SSE42;  break;
            default: req.isa = IsaPath::Scalar; break;
        }
    }
    const int bkt_sel = static_cast<int>(SendMessageA(app.cb_bucket, CB_GETCURSEL, 0, 0));
    switch (bkt_sel) {
        case 1: req.bucket_size = 16u; break;
        case 2: req.bucket_size = 32u; break;
        case 3: req.bucket_size = 64u; break;
        default: req.bucket_size = 0u; break;
    }
    const int dur_sel = static_cast<int>(SendMessageA(app.cb_duration, CB_GETCURSEL, 0, 0));
    switch (dur_sel) {
        case 1: req.duration_sec = 60u;  break;
        case 2: req.duration_sec = 600u; break;
        default: req.duration_sec = 0u;  break;
    }
    sanitize_request(req, app.cpu);

    app.updating_controls = true;
    set_edit_u32(app.ed_width, req.cfg.width);
    set_edit_u32(app.ed_height, req.cfg.height);
    set_edit_u32(app.ed_cores, req.requested_cores);
    set_edit_u32(app.ed_threads, req.requested_threads);
    set_edit_u32(app.ed_spp, req.cfg.spp);
    app.updating_controls = false;
    update_fb_mem_label(app);
    return req;
}

void set_controls_enabled(AppState& app, bool enabled) {
    const BOOL en = enabled ? TRUE : FALSE;
    EnableWindow(app.cb_res, en);
    EnableWindow(app.ed_width, en);
    EnableWindow(app.ed_height, en);
    EnableWindow(app.cb_tmode, en);
    EnableWindow(app.ed_cores, en);
    EnableWindow(app.ed_threads, en);
    EnableWindow(app.cb_isa, en);
    EnableWindow(app.cb_bucket, en);
    EnableWindow(app.ed_spp, en);
    EnableWindow(app.cb_detail, en);
    EnableWindow(app.cb_duration, en);
    EnableWindow(app.btn_bmp, (enabled && app.has_result && !app.last_result.cancelled) ? TRUE : FALSE);
    EnableWindow(app.btn_json, (enabled && app.has_result && !app.last_result.cancelled) ? TRUE : FALSE);
    SetWindowTextA(app.btn_start, enabled ? "Start Benchmark" : "Cancel Render");
}

std::string format_result_summary(const BenchResult& r) {
    char buf[2048]{};
    if (r.cancelled) {
        std::snprintf(
            buf, sizeof(buf),
            "Status : CANCELLED\r\n"
            "Config : %ux%u @ %u spp | %uC / %uT | %s\r\n"
            "Done   : %u / %u buckets (%.1f ms)",
            r.width, r.height, r.spp, r.cores_used, r.threads_used,
            r.isa_name.c_str(), r.buckets_done, r.total_buckets, r.render_ms);
        return std::string(buf);
    }
    char sustain_line[256]{};
    if (r.duration_sec > 0u || r.passes_completed > 1u) {
        std::snprintf(
            sustain_line, sizeof(sustain_line),
            "Sustained : %u passes (%.1fs) | 1st %u / Last %u (Droop %.2f%%)\r\n"
            "Stability : %s\r\n",
            r.passes_completed, r.total_elapsed_ms / 1000.0,
            r.first_pass_pts, r.last_pass_pts, r.thermal_droop_pct,
            (r.sha_mismatches == 0u) ? "PASS (0 SHA-DIFF across all passes)" : "FAIL (SHA-DIFF DETECTED!)");
    }
    std::snprintf(
        buf, sizeof(buf),
        "SCORE     : %u pts\r\n"
        "Avg Pass  : %.2f ms (%.2f s) | %.2f MRays/s\r\n"
        "%s"
        "Config    : %ux%u @ %u spp (Detail %u)\r\n"
        "Topology  : %uC / %uT (%s, pinned %u/%u, NUMA %u)\r\n"
        "Engine    : %s | %ux%u spiral\r\n"
        "WorkSet   : Tree %.2f MB | Hot %.2f MB | Shade %.2f MB\r\n"
        "Cache     : %s\r\n"
        "Scene/BVH : %zu tris | %.1f + %.1f ms\r\n"
        "Geom Hash : 0x%016llx\r\n"
        "Frame SHA : %s\r\n"
        "ResultSHA : %s",
        r.score_pts,
        r.render_ms, r.render_ms / 1000.0, r.primary_mrays_s,
        sustain_line,
        r.width, r.height, r.spp, r.scene_detail,
        r.cores_used, r.threads_used, r.thread_mode_name.c_str(), r.pinned_ok, r.threads_used, r.numa_nodes_used,
        r.kernel_tag.c_str(), r.bucket_size, r.bucket_size,
        r.accel_tree_mb, r.accel_hot_mb, r.accel_cold_mb,
        r.cache_advisory.c_str(),
        r.triangles, r.scene_gen_ms, r.bvh_ms,
        static_cast<unsigned long long>(r.geometry_hash),
        r.frame_sha256.c_str(),
        r.result_sha256.c_str());
    return std::string(buf);
}

void start_benchmark(AppState& app) {
    if (app.running.load()) {
        app.cancel_flag.store(true);
        {
            std::lock_guard<std::mutex> lk(app.result_mutex);
            app.status_text = "Cancelling active worker threads...";
        }
        return;
    }
    if (app.worker.joinable()) {
        app.worker.join();
    }
    const BenchRequest req = read_request_from_ui(app);
    const uint64_t fb_bytes = estimate_framebuffer_bytes(req.cfg.width, req.cfg.height);
    const uint64_t fb_mb = fb_bytes / (1024ull * 1024ull);
    MEMORYSTATUSEX mem{};
    mem.dwLength = sizeof(mem);
    if (GlobalMemoryStatusEx(&mem)) {
        const uint64_t avail_mb = static_cast<uint64_t>(mem.ullAvailPhys / (1024ull * 1024ull));
        if (fb_mb + 256ull > avail_mb) {
            char msg[256]{};
            std::snprintf(
                msg, sizeof(msg),
                "%ux%u requires %.1f MB of RAM for the framebuffer, but only %llu MB is currently available.\n\nContinue anyway?",
                req.cfg.width, req.cfg.height,
                static_cast<double>(fb_bytes) / (1024.0 * 1024.0),
                static_cast<unsigned long long>(avail_mb));
            if (MessageBoxA(app.hwnd, msg, "Zeo_Acinuz Path Tracer Memory Warning", MB_YESNO | MB_ICONWARNING) != IDYES) {
                return;
            }
        }
    }

    uint32_t cores_used = 1u;
    std::vector<ThreadSlot> slots = build_thread_slots(app.cpu, req.requested_cores, req.requested_threads, cores_used);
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
        MessageBoxA(app.hwnd, "Failed to allocate framebuffer memory for this resolution.", "Zeo_Acinuz Path Tracer Out of Memory", MB_OK | MB_ICONERROR);
        return;
    }

    app.completed_buckets.store(0u);
    app.current_pass.store(1u);
    app.active_duration_sec.store(req.duration_sec);
    app.live_sha_mismatches.store(0u);
    app.cancel_flag.store(false);
    app.building_scene.store(true);
    app.running.store(true);
    app.run_start = std::chrono::steady_clock::now();
    {
        std::lock_guard<std::mutex> lk(app.result_mutex);
        char st[256]{};
        std::snprintf(st, sizeof(st), "Building procedural scene & 3-axis SAH BVH (Detail %u)...", req.cfg.scene_detail);
        app.status_text = st;
    }
    set_controls_enabled(app, false);
    SetTimer(app.hwnd, kTimerIdPreview, 33u, nullptr);
    InvalidateRect(app.hwnd, nullptr, FALSE);

    app.worker = std::thread([&app, req, used_isa, cores_used, bucket_size, slots = std::move(slots)]() {
        double gen_ms = 0.0;
        double bvh_ms = 0.0;
        const Scene scene = build_benchmark_scene(req.cfg.scene_detail, gen_ms, bvh_ms);
        app.building_scene.store(false);
        app.run_start = std::chrono::steady_clock::now();

        const double target_ms = static_cast<double>(req.duration_sec) * 1000.0;
        uint32_t passes = 0u;
        double sum_render_ms = 0.0;
        uint32_t first_pts = 0u;
        uint32_t last_pts = 0u;
        uint32_t sha_mismatches = 0u;
        std::string pass1_sha;
        BucketRenderStats last_stats{};
        bool cancelled = false;

        while (true) {
            app.current_pass.store(passes + 1u);
            last_stats = render_tiled_mt(
                scene,
                req.cfg,
                used_isa,
                slots,
                app.rgb24,
                &app.completed_buckets,
                &app.bucket_states,
                &app.cancel_flag,
                bucket_size);
            if (app.cancel_flag.load()) {
                cancelled = true;
                break;
            }
            ++passes;
            sum_render_ms += last_stats.render_ms;
            const double pass_mrays = (last_stats.render_ms > 0.0)
                ? (static_cast<double>(last_stats.primary_rays) / (last_stats.render_ms / 1000.0)) / 1.0e6
                : 0.0;
            const uint32_t pass_pts = compute_score_pts(pass_mrays, req.cfg.scene_detail);
            if (passes == 1u) {
                first_pts = pass_pts;
                if (req.duration_sec > 0u) {
                    pass1_sha = sha256_hex(app.rgb24);
                }
            } else if (req.duration_sec > 0u) {
                const std::string cur_sha = sha256_hex(app.rgb24);
                if (cur_sha != pass1_sha) {
                    ++sha_mismatches;
                    app.live_sha_mismatches.store(sha_mismatches);
                }
            }
            last_pts = pass_pts;

            if (req.duration_sec == 0u) {
                break;
            }
            const double wall_ms = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - app.run_start).count();
            if (wall_ms >= target_ms) {
                break;
            }
        }

        const double total_wall_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - app.run_start).count();
        BucketRenderStats agg_stats = last_stats;
        if (passes > 0u) {
            agg_stats.render_ms = sum_render_ms / static_cast<double>(passes);
        }

        BenchResult res = finalize_bench_result(
            app.cpu,
            req,
            used_isa,
            cores_used,
            bucket_size,
            scene,
            gen_ms,
            bvh_ms,
            agg_stats,
            app.rgb24,
            cancelled,
            std::max(1u, passes),
            total_wall_ms,
            first_pts,
            last_pts,
            sha_mismatches);
        {
            std::lock_guard<std::mutex> lk(app.result_mutex);
            app.last_result = std::move(res);
            app.has_result = true;
            if (cancelled) {
                app.status_text = "Render cancelled.";
            } else if (app.last_result.passes_completed > 1u) {
                char st[256]{};
                std::snprintf(
                    st, sizeof(st),
                    "Done (%up): %u pts (Droop %.1f%%) | %.2f MRays/s | %s",
                    app.last_result.passes_completed,
                    app.last_result.score_pts,
                    app.last_result.thermal_droop_pct,
                    app.last_result.primary_mrays_s,
                    (app.last_result.sha_mismatches == 0u) ? "SHA OK" : "SHA-DIFF!");
                app.status_text = st;
            } else {
                char st[256]{};
                std::snprintf(
                    st, sizeof(st),
                    "Done: %u pts | %.2f s | %.2f MRays/s | %ux%u | %uC/%uT | %s",
                    app.last_result.score_pts,
                    app.last_result.render_ms / 1000.0,
                    app.last_result.primary_mrays_s,
                    app.last_result.width,
                    app.last_result.height,
                    app.last_result.cores_used,
                    app.last_result.threads_used,
                    app.last_result.isa_name.c_str());
                app.status_text = st;
            }
        }
        app.running.store(false);
        PostMessageA(app.hwnd, WM_BENCH_DONE, 0, 0);
    });
}

void save_bmp_dialog(AppState& app) {
    if (app.running.load() || !app.has_result || app.last_result.cancelled) {
        return;
    }
    char filename[MAX_PATH]{};
    std::snprintf(
        filename, sizeof(filename),
        "ZeoAcinuzPathTracer_V121_%ux%u_%uC%uT_%s.bmp",
        app.last_result.width,
        app.last_result.height,
        app.last_result.cores_used,
        app.last_result.threads_used,
        app.last_result.isa_name.c_str());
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
    if (app.running.load() || !app.has_result || app.last_result.cancelled) {
        return;
    }
    char filename[MAX_PATH]{};
    std::snprintf(
        filename, sizeof(filename),
        "ZeoAcinuzPathTracer_V121_%ux%u_%uC%uT_%upts.json",
        app.last_result.width,
        app.last_result.height,
        app.last_result.cores_used,
        app.last_result.threads_used,
        app.last_result.score_pts);
    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = app.hwnd;
    ofn.lpstrFilter = "JSON Result (*.json)\0*.json\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = filename;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = "json";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (GetSaveFileNameA(&ofn)) {
        bool ok = false;
        {
            std::lock_guard<std::mutex> lk(app.result_mutex);
            ok = write_result_json(filename, app.cpu, app.last_result);
            if (ok) {
                app.status_text = std::string("Exported JSON: ") + filename;
            }
        }
        if (!ok) {
            MessageBoxA(app.hwnd, "Failed to write JSON result file.", "Export Error", MB_OK | MB_ICONERROR);
        }
        InvalidateRect(app.hwnd, nullptr, FALSE);
    }
}

void paint_viewport(AppState& app, HDC hdc, const RECT& client) {
    RECT sidebar_rc{0, 0, kSidebarWidth, client.bottom};
    FillRect(hdc, &sidebar_rc, app.br_sidebar);

    const int rp_x = kSidebarWidth;
    const int rp_w = std::max(1, static_cast<int>(client.right) - kSidebarWidth);
    const int rp_h = std::max(1, static_cast<int>(client.bottom));
    HDC mem_dc = CreateCompatibleDC(hdc);
    HBITMAP mem_bmp = CreateCompatibleBitmap(hdc, rp_w, rp_h);
    HGDIOBJ old_bmp = SelectObject(mem_dc, mem_bmp);

    HBRUSH br_bg = CreateSolidBrush(RGB(14, 16, 21));
    RECT rp_rc{0, 0, rp_w, rp_h};
    FillRect(mem_dc, &rp_rc, br_bg);
    DeleteObject(br_bg);

    const int pad = 12;
    const int vp_w = std::max(1, rp_w - pad * 2);
    const int vp_h = std::max(1, rp_h - kFooterHeight - pad * 2);
    std::vector<uint32_t> active_tiles;
    uint32_t fb_w = 0;
    uint32_t fb_h = 0;
    uint32_t bkt_sz = 32;
    uint32_t tiles_x = 0;
    uint32_t total_buckets = 0;
    bool drew_image = false;
    int draw_x = pad;
    int draw_y = pad;
    int draw_w = vp_w;
    int draw_h = vp_h;

    {
        std::lock_guard<std::mutex> lk(app.fb_mutex);
        if (app.fb_ready && app.fb_w > 0u && app.fb_h > 0u &&
            app.rgb24.size() == static_cast<size_t>(app.fb_w) * static_cast<size_t>(app.fb_h) * 3u) {
            fb_w = app.fb_w;
            fb_h = app.fb_h;
            bkt_sz = app.fb_bucket_size;
            tiles_x = app.fb_tiles_x;
            total_buckets = app.fb_total_buckets;
            const double aspect = static_cast<double>(fb_w) / static_cast<double>(fb_h);
            const double vp_aspect = static_cast<double>(vp_w) / static_cast<double>(vp_h);
            if (vp_aspect > aspect) {
                draw_h = vp_h;
                draw_w = std::max(1, static_cast<int>(draw_h * aspect));
            } else {
                draw_w = vp_w;
                draw_h = std::max(1, static_cast<int>(draw_w / aspect));
            }
            draw_x = pad + (vp_w - draw_w) / 2;
            draw_y = pad + (vp_h - draw_h) / 2;
            app.preview_bgra.resize(static_cast<size_t>(draw_w) * static_cast<size_t>(draw_h) * 4u);
            for (int py = 0; py < draw_h; ++py) {
                const uint32_t sy = static_cast<uint32_t>(
                    (static_cast<uint64_t>(py) * static_cast<uint64_t>(fb_h)) / static_cast<uint64_t>(draw_h));
                const uint8_t* src_row = app.rgb24.data() + static_cast<size_t>(sy) * static_cast<size_t>(fb_w) * 3u;
                uint8_t* dst_row = app.preview_bgra.data() + static_cast<size_t>(py) * static_cast<size_t>(draw_w) * 4u;
                for (int px = 0; px < draw_w; ++px) {
                    const uint32_t sx = static_cast<uint32_t>(
                        (static_cast<uint64_t>(px) * static_cast<uint64_t>(fb_w)) / static_cast<uint64_t>(draw_w));
                    const size_t si = static_cast<size_t>(sx) * 3u;
                    const size_t di = static_cast<size_t>(px) * 4u;
                    dst_row[di + 0u] = src_row[si + 2u];
                    dst_row[di + 1u] = src_row[si + 1u];
                    dst_row[di + 2u] = src_row[si + 0u];
                    dst_row[di + 3u] = 255u;
                }
            }
            if (app.running.load() && !app.building_scene.load()) {
                for (uint32_t i = 0; i < app.bucket_states.size(); ++i) {
                    if (app.bucket_states[i] == 1u) {
                        active_tiles.push_back(i);
                    }
                }
            }
            drew_image = true;
        }
    }

    if (drew_image) {
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = draw_w;
        bmi.bmiHeader.biHeight = -draw_h;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        StretchDIBits(
            mem_dc,
            draw_x, draw_y, draw_w, draw_h,
            0, 0, draw_w, draw_h,
            app.preview_bgra.data(),
            &bmi,
            DIB_RGB_COLORS,
            SRCCOPY);

        if (!active_tiles.empty() && tiles_x > 0u) {
            HBRUSH br_amber = CreateSolidBrush(RGB(255, 170, 36));
            for (uint32_t tile_idx : active_tiles) {
                const uint32_t tx = tile_idx % tiles_x;
                const uint32_t ty = tile_idx / tiles_x;
                const uint32_t bx0 = tx * bkt_sz;
                const uint32_t by0 = ty * bkt_sz;
                const uint32_t bx1 = std::min(fb_w, bx0 + bkt_sz);
                const uint32_t by1 = std::min(fb_h, by0 + bkt_sz);
                RECT tr{};
                tr.left = draw_x + static_cast<int>((static_cast<uint64_t>(bx0) * draw_w) / fb_w);
                tr.top = draw_y + static_cast<int>((static_cast<uint64_t>(by0) * draw_h) / fb_h);
                tr.right = std::max<LONG>(tr.left + 2L, static_cast<LONG>(draw_x + static_cast<int>((static_cast<uint64_t>(bx1) * draw_w) / fb_w)));
                tr.bottom = std::max<LONG>(tr.top + 2L, static_cast<LONG>(draw_y + static_cast<int>((static_cast<uint64_t>(by1) * draw_h) / fb_h)));
                FrameRect(mem_dc, &tr, br_amber);
            }
            DeleteObject(br_amber);
        }

        HBRUSH br_border = CreateSolidBrush(RGB(56, 62, 76));
        RECT frame_rc{draw_x - 1, draw_y - 1, draw_x + draw_w + 1, draw_y + draw_h + 1};
        FrameRect(mem_dc, &frame_rc, br_border);
        DeleteObject(br_border);
    } else {
        RECT empty_rc{pad, pad, rp_w - pad, rp_h - kFooterHeight - pad};
        HBRUSH br_border = CreateSolidBrush(RGB(44, 50, 62));
        FrameRect(mem_dc, &empty_rc, br_border);
        DeleteObject(br_border);
        SetBkMode(mem_dc, TRANSPARENT);
        SetTextColor(mem_dc, RGB(140, 150, 170));
        HGDIOBJ old_f = SelectObject(mem_dc, app.font_bold);
        DrawTextA(
            mem_dc,
            "Zeo_Acinuz Path Tracer Benchmark V1.21 - Deterministic CPU Path Tracer\n\n"
            "16-bit CWBVH8 | Spiral Tiles | Sustained Thermal Loop | 1 to 2,048 Threads\n"
            "Click 'Start Benchmark' to render live spiral buckets.",
            -1, &empty_rc, DT_CENTER | DT_VCENTER | DT_NOPREFIX);
        SelectObject(mem_dc, old_f);
    }

    const int footer_y = rp_h - kFooterHeight;
    HBRUSH br_footer = CreateSolidBrush(RGB(22, 25, 32));
    RECT footer_rc{0, footer_y, rp_w, rp_h};
    FillRect(mem_dc, &footer_rc, br_footer);
    DeleteObject(br_footer);

    double progress = 0.0;
    std::string status_copy;
    if (app.running.load()) {
        if (app.building_scene.load()) {
            std::lock_guard<std::mutex> lk(app.result_mutex);
            status_copy = app.status_text;
        } else {
            const uint32_t done = app.completed_buckets.load(std::memory_order_relaxed);
            const uint32_t dur_s = app.active_duration_sec.load(std::memory_order_relaxed);
            const uint32_t pass_n = app.current_pass.load(std::memory_order_relaxed);
            const double elapsed_s = std::chrono::duration<double>(
                std::chrono::steady_clock::now() - app.run_start).count();
            const double tile_pct = (total_buckets > 0u)
                ? std::clamp(static_cast<double>(done) / static_cast<double>(total_buckets), 0.0, 1.0)
                : 0.0;
            if (dur_s > 0u) {
                progress = std::clamp(elapsed_s / static_cast<double>(dur_s), 0.0, 1.0);
                const uint32_t mism = app.live_sha_mismatches.load(std::memory_order_relaxed);
                char st[256]{};
                std::snprintf(
                    st, sizeof(st),
                    "Sustained Pass %u | %.1fs / %us (%.0f%% tile) | %s",
                    pass_n, elapsed_s, dur_s, tile_pct * 100.0,
                    (mism == 0u) ? "SHA OK" : "SHA-DIFF!");
                status_copy = st;
            } else {
                progress = tile_pct;
                char st[256]{};
                std::snprintf(
                    st, sizeof(st),
                    "Rendering %ux%u | %.1f%% (%u / %u spiral buckets, %ux%u) | %.2f s",
                    fb_w, fb_h, progress * 100.0, done, total_buckets, bkt_sz, bkt_sz, elapsed_s);
                status_copy = st;
            }
        }
    } else {
        progress = (app.has_result && !app.last_result.cancelled) ? 1.0 : 0.0;
        std::lock_guard<std::mutex> lk(app.result_mutex);
        status_copy = app.status_text;
    }

    RECT prog_bg{0, footer_y, rp_w, footer_y + 4};
    HBRUSH br_pbg = CreateSolidBrush(RGB(40, 45, 56));
    FillRect(mem_dc, &prog_bg, br_pbg);
    DeleteObject(br_pbg);
    if (progress > 0.0) {
        RECT prog_fg{0, footer_y, static_cast<int>(rp_w * progress), footer_y + 4};
        HBRUSH br_pfg = CreateSolidBrush(app.running.load() ? RGB(255, 168, 38) : RGB(66, 200, 128));
        FillRect(mem_dc, &prog_fg, br_pfg);
        DeleteObject(br_pfg);
    }

    RECT text_rc{12, footer_y + 8, rp_w - 12, rp_h - 4};
    SetBkMode(mem_dc, TRANSPARENT);
    SetTextColor(mem_dc, RGB(224, 230, 240));
    HGDIOBJ old_f = SelectObject(mem_dc, app.font_ui);
    DrawTextA(mem_dc, status_copy.c_str(), -1, &text_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(mem_dc, old_f);

    BitBlt(hdc, rp_x, 0, rp_w, rp_h, mem_dc, 0, 0, SRCCOPY);
    SelectObject(mem_dc, old_bmp);
    DeleteObject(mem_bmp);
    DeleteDC(mem_dc);
}

void create_sidebar_controls(AppState& app, HWND hwnd) {
    auto add_label = [&](const char* text, int x, int y, int w, int h, HFONT font, int id = 0) -> HWND {
        HWND hw = CreateWindowExA(
            0, "STATIC", text,
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
            x, y, w, h, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
        SendMessageA(hw, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        return hw;
    };

    const int x = 14;
    const int full_w = kSidebarWidth - 28;
    int y = 10;

    add_label("ZEO_ACINUZ PATH TRACER V1.21", x, y, full_w, 19, app.font_bold);
    y += 20;

    char hw_line1[160]{};
    std::snprintf(hw_line1, sizeof(hw_line1), "%s", app.cpu.brand.c_str());
    add_label(hw_line1, x, y, full_w, 17, app.font_ui);
    y += 17;

    char hw_line2[192]{};
    std::snprintf(
        hw_line2, sizeof(hw_line2),
        "%s | Best: %s",
        app.cpu.topology_summary.c_str(),
        isa_path_name(app.cpu.best_isa));
    add_label(hw_line2, x, y, full_w, 17, app.font_ui);
    y += 23;

    add_label("Resolution Preset (1080p min - 32K max):", x, y, full_w, 16, app.font_bold);
    y += 17;
    app.cb_res = CreateWindowExA(
        0, "COMBOBOX", "",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        x, y, full_w, 220, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CB_RES)), nullptr, nullptr);
    SendMessageA(app.cb_res, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    SendMessageA(app.cb_res, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("1080p (1920 x 1080)"));
    SendMessageA(app.cb_res, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("2K (2560 x 1440)"));
    SendMessageA(app.cb_res, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("4K (3840 x 2160)"));
    SendMessageA(app.cb_res, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("8K (7680 x 4320)"));
    SendMessageA(app.cb_res, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("16K (15360 x 8640)"));
    SendMessageA(app.cb_res, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("32K (30720 x 17280)"));
    SendMessageA(app.cb_res, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Custom (User W x H)"));
    SendMessageA(app.cb_res, CB_SETCURSEL, 0, 0);
    y += 27;

    add_label("Width:", x, y + 3, 44, 18, app.font_ui);
    app.ed_width = CreateWindowExA(
        WS_EX_CLIENTEDGE, "EDIT", "1920",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER,
        x + 48, y, 96, 22, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_ED_WIDTH)), nullptr, nullptr);
    SendMessageA(app.ed_width, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    add_label("Height:", x + 158, y + 3, 46, 18, app.font_ui);
    app.ed_height = CreateWindowExA(
        WS_EX_CLIENTEDGE, "EDIT", "1080",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER,
        x + 208, y, 108, 22, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_ED_HEIGHT)), nullptr, nullptr);
    SendMessageA(app.ed_height, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    y += 24;
    app.st_fbmem = add_label("Framebuffer: 5.9 MB (1920x1080)", x, y, full_w, 16, app.font_ui, IDC_ST_FBMEM);
    y += 22;

    add_label("CPU Topology Mode (Cores & Threads):", x, y, full_w, 16, app.font_bold);
    y += 17;
    app.cb_tmode = CreateWindowExA(
        0, "COMBOBOX", "",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        x, y, full_w, 160, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CB_TMODE)), nullptr, nullptr);
    SendMessageA(app.cb_tmode, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    char sc_label[64]{};
    std::snprintf(sc_label, sizeof(sc_label), "Single-Core (1C / %uT SMT)", std::max(1u, app.cpu.single_core_threads));
    char ac_label[64]{};
    std::snprintf(ac_label, sizeof(ac_label), "All-Core (%uC / %uT)", app.cpu.physical_cores, app.cpu.logical_threads);
    SendMessageA(app.cb_tmode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(ac_label));
    SendMessageA(app.cb_tmode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(sc_label));
    SendMessageA(app.cb_tmode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Single-Thread (1C / 1T)"));
    SendMessageA(app.cb_tmode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Custom (Cores & Threads)"));
    SendMessageA(app.cb_tmode, CB_SETCURSEL, 0, 0);
    y += 27;

    add_label("Cores:", x, y + 3, 44, 18, app.font_ui);
    app.ed_cores = CreateWindowExA(
        WS_EX_CLIENTEDGE, "EDIT", "",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER,
        x + 48, y, 96, 22, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_ED_CORES)), nullptr, nullptr);
    SendMessageA(app.ed_cores, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    add_label("Threads:", x + 154, y + 3, 52, 18, app.font_ui);
    app.ed_threads = CreateWindowExA(
        WS_EX_CLIENTEDGE, "EDIT", "",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER,
        x + 208, y, 108, 22, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_ED_THREADS)), nullptr, nullptr);
    SendMessageA(app.ed_threads, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    y += 28;

    add_label("SIMD ISA Path:", x, y, 150, 16, app.font_bold);
    add_label("Bucket Size:", x + 162, y, 154, 16, app.font_bold);
    y += 17;
    app.cb_isa = CreateWindowExA(
        0, "COMBOBOX", "",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        x, y, 150, 160, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CB_ISA)), nullptr, nullptr);
    SendMessageA(app.cb_isa, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    SendMessageA(app.cb_isa, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Auto (Fastest)"));
    SendMessageA(app.cb_isa, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(app.cpu.has_avx512 ? "AVX-512" : "AVX-512 (N/A)"));
    SendMessageA(app.cb_isa, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(app.cpu.has_avx2 ? "AVX2" : "AVX2 (N/A)"));
    SendMessageA(app.cb_isa, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(app.cpu.has_sse42 ? "SSE4.2" : "SSE4.2 (N/A)"));
    SendMessageA(app.cb_isa, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Scalar"));
    SendMessageA(app.cb_isa, CB_SETCURSEL, 0, 0);

    app.cb_bucket = CreateWindowExA(
        0, "COMBOBOX", "",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        x + 162, y, 154, 140, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CB_BUCKET)), nullptr, nullptr);
    SendMessageA(app.cb_bucket, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    SendMessageA(app.cb_bucket, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Auto (32 / 16)"));
    SendMessageA(app.cb_bucket, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("16 x 16"));
    SendMessageA(app.cb_bucket, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("32 x 32"));
    SendMessageA(app.cb_bucket, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("64 x 64"));
    SendMessageA(app.cb_bucket, CB_SETCURSEL, 0, 0);
    y += 28;

    add_label("Samples (SPP):", x, y, 150, 16, app.font_bold);
    add_label("Scene Detail:", x + 162, y, 154, 16, app.font_bold);
    y += 17;
    app.ed_spp = CreateWindowExA(
        WS_EX_CLIENTEDGE, "EDIT", "16",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER,
        x, y, 150, 22, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_ED_SPP)), nullptr, nullptr);
    SendMessageA(app.ed_spp, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    app.cb_detail = CreateWindowExA(
        0, "COMBOBOX", "",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        x + 162, y, 154, 120, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CB_DETAIL)), nullptr, nullptr);
    SendMessageA(app.cb_detail, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    SendMessageA(app.cb_detail, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Detail 1 (Std)"));
    SendMessageA(app.cb_detail, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Detail 2 (High)"));
    SendMessageA(app.cb_detail, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Detail 3 (Ultra)"));
    SendMessageA(app.cb_detail, CB_SETCURSEL, 0, 0);
    y += 28;

    add_label("Run Mode / Thermal Duration:", x, y, full_w, 16, app.font_bold);
    y += 17;
    app.cb_duration = CreateWindowExA(
        0, "COMBOBOX", "",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        x, y, full_w, 120, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CB_DURATION)), nullptr, nullptr);
    SendMessageA(app.cb_duration, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    SendMessageA(app.cb_duration, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Single Pass (Fast Benchmark)"));
    SendMessageA(app.cb_duration, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Sustained 60s (Thermal + SHA Stability)"));
    SendMessageA(app.cb_duration, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Sustained 10m (Thermal Stability Soak)"));
    SendMessageA(app.cb_duration, CB_SETCURSEL, 0, 0);
    y += 30;

    app.btn_start = CreateWindowExA(
        0, "BUTTON", "Start Benchmark",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        x, y, full_w, 32, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_START)), nullptr, nullptr);
    SendMessageA(app.btn_start, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_bold), TRUE);
    y += 37;

    app.btn_bmp = CreateWindowExA(
        0, "BUTTON", "Save BMP...",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        x, y, 152, 26, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_BMP)), nullptr, nullptr);
    SendMessageA(app.btn_bmp, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    EnableWindow(app.btn_bmp, FALSE);

    app.btn_json = CreateWindowExA(
        0, "BUTTON", "Export JSON...",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        x + 162, y, 154, 26, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_JSON)), nullptr, nullptr);
    SendMessageA(app.btn_json, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    EnableWindow(app.btn_json, FALSE);
    y += 32;

    add_label("Benchmark Result & Verification:", x, y, full_w, 16, app.font_bold);
    y += 17;
    app.ed_result = CreateWindowExA(
        WS_EX_CLIENTEDGE, "EDIT",
        "Zeo_Acinuz Path Tracer V1.21 ready.\r\n\r\n"
        "- 16-bit CWBVH8 + Deferred-Div SIMD kernels\r\n"
        "- Lean 512-bit ZMM + 32-YMM EVEX AVX-512\r\n"
        "- Cross-CPU IEEE-754 SHA-256 verification\r\n"
        "- Single Pass, 60s, or 10m Thermal Loop",
        WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL,
        x, y, full_w, 210, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_ED_RESULT)), nullptr, nullptr);
    SendMessageA(app.ed_result, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_mono), TRUE);

    apply_thread_mode_to_edits(app, ThreadMode::AllCore);
    apply_res_preset_to_edits(app, ResPreset::Res1080p);
}

void layout_sidebar_result_box(AppState& app, int client_h) {
    if (app.ed_result == nullptr) {
        return;
    }
    RECT rc{};
    GetWindowRect(app.ed_result, &rc);
    POINT pt{rc.left, rc.top};
    ScreenToClient(app.hwnd, &pt);
    const int new_h = std::max<int>(110, client_h - static_cast<int>(pt.y) - 10);
    MoveWindow(app.ed_result, pt.x, pt.y, kSidebarWidth - 28, new_h, TRUE);
}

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
        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            mmi->ptMinTrackSize.x = 1040;
            mmi->ptMinTrackSize.y = 700;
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
                SetTextColor(hdc, RGB(224, 230, 240));
                SetBkColor(hdc, RGB(28, 31, 39));
                return reinterpret_cast<LRESULT>(app->br_sidebar);
            }
            break;
        }
        case WM_COMMAND: {
            if (app == nullptr) {
                break;
            }
            const int id = LOWORD(wParam);
            const int code = HIWORD(wParam);
            if (id == IDC_CB_RES && code == CBN_SELCHANGE) {
                const int sel = static_cast<int>(SendMessageA(app->cb_res, CB_GETCURSEL, 0, 0));
                if (sel >= 0 && sel <= 6) {
                    apply_res_preset_to_edits(*app, static_cast<ResPreset>(sel));
                }
                return 0;
            }
            if ((id == IDC_ED_WIDTH || id == IDC_ED_HEIGHT) && code == EN_CHANGE && !app->updating_controls) {
                SendMessageA(app->cb_res, CB_SETCURSEL, static_cast<WPARAM>(ResPreset::Custom), 0);
                update_fb_mem_label(*app);
                return 0;
            }
            if (id == IDC_CB_TMODE && code == CBN_SELCHANGE) {
                const int sel = static_cast<int>(SendMessageA(app->cb_tmode, CB_GETCURSEL, 0, 0));
                if (sel >= 0 && sel <= 3) {
                    apply_thread_mode_to_edits(*app, static_cast<ThreadMode>(sel));
                }
                return 0;
            }
            if ((id == IDC_ED_CORES || id == IDC_ED_THREADS) && code == EN_CHANGE && !app->updating_controls) {
                SendMessageA(app->cb_tmode, CB_SETCURSEL, static_cast<WPARAM>(ThreadMode::Custom), 0);
                return 0;
            }
            if (id == IDC_BTN_START && code == BN_CLICKED) {
                start_benchmark(*app);
                return 0;
            }
            if (id == IDC_BTN_BMP && code == BN_CLICKED) {
                save_bmp_dialog(*app);
                return 0;
            }
            if (id == IDC_BTN_JSON && code == BN_CLICKED) {
                export_json_dialog(*app);
                return 0;
            }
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
                KillTimer(hwnd, kTimerIdPreview);
                if (app->worker.joinable()) {
                    app->worker.join();
                }
                std::string summary;
                {
                    std::lock_guard<std::mutex> lk(app->result_mutex);
                    summary = format_result_summary(app->last_result);
                }
                SetWindowTextA(app->ed_result, summary.c_str());
                set_controls_enabled(*app, true);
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
                if (app->worker.joinable()) {
                    app->worker.join();
                }
            }
            DestroyWindow(hwnd);
            return 0;
        }
        case WM_DESTROY: {
            PostQuitMessage(0);
            return 0;
        }
        default:
            break;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

} // namespace

int run_gui(const CpuInfo& cpu) {
    AppState app{};
    app.cpu = cpu;
    app.font_ui = CreateFontA(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, "Segoe UI");
    app.font_bold = CreateFontA(-14, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, "Segoe UI");
    app.font_mono = CreateFontA(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, "Consolas");
    app.br_sidebar = CreateSolidBrush(RGB(28, 31, 39));
    app.br_edit = CreateSolidBrush(RGB(20, 23, 30));

    HINSTANCE h_inst = GetModuleHandleA(nullptr);
    const char* kClassName = "ZeoAcinuzPathTracerV121Window";
    WNDCLASSEXA wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = main_wnd_proc;
    wc.hInstance = h_inst;
    wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
    wc.hbrBackground = app.br_sidebar;
    wc.lpszClassName = kClassName;
    RegisterClassExA(&wc);

    const int init_w = 1280;
    const int init_h = 780;
    const int sx = std::max(0, (GetSystemMetrics(SM_CXSCREEN) - init_w) / 2);
    const int sy = std::max(0, (GetSystemMetrics(SM_CYSCREEN) - init_h) / 2);
    char title[160]{};
    std::snprintf(title, sizeof(title), "Zeo_Acinuz Path Tracer Benchmark %s - %s", kBenchVersion, cpu.brand.c_str());

    HWND hwnd = CreateWindowExA(
        0, kClassName, title,
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        sx, sy, init_w, init_h,
        nullptr, nullptr, h_inst, &app);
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
    if (app.font_mono) DeleteObject(app.font_mono);
    if (app.br_sidebar) DeleteObject(app.br_sidebar);
    if (app.br_edit) DeleteObject(app.br_edit);
    return 0;
}

} // namespace zapt
