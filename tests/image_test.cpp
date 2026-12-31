// Deterministic in-memory fixtures for sbl::image.
//
// shrink_png: WIC-generated PNG -> WebP, alpha carried through, capped edge.
// decode_image: PNG, WebP, BMP and two-frame GIF sources, premultiplied output,
// no upscale, aspect inside the cap, max_bytes as a hard bound, and every
// truncation and malformed header refused. export_webp: CREATE_NEW publication
// in a scratch directory, existing destinations and truncated inputs refused,
// input kept byte-identical. No files, no network beyond that scratch directory.
#include "image.h"
#include "check.h"

#include <windows.h>
#include <objbase.h>
#include <objidl.h>
#include <ocidl.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <webp/decode.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <span>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

constexpr unsigned kBigW = 2400, kBigH = 1600, kSmallW = 80, kSmallH = 48;
constexpr unsigned kMaxEdge = 900, kBigOutW = 900, kBigOutH = 600;

// Fully transparent cut-out. Placed well away from the borders so resampling
// cannot reach its middle.
struct Box { unsigned x, y, w, h; };
constexpr Box kBigHole{1680, 160, 480, 480};
constexpr Box kSmallHole{48, 12, 24, 24};

bool inside(Box b, unsigned x, unsigned y) {
    return x >= b.x && x - b.x < b.w && y >= b.y && y - b.y < b.h;
}

bool has_tag(const std::vector<unsigned char>& v, std::size_t offset, const char* tag) {
    for (std::size_t i = 0; tag[i]; ++i)
        if (offset + i >= v.size() || v[offset + i] != static_cast<unsigned char>(tag[i])) return false;
    return true;
}

unsigned char alpha_at(const std::vector<unsigned char>& bgra, unsigned width, unsigned x, unsigned y) {
    return bgra[(static_cast<std::size_t>(y) * width + x) * 4 + 3];
}

const unsigned char* pixel_at(const sbl::Raster& raster, unsigned x, unsigned y) {
    return raster.pixels.data() + (static_cast<std::size_t>(y) * raster.width + x) * 4;
}

void fill_deterministic(Box hole, unsigned w, unsigned h, unsigned char* dst, unsigned stride) {
    for (unsigned y = 0; y < h; ++y) {
        unsigned char* row = dst + static_cast<std::size_t>(y) * stride;
        for (unsigned x = 0; x < w; ++x) {
            unsigned char* p = row + static_cast<std::size_t>(x) * 4;
            if (inside(hole, x, y)) {
                p[0] = 0xd0; p[1] = 0x60; p[2] = 0x20; p[3] = 0x00;
            } else {
                p[0] = static_cast<unsigned char>((x * 3 + y * 5) & 0xff);
                p[1] = static_cast<unsigned char>(((x / 2) ^ (y / 3)) & 0xff);
                p[2] = static_cast<unsigned char>(((y * 13 + x * 7) >> 3) & 0xff);
                p[3] = 0xff;
            }
        }
    }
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

// Straight-alpha 32bpp source -> any WIC container, honouring the format the
// encoder asks for when it cannot take BGRA (JPEG, GIF, ...).
std::vector<unsigned char> encode_wic(IWICImagingFactory* factory, const GUID& container,
                                      IWICBitmap* bitmap, unsigned w, unsigned h) {
    ComPtr<IStream> mem;
    CHECK(SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &mem)));
    ComPtr<IWICStream> wic;
    CHECK(SUCCEEDED(factory->CreateStream(&wic)));
    CHECK(SUCCEEDED(wic->InitializeFromIStream(mem.Get())));

    ComPtr<IWICBitmapEncoder> encoder;
    CHECK(SUCCEEDED(factory->CreateEncoder(container, nullptr, &encoder)));
    CHECK(SUCCEEDED(encoder->Initialize(wic.Get(), WICBitmapEncoderNoCache)));
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> props;
    CHECK(SUCCEEDED(encoder->CreateNewFrame(&frame, &props)));
    CHECK(SUCCEEDED(frame->Initialize(props.Get())));
    CHECK(SUCCEEDED(frame->SetSize(w, h)));
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    CHECK(SUCCEEDED(frame->SetPixelFormat(&format)));

    IWICBitmapSource* source = bitmap;
    ComPtr<IWICFormatConverter> converter;
    if (!IsEqualGUID(format, GUID_WICPixelFormat32bppBGRA)) {
        CHECK(SUCCEEDED(factory->CreateFormatConverter(&converter)));
        CHECK(SUCCEEDED(converter->Initialize(bitmap, format, WICBitmapDitherTypeNone, nullptr, 0.0,
                                              WICBitmapPaletteTypeCustom)));
        source = converter.Get();
    }
    CHECK(SUCCEEDED(frame->WriteSource(source, nullptr)));
    CHECK(SUCCEEDED(frame->Commit()));
    CHECK(SUCCEEDED(encoder->Commit()));
    CHECK(SUCCEEDED(wic->Commit(STGC_DEFAULT)));
    return read_stream(mem.Get());
}

std::vector<unsigned char> make_png(IWICImagingFactory* factory, unsigned w, unsigned h, Box hole) {
    ComPtr<IWICBitmap> bitmap;
    CHECK(SUCCEEDED(factory->CreateBitmap(w, h, GUID_WICPixelFormat32bppBGRA, WICBitmapCacheOnLoad, &bitmap)));
    {
        WICRect rc{0, 0, static_cast<INT>(w), static_cast<INT>(h)};
        ComPtr<IWICBitmapLock> lock;
        CHECK(SUCCEEDED(bitmap->Lock(&rc, WICBitmapLockWrite, &lock)));
        UINT stride = 0, size = 0;
        BYTE* data = nullptr;
        CHECK(SUCCEEDED(lock->GetStride(&stride)));
        CHECK(SUCCEEDED(lock->GetDataPointer(&size, &data)));
        CHECK(data && stride >= w * 4 && size >= static_cast<std::size_t>(stride) * h);
        fill_deterministic(hole, w, h, data, stride);
    }
    return encode_wic(factory, GUID_ContainerFormatPng, bitmap.Get(), w, h);
}

// Straight-alpha quadrants so the decoder's premultiplication is checkable to
// the byte: opaque, fully transparent, half transparent and transparent black.
constexpr unsigned kPmW = 64, kPmH = 64;

