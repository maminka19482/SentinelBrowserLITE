#include "browser.h"
#include "file_actions.h"
#include "load_profile.h"
#include "paint_damage.h"
#include <windowsx.h>
#include <commdlg.h>
#include <fstream>

namespace sbl {
namespace {
constexpr wchar_t window_class[] = L"SentinelLiteWindow";
constexpr wchar_t page_class[] = L"SentinelReader";

bool down(int key) { return (GetKeyState(key) & 0x8000) != 0; }

Text contents(HWND hwnd) {
    Text result(GetWindowTextLengthW(hwnd) + 1, L'\0');
    result.resize(GetWindowTextW(hwnd, result.data(), static_cast<int>(result.size())));
    return result;
}

void copy_text(HWND owner, const Text& text) {
    if (text.empty() || !OpenClipboard(owner)) return;
    const auto bytes = (text.size()+1) * sizeof(wchar_t);
    HGLOBAL block = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (void* dest = GlobalLock(block)) {
        memcpy(dest, text.c_str(), bytes);
        GlobalUnlock(block);
        if (EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, block)) block = nullptr;
    }
    if (block) GlobalFree(block);
    CloseClipboard();
}
}

Browser::Browser(Path profile) : profile_(std::move(profile)), library_(profile_) {
    dark_ = std::ifstream(profile_/L"theme.txt").get() == '1';
}

Browser::~Browser() {
    for (auto font : {ui_, label_, title_, icons_}) if (font) DeleteObject(font);
    if (field_brush_) DeleteObject(field_brush_);
}

