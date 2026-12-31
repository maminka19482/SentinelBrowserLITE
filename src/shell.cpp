#include "browser.h"
#include "load_profile.h"
#include <dwmapi.h>
#include <windowsx.h>

namespace sbl {
namespace {
constexpr auto light = Palette{
    RGB(250,249,245),RGB(32,42,48),RGB(75,92,96),RGB(255,255,255),RGB(108,124,125),
    RGB(0,100,95),RGB(221,239,234),RGB(27,46,50),RGB(244,248,246),RGB(51,74,77)};
constexpr auto dark = Palette{
    RGB(24,35,39),RGB(242,245,244),RGB(187,205,204),RGB(32,48,52),RGB(140,161,162),
    RGB(118,221,205),RGB(38,65,65),RGB(13,24,27),RGB(235,243,241),RGB(43,62,65)};

void fill(HDC dc, const RECT& rect, COLORREF color) {
    SetDCBrushColor(dc,color);
    FillRect(dc,&rect,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}
void frame(HDC dc, RECT r, COLORREF color, int width) {
    SetDCBrushColor(dc,color);
    for (int i=0; i<width; ++i) {
        FrameRect(dc,&r,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        InflateRect(&r,-1,-1);
    }
}
void text(HDC dc, HFONT font, COLORREF color, RECT r, const Text& value,
          UINT flags=DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS) {
    auto old = SelectObject(dc,font);
    SetTextColor(dc,color);
    SetBkMode(dc,TRANSPARENT);
    DrawTextW(dc,value.c_str(),static_cast<int>(value.size()),&r,flags|DT_NOPREFIX);
    SelectObject(dc,old);
}
void label(HWND hwnd, const Text& title) {
    wchar_t old[600]{};
    GetWindowTextW(hwnd,old,static_cast<int>(std::size(old)));
    if (title != old) SetWindowTextW(hwnd,title.c_str());
}
Text menu_text(const Text& input) {
    Text item;
    for (const wchar_t c : input.substr(0,84)) {
        if (c == L'&') item += L'&';
        item += c<32 ? L' ' : c;
    }
    if (input.size()>84) item += L"…";
    return item;
}
}

void Browser::apply_theme() {
    colors_ = dark_ ? dark : light;
    if (field_brush_) DeleteObject(field_brush_);
    field_brush_ = CreateSolidBrush(colors_.field);
    BOOL darkTitle = dark_;
    DwmSetWindowAttribute(window_,DWMWA_USE_IMMERSIVE_DARK_MODE,&darkTitle,sizeof(darkTitle));
}

void Browser::configure_fonts() {
    auto make = [&](int size, int weight, const wchar_t* family) {
        return CreateFontW(-px(size),0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,
                            CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,family);
    };
    const auto old = std::array{ui_,label_,title_,icons_};
    ui_ = make(15,FW_NORMAL,L"Segoe UI");
    label_ = make(14,FW_SEMIBOLD,L"Segoe UI");
    title_ = make(42,FW_NORMAL,L"Georgia");
    icons_ = make(16,FW_NORMAL,L"Segoe MDL2 Assets");
    SendMessageW(address_,WM_SETFONT,reinterpret_cast<WPARAM>(ui_),TRUE);
    for (auto font:old) if (font) DeleteObject(font);
}

HWND Browser::button(int id, const wchar_t* name) {
    auto hwnd = CreateWindowExW(0,WC_BUTTONW,name,WS_CHILD|WS_TABSTOP|BS_OWNERDRAW|BS_NOTIFY,
        0,0,1,1,window_,reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetModuleHandleW(nullptr),nullptr);
    SetWindowSubclass(hwnd,control_proc,1,reinterpret_cast<DWORD_PTR>(this));
    if (id < FirstTab) controls_[id]=hwnd;
    return hwnd;
}

void Browser::create_controls() {
    button(NewTab,L"New tab"); button(CloseTab,L"Close tab"); button(MoreTabs,L"All tabs");
    button(Back,L"Back"); button(Forward,L"Forward"); button(Refresh,L"Reload");
    address_ = CreateWindowExW(0,WC_EDITW,L"",WS_CHILD|WS_TABSTOP|ES_AUTOHSCROLL,
        0,0,1,1,window_,reinterpret_cast<HMENU>(Address),GetModuleHandleW(nullptr),nullptr);
    controls_[Address] = address_;
    SendMessageW(address_,EM_SETLIMITTEXT,32768,0);
    SendMessageW(address_,EM_SETMARGINS,EC_LEFTMARGIN|EC_RIGHTMARGIN,0);
    SetWindowSubclass(address_,control_proc,1,reinterpret_cast<DWORD_PTR>(this));
    button(Go,L"Go"); button(ReadPage,L"Reader"); button(Bookmark,L"Add bookmark"); button(Menu,L"Menu");
    button(ShowBookmarks,L"Bookmarks"); button(ShowHistory,L"History"); button(OpenFile,L"Open HTML");
    page_ = CreateWindowExW(0,L"SentinelReader",L"Reading area",WS_CHILD|WS_TABSTOP|WS_CLIPSIBLINGS|WS_CLIPCHILDREN,
        0,0,1,1,window_,nullptr,GetModuleHandleW(nullptr),this);
}

LRESULT CALLBACK Browser::control_proc(HWND h, UINT msg, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
    auto* app = reinterpret_cast<Browser*>(data);
    if (msg==WM_NCDESTROY) { RemoveWindowSubclass(h,control_proc,1); return DefSubclassProc(h,msg,w,l); }
    if (h == app->address_) {
        if (msg == WM_KEYDOWN && w == VK_RETURN) { app->submit(); return 0; }
        if (msg == WM_CHAR && w == VK_RETURN) return 0;
        if (msg == WM_PAINT) {
            auto result = DefSubclassProc(h,msg,w,l);
            if (!GetWindowTextLengthW(h)) {
                HDC dc=GetDC(h);
                RECT r{}; GetClientRect(h,&r); r.left+=app->px(3);
                text(dc,app->ui_,app->colors_.muted,r,L"Search DuckDuckGo or enter an address",DT_LEFT|DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS);
                ReleaseDC(h,dc);
            }
            return result;
        }
    } else {
        if (msg==WM_MOUSEMOVE && h!=app->hovered_) {
            if (app->hovered_) InvalidateRect(app->hovered_,nullptr,FALSE);
            app->hovered_=h;
            TRACKMOUSEEVENT e{sizeof(e),TME_LEAVE,h,0}; TrackMouseEvent(&e);
            InvalidateRect(h,nullptr,FALSE);
        }
        if (msg==WM_MOUSELEAVE && app->hovered_==h) { app->hovered_=nullptr; InvalidateRect(h,nullptr,FALSE); }
        if (msg==WM_MBUTTONUP && GetDlgCtrlID(h)>=TabBase) {
            const int idx=GetDlgCtrlID(h)-TabBase;
            if (idx<static_cast<int>(app->tabs_.size())) PostMessageW(app->window_,CloseById,app->tabs_[idx]->id,0);
            return 0;
        }
        if (msg==WM_SETFOCUS || msg==WM_KILLFOCUS || msg==WM_ENABLE) InvalidateRect(h,nullptr,FALSE);
    }
    return DefSubclassProc(h,msg,w,l);
}

Text Browser::caption(const Tab& t) const {
    if (!t.message.empty()) return L"Unable to open page";
    if (t.notice.starts_with(L"Reader unavailable")) return L"Reader unavailable";
    Text name = t.title.empty() ? t.url.substr(0,180) : t.title;
    if (t.reader) return L"Reader: " + name;
    if (t.loading && (!t.web || !t.web->started || t.title.empty())) return L"Loading…";
    return name.empty() ? L"New tab" : name;
}

void Browser::refresh(Tab& t, bool relayout) {
    if (closing_) return;
    auto name = caption(t);
    label(t.button,(t.suspended && !t.reader ? L"Sleeping: " : L"")+name);
    InvalidateRect(t.button,nullptr,FALSE);
    if (&t != current()) return;
    label(window_,name+L" - Sentinel Browser Lite");
    auto enable = [&](int id, bool enabled) {
        auto h=controls_[id];
        if ((IsWindowEnabled(h)!=FALSE)!=enabled) EnableWindow(h,enabled);
    };
    enable(Back,(t.web && t.reader) || !t.past.empty());
    enable(Forward,!t.reader && !t.future.empty());
    enable(Refresh,t.loading || t.web_url() || t.web || !t.file.empty());
    enable(ReadPage,t.web && !t.loading && t.web_url());
    enable(Bookmark,t.web && t.web_url() && !t.loading && t.url.size()<=8192);
    enable(NewTab,tabs_.size()<max_tabs);
    label(controls_[ReadPage],t.reader && t.web ? L"Web page" : L"Reader");
    label(controls_[Refresh],t.loading ? L"Stop" : L"Reload");
    label(controls_[Bookmark],library_.bookmarked(t.url) ? L"Remove bookmark" : L"Add bookmark");
    for (int id : {ReadPage,Refresh,Bookmark}) InvalidateRect(controls_[id],nullptr,FALSE);
    if (relayout) layout();
}

void Browser::layout() {
    auto* t = current();
    if (!t || laying_out_ || minimized_ || closing_) return;
    laying_out_ = true;
    RECT client{}; GetClientRect(window_,&client);
    width_ = client.right; height_ = client.bottom;
    bool home = t->blank();
    bool full = fullscreen_ && !home;
    const int bar=px(39), edge=px(10), h=px(34), gap=px(3);
    auto place = [](HWND hwnd, int x, int y, int w, int height, bool show=true) {
        if (!hwnd) return;
        if (!show) { ShowWindow(hwnd,SW_HIDE); return; }
        SetWindowPos(hwnd,nullptr,x,y,std::max(1,w),std::max(1,height),SWP_NOZORDER|SWP_NOACTIVATE|SWP_SHOWWINDOW);
    };
    int n=static_cast<int>(tabs_.size());
    int space=width_-edge*2-px(3*38);
    int count=std::min(n,std::max(1,space/px(130)));
    int first=std::clamp(active_-count+1,0,n-count);
    int tabw=std::min(px(232),space/count);
    int x=edge;
    for (int i=0; i<n; ++i) {
        bool show=i>=first && i<first+count && !full;
        place(tabs_[i]->button,x,px(4),tabw-(i==active_?px(31):gap),bar-px(4),show);
        if (i==active_) place(controls_[CloseTab],x+tabw-px(31),px(4),px(31),bar-px(4),show);
        if (show) x+=tabw;
    }
    place(controls_[NewTab],x+gap,px(3),h,h,!full);
    place(controls_[MoreTabs],width_-edge-2*h-gap,px(3),h,h,!full && count<n);
    place(controls_[Menu],width_-edge-h,px(3),h,h,!full);
    int top=full ? 0 : bar;
    int fieldY=bar+px(7), fieldH=h, fieldLeft=edge+3*(h+gap)+px(5), fieldRight=width_-edge-px(126);
    if (home) {
        int size=std::min(width_-px(52),px(620));
        fieldLeft=(width_-size)/2; fieldRight=fieldLeft+size;
        fieldH=px(48);
        fieldY=std::clamp((height_+bar)/2-px(12),bar+px(81),std::max(bar+px(81),height_-px(110)));
        home_={fieldLeft,fieldY-px(76),fieldRight,fieldY-px(20)};
    } else if (!full) top=bar+px(48);
    field_ = {fieldLeft,fieldY,fieldRight,fieldY+fieldH};
    int pos=edge;
    for (int id:{Back,Forward,Refresh}) {
        place(controls_[id],pos,fieldY,h,h,!home && !full);
        pos+=h+gap;
    }
    const int goWidth=home ? px(62) : px(41);
    place(address_,fieldLeft+px(11),fieldY+(fieldH-px(21))/2,fieldRight-fieldLeft-goWidth-px(20),px(21),!full);
    place(controls_[Go],fieldRight-goWidth-px(3),fieldY+px(3),goWidth,fieldH-px(6),!full);
    place(controls_[ReadPage],fieldRight+px(6),fieldY,px(80),h,!home && !full && t->file.empty());
    place(controls_[Bookmark],width_-edge-h,fieldY,h,h,!home && !full && t->file.empty());
    if (!t->file.empty() && !full) {
        field_.right=width_-edge;
        place(address_,fieldLeft+px(11),fieldY+(h-px(21))/2,field_.right-fieldLeft-goWidth-px(20),px(21));
        place(controls_[Go],field_.right-goWidth-px(3),fieldY+px(3),goWidth,h-px(6));
    }
    int linkWidth=std::min(px(142),(width_-2*edge)/3);
    int linkX=(width_-linkWidth*3)/2;
    for (int id:{ShowBookmarks,ShowHistory,OpenFile}) {
        place(controls_[id],linkX,field_.bottom+px(14),linkWidth,px(34),home);
        linkX+=linkWidth;
    }
    notice_rect_={};
    if (!t->notice.empty() && !full) {
        int y=home ? bar : top;
        int noticeH=width_<px(680) ? px(48) : px(32);
        notice_rect_={0,y,width_,y+noticeH};
        if (!home) top+=noticeH;
    }
    bounds_={0,top,width_,std::max(top+1,height_)};
    place(page_,0,top,width_,height_-top,!home);
    visibility(*t,t->live());
    if (auto* view = t->display()) {
        RECT r{}; GetClientRect(page_,&r);
        view->resize(r.right,r.bottom);
        update_scrollbar();
        GetClientRect(page_,&r);
        view->resize(r.right,r.bottom);
        update_scrollbar();
    } else ShowScrollBar(page_,SB_VERT,FALSE);
    if (!home) {
        load_profile::mark("layout_invalidate");
        InvalidateRect(page_,nullptr,FALSE);
    }
    InvalidateRect(window_,nullptr,FALSE);
    laying_out_=false;
    queue_layout_resources(*t);
    queue_resize();
}

void Browser::paint(HDC dc, RECT dirty) {
    fill(dc,dirty,colors_.paper);
    auto* t=current();
    if (!t || (fullscreen_ && !t->blank())) return;
    fill(dc,{0,0,width_,px(39)},colors_.rail);
    if (t->blank()) {
        text(dc,title_,colors_.ink,home_,L"Sentinel");
    } else {
        fill(dc,{0,px(86),width_,px(87)},colors_.line);
    }
    fill(dc,field_,colors_.field);
    bool focused=GetFocus()==address_;
    frame(dc,field_,focused ? colors_.accent : colors_.line,focused ? px(2) : 1);
    if (!IsRectEmpty(&notice_rect_)) {
        fill(dc,notice_rect_,colors_.tint);
        RECT r=notice_rect_;
        r.left+=px(14); r.right-=px(16);
        RECT size=r;
        DrawTextW(dc,t->notice.c_str(),-1,&size,DT_CALCRECT|DT_WORDBREAK|DT_NOPREFIX);
        r.top+=std::max<LONG>(0,(r.bottom-size.bottom)/2);
        text(dc,label_,colors_.ink,r,t->notice,DT_LEFT|DT_WORDBREAK|DT_END_ELLIPSIS);
    }
}

void Browser::paint_page(HDC dc, RECT dirty) {
    auto* t=current();
    if (t && t->display()) { t->display()->paint(dc,dirty); return; }
    fill(dc,dirty,colors_.paper);
    if (!t) return;
    RECT r{}; GetClientRect(page_,&r);
    int cx=r.right/2, cy=r.bottom/2, w=std::min<int>(px(260),cx-px(18));
    if (!t->message.empty()) {
        text(dc,label_,colors_.ink,{cx-w,cy-px(55),cx+w,cy-px(18)},L"Unable to open page");
        text(dc,ui_,colors_.muted,{cx-w,cy-px(14),cx+w,cy+px(70)},t->message,DT_CENTER|DT_WORDBREAK);
    } else text(dc,ui_,colors_.muted,r,L"Loading page…");
}

void Browser::draw_button(const DRAWITEMSTRUCT& item) {
    auto* t = current();
    if (!t || closing_) return;
    const int id=static_cast<int>(item.CtlID);
    RECT r=item.rcItem;
    auto dc=item.hDC;
    const bool enabled=!(item.itemState & ODS_DISABLED);
    const bool hover=enabled && (hovered_==item.hwndItem || (item.itemState & ODS_SELECTED));
    const bool rail = id>=TabBase || id==Menu || id==MoreTabs || id==NewTab;
    const bool active = id==TabBase+active_ || id==CloseTab;
    const bool accent = id==Go && t->blank();
    const bool link = id==ShowBookmarks || id==ShowHistory || id==OpenFile || id==Go;
    auto bg=rail && !active ? (hover?colors_.rail_hover:colors_.rail) : hover?colors_.tint:colors_.paper;
    auto fg=rail && !active ? colors_.rail_text : !enabled?colors_.muted:link?colors_.accent:colors_.ink;
    if (accent) { bg=hover ? (dark_?RGB(155,240,227):RGB(0,77,73)) : colors_.accent; fg=colors_.paper; }
    else if (id==Go && !hover) bg=colors_.field;
    if (id==Bookmark && enabled && library_.bookmarked(t->url)) fg=colors_.accent;
    fill(dc,r,bg);
    if (active) fill(dc,{0,0,r.right,px(3)},dark_?colors_.accent:RGB(10,141,128));
    wchar_t name[640]{}; GetWindowTextW(item.hwndItem,name,static_cast<int>(std::size(name)));
    const wchar_t* icon=nullptr;
    switch (id) {
    case NewTab: icon=L"\uE710"; break;
    case CloseTab: icon=L"\uE711"; break;
    case Menu: icon=L"\uE712"; break;
    case MoreTabs: icon=L"\uE70D"; break;
    case Back: icon=L"\uE72B"; break;
    case Forward: icon=L"\uE72A"; break;
    case Refresh: icon=t->loading?L"\uE711":L"\uE72C"; break;
    case Bookmark: icon=library_.bookmarked(t->url)?L"\uE735":L"\uE734"; break;
    }
    RECT copy=r;
    if (item.itemState&ODS_SELECTED) OffsetRect(&copy,0,1);
    if (id>=TabBase) {
        copy.left+=px(12); copy.right-=px(4);
        text(dc,label_,fg,copy,name,DT_LEFT|DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS);
    } else if (icon) text(dc,icons_,fg,copy,icon);
    else text(dc,label_,fg,copy,name);
    if (GetFocus()==item.hwndItem) {
        InflateRect(&r,-px(2),-px(2));
        frame(dc,r,rail&&!active ? colors_.rail_text : accent ? colors_.paper : colors_.accent,px(2));
    }
}

void Browser::set_fullscreen(bool value) {
    if (value==fullscreen_ || (value && (!current() || current()->blank()))) return;
    fullscreen_=value;
    if (value) {
        style_=static_cast<DWORD>(GetWindowLongPtrW(window_,GWL_STYLE));
        GetWindowPlacement(window_,&placement_);
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(MonitorFromWindow(window_,MONITOR_DEFAULTTONEAREST),&mi);
        auto& r=mi.rcMonitor;
        SetWindowLongPtrW(window_,GWL_STYLE,style_ & ~WS_OVERLAPPEDWINDOW);
        SetWindowPos(window_,HWND_TOP,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_FRAMECHANGED);
    } else {
        SetWindowLongPtrW(window_,GWL_STYLE,style_);
        SetWindowPlacement(window_,&placement_);
        SetWindowPos(window_,nullptr,0,0,0,0,SWP_FRAMECHANGED|SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER);
    }
    layout();
}

void Browser::show_menu(int action) {
    auto& t=*current();
    const bool canZoom=t.display()!=nullptr;
    constexpr UINT bookmarkBase=3000, historyBase=4000;
    std::vector<Text> bookmarks, history;
    auto entries = [](const auto& list, UINT base, auto& urls, const wchar_t* empty) {
        auto menu=CreatePopupMenu();
        if (list.empty()) AppendMenuW(menu,MF_STRING|MF_GRAYED,0,empty);
        for (const auto& item:list) {
            AppendMenuW(menu,MF_STRING,base+urls.size(),menu_text(item.title).c_str());
            urls.push_back(item.url);
        }
        return menu;
    };
    auto tablist = [&] {
        auto menu=CreatePopupMenu();
        for (int i=0; i<static_cast<int>(tabs_.size()); ++i)
            AppendMenuW(menu,MF_STRING|(active_==i?MF_CHECKED:0),TabBase+i,menu_text(caption(*tabs_[i])).c_str());
        return menu;
    };
    HMENU menu=nullptr;
    auto addItem=[&](int id, const wchar_t* name, bool enabled=true) {
        AppendMenuW(menu,enabled?MF_STRING:MF_STRING|MF_GRAYED,id,name);
    };
    auto sub=[&](HMENU popup, const wchar_t* name) { AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(popup),name); };
    auto line=[&] { AppendMenuW(menu,MF_SEPARATOR,0,nullptr); };
    auto saved=[&] { return entries(library_.bookmarks(),bookmarkBase,bookmarks,L"Press Ctrl+D on a page to save it."); };
    auto recent=[&] { return entries(library_.history(),historyBase,history,L"Pages you visit will appear here."); };
    if (action==ShowBookmarks) menu=saved();
    else if (action==ShowHistory) menu=recent();
    else if (action==MoreTabs || action==ShowTabs) menu=tablist();
    else {
        menu=CreatePopupMenu();
        addItem(NewTab,L"&New tab\tCtrl+T",tabs_.size()<max_tabs);
        addItem(Reopen,L"Reopen closed tab\tCtrl+Shift+T",!closed_.empty());
        sub(tablist(),L"All &tabs");
        line();
        addItem(OpenFile,L"&Open HTML in Reader…\tCtrl+O");
        sub(saved(),L"&Bookmarks\tCtrl+B");
        sub(recent(),L"&History\tCtrl+H");
        addItem(ClearHistory,L"Clear recent pages…",!closed_.empty() || !library_.history().empty());
        addItem(SavePage,L"&Save page as HTML…\tCtrl+S",canZoom);
        addItem(PrintPage,L"&Print…\tCtrl+P",canZoom);
        addItem(ConvertImage,L"Convert PNG to WebP…");
        if (t.web && loader_) {
            const auto site = SiteFilter::host(t.url);
            if (!site.empty()) addItem(BlockSite,loader_->enabled(site) ? L"Allow ads and trackers on this site" : L"Block ads and trackers on this site",!t.loading);
            addItem(ClearSiteData,L"Clear site &data…",!t.loading && web_address(t.url).has_value());
        }
        line();
        int scale=t.reader ? t.reader_scale : t.zoom;
        addItem(ZoomIn,L"Zoom &in\tCtrl++",canZoom && scale<(t.reader ? 250 : 500));
        addItem(ZoomOut,L"Zoom &out\tCtrl+-",canZoom && scale>(t.reader ? 50 : 25));
        addItem(ZoomReset,(L"Reset zoom ("+std::to_wstring(scale)+L"%)\tCtrl+0").c_str(),canZoom && scale!=100);
        addItem(Theme,dark_?L"Use &light theme":L"Use &dark theme");
        addItem(Fullscreen,fullscreen_ ? L"Exit &full screen\tF11" : L"&Full screen\tF11",!t.blank());
        line();
        addItem(CloseTab,L"&Close tab\tCtrl+W");
    }
    HWND anchor=action==MoreTabs ? controls_[MoreTabs] : action==ShowBookmarks || action==ShowHistory ? controls_[action] : controls_[Menu];
    if (!IsWindowVisible(anchor)) anchor=controls_[Menu];
    RECT pos{}; GetWindowRect(anchor,&pos);
    bool onRight=anchor==controls_[Menu] || anchor==controls_[MoreTabs];
    auto choice=TrackPopupMenuEx(menu,TPM_RETURNCMD|TPM_NONOTIFY|(onRight?TPM_RIGHTALIGN:TPM_LEFTALIGN),
        onRight?pos.right:pos.left,pos.bottom,window_,nullptr);
    DestroyMenu(menu);
    if (!choice || !current()) return;
    if (choice>=static_cast<int>(historyBase) && choice<static_cast<int>(historyBase+history.size())) navigate(*current(),history[choice-historyBase]);
    else if (choice>=static_cast<int>(bookmarkBase) && choice<static_cast<int>(bookmarkBase+bookmarks.size())) navigate(*current(),bookmarks[choice-bookmarkBase]);
    else command(choice);
}
}
