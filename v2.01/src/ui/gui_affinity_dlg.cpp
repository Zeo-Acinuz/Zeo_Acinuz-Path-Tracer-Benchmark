#include "ui/gui_state.h"
#include "core/bench_config.h"
#include "core/cpu_topology.h"
#include <algorithm>
#include <cstdio>
#include <set>
#include <string>
#include <vector>

namespace zapt::ui {
namespace {

enum AffinityDlgId : int {
    IDC_AFF_RAD_CORES   = 2001,
    IDC_AFF_RAD_THREADS = 2002,
    IDC_AFF_LIST        = 2003,
    IDC_AFF_BTN_ALL     = 2004,
    IDC_AFF_BTN_CLEAR   = 2005,
    IDC_AFF_BTN_NOSMT   = 2006,
    IDC_AFF_BTN_AUTO    = 2007,
    IDC_AFF_ST_SUMMARY  = 2008,
    IDC_AFF_BTN_OK      = 2009,
    IDC_AFF_BTN_CANCEL  = 2010
};

struct AffinityDlgState {
    AppState* app = nullptr;
    HWND hwnd = nullptr;
    HWND rad_cores = nullptr;
    HWND rad_threads = nullptr;
    HWND lb_items = nullptr;
    HWND st_summary = nullptr;
    PinMode mode = PinMode::Cores;
    bool accepted = false;
    bool reset_to_auto = false;
    bool done = false;
    std::vector<uint32_t> selected_indices;
};

std::string format_core_row(const CpuInfo& cpu, uint32_t core_idx) {
    const PhysicalCore& c = cpu.cores[core_idx];
    std::string lp_list;
    for (size_t i = 0; i < c.slots.size(); ++i) {
        char tmp[16]{};
        if (i > 0u) lp_list.push_back(',');
        std::snprintf(tmp, sizeof(tmp), "%02u", static_cast<unsigned>(c.slots[i].number));
        lp_list += tmp;
    }
    const uint16_t grp = c.slots.empty() ? 0u : c.slots[0].group;
    char l3_buf[24]{};
    if (!c.has_l3) {
        std::snprintf(l3_buf, sizeof(l3_buf), "No-L3(LP-E)");
    } else if (c.l3_bytes > 0u) {
        const double mb = static_cast<double>(c.l3_bytes) / (1024.0 * 1024.0);
        std::snprintf(l3_buf, sizeof(l3_buf), "L3 %.0fMB", mb);
    } else {
        std::snprintf(l3_buf, sizeof(l3_buf), "L3 Shared");
    }
    char tier_buf[24]{};
    if (cpu.is_hybrid) {
        std::snprintf(tier_buf, sizeof(tier_buf), "Eff %u", static_cast<unsigned>(c.efficiency_class));
    } else {
        std::snprintf(tier_buf, sizeof(tier_buf), "Rank %02u", core_idx);
    }
    char row[192]{};
    std::snprintf(row, sizeof(row),
        "C%02u | G%u:LP%-6s (%uT%s) | %-7s | %-11s | NUMA %u",
        core_idx,
        static_cast<unsigned>(grp),
        lp_list.c_str(),
        static_cast<unsigned>(c.slots.size()),
        (c.slots.size() > 1u) ? " SMT" : "    ",
        tier_buf,
        l3_buf,
        static_cast<unsigned>(c.numa_node));
    return std::string(row);
}

std::string format_thread_row(const CpuInfo& cpu, uint32_t logical_idx) {
    const uint32_t core_idx = core_index_for_logical_slot(cpu, logical_idx);
    const PhysicalCore& c = cpu.cores[core_idx];
    uint32_t smt_idx = 0u;
    uint32_t cursor = 0u;
    for (uint32_t i = 0u; i < core_idx; ++i) {
        cursor += static_cast<uint32_t>(cpu.cores[i].slots.size());
    }
    if (logical_idx >= cursor) {
        smt_idx = logical_idx - cursor;
    }
    const ThreadSlot& sl = cpu.all_slots[logical_idx];
    char l3_buf[24]{};
    if (!c.has_l3) {
        std::snprintf(l3_buf, sizeof(l3_buf), "No-L3(LP-E)");
    } else if (c.l3_bytes > 0u) {
        const double mb = static_cast<double>(c.l3_bytes) / (1024.0 * 1024.0);
        std::snprintf(l3_buf, sizeof(l3_buf), "L3 %.0fMB", mb);
    } else {
        std::snprintf(l3_buf, sizeof(l3_buf), "L3 Shared");
    }
    char tier_buf[24]{};
    if (cpu.is_hybrid) {
        std::snprintf(tier_buf, sizeof(tier_buf), "Eff %u", static_cast<unsigned>(c.efficiency_class));
    } else {
        std::snprintf(tier_buf, sizeof(tier_buf), "Rank %02u", core_idx);
    }
    char row[192]{};
    std::snprintf(row, sizeof(row),
        "T%02u | C%02u SMT%u | G%u:LP%02u | %-7s | %-11s | NUMA %u",
        logical_idx,
        core_idx,
        smt_idx,
        static_cast<unsigned>(sl.group),
        static_cast<unsigned>(sl.number),
        tier_buf,
        l3_buf,
        static_cast<unsigned>(sl.numa_node));
    return std::string(row);
}

std::vector<uint32_t> read_listbox_selection(HWND lb) {
    std::vector<uint32_t> out;
    const LRESULT sel_count = SendMessageA(lb, LB_GETSELCOUNT, 0, 0);
    if (sel_count <= 0) return out;
    std::vector<int> raw(static_cast<size_t>(sel_count), 0);
    const LRESULT got = SendMessageA(lb, LB_GETSELITEMS, static_cast<WPARAM>(sel_count),
                                     reinterpret_cast<LPARAM>(raw.data()));
    if (got > 0) {
        out.reserve(static_cast<size_t>(got));
        for (LRESULT i = 0; i < got; ++i) {
            if (raw[static_cast<size_t>(i)] >= 0) {
                out.push_back(static_cast<uint32_t>(raw[static_cast<size_t>(i)]));
            }
        }
    }
    return out;
}

void update_dlg_summary(AffinityDlgState& st) {
    const std::vector<uint32_t> sel = read_listbox_selection(st.lb_items);
    if (sel.empty()) {
        SetWindowTextA(st.st_summary, "Selected: None (Apply will revert to Auto ranked topology)");
        return;
    }
    uint32_t c_used = 1u;
    const std::vector<ThreadSlot> slots =
        build_manual_thread_slots(st.app->cpu, st.mode, sel, c_used);
    const std::string desc = format_pin_summary(st.mode, sel);
    char buf[256]{};
    std::snprintf(buf, sizeof(buf), "Selected: %uC / %uT (%s)",
                  c_used, static_cast<uint32_t>(slots.size()), desc.c_str());
    SetWindowTextA(st.st_summary, buf);
}

void populate_listbox(AffinityDlgState& st, const std::vector<uint32_t>& preselect) {
    SendMessageA(st.lb_items, WM_SETREDRAW, FALSE, 0);
    SendMessageA(st.lb_items, LB_RESETCONTENT, 0, 0);
    const CpuInfo& cpu = st.app->cpu;
    if (st.mode == PinMode::Cores) {
        for (uint32_t c = 0u; c < static_cast<uint32_t>(cpu.cores.size()); ++c) {
            const std::string row = format_core_row(cpu, c);
            SendMessageA(st.lb_items, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(row.c_str()));
        }
    } else {
        for (uint32_t t = 0u; t < static_cast<uint32_t>(cpu.all_slots.size()); ++t) {
            const std::string row = format_thread_row(cpu, t);
            SendMessageA(st.lb_items, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(row.c_str()));
        }
    }
    const LRESULT count = SendMessageA(st.lb_items, LB_GETCOUNT, 0, 0);
    for (uint32_t idx : preselect) {
        if (static_cast<LRESULT>(idx) < count) {
            SendMessageA(st.lb_items, LB_SETSEL, TRUE, static_cast<LPARAM>(idx));
        }
    }
    SendMessageA(st.lb_items, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(st.lb_items, nullptr, TRUE);
    update_dlg_summary(st);
}

void switch_dlg_mode(AffinityDlgState& st, PinMode new_mode) {
    if (new_mode == st.mode) return;
    const std::vector<uint32_t> prev = read_listbox_selection(st.lb_items);
    const CpuInfo& cpu = st.app->cpu;
    std::vector<uint32_t> mapped;
    if (new_mode == PinMode::Threads) {
        // Translate selected cores -> all logical threads on those cores
        std::set<uint32_t> core_set(prev.begin(), prev.end());
        uint32_t t_idx = 0u;
        for (uint32_t c = 0u; c < static_cast<uint32_t>(cpu.cores.size()); ++c) {
            for (size_t s = 0u; s < cpu.cores[c].slots.size(); ++s) {
                if (core_set.count(c) > 0u) mapped.push_back(t_idx);
                ++t_idx;
            }
        }
    } else {
        // Translate selected logical threads -> distinct physical cores
        std::set<uint32_t> core_set;
        for (uint32_t ti : prev) {
            if (ti < cpu.all_slots.size()) {
                core_set.insert(core_index_for_logical_slot(cpu, ti));
            }
        }
        mapped.assign(core_set.begin(), core_set.end());
    }
    st.mode = new_mode;
    SendMessageA(st.rad_cores, BM_SETCHECK, (st.mode == PinMode::Cores) ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageA(st.rad_threads, BM_SETCHECK, (st.mode == PinMode::Threads) ? BST_CHECKED : BST_UNCHECKED, 0);
    populate_listbox(st, mapped);
}

void apply_nosmt_preset(AffinityDlgState& st) {
    const CpuInfo& cpu = st.app->cpu;
    std::vector<uint32_t> primary_threads;
    primary_threads.reserve(cpu.cores.size());
    uint32_t cursor = 0u;
    for (uint32_t c = 0u; c < static_cast<uint32_t>(cpu.cores.size()); ++c) {
        if (!cpu.cores[c].slots.empty()) {
            primary_threads.push_back(cursor);
            cursor += static_cast<uint32_t>(cpu.cores[c].slots.size());
        }
    }
    st.mode = PinMode::Threads;
    SendMessageA(st.rad_cores, BM_SETCHECK, BST_UNCHECKED, 0);
    SendMessageA(st.rad_threads, BM_SETCHECK, BST_CHECKED, 0);
    populate_listbox(st, primary_threads);
}

void draw_listbox_item(AffinityDlgState& st, const DRAWITEMSTRUCT* dis) {
    if (dis == nullptr || dis->itemID == static_cast<UINT>(-1)) return;
    HDC hdc = dis->hDC;
    RECT rc = dis->rcItem;
    const bool selected = (dis->itemState & ODS_SELECTED) != 0u;
    const bool focused  = (dis->itemState & ODS_FOCUS) != 0u;

    const COLORREF bg_col = selected ? RGB(34, 62, 102) : ((dis->itemID % 2u == 0u) ? RGB(20, 23, 30) : RGB(24, 28, 36));
    HBRUSH br_bg = CreateSolidBrush(bg_col);
    FillRect(hdc, &rc, br_bg);
    DeleteObject(br_bg);

    // Crisp checkbox glyph
    RECT cb_rc{rc.left + 6, rc.top + 3, rc.left + 19, rc.bottom - 3};
    HBRUSH br_cb_bg = CreateSolidBrush(selected ? RGB(52, 168, 104) : RGB(34, 39, 50));
    FillRect(hdc, &cb_rc, br_cb_bg);
    DeleteObject(br_cb_bg);
    HBRUSH br_cb_bd = CreateSolidBrush(selected ? RGB(92, 224, 148) : RGB(96, 108, 128));
    FrameRect(hdc, &cb_rc, br_cb_bd);
    DeleteObject(br_cb_bd);

    SetBkMode(hdc, TRANSPARENT);
    HGDIOBJ old_f = SelectObject(hdc, st.app->font_mono);
    if (selected) {
        SetTextColor(hdc, RGB(255, 255, 255));
        DrawTextA(hdc, "X", 1, &cb_rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    char text_buf[256]{};
    const LRESULT len = SendMessageA(dis->hwndItem, LB_GETTEXT, dis->itemID, reinterpret_cast<LPARAM>(text_buf));
    if (len != LB_ERR && len > 0) {
        RECT txt_rc{rc.left + 26, rc.top, rc.right - 6, rc.bottom};
        SetTextColor(hdc, selected ? RGB(244, 249, 255) : RGB(208, 218, 232));
        DrawTextA(hdc, text_buf, static_cast<int>(len), &txt_rc,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    }
    SelectObject(hdc, old_f);

    if (focused) {
        HBRUSH br_foc = CreateSolidBrush(RGB(120, 170, 240));
        FrameRect(hdc, &rc, br_foc);
        DeleteObject(br_foc);
    }
}

LRESULT CALLBACK affinity_dlg_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<AffinityDlgState*>(GetWindowLongPtrA(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_NCCREATE: {
            const auto* cs = reinterpret_cast<const CREATESTRUCTA*>(lParam);
            SetWindowLongPtrA(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return TRUE;
        }
        case WM_CREATE: {
            if (st == nullptr || st->app == nullptr) return -1;
            st->hwnd = hwnd;
            AppState& app = *st->app;
            const int pad = 12;
            const int client_w = 536;
            const int full_w = client_w - pad * 2;
            int y = 10;

            char hdr[256]{};
            std::snprintf(hdr, sizeof(hdr), "%s  (%uC / %uT | NUMA: %u)",
                          app.cpu.brand.c_str(), app.cpu.physical_cores, app.cpu.logical_threads, app.cpu.numa_nodes);
            HWND h_hdr = CreateWindowExA(0, "STATIC", hdr,
                WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX | SS_ENDELLIPSIS,
                pad, y, full_w, 18, hwnd, nullptr, nullptr, nullptr);
            SendMessageA(h_hdr, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_bold), TRUE);
            y += 22;

            st->rad_cores = CreateWindowExA(0, "BUTTON", "Pin Physical Cores (All SMT per Core)",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON | WS_GROUP,
                pad, y, 250, 20, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_AFF_RAD_CORES)), nullptr, nullptr);
            SendMessageA(st->rad_cores, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);

            st->rad_threads = CreateWindowExA(0, "BUTTON", "Pin Logical Threads (Per-Thread / No-SMT)",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON,
                pad + 258, y, full_w - 258, 20, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_AFF_RAD_THREADS)), nullptr, nullptr);
            SendMessageA(st->rad_threads, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);

            SendMessageA(st->rad_cores, BM_SETCHECK, (st->mode == PinMode::Cores) ? BST_CHECKED : BST_UNCHECKED, 0);
            SendMessageA(st->rad_threads, BM_SETCHECK, (st->mode == PinMode::Threads) ? BST_CHECKED : BST_UNCHECKED, 0);
            y += 25;

            HWND h_hint = CreateWindowExA(0, "STATIC",
                "Click rows (or Space) to toggle. Manual pinning switches Preset to Custom (Unofficial).",
                WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
                pad, y, full_w, 16, hwnd, nullptr, nullptr, nullptr);
            SendMessageA(h_hint, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
            y += 20;

            st->lb_items = CreateWindowExA(WS_EX_CLIENTEDGE, "LISTBOX", "",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL |
                LBS_MULTIPLESEL | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | LBS_NOINTEGRALHEIGHT | LBS_NOTIFY,
                pad, y, full_w, 260, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_AFF_LIST)), nullptr, nullptr);
            SendMessageA(st->lb_items, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_mono), TRUE);
            SendMessageA(st->lb_items, LB_SETITEMHEIGHT, 0, 20);
            y += 268;

            const int qb_w = 100;
            const int qb_gap = 8;
            auto make_btn = [&](const char* lbl, int bx, int by, int bw, int bh, int id, DWORD style = BS_PUSHBUTTON) {
                HWND b = CreateWindowExA(0, "BUTTON", lbl, WS_CHILD | WS_VISIBLE | WS_TABSTOP | style,
                                         bx, by, bw, bh, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
                SendMessageA(b, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_ui), TRUE);
                return b;
            };
            make_btn("Select All",       pad + (qb_w + qb_gap) * 0, y, qb_w, 24, IDC_AFF_BTN_ALL);
            make_btn("Clear",            pad + (qb_w + qb_gap) * 1, y, qb_w, 24, IDC_AFF_BTN_CLEAR);
            make_btn("No-SMT",           pad + (qb_w + qb_gap) * 2, y, qb_w, 24, IDC_AFF_BTN_NOSMT);
            make_btn("Use Auto (Reset)", pad + (qb_w + qb_gap) * 3, y, full_w - (qb_w + qb_gap) * 3, 24, IDC_AFF_BTN_AUTO);
            y += 30;

            st->st_summary = CreateWindowExA(0, "STATIC", "Selected: Auto",
                WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX | SS_ENDELLIPSIS,
                pad, y, full_w, 18, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_AFF_ST_SUMMARY)), nullptr, nullptr);
            SendMessageA(st->st_summary, WM_SETFONT, reinterpret_cast<WPARAM>(app.font_bold), TRUE);
            y += 24;

