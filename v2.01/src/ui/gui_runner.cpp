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
#include <cstring>
#include <exception>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace zapt::ui {

namespace {

bool confirm_memory_budget(AppState& app, const BenchRequest& req, uint64_t fb_bytes) {
    if (app.autotest_active) return true;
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
            if (MessageBoxA(app.hwnd, msg, "Zeo_Acinuz Path Tracer V2.01 Memory Warning", MB_YESNO | MB_ICONWARNING) != IDYES) {
                return false;
            }
        }
    }
    return true;
}

} // namespace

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
    if (!confirm_memory_budget(app, req, fb_bytes)) {
        return;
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
        MessageBoxA(app.hwnd, "Failed to allocate framebuffer memory.", "Zeo_Acinuz Path Tracer V2.01 OOM", MB_OK | MB_ICONERROR);
        return;
    }

    app.completed_buckets.store(0u);
    app.current_pass.store(1u);
    app.active_duration_sec.store(req.duration_sec);
    app.live_sha_mismatches.store(0u);
    app.cancel_flag.store(false);
    const uint64_t this_run = app.run_seq.fetch_add(1u, std::memory_order_acq_rel) + 1u;
    app.verify_isa_active.store(false, std::memory_order_release);
    app.phase_pre_or_post.store(true);
    app.running.store(true);
    app.run_start_ns.store(steady_now_ns(), std::memory_order_release);
    {
        std::lock_guard<std::mutex> lk(app.result_mutex);
        app.custom_report_text.clear();
        app.verify_phase_label.clear();
        char st[256]{};
        std::snprintf(st, sizeof(st), "Running Golden Sentinel + building Detail %u SAH BVH...", req.cfg.scene_detail);
        app.status_text = st;
    }
    sync_control_locks(app);
    SetTimer(app.hwnd, kTimerIdPreview, 125u, nullptr);
    InvalidateRect(app.hwnd, nullptr, FALSE);

    try {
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
        app.last_result = BenchResult{};
        app.last_result.cancelled = true;
        app.has_result = false;
        app.status_text = std::string("Out of Memory / Engine Error: ") + e.what();
        app.custom_report_text = app.status_text;
      } catch (...) {
        std::lock_guard<std::mutex> lk(app.result_mutex);
        app.last_result = BenchResult{};
        app.last_result.cancelled = true;
        app.has_result = false;
        app.status_text = "Out of Memory / Engine Error (allocation failed).";
        app.custom_report_text = app.status_text;
      }
      app.running.store(false, std::memory_order_release);
      PostMessageA(app.hwnd, WM_BENCH_DONE, static_cast<WPARAM>(this_run), 0);
    });
    } catch (...) {
        KillTimer(app.hwnd, kTimerIdPreview);
        app.phase_pre_or_post.store(false, std::memory_order_release);
        app.running.store(false, std::memory_order_release);
        {
            std::lock_guard<std::mutex> lk(app.result_mutex);
            app.last_result = BenchResult{};
            app.last_result.cancelled = true;
            app.has_result = false;
            app.status_text = "Engine Error: Failed to spawn benchmark worker thread.";
        }
        sync_control_locks(app);
        InvalidateRect(app.hwnd, nullptr, FALSE);
    }
}

