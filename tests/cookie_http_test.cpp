#include "check.h"
#include "http.h"
#include "site_data.h"
#include <winsock2.h>
#include <thread>
#include <cstdlib>
#include <new>

// Cancel on a distinctive allocation in the middle header, not a timing race with the server.
static thread_local std::stop_source* cancel_on_value;
void* operator new(std::size_t size) {
    if (cancel_on_value && size >= 3000 && size < 3200) {
        auto* source = cancel_on_value;
        cancel_on_value = nullptr;
        source->request_stop();
    }
    if (auto* ptr = std::malloc(size ? size : 1)) return ptr;
    throw std::bad_alloc();
}
void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { std::free(ptr); }

using namespace sbl;

struct Server {
    SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    std::wstring url;
    std::string location;

    explicit Server(bool other_host = false) {
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        CHECK(bind(listener,reinterpret_cast<sockaddr*>(&address),sizeof(address)) == 0);
        int size = sizeof(address);
        CHECK(getsockname(listener,reinterpret_cast<sockaddr*>(&address),&size) == 0);
        CHECK(listen(listener,4)==0);
        location = std::string(other_host ? "http://localhost:" : "http://127.0.0.1:") + std::to_string(ntohs(address.sin_port));
        url.assign(location.begin(),location.end());
    }
    ~Server() { closesocket(listener); }
    void serve(std::string redirect = {}, std::string extra = {}, std::string* captured = nullptr) {
        SOCKET client = accept(listener,nullptr,nullptr);
        CHECK(client != INVALID_SOCKET);
        std::string input;
        while (input.find("\r\n\r\n") == input.npos) {
            char buffer[4096];
            int n = recv(client,buffer,sizeof(buffer),0);
            CHECK(n > 0 && input.size() < 65536);
            input.append(buffer,n);
        }
        if (captured) {
            size_t length = 0;
            const auto header = input.find("\r\nContent-Length:");
            if (header != input.npos) length = std::stoul(input.substr(header + 17));
            const auto total = input.find("\r\n\r\n") + 4 + length;
            while (input.size() < total) {
                char buffer[4096];
                const int n = recv(client,buffer,sizeof(buffer),0);
                CHECK(n > 0 && input.size() < 65536);
                input.append(buffer,n);
            }
            *captured = input;
        }
        auto start = input.find("\r\nCookie: ");
        std::string echo = "empty";
        if (start != input.npos) {
            start += 10;
            echo = input.substr(start,input.find("\r\n",start)-start);
        }
        std::string response = "HTTP/1.1 ";
        response += redirect.empty() ? "200 OK\r\n" : "302 Found\r\nLocation: " + redirect + "\r\n";
        response += extra + "Connection: close\r\nContent-Length: " + std::to_string(echo.size()) + "\r\n\r\n" + echo;
        CHECK(send(client,response.data(),static_cast<int>(response.size()),0) == static_cast<int>(response.size()));
        closesocket(client);
    }
};

static void check_http() {
    Server a, b(true);
    SiteData data;
    CookieContext first{&data,a.url,false}, navigation{&data,a.url,true};
    data.set_cookie(b.url,L"strict=2; SameSite=Strict",true);
    data.set_cookie(b.url,L"lax=3",true);
    const std::string extra = "Set-Cookie: unwanted=1\r\n";
    std::jthread server([&] {
        a.serve("/finish", "Set-Cookie: hidden=1; HttpOnly\r\nSet-Cookie: public=2\r\n");
        a.serve();
        b.serve({},extra);
        a.serve(b.location + "/bounce");
        b.serve(a.location + "/back",extra);
        a.serve({},extra);
        b.serve({},extra);
        a.serve(b.location + "/post");
        b.serve({},extra);
        b.serve();
        a.serve();
    });
    auto get = [&](const Server& s, CookieContext context, std::optional<std::string_view> post = {}) {
        auto reply = request(s.url,4096,{}, {},post,nullptr,false,context);
        CHECK(reply.status==200);
        return reply.body;
    };
    CHECK(get(a,navigation)=="hidden=1; public=2");
    CHECK(data.cookies(a.url,false)==L"public=2");
    CHECK(get(b,first)=="empty");
    CHECK(get(a,first)=="empty");
    CHECK(data.cookies(a.url,true)==L"hidden=1; public=2");
    CHECK(get(b,navigation,"")=="empty");
    CHECK(get(a,navigation,"")=="empty");
    CHECK(data.cookies(b.url,true)==L"strict=2; lax=3");
    CHECK(get(b,navigation)=="lax=3");
    CHECK(get(a,{})=="empty");
    std::jthread more([&] {
        a.serve({},"Set-Cookie: first=1; Max-Age=60\r\nSet-Cookie: mid=" + std::string(1500,'m') +
                   "\r\nSet-Cookie: last=3; Max-Age=60\r\n");
        a.serve({},"Set-Cookie: huge=" + std::string(5000,'x') + "\r\nSet-Cookie: valid=yes\r\n");
    });
    std::stop_source stop;
    cancel_on_value = &stop;
    auto result = request(a.url,4096,stop.get_token(),{}, {},nullptr,false,navigation);
    CHECK(stop.stop_requested() && !result.error.empty());
    bool cancelled = data.cookies(a.url,true)==L"hidden=1; public=2";
    CHECK(data.clear(a.url));
    CHECK(get(a,navigation)=="empty");
    if (!cancelled) std::fprintf(stderr,"cancelled cookie batch mutated the jar\n");
    CHECK(data.cookies(a.url,true)==L"valid=yes");
    CHECK(cancelled);
}

