#include "check.h"
#include "http.h"
#include "site_data.h"
#include <winsock2.h>
#include <thread>

using namespace sbl;

namespace {
struct Server {
    SOCKET listener = socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    std::wstring url;
    std::string address, input;
    Server() {
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        CHECK(bind(listener,reinterpret_cast<sockaddr*>(&local),sizeof(local)) == 0);
        int size = sizeof(local);
        CHECK(getsockname(listener,reinterpret_cast<sockaddr*>(&local),&size) == 0);
        CHECK(listen(listener,8) == 0);
        address = "http://127.0.0.1:" + std::to_string(ntohs(local.sin_port));
        url.assign(address.begin(),address.end());
    }
    ~Server() { closesocket(listener); }
    void serve(std::string headers, std::string redirect = {}, std::string body = "export const n=42") {
        const auto client = accept(listener,nullptr,nullptr);
        CHECK(client != INVALID_SOCKET);
        DWORD timeout = 5000;
        setsockopt(client,SOL_SOCKET,SO_RCVTIMEO,reinterpret_cast<char*>(&timeout),sizeof(timeout));
        input.clear();
        while (input.find("\r\n\r\n") == input.npos) {
            char buffer[4096];
            const auto n = recv(client,buffer,sizeof(buffer),0);
            CHECK(n > 0 && input.size() < 32768);
            input.append(buffer,n);
        }
        const std::string response = "HTTP/1.1 " + (redirect.empty() ? std::string("200 OK\r\n") :
            "302 Found\r\nLocation: " + redirect + "\r\n") + headers +
            "Content-Type: text/javascript\r\nConnection: close\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
        // A rejected CORS response may close before reading any body.
        send(client,response.data(),static_cast<int>(response.size()),0);
        closesocket(client);
    }
    std::string header(std::string_view name) const {
        const auto marker = "\r\n" + std::string(name) + ": ";
        auto at = input.find(marker);
        if (at == input.npos) return {};
        at += marker.size();
        return input.substr(at,input.find("\r\n",at)-at);
    }
    bool pending() const {
        fd_set sockets; FD_ZERO(&sockets); FD_SET(listener,&sockets);
        timeval wait{};
        return select(0,&sockets,nullptr,nullptr,&wait) > 0;
    }
};

void responses() {
    Server page, cdn;
    SiteData data;
    data.set_cookie(page.url,L"page=one; Path=/",true);
    data.set_cookie(cdn.url,L"cdn=two; Path=/",true);
    CookieContext context{&data,page.url,false};
    CorsOptions cors;
    const auto get = [&](Server& server,std::string headers,bool allowed) {
        std::jthread worker([&] { server.serve(std::move(headers)); });
        auto reply = request(server.url,4096,{}, {},{},nullptr,false,context,nullptr,nullptr,&cors);
        CHECK(allowed ? reply.status == 200 && reply.body == "export const n=42" :
                       reply.status == 0 && reply.body.empty() && !reply.error.empty());
        worker.join();
        return reply;
    };
    get(page,"",true);
    CHECK(page.header("Origin").empty() && page.header("Cookie") == "page=one");
    const auto grant = "Access-Control-Allow-Origin: " + page.address + "\r\n";
    get(cdn,grant,true);
    CHECK(cdn.header("Origin") == page.address && cdn.header("Cookie").empty());
    get(cdn,"Access-Control-Allow-Origin: *\r\nSet-Cookie: dropped=1\r\n",true);
    CHECK(data.cookies(cdn.url,true) == L"cdn=two");
    get(cdn,"",false);
    get(cdn,"Access-Control-Allow-Origin: null\r\n",false);
    get(cdn,"Access-Control-Allow-Origin: https://other.test\r\n",false);
    get(cdn,grant + grant,false);
    get(cdn,grant + "Access-Control-Allow-Origin: *\r\n",false);
    get(cdn,"Access-Control-Allow-Origin: * , *\r\n",false);
    get(cdn,"Access-Control-Allow-Origin: " + page.address + "/\r\n",false);
    get(cdn,"Access-Control-Allow-Origin: " + std::string(9000,'x') + "\r\n",false);
    cors.include_credentials = true;
    get(cdn,"Access-Control-Allow-Origin: *\r\nAccess-Control-Allow-Credentials: true\r\n",false);
    get(cdn,grant,false);
    get(cdn,grant + "Access-Control-Allow-Credentials: True\r\n",false);
    get(cdn,grant + "Access-Control-Allow-Credentials: true\r\nAccess-Control-Allow-Credentials: true\r\n",false);
    get(cdn,grant + "Access-Control-Allow-Credentials: true\r\nSet-Cookie: saved=3\r\n",true);
    CHECK(cdn.header("Cookie") == "cdn=two" && data.cookies(cdn.url,true) == L"cdn=two; saved=3");
    cors.include_credentials = false;
    context.initiator = L"HTTP://EXAMPLE.org:80/path";
    get(cdn,"Access-Control-Allow-Origin: http://example.org\r\n",true);
    CHECK(cdn.header("Origin") == "http://example.org");
    context.initiator = L"http://[0:0::1]:80/path";
    get(cdn,"Access-Control-Allow-Origin: http://[::1]\r\n",true);
    CHECK(cdn.header("Origin") == "http://[::1]");
}

void redirects() {
    Server page, first, second;
    CorsOptions cors;
    CookieContext context{nullptr,page.url,false};
    const auto grant = "Access-Control-Allow-Origin: " + page.address + "\r\n";
    {
        std::jthread a([&] { page.serve("",first.address + "/entry.js"); });
        std::jthread b([&] { first.serve(grant); });
        auto reply = request(page.url,4096,{}, {},{},nullptr,false,context,nullptr,nullptr,&cors);
        CHECK(reply.status == 200 && reply.url == first.url + L"/entry.js");
    }
    CHECK(first.header("Origin") == page.address);
    {
        std::jthread a([&] { first.serve("",second.address + "/never.js"); });
        auto reply = request(first.url,4096,{}, {},{},nullptr,false,context,nullptr,nullptr,&cors);
        CHECK(!reply.status && reply.body.empty());
    }
    CHECK(!second.pending());
    {
        std::jthread a([&] { first.serve(grant,second.address + "/entry.js"); });
        std::jthread b([&] { second.serve("Access-Control-Allow-Origin: null\r\n"); });
        auto reply = request(first.url,4096,{}, {},{},nullptr,false,context,nullptr,nullptr,&cors);
        CHECK(reply.status == 200);
    }
    CHECK(first.header("Origin") == page.address && second.header("Origin") == "null");
    {
        std::jthread a([&] { first.serve(grant,page.address + "/back.js"); });
        std::jthread b([&] { page.serve(""); });
        auto reply = request(first.url,4096,{}, {},{},nullptr,false,context,nullptr,nullptr,&cors);
        CHECK(!reply.status && reply.body.empty());
    }
    CHECK(page.header("Origin") == "null");
    {
        std::jthread a([&] { first.serve(grant,second.address + "/denied.js"); });
        auto permit = [&](std::wstring_view url) { return !url.starts_with(second.url); };
        auto reply = request(first.url,4096,{},permit,{},nullptr,false,context,nullptr,nullptr,&cors);
        CHECK(reply.blocked && !reply.status);
    }
    CHECK(!second.pending());
    context.initiator = L"https://example.org/";
    CHECK(!request(first.url,4096,{}, {},{},nullptr,false,context,nullptr,nullptr,&cors).status);
    CHECK(!first.pending());
    context.initiator = {};
    CHECK(!request(first.url,4096,{}, {},{},nullptr,false,context,nullptr,nullptr,&cors).status);
    CHECK(!first.pending());
}
}

int main() {
    WSADATA wsa{};
    CHECK(WSAStartup(MAKEWORD(2,2),&wsa) == 0);
    responses();
    redirects();
    WSACleanup();
}