std::vector<unsigned char> make_alpha_png(IWICImagingFactory* factory) {
    ComPtr<IWICBitmap> bitmap;
    CHECK(SUCCEEDED(factory->CreateBitmap(kPmW, kPmH, GUID_WICPixelFormat32bppBGRA, WICBitmapCacheOnLoad,
                                          &bitmap)));
    {
        WICRect rc{0, 0, static_cast<INT>(kPmW), static_cast<INT>(kPmH)};
        ComPtr<IWICBitmapLock> lock;
        CHECK(SUCCEEDED(bitmap->Lock(&rc, WICBitmapLockWrite, &lock)));
        UINT stride = 0, size = 0;
        BYTE* data = nullptr;
        CHECK(SUCCEEDED(lock->GetStride(&stride)));
        CHECK(SUCCEEDED(lock->GetDataPointer(&size, &data)));
        CHECK(data && size >= static_cast<std::size_t>(stride) * kPmH);
        for (unsigned y = 0; y < kPmH; ++y) {
            unsigned char* row = data + static_cast<std::size_t>(y) * stride;
            for (unsigned x = 0; x < kPmW; ++x) {
                unsigned char* p = row + static_cast<std::size_t>(x) * 4;
                const bool right = x >= kPmW / 2, bottom = y >= kPmH / 2;
                if (!right && !bottom) {
                    p[0] = 10; p[1] = 20; p[2] = 200; p[3] = 255;
                } else if (right && !bottom) {
                    p[0] = 200; p[1] = 100; p[2] = 50; p[3] = 0;
                } else if (!right && bottom) {
                    p[0] = 200; p[1] = 100; p[2] = 50; p[3] = 128;
                } else {
                    p[0] = 0; p[1] = 0; p[2] = 0; p[3] = 0;
                }
            }
        }
    }
    return encode_wic(factory, GUID_ContainerFormatPng, bitmap.Get(), kPmW, kPmH);
}

void put16(std::vector<unsigned char>& v, std::size_t offset, unsigned value) {
    v[offset] = static_cast<unsigned char>(value & 0xff);
    v[offset + 1] = static_cast<unsigned char>((value >> 8) & 0xff);
}

void put32(std::vector<unsigned char>& v, std::size_t offset, std::uint32_t value) {
    for (int i = 0; i < 4; ++i) v[offset + i] = static_cast<unsigned char>((value >> (8 * i)) & 0xff);
}

// The bytes a 24bpp bottom-up BI_RGB BMP has to carry for (x, y), BGR order.
void bmp_colors(unsigned x, unsigned y, unsigned char* bgr) {
    bgr[0] = static_cast<unsigned char>((x * 40 + 7) & 0xff);
    bgr[1] = static_cast<unsigned char>((y * 60 + 3) & 0xff);
    bgr[2] = static_cast<unsigned char>((x * 11 + y * 5) & 0xff);
}

std::vector<unsigned char> make_bmp(unsigned w, unsigned h) {
    const std::size_t row = ((static_cast<std::size_t>(w) * 3 + 3) / 4) * 4;
    const std::size_t pixel_bytes = row * h;
    std::vector<unsigned char> bmp(54 + pixel_bytes, 0);
    bmp[0] = static_cast<unsigned char>('B');
    bmp[1] = static_cast<unsigned char>('M');
    put32(bmp, 2, static_cast<std::uint32_t>(bmp.size()));
    put32(bmp, 10, 54);
    put32(bmp, 14, 40);
    put32(bmp, 18, w);
    put32(bmp, 22, h);
    put16(bmp, 26, 1);
    put16(bmp, 28, 24);
    put32(bmp, 34, static_cast<std::uint32_t>(pixel_bytes));
    for (unsigned y = 0; y < h; ++y) {
        unsigned char* dst = bmp.data() + 54 + static_cast<std::size_t>(h - 1 - y) * row;
        for (unsigned x = 0; x < w; ++x) bmp_colors(x, y, dst + static_cast<std::size_t>(x) * 3);
    }
    return bmp;
}

// A two-frame 2x2 GIF89a. Frame 1 paints palette[0] = RGB(200,50,10), frame 2
// paints palette[1] = black, so a decoder that keeps only the first frame comes
// back orange. Both frames are 4 literal palette indices in 3-bit LZW codes.
std::vector<unsigned char> make_two_frame_gif() {
    const std::vector<unsigned char> frame1{0x2C, 0, 0, 0, 0, 2, 0, 2, 0,
                                            0x00, 0x02, 0x03, 0x04, 0x80, 0x02, 0x00};
    const std::vector<unsigned char> frame2{0x2C, 0, 0, 0, 0, 2, 0, 2, 0,
                                            0x00, 0x02, 0x03, 0x4C, 0x92, 0x02, 0x00};
    std::vector<unsigned char> gif{'G', 'I', 'F', '8', '9', 'a', 2, 0, 2, 0, 0xF0, 0, 0,
                                   200, 50, 10, 0, 0, 0};
    gif.insert(gif.end(), frame1.begin(), frame1.end());
    gif.insert(gif.end(), frame2.begin(), frame2.end());
    gif.push_back(0x3B);
    return gif;
}

// A PNG signature plus one IHDR carrying w x h, and nothing else.
std::vector<unsigned char> png_ihdr(unsigned w, unsigned h) {
    std::vector<unsigned char> v{0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    const std::vector<unsigned char> ihdr{0, 0, 0, 13, 'I', 'H', 'D', 'R'};
    v.insert(v.end(), ihdr.begin(), ihdr.end());
    for (int i = 0; i < 4; ++i) v.push_back(0);
    put32(v, 16, w);
    put32(v, 20, h);
    v.push_back(8);  // bit depth
    v.push_back(6);  // RGBA
    v.push_back(0);  // deflate
    v.push_back(0);  // adaptive filtering
    v.push_back(0);  // no interlace
    for (int i = 0; i < 4; ++i) v.push_back(0);  // CRC left zero: never reached
    return v;
}

void decode_png(IWICImagingFactory* factory, const std::vector<unsigned char>& png,
                unsigned& w, unsigned& h, std::vector<unsigned char>& bgra) {
    ComPtr<IStream> mem;
    CHECK(SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &mem)));
    CHECK(png.size() <= 0xffffffffu);
    ULONG written = 0;
    CHECK(SUCCEEDED(mem->Write(png.data(), static_cast<ULONG>(png.size()), &written)));
    CHECK(written == static_cast<ULONG>(png.size()));
    LARGE_INTEGER zero{};
    ULARGE_INTEGER pos{};
    CHECK(SUCCEEDED(mem->Seek(zero, STREAM_SEEK_SET, &pos)));

    ComPtr<IWICBitmapDecoder> decoder;
    CHECK(SUCCEEDED(factory->CreateDecoderFromStream(mem.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)));
    ComPtr<IWICBitmapFrameDecode> frame;
    CHECK(SUCCEEDED(decoder->GetFrame(0, &frame)));
    UINT fw = 0, fh = 0;
    CHECK(SUCCEEDED(frame->GetSize(&fw, &fh)));
    ComPtr<IWICFormatConverter> converter;
    CHECK(SUCCEEDED(factory->CreateFormatConverter(&converter)));
    CHECK(SUCCEEDED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone,
                                          nullptr, 0.0, WICBitmapPaletteTypeCustom)));
    w = fw;
    h = fh;
    bgra.assign(static_cast<std::size_t>(w) * h * 4, 0);
    CHECK(bgra.size() <= 0xffffffffu);
    CHECK(SUCCEEDED(converter->CopyPixels(nullptr, w * 4, static_cast<UINT>(bgra.size()), bgra.data())));
}

