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
constexpr int kSidebarWidth = 316;
constexpr int kTopBannerHeight = 68;
constexpr int kFooterHeight = 34;

enum ControlId : int {
    IDC_CB_PRESET = 1000,
    IDC_CB_TMODE  = 1001,
    IDC_CB_RES    = 1002,
    IDC_ED_WIDTH  = 1003,
    IDC_ED_HEIGHT = 1004,
    IDC_ST_FBMEM  = 1005,
    IDC_ED_CORES  = 1006,
    IDC_ED_THREADS= 1007,
    IDC_CB_ISA    = 1008,
    IDC_CB_BUCKET = 1009,
    IDC_ED_SPP    = 1010,
    IDC_CB_DETAIL = 1011,
    IDC_CB_BOUNCE = 1012,
    IDC_CB_DUR    = 1013,
    IDC_BTN_START = 1014,
    IDC_BTN_BMP   = 1015,
    IDC_BTN_JSON  = 1016,
    IDC_ED_RESULT = 1017
};

struct AppState {
    CpuInfo cpu{};
    HWND hwnd = nullptr;
    HFONT font_ui = nullptr;
    HFONT font_bold = nullptr;
    HFONT font_score = nullptr;
    HFONT font_mono = nullptr;
    HBRUSH br_sidebar = nullptr;
    HBRUSH br_edit = nullptr;

    HWND cb_preset = nullptr;
    HWND cb_tmode = nullptr;
    HWND cb_res = nullptr;
    HWND ed_width = nullptr;
    HWND ed_height = nullptr;
    HWND st_fbmem = nullptr;
    HWND ed_cores = nullptr;
    HWND ed_threads = nullptr;
    HWND cb_isa = nullptr;
    HWND cb_bucket = nullptr;
    HWND ed_spp = nullptr;
    HWND cb_detail = nullptr;
    HWND cb_bounce = nullptr;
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
    std::atomic<bool> phase_pre_or_post{false};
    std::chrono::steady_clock::time_point run_start{};

    std::mutex result_mutex;
    BenchResult last_result{};
    bool has_result = false;
    std::string status_text = "Official Xtreme 4K locked (4K 256spp D4 8b). Select Topology and click Start.";
    std::thread worker;
    std::vector<uint8_t> preview_bgra;
};

uint32_t read_edit_u32(HWND h_edit, uint32_t fallback) {
    char buf[64]{};
    GetWindowTextA(h_edit, buf, static_cast<int>(sizeof(buf)));
    char* end_ptr = nullptr;
    const unsigned long val = std::strtoul(buf, &end_ptr, 10);
    if (end_ptr == buf) return fallback;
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
    if (mb >= 1024.0) std::snprintf(buf, sizeof(buf), "FB: %.2f GB (%ux%u)", mb / 1024.0, w, h);
    else              std::snprintf(buf, sizeof(buf), "FB: %.1f MB (%ux%u)", mb, w, h);
    SetWindowTextA(app.st_fbmem, buf);
}

OfficialPreset get_selected_preset(AppState& app) {
    const int sel = static_cast<int>(SendMessageA(app.cb_preset, CB_GETCURSEL, 0, 0));
    return (sel >= 0 && sel <= 3) ? static_cast<OfficialPreset>(sel) : OfficialPreset::Xtreme4K;
}

void sync_control_locks(AppState& app) {
    const bool idle = !app.running.load();
    const bool is_custom = (get_selected_preset(app) == OfficialPreset::Custom);
    const BOOL en_top = idle ? TRUE : FALSE;
    const BOOL en_cfg = (idle && is_custom) ? TRUE : FALSE;

    EnableWindow(app.cb_preset, en_top);
    EnableWindow(app.cb_tmode, en_top);

    EnableWindow(app.cb_res, en_cfg);
    EnableWindow(app.ed_width, en_cfg);
    EnableWindow(app.ed_height, en_cfg);
    EnableWindow(app.ed_cores, en_cfg);
    EnableWindow(app.ed_threads, en_cfg);
    EnableWindow(app.cb_isa, en_cfg);
    EnableWindow(app.cb_bucket, en_cfg);
    EnableWindow(app.ed_spp, en_cfg);
    EnableWindow(app.cb_detail, en_cfg);
    EnableWindow(app.cb_bounce, en_cfg);
    EnableWindow(app.cb_duration, en_cfg);

    EnableWindow(app.btn_bmp,  (idle && app.has_result && !app.last_result.cancelled) ? TRUE : FALSE);
    EnableWindow(app.btn_json, (idle && app.has_result && !app.last_result.cancelled) ? TRUE : FALSE);
    SetWindowTextA(app.btn_start, idle ? "Start Benchmark" : "Cancel Render");
}

