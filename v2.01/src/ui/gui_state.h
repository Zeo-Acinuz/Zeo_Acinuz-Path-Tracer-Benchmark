#pragma once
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
#include "contracts/types.h"
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace zapt::ui {

constexpr UINT WM_BENCH_DONE = WM_APP + 1;
constexpr UINT_PTR kTimerIdPreview = 1;
constexpr int kSidebarWidth = 316;
constexpr int kTopBannerHeight = 68;
constexpr int kFooterHeight = 34;

enum ControlId : int {
    IDC_CB_PRESET  = 1000,
    IDC_CB_TMODE   = 1001,
    IDC_CB_RES     = 1002,
    IDC_ED_WIDTH   = 1003,
    IDC_ED_HEIGHT  = 1004,
    IDC_ST_FBMEM   = 1005,
    IDC_ED_CORES   = 1006,
    IDC_ED_THREADS = 1007,
    IDC_CB_ISA     = 1008,
    IDC_CB_BUCKET  = 1009,
    IDC_ED_SPP     = 1010,
    IDC_CB_DETAIL  = 1011,
    IDC_CB_BOUNCE  = 1012,
    IDC_ED_DUR     = 1013,
    IDC_ED_RAMP    = 1014,
    IDC_BTN_PIN    = 1015,
    IDC_ST_PIN     = 1016,
    IDC_BTN_START  = 1017,
    IDC_BTN_BMP    = 1018,
    IDC_BTN_JSON       = 1019,
    IDC_ED_RESULT      = 1020,
    IDC_BTN_VERIFY_ISA = 1021,
    IDC_BTN_COPY       = 1022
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
    HWND ed_duration = nullptr;
    HWND ed_ramp = nullptr;
    HWND btn_pin = nullptr;
    HWND st_pin = nullptr;
    HWND btn_start = nullptr;
    HWND btn_verify_isa = nullptr;
    HWND btn_copy = nullptr;
    HWND btn_bmp = nullptr;
    HWND btn_json = nullptr;
    HWND ed_result = nullptr;
    bool updating_controls = false;
    bool autotest_active = false;
    int autotest_pin_action = 0;
    bool autotest_pin_dlg_ok = false;

    // Optional Manual Affinity Picker state (PinMode::Auto = ranked auto-best default)
    PinMode pin_mode = PinMode::Auto;
    std::vector<uint32_t> pinned_indices;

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
    std::atomic<bool> verify_isa_active{false};
    std::atomic<int64_t> run_start_ns{0};
    std::atomic<uint64_t> run_seq{0};

    std::mutex result_mutex;
    BenchResult last_result{};
    bool has_result = false;
    std::string verify_phase_label;
    std::string custom_report_text;
    std::string status_text = "Official Xtreme 4K locked (4K 512spp D2 128KB L2, 8b). Select Topology and click Start.";
    std::thread worker;
    std::vector<uint8_t> preview_bgra;
};

inline int64_t steady_now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

// gui_controls.cpp
uint32_t read_edit_u32(HWND h_edit, uint32_t fallback);
void set_edit_u32(HWND h_edit, uint32_t value);
void update_fb_mem_label(AppState& app);
void update_pin_status_label(AppState& app);
OfficialPreset get_selected_preset(AppState& app);
void sync_control_locks(AppState& app);
void apply_thread_mode_to_edits(AppState& app, ThreadMode mode);
void apply_preset_to_ui(AppState& app, OfficialPreset p);
void apply_res_preset_to_edits(AppState& app, ResPreset preset);
BenchRequest read_request_from_ui(AppState& app);
std::string format_result_summary(const CpuInfo& cpu, const BenchResult& r);
void create_sidebar_controls(AppState& app, HWND hwnd);
void layout_sidebar_result_box(AppState& app, int client_h);

// gui_affinity_dlg.cpp
bool show_affinity_picker_dialog(AppState& app);

// gui_viewport.cpp
void paint_viewport(AppState& app, HDC hdc, const RECT& client);

// gui_runner.cpp
LRESULT CALLBACK main_wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
void init_gui_resources(AppState& app);
void destroy_gui_resources(AppState& app);
void start_benchmark(AppState& app);
void start_verify_isa(AppState& app);
void copy_report_to_clipboard(AppState& app);
void save_bmp_dialog(AppState& app);
void export_json_dialog(AppState& app);

} // namespace zapt::ui
