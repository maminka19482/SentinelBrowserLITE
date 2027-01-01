#include "site_data.h"
#include "http.h"
#include <windows.h>
#include <wincrypt.h>
#include <winhttp.h>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <map>
#include <mutex>

namespace sbl {
namespace {
using Text = std::wstring;
using View = std::wstring_view;
using Area = std::vector<std::pair<Text, Text>>;
using Areas = std::map<Text, Area>;
constexpr size_t area_limit = 512 * 1024; // UTF-16 code units
constexpr size_t total_limit = 4 * 1024 * 1024;
constexpr size_t file_limit = 16 * 1024 * 1024;
constexpr size_t site_limit = 256, item_limit = 1024;
constexpr size_t cookie_limit = 4096, cookies_per_site = 100;
constexpr int64_t max_age = 400 * 86400;

size_t units(const Area& area) {
    size_t n = 0;
    for (auto& [key, value] : area) n += key.size() + value.size() + 8;
    return n;
}
size_t units(const Areas& areas) {
    size_t n = 0;
    for (auto& [origin, area] : areas) n += origin.size() + units(area) + 16;
    return n;
}
int64_t now() {
    using namespace std::chrono;
    return duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
}
Text lower(View v) {
    Text s(v);
    for (auto& c : s) if (c >= L'A' && c <= L'Z') c += L'a' - L'A';
    return s;
}
View trim(View s) {
    while (!s.empty() && s.front() == L' ') s.remove_prefix(1);
    while (!s.empty() && s.back() == L' ') s.remove_suffix(1);
    return s;
}
View take(View& s, wchar_t separator) {
    auto end = s.find(separator);
    auto field = trim(s.substr(0,end));
    s = end == s.npos ? View{} : trim(s.substr(end+1));
    return field;
}
bool printable(View s) {
    return std::all_of(s.begin(), s.end(), [](wchar_t c) { return c >= 32 && c < 127; });
}
bool ip_host(View host) {
    return host.starts_with(L'[') || host.find_first_not_of(L"0123456789.") == host.npos;
}
bool domain_matches(View host, View domain) {
    if (host == domain) return true;
    if (ip_host(host) || ip_host(domain)) return false;
    return host.size() > domain.size() && host.ends_with(domain) && host[host.size()-domain.size()-1] == L'.';
}
bool public_suffix(View domain) {
    static constexpr std::string_view rules[] = {
#include "public_suffix.inc"
    };
    std::string key;
    key.reserve(domain.size());
    for (auto c : domain) key.push_back(static_cast<char>(c));
    const auto has = [&](const std::string& rule) { return std::binary_search(std::begin(rules),std::end(rules),rule); };
    if (has("!" + key)) return false;
    const auto dot = key.find('.');
    return dot == key.npos || has(key) || has("*" + key.substr(dot));
}
struct Cookie {
    Text name, value, path;
    int64_t expires = 0; // zero is session only
    bool http_only = false, secure = false, strict = false, host_only = true;