int Browser::run(int show, const std::vector<Text>& args) {
    INITCOMMONCONTROLSEX cc{sizeof(cc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&cc);
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.lpfnWndProc = window_proc;
    wc.lpszClassName = window_class;
    if (!RegisterClassW(&wc)) return 1;
    wc.lpfnWndProc = child_proc;
    wc.lpszClassName = page_class;
    wc.style = CS_DBLCLKS;
    if (!RegisterClassW(&wc)) return 1;
    dpi_ = GetDpiForSystem();
    RECT desk{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &desk, 0);
    const int w = std::min<int>(px(1200), (desk.right-desk.left)*9/10);
    const int h = std::min<int>(px(840), (desk.bottom-desk.top)*9/10);
    if (!CreateWindowExW(0, window_class, L"Sentinel Browser Lite", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        (desk.left+desk.right-w)/2, (desk.top+desk.bottom-h)/2, w, h, nullptr, nullptr, wc.hInstance, this)) return 1;
    dpi_ = GetDpiForWindow(window_);
    wheel_.system_settings();
    apply_theme();
    create_controls();
    configure_fonts();
    add();
    if (args.size() >= 2 && args[0] == L"--reader") open_local(args[1]);
    else if (!args.empty()) {
        auto dest = destination(args.front());
        if (!dest.empty()) navigate(*current(), dest);
        else fail(*current(), L"Enter a web address or search term. Use Open HTML for local files.");
    }
    ShowWindow(window_, show);
    UpdateWindow(window_);
    if (current()->blank()) focus_address();
    else focus_page();
    MSG msg{};
    for (;;) {
        // An empty queue can resume a startup immediately. Keep input and
        // painting ahead of the next turn, without a timer delay per turn.
        if (startup_ready_ && !PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE)) {
            sleep_idle();
            continue;
        }
        if (GetMessageW(&msg, nullptr, 0, 0) <= 0) break;
        if ((msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN) && keyboard(msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

Tab* Browser::current() const {
    return active_ >= 0 && active_ < static_cast<int>(tabs_.size()) ? tabs_[active_].get() : nullptr;
}

int Browser::index(unsigned id) const {
    for (int i=0; i<static_cast<int>(tabs_.size()); ++i) if (tabs_[i]->id == id) return i;
    return -1;
}

Tab* Browser::find(unsigned id) const {
    int i = closing_ ? -1 : index(id);
    return i < 0 ? nullptr : tabs_[i].get();
}

Tab* Browser::add() {
    if (tabs_.size() >= max_tabs) {
        current()->notice = L"Close a tab before opening another one.";
        refresh(*current(), true);
        return nullptr;
    }
    auto tab = std::make_unique<Tab>();
    tab->id = next_id_++;
    int i = static_cast<int>(tabs_.size());
    tab->button = button(TabBase+i, L"New tab");
    tabs_.push_back(std::move(tab));
    select(i);
    return current();
}

void Browser::select(int i) {
    if (i < 0 || i >= static_cast<int>(tabs_.size())) return;
    Tab* previous = current();
    if (previous && active_ != i && fullscreen_) set_fullscreen(false);
    // A visibility handler can synchronously reflow the outgoing page. Only the
    // newly selected tab may update the window or announce itself as visible.
    active_ = i;
    if (previous && previous != current()) {
        visibility(*previous, false);
        InvalidateRect(previous->button, nullptr, FALSE);
    }
    wheel_.reset();
    auto& t = *current();
    set_address(t.dirty ? t.draft : t.url);
    refresh(t, true);
    if (t.blank() || t.dirty) focus_address();
    else focus_page();
}

void Browser::close(int i) {
    if (i < 0 || i >= static_cast<int>(tabs_.size())) return;
    if (tabs_.size() == 1) { PostMessageW(window_, WM_CLOSE, 0, 0); return; }
    const int target = i < active_ ? active_-1 : std::min(active_, static_cast<int>(tabs_.size())-2);
    auto removed = std::move(tabs_[i]);
    tabs_.erase(tabs_.begin()+i);
    active_ = -1;
    detach_popup(*removed);
    if (removed->web_url() && removed->url.size() <= 8192) {
        if (closed_.size() == 20) closed_.erase(closed_.begin());
        closed_.push_back(removed->url);
    }
    if (hovered_ == removed->button) hovered_ = nullptr;
    DestroyWindow(removed->button);
    removed.reset();
    for (int n=i; n<static_cast<int>(tabs_.size()); ++n) SetWindowLongPtrW(tabs_[n]->button, GWLP_ID, TabBase+n);
    select(target);
    arm_sleep();
}

void Browser::shutdown() {
    closing_ = true;
    KillTimer(window_, SleepTimer);
    active_ = -1;
    tabs_.clear();
    loader_.reset();
}

void Browser::set_address(const Text& text) {
    setting_ = true;
    SetWindowTextW(address_, text.c_str());
    SendMessageW(address_, EM_SETSEL, 0, 0);
    setting_ = false;
}

void Browser::focus_address() {
    if (fullscreen_) set_fullscreen(false);
    SetFocus(address_);
    SendMessageW(address_, EM_SETSEL, 0, -1);
}

void Browser::focus_page() {
    auto* t = current();
    if (!t) return;
    if (t->blank()) focus_address();
    else if (t->live() && t->web->video && t->web->video->active()) t->web->video->focus();
    else SetFocus(page_);
}

void Browser::focus_step(bool reverse) {
    std::vector<HWND> order;
    for (auto& t:tabs_) if (IsWindowVisible(t->button)) order.push_back(t->button);
    for (int id : {NewTab, CloseTab, MoreTabs, Back, Forward, Refresh, Address, Go, ReadPage, Bookmark, Menu,
                   ShowBookmarks, ShowHistory, OpenFile}) {
        auto h = controls_[id];
        if (IsWindowVisible(h) && IsWindowEnabled(h)) order.push_back(h);
    }
    if (current()->display()) order.push_back(page_);
    if (order.empty()) return;
    const auto here = std::find(order.begin(),order.end(),GetFocus());
    const auto size = static_cast<int>(order.size());
    int pos = here == order.end() ? (reverse ? size-1 : 0) : (static_cast<int>(here-order.begin())+(reverse?-1:1)+size)%size;
    HWND target = order[pos];
    if (target == address_) focus_address();
    else if (target == page_) {
        SetFocus(page_);
        current()->display()->focus_next(reverse);
        update_scrollbar();
        InvalidateRect(page_,nullptr,FALSE);
    } else SetFocus(target);
}

void Browser::submit(bool new_tab) {
    auto text = contents(address_);
    auto url = destination(text);
    if (url.empty()) {
        current()->notice = L"Enter a web address or search term. Use Open HTML for local files.";
        refresh(*current(),true);
        focus_address();
        return;
    }
    if (new_tab && !add()) return;
    navigate(*current(), std::move(url));
}

void Browser::open_local(const Path& file) {
    if (!current()->blank() && !add()) return;
    auto& t = *current();
    t.file = file;
    t.title = file.filename().wstring();
    t.dirty = false;
    t.notice.clear();
    std::error_code ec;
    auto length = std::filesystem::file_size(file, ec);
    if (ec || !length || length > article_limit) {
        fail(t, L"Choose a nonempty HTML file no larger than 2 MiB.");
        return;
    }
    std::string html(static_cast<size_t>(length), '\0');
    std::ifstream stream(file, std::ios::binary);
    if (!stream.read(html.data(), static_cast<std::streamsize>(length))) {
        fail(t, L"The file could not be read. Check its location and try again.");
        return;
    }
    show_reader(t, article(html));
}

void Browser::open_picker() {
    std::vector<wchar_t> path(32768);
    OPENFILENAMEW ofn{sizeof(ofn)};
    ofn.hwndOwner = window_;
    ofn.lpstrFile = path.data();
    ofn.nMaxFile = static_cast<DWORD>(path.size());
    ofn.lpstrTitle = L"Read a local HTML file";
    ofn.lpstrFilter = L"HTML files\0*.html;*.htm;*.xhtml\0All files\0*.*\0";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST;
    if (GetOpenFileNameW(&ofn) && current()) open_local(path.data());
}

void Browser::show_reader(Tab& t, std::string markup) {
    if (markup.empty()) {
        if (!t.web) { fail(t, L"Reader found no article in this file. Try a smaller text-based HTML file."); return; }
        t.notice = L"Reader unavailable. This page has too little readable text or is too large.";
        refresh(t, true);
        return;
    }
    auto reader = std::make_unique<Reader>();
    reader->resize(std::max(1,width_-GetSystemMetrics(SM_CXVSCROLL)), std::max<int>(1,height_-px(90)));
    if (!reader->load(markup,dark_,MulDiv(px(19),t.reader_scale,100))) {
        show_reader(t,{});
        return;
    }
    t.reader = std::move(reader);
    t.markup = std::move(markup);
    t.notice.clear();
    t.message.clear();
    visibility(t, false);
    refresh(t,true);
    if (current() == &t) focus_page();
}

void Browser::leave_reader(Tab& t) {
    t.reader.reset();
    std::string{}.swap(t.markup);
    t.notice.clear();
}

void Browser::follow(Tab& t) {
    if (t.live()) {
        auto& view = *t.web->view;
        auto action = view.take_action();
        auto events = view.take_events();
        view.take_link();
        const auto token = t.load;
        bool prevented = false;
        for (const auto& [node, kind] : events) {
            if (!t.web->script) break;
            auto update = t.web->script->event(node,kind,action.value);
            prevented |= apply(t,std::move(update),kind=="click");
            if (t.load != token || current()!=&t) return;
        }
        POINT origin{};
        unsigned selectNode = 0;
        if (auto menu = view.take_select_menu(origin,selectNode)) {
            ClientToScreen(page_,&origin);
            auto choice = prevented ? 0 : TrackPopupMenuEx(menu,TPM_RETURNCMD|TPM_NONOTIFY,
                                                          origin.x,origin.y,window_,nullptr);
            DestroyMenu(menu);
            // The menu runs a nested event loop; the tab or document can have gone away.
            auto* active = current();
            if (choice && active && active->load==token && active->live() && active->web->view &&
                active->web->view->select_option(selectNode,choice-1)) follow(*active);
            return;
        }
        if (prevented || action.input) return;
        if (action.video) {
            if (t.loading || minimized_ || !t.visible) return;
            auto& page=*t.web;
            if (action.node && page.script) {
                if (page.render_at && !render(t)) return;
                if (!page.view->refresh_video(action)) return;
            }
            const auto url=resolve_link(page.data.base,wide(action.href));
            if (url.empty() || !web_address(url) || !t.load->remaining) {
                t.notice=L"Video unavailable. Check the link or reload the page.";
                refresh(t,true);
                return;
            }
            page.video.reset();
            std::erase_if(page.pending,[](const Job& job) { return job.kind==Kind::Video; });
            auto video=std::make_unique<Video>(page_,action.muted,action.loop);
            if (!video->active()) {
                t.notice=L"The video player could not open. Try again after closing other tabs.";
                refresh(t,true);
                return;
            }
            page.pending.push_front({t.load,Kind::Video,url,t.url,0,{},false,video->token()});
            page.video=std::move(video);
            send_jobs(t);
            return;
        }
        if (!action.method.empty() && t.web->script) {
            auto submit = t.web->script->event(action.node,"submit",{},action.submitter);
            if (apply(t,std::move(submit),true) || t.load!=token || current()!=&t) return;
            // A handler may also have changed names, disabled fields or inserted new controls.
            if (t.web->render_at && !render(t)) return;
            if (!view.refresh_submission(action)) return;
        }
        if (action.method.empty() && action.href.empty()) return;
        Text url = action.href.empty() ? t.url : resolve_link(t.web->data.base,wide(action.href));
        if (url.empty()) return;
        std::optional<std::string> post;
        if (!action.method.empty()) {
            if (action.method=="post") post=std::move(action.body);
            else url=form_query(url,action.body);
        }
        if (down(VK_CONTROL) || !_stricmp(action.target.c_str(),"_blank")) popup(t,std::move(url),std::move(post));
        else navigate(t,std::move(url),Navigation::Open,std::move(post));
        return;
    }
    const Text link = wide(t.reader->take_link());
    if (link.empty()) return;
    Text url;
    if (t.web) url = resolve_link(t.web->data.base, link);
    else if (!_wcsnicmp(link.c_str(),L"https://",8) || !_wcsnicmp(link.c_str(),L"http://",7)) url = destination(link);
    if (url.empty()) {
        t.notice = L"Reader opens web links only. Use Open HTML to choose another file.";
        refresh(t,true);
    } else if (t.web && down(VK_CONTROL)) {
        popup(t,std::move(url));
    } else if (!t.web) {
        if (auto* tab = add()) navigate(*tab, std::move(url));
    } else navigate(t, std::move(url));
}

void Browser::zoom(Tab& t, int delta) {
    if (t.reader) {
        int scale = delta ? std::clamp(t.reader_scale+delta,50,250) : 100;
        if (scale == t.reader_scale) return;
        t.reader_scale = scale;
        int h = t.reader->height(), y = t.reader->scroll();
        t.reader->load(t.markup,dark_,MulDiv(px(19),scale,100));
        scroll(MulDiv(y,t.reader->height(),std::max(1,h)));
        update_scrollbar();
        InvalidateRect(page_,nullptr,FALSE);
    } else if (t.live() && t.display()) {
        const int scale = delta ? std::clamp(t.zoom+delta,25,500) : 100;
        if (scale == t.zoom) return;
        t.zoom = scale;
        render(t);
    }
}

void Browser::command(int action) {
    auto* t = current();
    if (!t || closing_) return;
    if (action >= TabBase) { select(action-TabBase); return; }
    switch (action) {
    case NewTab: add(); break;
    case CloseTab: close(active_); break;
    case Reopen:
        if (!closed_.empty() && add()) {
            auto url = closed_.back(); closed_.pop_back(); navigate(*current(),std::move(url));
        }
        break;
    case NextTab: select((active_+1)%static_cast<int>(tabs_.size())); break;
    case PrevTab: select(active_ == 0 ? static_cast<int>(tabs_.size())-1 : active_-1); break;
    case FocusAddress: focus_address(); break;
    case FocusPage: focus_page(); break;
    case Go: submit(); break;
    case Back:
        if (t->reader && t->web) toggle_reader(*t);
        else travel(*t,true);
        break;
    case Forward: if (!t->reader) travel(*t,false); break;
    case Refresh:
        if (t->loading) { fail(*t,L"Loading stopped. Use Reload to try again."); break; }
        if (t->web_url()) navigate(*t,t->url,Navigation::Reload);
        else if (!t->file.empty()) {
            const Path file = t->file;
            t->file.clear(); t->message.clear(); leave_reader(*t); open_local(file);
        }
        break;
    case Cancel:
        if (t->live() && t->web->video && t->web->video->active()) {
            t->web->video.reset();
            focus_page();
            break;
        }
        if (fullscreen_) { set_fullscreen(false); break; }
        if (GetFocus() == address_ && (t->dirty || !t->blank())) {
            t->dirty = false; t->draft.clear(); t->notice.clear();
            set_address(t->url); refresh(*t,true); focus_page();
        } else if (t->loading) {
            fail(*t,L"Loading stopped. Use Reload to try again.");
        } else if (!t->notice.empty()) { t->notice.clear(); refresh(*t,true); }
        else if (t->reader && t->web) toggle_reader(*t);
        else focus_address();
        break;
    case ReadPage: toggle_reader(*t); break;
    case Bookmark:
        if (t->web_url() && t->web && !t->loading) { library_.toggle({t->url,t->title}); refresh(*t); }
        break;
    case Menu: case OpenMenu: case ShowBookmarks: case ShowHistory: case MoreTabs: case ShowTabs: show_menu(action); break;
    case OpenFile: open_picker(); break;
    case ClearHistory:
        if (MessageBoxW(window_,L"Clear the recent pages list and closed tabs? Bookmarks and website data will stay on this device.",
            L"Clear recent pages",MB_OKCANCEL|MB_ICONQUESTION|MB_DEFBUTTON2) == IDOK) {
            library_.clear_history(); closed_.clear();
        }
        break;
    case ZoomIn: case ZoomOut: case ZoomReset: zoom(*t,action == ZoomIn ? 10 : action == ZoomOut ? -10 : 0); break;
    case Theme:
        dark_ = !dark_;
        std::ofstream(profile_/L"theme.txt") << (dark_ ? '1' : '0');
        apply_theme();
        for (auto& tab:tabs_) if (tab->reader) {
            int y = tab->reader->scroll();
            tab->reader->load(tab->markup,dark_,MulDiv(px(19),tab->reader_scale,100));
            tab->reader->scroll_to(y);
        }
        refresh(*t,true);
        RedrawWindow(window_,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
        break;
    case Fullscreen: set_fullscreen(!fullscreen_); break;
    case BlockSite:
        if (loader_ && t->web && !t->loading) {
            if (loader_->toggle(SiteFilter::host(t->url))) navigate(*t,t->url,Navigation::Reload);
            else { t->notice=L"The site preference could not be saved."; refresh(*t,true); }
        }
        break;
    case ClearSiteData: {
        if (!loader_ || !t->web || t->loading) break;
        const auto site = web_address(t->url);
        if (!site) break;
        const auto prompt = L"Clear cookies and stored data for " + site->origin +
            L" in all tabs?\n\nShared parent-domain cookies will also be cleared. You may be signed out. Open pages can save new data.";
        if (MessageBoxW(window_,prompt.c_str(),L"Clear site data",MB_OKCANCEL|MB_ICONQUESTION|MB_DEFBUTTON2) != IDOK || !loader_) break;
        const bool cleared = loader_->clear_site_data(site->origin);
        // The dialog admits navigation and tab events. Report only on the confirmed origin.
        auto* active = current();
        if (active && same_web_origin(site->origin,active->url)) {
            active->notice = cleared ? L"Site data cleared. Reload to see the changes."
                                     : L"Could not clear site data. Close other windows using this profile and try again.";
            refresh(*active,true);
        }
        break;
    }
    case ConvertImage: convert_dialog(window_); break;
    case SavePage: if (t->display()) save_page(window_,std::string(t->content())); break;
    case PrintPage: {
        if (!t->display()) break;
        auto page = t->live() ? t->web : nullptr;
        print_page(window_,std::string(t->content()),page ? &page->data : nullptr);
        break;
    }
    }
}

int Browser::shortcut(UINT key) const {
    const bool ctrl = down(VK_CONTROL), shift = down(VK_SHIFT), alt = down(VK_MENU);
    if (ctrl && alt) return 0;
    if (alt) {
        if (key == VK_LEFT) return Back;
        if (key == VK_RIGHT) return Forward;
        if (key == 'D') return FocusAddress;
        if (key == 'F') return OpenMenu;
        return 0;
    }
    if (ctrl) {
        if (key >= '1' && key <= '9') return TabBase+(key == '9' ? static_cast<int>(tabs_.size())-1 : static_cast<int>(key-'1'));
        switch (key) {
        case 'T': return shift ? Reopen : NewTab;
        case 'L': case 'K': return FocusAddress;
        case 'W': case VK_F4: return CloseTab;
        case VK_TAB: return shift ? PrevTab : NextTab;
        case VK_NEXT: return NextTab;
        case VK_PRIOR: return PrevTab;
        case 'R': return Refresh;
        case 'O': return OpenFile;
        case 'D': return Bookmark;
        case 'B': return ShowBookmarks;
        case 'H': return ShowHistory;
        case 'S': return SavePage;
        case 'P': return PrintPage;
        case '0': case VK_NUMPAD0: return ZoomReset;
        case VK_ADD: case VK_OEM_PLUS: return ZoomIn;
        case VK_SUBTRACT: case VK_OEM_MINUS: return ZoomOut;
        }
    }
    if (key == VK_F5) return Refresh;
    if (key == VK_F6) return GetFocus()==address_ ? FocusPage : FocusAddress;
    if (key == VK_F9) return ReadPage;
    if (key == VK_F11) return Fullscreen;
    if (key == VK_BROWSER_BACK) return Back;
    if (key == VK_BROWSER_FORWARD) return Forward;
    if (key == VK_ESCAPE) return Cancel;
    return 0;
}

bool Browser::keyboard(const MSG& msg) {
    auto* t = current();
    if (!t) return false;
    const UINT key = static_cast<UINT>(msg.wParam);
    const auto target = msg.hwnd;
    if (t->live() && t->web->video && t->web->video->active() &&
        (target==page_ || t->web->video->owns(target))) {
        if (auto action=shortcut(key)) { command(action); return true; }
        return t->web->video->keyboard(msg);
    }
    if (target != window_ && target != page_ && target != address_ && GetParent(target) != window_) return false;
    if (target != window_ && target != page_ && target != address_ && GetDlgCtrlID(target)<NewTab) return false;
    if (auto action = shortcut(key)) { command(action); return true; }
    if (key == VK_ESCAPE) { command(Cancel); return true; }
    if (target == address_) {
        if (key == VK_RETURN) {
            // Only the Alt+Enter gesture opens a tab. Go can arrive while Alt is held elsewhere.
            submit(msg.message == WM_SYSKEYDOWN && (HIWORD(msg.lParam) & KF_ALTDOWN));
            return true;
        }
        if (down(VK_CONTROL) && key == 'A') { SendMessageW(address_,EM_SETSEL,0,-1); return true; }
    }
    if (target == page_ && t->display()) {
        auto& r = *t->display();
        const bool editing = r.editing();
        if (key != VK_TAB && (editing || key == VK_UP || key == VK_DOWN || key == VK_SPACE) &&
            r.key(key,down(VK_SHIFT),down(VK_CONTROL))) {
            follow(*t);
            InvalidateRect(page_,nullptr,FALSE);
            return true;
        }
        if (editing && key != VK_TAB) return false;
        const int page = std::max<int>(1,bounds_.bottom-bounds_.top-px(36));
        switch (key) {
        case VK_TAB:
            if (!r.focus_next(down(VK_SHIFT))) focus_step(down(VK_SHIFT));
            update_scrollbar();
            follow(*t);
            break;
        case VK_RETURN: r.activate(); follow(*t); break;
        case VK_DOWN: scroll(r.scroll()+px(42)); return true;
        case VK_UP: scroll(r.scroll()-px(42)); return true;
        case VK_SPACE: scroll(r.scroll()+(down(VK_SHIFT)?-page:page)); return true;
        case VK_NEXT: scroll(r.scroll()+page); return true;
        case VK_PRIOR: scroll(r.scroll()-page); return true;
        case VK_HOME: scroll(0); return true;
        case VK_END: scroll(r.height()); return true;
        case 'A': if (!down(VK_CONTROL)) return false; r.select_all(); break;
        case 'C': if (!down(VK_CONTROL)) return false; copy_text(window_,wide(r.selection())); return true;
        default: return false;
        }
        InvalidateRect(page_,nullptr,FALSE);
        return true;
    }
    if (key == VK_TAB) { focus_step(down(VK_SHIFT)); return true; }
    if (key == VK_RETURN && target != window_ && target != page_) { SendMessageW(target,BM_CLICK,0,0); return true; }
    return false;
}

LRESULT CALLBACK Browser::window_proc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    auto* app = reinterpret_cast<Browser*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        app = static_cast<Browser*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        app->window_ = hwnd;
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(app));
    }
    if (!app) return DefWindowProcW(hwnd,msg,w,l);
    return app->dispatch(msg,w,l);
}

LRESULT Browser::dispatch(UINT msg, WPARAM w, LPARAM l) {
    switch (msg) {
    case WM_GETMINMAXINFO: {
        auto* mm = reinterpret_cast<MINMAXINFO*>(l);
        mm->ptMinTrackSize = {px(455),px(300)};
        return 0;
    }
    case WM_MOVE: case WM_DISPLAYCHANGE: queue_resize(); break;
    case WM_SIZE:
        minimized_ = w == SIZE_MINIMIZED;
        if (current()) {
            if (minimized_) visibility(*current(),false);
            else layout();
        }
        return 0;
    case WM_SETTINGCHANGE:
        if (w == SPI_SETWHEELSCROLLLINES || w == SPI_SETWHEELSCROLLCHARS || !w) wheel_.system_settings();
        break;
    case WM_DPICHANGED: {
        wheel_.reset();
        dpi_ = HIWORD(w);
        if (address_) configure_fonts();
        auto& r = *reinterpret_cast<RECT*>(l);
        SetWindowPos(window_,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOZORDER|SWP_NOACTIVATE);
        for (auto& tab:tabs_) {
            if (tab->web && tab->web->view) render(*tab);
            if (!tab->reader) continue;
            auto old = tab->reader->height(), y = tab->reader->scroll();
            tab->reader->load(tab->markup,dark_,MulDiv(px(19),tab->reader_scale,100));
            tab->reader->scroll_to(MulDiv(y,tab->reader->height(),std::max(1,old)));
        }
        if (current()) layout();
        return 0;
    }
    case WM_SETFOCUS: if (current() && !closing_) focus_page(); return 0;
    case WM_COMMAND: {
        int id = LOWORD(w);
        if (id == Address) {
            if (HIWORD(w)==EN_CHANGE && !setting_ && current()) {
                current()->draft = contents(address_);
                current()->dirty = true;
            }
            if (HIWORD(w) == EN_SETFOCUS || HIWORD(w) == EN_KILLFOCUS) InvalidateRect(window_,&field_,FALSE);
        } else if (HIWORD(w) == BN_CLICKED) command(id);
        return 0;
    }
    case WM_DRAWITEM: draw_button(*reinterpret_cast<DRAWITEMSTRUCT*>(l)); return TRUE;
    case WM_CTLCOLOREDIT:
        SetTextColor(reinterpret_cast<HDC>(w),colors_.ink);
        SetBkColor(reinterpret_cast<HDC>(w),colors_.field);
        return reinterpret_cast<LRESULT>(field_brush_);
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(window_,&ps);
        paint(dc,ps.rcPaint);
        EndPaint(window_,&ps);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        if (PtInRect(&field_,p)) focus_address();
        else if (PtInRect(&notice_rect_,p) && current()) { current()->notice.clear(); refresh(*current(),true); }
        else if (current()) focus_page();
        return 0;
    }
    case WM_XBUTTONUP: command(GET_XBUTTON_WPARAM(w) == XBUTTON1 ? Back : Forward); return TRUE;
    case WM_MOUSEHWHEEL:
    case WM_MOUSEWHEEL: if (current() && current()->display()) return SendMessageW(page_,msg,w,l); break;
    case WM_TIMER: if (w == SleepTimer) sleep_idle(); return 0;
    case CloseById: close(index(static_cast<unsigned>(w))); return 0;
    case ViewportChanged: {
        resize_posted_=false;
        auto* t=current();
        if (!minimized_ && !closing_ && t && t->live() && !t->loading && t->web->script) {
            const auto viewport=script_viewport();
            if (viewport!=t->web->viewport) {
                t->web->viewport=viewport;
                apply(*t,t->web->script->resize(viewport));
            }
        }
        return 0;
    }
    case LoadReady: {
        Result result{};
        if (loader_ && loader_->take(result)) received(std::move(result));
        return 0;
    }
    case WM_CLOSE: shutdown(); DestroyWindow(window_); return 0;
    case WM_DESTROY: if (!closing_) shutdown(); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(window_,msg,w,l);
}

LRESULT CALLBACK Browser::child_proc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    auto* app = reinterpret_cast<Browser*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        app = static_cast<Browser*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(app));
    }
    return app ? app->page_event(hwnd,msg,w,l) : DefWindowProcW(hwnd,msg,w,l);
}