void apply_thread_mode_to_edits(AppState& app, ThreadMode mode) {
    if (mode == ThreadMode::Custom) return;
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

void apply_preset_to_ui(AppState& app, OfficialPreset p) {
    app.updating_controls = true;
    if (p != OfficialPreset::Custom) {
        BenchRequest req = make_default_request(app.cpu);
        req.official_preset = p;
        const int tm_sel = static_cast<int>(SendMessageA(app.cb_tmode, CB_GETCURSEL, 0, 0));
        req.thread_mode = (tm_sel >= 0 && tm_sel <= 2) ? static_cast<ThreadMode>(tm_sel) : ThreadMode::AllCore;
        apply_official_preset(req, app.cpu);

        SendMessageA(app.cb_tmode, CB_SETCURSEL, static_cast<WPARAM>(req.thread_mode), 0);
        SendMessageA(app.cb_res, CB_SETCURSEL, static_cast<WPARAM>(req.res_preset), 0);
        set_edit_u32(app.ed_width, req.cfg.width);
        set_edit_u32(app.ed_height, req.cfg.height);
        set_edit_u32(app.ed_spp, req.cfg.spp);
        SendMessageA(app.cb_detail, CB_SETCURSEL, static_cast<WPARAM>(req.cfg.scene_detail - 1u), 0);
        SendMessageA(app.cb_bounce, CB_SETCURSEL, (req.cfg.max_bounces == 8u) ? 1 : 0, 0);
        SendMessageA(app.cb_isa, CB_SETCURSEL, 0, 0);
        SendMessageA(app.cb_bucket, CB_SETCURSEL, 0, 0);
        SendMessageA(app.cb_duration, CB_SETCURSEL, 0, 0);
        apply_thread_mode_to_edits(app, req.thread_mode);
        update_fb_mem_label(app);
    }
    app.updating_controls = false;
    sync_control_locks(app);
}

void apply_res_preset_to_edits(AppState& app, ResPreset preset) {
    if (preset == ResPreset::Custom) {
        update_fb_mem_label(app);
        return;
    }
    uint32_t w = kMinRenderWidth, h = kMinRenderHeight;
    res_preset_dimensions(preset, w, h);
    app.updating_controls = true;
    set_edit_u32(app.ed_width, w);
    set_edit_u32(app.ed_height, h);
    app.updating_controls = false;
    update_fb_mem_label(app);
}

BenchRequest read_request_from_ui(AppState& app) {
    BenchRequest req = make_default_request(app.cpu);
    req.official_preset = get_selected_preset(app);
    const int tm_sel = static_cast<int>(SendMessageA(app.cb_tmode, CB_GETCURSEL, 0, 0));
    req.thread_mode = (tm_sel >= 0 && tm_sel <= 3) ? static_cast<ThreadMode>(tm_sel) : ThreadMode::AllCore;

    if (req.official_preset == OfficialPreset::Custom) {
        const int res_sel = static_cast<int>(SendMessageA(app.cb_res, CB_GETCURSEL, 0, 0));
        req.res_preset = (res_sel >= 0 && res_sel <= 6) ? static_cast<ResPreset>(res_sel) : ResPreset::Res1080p;
        req.cfg.width = read_edit_u32(app.ed_width, kMinRenderWidth);
        req.cfg.height = read_edit_u32(app.ed_height, kMinRenderHeight);
        req.cfg.spp = read_edit_u32(app.ed_spp, 16u);
        const int det_sel = static_cast<int>(SendMessageA(app.cb_detail, CB_GETCURSEL, 0, 0));
        req.cfg.scene_detail = (det_sel >= 0 && det_sel <= 3) ? static_cast<uint32_t>(det_sel + 1) : 4u;
        const int bnc_sel = static_cast<int>(SendMessageA(app.cb_bounce, CB_GETCURSEL, 0, 0));
        req.cfg.max_bounces = (bnc_sel == 0) ? 6u : ((bnc_sel == 2) ? 10u : 8u);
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
        req.bucket_size = (bkt_sel == 1) ? 16u : ((bkt_sel == 2) ? 32u : ((bkt_sel == 3) ? 64u : 0u));
        const int dur_sel = static_cast<int>(SendMessageA(app.cb_duration, CB_GETCURSEL, 0, 0));
        req.duration_sec = (dur_sel == 1) ? 60u : ((dur_sel == 2) ? 600u : 0u);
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

std::string format_result_summary(const CpuInfo& cpu, const BenchResult& r) {
    char buf[2560]{};
    if (r.cancelled) {
        std::snprintf(buf, sizeof(buf),
            "STATUS : CANCELLED\r\n"
            "Preset : %s (%ux%u @ %u spp)\r\n"
            "Done   : %u / %u buckets",
            r.preset_code.c_str(), r.width, r.height, r.spp, r.buckets_done, r.total_buckets);
        return std::string(buf);
    }
    char score_line[128]{};
    if (r.valid_score) {
        std::snprintf(score_line, sizeof(score_line), "SCORE   : %u pts (%.3f s QPC | %.2f MRays/s)",
                      r.score_pts, r.render_ms / 1000.0, r.primary_mrays_s);
    } else {
        std::snprintf(score_line, sizeof(score_line), "SCORE   : REJECTED (%s)", r.verify.invalid_reason.c_str());
    }
    std::snprintf(
        buf, sizeof(buf),
        "STATUS  : %s\r\n"
        "%s\r\n"
        "Preset  : %s | %ux%u @ %u spp | D%u | %ub\r\n"
        "Topo    : %uC / %uT (%s, pin %u/%u, NUMA %u)\r\n"
        "Engine  : %s\r\n"
        "WorkSet : Tree %.1f | Hot %.1f | Cold %.1f MB\r\n"
        "Cache   : %s\r\n"
        "Guard   : %s | Dbg:%s | Skew:%.3f%% (%s)\r\n"
        "Checks  : Tiles:%s | Sent:%s | Spot:%u/%u\r\n"
        "GeomHash: 0x%016llx (%s)\r\n"
        "FrameSHA: %s\r\n"
        "ExeSHA  : %s\r\n"
        "ResSHA  : %s",
        r.status_badge.c_str(),
        score_line,
        r.preset_code.c_str(), r.width, r.height, r.spp, r.scene_detail, r.max_bounces,
        r.cores_used, r.threads_used, r.thread_mode_name.c_str(), r.pinned_ok, r.threads_used, r.numa_nodes_used,
        r.kernel_tag.c_str(),
        r.accel_tree_mb, r.accel_hot_mb, r.accel_cold_mb,
        r.cache_advisory.c_str(),
        cpu.guard.env_summary.c_str(),
        r.verify.debugger_clean ? "OK" : "FAIL",
        r.verify.timer_skew_pct, r.verify.timer_skew_ok ? "OK" : "FAIL",
        r.verify.tiles_complete_ok ? "OK" : "DROP",
        r.verify.sentinel_ok ? "PASS" : "FAIL",
        r.verify.spot.pixels_checked - r.verify.spot.pixels_mismatched,
        r.verify.spot.pixels_checked,
        static_cast<unsigned long long>(r.geometry_hash),
        r.verify.geom_hash_ok ? "OK" : "BAD",
        r.frame_sha256.c_str(),
        r.exe_sha256.c_str(),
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
    if (app.worker.joinable()) app.worker.join();

    const BenchRequest req = read_request_from_ui(app);
    const uint64_t fb_bytes = estimate_framebuffer_bytes(req.cfg.width, req.cfg.height);
    const uint64_t fb_mb = fb_bytes / (1024ull * 1024ull);
    MEMORYSTATUSEX mem{};
    mem.dwLength = sizeof(mem);
    if (GlobalMemoryStatusEx(&mem)) {
        const uint64_t avail_mb = static_cast<uint64_t>(mem.ullAvailPhys / (1024ull * 1024ull));
        const uint64_t scene_est_mb = (req.cfg.scene_detail >= 4u) ? 1600ull : 512ull;
        if (fb_mb + scene_est_mb > avail_mb) {
            char msg[256]{};
            std::snprintf(msg, sizeof(msg),
                "Preset requires ~%llu MB RAM (FB %llu MB + Scene), available RAM is %llu MB.\n\nContinue anyway?",
                static_cast<unsigned long long>(fb_mb + scene_est_mb),
                static_cast<unsigned long long>(fb_mb),
                static_cast<unsigned long long>(avail_mb));
            if (MessageBoxA(app.hwnd, msg, "Zeo_Acinuz Path Tracer V1.21X Memory Warning", MB_YESNO | MB_ICONWARNING) != IDYES) {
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
        MessageBoxA(app.hwnd, "Failed to allocate framebuffer memory.", "Zeo_Acinuz Path Tracer V1.21X OOM", MB_OK | MB_ICONERROR);
        return;
    }

    app.completed_buckets.store(0u);
    app.current_pass.store(1u);
    app.active_duration_sec.store(req.duration_sec);
    app.live_sha_mismatches.store(0u);
    app.cancel_flag.store(false);
    app.phase_pre_or_post.store(true);
    app.running.store(true);
    app.run_start = std::chrono::steady_clock::now();
    {
        std::lock_guard<std::mutex> lk(app.result_mutex);
        char st[256]{};
        std::snprintf(st, sizeof(st), "Running Golden Sentinel + building Detail %u SAH BVH...", req.cfg.scene_detail);
        app.status_text = st;
    }
    sync_control_locks(app);
    SetTimer(app.hwnd, kTimerIdPreview, 40u, nullptr);
    InvalidateRect(app.hwnd, nullptr, FALSE);

    app.worker = std::thread([&app, req, used_isa, cores_used, bucket_size, slots = std::move(slots)]() {
        std::string sentinel_sha;
        double sentinel_ms = 0.0;
        const bool sentinel_ok = run_golden_sentinel(used_isa, sentinel_sha, sentinel_ms);

        double gen_ms = 0.0;
        double bvh_ms = 0.0;
        const Scene scene = build_benchmark_scene(req.cfg.scene_detail, gen_ms, bvh_ms);

        app.phase_pre_or_post.store(false);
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
                scene, req.cfg, used_isa, slots, app.rgb24,
                &app.completed_buckets, &app.bucket_states, &app.cancel_flag, bucket_size);
            if (app.cancel_flag.load()) {
                cancelled = true;
                break;
            }
            ++passes;
            sum_render_ms += last_stats.render_ms;
            const double pass_mrays = (last_stats.render_ms > 0.0)
                ? (static_cast<double>(last_stats.primary_rays) / (last_stats.render_ms / 1000.0)) / 1.0e6
                : 0.0;
            const uint32_t pass_pts = compute_score_pts(pass_mrays, req.cfg.scene_detail, req.cfg.max_bounces);
            if (passes == 1u) {
                first_pts = pass_pts;
                if (req.duration_sec > 0u) pass1_sha = sha256_hex(app.rgb24);
            } else if (req.duration_sec > 0u) {
                if (sha256_hex(app.rgb24) != pass1_sha) {
                    ++sha_mismatches;
                    app.live_sha_mismatches.store(sha_mismatches);
                }
            }
            last_pts = pass_pts;
            if (req.duration_sec == 0u) break;
            const double wall_ms = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - app.run_start).count();
            if (wall_ms >= target_ms) break;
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

        const double total_wall_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - app.run_start).count();
        BucketRenderStats agg_stats = last_stats;
        if (passes > 0u) agg_stats.render_ms = sum_render_ms / static_cast<double>(passes);

        BenchResult res = finalize_bench_result(
            app.cpu, req, used_isa, cores_used, bucket_size, scene, gen_ms, bvh_ms, agg_stats,
            app.rgb24, cancelled, sentinel_ok, sentinel_sha, sentinel_ms, spot, dbg_post,
            std::max(1u, passes), total_wall_ms, first_pts, last_pts, sha_mismatches);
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
                    "%s | %u pts | %.2f s QPC | Spot %u/%u | SHA %.16s...",
                    app.last_result.status_badge.c_str(),
                    app.last_result.score_pts,
                    app.last_result.render_ms / 1000.0,
                    app.last_result.verify.spot.pixels_checked - app.last_result.verify.spot.pixels_mismatched,
                    app.last_result.verify.spot.pixels_checked,
                    app.last_result.frame_sha256.c_str());
                app.status_text = st;
            }
        }
        app.running.store(false);
        PostMessageA(app.hwnd, WM_BENCH_DONE, 0, 0);
    });
}

