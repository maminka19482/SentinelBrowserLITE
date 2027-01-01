#include "browser.h"
#include "load_profile.h"
#include <utility>

namespace sbl {
namespace {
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
    if (at == Text::npos || at+1 == tab.url.size()) {
        view->scroll_anchor({});
        view->scroll_to(0);
    }
    else view->scroll_anchor(utf8(tab.url.substr(at+1)));
}

Text caption_text(std::string_view title) {
    auto result = wide(title.substr(0,1024));
    for (auto& ch : result) if (ch < 32) ch = L' ';
    if (result.size()>240) result.resize(240);
    return result;
}

Job module_job(const Tab& tab, Kind kind, const ModuleKey& target, unsigned index = 0) {
    Job job{tab.load,kind,wide(target.url),tab.url,index,{}};
    job.module_type=target.type;
    return job;
}

const wchar_t* resource_notice(const Result& result) {
    switch (result.job.kind) {
    case Kind::Code: case Kind::DynamicCode:
        // Empty successful scripts are accepted, while MIME/status/size failures are not.
        if (!result.script_accepted) return L"A script could not be loaded. This page may not work.";
        break;
    case Kind::Module: case Kind::DynamicModule:
        if (!result.imports) return L"A script could not be loaded. This page may not work.";
        break;
    case Kind::Style: case Kind::ImportedStyle:
        if (result.reply.status < 200 || result.reply.status >= 300 || !result.reply.error.empty())
            return L"A stylesheet could not be loaded. This page may look incomplete.";
        break;
    default: break;
    }
    return nullptr;
}

void receive_module(Tab& tab, Result& result) {
    auto& page=*tab.web;
    // A slot covers at most two sibling imports. Reuse it after the first
    // request completes, even on failure: other entries may need the second.
    const auto& job=result.job;
    if (job.next_module.url.empty()) --page.critical;
    else page.pending.push_front(module_job(tab,Kind::Module,job.next_module));
    auto name=job.kind==Kind::InlineModule ? page.document.resources.at(job.index).value : utf8(job.url);
    auto fail=[&] { page.modules.push_back({std::move(name),{},{},true,job.module_type}); };
    if (!result.imports) return fail();
    auto& imports=*result.imports;
    std::erase_if(imports,[&](const auto& dep) { return page.requested_modules.contains(dep); });
    const auto slots=(imports.size()+1)/2;
    if (slots>page.data.resource_slots || (slots && !tab.load->remaining)) return fail();
    page.data.resource_slots-=slots;
    for (std::size_t i=0;i<imports.size();i+=2) {
        Job next=module_job(tab,Kind::Module,imports[i]);
        if (i+1<imports.size()) next.next_module=imports[i+1];
        page.pending.push_front(std::move(next));
        ++page.critical;
    }
    for (auto& dep:imports) page.requested_modules.insert(std::move(dep));
    page.modules.push_back({std::move(name),std::move(result.reply.body),utf8(result.reply.url),false,job.module_type});
}
}