void start_verify_isa(AppState& app) {
    if (app.running.load()) return;
    if (app.worker.joinable()) app.worker.join();

    BenchRequest req = read_request_from_ui(app);
    req.duration_sec = 0u;

    // Guard against accidentally launching a 4-ISA sweep on a multi-billion-sample 4K..32K preset
    const uint64_t total_primary_samples =
        static_cast<uint64_t>(req.cfg.width) * static_cast<uint64_t>(req.cfg.height) * static_cast<uint64_t>(req.cfg.spp);
    if (!app.autotest_active && total_primary_samples > 1000000000ull) {
        char qmsg[384]{};
        std::snprintf(qmsg, sizeof(qmsg),
            "Active workload (%s: %ux%u @ %u spp) will render across ALL supported ISAs.\n\n"
            "Click YES to run fast CLASSIC-1080P (1080p @ 16 spp, D2, 6b - Golden SHA).\n"
            "Click NO to verify the active %ux%u @ %u spp workload across all ISAs.\n"
            "Click CANCEL to abort.",
            official_preset_code(req.official_preset),
            req.cfg.width, req.cfg.height, req.cfg.spp,
            req.cfg.width, req.cfg.height, req.cfg.spp);
        const int choice = MessageBoxA(app.hwnd, qmsg, "Zeo_Acinuz Path Tracer V2.01 - Verify All ISAs",
                                       MB_YESNOCANCEL | MB_ICONQUESTION);
        if (choice == IDCANCEL) return;
        if (choice == IDYES) {
            req.official_preset = OfficialPreset::Classic1080p;
            apply_official_preset(req, app.cpu);
            sanitize_request(req, app.cpu);
        }
    }

    const uint64_t fb_bytes = estimate_framebuffer_bytes(req.cfg.width, req.cfg.height);
    if (!confirm_memory_budget(app, req, fb_bytes)) {
        return;
    }

    uint32_t cores_used = 1u;
    std::vector<ThreadSlot> slots = resolve_thread_slots(app.cpu, req, cores_used);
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
        MessageBoxA(app.hwnd, "Failed to allocate framebuffer memory.", "Zeo_Acinuz Path Tracer V2.01 OOM", MB_OK | MB_ICONERROR);
        return;
    }

    app.completed_buckets.store(0u);
    app.current_pass.store(1u);
    app.active_duration_sec.store(0u);
    app.live_sha_mismatches.store(0u);
    app.cancel_flag.store(false);
    const uint64_t this_run = app.run_seq.fetch_add(1u, std::memory_order_acq_rel) + 1u;
    app.verify_isa_active.store(true, std::memory_order_release);
    app.phase_pre_or_post.store(true, std::memory_order_release);
    app.running.store(true, std::memory_order_release);
    app.run_start_ns.store(steady_now_ns(), std::memory_order_release);
    {
        std::lock_guard<std::mutex> lk(app.result_mutex);
        app.custom_report_text.clear();
        app.verify_phase_label = "Building scene";
        char st[256]{};
        std::snprintf(st, sizeof(st), "Building Detail %u SAH BVH for Multi-ISA Parity Suite...", req.cfg.scene_detail);
        app.status_text = st;
    }
    sync_control_locks(app);
    SetTimer(app.hwnd, kTimerIdPreview, 125u, nullptr);
    InvalidateRect(app.hwnd, nullptr, FALSE);

    try {
      app.worker = std::thread([&app, this_run, req, cores_used, bucket_size, slots = std::move(slots)]() {
      try {
        double gen_ms = 0.0;
        double bvh_ms = 0.0;
        Scene scene{};
        if (!app.cancel_flag.load()) {
            scene = generate_benchmark_geometry(req.cfg.scene_detail, gen_ms);
        }
        if (!app.cancel_flag.load()) {
            build_scene_bvh(scene, bvh_ms);
        }

        std::vector<IsaPath> paths;
        paths.push_back(IsaPath::Scalar);
        if (app.cpu.has_sse42)  paths.push_back(IsaPath::SSE42);
        if (app.cpu.has_avx2)   paths.push_back(IsaPath::AVX2);
        if (app.cpu.has_avx512) paths.push_back(IsaPath::AVX512);
        if (app.cpu.has_neon)   paths.push_back(IsaPath::NEON);
        if (app.cpu.has_sve)    paths.push_back(IsaPath::SVE);

        std::ostringstream os;
        os << "=== Multi-ISA 0-Byte Parity Suite ===\r\n";
        os << "Preset  : " << official_preset_code(req.official_preset)
           << " (" << req.cfg.width << "x" << req.cfg.height
           << " @ " << req.cfg.spp << " spp, D" << req.cfg.scene_detail
           << ", " << req.cfg.max_bounces << "b)\r\n";
        os << "Topo    : " << cores_used << "C/" << slots.size() << "T"
           << " (" << format_pin_summary(req.pin_mode, req.pinned_indices) << ")"
           << " | " << bucket_size << "x" << bucket_size << " bkt\r\n\r\n";

        std::string ref_sha;
        double scalar_ms = 0.0;
        bool all_passed = true;
        bool cancelled = app.cancel_flag.load();
        BenchResult best_res{};
        bool have_any = false;

        for (size_t idx = 0u; idx < paths.size() && !cancelled; ++idx) {
            const IsaPath isa = paths[idx];
            app.completed_buckets.store(0u, std::memory_order_release);
            app.phase_pre_or_post.store(true, std::memory_order_release);
            {
                std::lock_guard<std::mutex> lk(app.result_mutex);
                char vlbl[96]{};
                std::snprintf(vlbl, sizeof(vlbl), "Parity [%zu/%zu] %s",
                              idx + 1u, paths.size(), isa_path_name(isa));
                app.verify_phase_label = vlbl;
                app.status_text = std::string(vlbl) + " - Running Golden Sentinel...";
            }

            std::string sent_sha;
            double sent_ms = 0.0;
            const bool sent_ok = run_golden_sentinel(isa, sent_sha, sent_ms);
            if (app.cancel_flag.load()) { cancelled = true; break; }

            app.run_start_ns.store(steady_now_ns(), std::memory_order_release);
            app.phase_pre_or_post.store(false, std::memory_order_release);

            const BucketRenderStats st = render_tiled_mt(
                scene, req.cfg, isa, slots, app.rgb24,
                &app.completed_buckets, &app.bucket_states, &app.cancel_flag, bucket_size);
            if (app.cancel_flag.load()) { cancelled = true; break; }

            app.phase_pre_or_post.store(true, std::memory_order_release);
            {
                std::lock_guard<std::mutex> lk(app.result_mutex);
                app.status_text = app.verify_phase_label + " - Spot-Verify & SHA-256...";
            }
            const SpotVerifyStats spot = spot_verify_framebuffer(scene, req.cfg, app.rgb24, 8u);
            const bool dbg_post = check_debugger_live();

            BenchResult res = finalize_bench_result(
                app.cpu, req, isa, cores_used, bucket_size, scene, gen_ms, bvh_ms, st,
                app.rgb24, false, sent_ok, sent_sha, sent_ms, spot, dbg_post);

            if (isa == IsaPath::Scalar) {
                ref_sha = res.frame_sha256;
                scalar_ms = res.render_ms;
            }
            const bool sha_match = (res.frame_sha256 == ref_sha);
            const bool ok = sha_match && sent_ok && spot.passed && st.all_tiles_completed;
            if (!ok) all_passed = false;
            const double sp = (res.render_ms > 0.0 && scalar_ms > 0.0) ? (scalar_ms / res.render_ms) : 0.0;

            char row[220]{};
            std::snprintf(row, sizeof(row),
                "%-7s | %8.2f ms | %4.2fx | %6u pts | %5.2f MR/s | %s\r\n",
                isa_path_name(isa), res.render_ms, sp, res.score_pts, res.primary_mrays_s,
                ok ? "SHA-MATCH" : (sha_match ? "GUARD-FAIL!" : "SHA-DIFF!"));
            os << row;
            best_res = std::move(res);
            have_any = true;
        }

        if (cancelled) {
            os << "\r\n[CANCELLED BY USER]";
            best_res.cancelled = true;
            best_res.valid_score = false;
            best_res.official_status = OfficialStatus::InvalidCorrupted;
            best_res.status_badge = "CANCELLED";
        } else {
            char gh[64]{};
            std::snprintf(gh, sizeof(gh), "0x%016llx", static_cast<unsigned long long>(scene.geometry_hash));
            os << "\r\nGeomHash: " << gh << "\r\n";
            os << "FrameSHA: " << ref_sha << "\r\n";
            const char* expected = expected_full_frame_sha256(
                req.cfg.width, req.cfg.height, req.cfg.spp, req.cfg.max_bounces, req.cfg.scene_detail);
            if (expected != nullptr) {
                const bool golden_ok = (ref_sha == expected);
                if (!golden_ok) all_passed = false;
                os << "Golden  : " << (golden_ok ? "EXACT 0-BYTE MATCH" : "MISMATCH!") << "\r\n";
            }
            os << "Verdict : " << (all_passed ? "PASS (ALL ISAs 0-BYTE IDENTICAL)" : "FAILED") << "\r\n";
            os << "Guard   : " << app.cpu.guard.env_summary << "\r\n";
            os << "ExeSHA  : " << app.cpu.guard.exe_sha256;
            if (!all_passed) {
                best_res.valid_score = false;
                best_res.score_pts = 0u;
                best_res.official_status = OfficialStatus::InvalidCorrupted;
                best_res.status_badge = "ISA PARITY FAILED";
            }
        }

        {
            std::lock_guard<std::mutex> lk(app.result_mutex);
            if (cancelled) {
                app.last_result = BenchResult{};
                app.last_result.cancelled = true;
                app.last_result.valid_score = false;
                app.last_result.official_status = OfficialStatus::InvalidCorrupted;
                app.last_result.status_badge = "CANCELLED";
                app.has_result = false;
            } else if (have_any) {
                app.last_result = std::move(best_res);
                app.has_result = true;
            } else {
                app.last_result = BenchResult{};
                app.last_result.cancelled = true;
                app.has_result = false;
            }
            app.custom_report_text = os.str();
            app.verify_phase_label.clear();
            if (cancelled) {
                app.status_text = "Multi-ISA Parity Suite cancelled.";
            } else if (all_passed) {
                char st[256]{};
                std::snprintf(st, sizeof(st),
                    "ISA PARITY PASS (%zu ISAs 0-byte match) | Best %s: %u pts (%.2f MRays/s)",
                    paths.size(),
                    have_any ? app.last_result.isa_name.c_str() : "N/A",
                    have_any ? app.last_result.score_pts : 0u,
                    have_any ? app.last_result.primary_mrays_s : 0.0);
                app.status_text = st;
            } else {
                app.status_text = "ISA PARITY FAILED: Check Verification Log for details.";
            }
        }
      } catch (const std::exception& e) {
        std::lock_guard<std::mutex> lk(app.result_mutex);
        app.last_result = BenchResult{};
        app.last_result.cancelled = true;
        app.last_result.valid_score = false;
        app.last_result.official_status = OfficialStatus::InvalidCorrupted;
        app.has_result = false;
        app.verify_phase_label.clear();
        app.status_text = std::string("ISA Parity Error / Out of Memory: ") + e.what();
        app.custom_report_text = app.status_text;
      } catch (...) {
        std::lock_guard<std::mutex> lk(app.result_mutex);
        app.last_result = BenchResult{};
        app.last_result.cancelled = true;
        app.last_result.valid_score = false;
        app.last_result.official_status = OfficialStatus::InvalidCorrupted;
        app.has_result = false;
        app.verify_phase_label.clear();
        app.status_text = "ISA Parity Error / Out of Memory (allocation failed).";
        app.custom_report_text = app.status_text;
      }
      app.verify_isa_active.store(false, std::memory_order_release);
      app.running.store(false, std::memory_order_release);
      PostMessageA(app.hwnd, WM_BENCH_DONE, static_cast<WPARAM>(this_run), 0);
    });
    } catch (...) {
        KillTimer(app.hwnd, kTimerIdPreview);
        app.verify_isa_active.store(false, std::memory_order_release);
        app.phase_pre_or_post.store(false, std::memory_order_release);
        app.running.store(false, std::memory_order_release);
        {
            std::lock_guard<std::mutex> lk(app.result_mutex);
            app.last_result = BenchResult{};
            app.last_result.cancelled = true;
            app.has_result = false;
            app.verify_phase_label.clear();
            app.status_text = "ISA Parity Error: Failed to spawn worker thread.";
        }
        sync_control_locks(app);
        InvalidateRect(app.hwnd, nullptr, FALSE);
    }
}

