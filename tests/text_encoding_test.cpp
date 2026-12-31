#include "check.h"
#include "text_encoding.h"
#include "document.h"
#include "reader.h"

#include <string>
#include <string_view>
#include <algorithm>
#include <cstdlib>
#include <new>

static std::size_t largest_allocation;
void* operator new(std::size_t size) {
    largest_allocation = std::max(largest_allocation,size);
    if (auto* ptr = std::malloc(size ? size : 1)) return ptr;
    throw std::bad_alloc();
}
void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { std::free(ptr); }

namespace {

void http_charset_wins_over_meta() {
    const std::string prefix = "<meta charset=utf-8><title>Google</title><p>Men";
    std::string body = prefix + "\xfc</p>";
    CHECK(sbl::decode_response_text(body, L"text/html;charset=ISO-8859-1", 1024));
    CHECK(body == prefix + "\xc3\xbc</p>");
}

void html_windows1252_aliases() {
    for (const auto label : {L"windows-1252", L"ISO-8859-1", L"latin1", L"us-ascii", L"ascii",
                             L"cp1252", L"iso_8859-1:1987"}) {
        std::string body = "Men\xfc \x80 \x93quoted\x94";
        CHECK(sbl::decode_response_text(body, std::wstring(L"text/html; charset=") + label, 1024));
        CHECK(body == "Men\xc3\xbc \xe2\x82\xac \xe2\x80\x9cquoted\xe2\x80\x9d");
    }
    std::string quoted = "Men\xfc";
    CHECK(sbl::decode_response_text(quoted,
        L"Text/HTML ; other=\"a;charset=UTF-8;b\" ; ChArSeT = \"  WiNdOwS-1252  \" ; ignored=x", 1024));
    CHECK(quoted == "Men\xc3\xbc");
    std::string single_quoted = "\x80";
    CHECK(sbl::decode_response_text(single_quoted, L"text/html; charset = ' latin1 '", 3));
    CHECK(single_quoted == "\xe2\x82\xac");
}

void utf8_is_unchanged() {
    const std::string source = "<p>Men\xc3\xbc \xe2\x82\xac \xf0\x9f\x98\x80</p>";
    std::string body = source;
    CHECK(sbl::decode_response_text(body, L"text/html; charset=Utf-8", source.size()));
    CHECK(body == source);
    std::string bom = "\xef\xbb\xbf" + source;
    CHECK(sbl::decode_response_text(bom, L"text/html; charset=ISO-8859-1", source.size()));
    CHECK(bom == source);
    std::string empty_bom = "\xef\xbb\xbf";
    CHECK(sbl::decode_response_text(empty_bom, L"", 0) && empty_bom.empty());
}

void utf16_bom_wins_over_http_charset() {
    const std::string expected = "A\xc3\xbc \xe2\x82\xac \xf0\x9f\x98\x80";
    std::string little("\xff\xfe\x41\0\xfc\0\x20\0\xac\x20\x20\0\x3d\xd8\0\xde", 16);
    CHECK(sbl::decode_response_text(little, L"text/html; charset=windows-1252", expected.size()));
    CHECK(little == expected);
    std::string big("\xfe\xff\0\x41\0\xfc\0\x20\x20\xac\0\x20\xd8\x3d\xde\0", 16);
    CHECK(sbl::decode_response_text(big, L"text/html; charset=utf-8", expected.size()));
    CHECK(big == expected);
    std::string empty_bom = "\xff\xfe";
    CHECK(sbl::decode_response_text(empty_bom, L"", 0) && empty_bom.empty());
}

void unknown_charsets_use_the_default() {
    const std::string source = "<p>Men\xc3\xbc</p>";
    for (const auto type : {L"", L"text/html", L"text/html; charset=unknown",
                            L"text/html; x-charset=windows-1252",
                            L"text/html; value=\"charset=windows-1252\"",
                            L"text/html; charset=\"windows-1252"}) {
        std::string body = source;
        CHECK(sbl::decode_response_text(body, type, source.size()));
        CHECK(body == source);
    }
}

void conversion_limits_preserve_original_bytes() {
    std::string body = "\xfc\x80";
    const std::string source = body;
    CHECK(!sbl::decode_response_text(body, L"text/html; charset=ISO-8859-1", 4));
    CHECK(body == source);
    CHECK(sbl::decode_response_text(body, L"text/html; charset=ISO-8859-1", 5));
    CHECK(body == "\xc3\xbc\xe2\x82\xac");
    std::string utf16("\xff\xfe\xac\x20", 4);
    const std::string original_utf16 = utf16;
    CHECK(!sbl::decode_response_text(utf16, L"", 2) && utf16 == original_utf16);
    for (const std::string invalid : {std::string("\xff\xfe\0", 3),
                                      std::string("\xff\xfe\0\xd8", 4),
                                      std::string("\xfe\xff\xdc\0", 4)}) {
        std::string copy = invalid;
        CHECK(sbl::decode_response_text(copy, L"", 1024) && copy == "\xef\xbf\xbd");
    }
    std::string invalid_utf8 = "\xef\xbb\xbf\xfc";
    const std::string original_utf8 = invalid_utf8;
    CHECK(!sbl::decode_response_text(invalid_utf8, L"text/html; charset=utf-8", 2) && invalid_utf8 == original_utf8);
    CHECK(sbl::decode_response_text(invalid_utf8, L"text/html; charset=utf-8", 3) && invalid_utf8 == "\xef\xbf\xbd");
    std::string oversized = "abc";
    CHECK(!sbl::decode_response_text(oversized, L"text/html; charset=utf-8", 2) && oversized == "abc");
    CHECK(!sbl::decode_response_text(oversized, L"text/html", 2) && oversized == "abc");
    std::string empty;
    CHECK(sbl::decode_response_text(empty, L"text/html; charset=latin1", 0) && empty.empty());
}

void metadata_and_legacy_encodings() {
    std::string meta = "<meta charset=windows-1252><p>Men\xfc \x80</p>";
    CHECK(sbl::decode_response_text(meta,L"text/html",1024));
    CHECK(meta == "<meta charset=windows-1252><p>Men\xc3\xbc \xe2\x82\xac</p>");
    std::string cyrillic = "\xcf\xf0\xe8\xe2\xe5\xf2";
    CHECK(sbl::decode_response_text(cyrillic,L"text/html; charset=windows-1251",1024));
    CHECK(cyrillic == "Привет");
    std::string japanese = "\x93\xfa\x96\x7b";
    CHECK(sbl::decode_response_text(japanese,L"text/html; charset=Shift_JIS",1024));
    CHECK(japanese == "日本");
    std::string utf16("A\0B\0",4);
    CHECK(sbl::decode_response_text(utf16,L"text/html; charset=utf-16",2) && utf16 == "AB");
    std::string plain = "<meta charset=windows-1252>Men\xc3\xbc";
    const auto original = plain;
    CHECK(sbl::decode_response_text(plain,L"text/plain",1024,false) && plain == original);
}

void malformed_sequences_replay_without_growing_input() {
    const std::string replacement = "\xef\xbf\xbd";
    std::string gb = "\x81\x30\x81\x20";
    CHECK(sbl::decode_response_text(gb,L"text/html; charset=gb18030",8));
    CHECK(gb == replacement + "0" + replacement + " ");
    std::string gb_short = "\x81\x30\x20";
    CHECK(sbl::decode_response_text(gb_short,L"text/html; charset=gb18030",5));
    CHECK(gb_short == replacement + "0 ");
    std::string iso = "\x1b\x28\x58";
    CHECK(sbl::decode_response_text(iso,L"text/html; charset=iso-2022-jp",5) && iso == replacement + "(X");
    std::string iso_end = "\x1b\x28";
    CHECK(sbl::decode_response_text(iso_end,L"text/html; charset=iso-2022-jp",4) && iso_end == replacement + "(");
    std::string utf16("\0\xd8\x41\0",4);
    CHECK(sbl::decode_response_text(utf16,L"text/html; charset=utf-16le",4) && utf16 == replacement + "A");
    std::string repeated;
    for (unsigned i = 0; i < 20000; ++i) repeated.append("\0\xd8\x41\0",4);
    const auto original = repeated;
    CHECK(!sbl::decode_response_text(repeated,L"text/html; charset=utf-16le",original.size()-1) && repeated == original);
    CHECK(sbl::decode_response_text(repeated,L"text/html; charset=utf-16le",original.size()));
    CHECK(repeated.size() == original.size());
}

void bounded_allocations_and_rendering() {
    std::string utf8(1024*1024,'a');
    const auto* buffer = utf8.data();
    largest_allocation = 0;
    CHECK(sbl::decode_response_text(utf8,L"text/html; charset=utf-8",utf8.size()));
    CHECK(utf8.data() == buffer && largest_allocation < 1024);
    std::string utf16;
    for (unsigned i = 0; i < 512*1024; ++i) utf16.append("A\0",2);
    largest_allocation = 0;
    CHECK(sbl::decode_response_text(utf16,L"text/html; charset=utf-16le",512*1024));
    CHECK(utf16.size() == 512*1024 && std::ranges::all_of(utf16,[](char ch) { return ch == 'A'; }));
    CHECK(largest_allocation < 1024*1024);

    std::string html = "<!doctype html><meta charset=windows-1252><title>Menü</title><p>Menü € 日本</p>";
    CHECK(sbl::decode_response_text(html,L"text/html; charset=utf-8",4096));
    auto document = sbl::parse_document(html);
    CHECK(document.title == "Menü");
    sbl::Reader reader;
    const sbl::PageData data;
    CHECK(reader.load_page(document.markup,data,16));
    reader.select_all();
    CHECK(reader.selection().find("Menü € 日本") != std::string::npos);
}

} // namespace

int main() {
    http_charset_wins_over_meta();
    html_windows1252_aliases();
    utf8_is_unchanged();
    utf16_bom_wins_over_http_charset();
    unknown_charsets_use_the_default();
    conversion_limits_preserve_original_bytes();
    metadata_and_legacy_encodings();
    malformed_sequences_replay_without_growing_input();
    bounded_allocations_and_rendering();
}
