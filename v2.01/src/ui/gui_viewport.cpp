#include "ui/gui_state.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

namespace zapt::ui {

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

    // Top Verification & Score Banner (always visible in uncropped desktop screenshots)
    COLORREF banner_bg = RGB(24, 30, 42);
    COLORREF accent_col = RGB(90, 145, 220);
    std::string score_str = "READY";
    std::string mrays_str;
    std::string badge_str = "OFFICIAL VERIFIED MODE ARMED";
    std::string meta_str = app.cpu.brand + " | " + app.cpu.guard.env_summary;
    {
        std::lock_guard<std::mutex> lk(app.result_mutex);
        if (app.running.load()) {
            if (app.cancel_flag.load()) {
                banner_bg = RGB(52, 24, 24);
                accent_col = RGB(236, 98, 92);
                score_str = "CANCELLING...";
                badge_str = "STOPPING WORKER THREADS";
            } else {
                banner_bg = RGB(36, 30, 18);
                accent_col = RGB(240, 168, 36);
                score_str = app.verify_isa_active.load() ? "VERIFYING..." : "RUNNING...";
                if (app.verify_isa_active.load()) {
                    badge_str = app.phase_pre_or_post.load() ? "MULTI-ISA PARITY VERIFY" : "MULTI-ISA PARITY SWEEP";
                } else {
                    badge_str = app.phase_pre_or_post.load() ? "SENTINEL / VERIFY PHASE" : "QPC TIMED RENDER ACTIVE";
                }
            }
        } else if (app.has_result && !app.last_result.cancelled) {
            const BenchResult& r = app.last_result;
            char sbuf[128]{};
            char mbuf[320]{};
            char rbuf[64]{};
            if (r.official_status == OfficialStatus::VerifiedOfficial) {
                banner_bg = RGB(16, 46, 30);
                accent_col = RGB(52, 210, 120);
                std::snprintf(sbuf, sizeof(sbuf), "%u pts", r.score_pts);
                std::snprintf(rbuf, sizeof(rbuf), "%.2f MRays/s", r.primary_mrays_s);
                badge_str = "OFFICIAL [VERIFIED]";
            } else if (r.official_status == OfficialStatus::CustomDiagnostic) {
                banner_bg = RGB(48, 36, 14);
                accent_col = RGB(236, 174, 42);
                std::snprintf(sbuf, sizeof(sbuf), "%u pts", r.score_pts);
                std::snprintf(rbuf, sizeof(rbuf), "%.2f MRays/s", r.primary_mrays_s);
                badge_str = "CUSTOM / DIAGNOSTIC (UNOFFICIAL)";
            } else {
                banner_bg = RGB(58, 18, 22);
                accent_col = RGB(235, 68, 76);
                std::snprintf(sbuf, sizeof(sbuf), "INVALID");
                badge_str = r.status_badge;
            }
            score_str = sbuf;
            mrays_str = rbuf;
            if (r.pin_mode != PinMode::Auto && !r.pin_summary.empty()) {
                std::snprintf(mbuf, sizeof(mbuf),
                    "%s | %.2f MRays/s | %.2fs QPC | %uC/%uT [%s] %s | Spot %u/%u | SHA %.10s",
                    r.preset_code.c_str(), r.primary_mrays_s, r.render_ms / 1000.0,
                    r.cores_used, r.threads_used,
                    r.pin_summary.c_str(), r.isa_name.c_str(),
                    r.verify.spot.pixels_checked - r.verify.spot.pixels_mismatched,
                    r.verify.spot.pixels_checked,
                    r.frame_sha256.c_str());
            } else {
                std::snprintf(mbuf, sizeof(mbuf),
                    "%s | %.2f MRays/s | %.2fs QPC | %uC/%uT %s | Spot %u/%u | SHA %.12s",
                    r.preset_code.c_str(), r.primary_mrays_s, r.render_ms / 1000.0,
                    r.cores_used, r.threads_used, r.isa_name.c_str(),
                    r.verify.spot.pixels_checked - r.verify.spot.pixels_mismatched,
                    r.verify.spot.pixels_checked,
                    r.frame_sha256.c_str());
            }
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
    SIZE score_ext{};
    GetTextExtentPoint32A(mem_dc, score_str.c_str(), static_cast<int>(score_str.size()), &score_ext);
    const int score_right = std::min(rp_w - 12, std::max(130, 14 + static_cast<int>(score_ext.cx) + 8));
    RECT score_rc{14, 6, score_right, 38};
    DrawTextA(mem_dc, score_str.c_str(), -1, &score_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    SelectObject(mem_dc, app.font_bold);
    int badge_left = score_right + 4;
    if (!mrays_str.empty()) {
        SIZE mr_ext{};
        GetTextExtentPoint32A(mem_dc, mrays_str.c_str(), static_cast<int>(mrays_str.size()), &mr_ext);
        const int mr_right = std::min(rp_w - 140, score_right + 6 + static_cast<int>(mr_ext.cx) + 8);
        if (mr_right > score_right + 40) {
            SetTextColor(mem_dc, RGB(148, 214, 255));
            RECT mr_rc{score_right + 6, 13, mr_right, 36};
            DrawTextA(mem_dc, mrays_str.c_str(), -1, &mr_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            badge_left = mr_right + 6;
        }
    }
    SetTextColor(mem_dc, accent_col);
    RECT badge_rc{badge_left, 8, rp_w - 12, 34};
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
                    if (std::atomic_ref<uint8_t>(app.bucket_states[i]).load(std::memory_order_relaxed) == 1u) {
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
        const char* kSplashText =
            "Zeo_Acinuz Path Tracer Benchmark V2.01 - Strict-LCD Cache Ladder + 2-Way Continuous-Refill\n\n"
            "Powers-of-2 Official Ladder (D2 582 Tris, 128 KB L2 LCD, 8 Bounces):\n"
            "XTREME-4K @ 512 (Locked Golden SHA) | 8K @ 1024 | 16K @ 2048 | 32K @ 4096\n"
            "CLASSIC-1080P @ 16 spp D2 6b (Locked Canonical Golden SHA)\n"
            "Single-Shot QPC + Golden Sentinel + 64-px Scalar Spot-Verify | Up to 2,048T";
        old_f = SelectObject(mem_dc, app.font_bold);
        RECT calc_rc = empty_rc;
        const int txt_h = DrawTextA(mem_dc, kSplashText, -1, &calc_rc, DT_CALCRECT | DT_CENTER | DT_NOPREFIX);
        RECT draw_rc = empty_rc;
        const int box_h = static_cast<int>(empty_rc.bottom - empty_rc.top);
        if (txt_h > 0 && txt_h < box_h) {
            draw_rc.top = empty_rc.top + (box_h - txt_h) / 2;
        }
        DrawTextA(mem_dc, kSplashText, -1, &draw_rc, DT_CENTER | DT_NOPREFIX);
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
        if (app.cancel_flag.load() || app.phase_pre_or_post.load()) {
            std::lock_guard<std::mutex> lk(app.result_mutex);
            status_copy = app.status_text;
        } else {
            const uint32_t done = app.completed_buckets.load(std::memory_order_relaxed);
            const uint32_t dur_s = app.active_duration_sec.load(std::memory_order_relaxed);
            const uint32_t pass_n = app.current_pass.load(std::memory_order_relaxed);
            const uint32_t sha_diff = app.live_sha_mismatches.load(std::memory_order_relaxed);
            const int64_t start_ns = app.run_start_ns.load(std::memory_order_acquire);
            const double elapsed_s = std::max(0.0, static_cast<double>(steady_now_ns() - start_ns) / 1.0e9);
            const double tile_pct = (total_buckets > 0u)
                ? std::clamp(static_cast<double>(done) / static_cast<double>(total_buckets), 0.0, 1.0)
                : 0.0;
            if (dur_s > 0u) {
                progress = std::clamp(elapsed_s / static_cast<double>(dur_s), 0.0, 1.0);
                char st[256]{};
                if (sha_diff > 0u) {
                    std::snprintf(st, sizeof(st), "Soak Pass %u | %.1fs / %us (%.0f%% tile) | SHA DIFF: %u!",
                                  pass_n, elapsed_s, dur_s, tile_pct * 100.0, sha_diff);
                } else {
                    std::snprintf(st, sizeof(st), "Soak Pass %u | %.1fs / %us (%.0f%% tile) | SHA OK",
                                  pass_n, elapsed_s, dur_s, tile_pct * 100.0);
                }
                status_copy = st;
            } else {
                progress = tile_pct;
                char st[256]{};
                const double eta_s = (tile_pct > 0.01) ? (elapsed_s * (1.0 - tile_pct) / tile_pct) : 0.0;
                if (app.verify_isa_active.load()) {
                    std::string vlbl;
                    {
                        std::lock_guard<std::mutex> lk(app.result_mutex);
                        vlbl = app.verify_phase_label;
                    }
                    std::snprintf(st, sizeof(st),
                        "%s | %.1f%% (%u/%u) | %.1fs elapsed (ETA %.0fs)",
                        vlbl.empty() ? "ISA Parity" : vlbl.c_str(),
                        progress * 100.0, done, total_buckets, elapsed_s, eta_s);
                } else {
                    std::snprintf(st, sizeof(st),
                        "Rendering %ux%u | %.1f%% (%u/%u) | %.1fs elapsed (ETA %.0fs)",
                        fb_w, fb_h, progress * 100.0, done, total_buckets, elapsed_s, eta_s);
                }
                status_copy = st;
            }
        }
    } else {
        std::lock_guard<std::mutex> lk(app.result_mutex);
        progress = (app.has_result && !app.last_result.cancelled) ? 1.0 : 0.0;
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

} // namespace zapt::ui