void copy_report_to_clipboard(AppState& app) {
    if (app.ed_result == nullptr) return;
    const int len = GetWindowTextLengthA(app.ed_result);
    if (len <= 0) return;

    std::string text(static_cast<size_t>(len) + 1u, '\0');
    const int copied = GetWindowTextA(app.ed_result, text.data(), len + 1);
    if (copied <= 0) return;
    text.resize(static_cast<size_t>(copied));

    bool ok = false;
    bool opened = false;
    for (int attempt = 0; attempt < 5; ++attempt) {
        if (OpenClipboard(app.hwnd) != FALSE) {
            opened = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    if (opened) {
        if (EmptyClipboard() != FALSE) {
            HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, text.size() + 1u);
            if (hmem != nullptr) {
                void* dst = GlobalLock(hmem);
                if (dst != nullptr) {
                    std::memcpy(dst, text.c_str(), text.size() + 1u);
                    GlobalUnlock(hmem);
                    if (SetClipboardData(CF_TEXT, hmem) != nullptr) {
                        ok = true; // OS now owns hmem
                    } else {
                        GlobalFree(hmem);
                    }
                } else {
                    GlobalFree(hmem);
                }
            }
        }
        CloseClipboard();
    }
    {
        std::lock_guard<std::mutex> lk(app.result_mutex);
        app.status_text = ok
            ? "Copied Verification Log to clipboard."
            : "Clipboard busy - could not copy Verification Log.";
    }
    InvalidateRect(app.hwnd, nullptr, FALSE);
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
            mmi->ptMinTrackSize.y = 608;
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
            if (id == IDC_BTN_START      && code == BN_CLICKED) { start_benchmark(*app); return 0; }
            if (id == IDC_BTN_VERIFY_ISA && code == BN_CLICKED) { start_verify_isa(*app); return 0; }
            if (id == IDC_BTN_COPY       && code == BN_CLICKED) { copy_report_to_clipboard(*app); return 0; }
            if (id == IDC_BTN_BMP        && code == BN_CLICKED) { save_bmp_dialog(*app); return 0; }
            if (id == IDC_BTN_JSON       && code == BN_CLICKED) { export_json_dialog(*app); return 0; }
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
                    if (!app->custom_report_text.empty()) {
                        summary = app->custom_report_text;
                    } else {
                        summary = format_result_summary(app->cpu, app->last_result);
                    }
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

void init_gui_resources(AppState& app) {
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
}

void destroy_gui_resources(AppState& app) {
    if (app.worker.joinable()) {
        app.cancel_flag.store(true);
        app.worker.join();
    }
    if (app.font_ui)    { DeleteObject(app.font_ui);    app.font_ui = nullptr; }
    if (app.font_bold)  { DeleteObject(app.font_bold);  app.font_bold = nullptr; }
    if (app.font_score) { DeleteObject(app.font_score); app.font_score = nullptr; }
    if (app.font_mono)  { DeleteObject(app.font_mono);  app.font_mono = nullptr; }
    if (app.br_sidebar) { DeleteObject(app.br_sidebar); app.br_sidebar = nullptr; }
    if (app.br_edit)    { DeleteObject(app.br_edit);    app.br_edit = nullptr; }
}

} // namespace zapt::ui

namespace zapt {

int run_gui(const CpuInfo& cpu) {
    // Keep Win32 UI message pump responsive above BELOW_NORMAL worker threads
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    ui::AppState app{};
    app.cpu = cpu;
    ui::init_gui_resources(app);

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
    const int init_h = 648;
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

    ui::destroy_gui_resources(app);
    return 0;
}

} // namespace zapt
