#include "video.h"
#include "mp4.h"
#include <commctrl.h>
#include "mf_platform.h"
#include <mfmediaengine.h>
#include <shlwapi.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <new>

namespace sbl {
namespace {
using Microsoft::WRL::ComPtr;
constexpr UINT media_event=WM_APP+16;
constexpr wchar_t player_class[]=L"SentinelVideo";

using media::platform;

// Media callbacks can outlive the window. Send only scalar events and check a per-player ID
// on the UI thread, including when Windows has recycled the window handle.
class Notify final : public IMFMediaEngineNotify {
    std::atomic<ULONG> refs_{1};
    HWND window_;
    UINT_PTR id_;
public:
    Notify(HWND window, UINT_PTR id) : window_(window), id_(id) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void** object) override {
        if (!object) return E_POINTER;
        *object=nullptr;
        if (iid!=__uuidof(IUnknown) && iid!=__uuidof(IMFMediaEngineNotify)) return E_NOINTERFACE;
        *object=static_cast<IMFMediaEngineNotify*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        auto left=--refs_;
        if (!left) delete this;
        return left;
    }
    HRESULT STDMETHODCALLTYPE EventNotify(DWORD event,DWORD_PTR param,DWORD) override {
        if (event==MF_MEDIA_ENGINE_EVENT_NOTIFYSTABLESTATE) SetEvent(reinterpret_cast<HANDLE>(param));
        else PostMessageW(window_,media_event,id_,event);
        return S_OK;
    }
};

unsigned seconds(double t) {
    return std::isfinite(t) && t>0 ? static_cast<unsigned>(std::min(t,359999.0)) : 0;
}
}

struct Video::Impl {
    HWND parent, window=nullptr, canvas=nullptr, play=nullptr, mute=nullptr, close=nullptr, status=nullptr, seek=nullptr;
    HFONT font=nullptr;
    UINT dpi=0;
    UINT_PTR id;
    std::stop_source cancel;
    ComPtr<IMFMediaEngineEx> engine;
    bool muted, loop, started=false, ready=false;
    unsigned seeks=0;
    int availableWidth=0, availableHeight=0;

    Impl(HWND page,bool silent,bool repeat) : parent(page), muted(silent), loop(repeat) {
        static UINT_PTR next_id=0;
        id=++next_id;
        INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_BAR_CLASSES};
        if (!InitCommonControlsEx(&controls)) return;
        auto instance=GetModuleHandleW(nullptr);
        WNDCLASSW cls{};
        cls.hInstance=instance;
        cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        cls.hbrBackground=GetSysColorBrush(COLOR_BTNFACE);
        cls.lpszClassName=player_class;
        cls.lpfnWndProc=dispatch;
        if (!RegisterClassW(&cls) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return;
        window=CreateWindowExW(WS_EX_CONTROLPARENT,player_class,L"Video player",WS_CHILD|WS_CLIPCHILDREN,
                               0,0,1,1,page,nullptr,instance,this);
        if (!window) return;
        auto child=[&](const wchar_t* name,const wchar_t* text,UINT_PTR control,DWORD style) {
            return CreateWindowExW(0,name,text,WS_CHILD|WS_VISIBLE|style,0,0,1,1,window,
                                   reinterpret_cast<HMENU>(control),instance,nullptr);
        };
        canvas=child(L"STATIC",L"Video",5,SS_BLACKRECT);
        play=child(L"BUTTON",L"Play",1,WS_TABSTOP|WS_DISABLED);
        mute=child(L"BUTTON",muted ? L"Unmute" : L"Mute",2,WS_TABSTOP|WS_DISABLED);
        close=child(L"BUTTON",L"Close",3,WS_TABSTOP);
        status=child(L"STATIC",L"Loading video…",4,SS_CENTERIMAGE|SS_NOPREFIX|SS_ENDELLIPSIS);
        seek=child(TRACKBAR_CLASSW,L"Video position",6,TBS_NOTICKS|WS_TABSTOP|WS_DISABLED);
        if (!canvas || !play || !mute || !close || !status || !seek || !SetWindowSubclass(canvas,paint,1,reinterpret_cast<DWORD_PTR>(this))) {
            dismiss();
            return;
        }
        SendMessageW(seek,TBM_SETRANGE,TRUE,MAKELPARAM(0,1000));
        resize();
        SetFocus(close);
    }
    ~Impl() { dismiss(); }

