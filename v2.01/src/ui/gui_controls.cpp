#include "ui/gui_state.h"
#include "core/bench_config.h"
#include "core/cpu_topology.h"
#include "core/thread_scheduler.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>

namespace zapt::ui {
namespace {

constexpr uint32_t kBucketDropdownValues[7] = {0u, 8u, 16u, 32u, 64u, 128u, 256u};
constexpr uint32_t kBounceDropdownValues[5] = {1u, 6u, 8u, 10u, 16u};

int bounce_dropdown_index(uint32_t bounces) {
    for (int i = 0; i < 5; ++i) {
        if (kBounceDropdownValues[i] == bounces) return i;
    }
    return 2; // default 8 Bounces
}

} // namespace

uint32_t read_edit_u32(HWND h_edit, uint32_t fallback) {
    char buf[64]{};
    GetWindowTextA(h_edit, buf, static_cast<int>(sizeof(buf)));
    const char* p = buf;
    while (*p != '\0' && std::isspace(static_cast<unsigned char>(*p))) ++p;
    if (*p == '\0') return fallback;
    uint64_t acc = 0ull;
    bool any_digit = false;
    while (*p != '\0' && std::isdigit(static_cast<unsigned char>(*p))) {
        any_digit = true;
        acc = acc * 10ull + static_cast<uint64_t>(*p - '0');
        if (acc > 0xFFFFFFFFull) return fallback;
        ++p;
    }
    while (*p != '\0' && std::isspace(static_cast<unsigned char>(*p))) ++p;
    if (!any_digit || *p != '\0') return fallback;
    return static_cast<uint32_t>(acc);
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

void update_pin_status_label(AppState& app) {
    if (app.st_pin == nullptr) return;
    if (app.pin_mode == PinMode::Auto || app.pinned_indices.empty()) {
        SetWindowTextA(app.st_pin, "Pin: Auto (Ranked) | Soak: 0-86400s | Ramp: 0-2000ms");
        return;
    }
    uint32_t c_used = 1u;
    const std::vector<ThreadSlot> slots =
        build_manual_thread_slots(app.cpu, app.pin_mode, app.pinned_indices, c_used);
    const std::string summary = format_pin_summary(app.pin_mode, app.pinned_indices);
    char buf[192]{};
    std::snprintf(buf, sizeof(buf), "Pin: %s (%uC/%uT)",
                  summary.c_str(), c_used, static_cast<uint32_t>(slots.size()));
    SetWindowTextA(app.st_pin, buf);
}

OfficialPreset get_selected_preset(AppState& app) {
    const int sel = static_cast<int>(SendMessageA(app.cb_preset, CB_GETCURSEL, 0, 0));
    return (sel >= 0 && sel <= 5) ? static_cast<OfficialPreset>(sel) : OfficialPreset::Xtreme4K;
}

void sync_control_locks(AppState& app) {
    const bool idle = !app.running.load();
    const bool is_custom = (get_selected_preset(app) == OfficialPreset::Custom);
    const BOOL en_top = idle ? TRUE : FALSE;
    const BOOL en_cfg = (idle && is_custom) ? TRUE : FALSE;

    EnableWindow(app.cb_preset, en_top);
    EnableWindow(app.cb_tmode, en_top);
    EnableWindow(app.btn_pin, en_top);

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
    EnableWindow(app.ed_duration, en_cfg);
    EnableWindow(app.ed_ramp, en_cfg);

    bool can_export = false;
    if (idle) {
        std::lock_guard<std::mutex> lk(app.result_mutex);
        can_export = app.has_result && !app.last_result.cancelled;
    }
    if (app.btn_verify_isa != nullptr) EnableWindow(app.btn_verify_isa, en_top);
    if (app.btn_copy != nullptr)       EnableWindow(app.btn_copy, en_top);
    EnableWindow(app.btn_bmp,  can_export ? TRUE : FALSE);
    EnableWindow(app.btn_json, can_export ? TRUE : FALSE);
    const bool cancelling = !idle && app.cancel_flag.load();
    EnableWindow(app.btn_start, cancelling ? FALSE : TRUE);
    SetWindowTextA(app.btn_start, idle ? "Start Benchmark" : (cancelling ? "Cancelling..." : "Cancel Render"));
}

void apply_thread_mode_to_edits(AppState& app, ThreadMode mode) {
    if (mode == ThreadMode::Custom) return;
    app.updating_controls = true;
    app.pin_mode = PinMode::Auto;
    app.pinned_indices.clear();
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
    update_pin_status_label(app);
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

        app.pin_mode = PinMode::Auto;
        app.pinned_indices.clear();

        SendMessageA(app.cb_tmode, CB_SETCURSEL, static_cast<WPARAM>(req.thread_mode), 0);
        SendMessageA(app.cb_res, CB_SETCURSEL, static_cast<WPARAM>(req.res_preset), 0);
        set_edit_u32(app.ed_width, req.cfg.width);
        set_edit_u32(app.ed_height, req.cfg.height);
        set_edit_u32(app.ed_spp, req.cfg.spp);
        SendMessageA(app.cb_detail, CB_SETCURSEL, static_cast<WPARAM>(req.cfg.scene_detail - 1u), 0);
        SendMessageA(app.cb_bounce, CB_SETCURSEL, static_cast<WPARAM>(bounce_dropdown_index(req.cfg.max_bounces)), 0);
        SendMessageA(app.cb_isa, CB_SETCURSEL, 0, 0);
        SendMessageA(app.cb_bucket, CB_SETCURSEL, 0, 0);
        set_edit_u32(app.ed_duration, 0u);
        set_edit_u32(app.ed_ramp, req.ramp_ms);
        apply_thread_mode_to_edits(app, req.thread_mode);
        update_fb_mem_label(app);
        update_pin_status_label(app);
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
        req.res_preset = (res_sel >= 0 && res_sel <= 6) ? static_cast<ResPreset>(res_sel) : ResPreset::Res4K;
        req.cfg.width = read_edit_u32(app.ed_width, kMinRenderWidth);
        req.cfg.height = read_edit_u32(app.ed_height, kMinRenderHeight);
        req.cfg.spp = read_edit_u32(app.ed_spp, 512u);
        const int det_sel = static_cast<int>(SendMessageA(app.cb_detail, CB_GETCURSEL, 0, 0));
        req.cfg.scene_detail = (det_sel >= 0 && det_sel <= 3) ? static_cast<uint32_t>(det_sel + 1) : 4u;
        const int bnc_sel = static_cast<int>(SendMessageA(app.cb_bounce, CB_GETCURSEL, 0, 0));
        req.cfg.max_bounces = (bnc_sel >= 0 && bnc_sel <= 4) ? kBounceDropdownValues[bnc_sel] : 8u;
        req.requested_cores = read_edit_u32(app.ed_cores, app.cpu.physical_cores);
        req.requested_threads = read_edit_u32(app.ed_threads, app.cpu.logical_threads);
        req.pin_mode = app.pin_mode;
        req.pinned_indices = app.pinned_indices;

        const int isa_sel = static_cast<int>(SendMessageA(app.cb_isa, CB_GETCURSEL, 0, 0));
        if (isa_sel <= 0) {
            req.auto_isa = true;
            req.isa = app.cpu.best_isa;
        } else {
            req.auto_isa = false;
#if defined(_M_ARM64)
            switch (isa_sel) {
                case 1: req.isa = IsaPath::NEON;   break;
                default: req.isa = IsaPath::Scalar; break;
            }
#else
            switch (isa_sel) {
                case 1: req.isa = IsaPath::AVX512; break;
                case 2: req.isa = IsaPath::AVX2;   break;
                case 3: req.isa = IsaPath::SSE42;  break;
                default: req.isa = IsaPath::Scalar; break;
            }
#endif
        }
        const int bkt_sel = static_cast<int>(SendMessageA(app.cb_bucket, CB_GETCURSEL, 0, 0));
        req.bucket_size = (bkt_sel >= 0 && bkt_sel <= 6) ? kBucketDropdownValues[bkt_sel] : 0u;
        req.duration_sec = read_edit_u32(app.ed_duration, 0u);
        req.ramp_ms = read_edit_u32(app.ed_ramp, kDefaultRampMs);
    }

    sanitize_request(req, app.cpu);
    app.pin_mode = req.pin_mode;
    app.pinned_indices = req.pinned_indices;
    app.updating_controls = true;
    set_edit_u32(app.ed_width, req.cfg.width);
    set_edit_u32(app.ed_height, req.cfg.height);
    set_edit_u32(app.ed_cores, req.requested_cores);
    set_edit_u32(app.ed_threads, req.requested_threads);
    set_edit_u32(app.ed_spp, req.cfg.spp);
    set_edit_u32(app.ed_duration, req.duration_sec);
    set_edit_u32(app.ed_ramp, req.ramp_ms);
    app.updating_controls = false;
    update_fb_mem_label(app);
    update_pin_status_label(app);
    return req;
}

std::string format_result_summary(const CpuInfo& cpu, const BenchResult& r) {
    char buf[3072]{};
    if (r.cancelled) {
        std::snprintf(buf, sizeof(buf),
            "STATUS : CANCELLED\r\n"
            "Preset : %s (%ux%u @ %u spp)\r\n"
            "Done   : %u / %u buckets",
            r.preset_code.c_str(), r.width, r.height, r.spp, r.buckets_done, r.total_buckets);
        return std::string(buf);
    }
    char score_line[160]{};
    if (r.valid_score) {
        std::snprintf(score_line, sizeof(score_line), "SCORE   : %u pts (%.3f s QPC | %.2f MRays/s)",
                      r.score_pts, r.render_ms / 1000.0, r.primary_mrays_s);
    } else {
        std::snprintf(score_line, sizeof(score_line), "SCORE   : REJECTED (%s)", r.verify.invalid_reason.c_str());
    }
    char soak_line[160]{};
    if (r.duration_sec > 0u || r.passes_completed > 1u) {
        std::snprintf(soak_line, sizeof(soak_line),
                      "Soak    : %u passes in %.1fs (1st %u -> Last %u, Droop %.2f%%, Diff %u)\r\n",
                      r.passes_completed, r.total_elapsed_ms / 1000.0,
                      r.first_pass_pts, r.last_pass_pts, r.thermal_droop_pct, r.sha_mismatches);
    }
    const char* canon_str = r.verify.canonical_frame_checked
        ? (r.verify.canonical_frame_ok ? "PASS" : "FAIL")
        : "N/A";
    char ws_line[128]{};
    if (r.working_set_mb < 1.0) {
        std::snprintf(ws_line, sizeof(ws_line),
            "WorkSet : %.1f KB (Hot %.1f | Cold %.1f | Tex %.1f KB)",
            r.working_set_mb * 1024.0, r.accel_hot_mb * 1024.0,
            r.accel_cold_mb * 1024.0, r.accel_tex_mb * 1024.0);
    } else {
        std::snprintf(ws_line, sizeof(ws_line),
            "WorkSet : %.2f MB (Hot %.2f | Cold %.2f | Tex %.2f MB)",
            r.working_set_mb, r.accel_hot_mb, r.accel_cold_mb, r.accel_tex_mb);
    }
    std::snprintf(
        buf, sizeof(buf),
        "STATUS  : %s\r\n"
        "%s\r\n"
        "%s"
        "Preset  : %s | %ux%u @ %u spp | D%u | %ub\r\n"
        "Topo    : %uC / %uT (%s, pin %u/%u, NUMA %u)\r\n"
        "Affinity: %s\r\n"
        "Engine  : %s | %ux%u bkt | Ramp %ums\r\n"
        "%s\r\n"
        "Cache   : %s\r\n"
        "Guard   : %s | Prio:%s | Dbg:%s | Skew:%.3f%% (%s)\r\n"
        "Checks  : Tiles:%s | Sent:%s | Spot:%u/%u | Canon:%s\r\n"
        "GeomHash: 0x%016llx (%s)\r\n"
        "FrameSHA: %s\r\n"
        "ExeSHA  : %s\r\n"
        "ResSHA  : %s",
        r.status_badge.c_str(),
        score_line,
        soak_line,
        r.preset_code.c_str(), r.width, r.height, r.spp, r.scene_detail, r.max_bounces,
        r.cores_used, r.threads_used, r.thread_mode_name.c_str(), r.pinned_ok, r.threads_used, r.numa_nodes_used,
        r.pin_summary.empty() ? "Auto" : r.pin_summary.c_str(),
        r.kernel_tag.c_str(), r.bucket_size, r.bucket_size, r.ramp_ms,
        ws_line,
        r.cache_advisory.c_str(),
        cpu.guard.env_summary.c_str(),
        cpu.guard.priority_label.c_str(),
        r.verify.debugger_clean ? "OK" : "FAIL",
        r.verify.timer_skew_pct, r.verify.timer_skew_ok ? "OK" : "FAIL",
        r.verify.tiles_complete_ok ? "OK" : "DROP",
        r.verify.sentinel_ok ? "PASS" : "FAIL",
        r.verify.spot.pixels_checked - r.verify.spot.pixels_mismatched,
        r.verify.spot.pixels_checked,
        canon_str,
        static_cast<unsigned long long>(r.geometry_hash),
        r.verify.geom_hash_ok ? "OK" : "BAD",
        r.frame_sha256.c_str(),
        r.exe_sha256.c_str(),
        r.result_sha256.c_str());
    return std::string(buf);
}

void create_sidebar_controls(AppState& app, HWND hwnd) {
    auto add_label = [&](const char* text, int x, int y, int w, int h, HFONT font, int id = 0, DWORD extra_style = 0) -> HWND {
        HWND hw = CreateWindowExA(0, "STATIC", text, WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX | extra_style,
                                  x, y, w, h, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
        SendMessageA(hw, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        return hw;
    };

    const int x = 12;
    const int full_w = kSidebarWidth - 24;
    const int half_w = (full_w - 8) / 2;
    const int x2 = x + half_w + 8;
    int y = 8;

    add_label("ZEO_ACINUZ PATH TRACER V2.01", x, y, full_w, 18, app.font_bold);
    y += 18;
    char hw_l1[192]{};
    std::snprintf(hw_l1, sizeof(hw_l1), "%s | %s", app.cpu.topology_summary.c_str(), isa_path_name(app.cpu.best_isa));
    add_label(hw_l1, x, y, full_w, 16, app.font_ui, 0, SS_ENDELLIPSIS);
    y += 19;

    add_label("Official Locked Preset:", x, y, full_w, 15, app.font_bold);
    y += 16;
    app.cb_preset = CreateWindowExA(0, "COMBOBOX", "",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        x, y, full_w, 220, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CB_PRESET)), nullptr, nullptr);
    SendMessageA(app.cb_preset, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    SendMessageA(app.cb_preset, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Xtreme 4K (4K 512spp D2 L2 - 34B)"));
    SendMessageA(app.cb_preset, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Xtreme 8K (8K 1024spp D2 L2 - 272B)"));
    SendMessageA(app.cb_preset, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Xtreme 16K (16K 2048spp D2 L2 - 2.2T)"));
    SendMessageA(app.cb_preset, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Xtreme 32K (32K 4096spp D2 L2 - 17.4T)"));
    SendMessageA(app.cb_preset, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Classic 1080p (1080p 16spp D2 6b SHA)"));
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
        x, y, full_w, 28, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_START)), nullptr, nullptr);
    SendMessageA(app.btn_start, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_bold), TRUE);
    y += 32;

    app.btn_verify_isa = CreateWindowExA(0, "BUTTON", "Verify All ISAs",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        x, y, half_w, 24, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_VERIFY_ISA)), nullptr, nullptr);
    SendMessageA(app.btn_verify_isa, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);

    app.btn_copy = CreateWindowExA(0, "BUTTON", "Copy Report",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        x2, y, half_w, 24, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_COPY)), nullptr, nullptr);
    SendMessageA(app.btn_copy, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    y += 28;

    app.btn_bmp = CreateWindowExA(0, "BUTTON", "Save BMP...",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        x, y, half_w, 24, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_BMP)), nullptr, nullptr);
    SendMessageA(app.btn_bmp, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);

    app.btn_json = CreateWindowExA(0, "BUTTON", "Export JSON...",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        x2, y, half_w, 24, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_JSON)), nullptr, nullptr);
    SendMessageA(app.btn_json, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    y += 28;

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
    app.ed_spp = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "512",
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
    SendMessageA(app.cb_detail, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("D1 L1D 32KB (118)"));
    SendMessageA(app.cb_detail, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("D2 L2 128KB (582)"));
    SendMessageA(app.cb_detail, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("D3 L3 4MB (21.6k)"));
    SendMessageA(app.cb_detail, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("D4 DRAM (4.48M)"));
    y += 25;

    app.cb_isa = CreateWindowExA(0, "COMBOBOX", "",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        x, y, 96, 140, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CB_ISA)), nullptr, nullptr);
    SendMessageA(app.cb_isa, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    SendMessageA(app.cb_isa, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Auto ISA"));
#if defined(_M_ARM64)
    SendMessageA(app.cb_isa, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(app.cpu.has_neon ? "NEON" : "NEON (N/A)"));
#else
    SendMessageA(app.cb_isa, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(app.cpu.has_avx512 ? "AVX-512" : "AVX-512 (N/A)"));
    SendMessageA(app.cb_isa, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(app.cpu.has_avx2 ? "AVX2" : "AVX2 (N/A)"));
    SendMessageA(app.cb_isa, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(app.cpu.has_sse42 ? "SSE4.2" : "SSE4.2 (N/A)"));
#endif
    SendMessageA(app.cb_isa, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Scalar"));

    app.cb_bucket = CreateWindowExA(0, "COMBOBOX", "",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        x + 100, y, 88, 180, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CB_BUCKET)), nullptr, nullptr);
    SendMessageA(app.cb_bucket, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    SendMessageA(app.cb_bucket, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Auto Bkt"));
    SendMessageA(app.cb_bucket, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("8x8"));
    SendMessageA(app.cb_bucket, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("16x16"));
    SendMessageA(app.cb_bucket, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("32x32"));
    SendMessageA(app.cb_bucket, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("64x64"));
    SendMessageA(app.cb_bucket, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("128x128"));
    SendMessageA(app.cb_bucket, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("256x256"));

    app.cb_bounce = CreateWindowExA(0, "COMBOBOX", "",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        x + 192, y, full_w - 192, 150, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CB_BOUNCE)), nullptr, nullptr);
    SendMessageA(app.cb_bounce, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    SendMessageA(app.cb_bounce, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("1 Bounce"));
    SendMessageA(app.cb_bounce, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("6 Bounces"));
    SendMessageA(app.cb_bounce, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("8 Bounces"));
    SendMessageA(app.cb_bounce, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("10 Bounces"));
    SendMessageA(app.cb_bounce, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("16 Bounces"));
    y += 25;

    add_label("Soak(s):", x, y + 3, 50, 16, app.font_ui);
    app.ed_duration = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "0",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER,
        x + 52, y, 56, 20, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_ED_DUR)), nullptr, nullptr);
    SendMessageA(app.ed_duration, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);

    add_label("Ramp(ms):", x + 114, y + 3, 64, 16, app.font_ui);
    app.ed_ramp = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "160",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER,
        x + 180, y, 54, 20, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_ED_RAMP)), nullptr, nullptr);
    SendMessageA(app.ed_ramp, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    add_label("(0=Step)", x + 238, y + 3, full_w - 238, 16, app.font_ui);
    y += 24;

    app.btn_pin = CreateWindowExA(0, "BUTTON", "Pin Cores/Threads...",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        x, y, full_w, 22, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_PIN)), nullptr, nullptr);
    SendMessageA(app.btn_pin, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
    y += 25;

    app.st_pin = add_label("Pin: Auto (Ranked) | Soak: 0-86400s | Ramp: 0-2000ms",
                           x, y, full_w, 15, app.font_ui, IDC_ST_PIN, SS_ENDELLIPSIS);
    y += 17;

    add_label("Verification Log:", x, y, full_w, 15, app.font_bold);
    y += 16;
    app.ed_result = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT",
        "Zeo_Acinuz Path Tracer V2.01 Armed.\r\n"
        "- Strict LCD Cache Ladder: D1 L1D / D2 L2 / D3 L3 / D4 DRAM\r\n"
        "- 2-Way Continuous-Refill Traversal + Vectorized SIMD BSDF\r\n"
        "- Zero-Spike Scalable 8/16/32-Wave Soak (Up to 2,048T)\r\n"
        "- Official Ladder: XTREME-4K..32K & CLASSIC-1080P (D2 L2)\r\n"
        "- Telemetry-Safe Priority (Instant Cancel / Responsive UI)",
        WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL,
        x, y, full_w, 160, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_ED_RESULT)), nullptr, nullptr);
    SendMessageA(app.ed_result, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_mono), TRUE);

    apply_preset_to_ui(app, OfficialPreset::Xtreme4K);
}

void layout_sidebar_result_box(AppState& app, int client_h) {
    if (app.ed_result == nullptr) return;
    RECT rc{};
    GetWindowRect(app.ed_result, &rc);
    POINT pt{rc.left, rc.top};
    ScreenToClient(app.hwnd, &pt);
    const int new_h = std::max<int>(80, client_h - static_cast<int>(pt.y) - 10);
    MoveWindow(app.ed_result, pt.x, pt.y, kSidebarWidth - 24, new_h, TRUE);
}

} // namespace zapt::ui
