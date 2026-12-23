#include "http.h"
#include "check.h"
int main() {
    CHECK(sbl::same_web_origin(L"https://Example.org/a",L"https://example.org:443/b"));
    CHECK(!sbl::same_web_origin(L"https://example.org",L"http://example.org"));
    CHECK(!sbl::same_web_origin(L"http://localhost:881/",L"http://localhost:882/api"));
    CHECK(!sbl::same_web_origin(L"https://example.org/",L"https://example.org.example/"));
    CHECK(!sbl::same_web_origin(L"",L""));
    std::stop_source source;
    const auto cancel=source.get_token();
    int calls=0;
    auto deny=[&](std::wstring_view){++calls; return false;};
    auto r=sbl::request(L"http://127.0.0.1:1/probe",1024,cancel,deny);
    CHECK(calls==1 && r.blocked && r.body.empty());
    auto yes=[](std::wstring_view){return true;};
    CHECK(!sbl::request(L"file:///C:/file",1024,cancel,yes).error.empty());
    source.request_stop();
    auto stopped=sbl::request(L"https://example.org/",1024,cancel,deny);
    CHECK(calls==1 && !stopped.error.empty() && !stopped.blocked);
}
