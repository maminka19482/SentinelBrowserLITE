// The non-interactive parts of sbl::file_actions.
//
// webp_cli: the whole --webp contract — flag, two paths, digits-only bounded
// max-edge defaulting to 1280, and CREATE_NEW publication that never replaces an
// existing WebP and leaves nothing behind on a refusal.
// print_page_height / paginate_pages: the pure print geometry, including the
// clamp that keeps the page raster bounded and the page cap.
// No dialogs, no printer, no window is created here.
#include "file_actions.h"
#include "reader.h"
#include "check.h"

#include <windows.h>
#include <objbase.h>
#include <objidl.h>
#include <ocidl.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

constexpr unsigned kPngW = 2000, kPngH = 800;

// The fit_within() rounding of image.cpp: the wide source is capped by its
// width, and the height is the rounded aspect.
int expected_height(unsigned max_edge) {
    const auto edge = static_cast<unsigned long long>(max_edge);
    return static_cast<int>((static_cast<unsigned long long>(kPngH) * edge + kPngW / 2) / kPngW);
}

std::vector<unsigned char> read_stream(IStream* stream) {
    LARGE_INTEGER zero{};
    ULARGE_INTEGER pos{};
    CHECK(SUCCEEDED(stream->Seek(zero, STREAM_SEEK_SET, &pos)));
    STATSTG st{};
    CHECK(SUCCEEDED(stream->Stat(&st, STATFLAG_NONAME)));
    CHECK(st.cbSize.QuadPart > 0 && st.cbSize.QuadPart <= (64u << 20));
    std::vector<unsigned char> out(static_cast<std::size_t>(st.cbSize.QuadPart));
    ULONG got = 0;
    CHECK(SUCCEEDED(stream->Read(out.data(), static_cast<ULONG>(out.size()), &got)));
    CHECK(got == static_cast<ULONG>(out.size()));
    return out;
}

// A wide, deterministic PNG so the default cap actually shrinks something.
std::vector<unsigned char> make_png(IWICImagingFactory* factory, unsigned w, unsigned h) {
    ComPtr<IWICBitmap> bitmap;
    CHECK(SUCCEEDED(factory->CreateBitmap(w, h, GUID_WICPixelFormat32bppBGRA, WICBitmapCacheOnLoad,
                                         &bitmap)));
    {
        WICRect rc{0, 0, static_cast<INT>(w), static_cast<INT>(h)};
        ComPtr<IWICBitmapLock> lock;
        CHECK(SUCCEEDED(bitmap->Lock(&rc, WICBitmapLockWrite, &lock)));
        UINT stride = 0, size = 0;
        BYTE* data = nullptr;
        CHECK(SUCCEEDED(lock->GetStride(&stride)));
        CHECK(SUCCEEDED(lock->GetDataPointer(&size, &data)));
        CHECK(data && size >= static_cast<std::size_t>(stride) * h);
        for (unsigned y = 0; y < h; ++y) {
            unsigned char* row = data + static_cast<std::size_t>(y) * stride;
            for (unsigned x = 0; x < w; ++x) {
                unsigned char* p = row + static_cast<std::size_t>(x) * 4;
                p[0] = static_cast<unsigned char>((x * 255u) / w);
                p[1] = static_cast<unsigned char>((y * 255u) / h);
                p[2] = static_cast<unsigned char>(((x + y) * 255u) / (w + h));
                p[3] = 0xff;
            }
        }
    }

    ComPtr<IStream> memory;
    CHECK(SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &memory)));
    ComPtr<IWICStream> stream;
    CHECK(SUCCEEDED(factory->CreateStream(&stream)));
    CHECK(SUCCEEDED(stream->InitializeFromIStream(memory.Get())));

    ComPtr<IWICBitmapEncoder> encoder;
    CHECK(SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)));
    CHECK(SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)));
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> props;
    CHECK(SUCCEEDED(encoder->CreateNewFrame(&frame, &props)));
    CHECK(SUCCEEDED(frame->Initialize(props.Get())));
    CHECK(SUCCEEDED(frame->SetSize(w, h)));
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    CHECK(SUCCEEDED(frame->SetPixelFormat(&format)));

    IWICBitmapSource* source = bitmap.Get();
    ComPtr<IWICFormatConverter> converter;
    if (!IsEqualGUID(format, GUID_WICPixelFormat32bppBGRA)) {
        CHECK(SUCCEEDED(factory->CreateFormatConverter(&converter)));
        CHECK(SUCCEEDED(converter->Initialize(bitmap.Get(), format, WICBitmapDitherTypeNone, nullptr,
                                              0.0, WICBitmapPaletteTypeCustom)));
        source = converter.Get();
    }
    CHECK(SUCCEEDED(frame->WriteSource(source, nullptr)));
    CHECK(SUCCEEDED(frame->Commit()));
    CHECK(SUCCEEDED(encoder->Commit()));
    CHECK(SUCCEEDED(stream->Commit(STGC_DEFAULT)));
    return read_stream(memory.Get());
}

