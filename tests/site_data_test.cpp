#include "check.h"
#include "script.h"
#include "http.h"
#include "site_data.h"
#include <windows.h>
#include <wincrypt.h>
#include <filesystem>
#include <fstream>
#include <new>

// Only the unrelated large area's serialization should reach this allocation size.
static thread_local bool fail_snapshot;
static thread_local std::stop_source* stop_snapshot;
void* operator new(std::size_t size) {
    if (stop_snapshot && size >= 65536) {
        auto* source = stop_snapshot;
        stop_snapshot = nullptr;
        source->request_stop();
    }
    if (fail_snapshot && size >= 65536) {
        fail_snapshot = false;
        throw std::bad_alloc();
    }
    if (auto* ptr = std::malloc(size ? size : 1)) return ptr;
    throw std::bad_alloc();
}
void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { std::free(ptr); }

using namespace sbl;
namespace fs = std::filesystem;
constexpr auto page = "https://example.org/dir/page";
constexpr auto url = L"https://example.org/dir/page";
static std::string run(Script& script, const char* address, const char* code) {
    return script.start(address, "failed", R"([[1,0,"html",{},""],[2,1,"body",{},""]])", {code}).title;
}
static void cookie_domains() {
    SiteData data;
    const auto child = L"https://www.example.co.uk/path";
    const auto sibling = L"https://consent.example.co.uk/path";
    data.set_cookie(child,L"host=1; Path=/",true);
    data.set_cookie(child,L"choice=yes; Domain=.example.co.uk; Path=/; Secure; Max-Age=600",false);
    data.set_cookie(child,L"hidden=yes; Domain=EXAMPLE.CO.UK; Path=/; Secure; HttpOnly",true);
    CHECK(data.cookies(sibling,false) == L"choice=yes");
    CHECK(data.cookies(sibling,true) == L"choice=yes; hidden=yes");
    CHECK(data.cookies(L"http://consent.example.co.uk/",true).empty());
    CHECK(data.cookies(L"https://evil-example.co.uk/",true).empty());
    CHECK(data.cookies(L"https://www.example.co.uk:8443/",false).find(L"host=1") != std::wstring::npos);
    for (const auto* line : {L"bad=1; Domain=co.uk", L"bad=1; Domain=uk", L"bad=1; Domain=other.co.uk",
                            L"bad=1; Domain=example.co.uk.", L"__Host-bad=1; Secure; Path=/; Domain=www.example.co.uk"})
        data.set_cookie(child,line,true);
    CHECK(data.cookies(child,true).find(L"bad=") == std::wstring::npos);
    data.set_cookie(L"https://a.github.io/",L"bad=1; Domain=github.io",true);
    data.set_cookie(L"https://a.b.ck/",L"bad=1; Domain=b.ck",true);
    data.set_cookie(L"https://a.www.ck/",L"allowed=1; Domain=www.ck",true);
    CHECK(data.cookies(L"https://b.github.io/",true).empty());
    CHECK(data.cookies(L"https://b.ck/",true).empty());
    CHECK(data.cookies(L"https://www.ck/",true) == L"allowed=1");
    data.set_cookie(L"http://127.0.0.1/",L"bad=1; Domain=0.0.1",true);
    data.set_cookie(L"http://localhost/",L"local=1; Domain=localhost",true);
    CHECK(data.cookies(L"http://127.0.0.1/",true).empty());
    data.set_cookie(L"http://127.0.0.1/",L"ip=1; Domain=127.0.0.1",true);
    CHECK(data.cookies(L"http://127.0.0.1:8080/",true) == L"ip=1");
    CHECK(data.cookies(L"http://sub.127.0.0.1/",true).empty());
    CHECK(data.cookies(L"http://sub.localhost/",true).empty());
    CHECK(data.cookies(L"http://localhost:8080/",true) == L"local=1");
    data.set_cookie(L"http://consent.example.co.uk/",L"choice=forged; Domain=example.co.uk; Path=/",true);
    data.set_cookie(sibling,L"hidden=forged; Domain=example.co.uk; Path=/",false);
    CHECK(data.cookies(sibling,true) == L"choice=yes; hidden=yes");
    data.set_cookie(sibling,L"choice=deleted; Domain=example.co.uk; Path=/; Secure; Max-Age=0",false);
    CHECK(data.cookies(sibling,false).empty());
    data.set_cookie(L"https://example.co.uk/",L"parent=private; Path=/",true);
    data.set_cookie(L"https://unrelated.test/",L"other=1; Path=/",true);
    CHECK(data.clear(child));
    CHECK(data.cookies(child,true).empty());
    CHECK(data.cookies(sibling,true).empty());
    CHECK(data.cookies(L"https://example.co.uk/",true) == L"parent=private");
    CHECK(data.cookies(L"https://unrelated.test/",true) == L"other=1");
}

