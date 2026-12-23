#include "browser.h"
#include <utility>

namespace sbl {
namespace {
constexpr unsigned requests_per_page = 4;

void remember(std::vector<HistoryEntry>& stack, const Tab& tab) {
    if (!tab.web_url() || tab.url.size()>8192) return;
    if (stack.size()==100) stack.erase(stack.begin());
    stack.push_back({tab.url, tab.history_state, tab.document_id});
}

std::wstring_view without_hash(std::wstring_view url) { return url.substr(0,url.find(L'#')); }

void anchor(Tab& tab) {
    auto* view = tab.display();
    const auto at = tab.url.find(L'#');
    if (!view) return;
    if (at == Text::npos || at+1 == tab.url.size()) view->scroll_to(0);
    else view->scroll_anchor(utf8(tab.url.substr(at+1)));
}

Text caption_text(std::string_view title) {
    auto result = wide(title.substr(0,1024));
    for (auto& ch : result) if (ch < 32) ch = L' ';
    if (result.size()>240) result.resize(240);
    return result;
}
}

void Tab::release_web() {
    if (load) load->stop.request_stop();
    load.reset();
    web.reset();
    loading = visible = suspended = false;
    sleep_at = 0;
}

Tab::~Tab() { release_web(); }

void Browser::fail(Tab& t, const wchar_t* message) {
    t.message = message;
    t.release_web();
    leave_reader(t);
    refresh(t,true);
    arm_sleep();
}

void Browser::travel(Tab& t, bool back) {
    auto& from = back ? t.past : t.future;
    if (from.empty()) return;
    remember(back ? t.future : t.past,t);
    auto entry = std::move(from.back());
    from.pop_back();
    t.history_state = std::move(entry.state);
    if (t.web && !t.loading && t.document_id == entry.document && same_web_origin(t.url,entry.url)) {
        location_changed(t,std::move(entry.url),true);
        return;
    }
    t.document_id = entry.document;
    navigate(t,std::move(entry.url),Navigation::Traverse);
}

void Browser::location_changed(Tab& t, Text url, bool traversal) {
    t.url=std::move(url);
    t.draft.clear();
    t.dirty=false;
    t.notice.clear();
    if (t.web->document.base.empty()) t.web->data.base=t.url;
    if (&t==current()) set_address(t.url);
    anchor(t);
    refresh(t,true);
    // A hashchange or popstate handler can replace this page.
    if (t.web && t.web->script) apply(t,t.web->script->location(utf8(t.url),t.history(),traversal));
}

void Browser::navigate(Tab& t, Text url, Navigation mode, std::optional<std::string> post) {
    if ((!url.starts_with(L"https://") && !url.starts_with(L"http://")) || url.size()>8192 || (post && post->size()>1024*1024)) {
        t.notice=L"This address or form cannot be opened.";
        refresh(t,true);
        return;
    }
    const bool fragment = (mode==Navigation::Open || mode==Navigation::Replace) && t.web && !t.loading && !post &&
                          without_hash(url)==without_hash(t.url) && (url!=t.url || url.find(L'#')!=Text::npos);
    if (fragment && url==t.url) {
        anchor(t);
        refresh(t,true);
        return;
    }
    if (mode==Navigation::Open) {
        if (url!=t.url) remember(t.past,t);
        t.future.clear();
    }
    if (mode==Navigation::Open || mode==Navigation::Replace) {
        t.history_state.clear();
        if (!fragment) t.document_id=t.next_document_id++;
    }
    if (fragment) {
        location_changed(t,std::move(url),false);
        return;
    }
    t.draft.clear();
    t.dirty=false;
    t.notice.clear();
    t.url=std::move(url);
    if (&t==current()) set_address(t.url);
    leave_reader(t);
    t.release_web();
    t.file.clear(); t.title.clear(); t.message.clear();
    t.loading=true;
    t.load=std::make_shared<Load>(t.id);
    refresh(t,true);
    if (&t==current()) focus_page();
    if (!loader_) loader_=std::make_unique<Loader>(window_,profile_);
    if (!loader_->submit({t.load,Kind::Page,t.url,{},0,std::move(post)}))
        fail(t,L"Too many pages are loading. Try again in a moment.");
}

void Browser::popup(Tab& opener, Text url, std::optional<std::string> post) {
    if (url.empty()) return;
    if (auto* tab=add()) {
        tab->opener=opener.id;
        opener.sleep_at=0;
        navigate(*tab,std::move(url),Navigation::Open,std::move(post));
    }
}

void Browser::queue_resources(Tab& t) {
    auto& page=*t.web;
    auto& resources=page.document.resources;
    page.data.image_slots=max_resources-resources.size();
    for (unsigned i=0;i<resources.size();++i) {
        auto& resource=resources[i];
        if (resource.kind==Resource::Inline || resource.value.empty() || resource.value.size()>8192) continue;
        Kind kind;
        Text url;
        switch (resource.kind) {
        case Resource::Style: case Resource::Image: {
            const auto key=page.data.resource_key(resource.value);
            if (key.empty()) continue;
            kind=resource.kind==Resource::Style ? Kind::Style : Kind::Image;
            if (kind==Kind::Style ? !page.data.styles.try_emplace(key).second : !page.data.images.try_emplace(key).second) continue;
            url=wide(key);
            break;
        }
        case Resource::ScriptFile: kind=Kind::Code; break;
        case Resource::Frame: kind=Kind::Frame; break;
        default: continue;
        }
        if (url.empty()) url=resolve_link(page.data.base,wide(resource.value));
        if (url.empty()) continue;
        Job job{t.load,kind,std::move(url),t.url,i,{}};
        if (kind==Kind::Code || kind==Kind::Style) {
            page.pending.insert(page.pending.begin()+page.critical,std::move(job));
            ++page.critical;
        } else page.pending.push_back(std::move(job));
    }
    send_jobs(t);
    if (!page.critical) start_scripts(t);
    else {
        // Show the original document while waiting for slow external code or styles.
        page.render_at=GetTickCount64()+150;
        arm_sleep();
    }
}

void Browser::queue_images(Tab& t) {
    if (!t.live() || !t.web->view) return;
    auto& page=*t.web;
    auto requests=page.view->take_image_requests();
    if (requests.empty()) return;
    for (auto& key:requests) {
        if (!page.data.image_slots || page.data.pixel_bytes>=image_budget || !t.load->remaining) break;
        if (!page.data.images.try_emplace(key).second) continue;
        --page.data.image_slots;
        page.pending.push_back({t.load,Kind::Image,wide(key),t.url,0,{}});
    }
    send_jobs(t);
}

void Browser::send_jobs(Tab& t) {
    auto& page=*t.web;
    while (page.in_flight<requests_per_page && !page.pending.empty()) {
        if (!loader_->submit(page.pending.front())) break;
        page.pending.pop_front();
        ++page.in_flight;
    }
}

void Browser::received(Result result) {
    const auto& job=result.job;
    auto* tab=find(job.load->tab);
    if (!tab || tab->load!=job.load || job.load->stop.stop_requested()) return;
    auto& t=*tab;
    auto& reply=result.reply;
    if (job.kind==Kind::Page) {
        if (!reply.error.empty()) { fail(t,reply.error.c_str()); return; }
        if (result.document.markup.empty()) { fail(t,L"The site did not return a readable page."); return; }
        if (!same_web_origin(t.url,reply.url)) {
            t.history_state.clear();
            t.document_id=t.next_document_id++;
        }
        t.url=std::move(reply.url);
        if (&t==current() && !t.dirty) set_address(t.url);
        t.web=std::make_shared<LivePage>();
        auto& page=*t.web;
        page.document=std::move(result.document);
        page.data.base=resolve_link(t.url,wide(page.document.base));
        if (page.data.base.empty() || page.data.base.size()>8192) page.data.base=t.url;
        t.title=caption_text(page.document.title);
        queue_resources(t);
    } else if (t.web) {
        auto& page=*t.web;
        --page.in_flight;
        if (job.kind==Kind::Fetch) {
            if (page.script) apply(t,page.script->response(job.index,static_cast<int>(reply.status),reply.body));
        } else {
            switch (job.kind) {
            case Kind::Code: {
                auto& resource=page.document.resources.at(job.index);
                resource.kind=Resource::Inline;
                resource.value=std::move(reply.body);
                --page.critical;
                break;
            }
            case Kind::Style:
                if (!reply.body.empty()) page.data.styles.at(utf8(job.url))={std::move(reply.body),utf8(reply.url)};
                --page.critical;
                break;
            case Kind::Image:
                if (!result.image.pixels.empty()) {
                    page.data.pixel_bytes+=result.image.pixels.size();
                    page.data.images.at(utf8(job.url))=std::move(result.image);
                    changed(t);
                }
                break;
            case Kind::Frame:
                if (page.document.append_frame(result.document.markup)) changed(t);
                break;
            default: break;
            }
            if (!page.critical && !page.started) start_scripts(t);
        }
        if (t.load==job.load && t.web) {
            send_jobs(t);
            if (t.web->started && !t.web->in_flight && t.web->pending.empty())
                std::vector<Resource>{}.swap(t.web->document.resources);
        }
    }
    // A full global queue can leave a page with no request in flight to wake it up.
    for (auto& other:tabs_) if (other->web && !other->web->in_flight && !other->web->pending.empty()) send_jobs(*other);
}

ScriptViewport Browser::script_viewport() const {
    RECT r{};
    GetClientRect(page_,&r);
    return {std::max<int>(1,r.right),std::max<int>(1,r.bottom),dpi_};
}

void Browser::queue_resize() {
    auto* t=current();
    if (resize_posted_ || minimized_ || closing_ || !t || !t->live() || !t->web->script) return;
    // A handler can navigate. Wait until layout and its callers release their references.
    if (t->web->viewport!=script_viewport()) resize_posted_=PostMessageW(window_,ViewportChanged,0,0)!=FALSE;
}

void Browser::start_scripts(Tab& t) {
    auto& page=*t.web;
    auto& doc=page.document;
    const auto token=t.load;
    page.started=true;
    t.visible=true;
    if (!doc.nodes.empty()) {
        std::vector<std::string> code;
        for (auto& item:doc.resources)
            if (item.kind==Resource::Inline && !item.value.empty()) code.push_back(std::move(item.value));
        page.script=std::make_unique<Script>();
        page.viewport=script_viewport();
        const auto edits=page.view ? page.view->edited_controls() : std::vector<std::pair<unsigned,std::string>>{};
        auto update=page.script->start(utf8(t.url),doc.title,doc.nodes,code,page.viewport,edits,t.history());
        std::string{}.swap(doc.nodes);
        apply(t,std::move(update));
        if (t.load!=token) return;
    }
    t.loading=false;
    if (!render(t)) return;
    if (t.url.find(L'#')!=Text::npos) anchor(t);
    library_.visit({t.url,t.title});
    visibility(t,&t==current() && !minimized_);
    refresh(t,true);
    arm_sleep();
}

bool Browser::render(Tab& t, bool preserve) {
    auto& page=*t.web;
    page.render_at=0;
    if (!page.view) page.view=std::make_unique<Reader>();
    auto& view=*page.view;
    const int y=preserve ? view.scroll() : 0, old_height=view.height();
    RECT r{}; GetClientRect(page_,&r);
    view.resize(std::max(1L,r.right),std::max(1L,r.bottom));
    const auto& html=page.document.markup;
    const auto& frames=page.document.frames;
    auto combined=frames.empty() ? std::string{} : html+frames;
    if (!view.load_page(combined.empty() ? html : combined,page.data,MulDiv(px(16),t.zoom,100),preserve)) {
        fail(t,L"The page could not be drawn. Try reloading it."); return false;
    }
    if (y) view.scroll_to(MulDiv(y,view.height(),std::max(1,old_height)));
    if (&t==current() && t.live()) layout();
    return true;
}

void Browser::changed(Tab& t) {
    if (!t.web->render_at) t.web->render_at=GetTickCount64()+45;
    arm_sleep();
}

bool Browser::apply(Tab& t, ScriptUpdate update, bool gesture) {
    auto& page=*t.web;
    if (update.interrupted) {
        page.script.reset();
        page.tick_at=0;
        t.notice=L"Scripts stopped at the page limit. Some controls may be unavailable.";
        refresh(t,true);
        // An interrupted handler cannot report whether it cancelled the pending action.
        return true;
    }
    page.tick_at=update.next_ms<0 ? 0 : GetTickCount64()+std::max(t.visible ? 10 : 1000,update.next_ms);
    if (!update.html.empty() && update.html.size()<=markup_limit) {
        const bool replaced=page.document.replace_markup(std::move(update.html));
        if (page.view) page.view->accept_script_snapshot();
        if (!t.loading && (replaced || update.controls_changed)) {
            // Script assignments must be visible to the next input, even when a
            // validator restored the original markup. Coalesce layout-only updates.
            if (update.controls_changed && page.view) {
                if (!render(t)) return true;
            } else changed(t);
        }
    }
    auto title=caption_text(update.title);
    if (t.title!=title) { t.title=std::move(title); refresh(t); }
    if (update.close && t.opener) {
        PostMessageW(window_,CloseById,t.id,0);
        return true;
    }
    bool scroll_to_hash=false;
    for (auto& change : update.navigations) {
        using Nav = ScriptNavigation;
        if (change.mode==Nav::Reload) {
            navigate(t,t.url,Navigation::Reload);
            return true;
        }
        const bool state=change.mode==Nav::PushState || change.mode==Nav::ReplaceState;
        if (!state && (without_hash(change.url)!=without_hash(t.url) || change.url==t.url)) {
            navigate(t,std::move(change.url),change.mode==Nav::Replace ? Navigation::Replace : Navigation::Open);
            return true;
        }
        if (change.mode==Nav::Assign || change.mode==Nav::PushState) {
            remember(t.past,t);
            t.future.clear();
        }
        t.url=std::move(change.url);
        t.history_state=std::move(change.state);
        scroll_to_hash=!state;
    }
    if (!update.navigations.empty()) {
        if (page.document.base.empty()) page.data.base=t.url;
        if (&t==current() && !t.dirty) set_address(t.url);
        if (scroll_to_hash && t.live()) anchor(t);
        refresh(t,scroll_to_hash && t.live());
    }
    for (auto& fetch:update.fetches) {
        const auto& base=page.document.base.empty() ? fetch.document_url : page.data.base;
        auto url=resolve_link(base,wide(fetch.url));
        page.pending.push_front({t.load,Kind::Fetch,std::move(url),std::move(fetch.document_url),fetch.id,{},fetch.head_only});
    }
    if (!update.fetches.empty()) send_jobs(t);
    arm_sleep();
    if (gesture && !update.popup.empty() && &t==current()) {
        popup(t,resolve_link(page.data.base,wide(update.popup)));
        return true;
    }
    return update.prevented;
}

void Browser::toggle_reader(Tab& t) {
    if (!t.web || t.loading) return;
    if (t.reader) {
        leave_reader(t);
        refresh(t,true);
        focus_page();
    } else show_reader(t,article(t.web->document.markup));
}

bool Browser::has_popup(const Tab& t) const {
    return std::any_of(tabs_.begin(),tabs_.end(),[&](const auto& tab){return tab->opener==t.id;});
}

void Browser::detach_popup(Tab& t) {
    auto* opener=find(std::exchange(t.opener,0U));
    if (opener && !opener->visible) visibility(*opener,false);
    for (auto& other:tabs_) if (other->opener==t.id) other->opener=0;
}

void Browser::visibility(Tab& t, bool show) {
    if (t.reader && (&t!=current() || minimized_)) t.reader->discard_surface();
    if (!t.web) return;
    if (!show && t.web->view) t.web->view->discard_surface();
    if (!t.web->started) return;
    if (show) {
        t.sleep_at=0;
        if (t.suspended) { t.suspended=false; refresh(t); }
    } else if (!t.suspended && !t.sleep_at && !has_popup(t)) t.sleep_at=GetTickCount64()+idle_delay;
    if (t.visible!=show) {
        t.visible=show;
        if (t.web->script) apply(t,t.web->script->event(0,show ? "visible" : "hidden"));
    }
    arm_sleep();
}

void Browser::arm_sleep() {
    if (closing_) return;
    ULONGLONG next=0;
    auto include=[&](ULONGLONG at) { if (at && (!next || at<next)) next=at; };
    for (const auto& t:tabs_) {
        include(t->sleep_at);
        if (t->web && !t->suspended) {
            include(t->web->tick_at);
            if (t.get()==current() && !t->reader && !minimized_) include(t->web->render_at);
        }
    }
    if (next==timer_due_) return;
    timer_due_=next;
    if (!next) { KillTimer(window_,SleepTimer); return; }
    const auto now=GetTickCount64();
    SetTimer(window_,SleepTimer,static_cast<UINT>(next>now ? next-now : 1),nullptr);
}

void Browser::sleep_idle() {
    KillTimer(window_,SleepTimer);
    timer_due_=0;
    const auto now=GetTickCount64();
    for (auto& item:tabs_) {
        auto& t=*item;
        if (t.sleep_at && t.sleep_at<=now) {
            t.sleep_at=0;
            if (t.web && !t.visible && !has_popup(t)) { t.suspended=true; refresh(t); }
        }
        if (!t.web || t.suspended) continue;
        if (t.web->tick_at && t.web->tick_at<=now && t.web->script) apply(t,t.web->script->tick());
        if (t.web && t.web->render_at && t.web->render_at<=now && &t==current() && !t.reader && !minimized_) {
            render(t);
        }
    }
    arm_sleep();
}
}