struct WebpPixels {
    unsigned width = 0, height = 0;
    std::vector<unsigned char> bgra;
};

bool decode_webp(const std::vector<unsigned char>& data, WebpPixels& out) {
    if (data.empty() || data.size() > 0x7fffffffu) return false;
    int w = 0, h = 0;
    if (!WebPGetInfo(data.data(), data.size(), &w, &h) || w <= 0 || h <= 0) return false;
    uint8_t* pixels = WebPDecodeBGRA(data.data(), data.size(), &w, &h);
    if (!pixels || w <= 0 || h <= 0) {
        if (pixels) WebPFree(pixels);
        return false;
    }
    out.width = static_cast<unsigned>(w);
    out.height = static_cast<unsigned>(h);
    out.bgra.assign(pixels, pixels + static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
    WebPFree(pixels);
    return true;
}

std::uint32_t u16(const std::vector<unsigned char>& v, std::size_t offset) {
    return static_cast<std::uint32_t>(v[offset]) | (static_cast<std::uint32_t>(v[offset + 1]) << 8);
}

std::uint32_t u32(const std::vector<unsigned char>& v, std::size_t offset) {
    return static_cast<std::uint32_t>(v[offset]) | (static_cast<std::uint32_t>(v[offset + 1]) << 8) |
           (static_cast<std::uint32_t>(v[offset + 2]) << 16) |
           (static_cast<std::uint32_t>(v[offset + 3]) << 24);
}

std::uint32_t u24(const std::vector<unsigned char>& v, std::size_t offset) {
    return static_cast<std::uint32_t>(v[offset]) | (static_cast<std::uint32_t>(v[offset + 1]) << 8) |
           (static_cast<std::uint32_t>(v[offset + 2]) << 16);
}

// Canvas size straight out of the RIFF chunks, independent of the encoder.
bool webp_dimensions(const std::vector<unsigned char>& bytes, unsigned& w, unsigned& h) {
    if (bytes.size() < 12 || !has_tag(bytes, 0, "RIFF") || !has_tag(bytes, 8, "WEBP")) return false;
    unsigned canvas_w = 0, canvas_h = 0, frame_w = 0, frame_h = 0;
    std::size_t pos = 12;
    while (pos + 8 <= bytes.size()) {
        const std::size_t size = u32(bytes, pos + 4);
        const std::size_t start = pos + 8;
        if (start + size > bytes.size()) return false;
        if (has_tag(bytes, pos, "VP8X") && size >= 10) {
            canvas_w = 1 + u24(bytes, start + 4);
            canvas_h = 1 + u24(bytes, start + 7);
        } else if (has_tag(bytes, pos, "VP8 ") && size >= 10) {
            if (bytes[start + 3] != 0x9d || bytes[start + 4] != 0x01 || bytes[start + 5] != 0x2a)
                return false;
            frame_w = u16(bytes, start + 6) & 0x3fff;
            frame_h = u16(bytes, start + 8) & 0x3fff;
        } else if (has_tag(bytes, pos, "VP8L") && size >= 5) {
            if (bytes[start] != 0x2f) return false;
            const std::uint32_t bits = u32(bytes, start + 1);
            frame_w = 1 + (bits & 0x3fff);
            frame_h = 1 + ((bits >> 14) & 0x3fff);
        }
        pos = start + size + (size & 1u);
    }
    if (canvas_w && canvas_h && frame_w && (frame_w != canvas_w || frame_h != canvas_h)) return false;
    w = canvas_w ? canvas_w : frame_w;
    h = canvas_h ? canvas_h : frame_h;
    return w > 0 && h > 0;
}

void check_rejected(const sbl::WebpImage& result, const char* what) {
    if (!result.bytes.empty() || result.width != 0 || result.height != 0) {
        std::fprintf(stderr, "not rejected: %s (%zu bytes, %ux%u)\n",
                     what, result.bytes.size(), result.width, result.height);
        std::exit(1);
    }
}

void check_raster_rejected(const sbl::Raster& raster, const char* what) {
    if (!raster.pixels.empty() || raster.width != 0 || raster.height != 0 ||
        raster.original_width != 0 || raster.original_height != 0) {
        std::fprintf(stderr, "not rejected: %s (%zu bytes, %ux%u)\n",
                     what, raster.pixels.size(), raster.width, raster.height);
        std::exit(1);
    }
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
    bool ok = GetFileSizeEx(handle, &size) != 0 && size.QuadPart > 0 &&
              size.QuadPart <= (64ll << 20);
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

std::filesystem::path make_scratch_dir() {
    wchar_t base[MAX_PATH];
    const DWORD length = GetTempPathW(MAX_PATH, base);
    CHECK(length > 0 && length < MAX_PATH);
    std::filesystem::path dir(base);
    dir /= L"Sbl-Bild-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
           std::to_wstring(GetTickCount64());
    CHECK(CreateDirectoryW(dir.c_str(), nullptr) != 0);
    return dir;
}

// The whole CLI contract that lives in this translation unit: a new file with the
// capped size, no overwrite, no partial file on failure, input byte-identical.
void check_export_webp(const std::vector<unsigned char>& big) {
    const std::filesystem::path dir = make_scratch_dir();
    const std::filesystem::path input = dir / L"Quell Bild – Ünïcode 测试.png";
    const std::filesystem::path output = dir / L"Ergebnis – Ünïcode 测试.webp";
    const std::filesystem::path refused = dir / L"Verworfen – Ünïcode 测试.webp";
    const std::filesystem::path cut = dir / L"Abgeschnitten – Ünïcode 测试.png";
    const std::filesystem::path junk = dir / L"Kein PNG – Ünïcode 测试.png";
    const std::filesystem::path missing = dir / L"Fehlt – Ünïcode 测试.png";

    CHECK(write_file(input, big));
    std::vector<unsigned char> before;
    CHECK(read_file(input, before));
    CHECK(before == big);

    CHECK(sbl::export_webp(input, output, 600));
    std::vector<unsigned char> produced;
    CHECK(read_file(output, produced));
    unsigned out_w = 0, out_h = 0;
    CHECK(webp_dimensions(produced, out_w, out_h));
    CHECK(out_w == 600 && out_h == 400);
    CHECK(produced.size() > 32);

    // An existing destination is never replaced, even for a valid export.
    CHECK(!sbl::export_webp(input, output, 640));
    std::vector<unsigned char> kept;
    CHECK(read_file(output, kept));
    CHECK(kept == produced);

    // max_edge is bounded to 1..1536 and nothing is created for a refusal.
    CHECK(!sbl::export_webp(input, refused, 0));
    CHECK(!sbl::export_webp(input, refused, 1537));
    CHECK(!sbl::export_webp(input, refused, 8192));
    CHECK(!file_exists(refused));

    // A PNG whose IEND chunk is gone is truncated, not exportable.
    CHECK(big.size() > 12);
    CHECK(write_file(cut, std::vector<unsigned char>(big.begin(), big.end() - 12)));
    CHECK(!sbl::export_webp(cut, refused, 640));
    CHECK(!file_exists(refused));

    CHECK(write_file(junk, std::vector<unsigned char>{'n', 'o', 't', ' ', 'a', ' ', 'p', 'n', 'g', '\n'}));
    CHECK(!sbl::export_webp(junk, refused, 640));
    CHECK(!sbl::export_webp(missing, refused, 640));
    CHECK(!file_exists(refused));

    std::vector<unsigned char> after;
    CHECK(read_file(input, after));
    CHECK(after == before);

    std::printf("export: 2400x1600 -> %ux%u webp %zu B, refusals left no file\n",
                out_w, out_h, produced.size());

    std::error_code ec;
    for (const auto& path : {input, output, cut, junk}) std::filesystem::remove(path, ec);
    std::filesystem::remove(dir, ec);
}

}  // namespace

int main() {
    CHECK(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)));
    {
        auto svg = [](std::string_view xml, unsigned edge = 100, size_t budget = 40000) {
            return sbl::decode_image({reinterpret_cast<const unsigned char*>(xml.data()), xml.size()}, edge, budget);
        };
        const auto icon = "<?xml version='1.0'?><svg xmlns='http://www.w3.org/2000/svg' width='80' height='40' viewBox='0 0 20 10'>"
                          "<path d='M2 2H18V8H2Z' fill='#ff0000' fill-opacity='.5' stroke='blue' stroke-width='1'/></svg>";
        auto r = svg(icon, 40, 3200);
        CHECK(r.original_width == 80 && r.original_height == 40 && r.width == 40 && r.height == 20);
        CHECK(r.pixels.size() == 3200 && r.pixels[3] == 0);
        const auto center = (10 * 40 + 20) * 4;
        CHECK(r.pixels[center+2] >= 126 && r.pixels[center+2] <= 129 && r.pixels[center+2] == r.pixels[center+3]);
        CHECK(r.pixels[(10 * 40 + 4) * 4] > 240);
        CHECK(svg(icon, 40, 3199).pixels.empty());
        CHECK(svg("<svg width='9000' height='30'/>").pixels.empty());
        auto fluid = svg("<svg width='auto' height='50%' viewBox='0 0 80 40'><rect width='80' height='40'/></svg>");
        CHECK(fluid.width==80 && fluid.height==40);
        auto overrideSize = svg("<svg width='60' height='80' style='width:100%;height:auto' viewBox='0 0 40 20'/>");
        CHECK(overrideSize.width==40 && overrideSize.height==20);
        CHECK(svg("<svg style='width:auto;height:100%' viewBox='0 0 9000 30'/>").pixels.empty());
        CHECK(svg("<svg style='width:9000px;height:auto' viewBox='0 0 80 40'/>").pixels.empty());
        CHECK(svg("<svg width='100%' height='auto' viewBox='0 0 80 40'/>",40,3199).pixels.empty());
        CHECK(svg("<svg><path></svg>").pixels.empty());
        CHECK(svg("<!DOCTYPE svg [<!ENTITY test 'x'>]><svg>&test;</svg>").pixels.empty());
        CHECK(svg("<svg><use href='#loop' id='loop'/></svg>").pixels.empty());
        CHECK(svg("<svg><g id='a'><use href='#b'/></g><g id='b'><use href='#a'/></g></svg>").pixels.empty());
        CHECK(svg("<svg><use href='https://example.com/art.svg#shape'/></svg>").pixels.empty());
        CHECK(svg("<svg xmlns:xlink='http://www.w3.org/1999/xlink'><use xlink:href='file:///bad'/></svg>").pixels.empty());
        CHECK(svg("<svg><use href='#absent'/></svg>").pixels.empty());
        CHECK(svg("<svg><style>@import 'bad.css';</style><rect/></svg>").pixels.empty());
        CHECK(svg("<svg><style>.bad{fill:url(other.svg#x)}</style></svg>").pixels.empty());
        CHECK(svg("<svg><path filter='url(other.svg#fx)'/></svg>").pixels.empty());
        CHECK(svg("<?xml-stylesheet href='external.css'?><svg/>").pixels.empty());
        CHECK(svg("<svg onload='throw 1'><rect/></svg>").pixels.empty());
        std::string expansion = "<svg><defs><rect id='s0' width='2' height='2'/>";
        for (int i=1; i<=13; ++i) {
            const auto use = "<use href='#s" + std::to_string(i-1) + "'/>";
            expansion += "<g id='s" + std::to_string(i) + "'>" + use + use + "</g>";
        }
        CHECK(svg(expansion + "</defs><use href='#s13'/></svg>").pixels.empty());
        CHECK(svg("<svg><image href='file:///C:/ignored'/></svg>").pixels.empty());
        CHECK(svg("<svg><script>throw 1</script></svg>").pixels.empty());
        auto uses = svg("<svg viewBox='0 0 40 20' xmlns:xlink='http://www.w3.org/1999/xlink'>"
            "<use href='#dot' x='5' fill='lime'/><use xlink:href='#pair' x='21' y='4' fill='red'/>"
            "<defs><g id='pair'><use href='#dot'/><use href='#dot' x='10'/></g>"
            "<circle id='dot' cx='4' cy='5' r='3'/></defs></svg>");
        CHECK(uses.width==40 && pixel_at(uses,9,5)[1]==255 && !pixel_at(uses,4,5)[3]);
        CHECK(pixel_at(uses,25,9)[2]==255 && pixel_at(uses,35,9)[2]==255 && !pixel_at(uses,30,9)[3]);
        auto sheet = svg("<svg viewBox='0 0 40 10'><rect class='tile a' fill='blue' width='10' height='10'/>"
            "<rect class='tile' id='b' x='10' width='10' height='10' style='fill:red'/>"
            "<rect class='tile' id='c' x='20' width='10' height='10' style='fill:red'/>"
            "<style><![CDATA[/* precedence */ .tile.a, circle{fill:lime} #b, #c{fill:blue}"
            "rect.tile{fill:yellow} #c{fill:blue!important}]]></style></svg>");
        CHECK(sheet.width==40 && pixel_at(sheet,5,5)[1]==255 && pixel_at(sheet,5,5)[2]==0);
        CHECK(pixel_at(sheet,15,5)[2]==255 && pixel_at(sheet,25,5)[0]==255 && !pixel_at(sheet,35,5)[3]);
        auto finished = svg("<svg viewBox='0 0 40 10'><style>.trace{stroke:blue;stroke-width:4px;"
            "stroke-dasharray:40;stroke-dashoffset:40;animation:draw 1s forwards}"
            "@keyframes draw{to{stroke-dashoffset:0}}</style><path class='trace' d='M0 5H40'/></svg>");
        CHECK(finished.width==40 && pixel_at(finished,20,5)[0]==255 && !pixel_at(finished,20,1)[3]);
        auto shadow = svg("<svg viewBox='0 0 60 40'><defs><rect width='14' height='14' x='10' y='16' id='tile'/>"
            "<filter id='shade'><feOffset dx='18' dy='-8' in='SourceAlpha' result='shift'/>"
            "<feGaussianBlur in='shift' stdDeviation='2' result='soft'/>"
            "<feColorMatrix in='soft' values='0 0 0 0 0 0 0 0 0 0 0 0 0 0 1 0 0 0 1 0'/></filter></defs>"
            "<use href='#tile' filter='url(#shade)'/><use href='#tile' fill='red'/></svg>");
        CHECK(shadow.width==60 && pixel_at(shadow,17,22)[2]==255 && pixel_at(shadow,34,15)[0]>=250);
        CHECK(!pixel_at(shadow,34,15)[2] && !pixel_at(shadow,56,15)[3]);
        CHECK(pixel_at(shadow,27,15)[3]>20 && pixel_at(shadow,27,15)[3]<150);
        auto ratio = svg("<svg width='60' viewBox='0 0 40 10'><circle cx='20' cy='5' r='4' fill='lime'/></svg>");
        CHECK(ratio.width == 60 && ratio.height == 15 && ratio.pixels[(7*60+30)*4+1] == 255);
        auto styled = svg("<svg viewBox='0 0 20 10'><g transform='translate(5 0)'><rect width='10' height='10' fill='red' style='fill:lime'/></g></svg>");
        CHECK(styled.width==20 && styled.pixels[3]==0 && styled.pixels[(5*20+10)*4+1]==255);
        auto paints = svg("<svg viewBox='0 0 40 40'><circle cx='2' cy='2' r='1' fill='red' "
            "style='cx:50%;cy:20px;r:25%;r:-4px;FILL-COLOR:lime;fill-opacity:45%;fill-opacity:4em;"
            "stroke-color:blue;stroke-width:4px;stroke-opacity:75%;stroke-miterlimit:2'/></svg>");
        CHECK(paints.width == 40 && paints.height == 40);
        const auto* fill = pixel_at(paints,20,20);
        const auto* stroke = pixel_at(paints,30,20);
        CHECK(fill[0] == 0 && fill[1] >= 113 && fill[1] <= 116 && fill[1] == fill[3] && fill[2] == 0);
        CHECK(stroke[0] >= 189 && stroke[0] <= 193 && stroke[0] == stroke[3] && stroke[2] == 0);
        auto dashes = svg("<svg viewBox='0 0 40 40'><path style=\"d:path('M2 20H38');stroke:blue;"
            "stroke-width:4px;stroke-linecap:butt;stroke-dasharray:8px 4px;stroke-dashoffset:2px\"/></svg>");
        CHECK(dashes.width == 40 && pixel_at(dashes,4,20)[0] == 255 && pixel_at(dashes,9,20)[3] == 0);
        CHECK(svg("<svg><path style='stroke:URL(other.svg)'/></svg>").pixels.empty());
        CHECK(svg("<svg><path style='fill-color:url(#local)'/></svg>").pixels.empty());
        auto grad = svg("<svg viewBox='0 0 100 20'><defs><linearGradient id='g'><stop offset='0' stop-color='red'/>"
            "<stop offset='1' stop-color='blue'/></linearGradient></defs><rect width='100' height='20' fill='url(#g)'/></svg>");
        CHECK(grad.width==100 && grad.pixels[5*4+2]>225 && grad.pixels[95*4]>225);
        std::string deep = "<svg>";
        for(int i=0;i<50;++i) deep+="<g>";
        for(int i=0;i<50;++i) deep+="</g>";
        CHECK(svg(deep+"</svg>").pixels.empty());
    }
    {
        ComPtr<IWICImagingFactory> factory;
        CHECK(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                         IID_PPV_ARGS(&factory))));

        // 2400x1600 source PNG with a transparent swatch.
        const auto big = make_png(factory.Get(), kBigW, kBigH, kBigHole);
        CHECK(big.size() > 1024);
        CHECK(big[0] == 0x89 && has_tag(big, 1, "PNG") && big[4] == 0x0d);

        unsigned png_w = 0, png_h = 0;
        std::vector<unsigned char> original;
        decode_png(factory.Get(), big, png_w, png_h, original);
        CHECK(png_w == kBigW && png_h == kBigH);
        CHECK(original.size() == static_cast<std::size_t>(kBigW) * kBigH * 4);
        CHECK(alpha_at(original, kBigW, 0, 0) == 255);
        CHECK(alpha_at(original, kBigW, kBigHole.x + kBigHole.w / 2, kBigHole.y + kBigHole.h / 2) == 0);

        const auto t0 = std::chrono::steady_clock::now();
        const auto shrunk = sbl::shrink_png(big, kMaxEdge);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();

        CHECK(shrunk.width == kBigOutW && shrunk.height == kBigOutH);
        CHECK(!shrunk.bytes.empty());
        CHECK(has_tag(shrunk.bytes, 0, "RIFF") && has_tag(shrunk.bytes, 8, "WEBP"));
        CHECK(shrunk.bytes.size() < big.size());

        WebpPixels reduced;
        CHECK(decode_webp(shrunk.bytes, reduced));
        CHECK(reduced.width == kBigOutW && reduced.height == kBigOutH);
        CHECK(reduced.bgra.size() == static_cast<std::size_t>(kBigOutW) * kBigOutH * 4);
        CHECK(reduced.bgra.size() == 2160000u);
        CHECK(original.size() == 15360000u);
        CHECK(original.size() > reduced.bgra.size() * 7u);

        // Alpha survived the round trip: hole is transparent, everywhere else opaque.
        for (auto [x, y] : {std::pair{700u, 120u}, std::pair{760u, 220u}, std::pair{650u, 100u},
                            std::pair{790u, 90u}, std::pair{660u, 230u}})
            CHECK(alpha_at(reduced.bgra, kBigOutW, x, y) <= 8);
        for (auto [x, y] : {std::pair{0u, 0u}, std::pair{899u, 0u}, std::pair{0u, 599u},
                            std::pair{899u, 599u}, std::pair{450u, 300u}})
            CHECK(alpha_at(reduced.bgra, kBigOutW, x, y) >= 240);

        unsigned transparent = 0, opaque = 0;
        for (std::size_t i = 3; i < reduced.bgra.size(); i += 4) {
            transparent += reduced.bgra[i] <= 8;
            opaque += reduced.bgra[i] >= 240;
        }
        CHECK(transparent > 5000 && opaque > static_cast<unsigned>(reduced.bgra.size() / 4) / 2);

        std::printf("shrink 2400x1600 -> %ux%u: png %zu B, webp %zu B, %.1f ms\n",
                    shrunk.width, shrunk.height, big.size(), shrunk.bytes.size(), ms);
        std::printf("  decoded BGRA: original %zu B, reduced %zu B, alpha %u transparent / %u opaque px\n",
                    original.size(), reduced.bgra.size(), transparent, opaque);
        CHECK(ms < 10000.0);
        const auto capped = sbl::shrink_png(big, 8192);
        CHECK(capped.width == 1536 && capped.height == 1024);

        // Small image must not be upscaled.
        const auto small_png = make_png(factory.Get(), kSmallW, kSmallH, kSmallHole);
        const auto small_out = sbl::shrink_png(small_png, kMaxEdge);
        CHECK(small_out.width == kSmallW && small_out.height == kSmallH);
        WebpPixels small_px;
        CHECK(decode_webp(small_out.bytes, small_px));
        CHECK(small_px.width == kSmallW && small_px.height == kSmallH);
        CHECK(small_px.bgra.size() == static_cast<std::size_t>(kSmallW) * kSmallH * 4);
        CHECK(alpha_at(small_px.bgra, kSmallW, kSmallHole.x + kSmallHole.w / 2,
                       kSmallHole.y + kSmallHole.h / 2) <= 8);
        CHECK(alpha_at(small_px.bgra, kSmallW, 0, 0) >= 240);
        std::printf("small 80x48 -> %ux%u (no upscale): png %zu B, webp %zu B, decoded %zu B\n",
                    small_out.width, small_out.height, small_png.size(), small_out.bytes.size(),
                    small_px.bgra.size());

        // Rejections.
        check_rejected(sbl::shrink_png(std::span<const unsigned char>{}, kMaxEdge), "empty input");
        std::vector<unsigned char> junk{0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a,
                                        0, 0, 0, 13, 'I', 'H', 'D', 'R', 0, 0, 1, 0};
        check_rejected(sbl::shrink_png(junk, kMaxEdge), "garbage png");
        check_rejected(sbl::shrink_png(std::vector<unsigned char>(big.begin(), big.begin() + 40), kMaxEdge),
                       "truncated png");
        check_rejected(sbl::shrink_png(big, 0), "zero max_edge");
        check_rejected(sbl::shrink_png(big, 0), "zero max_edge (repeat)");

        // Still healthy after the rejections.
        CHECK(sbl::shrink_png(big, kMaxEdge).width == kBigOutW);

        // ---- decode_image: PNG through WIC -------------------------------------
        constexpr std::size_t kBigOutBytes = static_cast<std::size_t>(kBigOutW) * kBigOutH * 4;
        const sbl::Raster decoded = sbl::decode_image(big, kMaxEdge, kBigOutBytes);
        CHECK(decoded.width == kBigOutW && decoded.height == kBigOutH);
        CHECK(decoded.original_width == kBigW && decoded.original_height == kBigH);
        CHECK(decoded.pixels.size() == kBigOutBytes);
        // The swatch is premultiplied away: transparent means four zero bytes.
        for (auto [x, y] : {std::pair{720u, 150u}, std::pair{700u, 120u}, std::pair{760u, 220u}}) {
            const unsigned char* p = pixel_at(decoded, x, y);
            CHECK(p[0] == 0 && p[1] == 0 && p[2] == 0 && p[3] == 0);
        }
        CHECK(alpha_at(decoded.pixels, kBigOutW, 0, 0) >= 250);
        CHECK(alpha_at(decoded.pixels, kBigOutW, kBigOutW - 1, kBigOutH - 1) >= 250);
        std::printf("decode png 2400x1600 -> %ux%u premultiplied BGRA, %zu B, source %ux%u\n",
                    decoded.width, decoded.height, decoded.pixels.size(),
                    decoded.original_width, decoded.original_height);

        // max_bytes is a hard bound, not a suggestion.
        CHECK(decoded.pixels.size() <= kBigOutBytes);
        check_raster_rejected(sbl::decode_image(big, kMaxEdge, kBigOutBytes - 1), "one byte short");
        check_raster_rejected(sbl::decode_image(big, kMaxEdge, 0), "zero max_bytes");
        check_raster_rejected(sbl::decode_image(big, 0, kBigOutBytes), "zero max_edge");
        const sbl::Raster exact = sbl::decode_image(big, kMaxEdge, kBigOutBytes);
        CHECK(exact.pixels.size() == kBigOutBytes);

        // Never upscaled, even with an absurd cap.
        const sbl::Raster tiny = sbl::decode_image(small_png, 8192, 1u << 20);
        CHECK(tiny.width == kSmallW && tiny.height == kSmallH);
        CHECK(tiny.original_width == kSmallW && tiny.original_height == kSmallH);
        CHECK(tiny.pixels.size() == static_cast<std::size_t>(kSmallW) * kSmallH * 4);

        // ---- decode_image: premultiplied alpha ---------------------------------
        // The fixture's straight-alpha quadrants are read back twice, so the
        // expectation follows whatever WIC decodes rather than the encoder.
        const auto alpha_png = make_alpha_png(factory.Get());
        unsigned alpha_w = 0, alpha_h = 0;
        std::vector<unsigned char> straight;
        decode_png(factory.Get(), alpha_png, alpha_w, alpha_h, straight);
        CHECK(alpha_w == kPmW && alpha_h == kPmH);
        CHECK(straight.size() == static_cast<std::size_t>(kPmW) * kPmH * 4);
        auto straight_at = [&straight](unsigned x, unsigned y) {
            return straight.data() + (static_cast<std::size_t>(y) * kPmW + x) * 4;
        };
        CHECK(straight_at(8, 8)[3] == 255);
        CHECK(straight_at(48, 8)[3] == 0);
        CHECK(straight_at(8, 48)[3] == 128);
        CHECK(straight_at(48, 48)[3] == 0);

        constexpr std::size_t kPmBytes = static_cast<std::size_t>(kPmW) * kPmH * 4;
        const sbl::Raster pm = sbl::decode_image(alpha_png, kPmW, kPmBytes);
        CHECK(pm.width == kPmW && pm.height == kPmH);
        CHECK(pm.original_width == kPmW && pm.original_height == kPmH);
        CHECK(pm.pixels.size() == kPmBytes);
        auto expect_premultiplied = [](unsigned char color, unsigned char alpha) {
            const unsigned value = (static_cast<unsigned>(color) * alpha + 127) / 255;
            return static_cast<int>(value);
        };
        for (auto [x, y] : {std::pair{8u, 8u}, std::pair{48u, 8u}, std::pair{8u, 48u},
                            std::pair{48u, 48u}}) {
            const unsigned char* s = straight_at(x, y);
            const unsigned char* p = pixel_at(pm, x, y);
            CHECK(p[3] == s[3]);
            for (int channel = 0; channel < 3; ++channel) {
                const int want = expect_premultiplied(s[channel], s[3]);
                CHECK(p[channel] >= want - 2 && p[channel] <= want + 2);
            }
        }
        // Fully transparent means four zero bytes, whatever colour was hidden.
        for (auto [x, y] : {std::pair{48u, 8u}, std::pair{48u, 48u}}) {
            const unsigned char* p = pixel_at(pm, x, y);
            CHECK(p[0] == 0 && p[1] == 0 && p[2] == 0 && p[3] == 0);
        }
        const sbl::Raster pm_half = sbl::decode_image(alpha_png, kPmW / 2, kPmBytes / 4);
        CHECK(pm_half.width == kPmW / 2 && pm_half.height == kPmH / 2);
        CHECK(pm_half.pixels.size() == kPmBytes / 4);
        CHECK(alpha_at(pm_half.pixels, kPmW / 2, 4, 4) >= 240);
        CHECK(alpha_at(pm_half.pixels, kPmW / 2, 28, 4) <= 8);
        CHECK(alpha_at(pm_half.pixels, kPmW / 2, 4, 28) >= 120);
        CHECK(alpha_at(pm_half.pixels, kPmW / 2, 4, 28) <= 136);
        std::printf("decode alpha png %ux%u: premultiplied quadrants match, half-size alpha %u/%u\n",
                    pm.width, pm.height, alpha_at(pm_half.pixels, kPmW / 2, 4, 4),
                    alpha_at(pm_half.pixels, kPmW / 2, 4, 28));

        // ---- decode_image: WebP, scaled and at native size ---------------------
        constexpr std::size_t kWebp300Bytes = 300u * 200u * 4;
        const sbl::Raster webp900 = sbl::decode_image(shrunk.bytes, kMaxEdge, kBigOutBytes);
        CHECK(webp900.width == kBigOutW && webp900.height == kBigOutH);
        CHECK(webp900.original_width == kBigOutW && webp900.original_height == kBigOutH);
        CHECK(webp900.pixels.size() == kBigOutBytes);
        CHECK(alpha_at(webp900.pixels, kBigOutW, 720, 150) <= 8);
        CHECK(alpha_at(webp900.pixels, kBigOutW, 0, 0) >= 240);

        const sbl::Raster webp300 = sbl::decode_image(shrunk.bytes, 300, kWebp300Bytes);
        CHECK(webp300.width == 300 && webp300.height == 200);
        CHECK(webp300.original_width == kBigOutW && webp300.original_height == kBigOutH);
        CHECK(webp300.pixels.size() == kWebp300Bytes);
        CHECK(alpha_at(webp300.pixels, 300, 240, 50) <= 16);  // hole centre after 1/3 scaling
        CHECK(alpha_at(webp300.pixels, 300, 0, 0) >= 240);
        CHECK(alpha_at(webp300.pixels, 300, 299, 199) >= 240);
        check_raster_rejected(sbl::decode_image(shrunk.bytes, 300, kWebp300Bytes - 1), "webp byte short");
        std::printf("decode webp 900x600 -> %ux%u %zu B and %ux%u %zu B\n", webp900.width,
                    webp900.height, webp900.pixels.size(), webp300.width, webp300.height,
                    webp300.pixels.size());

        // ---- decode_image: BMP through WIC ------------------------------------
        const auto bmp = make_bmp(5, 3);
        const sbl::Raster bmp_native = sbl::decode_image(bmp, 8, 5u * 3u * 4u);
        CHECK(bmp_native.width == 5 && bmp_native.height == 3);
        CHECK(bmp_native.original_width == 5 && bmp_native.original_height == 3);
        CHECK(bmp_native.pixels.size() == 60);
        CHECK(bmp_native.resolution == 0);
        auto dense = bmp;
        put32(dense, 38, 7559); // 192 dots per inch, expressed as pixels per metre.
        put32(dense, 42, 7559);
        const auto density = sbl::decode_image(dense, 8, 60).resolution;
        CHECK(density > 1.99f && density < 2.01f);
        {
            ComPtr<IWICBitmap> bitmap;
            CHECK(SUCCEEDED(factory->CreateBitmap(5, 3, GUID_WICPixelFormat32bppBGRA,
                                                   WICBitmapCacheOnLoad, &bitmap)));
            auto jpeg = encode_wic(factory.Get(), GUID_ContainerFormatJpeg, bitmap.Get(), 5, 3);
            // EXIF IFD with a single Orientation=6 tag, 90 degrees clockwise.
            const unsigned char exif[] = {0xff, 0xe1, 0, 34, 'E', 'x', 'i', 'f', 0, 0,
                'I', 'I', 42, 0, 8, 0, 0, 0, 1, 0, 0x12, 1, 3, 0, 1, 0, 0, 0, 6, 0, 0, 0, 0, 0, 0, 0};
            jpeg.insert(jpeg.begin() + 2, std::begin(exif), std::end(exif));
            const auto oriented = sbl::decode_image(jpeg, 8, 60);
            CHECK(oriented.width == 5 && oriented.height == 3 && oriented.orientation == 1);
        }
        for (auto [x, y] : {std::pair{0u, 0u}, std::pair{4u, 2u}, std::pair{2u, 1u}}) {
            unsigned char want[3];
            bmp_colors(x, y, want);
            const unsigned char* p = pixel_at(bmp_native, x, y);
            CHECK(p[0] == want[0] && p[1] == want[1] && p[2] == want[2] && p[3] == 255);
        }
        const sbl::Raster bmp_capped = sbl::decode_image(bmp, 4, 4u * 2u * 4u);
        CHECK(bmp_capped.width == 4 && bmp_capped.height == 2);
        CHECK(bmp_capped.original_width == 5 && bmp_capped.original_height == 3);
        CHECK(bmp_capped.pixels.size() == 32);
        CHECK(alpha_at(bmp_capped.pixels, 4, 3, 1) >= 250);
        check_raster_rejected(sbl::decode_image(bmp, 8, 5u * 3u * 4u - 1), "bmp byte short");
        std::printf("decode bmp 5x3 -> %ux%u, capped %ux%u\n", bmp_native.width, bmp_native.height,
                    bmp_capped.width, bmp_capped.height);

        // A 16px icon with a 32-bit color plane and a 1-bit transparency mask.
        std::vector<unsigned char> ico(22 + 40 + 16 * (64 + 4));
        put16(ico, 2, 1); put16(ico, 4, 1);
        ico[6] = ico[7] = 16;
        put16(ico, 10, 1); put16(ico, 12, 32);
        put32(ico, 14, static_cast<unsigned>(ico.size() - 22)); put32(ico, 18, 22);
        put32(ico, 22, 40); put32(ico, 26, 16); put32(ico, 30, 32);
        put16(ico, 34, 1); put16(ico, 36, 32);
        for (unsigned i = 0; i < 256; ++i) put32(ico, 62 + i * 4, 0xff123456);
        const auto icon = sbl::decode_image(ico, 8, 256);
        CHECK(icon.original_width == 16 && icon.original_height == 16);
        CHECK(icon.width == 8 && icon.height == 8 && icon.pixels.size() == 256);
        CHECK(icon.pixels[0] == 0x56 && icon.pixels[2] == 0x12 && icon.pixels[3] == 255);
        check_raster_rejected(sbl::decode_image(ico, 8, 255), "icon byte short");
        ico[6] = 32;
        check_raster_rejected(sbl::decode_image(ico, 32, 4096), "icon size mismatch");
        ico[6] = 16;
        put32(ico, 18, 0xfffffff0);
        check_raster_rejected(sbl::decode_image(ico, 32, 4096), "icon offset out of bounds");
        put32(ico, 18, 22);
        ico.pop_back();
        check_raster_rejected(sbl::decode_image(ico, 32, 4096), "truncated icon");

        // ---- decode_image: GIF uses the first frame only ----------------------
        const auto gif = make_two_frame_gif();
        const sbl::Raster gif_first = sbl::decode_image(gif, 8, 2u * 2u * 4u);
        CHECK(gif_first.width == 2 && gif_first.height == 2);
        CHECK(gif_first.original_width == 2 && gif_first.original_height == 2);
        CHECK(gif_first.pixels.size() == 16);
        for (auto [x, y] : {std::pair{0u, 0u}, std::pair{1u, 1u}}) {
            const unsigned char* p = pixel_at(gif_first, x, y);
            CHECK(p[3] == 255);
            CHECK(p[0] == 10 && p[1] == 50 && p[2] == 200);  // frame 1 orange, not frame 2 black
        }
        check_raster_rejected(sbl::decode_image(gif, 8, 2u * 2u * 4u - 1), "gif byte short");
        std::printf("decode gif 2x2 two frames -> %ux%u first frame kept\n", gif_first.width,
                    gif_first.height);

        // ---- decode_image: malformed and truncated inputs ---------------------
        check_raster_rejected(sbl::decode_image(std::span<const unsigned char>{}, kMaxEdge, 1u << 20),
                              "empty input");
        check_raster_rejected(sbl::decode_image(std::vector<unsigned char>{0x89, 'P', 'N', 'G'}, kMaxEdge,
                                                1u << 20),
                              "png signature only");
        check_raster_rejected(sbl::decode_image(std::vector<unsigned char>(big.begin(), big.begin() + 40),
                                                kMaxEdge, 1u << 20),
                              "png truncated inside IHDR");
        check_raster_rejected(sbl::decode_image(png_ihdr(9000, 1000), kMaxEdge, 1u << 20),
                              "png axis over 8192");
        check_raster_rejected(sbl::decode_image(png_ihdr(8192, 8192), kMaxEdge, 1u << 20),
                              "png over 24M pixels");
        check_raster_rejected(sbl::decode_image(png_ihdr(0, 100), kMaxEdge, 1u << 20),
                              "png zero width");
        CHECK(shrunk.bytes.size() > 200);
        const std::ptrdiff_t webp_stub = 100;
        const std::ptrdiff_t webp_cut =
            static_cast<std::ptrdiff_t>(shrunk.bytes.size() - shrunk.bytes.size() / 4);
        check_raster_rejected(sbl::decode_image(std::vector<unsigned char>(shrunk.bytes.begin(),
                                                                          shrunk.bytes.begin() + webp_stub),
                                                kMaxEdge, kBigOutBytes),
                              "webp stub");
        check_raster_rejected(sbl::decode_image(std::vector<unsigned char>(shrunk.bytes.begin(),
                                                                          shrunk.bytes.begin() + webp_cut),
                                                kMaxEdge, kBigOutBytes),
                              "webp truncated");
        check_raster_rejected(sbl::decode_image(std::vector<unsigned char>{'G', 'I', 'F', '8', '9', 'a', 0, 0, 0, 0},
                                                kMaxEdge, 1u << 20),
                              "gif zero size");
        check_raster_rejected(sbl::decode_image(std::vector<unsigned char>{'G', 'I', 'F', '8', '9', 'a', 2, 0, 2,
                                                                          0, 0x80, 0, 0},
                                                kMaxEdge, 1u << 20),
                              "gif truncated before its palette");
        check_raster_rejected(sbl::decode_image(std::vector<unsigned char>{0xff, 0xd8, 0xff, 0xd9}, kMaxEdge,
                                                1u << 20),
                              "jpeg without SOF");
        check_raster_rejected(sbl::decode_image(std::vector<unsigned char>{'n', 'o', 't', ' ', 'a', 'n', ' ',
                                                                          'i', 'm', 'a', 'g', 'e'},
                                                kMaxEdge, 1u << 20),
                              "text");
        std::vector<unsigned char> oversized((16u << 20) + 1, 0);
        check_raster_rejected(sbl::decode_image(oversized, kMaxEdge, 1u << 20), "input over 16 MiB");

        // Still healthy after every refusal.
        CHECK(sbl::decode_image(big, kMaxEdge, kBigOutBytes).pixels.size() == kBigOutBytes);

        // ---- export_webp ------------------------------------------------------
        check_export_webp(big);
    }
    CoUninitialize();
    std::printf("image: ok\n");
}