void Browser::update_scrollbar() {
    auto* t = current();
    if (!t || !t->display() || !t->display()->allows_user_scroll()) { ShowScrollBar(page_,SB_VERT,FALSE); return; }
    RECT r{}; GetClientRect(page_,&r);
    auto& reader = *t->display();
    SCROLLINFO si{sizeof(si), SIF_PAGE|SIF_RANGE|SIF_POS, 0, std::max(0,reader.height()-1),
                  static_cast<UINT>(r.bottom),reader.scroll(),0};
    SetScrollInfo(page_,SB_VERT,&si,TRUE);
}

void Browser::scroll(int y) {
    auto* t = current();
    if (!t || !t->display() || !t->display()->allows_user_scroll()) return;
    auto& view = *t->display();
    const auto destination = view.scroll_destination(0, 0, y, true);
    const auto update = view.scroll_viewport(static_cast<int>(std::round(destination.y)));
    if (!update.dy) return;
    if (t->live()) t->web->scrolling_until=GetTickCount64()+100;
    update_scrollbar();
    if (update.repaint_all || ScrollWindowEx(page_,0,update.dy,nullptr,nullptr,nullptr,nullptr,SW_INVALIDATE)==ERROR) {
        InvalidateRect(page_,nullptr,FALSE);
    } else {
        for (const auto& box : update.overlays) InvalidateRect(page_,&box,FALSE);
    }
    load_profile::mark(update.repaint_all ? "scroll_full" : "scroll_copy");
    if (t->live() && t->web->script) {
        // A scroll listener can navigate. Run it after this message has returned.
        t->web->script->viewport_scrolled();
        const auto soon=GetTickCount64()+10;
        if (!t->web->tick_at || t->web->tick_at>soon) t->web->tick_at=soon;
        arm_sleep();
    }
}