            make_btn("Apply Pin", client_w - pad - 208, y, 100, 28, IDC_AFF_BTN_OK, BS_DEFPUSHBUTTON);
            make_btn("Cancel",    client_w - pad - 100, y, 100, 28, IDC_AFF_BTN_CANCEL);

            populate_listbox(*st, st->selected_indices);
            return 0;
        }
        case WM_MEASUREITEM: {
            auto* mis = reinterpret_cast<MEASUREITEMSTRUCT*>(lParam);
            if (mis != nullptr && mis->CtlID == IDC_AFF_LIST) {
                mis->itemHeight = 20u;
                return TRUE;
            }
            break;
        }
        case WM_DRAWITEM: {
            if (st != nullptr) {
                const auto* dis = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
                if (dis != nullptr && dis->CtlID == IDC_AFF_LIST) {
                    draw_listbox_item(*st, dis);
                    return TRUE;
                }
            }
            break;
        }
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            if (st != nullptr && st->app != nullptr) {
                HDC hdc = reinterpret_cast<HDC>(wParam);
                SetTextColor(hdc, RGB(224, 230, 240));
                SetBkColor(hdc, RGB(28, 31, 39));
                return reinterpret_cast<LRESULT>(st->app->br_sidebar);
            }
            break;
        }
        case WM_CTLCOLORLISTBOX: {
            if (st != nullptr && st->app != nullptr) {
                HDC hdc = reinterpret_cast<HDC>(wParam);
                SetTextColor(hdc, RGB(218, 228, 242));
                SetBkColor(hdc, RGB(20, 23, 30));
                return reinterpret_cast<LRESULT>(st->app->br_edit);
            }
            break;
        }
        case WM_COMMAND: {
            if (st == nullptr) break;
            const int id = LOWORD(wParam);
            const int code = HIWORD(wParam);
            if (id == IDC_AFF_RAD_CORES && code == BN_CLICKED) {
                switch_dlg_mode(*st, PinMode::Cores);
                return 0;
            }
            if (id == IDC_AFF_RAD_THREADS && code == BN_CLICKED) {
                switch_dlg_mode(*st, PinMode::Threads);
                return 0;
            }
            if (id == IDC_AFF_LIST && code == LBN_SELCHANGE) {
                update_dlg_summary(*st);
                return 0;
            }
            if (id == IDC_AFF_BTN_ALL && code == BN_CLICKED) {
                SendMessageA(st->lb_items, LB_SETSEL, TRUE, -1);
                update_dlg_summary(*st);
                return 0;
            }
            if (id == IDC_AFF_BTN_CLEAR && code == BN_CLICKED) {
                SendMessageA(st->lb_items, LB_SETSEL, FALSE, -1);
                update_dlg_summary(*st);
                return 0;
            }
            if (id == IDC_AFF_BTN_NOSMT && code == BN_CLICKED) {
                apply_nosmt_preset(*st);
                return 0;
            }
            if (id == IDC_AFF_BTN_AUTO && code == BN_CLICKED) {
                st->reset_to_auto = true;
                st->accepted = true;
                st->done = true;
                return 0;
            }
            if ((id == IDC_AFF_BTN_OK || id == IDOK) && code == BN_CLICKED) {
                st->selected_indices = read_listbox_selection(st->lb_items);
                st->reset_to_auto = st->selected_indices.empty();
                st->accepted = true;
                st->done = true;
                return 0;
            }
            if ((id == IDC_AFF_BTN_CANCEL || id == IDCANCEL) && code == BN_CLICKED) {
                st->accepted = false;
                st->done = true;
                return 0;
            }
            break;
        }
        case WM_CLOSE: {
            if (st != nullptr) {
                st->accepted = false;
                st->done = true;
            }
            return 0;
        }
        default: break;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

} // namespace