    void release() {
        ready=false;
        if (engine) {
            auto player=std::move(engine);
            player->Shutdown();
        }
        if (started) { started=false; platform().stop(); }
    }
    void dismiss() {
        cancel.request_stop();
        release();
        if (window) DestroyWindow(window);
        if (font) { DeleteObject(font); font=nullptr; }
    }
    void fail(const wchar_t* label=L"Video unavailable. Try another MP4.") {
        release();
        if (!window) return;
        KillTimer(window,1);
        for (auto control:{play,mute,seek}) EnableWindow(control,FALSE);
        SetWindowTextW(status,label);
        if (IsChild(window,GetFocus())) SetFocus(close);
        InvalidateRect(canvas,nullptr,TRUE);
    }
    void resize() {
        if (!window) return;
        RECT r{};
        GetClientRect(parent,&r);
        const auto scale=GetDpiForWindow(parent);
        if (scale!=dpi) {
            dpi=scale;
            auto old=font;
            font=CreateFontW(-MulDiv(15,dpi,96),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
            for (auto control:{play,mute,close,status}) SendMessageW(control,WM_SETFONT,reinterpret_cast<WPARAM>(font),TRUE);
            if (old) DeleteObject(old);
        }
        SetWindowPos(window,HWND_TOP,0,0,r.right,r.bottom,SWP_NOACTIVATE|SWP_SHOWWINDOW);
        const auto px=[&](int v){return MulDiv(v,dpi,96);};
        const int gap=px(8), button=px(82), height=px(32), w=r.right;
        const int y=r.bottom-height-gap;
        const bool narrow=w<px(615);
        const int line=y-(narrow ? height : 0);
        availableWidth=std::max(1,w);
        availableHeight=std::max(1,line-px(36));
        MoveWindow(seek,gap,line-px(32),std::max(1,w-2*gap),px(28),TRUE);
        MoveWindow(play,gap,y,button,height,TRUE);
        MoveWindow(mute,2*gap+button,y,button,height,TRUE);
        MoveWindow(close,w-gap-button,y,button,height,TRUE);
        MoveWindow(status,narrow ? gap : 3*gap+2*button,line,narrow ? w-2*gap : w-5*gap-3*button,height,TRUE);
        if (ready) fit();
        else MoveWindow(canvas,0,0,availableWidth,availableHeight,TRUE);
    }
    void fit() {
        if (!ready || !engine) return;
        DWORD w=0,h=0;
        if (FAILED(engine->GetVideoAspectRatio(&w,&h)) || !w || !h) { fail(); return; }
        const double scale=std::min(double(availableWidth)/w,double(availableHeight)/h);
        const int width=std::max(1,int(std::lround(w*scale))),height=std::max(1,int(std::lround(h*scale)));
        RECT r{0,0,width,height};
        const MFARGB black{0,0,0,255};
        if (!MoveWindow(canvas,(availableWidth-width)/2,(availableHeight-height)/2,width,height,FALSE) ||
            FAILED(engine->UpdateVideoStream(nullptr,&r,&black))) { fail(); return; }
        InvalidateRect(window,nullptr,TRUE);
        InvalidateRect(canvas,nullptr,FALSE);
    }
    bool open(std::string_view bytes) {
        if (!playable_mp4(bytes)) return false;
        auto& api=platform();
        if (!api.start || !api.stop || !api.stream || !api.attributes || FAILED(api.start(MF_VERSION,MFSTARTUP_FULL))) return false;
        started=true;
        ComPtr<IMFMediaEngineClassFactory> factory;
        ComPtr<IMFAttributes> config;
        ComPtr<IMFMediaEngineNotify> notify;
        notify.Attach(new (std::nothrow) Notify(window,id));
        ComPtr<IMFMediaEngine> base;
        if (!notify || FAILED(CoCreateInstance(CLSID_MFMediaEngineClassFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))) ||
            FAILED(api.attributes(&config,2)) || FAILED(config->SetUnknown(MF_MEDIA_ENGINE_CALLBACK,notify.Get())) ||
            FAILED(config->SetUINT64(MF_MEDIA_ENGINE_PLAYBACK_HWND,reinterpret_cast<UINT64>(canvas))) ||
            FAILED(factory->CreateInstance(MF_MEDIA_ENGINE_DISABLE_LOCAL_PLUGINS,config.Get(),&base)) ||
            FAILED(base.As(&engine))) return false;
        ComPtr<IStream> memory;
        memory.Attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(bytes.data()),static_cast<UINT>(bytes.size())));
        ComPtr<IMFByteStream> stream;
        ComPtr<IMFAttributes> attributes;
        if (!memory || FAILED(api.stream(memory.Get(),&stream)) || FAILED(stream.As(&attributes)) ||
            FAILED(attributes->SetString(MF_BYTESTREAM_CONTENT_TYPE,L"video/mp4")) || FAILED(engine->SetMuted(muted)) ||
            FAILED(engine->SetLoop(loop))) return false;
        // The decoder gets only our byte stream and a fixed format hint, never the site's URL.
        BSTR hint=SysAllocString(L"memory.mp4");
        if (!hint) return false;
        const auto result=engine->SetSourceFromByteStream(stream.Get(),hint);
        SysFreeString(hint);
        return SUCCEEDED(result) && SetTimer(window,1,15000,nullptr)!=0;
    }
    void update() {
        if (!ready || !engine) return;
        const auto position=engine->GetCurrentTime(), duration=engine->GetDuration();
        // Window-local diagnostics use the renderer's counters, not timer ticks.
        PROPVARIANT frames{};
        if (SUCCEEDED(engine->GetStatistics(MF_MEDIA_ENGINE_STATISTIC_FRAMES_RENDERED,&frames))) {
            if (frames.vt==VT_UI4) SetPropW(window,L"Sentinel.Video.Rendered",reinterpret_cast<HANDLE>(UINT_PTR(frames.ulVal)));
            if (frames.vt==VT_UI8) SetPropW(window,L"Sentinel.Video.Rendered",reinterpret_cast<HANDLE>(frames.uhVal.QuadPart));
        }
        PropVariantClear(&frames);
        if (std::isfinite(position) && position>=0 && position<360000)
            SetPropW(window,L"Sentinel.Video.PositionMs",reinterpret_cast<HANDLE>(UINT_PTR(position*1000)));
        SetPropW(window,L"Sentinel.Video.Loop",reinterpret_cast<HANDLE>(UINT_PTR(engine->GetLoop()!=FALSE)));
        const auto now=seconds(position), end=seconds(duration);
        const bool ended=engine->IsEnded()!=FALSE, paused=engine->IsPaused()!=FALSE;
        wchar_t text[80]{};
        swprintf_s(text,L"%s %u:%02u / %u:%02u",ended ? L"Ended" : paused ? L"Paused" : L"Playing",now/60,now%60,end/60,end%60);
        SetWindowTextW(status,text);
        SetWindowTextW(play,ended ? L"Replay" : paused ? L"Play" : L"Pause");
        SetWindowTextW(mute,engine->GetMuted() ? L"Unmute" : L"Mute");
        if (GetCapture()!=seek && std::isfinite(position) && std::isfinite(duration) && duration>0)
            SendMessageW(seek,TBM_SETPOS,TRUE,static_cast<LPARAM>(1000*std::clamp(position/duration,0.,1.)));
    }
    void event(DWORD kind) {
        if (!engine) return;
        if (kind==MF_MEDIA_ENGINE_EVENT_ERROR || kind==MF_MEDIA_ENGINE_EVENT_STREAMRENDERINGERROR) { fail(); return; }
        if (kind==MF_MEDIA_ENGINE_EVENT_CANPLAY || kind==MF_MEDIA_ENGINE_EVENT_FORMATCHANGE) {
            DWORD w=0,h=0;
            if (!engine->HasVideo() || FAILED(engine->GetNativeVideoSize(&w,&h)) || !w || !h || w>1920 || h>1920 || w*h>1920*1080) {
                fail(); return;
            }
            if (!ready && kind==MF_MEDIA_ENGINE_EVENT_CANPLAY) {
                KillTimer(window,1);
                ready=true;
                for (auto control:{play,mute,seek}) EnableWindow(control,TRUE);
                if (GetFocus()==close) SetFocus(play);
                if (FAILED(engine->Play())) { fail(); return; }
            }
            fit();
        }
        if (kind==MF_MEDIA_ENGINE_EVENT_SEEKED && ready && !engine->IsSeeking()) {
            update();
            SetPropW(window,L"Sentinel.Video.Seeks",reinterpret_cast<HANDLE>(UINT_PTR(++seeks)));
            return;
        }
        if (kind==MF_MEDIA_ENGINE_EVENT_PLAYING || kind==MF_MEDIA_ENGINE_EVENT_PAUSE || kind==MF_MEDIA_ENGINE_EVENT_ENDED ||
            kind==MF_MEDIA_ENGINE_EVENT_TIMEUPDATE || kind==MF_MEDIA_ENGINE_EVENT_VOLUMECHANGE || kind==MF_MEDIA_ENGINE_EVENT_SEEKED) update();
    }
    void seek_to(double time) {
        if (!ready || !engine) return;
        const double duration=engine->GetDuration();
        if (!std::isfinite(time) || !std::isfinite(duration) || duration<=0 ||
            FAILED(engine->SetCurrentTime(std::clamp(time,0.,duration)))) fail(L"Could not seek in this video.");
    }
    void action(unsigned control) {
        if (control==3) {
            SetFocus(parent);
            dismiss();
            return;
        }
        if (!ready || !engine) return;
        HRESULT result=S_OK;
        if (control==1) {
            if (engine->IsEnded()) {
                result=engine->SetCurrentTime(0);
                if (SUCCEEDED(result)) result=engine->Play();
            } else result=engine->IsPaused() ? engine->Play() : engine->Pause();
        } else if (control==2) result=engine->SetMuted(!engine->GetMuted());
        if (FAILED(result)) fail();
        else update();
    }
    static LRESULT CALLBACK paint(HWND hwnd,UINT message,WPARAM w,LPARAM l,UINT_PTR,DWORD_PTR data) {
        auto* self=reinterpret_cast<Impl*>(data);
        if (message==WM_PAINT && self->ready && self->engine) {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd,&ps);
            const HRESULT result=self->engine->UpdateVideoStream(nullptr,nullptr,nullptr);
            EndPaint(hwnd,&ps);
            if (FAILED(result)) self->fail();
            return 0;
        }
        if (message==WM_NCDESTROY) RemoveWindowSubclass(hwnd,paint,1);
        return DefSubclassProc(hwnd,message,w,l);
    }
    static LRESULT CALLBACK dispatch(HWND hwnd,UINT message,WPARAM w,LPARAM l) {
        auto* self=reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
        if (message==WM_NCCREATE) {
            self=static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
        }
        if (self) switch (message) {
        case media_event: if (w==self->id) self->event(static_cast<DWORD>(l)); return 0;
        case WM_TIMER: if (w==1 && !self->ready) self->fail(); return 0;
        case WM_COMMAND: if (HIWORD(w)==BN_CLICKED) self->action(LOWORD(w)); return 0;
        case WM_HSCROLL:
            if (self->ready && self->engine && reinterpret_cast<HWND>(l)==self->seek && LOWORD(w)!=TB_THUMBTRACK && LOWORD(w)!=TB_ENDTRACK) {
                double duration=self->engine->GetDuration();
                self->seek_to(duration*SendMessageW(self->seek,TBM_GETPOS,0,0)/1000.);
            }
            return 0;
        case WM_CLOSE: self->action(3); return 0;
        case WM_NCDESTROY:
            for (auto key:{L"Sentinel.Video.Rendered",L"Sentinel.Video.PositionMs",L"Sentinel.Video.Seeks",L"Sentinel.Video.Loop"}) RemovePropW(hwnd,key);
            SetWindowLongPtrW(hwnd,GWLP_USERDATA,0);
            self->window=nullptr;
            break;
        }
        return DefWindowProcW(hwnd,message,w,l);
    }
};