void Tab::release_web() {
    if (load) load->stop.request_stop();
    // Print can retain the old page while its modal dialog processes navigation.
    if (web) web->video.reset();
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
    t.web->data.document_url=t.url;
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
    auto initiator = t.url;
    if (initiator.empty() && t.opener) {
        if (auto* opener = find(t.opener)) initiator = opener->url;
    }
    t.url=std::move(url);
    if (&t==current()) set_address(t.url);
    leave_reader(t);
    t.release_web();
    t.file.clear(); t.title.clear(); t.message.clear();
    t.loading=true;
    if (&t==current()) wheel_.reset();
    load_profile::mark("navigate");
    t.load=std::make_shared<Load>(t.id);
    refresh(t,true);
    if (&t==current()) focus_page();
    if (!loader_) loader_=std::make_unique<Loader>(window_,profile_);
    if (!loader_->submit({t.load,Kind::Page,t.url,std::move(initiator),0,std::move(post)}))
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
    page.data.resource_slots=max_resources-resources.size();
    for (unsigned i=0;i<resources.size();++i) {
        auto& resource=resources[i];
        if (resource.kind==Resource::Module) {
            Job job{t.load,Kind::InlineModule,page.data.base,t.url,i,{}};
            job.inline_module=std::move(resource.value);
            resource.value="<inline-"+std::to_string(i)+">";
            page.pending.insert(page.pending.begin()+page.critical,std::move(job));
            ++page.critical;
            continue;
        }
        if (resource.kind==Resource::ModuleFile) {
            resource.value=page.data.resource_key(resource.value);
            if (resource.value.empty() || !page.requested_modules.insert(ModuleKey{resource.value}).second) continue;
        }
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
        case Resource::ModuleFile: kind=Kind::Module; url=wide(resource.value); break;
        case Resource::Frame: kind=Kind::Frame; break;
        default: continue;
        }
        if (url.empty()) url=resolve_link(page.data.base,wide(resource.value));
        if (url.empty()) continue;
        Job job{t.load,kind,std::move(url),t.url,i,{}};
        if (kind==Kind::Code || kind==Kind::Module || kind==Kind::Style) {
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

void Browser::queue_layout_resources(Tab& t) {
    if (!t.live() || !t.web->view) return;
    auto& page=*t.web;
    auto styles=page.view->take_style_requests();
    auto images=page.view->take_image_requests();
    if (styles.empty() && images.empty()) return;
    for (auto& key:styles) {
        if (!page.data.resource_slots || !t.load->remaining) break;
        if (!page.data.styles.try_emplace(key).second) continue;
        --page.data.resource_slots;
        page.pending.push_back({t.load,Kind::ImportedStyle,wide(key),t.url,0,{}});
    }
    for (auto& key:images) {
        if (!page.data.resource_slots || page.data.pixel_bytes>=image_budget || !t.load->remaining) break;
        if (!page.data.images.try_emplace(key).second) continue;
        --page.data.resource_slots;
        page.pending.push_back({t.load,Kind::Image,wide(key),t.url,0,{}});
    }
    send_jobs(t);
}

void Browser::send_jobs(Tab& t) {
    auto& page=*t.web;
    while (page.in_flight<requests_per_page && !page.pending.empty()) {
        if (page.pending.front().cancel.stop_requested()) {
            page.pending.pop_front();
            continue;
        }
        if (!loader_->submit(std::move(page.pending.front()))) break;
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
        page.document.install_inline_images(page.data);
        // No resource jobs have been submitted yet. Account for inline images before any worker decodes.
        t.load->pixels=page.data.pixel_bytes;
        page.data.base=resolve_link(t.url,wide(page.document.base));
        page.data.document_url=t.url;
        if (page.data.base.empty() || page.data.base.size()>8192) page.data.base=t.url;
        t.title=caption_text(page.document.title);
        queue_resources(t);
    } else if (t.web) {
        auto& page=*t.web;
        // Keep the document usable and leave a more specific existing notice intact.
        // Set this before script callbacks, which may replace it with an interruption notice.
        if (t.notice.empty()) {
            if (const auto* notice=resource_notice(result)) {
                t.notice=notice;
                refresh(t,true);
            }
        }
        if (page.script && page.script->starting() && (job.kind==Kind::Fetch || job.kind==Kind::DynamicCode ||
            job.kind==Kind::DynamicModule || job.kind==Kind::DynamicInlineModule)) {
            // A callback cannot re-enter a paused JS stack. Keep the body in
            // its current buffer and apply backpressure until the next turn.
            page.deferred.push_back(std::move(result));
            return;
        }
        --page.in_flight;
        if (job.kind==Kind::Video) {
            if (page.video && page.video->token()==job.cancel && !job.cancel.stop_requested() &&
                &t==current() && t.live() && !minimized_) page.video->load(reply.body,reply.blocked);
        } else if (job.kind==Kind::Fetch) {
            if (page.script && !job.cancel.stop_requested()) apply(t,page.script->response(job.index,static_cast<int>(reply.status),reply.body,
                utf8(reply.type),utf8(without_hash(reply.url)),job.head_only,without_hash(reply.url)!=without_hash(job.url),
                result.metadata));
        } else if (job.kind==Kind::DynamicCode) {
            if (page.script) apply(t,page.script->script_response(job.index,utf8(reply.url),std::move(reply.body),
                                                                   result.script_accepted));
        } else if (job.kind==Kind::DynamicModule || job.kind==Kind::DynamicInlineModule) {
            // Runtime imports never contribute to the initial load barrier.
            if (page.script) {
                if (!job.next_module.url.empty())
                    page.pending.push_front(module_job(t,Kind::DynamicModule,job.next_module));
                auto name=job.kind==Kind::DynamicInlineModule ? inserted_module_name(job.index) : utf8(job.url);
                apply(t,page.script->module_response({std::move(name),std::move(reply.body),utf8(reply.url),false,job.module_type},
                                                     std::move(result.imports)));
            }
        } else {
            switch (job.kind) {
            case Kind::Module: case Kind::InlineModule:
                receive_module(t,result);
                break;
            case Kind::Code: {
                auto& resource=page.document.resources.at(job.index);
                resource.kind=Resource::Inline;
                resource.value=std::move(reply.body);
                resource.script_url=utf8(reply.url);
                --page.critical;
                break;
            }
            case Kind::Style: case Kind::ImportedStyle:
                if (!reply.body.empty()) page.data.styles.at(utf8(job.url))={std::move(reply.body),utf8(reply.url),result.cross_origin};
                if (job.kind==Kind::Style) {
                    --page.critical;
                    if (page.view && !page.data.styles.at(utf8(job.url)).text.empty()) page.styles_changed=true;
                }
                else if (!page.data.styles.at(utf8(job.url)).text.empty()) changed(t);
                break;
            case Kind::Image:
                if (!result.image.pixels.empty()) {
                    const auto key=utf8(job.url);
                    page.data.pixel_bytes+=result.image.pixels.size();
                    page.data.images.at(key)=std::move(result.image);
                    if (page.view) {
                        const auto update=page.view->image_ready(key);
                        page.image_update=std::max(page.image_update,update);
                        if (page.image_update!=Reader::ImageUpdate::None && !page.image_at) {
                            page.image_at=GetTickCount64()+45;
                            arm_sleep();
                        }
                    }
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
    RECT r{}, outer{};
    GetClientRect(page_,&r);
    GetWindowRect(window_,&outer);
    ScriptViewport v{std::max<int>(1,r.right),std::max<int>(1,r.bottom),dpi_};
    v.screen_x=outer.left;
    v.screen_y=outer.top;
    v.outer_width=outer.right-outer.left;
    v.outer_height=outer.bottom-outer.top;
    MONITORINFO info{};
    info.cbSize=sizeof(info);
    if (GetMonitorInfoW(MonitorFromWindow(window_,MONITOR_DEFAULTTONEAREST),&info)) {
        v.screen_width=info.rcMonitor.right-info.rcMonitor.left;
        v.screen_height=info.rcMonitor.bottom-info.rcMonitor.top;
        v.available_width=info.rcWork.right-info.rcWork.left;
        v.available_height=info.rcWork.bottom-info.rcWork.top;
    }
    if (const auto dc=GetDC(window_)) {
        // A 32-bit Win32 display surface has 24 RGB bits and an unused alpha byte.
        const int depth=GetDeviceCaps(dc,BITSPIXEL)*GetDeviceCaps(dc,PLANES);
        v.color_depth=depth==32 ? 24 : depth;
        ReleaseDC(window_,dc);
    }
    return v;
}

void Browser::queue_resize() {
    auto* t=current();
    if (resize_posted_ || minimized_ || closing_ || !t || !t->live() || t->loading || !t->web->script) return;
    // A handler can navigate. Wait until layout and its callers release their references.
    if (t->web->viewport!=script_viewport()) resize_posted_=PostMessageW(window_,ViewportChanged,0,0)!=FALSE;
}

void Browser::start_scripts(Tab& t) {
    load_profile::mark("resources_ready");
    auto& page=*t.web;
    auto& doc=page.document;
    const auto token=t.load;
    page.started=true;
    t.visible=true;
    if (!doc.nodes.empty()) {
        std::vector<std::string> code, entries, script_urls;
        const auto base=utf8(page.data.base);
        for (auto& item:doc.resources) {
            // Failed downloads leave an empty slot so currentScript still
            // points at the right element for each following classic script.
            if (item.kind==Resource::Inline || item.kind==Resource::ScriptFile) {
                if (item.kind==Resource::Inline) code.push_back(std::move(item.value));
                else code.emplace_back();
                script_urls.push_back(item.script_url.empty() ? base : std::move(item.script_url));
            }
            if (item.kind==Resource::Module || item.kind==Resource::ModuleFile) entries.push_back(std::move(item.value));
        }
        auto data = loader_->site_data();
        if (!t.storage_session) t.storage_session = data->new_session();
        // DOMContentLoaded can measure the page before the first script snapshot arrives.
        if ((!page.view || page.styles_changed || page.render_at) && !render(t)) return;
        page.script=std::make_unique<Script>(data,t.storage_session,page.view.get(),&page.data.resource_slots,
                                              Script::Scheduling::Interactive);
        page.viewport=script_viewport();
        const auto edits=page.view->edited_controls();
        auto update=page.script->start(utf8(t.url),doc.title,std::move(doc.nodes),std::move(code),page.viewport,edits,t.history(),
                                       std::move(page.modules),std::move(entries),true,&doc,
                                       std::move(script_urls),token->import_map);
        decltype(page.requested_modules){}.swap(page.requested_modules);
        apply(t,std::move(update));
        if (t.load!=token) return;
        if (page.script && page.script->starting()) { refresh(t); return; }
    }
    finish_loading(t);
}

void Browser::finish_loading(Tab& t) {
    load_profile::mark("scripts_done");
    const auto token=t.load;
    t.loading=false;
    if ((!t.web->view || t.web->styles_changed || t.web->render_at) && !render(t)) return;
    if (t.load!=token) return;
    if (t.url.find(L'#')!=Text::npos) anchor(t);
    library_.visit({t.url,t.title});
    load_profile::mark("load_complete");
    visibility(t,&t==current() && !minimized_);
    if (t.load!=token) return;
    refresh(t,true);
    arm_sleep();
}

bool Browser::render(Tab& t, bool preserve) {
    const load_profile::Span duration("render");
    auto& page=*t.web;
    page.render_at=0;
    page.image_at=0;
    page.image_update=Reader::ImageUpdate::None;
    page.styles_changed=false;
    if (!page.view) page.view=std::make_unique<Reader>();
    auto& view=*page.view;
    const int previous_scroll = view.scroll();
    RECT r{}; GetClientRect(page_,&r);
    view.resize(std::max(1L,r.right),std::max(1L,r.bottom));
    const auto& html=page.document.markup;
    const auto& frames=page.document.frames;
    auto combined=frames.empty() ? std::string{} : html+frames;
    if (!view.load_page(combined.empty() ? html : combined,page.data,MulDiv(px(16),t.zoom,100),preserve)) {
        fail(t,L"The page could not be drawn. Try reloading it."); return false;
    }
    layout_finished(t,previous_scroll,preserve);
    return true;
}

void Browser::present_images(Tab& t) {
    auto& page=*t.web;
    page.image_at=0;
    const auto update=std::exchange(page.image_update,Reader::ImageUpdate::None);
    if (page.render_at || !page.view) return; // The queued snapshot includes every arrival.
    if (update==Reader::ImageUpdate::Rebuild) {
        render(t);
    } else if (update==Reader::ImageUpdate::Layout) {
        const load_profile::Span duration("images_reflow");
        const int previous_scroll=page.view->scroll();
        page.view->reflow_images();
        layout_finished(t,previous_scroll,true);
    } else if (update==Reader::ImageUpdate::Paint) {
        load_profile::mark("images_paint");
        InvalidateRect(page_,nullptr,FALSE);
    }
}

void Browser::layout_finished(Tab& t, int previous_scroll, bool preserve) {
    auto& page=*t.web;
    if (&t==current() && t.live()) layout();
    // Reflow can change a watched element without changing the viewport.
    const bool anchored = preserve && previous_scroll != page.view->scroll() && !t.loading;
    if (page.script && anchored) page.script->viewport_scrolled();
    if (page.script && (page.script->layout_changed() || anchored)) {
        page.tick_at=GetTickCount64()+(t.visible ? 10 : 1000);
        arm_sleep();
    }
}

void Browser::changed(Tab& t) {
    if (!t.web->render_at) t.web->render_at=GetTickCount64()+45;
    arm_sleep();
}

bool Browser::apply(Tab& t, ScriptUpdate update, bool gesture) {
    auto& page=*t.web;
    if (page.script && page.script->starting()) {
        // Input can arrive between slices. Keep the pending wakeup and the original title.
        page.tick_at=GetTickCount64();
        arm_sleep();
        return true;
    }
    if (update.interrupted) {
        page.script.reset();
        page.in_flight-=static_cast<unsigned>(page.deferred.size());
        page.deferred.clear();
        send_jobs(t);
        std::vector<DomSource>{}.swap(page.document.dom_sources);
        page.tick_at=0;
        using Stop = ScriptUpdate::Stop;
        switch (update.stop) {
        case Stop::Time: t.notice=L"A script ran too long. Some controls may be unavailable."; break;
        case Stop::Startup: t.notice=L"Scripts took too long to finish loading. Some controls may be unavailable."; break;
        case Stop::Document: t.notice=L"Scripts could not load this page's document."; break;
        case Stop::Snapshot: t.notice=L"Scripts generated more than 6 MiB of page content."; break;
        case Stop::Input: t.notice=L"Too many edits arrived while scripts were loading."; break;
        default: t.notice=L"Scripts stopped after a runtime error. Some controls may be unavailable."; break;
        }
        refresh(t,true);
        // An interrupted handler cannot report whether it cancelled the pending action.
        return true;
    }
    page.tick_at=!page.deferred.empty() ? GetTickCount64() :
        update.next_ms<0 ? 0 : GetTickCount64()+std::max(t.visible ? 10 : 1000,update.next_ms);
    if ((update.scrolled || update.repaint) && &t==current() && t.live()) {
        load_profile::mark(update.scrolled ? "script_scroll" : "script_repaint");
        if (update.scrolled) update_scrollbar();
        if (!update.scrolled && update.damage) {
            const auto& r=*update.damage;
            const RECT dirty{r[0],r[1],r[2],r[3]};
            InvalidateRect(page_,&dirty,FALSE);
        } else InvalidateRect(page_,nullptr,FALSE);
    }
    if (!update.html.empty() && update.html.size()<=markup_limit) {
        const bool replaced=page.document.replace_markup(std::move(update.html),update.source_offsets);
        if (page.view) page.view->accept_script_snapshot();
        if (t.loading && (replaced || update.controls_changed)) changed(t);
        else if (replaced || update.controls_changed) {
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
        page.data.document_url=t.url;
        if (&t==current() && !t.dirty) set_address(t.url);
        const bool scroll = scroll_to_hash && t.live();
        if (scroll) anchor(t);
        const bool restyled = !scroll && page.view && page.view->refresh_local_links();
        refresh(t,scroll || (restyled && t.live()));
    }
    if (update.form && !update.form->blank) {
        navigate(t,std::move(update.form->url),t.loading ? Navigation::Replace : Navigation::Open,
                 std::move(update.form->post));
        return true;
    }
    for (auto& fetch:update.fetches) {
        const auto& base=page.document.base.empty() ? fetch.document_url : page.data.base;
        auto url=resolve_link(base,wide(fetch.url));
        page.pending.push_front({t.load,Kind::Fetch,std::move(url),std::move(fetch.document_url),fetch.id,{},fetch.head_only,fetch.cancel});
        page.pending.front().fetch=std::move(fetch.options);
    }
    // Prepend in reverse so a long series of ordered scripts does not
    // buffer every later body while the first request waits for a worker.
    for (auto it=update.scripts.rbegin(); it!=update.scripts.rend(); ++it)
        page.pending.push_front({t.load,Kind::DynamicCode,wide(it->url),t.url,it->id,{}});
    // A script can install maps only before starting the first module graph.
    // Publish the snapshot before submitting any of that graph's workers.
    if (update.import_map) t.load->import_map=std::move(update.import_map);
    for (auto& request:update.modules) {
        const auto kind=request.inline_id ? Kind::DynamicInlineModule : Kind::DynamicModule;
        Job job=module_job(t,kind,request.target,request.inline_id);
        if (request.inline_id) job.inline_module=std::move(request.code);
        job.next_module=std::move(request.next);
        page.pending.push_front(std::move(job));
    }
    if (!update.fetches.empty() || !update.modules.empty() || !update.scripts.empty()) send_jobs(t);
    arm_sleep();
    if (gesture && update.form && update.form->blank && &t==current()) {
        popup(t,std::move(update.form->url),std::move(update.form->post));
        return true;
    }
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
    if (!show) t.web->video.reset();
    if (!show && t.web->view) t.web->view->discard_surface();
    if (!t.web->started || t.loading) return;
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
    startup_ready_=false;
    if (closing_) return;
    ULONGLONG next=0;
    auto include=[&](ULONGLONG at) { if (at && (!next || at<next)) next=at; };
    for (const auto& t:tabs_) {
        include(t->sleep_at);
        if (t->web && !t->suspended) {
            include(t->web->tick_at);
            if (t->web->tick_at && t->web->script && t->web->script->starting() && t->web->tick_at<=GetTickCount64())
                startup_ready_=true;
            if (t.get()==current() && !t->reader && !minimized_) {
                include(t->web->render_at);
                if (t->web->image_at) include(std::max(t->web->image_at,t->web->scrolling_until));
            }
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
    Tab* due=nullptr;
    for (auto& item:tabs_) {
        auto& t=*item;
        if (t.sleep_at && t.sleep_at<=now) {
            t.sleep_at=0;
            if (t.web && !t.visible && !has_popup(t)) { t.suspended=true; refresh(t); }
        }
        if (!t.web || t.suspended) continue;
        if (t.web->tick_at && t.web->tick_at<=now && t.web->script &&
            (!due || t.web->tick_at<due->web->tick_at)) due=&t;
    }
    // Give the oldest timer one turn, then return to the message loop. Several
    // simultaneous startups must not each spend a full slice in one dispatch.
    if (due) {
        const auto token=due->load;
        const bool paused=due->web->script->starting();
        due->web->tick_at=0;
        if (!paused && !due->web->deferred.empty()) {
            auto& queue=due->web->deferred;
            auto result=std::move(queue.front());
            queue.erase(queue.begin());
            // A cancelled fetch has no callback to set the next wakeup.
            due->web->tick_at=now;
            received(std::move(result));
        } else {
            apply(*due,due->web->script->tick());
            if (paused && token==due->load && due->loading && due->web &&
                (!due->web->script || !due->web->script->starting())) finish_loading(*due);
        }
    }
    if (auto* t=current(); t && t->web && !t->suspended && !t->reader && !minimized_) {
        auto& page=*t->web;
        if (page.render_at && page.render_at<=now) render(*t);
        else if (page.image_at && page.image_at<=now && page.scrolling_until<=now) present_images(*t);
    }
    arm_sleep();
}
}