static void check_module_cors() {
    Server a, b(true);
    SiteData data;
    data.set_cookie(a.url,L"first=yes",true);
    data.set_cookie(b.url,L"private=yes",true);
    FetchOptions options;
    options.cors = true;
    CookieContext context{&data,a.url,false};
    std::jthread server([&] {
        b.serve({},"Access-Control-Allow-Origin: *\r\nSet-Cookie: ignored=1\r\n");
        b.serve();
        b.serve({},"Access-Control-Allow-Origin: https://wrong.test\r\n");
        b.serve({},"Access-Control-Allow-Origin: *\r\nAccess-Control-Allow-Origin: *\r\n");
        a.serve();
        b.serve(a.location + "/finish", "Access-Control-Allow-Origin: *\r\n");
        a.serve({},"Access-Control-Allow-Origin: null\r\n");
    });
    const auto get = [&](const Server& target) {
        return request(target.url,4096,{}, {},{},nullptr,false,context,&options);
    };
    auto allowed = get(b);
    CHECK(allowed.status == 200 && allowed.body == "empty");
    CHECK(data.cookies(b.url,true) == L"private=yes");
    for (unsigned i = 0; i < 3; ++i) {
        auto blocked = get(b);
        CHECK(!blocked.status && blocked.body.empty() && !blocked.error.empty());
    }
    CHECK(get(a).body == "first=yes");
    auto redirected = get(b);
    CHECK(redirected.status == 200 && redirected.body == "empty");
    options.headers = "x-requested-with: private\n";
    auto needs_preflight = get(b);
    CHECK(!needs_preflight.status && needs_preflight.body.empty());
}

static void check_post() {
    Server site;
    std::string first, second;
    std::jthread server([&] { site.serve({}, {}, &first); site.serve({}, {}, &second); });
    FetchOptions options;
    options.method = "POST";
    options.headers = "content-type: application/octet-stream\nauthorization: Bearer example\ncookie: forged=yes\n";
    const std::string bytes("\0\xff" "A",3);
    auto result = request(site.url,4096,{}, {},bytes,nullptr,false,{nullptr,site.url,false},&options);
    CHECK(result.status == 200 && result.body == "empty");
    options.headers.clear();
    result = request(site.url,4096,{}, {},{},nullptr,false,{nullptr,site.url,false},&options);
    CHECK(result.status == 200);
    server.join();
    CHECK(first.starts_with("POST ") && first.ends_with(bytes));
    auto headers = first.substr(0,first.find("\r\n\r\n"));
    for (auto& c : headers) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    CHECK(headers.find("content-type: application/octet-stream") != headers.npos && headers.find("application/x-www-form-urlencoded") == headers.npos);
    CHECK(headers.find("authorization: bearer example") != headers.npos && headers.find("forged=yes") == headers.npos);
    CHECK(second.starts_with("POST "));
}

int main() {
    WSADATA wsa{};
    CHECK(WSAStartup(MAKEWORD(2,2),&wsa)==0);
    check_http();
    check_module_cors();
    check_post();
    WSACleanup();
}