void save_bmp_dialog(AppState& app) {
    if (app.running.load() || !app.has_result || app.last_result.cancelled) return;
    char filename[MAX_PATH]{};
    std::snprintf(filename, sizeof(filename), "ZeoAcinuzPathTracer_V121X_%s_%uC%uT.bmp",
                  app.last_result.preset_code.c_str(), app.last_result.cores_used, app.last_result.threads_used);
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
    if (app.running.load() || !app.has_result || app.last_result.cancelled) return;
    char filename[MAX_PATH]{};
    std::snprintf(filename, sizeof(filename), "ZeoAcinuzPathTracer_V121X_%s_%upts.json",
                  app.last_result.preset_code.c_str(), app.last_result.score_pts);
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

    // Top Verification & Score Banner (always visible in uncropped desktop screenshots!)
    COLORREF banner_bg = RGB(24, 30, 42);
    COLORREF accent_col = RGB(90, 145, 220);
    std::string score_str = "READY";
    std::string badge_str = "OFFICIAL VERIFIED MODE ARMED";
    std::string meta_str = app.cpu.brand + " | " + app.cpu.guard.env_summary;
    {
        std::lock_guard<std::mutex> lk(app.result_mutex);
        if (app.running.load()) {
            banner_bg = RGB(36, 30, 18);
            accent_col = RGB(240, 168, 36);
            score_str = "RUNNING...";
            badge_str = app.phase_pre_or_post.load() ? "SENTINEL / VERIFY PHASE" : "QPC TIMED RENDER ACTIVE";
        } else if (app.has_result && !app.last_result.cancelled) {
            const BenchResult& r = app.last_result;
            char sbuf[128]{};
            char mbuf[256]{};
            if (r.official_status == OfficialStatus::VerifiedOfficial) {
                banner_bg = RGB(16, 46, 30);
                accent_col = RGB(52, 210, 120);
                std::snprintf(sbuf, sizeof(sbuf), "%u pts", r.score_pts);
                badge_str = "OFFICIAL [VERIFIED]";
            } else if (r.official_status == OfficialStatus::CustomDiagnostic) {
                banner_bg = RGB(48, 36, 14);
                accent_col = RGB(236, 174, 42);
                std::snprintf(sbuf, sizeof(sbuf), "%u pts", r.score_pts);
                badge_str = "CUSTOM / DIAGNOSTIC (UNOFFICIAL)";
            } else {
                banner_bg = RGB(58, 18, 22);
                accent_col = RGB(235, 68, 76);
                std::snprintf(sbuf, sizeof(sbuf), "INVALID");
                badge_str = r.status_badge;
            }
            score_str = sbuf;
            std::snprintf(mbuf, sizeof(mbuf),
                "%s | %uC/%uT %s | %.2fs QPC | Spot %u/%u | SHA %.14s",
                r.preset_code.c_str(), r.cores_used, r.threads_used, r.isa_name.c_str(),
                r.render_ms / 1000.0,
                r.verify.spot.pixels_checked - r.verify.spot.pixels_mismatched,
                r.verify.spot.pixels_checked,
                r.frame_sha256.c_str());
            meta_str = mbuf;
        }
    }

    RECT banner_rc{0, 0, rp_w, kTopBannerHeight};
    HBRUSH br_ban = CreateSolidBrush(banner_bg);
    FillRect(mem_dc, &banner_rc, br_ban);
    DeleteObject(br_ban);

    RECT accent_rc{0, kTopBannerHeight - 3, rp_w, kTopBannerHeight};
    HBRUSH br_acc = CreateSolidBrush(accent_col);
    FillRect(mem_dc, &accent_rc, br_acc);
    DeleteObject(br_acc);

    SetBkMode(mem_dc, TRANSPARENT);
    HGDIOBJ old_f = SelectObject(mem_dc, app.font_score);
    SetTextColor(mem_dc, RGB(246, 250, 255));
    RECT score_rc{14, 6, 200, 38};
    DrawTextA(mem_dc, score_str.c_str(), -1, &score_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    SelectObject(mem_dc, app.font_bold);
    SetTextColor(mem_dc, accent_col);
    RECT badge_rc{204, 8, rp_w - 12, 34};
    DrawTextA(mem_dc, badge_str.c_str(), -1, &badge_rc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

    SelectObject(mem_dc, app.font_ui);
    SetTextColor(mem_dc, RGB(202, 212, 226));
    RECT meta_rc{14, 40, rp_w - 12, kTopBannerHeight - 6};
    DrawTextA(mem_dc, meta_str.c_str(), -1, &meta_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(mem_dc, old_f);

    const int pad = 10;
    const int vp_top = kTopBannerHeight + pad;
    const int vp_w = std::max(1, rp_w - pad * 2);
    const int vp_h = std::max(1, rp_h - kTopBannerHeight - kFooterHeight - pad * 2);

    std::vector<uint32_t> active_tiles;
    uint32_t fb_w = 0, fb_h = 0, bkt_sz = 32, tiles_x = 0, total_buckets = 0;
    bool drew_image = false;
    int draw_x = pad, draw_y = vp_top, draw_w = vp_w, draw_h = vp_h;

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
            draw_y = vp_top + (vp_h - draw_h) / 2;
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
            if (app.running.load() && !app.phase_pre_or_post.load()) {
                for (uint32_t i = 0; i < app.bucket_states.size(); ++i) {
                    if (app.bucket_states[i] == 1u) active_tiles.push_back(i);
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
        StretchDIBits(mem_dc, draw_x, draw_y, draw_w, draw_h, 0, 0, draw_w, draw_h,
                      app.preview_bgra.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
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
        RECT empty_rc{pad, vp_top, rp_w - pad, rp_h - kFooterHeight - pad};
        HBRUSH br_border = CreateSolidBrush(RGB(44, 50, 62));
        FrameRect(mem_dc, &empty_rc, br_border);
        DeleteObject(br_border);
        SetTextColor(mem_dc, RGB(145, 156, 176));
        old_f = SelectObject(mem_dc, app.font_bold);
        DrawTextA(
            mem_dc,
            "Zeo_Acinuz Path Tracer Benchmark V1.21X - Hardened Edition\n\n"
            "Default XTREME-4K: 4K 256spp | 4.48M Tris | 8 Bounces (17B Max Rays)\n"
            "Single-Shot QPC + Golden Sentinel + 64-px Scalar Spot-Verify\n"
            "Zero-Mercy Anti-Corruption Gate | Compact Verified Desktop Layout",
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
        if (app.phase_pre_or_post.load()) {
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
                char st[256]{};
                std::snprintf(st, sizeof(st), "Soak Pass %u | %.1fs / %us (%.0f%% tile)",
                              pass_n, elapsed_s, dur_s, tile_pct * 100.0);
                status_copy = st;
            } else {
                progress = tile_pct;
                char st[256]{};
                const double eta_s = (tile_pct > 0.01) ? (elapsed_s * (1.0 - tile_pct) / tile_pct) : 0.0;
                std::snprintf(st, sizeof(st),
                    "Rendering %ux%u | %.1f%% (%u/%u) | %.1fs elapsed (ETA %.0fs)",
                    fb_w, fb_h, progress * 100.0, done, total_buckets, elapsed_s, eta_s);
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
        HBRUSH br_pfg = CreateSolidBrush(app.running.load() ? RGB(255, 168, 38) : accent_col);
        FillRect(mem_dc, &prog_fg, br_pfg);
        DeleteObject(br_pfg);
    }

    RECT text_rc{10, footer_y + 6, rp_w - 10, rp_h - 3};
    SetTextColor(mem_dc, RGB(224, 230, 240));
    old_f = SelectObject(mem_dc, app.font_ui);
    DrawTextA(mem_dc, status_copy.c_str(), -1, &text_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(mem_dc, old_f);

    BitBlt(hdc, rp_x, 0, rp_w, rp_h, mem_dc, 0, 0, SRCCOPY);
    SelectObject(mem_dc, old_bmp);
    DeleteObject(mem_bmp);
    DeleteDC(mem_dc);
}

void create_sidebar_controls(AppState& app, HWND hwnd) {
    auto add_label = [&](const char* text, int x, int y, int w, int h, HFONT font, int id = 0) -> HWND {
        HWND hw = CreateWindowExA(0, "STATIC", text, WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
                                  x, y, w, h, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
        SendMessageA(hw, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        return hw;
    };

    const int x = 12;
    const int full_w = kSidebarWidth - 24;
    const int half_w = (full_w - 8) / 2;
    const int x2 = x + half_w + 8;
    int y = 8;

    add_label("ZEO_ACINUZ PATH TRACER V1.21X", x, y, full_w, 18, app.font_bold);
    y += 18;
    char hw_l1[192]{};
    std::snprintf(hw_l1, sizeof(hw_l1), "%s | %s", app.cpu.topology_summary.c_str(), isa_path_name(app.cpu.best_isa));
    add_label(hw_l1, x, y, full_w, 16, app.font_ui);
    y += 19;

    add_label("Official Locked Preset:", x, y, full_w, 15, app.font_bold);
    y += 16;
    app.cb_preset = CreateWindowExA(0, "COMBOBOX", "",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        x, y, full_w, 180, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CB_PRESET)), nullptr, nullptr);
    SendMessageA(app.cb_preset, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    SendMessageA(app.cb_preset, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Xtreme 4K (4K 256spp D4 8b - 17B Rays)"));
    SendMessageA(app.cb_preset, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Xtreme 1080p (1080p 128spp D4 8b - Fast)"));
    SendMessageA(app.cb_preset, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Classic Check (1080p 16spp D1 6b SHA)"));
    SendMessageA(app.cb_preset, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Custom / Diagnostic (UNOFFICIAL)"));
    SendMessageA(app.cb_preset, CB_SETCURSEL, 0, 0);
    y += 26;

    add_label("CPU Category / Topology:", x, y, full_w, 15, app.font_bold);
    y += 16;
    app.cb_tmode = CreateWindowExA(0, "COMBOBOX", "",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        x, y, full_w, 140, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CB_TMODE)), nullptr, nullptr);
    SendMessageA(app.cb_tmode, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    char ac_lbl[64]{}, sc_lbl[64]{};
    std::snprintf(ac_lbl, sizeof(ac_lbl), "All-Core (%uC / %uT)", app.cpu.physical_cores, app.cpu.logical_threads);
    std::snprintf(sc_lbl, sizeof(sc_lbl), "Single-Core (1C / %uT SMT)", std::max(1u, app.cpu.single_core_threads));
    SendMessageA(app.cb_tmode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(ac_lbl));
    SendMessageA(app.cb_tmode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(sc_lbl));
    SendMessageA(app.cb_tmode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Single-Thread (1C / 1T)"));
    SendMessageA(app.cb_tmode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Custom Cores/Threads (Unofficial)"));
    SendMessageA(app.cb_tmode, CB_SETCURSEL, 0, 0);
    y += 26;

    app.btn_start = CreateWindowExA(0, "BUTTON", "Start Benchmark",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        x, y, full_w, 30, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_START)), nullptr, nullptr);
    SendMessageA(app.btn_start, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_bold), TRUE);
    y += 34;

    app.btn_bmp = CreateWindowExA(0, "BUTTON", "Save BMP...",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        x, y, half_w, 24, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_BMP)), nullptr, nullptr);
    SendMessageA(app.btn_bmp, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);

    app.btn_json = CreateWindowExA(0, "BUTTON", "Export JSON...",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        x2, y, half_w, 24, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_JSON)), nullptr, nullptr);
    SendMessageA(app.btn_json, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    y += 29;

    add_label("Custom Controls (Locked in Official):", x, y, full_w, 15, app.font_bold);
    y += 16;

    app.cb_res = CreateWindowExA(0, "COMBOBOX", "",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        x, y, half_w, 200, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CB_RES)), nullptr, nullptr);
    SendMessageA(app.cb_res, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    SendMessageA(app.cb_res, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("1080p"));
    SendMessageA(app.cb_res, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("2K (1440p)"));
    SendMessageA(app.cb_res, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("4K (2160p)"));
    SendMessageA(app.cb_res, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("8K (4320p)"));
    SendMessageA(app.cb_res, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("16K"));
    SendMessageA(app.cb_res, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("32K"));
    SendMessageA(app.cb_res, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Custom"));

    app.st_fbmem = add_label("FB: 23.7 MB", x2, y + 4, half_w, 16, app.font_ui, IDC_ST_FBMEM);
    y += 25;

    add_label("W:", x, y + 3, 18, 16, app.font_ui);
    app.ed_width = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "3840",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER,
        x + 20, y, 64, 20, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_ED_WIDTH)), nullptr, nullptr);
    SendMessageA(app.ed_width, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    add_label("H:", x + 88, y + 3, 18, 16, app.font_ui);
    app.ed_height = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "2160",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER,
        x + 106, y, 64, 20, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_ED_HEIGHT)), nullptr, nullptr);
    SendMessageA(app.ed_height, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    add_label("SPP:", x + 176, y + 3, 30, 16, app.font_ui);
    app.ed_spp = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "256",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER,
        x + 208, y, full_w - 208, 20, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_ED_SPP)), nullptr, nullptr);
    SendMessageA(app.ed_spp, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    y += 24;

    add_label("C:", x, y + 3, 18, 16, app.font_ui);
    app.ed_cores = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER,
        x + 20, y, 54, 20, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_ED_CORES)), nullptr, nullptr);
    SendMessageA(app.ed_cores, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    add_label("T:", x + 78, y + 3, 16, 16, app.font_ui);
    app.ed_threads = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER,
        x + 94, y, 54, 20, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_ED_THREADS)), nullptr, nullptr);
    SendMessageA(app.ed_threads, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);

    app.cb_detail = CreateWindowExA(0, "COMBOBOX", "",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        x + 154, y, full_w - 154, 140, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CB_DETAIL)), nullptr, nullptr);
    SendMessageA(app.cb_detail, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    SendMessageA(app.cb_detail, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("D1 (203k tris)"));
    SendMessageA(app.cb_detail, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("D2 (981k tris)"));
    SendMessageA(app.cb_detail, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("D3 (2.67M tris)"));
    SendMessageA(app.cb_detail, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("D4 Xtreme (4.48M)"));
    y += 25;

    app.cb_isa = CreateWindowExA(0, "COMBOBOX", "",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        x, y, 96, 140, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CB_ISA)), nullptr, nullptr);
    SendMessageA(app.cb_isa, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    SendMessageA(app.cb_isa, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Auto ISA"));
    SendMessageA(app.cb_isa, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(app.cpu.has_avx512 ? "AVX-512" : "AVX-512 (N/A)"));
    SendMessageA(app.cb_isa, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(app.cpu.has_avx2 ? "AVX2" : "AVX2 (N/A)"));
    SendMessageA(app.cb_isa, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(app.cpu.has_sse42 ? "SSE4.2" : "SSE4.2 (N/A)"));
    SendMessageA(app.cb_isa, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Scalar"));

    app.cb_bucket = CreateWindowExA(0, "COMBOBOX", "",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        x + 100, y, 88, 120, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CB_BUCKET)), nullptr, nullptr);
    SendMessageA(app.cb_bucket, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    SendMessageA(app.cb_bucket, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Auto Bkt"));
    SendMessageA(app.cb_bucket, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("16x16"));
    SendMessageA(app.cb_bucket, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("32x32"));
    SendMessageA(app.cb_bucket, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("64x64"));

    app.cb_bounce = CreateWindowExA(0, "COMBOBOX", "",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        x + 192, y, full_w - 192, 120, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CB_BOUNCE)), nullptr, nullptr);
    SendMessageA(app.cb_bounce, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    SendMessageA(app.cb_bounce, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("6 Bounces"));
    SendMessageA(app.cb_bounce, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("8 Bounces"));
    SendMessageA(app.cb_bounce, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("10 Bounces"));
    y += 25;

    app.cb_duration = CreateWindowExA(0, "COMBOBOX", "",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        x, y, full_w, 120, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CB_DUR)), nullptr, nullptr);
    SendMessageA(app.cb_duration, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    SendMessageA(app.cb_duration, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Single Pass (Official)"));
    SendMessageA(app.cb_duration, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Sustained 60s Soak (Custom)"));
    SendMessageA(app.cb_duration, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Sustained 10m Soak (Custom)"));
    y += 27;

    add_label("Verification Log:", x, y, full_w, 15, app.font_bold);
    y += 16;
    app.ed_result = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT",
        "Zeo_Acinuz Path Tracer V1.21X Armed.\r\n"
        "- Default: XTREME-4K (4K 256spp D4 8b)\r\n"
        "- Single-Shot Win32 QPC + Anti-Skew\r\n"
        "- Golden Sentinel + 64-px Spot-Verify\r\n"
        "- VBS-Safe Bare-Metal / VM Guard",
        WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL,
        x, y, full_w, 180, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_ED_RESULT)), nullptr, nullptr);
    SendMessageA(app.ed_result, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_mono), TRUE);

    apply_preset_to_ui(app, OfficialPreset::Xtreme4K);
}

void layout_sidebar_result_box(AppState& app, int client_h) {
    if (app.ed_result == nullptr) return;
    RECT rc{};
    GetWindowRect(app.ed_result, &rc);
    POINT pt{rc.left, rc.top};
    ScreenToClient(app.hwnd, &pt);
    const int new_h = std::max<int>(90, client_h - static_cast<int>(pt.y) - 10);
    MoveWindow(app.ed_result, pt.x, pt.y, kSidebarWidth - 24, new_h, TRUE);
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
            mmi->ptMinTrackSize.x = 820;
            mmi->ptMinTrackSize.y = 560;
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
                SendMessageA(app->cb_tmode, CB_SETCURSEL, static_cast<WPARAM>(ThreadMode::Custom), 0);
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

int run_gui(const CpuInfo& cpu) {
    AppState app{};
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
    const char* kClassName = "ZeoAcinuzPathTracerV121XWindow";
    WNDCLASSEXA wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = main_wnd_proc;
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