bool show_affinity_picker_dialog(AppState& app) {
    HINSTANCE h_inst = GetModuleHandleA(nullptr);
    static bool s_registered = false;
    const char* kDlgClass = "ZeoAcinuzAffinityPickerV20";
    if (!s_registered) {
        WNDCLASSEXA wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = affinity_dlg_proc;
        wc.hInstance = h_inst;
        wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
        wc.hbrBackground = app.br_sidebar;
        wc.lpszClassName = kDlgClass;
        RegisterClassExA(&wc);
        s_registered = true;
    }

    AffinityDlgState st{};
    st.app = &app;
    if (app.pin_mode == PinMode::Cores || app.pin_mode == PinMode::Threads) {
        st.mode = app.pin_mode;
        st.selected_indices = app.pinned_indices;
    } else {
        st.mode = PinMode::Cores;
        for (uint32_t c = 0u; c < static_cast<uint32_t>(app.cpu.cores.size()); ++c) {
            st.selected_indices.push_back(c);
        }
    }

    const DWORD dlg_style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
    const DWORD dlg_ex = WS_EX_DLGMODALFRAME;
    RECT rc{0, 0, 536, 446};
    AdjustWindowRectEx(&rc, dlg_style, FALSE, dlg_ex);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;

    RECT prc{};
    GetWindowRect(app.hwnd, &prc);
    const int x = std::max(0, static_cast<int>(prc.left) + (static_cast<int>(prc.right - prc.left) - w) / 2);
    const int y = std::max(0, static_cast<int>(prc.top) + (static_cast<int>(prc.bottom - prc.top) - h) / 2);

    HWND dlg = CreateWindowExA(dlg_ex, kDlgClass, "Manual Core / Thread Affinity Picker",
                               dlg_style, x, y, w, h, app.hwnd, nullptr, h_inst, &st);
    if (dlg == nullptr) {
        return false;
    }

    EnableWindow(app.hwnd, FALSE);
    ShowWindow(dlg, SW_SHOW);
    UpdateWindow(dlg);
    SetFocus(st.lb_items);

    if (app.autotest_active) {
        bool dlg_ok = (st.rad_cores != nullptr && IsWindow(st.rad_cores) &&
                       st.rad_threads != nullptr && IsWindow(st.rad_threads) &&
                       st.lb_items != nullptr && IsWindow(st.lb_items) &&
                       st.st_summary != nullptr && IsWindow(st.st_summary));
        // Exercise Select All, Clear, No-SMT, and Cores/Threads radio switches on the live dialog
        SendMessageA(dlg, WM_COMMAND, MAKEWPARAM(IDC_AFF_RAD_CORES, BN_CLICKED), reinterpret_cast<LPARAM>(st.rad_cores));
        SendMessageA(dlg, WM_COMMAND, MAKEWPARAM(IDC_AFF_BTN_ALL, BN_CLICKED), 0);
        if (static_cast<size_t>(SendMessageA(st.lb_items, LB_GETSELCOUNT, 0, 0)) != app.cpu.cores.size()) dlg_ok = false;

        SendMessageA(dlg, WM_COMMAND, MAKEWPARAM(IDC_AFF_BTN_CLEAR, BN_CLICKED), 0);
        if (SendMessageA(st.lb_items, LB_GETSELCOUNT, 0, 0) != 0) dlg_ok = false;

        SendMessageA(dlg, WM_COMMAND, MAKEWPARAM(IDC_AFF_BTN_NOSMT, BN_CLICKED), 0);
        if (st.mode != PinMode::Threads ||
            static_cast<size_t>(SendMessageA(st.lb_items, LB_GETSELCOUNT, 0, 0)) != app.cpu.cores.size()) dlg_ok = false;

        SendMessageA(dlg, WM_COMMAND, MAKEWPARAM(IDC_AFF_RAD_CORES, BN_CLICKED), reinterpret_cast<LPARAM>(st.rad_cores));
        if (st.mode != PinMode::Cores) dlg_ok = false;

        SendMessageA(dlg, WM_COMMAND, MAKEWPARAM(IDC_AFF_RAD_THREADS, BN_CLICKED), reinterpret_cast<LPARAM>(st.rad_threads));
        if (st.mode != PinMode::Threads) dlg_ok = false;

        if (app.autotest_pin_action == 0) {
            SendMessageA(dlg, WM_COMMAND, MAKEWPARAM(IDC_AFF_RAD_CORES, BN_CLICKED), reinterpret_cast<LPARAM>(st.rad_cores));
            SendMessageA(dlg, WM_COMMAND, MAKEWPARAM(IDC_AFF_BTN_CLEAR, BN_CLICKED), 0);
            SendMessageA(st.lb_items, LB_SETSEL, TRUE, 0);
            SendMessageA(dlg, WM_COMMAND, MAKEWPARAM(IDC_AFF_LIST, LBN_SELCHANGE), reinterpret_cast<LPARAM>(st.lb_items));
            SendMessageA(dlg, WM_COMMAND, MAKEWPARAM(IDC_AFF_BTN_OK, BN_CLICKED), 0);
        } else if (app.autotest_pin_action == 1) {
            SendMessageA(dlg, WM_COMMAND, MAKEWPARAM(IDC_AFF_RAD_THREADS, BN_CLICKED), reinterpret_cast<LPARAM>(st.rad_threads));
            SendMessageA(dlg, WM_COMMAND, MAKEWPARAM(IDC_AFF_BTN_CLEAR, BN_CLICKED), 0);
            SendMessageA(st.lb_items, LB_SETSEL, TRUE, 0);
            SendMessageA(dlg, WM_COMMAND, MAKEWPARAM(IDC_AFF_LIST, LBN_SELCHANGE), reinterpret_cast<LPARAM>(st.lb_items));
            SendMessageA(dlg, WM_COMMAND, MAKEWPARAM(IDC_AFF_BTN_OK, BN_CLICKED), 0);
        } else if (app.autotest_pin_action == 2) {
            SendMessageA(dlg, WM_COMMAND, MAKEWPARAM(IDC_AFF_BTN_AUTO, BN_CLICKED), 0);
        } else {
            SendMessageA(dlg, WM_COMMAND, MAKEWPARAM(IDC_AFF_BTN_CANCEL, BN_CLICKED), 0);
        }
        app.autotest_pin_dlg_ok = dlg_ok && st.done;
    }

    MSG msg{};
    while (!st.done) {
        const BOOL gm = GetMessageA(&msg, nullptr, 0, 0);
        if (gm == 0) {
            // Preserve WM_QUIT for the outer application loop
            st.accepted = false;
            st.done = true;
            PostQuitMessage(static_cast<int>(msg.wParam));
            break;
        }
        if (gm < 0) {
            st.accepted = false;
            st.done = true;
            break;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            st.accepted = false;
            st.done = true;
            break;
        }
        if (!IsDialogMessageA(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
    }

    EnableWindow(app.hwnd, TRUE);
    SetForegroundWindow(app.hwnd);
    DestroyWindow(dlg);

    if (!st.accepted) {
        return false;
    }
    if (st.reset_to_auto || st.selected_indices.empty()) {
        app.pin_mode = PinMode::Auto;
        app.pinned_indices.clear();
    } else {
        app.pin_mode = st.mode;
        app.pinned_indices = std::move(st.selected_indices);
    }
    return true;
}

} // namespace zapt::ui