    bool valid() const {
        if (name.empty() || !path.starts_with(L'/') || !printable(path) ||
            !printable(name) || name.find_first_of(L" ()<>@,;:\\\"/[]?={}") != name.npos) return false;
        View v = value;
        if (v.size() >= 2 && v.front() == L'"' && v.back() == L'"') v = v.substr(1,v.size()-2);
        return printable(v) && v.find_first_of(L" \";,\\") == v.npos;
    }
    bool matches(View request) const {
        return request.starts_with(path) && (request.size() == path.size() || path.back() == L'/' || request[path.size()] == L'/');
    }
};
using Jar = std::vector<Cookie>;

// Keep the map node alive until commit. Rollback only swaps vectors and erases
// by iterator, even if the failure was an allocation inside serialization.
template<class Map> struct PendingChange {
    Map& map;
    typename Map::mapped_type previous;
    typename Map::iterator slot;
    bool committed = false;

    PendingChange(Map& target, const Text& origin, typename Map::mapped_type next = {})
        : map(target), slot(target.try_emplace(origin).first) {
        previous.swap(slot->second);
        slot->second.swap(next);
    }
    PendingChange(const PendingChange&) = delete;
    ~PendingChange() {
        if (!committed) slot->second.swap(previous);
        if (slot->second.empty()) map.erase(slot);
    }
};

std::optional<Cookie> parse_cookie(const WebAddress& address, View line, bool http, int64_t time, Text& scope) {
    if (line.size() > cookie_limit || !printable(line)) return {};
    auto pair = take(line, L';');
    if (pair.find(L'=') == pair.npos) return {};
    Cookie c;
    scope = address.host;
    c.name = take(pair, L'=');
    c.value = pair;
    c.path = address.path.substr(0, address.path.rfind(L'/'));
    if (c.path.empty()) c.path = L"/";
    bool domain = false, root = false, none = false;
    std::optional<int64_t> age;
    while (!line.empty()) {
        auto v = take(line,L';');
        auto attr = lower(take(v,L'='));
        if (attr == L"httponly") c.http_only = true;
        else if (attr == L"secure") c.secure = true;
        else if (attr == L"domain") {
            domain = true;
            if (v.starts_with(L'.')) v.remove_prefix(1);
            const auto candidate = lower(v);
            if (candidate.empty() || candidate.ends_with(L'.') || !domain_matches(address.host,candidate)) return {};
            const auto parsed = web_address(L"https://" + candidate + L"/");
            if (!parsed || parsed->host != candidate) return {};
            if (ip_host(candidate) || public_suffix(candidate)) {
                if (candidate != address.host) return {};
                scope = address.host;
                c.host_only = true;
            } else {
                scope = candidate;
                c.host_only = false;
            }
        } else if (attr == L"path") {
            root = v == L"/";
            if (v.starts_with(L'/')) c.path = v;
        } else if (attr == L"samesite") {
            c.strict = lower(v) == L"strict";
            none = lower(v) == L"none";
        } else if (attr == L"max-age") {
            bool negative = v.starts_with(L'-');
            if (negative) v.remove_prefix(1);
            if (v.empty() || v.find_first_not_of(L"0123456789") != v.npos) continue;
            int64_t seconds = 0;
            for (auto ch : v) seconds = std::min(max_age, seconds * 10 + (ch - L'0'));
            age = negative ? 0 : seconds;
        } else if (attr == L"expires") {
            SYSTEMTIME date{};
            FILETIME ft{};
            if (WinHttpTimeToSystemTime(Text(v).c_str(), &date) && SystemTimeToFileTime(&date, &ft)) {
                ULARGE_INTEGER ticks{};
                ticks.HighPart = ft.dwHighDateTime; ticks.LowPart = ft.dwLowDateTime;
                c.expires = std::min<int64_t>(time + max_age, static_cast<int64_t>(ticks.QuadPart / 10000000) - 11644473600LL);
                if (!c.expires) c.expires = -1;
            }
        }
    }
    if (age) c.expires = time + *age;
    auto name = lower(c.name);
    const bool host = name.starts_with(L"__host-");
    const bool http_prefix = name.starts_with(L"__http-") || name.starts_with(L"__host-http-");
    if (!c.valid() || (c.secure && !address.secure) || (c.http_only && !http) ||
        ((none || host || http_prefix || name.starts_with(L"__secure-")) && !c.secure) ||
        (http_prefix && !c.http_only) || (host && (domain || !root))) return {};
    return c;
}

// Length-prefixed UTF-16 keeps embedded NULs and unpaired JS surrogates intact.
struct Writer {
    std::string bytes = "SBL2";
    void number(uint32_t n) { bytes.append(reinterpret_cast<const char*>(&n),sizeof(n)); }
    void text(View s) {
        number(static_cast<uint32_t>(s.size()));
        bytes.append(reinterpret_cast<const char*>(s.data()),s.size()*sizeof(wchar_t));
    }
};
struct Reader {
    std::string_view bytes;
    struct Invalid {};
    uint32_t number() {
        uint32_t n;
        if (bytes.size() < sizeof(n)) throw Invalid{};
        memcpy(&n,bytes.data(),sizeof(n)); bytes.remove_prefix(sizeof(n));
        return n;
    }
    Text text(size_t limit) {
        auto n = number();
        if (n > limit || n > bytes.size()/sizeof(wchar_t)) throw Invalid{};
        Text result(n,L'\0');
        memcpy(result.data(),bytes.data(),n*sizeof(wchar_t)); bytes.remove_prefix(n*sizeof(wchar_t));
        return result;
    }
    Text origin() {
        auto key = text(300);
        auto address = web_address(key);
        if (!address || address->origin != key) throw Invalid{};
        return key;
    }
    Text domain() {
        auto key = text(300);
        auto address = web_address(L"https://" + key + L"/");
        if (!address || address->host != key) throw Invalid{};
        return key;
    }
};
struct Blob : DATA_BLOB {
    Blob() : DATA_BLOB{} {}
    ~Blob() { if (pbData) { SecureZeroMemory(pbData,cbData); LocalFree(pbData); } }
};
}

struct TabSession { Areas areas; };
struct SiteData::Impl {
    std::mutex mutex;
    std::filesystem::path file;
    Areas local;
    std::vector<std::weak_ptr<TabSession>> sessions;
    std::map<Text,Jar> jars;
    bool writable = true;
    HANDLE profile_lock = INVALID_HANDLE_VALUE;