std::filesystem::path make_scratch_dir() {
    wchar_t base[MAX_PATH];
    const DWORD length = GetTempPathW(MAX_PATH, base);
    CHECK(length > 0 && length < MAX_PATH);
    std::filesystem::path dir(base);
    dir /= L"Sbl-Aktionen-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
           std::to_wstring(GetTickCount64());
    CHECK(CreateDirectoryW(dir.c_str(), nullptr) != 0);
    return dir;
}

bool write_file(const std::filesystem::path& path, const std::vector<unsigned char>& bytes) {
    HANDLE handle = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = bytes.size() <= 0xffffffffu &&
                    WriteFile(handle, bytes.data(), static_cast<DWORD>(bytes.size()), &written,
                              nullptr) &&
                    written == bytes.size();
    CloseHandle(handle);
    return ok;
}

bool read_file(const std::filesystem::path& path, std::vector<unsigned char>& out) {
    HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    bool ok = GetFileSizeEx(handle, &size) && size.QuadPart > 0 && size.QuadPart <= (64ll << 20);
    if (ok) {
        out.resize(static_cast<std::size_t>(size.QuadPart));
        DWORD got = 0;
        ok = ReadFile(handle, out.data(), static_cast<DWORD>(out.size()), &got, nullptr) != 0 &&
             got == out.size();
    }
    CloseHandle(handle);
    return ok;
}