LRESULT Browser::page_event(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    auto* t = current();
    auto* r = t ? t->display() : nullptr;
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        const load_profile::Span duration("window_paint");
        PaintDamage damage;
        // BeginPaint consumes the update region. Save its bands first, then
        // let the paint DC clip the final blits to the exact invalid pixels.
        if (r) {
            if (HRGN region = CreateRectRgn(0,0,0,0)) {
                if (GetUpdateRgn(hwnd,region,FALSE)==COMPLEXREGION) damage.read(region);
                DeleteObject(region);
            }
        }
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd,&ps);
        for (const RECT& box : damage.regions(ps.rcPaint)) paint_page(dc,box);
        EndPaint(hwnd,&ps);
        if (t) queue_layout_resources(*t);
        return 0;
    }
    case WM_SIZE:
        if (t && t->live() && t->web->video) t->web->video->resize();
        if (r && !laying_out_) { r->resize(LOWORD(l),HIWORD(l)); update_scrollbar(); InvalidateRect(hwnd,nullptr,FALSE); queue_resize(); }
        return 0;
    case WM_CHAR:
        if (r && r->character(static_cast<wchar_t>(w))) {
            follow(*t);
            InvalidateRect(page_,nullptr,FALSE);
        }
        return 0;
    case WM_MOUSEHWHEEL:
    case WM_MOUSEWHEEL:
        if (r) {
            const load_profile::Span duration("wheel");
            const auto delta = GET_WHEEL_DELTA_WPARAM(w);
            if (GET_KEYSTATE_WPARAM(w)&MK_CONTROL) {
                if (const int ticks = wheel_.zoom(delta)) zoom(*t,10*ticks);
            } else {
                const bool horizontal = msg == WM_MOUSEHWHEEL || (GET_KEYSTATE_WPARAM(w) & MK_SHIFT);
                RECT area{};
                GetClientRect(hwnd,&area);
                const int amount = wheel_.pixels(msg == WM_MOUSEHWHEEL ? delta : -delta, horizontal,
                                                 horizontal ? area.right : area.bottom, dpi_);
                if (!amount) return 0;
                POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                ScreenToClient(hwnd, &point);
                unsigned node = 0;
                RECT damage{};
                if (r->wheel(point.x, point.y, amount, horizontal, node, &damage)) {
                    if (!IsRectEmpty(&damage)) {
                        if (t->live()) t->web->scrolling_until=GetTickCount64()+100;
                        InvalidateRect(page_,&damage,FALSE);
                        load_profile::mark("scroll_panel", (damage.right-damage.left)*(damage.bottom-damage.top));
                    }
                    if (node && t->live() && t->web->script)
                        apply(*t,t->web->script->event(node,"scroll"),false);
                } else if (!horizontal) scroll(r->scroll()+amount);
            }
            return 0;
        }
        return 0;
    case WM_VSCROLL:
        if (r) {
            SCROLLINFO si{sizeof(si),SIF_ALL}; GetScrollInfo(hwnd,SB_VERT,&si);
            int y = r->scroll();
            switch (LOWORD(w)) {
            case SB_TOP: y=0; break;
            case SB_BOTTOM: y=r->height(); break;
            case SB_LINEUP: y-=px(42); break;
            case SB_LINEDOWN: y+=px(42); break;
            case SB_PAGEUP: y-=static_cast<int>(si.nPage); break;
            case SB_PAGEDOWN: y+=static_cast<int>(si.nPage); break;
            case SB_THUMBPOSITION: case SB_THUMBTRACK: y=si.nTrackPos; break;
            }
            scroll(y);
        }
        return 0;
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: case WM_LBUTTONUP: case WM_MOUSEMOVE: case WM_MOUSELEAVE:
        if (r) {
            if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) { SetFocus(page_); SetCapture(page_); }
            if (msg == WM_MOUSEMOVE) {
                TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,page_,0}; TrackMouseEvent(&track);
            }
            const bool repaint = r->mouse(msg,GET_X_LPARAM(l),GET_Y_LPARAM(l));
            if (msg == WM_LBUTTONUP) { if (GetCapture()==page_) ReleaseCapture(); follow(*t); }
            if (repaint || msg!=WM_MOUSEMOVE || (w&MK_LBUTTON)) {
                load_profile::mark("pointer_invalidate");
                InvalidateRect(page_,nullptr,FALSE);
            }
        }
        return 0;
    }
    return DefWindowProcW(hwnd,msg,w,l);
}
}