int main() {
    cookie_domains();
    Script isolated;
    CHECK(run(isolated, page, R"(
        document.cookie='name=value';
        localStorage.setItem('zero', 0); sessionStorage.flag = false;
        document.title = [navigator.cookieEnabled, document.cookie, localStorage.zero, sessionStorage.flag].join(':');
    )") == "true:name=value:0:false");
    CHECK(run(isolated, page, R"(
        const s = sessionStorage;
        s['a\0b'] = 'v\0\ud800'; s.setItem(2, null); s.setItem('clear','ok');
        if (s.getItem('a\0b') !== 'v\0\ud800' || s.getItem(2) !== 'null' ||
            s.getItem('clear') !== 'ok' || s.key(99) !== null || !('flag' in s) ||
            s.key(0) !== 'flag' || s.length !== 4 || !Object.keys(s).includes('a\0b')) throw Error();
        delete s.flag; s.removeItem(2);
        if (s.getItem('flag') !== null || s.flag !== undefined || s.length !== 2) throw Error();
        s.clear(); if (s.length) throw Error();
        try { s.setItem('k'); } catch(e) { if (e.name==='TypeError') document.title='ok'; }
        try { localStorage.zero='x'.repeat(1024*1024); } catch(e) { document.title+=e.name+localStorage.zero; }
    )") == "okQuotaExceededError0");
    CHECK(run(isolated, "file:///test", "try { localStorage.x } catch(e) { document.title=e.name }") == "SecurityError");
    CHECK(same_web_origin(L"https://[::1]/", L"https://[0:0:0:0:0:0:0:1]:443/"));
    CHECK(!same_web_origin(L"https://[example.org]", url));
    CHECK(!web_address(L"http://999.1.2.3/"));
    CHECK(!web_address(L"http://user@example.org/"));
    CHECK(same_web_origin(L"https://bücher.example/", L"https://xn--bcher-kva.example/"));

    {
        SiteData quotas;
        auto session = quotas.new_session();
        const std::wstring value(500000,L'x');
        for (int i = 0; i < 8; ++i)
            CHECK(quotas.update(session,L"https://site"+std::to_wstring(i)+L".org:443",L"k",value));
        auto other = quotas.new_session();
        CHECK(!quotas.update(other,L"https://example.org:443",L"k",value));
        session.reset();
        CHECK(quotas.update(other,L"https://example.org:443",L"k",value));
        CHECK(!quotas.update(other,L"https://example.org:443",L"second",value));
        CHECK(quotas.get(other,L"https://example.org:443",L"k") == value);
    }

    const auto dir = fs::temp_directory_path() / (L"sbl-data-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    CHECK(fs::create_directory(dir));
    const auto domains = dir / L"domains";
    CHECK(fs::create_directory(domains));
    {
        SiteData data(domains);
        data.set_cookie(L"https://www.example.org/",L"choice=yes; Domain=.example.org; Path=/; Secure; Max-Age=600",false);
        data.set_cookie(L"https://www.example.org/",L"host=private; Path=/; Max-Age=600",true);
    }
    {
        SiteData data(domains);
        CHECK(data.cookies(L"https://consent.example.org/",false) == L"choice=yes");
        CHECK(data.cookies(L"https://www.example.org:8443/",false) == L"choice=yes; host=private");
        CHECK(data.cookies(L"http://consent.example.org/",true).empty());
        std::ifstream held(domains / L"site-data.bin",std::ios::binary);
        CHECK(!data.clear(L"https://www.example.org/"));
        CHECK(data.cookies(L"https://consent.example.org/",false) == L"choice=yes");
        CHECK(data.cookies(L"https://www.example.org/",false) == L"choice=yes; host=private");
    }
    // Existing profiles retain their exact-host cookies and origin storage.
    const auto legacy = dir / L"legacy";
    CHECK(fs::create_directory(legacy));
    {
        std::string bytes = "SBL1";
        const auto number = [&](uint32_t n) { bytes.append(reinterpret_cast<const char*>(&n),sizeof(n)); };
        const auto text = [&](std::wstring_view s) {
            number(static_cast<uint32_t>(s.size()));
            bytes.append(reinterpret_cast<const char*>(s.data()),s.size()*sizeof(wchar_t));
        };
        number(1); text(L"https://example.org:443"); number(1); text(L"key"); text(L"preserved");
        number(2); text(L"https://example.org:443"); number(1); text(L"old"); text(L"yes"); text(L"/");
        number(1800000000); number(2);
        DATA_BLOB input{static_cast<DWORD>(bytes.size()),reinterpret_cast<BYTE*>(bytes.data())}, encrypted{};
        CHECK(CryptProtectData(&input,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&encrypted));
        std::ofstream(legacy / L"site-data.bin",std::ios::binary).write(reinterpret_cast<char*>(encrypted.pbData),encrypted.cbData);
        LocalFree(encrypted.pbData);
    }
    {
        SiteData data(legacy);
        CHECK(data.cookies(url,true) == L"old=yes");
        CHECK(data.cookies(L"https://sub.example.org/",true).empty());
        CHECK(data.get({},L"https://example.org:443",L"key") == L"preserved");
        data.set_cookie(url,L"new=yes; Domain=example.org; Path=/; Secure; Max-Age=600",true);
    }
    {
        SiteData data(legacy);
        CHECK(data.cookies(url,true) == L"old=yes; new=yes");
        CHECK(data.cookies(L"https://sub.example.org/",true) == L"new=yes");
        CHECK(data.get({},L"https://example.org:443",L"key") == L"preserved");
    }
    {
        SiteData data(dir);
        const std::wstring origin = L"https://example.org:443";
        CHECK(data.update({},L"https://other.org:443",L"large",std::wstring(40000,L'x')));
        CHECK(data.update({},origin,L"key",L"old"));
        data.set_cookie(url,L"old=1; Max-Age=600",true);
        auto fails = [&](auto mutation) {
            fail_snapshot = true;
            try { mutation(); } catch (const std::bad_alloc&) {}
            CHECK(!fail_snapshot);
            CHECK(data.get({},origin,L"key")==L"old");
            CHECK(data.cookies(url,true)==L"old=1");
        };
        fails([&] { data.update({},origin,L"key",L"new"); });
        fails([&] { data.set_cookie(url,L"old=2; Max-Age=600",true); });
        fails([&] { data.clear(url); });
        using Clock = std::chrono::steady_clock;
        const std::vector<std::wstring> batch{L"old=2; Max-Age=600",L"second=3; Max-Age=600"};
        data.set_cookies(url,batch,true,{},Clock::now());
        CHECK(data.cookies(url,true)==L"old=1");
        std::stop_source stop;
        stop_snapshot = &stop;
        data.set_cookies(url,batch,true,stop.get_token(),Clock::time_point::max());
        CHECK(stop.stop_requested() && data.cookies(url,true)==L"old=1");
    }
    {
        SiteData data(dir);
        CHECK(data.cookies(url,true)==L"old=1");
        CHECK(data.get({},L"https://example.org:443",L"key")==L"old");
        CHECK(data.clear(url) && data.clear(L"https://other.org"));
    }
    {
        auto data = std::make_shared<SiteData>(dir);
        Script a(data, data->new_session()), b(data, data->new_session());
        data->set_cookie(url,L"secret=yes; HttpOnly; Secure; Max-Age=3600; Path=/; SameSite=Strict",true);
        data->set_cookie(url,L"old=yes; Expires=Wed, 09 Jun 2021 10:18:14 GMT",true);
        data->set_cookie(url,L"bad=1\r\nInjected: header",true);
        data->set_cookie(L"http://example.org/",L"secure=1; Secure",true);
        CHECK(data->cookies(L"http://example.org/",true).empty());
        CHECK(run(a,page,R"(
            for (const invalid of ['secret=no; Path=/','secret=no; HttpOnly','bad=1; Domain=org',
              'bad=1; SameSite=None','__Host-a=1; Secure','__Secure-a=1','__Http-a=1; Secure',
              'bad name=1','bad=one,two','bad=1\nother=2']) document.cookie=invalid;
            document.cookie='a=1; Path=/'; document.cookie='p=2';
            document.cookie='gone=3'; document.cookie='gone=4; Max-Age=0';
            localStorage.shared='persistent-marker'; sessionStorage.own=1;
            document.title=document.cookie;
        )") == "p=2; a=1");
        CHECK(data->cookies(url,true)==L"p=2; secret=yes; a=1");
        CHECK(data->cookies(url,true,true)==L"p=2; a=1");
        CHECK(run(b,"https://EXAMPLE.org:443/directory", "document.title=[document.cookie,localStorage.shared,sessionStorage.length].join(':')") == "a=1:persistent-marker:0");
        CHECK(run(a,"https://example.org:8443/","document.title=[document.cookie,localStorage.length,sessionStorage.length].join(':'); localStorage.key2=2") == "a=1:0:0");
        CHECK(run(a,"http://example.org/","document.title=[document.cookie,localStorage.length,sessionStorage.length].join(':'); localStorage.key2=2") == "a=1:0:0");
        CHECK(run(a,"https://sub.example.org/","document.title=[document.cookie,localStorage.length,sessionStorage.length].join(':'); localStorage.key2=2") == ":0:0");
        CHECK(run(a,page,"history.pushState({},'', '/other'); document.title=document.cookie+sessionStorage.own") == "a=11");
        auto update = a.start(page, "bad", R"([[1,0,"html",{},""],[2,1,"base",{"href":"https://sub.example.org/"},""]])",{R"(
            const saved = localStorage;
            document.title = saved.shared;
            window.onresize=()=>document.title=saved.shared;
            location.href='https://sub.example.org/';
            saved.after='still here';
        )"});
        CHECK(update.title=="persistent-marker");
        CHECK(run(b,page,"document.title=localStorage.after; localStorage.shared='changed'")=="still here");
        CHECK(a.resize({900,600,96}).title=="changed");
        CHECK(run(b,page,"localStorage.shared='persistent-marker'; document.title=typeof __sbl.storage")=="undefined");
        CHECK(run(a,page,"localStorage['a\\0b']='v\\0\\ud800'; document.title=localStorage.length") == "3");
        std::ifstream held(dir / L"site-data.bin", std::ios::binary);
        CHECK(held && !data->clear(url));
        CHECK(run(b,page,"try { localStorage.shared='replace' } catch(e) { document.title=localStorage.shared }") == "persistent-marker");
        CHECK(data->cookies(url,true)==L"p=2; secret=yes; a=1");
    }
    {
        std::ifstream file(dir / L"site-data.bin",std::ios::binary);
        std::string bytes((std::istreambuf_iterator<char>(file)), {});
        file.close();
        CHECK(!bytes.empty() && bytes.find("persistent-marker")==bytes.npos && bytes.find(std::string("p\0e\0r\0s\0i\0s\0t",13))==bytes.npos);
        auto data = std::make_shared<SiteData>(dir);
        CHECK(data->cookies(url,true)==L"secret=yes");
        Script a(data, data->new_session()), b(data, data->new_session());
        CHECK(run(a,page,"document.title=localStorage['a\\0b']==='v\\0\\ud800'?'ok':'bad'")=="ok");
        CHECK(run(a,page,"document.title=localStorage.shared+sessionStorage.length; sessionStorage.test=1") == "persistent-marker0");
        CHECK(run(b,page,"sessionStorage.test=2; document.title=localStorage.shared; onresize=()=>document.title=''+localStorage.length+sessionStorage.length") == "persistent-marker");
        CHECK(data->clear(url));
        CHECK(b.resize({700,500,96}).title=="00");
        for (auto* s : {&a,&b}) CHECK(run(*s,page,"document.title=''+localStorage.length+sessionStorage.length") == "00");
        CHECK(run(a,"https://example.org:8443/","document.title=localStorage.key2") == "2");
    }
    CHECK(SiteData(dir).cookies(url,true).empty());
    std::ofstream(dir/L"site-data.bin",std::ios::binary) << "corrupt";
    CHECK(SiteData(dir).cookies(url,true).empty());
    fs::remove_all(dir);
}