    explicit Impl(const std::filesystem::path& profile) {
        if (profile.empty()) return;
        file = profile / L"site-data.bin";
        profile_lock = CreateFileW((profile/L"site-data.lock").c_str(), GENERIC_WRITE, 0, nullptr,
                                   OPEN_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        writable = profile_lock != INVALID_HANDLE_VALUE && load();
    }
    ~Impl() { if (profile_lock != INVALID_HANDLE_VALUE) CloseHandle(profile_lock); }

    void prune(int64_t time) {
        for (auto& [_,jar] : jars) std::erase_if(jar,[&](const Cookie& c) { return c.expires && c.expires <= time; });
        std::erase_if(jars,[](auto& item) { return item.second.empty(); });
    }
    size_t cookie_units() const {
        size_t n = 0;
        for (const auto& [origin,jar] : jars) {
            n += origin.size();
            for (const auto& c : jar) n += 32 + c.name.size() + c.value.size() + c.path.size();
        }
        return n;
    }
    bool load() {
        std::ifstream input(file,std::ios::binary|std::ios::ate);
        if (!input) {
            std::error_code ec;
            return !std::filesystem::exists(file,ec) && !ec;
        }
        const auto n = input.tellg();
        if (n <= 0 || n > static_cast<std::streamoff>(file_limit)) return false;
        std::vector<BYTE> bytes(static_cast<size_t>(n));
        if (!input.seekg(0).read(reinterpret_cast<char*>(bytes.data()),n)) return false;
        DATA_BLOB encrypted{static_cast<DWORD>(bytes.size()), bytes.data()};
        Blob plain;
        if (!CryptUnprotectData(&encrypted,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&plain) ||
            plain.cbData > file_limit) return false;
        Reader r{{reinterpret_cast<char*>(plain.pbData),plain.cbData}};
        const bool legacy = r.bytes.starts_with("SBL1");
        if (!legacy && !r.bytes.starts_with("SBL2")) return false;
        r.bytes.remove_prefix(4);
        try {
            while (!r.bytes.empty()) {
                auto tag = r.number();
                auto origin = tag == 3 && !legacy ? r.domain() : r.origin();
                auto count = r.number();
                if (tag == 1 && count && count <= item_limit && local.size() < site_limit && !local.contains(origin)) {
                    auto& area = local[origin];
                    while (count--) {
                        auto key = r.text(area_limit);
                        area.emplace_back(std::move(key),r.text(area_limit));
                    }
                    if (units(area) > area_limit) throw Reader::Invalid{};
                } else if (((tag == 2 && legacy) || (tag == 3 && !legacy)) && count && count <= cookies_per_site && jars.size() < site_limit) {
                    const bool secure_origin = origin.starts_with(L"https://");
                    if (legacy) origin = web_address(origin)->host;
                    else if (jars.contains(origin)) throw Reader::Invalid{};
                    auto& jar = jars[origin];
                    while (count--) {
                        Cookie c{r.text(cookie_limit),r.text(cookie_limit),r.text(8192)};
                        c.expires = r.number();
                        auto flags = r.number();
                        c.http_only = flags & 1; c.secure = (flags & 2) != 0; c.strict = (flags & 4) != 0;
                        c.host_only = legacy || (flags & 8) != 0;
                        if (!c.valid() || !c.expires || flags > (legacy ? 7u : 15u) ||
                            (legacy && c.secure && !secure_origin) || (!c.host_only && public_suffix(origin))) throw Reader::Invalid{};
                        const auto old = std::find_if(jar.begin(),jar.end(),[&](auto& x) { return x.name == c.name && x.path == c.path; });
                        if (old != jar.end()) *old = std::move(c);
                        else if (jar.size() < cookies_per_site) jar.push_back(std::move(c));
                    }
                } else throw Reader::Invalid{};
            }
            if (units(local) > total_limit || cookie_units() > total_limit / 4) throw Reader::Invalid{};
        } catch (Reader::Invalid&) { local.clear(); jars.clear(); return false; }
        prune(now());
        return true;
    }
    bool save(std::stop_token stop = {}, std::chrono::steady_clock::time_point deadline =
              std::chrono::steady_clock::time_point::max()) const {
        auto interrupted = [&] { return stop.stop_requested() || std::chrono::steady_clock::now() >= deadline; };
        if (interrupted()) return false;
        if (file.empty()) return true;
        if (!writable) return false;
        Writer w;
        for (const auto& [origin,area] : local) {
            if (interrupted()) return false;
            if (area.empty()) continue;
            w.number(1); w.text(origin); w.number(static_cast<uint32_t>(area.size()));
            for (auto& [k,v] : area) { w.text(k); w.text(v); }
        }
        for (auto& [origin,jar] : jars) {
            if (interrupted()) return false;
            auto count = std::count_if(jar.begin(),jar.end(),[](auto& c) { return c.expires != 0; });
            if (!count) continue;
            w.number(3); w.text(origin); w.number(static_cast<uint32_t>(count));
            for (auto& c : jar) if (c.expires) {
                w.text(c.name); w.text(c.value); w.text(c.path);
                w.number(static_cast<uint32_t>(c.expires));
                w.number(static_cast<unsigned>(c.http_only) | (c.secure << 1) | (c.strict << 2) | (c.host_only << 3));
            }
        }
        if (w.bytes.size() > file_limit || interrupted()) return false;
        DATA_BLOB plain{static_cast<DWORD>(w.bytes.size()),reinterpret_cast<BYTE*>(w.bytes.data())};
        Blob encrypted;
        if (!CryptProtectData(&plain,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&encrypted) ||
            encrypted.cbData > file_limit || interrupted()) return false;
        auto temp = file.wstring() + L".tmp";
        DeleteFileW(temp.c_str());
        auto handle = CreateFileW(temp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
        if (handle == INVALID_HANDLE_VALUE) return false;
        DWORD written = 0;
        bool ok = !interrupted() && WriteFile(handle,encrypted.pbData,encrypted.cbData,&written,nullptr) &&
                  written == encrypted.cbData && !interrupted() && FlushFileBuffers(handle);
        CloseHandle(handle);
        if (ok && !interrupted() && MoveFileExW(temp.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) return true;
        DeleteFileW(temp.c_str());
        return false;
    }
};

SiteData::SiteData(const std::filesystem::path& profile) : impl_(std::make_unique<Impl>(profile)) {}
SiteData::~SiteData() = default;
StorageSession SiteData::new_session() {
    std::lock_guard lock(impl_->mutex);
    std::erase_if(impl_->sessions,[](auto& s) { return s.expired(); });
    auto session = std::make_shared<TabSession>();
    impl_->sessions.emplace_back(session);
    return session;
}
bool SiteData::clear(View url) {
    auto addr = web_address(url);
    if (!addr) return false;
    std::lock_guard lock(impl_->mutex);
    PendingChange area(impl_->local,addr->origin);
    using Change = PendingChange<decltype(impl_->jars)>;
    std::vector<std::unique_ptr<Change>> changes;
    for (auto& [scope,jar] : impl_->jars) {
        if (!domain_matches(addr->host,scope)) continue;
        auto next = jar;
        std::erase_if(next,[&](auto& c) { return !c.host_only || scope == addr->host; });
        if (next.size() != jar.size()) changes.push_back(std::make_unique<Change>(impl_->jars,scope,std::move(next)));
    }
    if (!impl_->save()) return false;
    area.committed = true;
    for (auto& change : changes) change->committed = true;
    for (auto& weak : impl_->sessions) if (auto s = weak.lock()) s->areas.erase(addr->origin);
    return true;
}
Text SiteData::cookies(View url, bool http, bool cross_site) {
    auto addr = web_address(url);
    if (!addr) return {};
    std::lock_guard lock(impl_->mutex);
    const auto time = now();
    std::vector<const Cookie*> matches;
    for (auto& [scope,jar] : impl_->jars) {
        if (!domain_matches(addr->host,scope)) continue;
        for (auto& c : jar) {
            if ((c.host_only && scope != addr->host) || (c.http_only && !http) || (c.secure && !addr->secure) ||
                (c.strict && cross_site) || (c.expires && c.expires <= time) || !c.matches(addr->path)) continue;
            matches.push_back(&c);
        }
    }
    std::stable_sort(matches.begin(),matches.end(),[](auto* a,auto* b) { return a->path.size() > b->path.size(); });
    Text result;
    for (auto* c : matches) {
        if (result.size() + c->name.size() + c->value.size() + 3 > 16384) break;
        if (!result.empty()) result += L"; ";
        result += c->name + L"=" + c->value;
    }
    return result;
}
void SiteData::set_cookie(View url, View line, bool http) {
    if (line.size() > cookie_limit) return;
    set_cookies(url,{Text(line)},http,{},std::chrono::steady_clock::time_point::max());
}
void SiteData::set_cookies(View url, const std::vector<Text>& lines, bool http, std::stop_token stop,
                           std::chrono::steady_clock::time_point deadline) {
    auto interrupted = [&] { return stop.stop_requested() || std::chrono::steady_clock::now() >= deadline; };
    if (interrupted()) return;
    auto addr = web_address(url);
    if (!addr) return;
    std::lock_guard lock(impl_->mutex);
    if (interrupted()) return;
    auto time = now();
    impl_->prune(time);
    auto& jars = impl_->jars;
    std::map<Text,Jar> next_jars;
    bool persist = false, changed = false;
    for (auto& line : lines) {
        if (interrupted()) return;
        Text scope;
        auto c = parse_cookie(*addr,line,http,time,scope);
        if (!c) continue;
        // An insecure response cannot shadow a Secure cookie, including
        // one on a parent domain or a more specific request path.
        if (!addr->secure) {
            bool shadows_secure = false;
            for (auto& [domain,jar] : jars) {
                if (!domain_matches(domain,scope) && !domain_matches(scope,domain)) continue;
                for (auto& existing : jar)
                    if (existing.secure && existing.name == c->name && existing.matches(c->path)) shadows_secure = true;
            }
            if (shadows_secure) continue;
        }
        auto [entry,added] = next_jars.try_emplace(scope);
        if (added) if (auto found = jars.find(scope); found != jars.end()) entry->second = found->second;
        auto& next = entry->second;
        auto old = std::find_if(next.begin(),next.end(),[&](auto& x) { return x.name == c->name && x.path == c->path; });
        if (old != next.end() && old->http_only && !http) continue;
        const bool was_persistent = old != next.end() && old->expires;
        const bool remove = c->expires && c->expires <= time;
        const bool persistent = c->expires && !remove;
        if (remove) {
            if (old == next.end()) continue;
            next.erase(old);
        } else if (old != next.end()) *old = std::move(*c);
        else if (next.size() < cookies_per_site) next.push_back(std::move(*c));
        else continue;
        changed = true;
        persist |= was_persistent || persistent;
    }
    if (!changed || interrupted()) return;
    using Change = PendingChange<decltype(impl_->jars)>;
    std::vector<std::unique_ptr<Change>> changes;
    for (auto& [scope,next] : next_jars) changes.push_back(std::make_unique<Change>(jars,scope,std::move(next)));
    if (jars.size() > site_limit || impl_->cookie_units() > total_limit / 4 || interrupted()) return;
    const bool commit = !persist || impl_->save(stop,deadline);
    for (auto& change : changes) change->committed = commit;
}
std::vector<Text> SiteData::keys(const StorageSession& session, const Text& origin) {
    std::lock_guard lock(impl_->mutex);
    auto& areas = session ? session->areas : impl_->local;
    std::vector<Text> result;
    if (auto it = areas.find(origin); it != areas.end()) for (auto& entry : it->second) result.push_back(entry.first);
    return result;
}
std::optional<Text> SiteData::get(const StorageSession& session, const Text& origin, View key) {
    std::lock_guard lock(impl_->mutex);
    auto& areas = session ? session->areas : impl_->local;
    if (auto it = areas.find(origin); it != areas.end()) for (auto& [k,v] : it->second) if (key == k) return v;
    return {};
}
bool SiteData::update(const StorageSession& session, const Text& origin, std::optional<Text> key, std::optional<Text> value) {
    if ((key && key->size() > area_limit) || (value && value->size() > area_limit)) return false;
    std::lock_guard lock(impl_->mutex);
    auto& areas = session ? session->areas : impl_->local;
    auto found = areas.find(origin);
    if (found == areas.end() && (!key || !value)) return true;
    if (found == areas.end() && areas.size() >= site_limit) return false;
    Area next = found == areas.end() ? Area{} : found->second;
    if (!key) next.clear();
    else {
        auto it = std::find_if(next.begin(),next.end(),[&](auto& e) { return e.first == *key; });
        if (!value) {
            if (it == next.end()) return true;
            next.erase(it);
        } else if (it != next.end()) {
            if (it->second == *value) return true;
            it->second = std::move(*value);
        } else next.emplace_back(std::move(*key),std::move(*value));
    }
    if (next.size() > item_limit || units(next) > area_limit) return false;
    PendingChange change(areas,origin,std::move(next));
    size_t total = 0;
    if (session) {
        for (auto& weak : impl_->sessions) if (auto s = weak.lock()) total += units(s->areas);
    } else total = units(areas);
    change.committed = total <= total_limit && (session || impl_->save());
    return change.committed;
}
}
