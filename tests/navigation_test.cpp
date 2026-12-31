#include "navigation.h"
#include "check.h"
#include <windows.h>

int main() {
    using namespace sbl;
    CHECK(destination(L" host.test ") == L"https://host.test");
    CHECK(destination(L"localhost:8080/a") == L"http://localhost:8080/a");
    CHECK(destination(L"127.0.0.1:9000/foo") == L"http://127.0.0.1:9000/foo");
    CHECK(destination(L"https://test.org/hello you") == L"https://test.org/hello%20you");
    CHECK(destination(L"a café +") == L"https://html.duckduckgo.com/html/?q=a%20caf%C3%A9%20%2B");
    CHECK(destination(L"litehtml windows") == L"https://html.duckduckgo.com/html/?q=litehtml%20windows");
    CHECK(destination(L"https://duckduckgo.com/?q=sample") == L"https://duckduckgo.com/?q=sample");
    CHECK(destination(L"[::1]:8000/") == L"http://[::1]:8000/");
    CHECK(destination(L"  ").empty());
    for (auto text : {L"javascript:alert(1)", L"file:///c:/x", L"data:text/html,x", L"shell:home", L"ht\ntps://test.org/", L"https://"}) CHECK(destination(text).empty());
    CHECK(resolve_link(L"https://site.test/foo/bar", L"../baz") == L"https://site.test/baz");
    CHECK(resolve_link(L"https://site.test/", L"//other.test/x") == L"https://other.test/x");
    CHECK(resolve_link(L"https://site.test/app/", L"/app/../x?next=/a/../b#./f") == L"https://site.test/x?next=/a/../b#./f");
    CHECK(resolve_link(L"https://site.test/", L"https://other.test/a/./b/../x") == L"https://other.test/a/x");
    CHECK(resolve_link(L"https://site.test/", L"//other.test/a//b/..") == L"https://other.test/a//");
    CHECK(resolve_link(L"https://site.test/", L"/../../first/.?v=1") == L"https://site.test/first/?v=1");
    CHECK(resolve_link(L"https://site.test/", L"/path/.cache/..js") == L"https://site.test/path/.cache/..js");
    CHECK(resolve_link(L"https://site.test/a/b/", L"%2E./c/.%2e/%2e/f%2Ejs?%2e#%2E") ==
          L"https://site.test/a/f%2Ejs?%2e#%2E");
    CHECK(resolve_link(L"https://site.test/", L"/a/b/%2e%2E/%2E..") == L"https://site.test/a/%2E..");
    CHECK(resolve_link(L"https://site.test/", L"javascript:foo").empty());
    CHECK(resolve_link(L"https://site.test/a?p=12#one", L"#two") == L"https://site.test/a?p=12#two");
    CHECK(resolve_link(L"https://site.test/a", L"/?next=https://other.test/") == L"https://site.test/?next=https://other.test/");
    CHECK(destination(L"javascript: alert(1)").empty());
    CHECK(destination(L"https://alice:secret@host.test/").empty());
    CHECK(wide(utf8(L"Süden 東京")) == L"Süden 東京");
    const auto temp = std::filesystem::temp_directory_path() / (L"SBL-Ü-test-" + std::to_wstring(GetCurrentProcessId()));
    CHECK(std::filesystem::create_directory(temp));
    Entry e{L"https://example.org/", L"Héllo\nWorld"};
    {
        Library lib(temp);
        CHECK(!lib.bookmarked(e.url));
        lib.toggle({L"file:///c:/local", L"No"});
        CHECK(lib.bookmarks().empty());
        lib.toggle(e);
        CHECK(lib.bookmarked(e.url));
        lib.visit({L"file:///c:/local", L"No"});
        CHECK(lib.history().empty());
        for(int i=0;i<205;++i) lib.visit({L"https://site.test/" + std::to_wstring(i), L"Test"});
        lib.visit(e); lib.visit(e);
        CHECK(lib.history().size() == 200 && lib.history().front().url == e.url);
    }
    Library loaded(temp);
    CHECK(loaded.history().size() == 200 && loaded.bookmarked(e.url));
    CHECK(loaded.bookmarks()[0].title.find(L"Héllo") == 0);
    loaded.clear_history();
    CHECK(Library(temp).history().empty() && Library(temp).bookmarked(e.url));
    loaded.toggle(e);
    CHECK(!Library(temp).bookmarked(e.url));
    const auto longPrefix = L"https://site.test/" + std::wstring(5500,L'x');
    for (int i=0;i<200;++i) loaded.toggle({longPrefix+std::to_wstring(i), L""});
    CHECK(Library(temp).bookmarks().size() == 200);
    for (auto bad : {L"https://[1:2]/",L"http://bad..test/", L"https://bad[host/", L"https://999.0.0.1/"}) {
        CHECK(destination(bad).empty());
        CHECK(resolve_link(e.url,bad).empty());
        loaded.toggle({bad,L"Ignored"});
        loaded.visit({bad,L"Ignored"});
        CHECK(!loaded.bookmarked(bad) && loaded.history().empty());
    }
    CHECK(destination(L"münchen.de") == L"https://münchen.de");
    CHECK(destination(L"http://intranet/x") == L"http://intranet/x");
    std::filesystem::remove_all(temp);
}