bool file_exists(const std::filesystem::path& path) {
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

bool has_tag(const std::vector<unsigned char>& bytes, std::size_t offset, const char* tag) {
    for (std::size_t i = 0; tag[i]; ++i)
        if (offset + i >= bytes.size() || bytes[offset + i] != static_cast<unsigned char>(tag[i]))
            return false;
    return true;
}

std::uint32_t le16(const std::vector<unsigned char>& v, std::size_t o) {
    return static_cast<std::uint32_t>(v[o]) | (static_cast<std::uint32_t>(v[o + 1]) << 8);
}

std::uint32_t le24(const std::vector<unsigned char>& v, std::size_t o) {
    return le16(v, o) | (static_cast<std::uint32_t>(v[o + 2]) << 16);
}

std::uint32_t le32(const std::vector<unsigned char>& v, std::size_t o) {
    return le16(v, o) | (le16(v, o + 2) << 16);
}

// Canvas size read straight out of the RIFF chunks, so the CLI contract is
// checked without libwebp headers of its own.
bool webp_size(const std::vector<unsigned char>& bytes, int& w, int& h) {
    if (bytes.size() < 16 || !has_tag(bytes, 0, "RIFF") || !has_tag(bytes, 8, "WEBP")) return false;
    unsigned canvas_w = 0, canvas_h = 0, frame_w = 0, frame_h = 0;
    std::size_t pos = 12;
    while (pos + 8 <= bytes.size()) {
        const std::size_t size = le32(bytes, pos + 4);
        const std::size_t start = pos + 8;
        if (start > bytes.size() || size > bytes.size() - start) return false;
        if (has_tag(bytes, pos, "VP8X") && size >= 10) {
            canvas_w = 1 + le24(bytes, start + 4);
            canvas_h = 1 + le24(bytes, start + 7);
        } else if (has_tag(bytes, pos, "VP8 ") && size >= 10) {
            if (bytes[start + 3] != 0x9d || bytes[start + 4] != 0x01 || bytes[start + 5] != 0x2a)
                return false;
            frame_w = le16(bytes, start + 6) & 0x3fffu;
            frame_h = le16(bytes, start + 8) & 0x3fffu;
        } else if (has_tag(bytes, pos, "VP8L") && size >= 5) {
            if (bytes[start] != 0x2f) return false;
            const std::uint32_t bits = le32(bytes, start + 1);
            frame_w = 1 + (bits & 0x3fffu);
            frame_h = 1 + ((bits >> 14) & 0x3fffu);
        }
        pos = start + size + (size & 1u);
    }
    w = static_cast<int>(canvas_w ? canvas_w : frame_w);
    h = static_cast<int>(canvas_h ? canvas_h : frame_h);
    return w > 0 && h > 0;
}

void check_webp_size(const std::vector<unsigned char>& bytes, int want_w, int want_h) {
    CHECK(bytes.size() > 12);
    CHECK(bytes[0] == 'R' && bytes[1] == 'I' && bytes[2] == 'F' && bytes[3] == 'F');
    CHECK(bytes[8] == 'W' && bytes[9] == 'E' && bytes[10] == 'B' && bytes[11] == 'P');
    int w = 0, h = 0;
    CHECK(webp_size(bytes, w, h));
    CHECK(w == want_w && h == want_h);
}

void check_parser() {
    sbl::WebpCli cli;

    // The documented forms: default edge, and an explicit one.
    CHECK(sbl::parse_webp_cli({L"--webp", L"a.png", L"b.webp"}, cli));
    CHECK(cli.input == std::filesystem::path(L"a.png"));
    CHECK(cli.output == std::filesystem::path(L"b.webp"));
    CHECK(cli.max_edge == 1280);

    CHECK(sbl::parse_webp_cli({L"--webp", L"In Ünïcode 测试.png", L"Out Ünïcode 测试.webp", L"1536"},
                              cli));
    CHECK(cli.max_edge == 1536);
    CHECK(cli.input.filename().wstring() == L"In Ünïcode 测试.png");
    CHECK(sbl::parse_webp_cli({L"--webp", L"a.png", L"b.webp", L"1"}, cli));
    CHECK(cli.max_edge == 1);
    CHECK(sbl::parse_webp_cli({L"--webp", L"a.png", L"b.webp", L"0128"}, cli));
    CHECK(cli.max_edge == 128);

    // Everything malformed is refused, and a refusal leaves the caller's value
    // alone because nothing is assigned before it is proven valid.
    cli.max_edge = 77;
    const std::vector<std::wstring> bad_lines[] = {
        {},
        {L"--webp"},
        {L"--webp", L"a.png"},
        {L"--webp", L"a.png", L"b.webp", L"0"},
        {L"--webp", L"a.png", L"b.webp", L"1537"},
        {L"--webp", L"a.png", L"b.webp", L"9999"},
        {L"--webp", L"a.png", L"b.webp", L"12345"},
        {L"--webp", L"a.png", L"b.webp", L""},
        {L"--webp", L"a.png", L"b.webp", L"-5"},
        {L"--webp", L"a.png", L"b.webp", L"+5"},
        {L"--webp", L"a.png", L"b.webp", L" 5"},
        {L"--webp", L"a.png", L"b.webp", L"12x"},
        {L"--webp", L"a.png", L"b.webp", L"12.5"},
        {L"--webp", L"a.png", L"b.webp", L"\u0661\u0662"},
        {L"--webp", L"a.png", L"b.webp", L"640", L"extra"},
        {L"--canvas", L"a.png", L"b.webp"},
        {L"webp", L"a.png", L"b.webp"},
        {L"--webp", L"", L"b.webp"},
        {L"--webp", L"a.png", L""},
    };
    int rejected = 0;
    for (const std::vector<std::wstring>& bad : bad_lines) {
        CHECK(!sbl::parse_webp_cli(bad, cli));
        CHECK(cli.max_edge == 77);
        ++rejected;
    }
    CHECK(rejected == 19);
    CHECK(rejected == static_cast<int>(std::size(bad_lines)));

    // webp_cli is the parser plus the export: a bad line never touches a file.
    CHECK(!sbl::webp_cli({L"--webp", L"a.png"}));
    CHECK(!sbl::webp_cli({L"--webp", L"a.png", L"b.webp", L"0"}));
    std::printf("cli: default 1280, digits 1..1536 only, %d malformed lines refused\n", rejected);
}

void check_print_math() {
    using namespace sbl;

    // 900 px wide, as tall as the printable area's aspect (rounded).
    CHECK(print_page_height(print_logical_width, 2550, 3300) == 1165);  // letter @300dpi
    CHECK(print_page_height(print_logical_width, 2400, 3300) == 1238);  // A4 @300dpi
    CHECK(print_page_height(print_logical_width, 2400, 3000) == 1125);  // aspect, not pixels
    CHECK(print_page_height(print_logical_width, 1200, 1200) == 900);   // square page
    // The raster stays bounded in both directions.
    CHECK(print_page_height(print_logical_width, 2400, 100000) == print_max_height);
    CHECK(print_page_height(print_logical_width, 2400, 10) == print_min_height);
    CHECK(print_page_height(print_logical_width, 100000, 100) == print_min_height);
    // Unusable areas.
    CHECK(print_page_height(0, 2550, 3300) == 0);
    CHECK(print_page_height(-900, 2550, 3300) == 0);
    CHECK(print_page_height(print_logical_width, 0, 3300) == 0);
    CHECK(print_page_height(print_logical_width, -1, 3300) == 0);
    CHECK(print_page_height(print_logical_width, 2550, 0) == 0);
    CHECK(print_page_height(print_logical_width, 2550, -1) == 0);

    // Pagination: whole pages, one extra for a remainder, nothing for an empty doc.
    CHECK(paginate_pages(0, 1165).pages == 0);
    CHECK(paginate_pages(-10, 1165).pages == 0);
    CHECK(paginate_pages(5000, 0).pages == 0);
    CHECK(paginate_pages(5000, -1).pages == 0);
    CHECK(paginate_pages(1, 1165).pages == 1);
    CHECK(paginate_pages(1165, 1165).pages == 1);
    CHECK(!paginate_pages(1165, 1165).truncated);
    CHECK(paginate_pages(1166, 1165).pages == 2);
    CHECK(paginate_pages(2330, 1165).pages == 2);
    CHECK(paginate_pages(2331, 1165).pages == 3);
    const PrintPagination exact = paginate_pages(print_max_pages * 1165, 1165);
    CHECK(exact.pages == print_max_pages);
    CHECK(!exact.truncated);
    const PrintPagination over = paginate_pages(print_max_pages * 1165 + 1, 1165);
    CHECK(over.pages == print_max_pages);
    CHECK(over.truncated);
    std::printf("print: 900px page, letter 1165px tall, A4 1238px, capped at %d pages\n",
                print_max_pages);
}

void check_print_pixels() {
    using namespace sbl;
    constexpr int w = 900, h = 600;
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
    void* bits{};
    HBITMAP target = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    CHECK(dc && target && bits);
    auto old = SelectObject(dc, target);
    PageData data;
    Reader reader;
    reader.resize(w, h);
    const std::string first = "<body style='margin:0'><div style='height:70px;background:red'></div>";
    CHECK(reader.load_page(first, data, 16));
    CHECK(reader.height() == 70);
    PatBlt(dc, 0, 0, w, h, BLACKNESS);
    CHECK(reader.print_sheet(dc, 0, w, h));
    CHECK(GetPixel(dc, 50, 0) == RGB(255, 0, 0) && GetPixel(dc, 50, 69) == RGB(255, 0, 0));
    CHECK(GetPixel(dc, 50, 70) == 0);
    CHECK(reader.load_page(first + "<div style='height:530px;background:blue'></div>"
                                   "<div style='height:40px;background:lime'></div>", data, 16));
    CHECK(reader.height() == 640);
    CHECK(reader.print_sheet(dc, 0, w, h));
    CHECK(GetPixel(dc, 0, 69) == RGB(255, 0, 0));
    for (int row = 70; row < h; ++row) CHECK(GetPixel(dc, w-1, row) == RGB(0, 0, 255));
    PatBlt(dc, 0, 0, w, h, BLACKNESS);
    CHECK(reader.print_sheet(dc, h, w/2, h/2));
    CHECK(GetPixel(dc, 0, 0) == RGB(0, 255, 0) && GetPixel(dc, w/2-1, 19) == RGB(0, 255, 0));
    CHECK(GetPixel(dc, 0, 20) == 0 && GetPixel(dc, w/2, 0) == 0);
    CHECK(!reader.print_sheet(dc, 640, w, h));
    CHECK(reader.peak_pixels_bytes() <= 1048576);
    SelectObject(dc, old);
    DeleteObject(target);
    DeleteDC(dc);
}

void check_webp_cli(const std::filesystem::path& dir, const std::vector<unsigned char>& png) {
    const std::filesystem::path input = dir / L"Quelle – Ünïcode 测试.png";
    const std::filesystem::path output = dir / L"Ergebnis – Ünïcode 测试.webp";
    const std::filesystem::path reduced = dir / L"Verworfen – Ünïcode 测试.webp";
    const std::filesystem::path missing = dir / L"Fehlt – Ünïcode 测试.png";

    CHECK(write_file(input, png));

    // Default edge: the 2000 px source is capped to 1280 with the aspect kept.
    CHECK(sbl::webp_cli({L"--webp", input.wstring(), output.wstring()}));
    std::vector<unsigned char> produced;
    CHECK(read_file(output, produced));
    check_webp_size(produced, 1280, expected_height(1280));

    // An occupied destination is refused and left byte-identical.
    CHECK(!sbl::webp_cli({L"--webp", input.wstring(), output.wstring(), L"512"}));
    std::vector<unsigned char> kept;
    CHECK(read_file(output, kept));
    CHECK(kept == produced);

    // An explicit edge reaches export_webp.
    CHECK(sbl::webp_cli({L"--webp", input.wstring(), reduced.wstring(), L"64"}));
    std::vector<unsigned char> reduced_bytes;
    CHECK(read_file(reduced, reduced_bytes));
    check_webp_size(reduced_bytes, 64, expected_height(64));

    // Refusals never create the destination.
    const std::filesystem::path untouched = dir / L"Nie – Ünïcode 测试.webp";
    CHECK(!sbl::webp_cli({L"--webp", input.wstring(), untouched.wstring(), L"1537"}));
    CHECK(!sbl::webp_cli({L"--webp", input.wstring(), untouched.wstring(), L"0"}));
    CHECK(!sbl::webp_cli({L"--webp", missing.wstring(), untouched.wstring()}));
    CHECK(!sbl::webp_cli({L"--webp", input.wstring(), untouched.wstring(), L"64x"}));
    CHECK(!sbl::webp_cli({L"--webp", input.wstring()}));
    CHECK(!file_exists(untouched));

    // The source is only ever read.
    std::vector<unsigned char> after;
    CHECK(read_file(input, after));
    CHECK(after == png);

    std::printf("webp cli: 2000x800 -> 1280x%d default, 64x%d explicit, refusals wrote nothing\n",
                expected_height(1280), expected_height(64));

    std::error_code ec;
    for (const auto& path : {input, output, reduced, untouched}) std::filesystem::remove(path, ec);
    std::filesystem::remove(dir, ec);
}

}  // namespace

int main() {
    CHECK(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)));
    {
        ComPtr<IWICImagingFactory> factory;
        CHECK(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                         IID_PPV_ARGS(&factory))));

        check_parser();
        check_print_math();
        check_print_pixels();

        const auto png = make_png(factory.Get(), kPngW, kPngH);
        CHECK(png.size() > 128);
        CHECK(png[0] == 0x89 && png[1] == 'P' && png[2] == 'N' && png[3] == 'G');
        check_webp_cli(make_scratch_dir(), png);
    }
    CoUninitialize();
    std::printf("file_actions: ok\n");
}
