#pragma once
#include "article.h"
#include "navigation.h"
#include "reader.h"
#include "loader.h"
#include "script.h"
#include "video.h"
#include "wheel_input.h"
#include <commctrl.h>
#include <array>
#include <memory>
#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace sbl {
using Path = std::filesystem::path;
using Text = std::wstring;

enum Command : int {
    Address = 101, NewTab, CloseTab, Back, Forward, Refresh, ReadPage, Bookmark, Menu,
    Go, FocusAddress, NextTab, PrevTab, ShowBookmarks, ShowHistory, OpenFile, SavePage,
    ZoomIn, ZoomOut, ZoomReset, Theme, Fullscreen, Reopen, ClearHistory, PrintPage,
    ShowTabs, FocusPage, Cancel, OpenMenu, MoreTabs, BlockSite, ConvertImage, ClearSiteData,
    FirstTab = 200, TabBase = 1000
};
constexpr UINT CloseById = WM_APP + 1;
constexpr UINT ViewportChanged = WM_APP + 3;
constexpr UINT_PTR SleepTimer = 1;
constexpr ULONGLONG idle_delay = 10000;
constexpr int max_tabs = 256;

struct LivePage {
    Document document;
    PageData data;
    std::unique_ptr<Reader> view;
    std::unique_ptr<Script> script;
    std::unique_ptr<Video> video;
    ScriptViewport viewport;
    std::deque<Job> pending;
    // Completions still occupy one of the page's network slots while JS is suspended.
    std::vector<Result> deferred;
    std::unordered_set<ModuleKey,ModuleKey::Hash> requested_modules;
    std::vector<ModuleSource> modules;
    unsigned in_flight = 0, critical = 0;
    ULONGLONG tick_at = 0, render_at = 0, image_at = 0, scrolling_until = 0;
    Reader::ImageUpdate image_update = Reader::ImageUpdate::None;
    bool started = false, styles_changed = false;
};

struct HistoryEntry {
    Text url;
    std::string state;
    std::uint64_t document;
};

struct Tab {
    unsigned id = 0, opener = 0;
    HWND button = nullptr;
    Text url, title, message, notice, draft;
    Path file;
    std::shared_ptr<Load> load;
    StorageSession storage_session;
    std::shared_ptr<LivePage> web;
    std::vector<HistoryEntry> past, future;
    std::string history_state;
    std::uint64_t document_id = 0, next_document_id = 1;
    ULONGLONG sleep_at = 0;
    bool loading = false, visible = false, suspended = false, dirty = false;
    int zoom = 100, reader_scale = 100;
    std::unique_ptr<Reader> reader;
    std::string markup;

    bool blank() const { return url.empty() && file.empty() && !web && !loading && message.empty(); }
    bool live() const { return web && !reader && message.empty(); }
    bool web_url() const { return url.starts_with(L"https://") || url.starts_with(L"http://"); }
    Reader* display() const { return reader ? reader.get() : live() ? web->view.get() : nullptr; }
    const std::string& content() const { return live() ? web->document.markup : markup; }
    ScriptHistory history() const { return {static_cast<unsigned>(past.size()), static_cast<unsigned>(future.size()), history_state}; }
    void release_web();
    ~Tab();
};

struct Palette {
    COLORREF paper, ink, muted, field, line, accent, tint, rail, rail_text, rail_hover;
};

class Browser {
public:
    explicit Browser(Path profile);
    ~Browser();
    int run(int show, const std::vector<Text>& args);
private:
    Path profile_;
    Library library_;
    std::vector<std::unique_ptr<Tab>> tabs_;
    std::vector<Text> closed_;
    unsigned next_id_ = 1;
    ULONGLONG timer_due_ = 0;
    bool startup_ready_ = false;
    int active_ = -1;
    HWND window_ = nullptr, address_ = nullptr, page_ = nullptr;
    std::array<HWND, FirstTab> controls_{};
    HFONT ui_ = nullptr, label_ = nullptr, title_ = nullptr, icons_ = nullptr;
    HBRUSH field_brush_ = nullptr;
    RECT bounds_{}, field_{}, home_{}, notice_rect_{};
    WINDOWPLACEMENT placement_{sizeof(WINDOWPLACEMENT)};
    DWORD style_ = 0;
    int dpi_ = 96, width_ = 0, height_ = 0;
    WheelInput wheel_;
    bool dark_ = false, fullscreen_ = false, minimized_ = false, closing_ = false;
    bool setting_ = false, laying_out_ = false, resize_posted_ = false;
    HWND hovered_ = nullptr;
    Palette colors_{};
    std::unique_ptr<Loader> loader_;
    Tab* current() const;
    Tab* find(unsigned id) const;
    int index(unsigned id) const;
    Tab* add();
    void select(int i);
    void close(int i);
    void shutdown();
    void command(int action);
    int shortcut(UINT key) const;
    bool keyboard(const MSG& msg);
    void focus_page();
    void focus_address();
    void focus_step(bool reverse);
    enum class Navigation { Open, Replace, Reload, Traverse };
    void navigate(Tab& tab, Text url, Navigation mode = Navigation::Open, std::optional<std::string> post = {});
    void location_changed(Tab& tab, Text url, bool traversal);
    void travel(Tab& tab, bool back);
    void popup(Tab& opener, Text url, std::optional<std::string> post = {});
    void submit(bool new_tab = false);
    void open_local(const Path& file);
    void open_picker();
    void toggle_reader(Tab& tab);
    void show_reader(Tab& tab, std::string markup);
    void leave_reader(Tab& tab);
    void follow(Tab& tab);
    void scroll(int y);
    void update_scrollbar();
    void zoom(Tab& tab, int delta);
    void set_fullscreen(bool value);
    void show_menu(int action);
    void apply_theme();
    void configure_fonts();
    void create_controls();
    HWND button(int id, const wchar_t* name);
    void layout();
    void refresh(Tab& tab, bool relayout = false);
    void set_address(const Text& text);
    void paint(HDC dc, RECT dirty);
    void draw_button(const DRAWITEMSTRUCT& item);
    void paint_page(HDC dc, RECT dirty);
    int px(int value) const { return MulDiv(value, dpi_, 96); }
    Text caption(const Tab& tab) const;
    void received(Result result);
    void queue_resources(Tab& tab);
    void queue_layout_resources(Tab& tab);
    void send_jobs(Tab& tab);
    void start_scripts(Tab& tab);
    void finish_loading(Tab& tab);
    ScriptViewport script_viewport() const;
    void queue_resize();
    bool apply(Tab& tab, ScriptUpdate update, bool gesture = false);
    bool render(Tab& tab, bool preserve = true);
    void layout_finished(Tab& tab, int previous_scroll, bool preserve);
    void present_images(Tab& tab);
    void changed(Tab& tab);
    void fail(Tab& tab, const wchar_t* message);
    void visibility(Tab& tab, bool show);
    void arm_sleep();
    bool has_popup(const Tab& tab) const;
    void detach_popup(Tab& tab);
    void sleep_idle();
    LRESULT dispatch(UINT msg, WPARAM w, LPARAM l);
    LRESULT page_event(HWND hwnd, UINT msg, WPARAM w, LPARAM l);
    static LRESULT CALLBACK window_proc(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK child_proc(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK control_proc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
};
}