Video::Video(HWND parent,bool muted,bool loop) : impl_(std::make_unique<Impl>(parent,muted,loop)) {}
Video::~Video()=default;
bool Video::active() const { return impl_->window!=nullptr; }
bool Video::owns(HWND target) const { return active() && (impl_->window==target || IsChild(impl_->window,target)); }
void Video::resize() { impl_->resize(); }
void Video::focus() { if (active()) SetFocus(impl_->ready ? impl_->play : impl_->close); }
std::stop_token Video::token() const { return impl_->cancel.get_token(); }
void Video::load(std::string_view bytes,bool blocked) {
    if (!active()) return;
    if (blocked) impl_->fail(L"Video unavailable. This site is blocked.");
    else if (!impl_->open(bytes)) impl_->fail();
}
bool Video::keyboard(const MSG& msg) {
    if (impl_->ready && impl_->engine) {
        switch (msg.wParam) {
        case VK_HOME: impl_->seek_to(0); return true;
        case VK_END: impl_->seek_to(impl_->engine->GetDuration()); return true;
        case VK_LEFT: case VK_RIGHT:
            impl_->seek_to(impl_->engine->GetCurrentTime()+(msg.wParam==VK_LEFT ? -1. : 1.)); return true;
        }
    }
    if (msg.wParam==VK_TAB) {
        auto next=GetNextDlgTabItem(impl_->window,owns(msg.hwnd) ? msg.hwnd : nullptr,GetKeyState(VK_SHIFT)<0);
        if (next) SetFocus(next);
        return true;
    }
    if (msg.wParam==VK_RETURN || msg.wParam==VK_SPACE) {
        const auto control=GetDlgCtrlID(msg.hwnd);
        impl_->action(control==2 || control==3 ? control : 1);
        return true;
    }
    return false;
}
}
