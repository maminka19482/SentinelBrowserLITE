#include "filter.h"
#include "check.h"
#include <windows.h>
#include <fstream>
#include <chrono>

int main() {
    namespace fs = std::filesystem;
    using sbl::SiteFilter;
    const auto profile = fs::temp_directory_path() / (L"Sbl-filter-" + std::to_wstring(GetCurrentProcessId()));
    CHECK(fs::create_directory(profile));
    std::ofstream(profile/"block-domains.txt") << "# user additions\nlocalhost\nAdS.TEsT\r\nnot a host\n";
    const auto start = std::chrono::steady_clock::now();
    SiteFilter rules("hagezi-light.txt",profile);
    CHECK(rules.size() >= 103021);
    CHECK(SiteFilter::host(L"https://EXAMPLE.ORG.:443/path?x") == "example.org");
    CHECK(SiteFilter::host(L"http://127.0.0.1:1234/") == "127.0.0.1");
    CHECK(SiteFilter::host(L"about:blank").empty());
    CHECK(rules.enabled("example.org"));
    CHECK(rules.blocks("example.org",L"https://www.google-analytics.com/a.js"));
    CHECK(rules.blocks("example.org",L"https://PAGEAD2.googlesyndication.com./pagead/x"));
    CHECK(rules.blocks("127.0.0.1",L"http://localhost:1234/probe.png"));
    CHECK(rules.blocks("example.org",L"https://cdn.ads.test:80/foo"));
    CHECK(!rules.blocks("example.org",L"https://badads.test/foo"));
    CHECK(!rules.blocks("example.org",L"https://other.test/?to=https://ads.test/"));
    CHECK(!rules.blocks("ads.test",L"https://ads.test/"));
    CHECK(!rules.blocks("",L"https://ads.test/"));
    CHECK(rules.toggle("example.org"));
    CHECK(!rules.enabled("example.org") && !rules.blocks("example.org",L"https://ads.test/"));
    CHECK(rules.blocks("other.org",L"https://ads.test/"));
    SiteFilter reload("missing.txt",profile);
    CHECK(!reload.enabled("example.org"));
    CHECK(reload.toggle("example.org") && reload.enabled("example.org"));
    CHECK(reload.blocks("example.org",L"https://ads.test/"));
    const auto end = std::chrono::steady_clock::now();
    std::printf("%zu indexed hosts, setup and checks %.1f ms\n",rules.size(),std::chrono::duration<double,std::milli>(end-start).count());
    fs::remove_all(profile);
}
