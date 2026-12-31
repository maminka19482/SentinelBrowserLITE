// sbl::image — WIC decoding to premultiplied BGRA, libwebp encoding and export.
//
// decode_image() sniffs the container from its own bytes and validates the
// declared geometry before a single pixel is decoded, then renders through the
// WIC scaler or libwebp's scaled decoder. Both resample inside the decode
// pipeline, so a full-resolution frame is never materialised just to be shrunk.
// shrink_png() reuses the same WIC path to hand straight BGRA to the encoder,
// and export_webp() is the non-interactive CLI path: read a PNG, shrink it, then
// publish it with CREATE_NEW so an existing file is never replaced.

#include "image.h"
#include "svg.h"

#include <windows.h>
#include <objbase.h>
#include <objidl.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <webp/decode.h>
#include <webp/encode.h>

#include <algorithm>
#include <cstddef>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

namespace sbl {
namespace {

using Microsoft::WRL::ComPtr;

constexpr std::size_t kMaxInputBytes = 16u << 20;
constexpr unsigned kMaxAxis = 8192;
constexpr std::uint64_t kMaxPixels = 24000000;
constexpr unsigned kMaxExportEdge = 1536;
constexpr float kQuality = 80.0f;
constexpr int kMethod = 1;

enum class Format { png, jpeg, gif, bmp, ico, webp };

struct SourceInfo {
    Format format = Format::png;
    bool has_resolution = false;
    unsigned width = 0;
    unsigned height = 0;
};

struct PngHeader {
    bool has_resolution = false;
    unsigned width = 0;
    unsigned height = 0;
};

std::uint16_t le16(const unsigned char* p) {
    return static_cast<std::uint16_t>(static_cast<unsigned>(p[0]) | (static_cast<unsigned>(p[1]) << 8));
}

std::uint32_t le32(const unsigned char* p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

std::uint32_t be32(const unsigned char* p) {
    return (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) |
           (static_cast<std::uint32_t>(p[2]) << 8) | static_cast<std::uint32_t>(p[3]);
}

bool dims_ok(unsigned w, unsigned h) {
    if (w == 0 || h == 0 || w > kMaxAxis || h > kMaxAxis) return false;
    return static_cast<std::uint64_t>(w) * h <= kMaxPixels;
}

// Bytes needed for a w x h BGRA raster, against the caller's hard ceiling.
bool bytes_within(unsigned w, unsigned h, std::size_t max_bytes) {
    const std::uint64_t bytes = static_cast<std::uint64_t>(w) * h * 4u;
    return bytes > 0 && bytes <= max_bytes;
}

// Reads IHDR and walks chunk headers. With require_iend the whole file must be
// structurally sound and end in a zero-length IEND, so a truncated PNG is
// refused before WIC ever sees it; without it the walk stops at the first IDAT,
// which is all a decoder needs. Animated PNG (acTL) is always refused.
bool read_png_header(std::span<const unsigned char> in, PngHeader& out, bool require_iend) {
    static constexpr unsigned char kSig[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    if (in.size() < 8 || std::memcmp(in.data(), kSig, sizeof kSig) != 0) return false;

    // The first chunk must be IHDR with a 13-byte payload.
    if (in.size() < 8 + 25) return false;
    if (be32(in.data() + 8) != 13u || std::memcmp(in.data() + 12, "IHDR", 4) != 0) return false;

    out.width = be32(in.data() + 16);
    out.height = be32(in.data() + 20);
    if (!dims_ok(out.width, out.height)) return false;

    bool seen_idat = false;
    std::size_t pos = 8 + 25;
    for (;;) {
        if (in.size() - pos < 8) return false;
        const std::uint32_t len = be32(in.data() + pos);
        if (len > 0x7fffffffu) return false;
        const unsigned char* type = in.data() + pos + 4;
        const std::size_t need = 8 + static_cast<std::size_t>(len) + 4;
        if (in.size() - pos < need) return false;

        if (std::memcmp(type, "acTL", 4) == 0) return false;
        if (std::memcmp(type, "pHYs", 4) == 0 && len == 9 && type[12] == 1 && be32(type+4) && be32(type+8))
            out.has_resolution = true;
        if (std::memcmp(type, "IDAT", 4) == 0) {
            seen_idat = true;
            if (!require_iend) return true;
        } else if (std::memcmp(type, "IEND", 4) == 0) {
            return require_iend && seen_idat && len == 0;
        }
        pos += need;
    }
}

// Walks JPEG segments up to the first SOF, which carries the frame size. Placed
// before any decoding so a hostile header cannot reach WIC.
bool read_jpeg_size(std::span<const unsigned char> in, unsigned& w, unsigned& h, bool& has_resolution) {
    if (in.size() < 4 || in[0] != 0xff || in[1] != 0xd8) return false;
    std::size_t pos = 2;
    while (pos + 4 <= in.size()) {
        if (in[pos] != 0xff) return false;
        while (pos < in.size() && in[pos] == 0xff) ++pos;  // fill bytes between segments
        if (pos >= in.size()) return false;
        const unsigned char marker = in[pos++];
        if (marker == 0x00) return false;  // stuffing outside a scan
        if (marker == 0xd8 || marker == 0x01 || (marker >= 0xd0 && marker <= 0xd7)) continue;
        if (marker == 0xd9 || marker == 0xda) return false;  // EOI or SOS before SOF
        if (pos + 2 > in.size()) return false;
        const unsigned len = (static_cast<unsigned>(in[pos]) << 8) | in[pos + 1];
        if (len < 2 || pos + len > in.size()) return false;
        if (marker == 0xe0 && len >= 16 && std::memcmp(in.data() + pos + 2, "JFIF\0", 5) == 0 &&
            (in[pos + 9] == 1 || in[pos + 9] == 2)) has_resolution = true;
        const bool sof = marker >= 0xc0 && marker <= 0xcf && marker != 0xc4 && marker != 0xc8 &&
                         marker != 0xcc;
        if (sof) {
            if (len < 7) return false;
            h = (static_cast<unsigned>(in[pos + 3]) << 8) | in[pos + 4];
            w = (static_cast<unsigned>(in[pos + 5]) << 8) | in[pos + 6];
            return w > 0 && h > 0;
        }
        pos += len;
    }
    return false;
}

// Only the logical screen size is needed; WIC reports the frame size itself.
bool read_gif_size(std::span<const unsigned char> in, unsigned& w, unsigned& h) {
    if (in.size() < 10 || std::memcmp(in.data(), "GIF8", 4) != 0) return false;
    if ((in[4] != '7' && in[4] != '9') || in[5] != 'a') return false;
    w = static_cast<unsigned>(in[6]) | (static_cast<unsigned>(in[7]) << 8);
    h = static_cast<unsigned>(in[8]) | (static_cast<unsigned>(in[9]) << 8);
    return w > 0 && h > 0;
}

// BITMAPCOREHEADER and everything from BITMAPINFOHEADER up. A negative height is
// a top-down DIB; the magnitude is what matters here.
bool read_bmp_size(std::span<const unsigned char> in, unsigned& w, unsigned& h) {
    if (in.size() < 26 || in[0] != 'B' || in[1] != 'M') return false;
    const std::uint32_t pixel_offset = le32(in.data() + 10);
    const std::uint32_t header_size = le32(in.data() + 14);
    if (pixel_offset < 26 || pixel_offset >= in.size()) return false;

    if (header_size == 12) {
        w = le16(in.data() + 18);
        h = le16(in.data() + 20);
    } else if (header_size >= 40) {
        const std::int32_t raw_w = static_cast<std::int32_t>(le32(in.data() + 18));
        const std::int32_t raw_h = static_cast<std::int32_t>(le32(in.data() + 22));
        if (raw_w <= 0 || raw_h == 0) return false;
        const std::int64_t height = raw_h < 0 ? -static_cast<std::int64_t>(raw_h) : raw_h;
        if (height > 0xffff) return false;
        w = static_cast<unsigned>(raw_w);
        h = static_cast<unsigned>(height);
    } else {
        return false;
    }
    return w > 0 && h > 0;
}

// ICO stores 256 as zero. Check the directory against the embedded PNG or
// doubled-height DIB before passing the stream to the system decoder.
bool read_icon_size(std::span<const unsigned char> in, unsigned& w, unsigned& h) {
    if (in.size() < 22 || le32(in.data()) != 0x00010000u) return false;
    const unsigned count = le16(in.data() + 4);
    const unsigned directory = 6 + 16 * count;
    if (!count || count > 64 || directory > in.size()) return false;
    for (unsigned i = 0; i < count; ++i) {
        const auto* entry = in.data() + 6 + 16 * i;
        const unsigned width = entry[0] ? entry[0] : 256;
        const unsigned height = entry[1] ? entry[1] : 256;
        const auto length = le32(entry + 8), offset = le32(entry + 12);
        if (offset < directory || offset > in.size() || length > in.size() - offset || length < 40) return false;
        const auto frame = in.subspan(offset, length);
        if (frame[0] == 0x89) {
            PngHeader png;
            if (!read_png_header(frame, png, true) || png.width != width || png.height != height) return false;
        } else {
            const auto header = le32(frame.data());
            if (header < 40 || header > length || le32(frame.data() + 4) != width ||
                le32(frame.data() + 8) != height * 2) return false;
        }
        if (!i) { w = width; h = height; }
    }
    return true;
}

// libwebp's own header parser, which also flags animation. decode_image only
// handles the static case.
bool read_webp_size(std::span<const unsigned char> in, unsigned& w, unsigned& h) {
    if (in.size() < 16 || std::memcmp(in.data(), "RIFF", 4) != 0 ||
        std::memcmp(in.data() + 8, "WEBP", 4) != 0)
        return false;
    WebPBitstreamFeatures features;
    if (WebPGetFeatures(in.data(), in.size(), &features) != VP8_STATUS_OK) return false;
    if (features.width <= 0 || features.height <= 0 || features.has_animation) return false;
    w = static_cast<unsigned>(features.width);
    h = static_cast<unsigned>(features.height);
    return true;
}

bool sniff(std::span<const unsigned char> in, SourceInfo& out) {
    const unsigned char* p = in.data();
    if (in.size() >= 8 && p[0] == 0x89 && std::memcmp(p + 1, "PNG", 3) == 0 && p[4] == 0x0d &&
        p[5] == 0x0a && p[6] == 0x1a && p[7] == 0x0a) {
        PngHeader header;
        if (!read_png_header(in, header, false)) return false;
        out.format = Format::png;
        out.width = header.width;
        out.height = header.height;
        out.has_resolution = header.has_resolution;
        return true;
    }
    if (in.size() >= 16 && std::memcmp(p, "RIFF", 4) == 0 && std::memcmp(p + 8, "WEBP", 4) == 0) {
        out.format = Format::webp;
        return read_webp_size(in, out.width, out.height);
    }
    if (read_gif_size(in, out.width, out.height)) {
        out.format = Format::gif;
        return true;
    }
    if (read_bmp_size(in, out.width, out.height)) {
        out.format = Format::bmp;
        out.has_resolution = in.size() >= 46 && le32(p + 14) >= 40 && le32(p + 38) && le32(p + 42);
        return true;
    }
    if (read_icon_size(in, out.width, out.height)) {
        out.format = Format::ico;
        return true;
    }
    if (read_jpeg_size(in, out.width, out.height, out.has_resolution)) {
        out.format = Format::jpeg;
        return true;
    }
    return false;
}

const GUID& container_guid(Format format) {
    switch (format) {
        case Format::png: return GUID_ContainerFormatPng;
        case Format::jpeg: return GUID_ContainerFormatJpeg;
        case Format::gif: return GUID_ContainerFormatGif;
        case Format::bmp: return GUID_ContainerFormatBmp;
        case Format::ico: return GUID_ContainerFormatIco;
        default: return GUID_ContainerFormatPng;
    }
}

// Target size inside max_edge, aspect preserved and never enlarged.
bool fit_within(unsigned w, unsigned h, unsigned max_edge, unsigned& ow, unsigned& oh) {
    if (w == 0 || h == 0 || max_edge == 0) return false;
    if (w <= max_edge && h <= max_edge) {
        ow = w;
        oh = h;
        return true;
    }
    const auto edge = static_cast<std::uint64_t>(max_edge);
    auto round_div = [](std::uint64_t num, std::uint64_t den) {
        const std::uint64_t v = (num + den / 2) / den;
        return static_cast<unsigned>(std::max<std::uint64_t>(1, v));
    };
    if (w >= h) {
        ow = max_edge;
        oh = round_div(static_cast<std::uint64_t>(h) * edge, w);
    } else {
        oh = max_edge;
        ow = round_div(static_cast<std::uint64_t>(w) * edge, h);
    }
    return ow > 0 && oh > 0;
}

// A decoder plus factory that stay alive together, so the caller can keep the
// frame and still create converters to render it.
struct WicSource {
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapFrameDecode> frame;
    unsigned width = 0;
    unsigned height = 0;
};

bool open_wic(std::span<const unsigned char> data, const GUID& container, WicSource& out) {
    if (data.size() > 0xffffffffu) return false;

    ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream(data.data(), static_cast<UINT>(data.size())));
    if (!stream) return false;

    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory))))
        return false;

    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand,
                                                &decoder)))
        return false;

    GUID actual{};
    if (FAILED(decoder->GetContainerFormat(&actual)) || !IsEqualGUID(actual, container)) return false;

    // Frame 0 is the only frame this pipeline ever renders.
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame))) return false;

    UINT width = 0, height = 0;
    if (FAILED(frame->GetSize(&width, &height)) || !dims_ok(width, height)) return false;

    out.factory = std::move(factory);
    out.frame = std::move(frame);
    out.width = width;
    out.height = height;
    return true;
}

// Converts to premultiplied BGRA first, so the scaler resamples premultiplied
// pixels and transparent edges do not bleed their hidden colour. Straight BGRA
// is only produced afterwards, for the encoder, which needs unpremultiplied
// input. CopyPixels reads the source in row blocks, so the full-resolution frame
// is never held in memory.
bool render_wic(const WicSource& source, unsigned out_w, unsigned out_h, bool keep_premultiplied,
                std::vector<unsigned char>& out) {
    ComPtr<IWICFormatConverter> premultiplied;
    if (FAILED(source.factory->CreateFormatConverter(&premultiplied))) return false;
    if (FAILED(premultiplied->Initialize(source.frame.Get(), GUID_WICPixelFormat32bppPBGRA,
                                        WICBitmapDitherTypeNone, nullptr, 0.0,
                                        WICBitmapPaletteTypeCustom)))
        return false;

    ComPtr<IWICBitmapSource> scaled = premultiplied;
    if (out_w != source.width || out_h != source.height) {
        ComPtr<IWICBitmapScaler> scaler;
        if (FAILED(source.factory->CreateBitmapScaler(&scaler))) return false;
        if (FAILED(scaler->Initialize(premultiplied.Get(), out_w, out_h, WICBitmapInterpolationModeFant)))
            return false;
        scaled = scaler;
    }

    ComPtr<IWICBitmapSource> target = scaled;
    ComPtr<IWICFormatConverter> straight;
    if (!keep_premultiplied) {
        if (FAILED(source.factory->CreateFormatConverter(&straight))) return false;
        if (FAILED(straight->Initialize(scaled.Get(), GUID_WICPixelFormat32bppBGRA,
                                       WICBitmapDitherTypeNone, nullptr, 0.0,
                                       WICBitmapPaletteTypeCustom)))
            return false;
        target = straight;
    }

    const std::size_t stride = static_cast<std::size_t>(out_w) * 4;
    const std::size_t bytes = stride * out_h;
    if (bytes == 0 || bytes > 0xffffffffu) return false;
    out.resize(bytes);
    if (FAILED(target->CopyPixels(nullptr, static_cast<UINT>(stride), static_cast<UINT>(bytes),
                                  out.data()))) {
        out.clear();
        return false;
    }
    return true;
}

// libwebp renders premultiplied BGRA directly, resampling during the decode, so
// a WebP never needs a full-size intermediate either.
Raster decode_webp(std::span<const unsigned char> data, unsigned src_w, unsigned src_h,
                   unsigned out_w, unsigned out_h) {
    const std::size_t stride = static_cast<std::size_t>(out_w) * 4;
    std::vector<unsigned char> pixels(stride * out_h);

    WebPDecoderConfig config;
    if (!WebPInitDecoderConfig(&config)) return {};
    config.output.colorspace = MODE_bgrA;
    config.output.is_external_memory = 1;
    config.output.u.RGBA.rgba = pixels.data();
    config.output.u.RGBA.stride = static_cast<int>(stride);
    config.output.u.RGBA.size = pixels.size();
    if (out_w != src_w || out_h != src_h) {
        config.options.use_scaling = 1;
        config.options.scaled_width = static_cast<int>(out_w);
        config.options.scaled_height = static_cast<int>(out_h);
    }
    if (WebPDecode(data.data(), data.size(), &config) != VP8_STATUS_OK) return {};
    if (config.output.width != static_cast<int>(out_w) ||
        config.output.height != static_cast<int>(out_h))
        return {};

    Raster raster;
    raster.width = out_w;
    raster.height = out_h;
    raster.original_width = src_w;
    raster.original_height = src_h;
    raster.pixels = std::move(pixels);
    return raster;
}

WebpImage encode_webp(std::vector<unsigned char>& bgra, unsigned width, unsigned height) {
    const int stride = static_cast<int>(width) * 4;

    WebPConfig config;
    if (!WebPConfigInit(&config)) return {};
    config.quality = kQuality;
    config.method = kMethod;
    config.lossless = 0;
    config.alpha_compression = 1;
    config.alpha_filtering = 1;
    config.alpha_quality = 100;
    if (!WebPValidateConfig(&config)) return {};

    WebPPicture picture;
    if (!WebPPictureInit(&picture)) return {};
    struct PictureGuard {
        WebPPicture* picture;
        ~PictureGuard() { WebPPictureFree(picture); }
    } picture_guard{&picture};

    picture.width = static_cast<int>(width);
    picture.height = static_cast<int>(height);

    WebPMemoryWriter writer;
    WebPMemoryWriterInit(&writer);
    struct WriterGuard {
        WebPMemoryWriter* writer;
        ~WriterGuard() { WebPMemoryWriterClear(writer); }
    } writer_guard{&writer};

    picture.writer = WebPMemoryWrite;
    picture.custom_ptr = &writer;

    if (!WebPPictureImportBGRA(&picture, bgra.data(), stride)) return {};
    std::vector<unsigned char>().swap(bgra);

    if (!WebPEncode(&config, &picture)) return {};
    if (writer.mem == nullptr || writer.size == 0) return {};

    WebpImage result;
    result.bytes.assign(writer.mem, writer.mem + writer.size);
    result.width = width;
    result.height = height;
    return result;
}

struct FileHandle {
    HANDLE handle = INVALID_HANDLE_VALUE;
    ~FileHandle() {
        if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
    }
};

bool read_whole_file(const std::filesystem::path& path, std::size_t max_bytes,
                     std::vector<unsigned char>& out) {
    FileHandle file{CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr)};
    if (file.handle == INVALID_HANDLE_VALUE) return false;

    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file.handle, &size)) return false;
    if (size.QuadPart <= 0 || static_cast<unsigned long long>(size.QuadPart) > max_bytes) return false;

    out.resize(static_cast<std::size_t>(size.QuadPart));
    std::size_t done = 0;
    while (done < out.size()) {
        const DWORD want = static_cast<DWORD>(std::min<std::size_t>(out.size() - done, 1u << 20));
        DWORD got = 0;
        if (!ReadFile(file.handle, out.data() + done, want, &got, nullptr) || got == 0) return false;
        done += got;
    }
    return true;
}

// CREATE_NEW both publishes the file atomically and guarantees that a
// destination which appeared since the checks is never overwritten. A failed
// write is removed again so no half a WebP is left behind.
bool write_new_file(const std::filesystem::path& path, std::span<const unsigned char> bytes) {
    FileHandle file{CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                FILE_ATTRIBUTE_NORMAL, nullptr)};
    if (file.handle == INVALID_HANDLE_VALUE) return false;

    bool ok = true;
    std::size_t done = 0;
    while (done < bytes.size()) {
        const DWORD want = static_cast<DWORD>(std::min<std::size_t>(bytes.size() - done, 1u << 20));
        DWORD written = 0;
        if (!WriteFile(file.handle, bytes.data() + done, want, &written, nullptr) ||
            written != want) {
            ok = false;
            break;
        }
        done += written;
    }
    CloseHandle(file.handle);
    file.handle = INVALID_HANDLE_VALUE;

    if (!ok) DeleteFileW(path.c_str());
    return ok;
}

}  // namespace

Raster decode_image(std::span<const unsigned char> data, unsigned max_edge, std::size_t max_bytes,
                    std::size_t* inline_svg_bytes) {
    if (data.empty() || data.size() > kMaxInputBytes || max_edge == 0 || max_bytes == 0) return {};

    SourceInfo source;
    if (!sniff(data, source)) {
        if (data.size() > (1u << 20) || !max_bytes) return {};
        const std::string_view text(reinterpret_cast<const char*>(data.data()), data.size());
        const auto first = text.find_first_not_of(" \t\r\n");
        if (first == text.npos || (text[first] != '<' && !text.starts_with("\xef\xbb\xbf"))) return {};
        SvgSource svg;
        unsigned w = 0, h = 0;
        if (!parse_svg(data, svg) || !dims_ok(svg.width, svg.height) ||
            !fit_within(svg.width, svg.height, max_edge, w, h) || !bytes_within(w, h, max_bytes)) return {};
        auto result = render_svg(svg, w, h);
        if(inline_svg_bytes && !result.pixels.empty()) {
            // Keep just one source representation. Large fragments can still
            // use root styles if their sanitized drawing passes fit the cap.
            if(data.size() + std::string{}.capacity() <= *inline_svg_bytes) {
                std::string{}.swap(svg.xml);
                std::vector<SvgEffect>{}.swap(svg.layers);
                svg.fragment.assign(data.begin(),data.end());
            }
            if(svg.storage() <= *inline_svg_bytes) {
                *inline_svg_bytes -= svg.storage();
                result.inline_svg = std::make_shared<SvgSource>(std::move(svg));
            }
        }
        return result;
    }
    if (!dims_ok(source.width, source.height)) return {};

    const unsigned cap = std::min(max_edge, kMaxAxis);
    if (source.format == Format::webp) {
        unsigned out_w = 0, out_h = 0;
        if (!fit_within(source.width, source.height, cap, out_w, out_h) ||
            !bytes_within(out_w, out_h, max_bytes))
            return {};
        return decode_webp(data, source.width, source.height, out_w, out_h);
    }

    WicSource wic;
    if (!open_wic(data, container_guid(source.format), wic)) return {};
    if ((source.format == Format::png || source.format == Format::ico) &&
        (wic.width != source.width || wic.height != source.height))
        return {};

    unsigned out_w = 0, out_h = 0;
    if (!fit_within(wic.width, wic.height, cap, out_w, out_h) ||
        !bytes_within(out_w, out_h, max_bytes))
        return {};

    std::vector<unsigned char> pixels;
    if (!render_wic(wic, out_w, out_h, true, pixels)) return {};

    Raster raster;
    raster.width = out_w;
    raster.height = out_h;
    raster.original_width = wic.width;
    raster.original_height = wic.height;
    // WIC synthesizes a density for formats with no metadata. Preserve the
    // distinction so a CSS from-image fallback works on ordinary image files.
    if (source.format == Format::jpeg) {
        ComPtr<IWICMetadataQueryReader> metadata;
        if (SUCCEEDED(wic.frame->GetMetadataQueryReader(&metadata))) {
            PROPVARIANT value{};
            if (SUCCEEDED(metadata->GetMetadataByName(L"/app1/ifd/{ushort=274}", &value)) &&
                value.vt == VT_UI2 && value.uiVal >= 1 && value.uiVal <= 8) {
                constexpr unsigned turns[] = {0, 4, 2, 6, 5, 1, 7, 3};
                raster.orientation = turns[value.uiVal - 1];
            }
            PropVariantClear(&value);
            if (SUCCEEDED(metadata->GetMetadataByName(L"/app1/ifd/{ushort=282}", &value)))
                source.has_resolution = true;
            PropVariantClear(&value);
        }
    }
    double x = 0, y = 0;
    if (source.has_resolution && SUCCEEDED(wic.frame->GetResolution(&x, &y)) &&
        x > 0 && y > 0 && std::isfinite(x) && std::isfinite(y))
        raster.resolution = static_cast<float>(x / 96.0);
    raster.pixels = std::move(pixels);
    return raster;
}

bool export_webp(const std::filesystem::path& input, const std::filesystem::path& output,
                 unsigned max_edge) {
    if (max_edge == 0 || max_edge > kMaxExportEdge) return false;
    if (input.empty() || output.empty()) return false;
    // Fast path: an occupied destination is refused before any decoding. The
    // CREATE_NEW below is still the authority, so a race cannot overwrite.
    if (GetFileAttributesW(output.c_str()) != INVALID_FILE_ATTRIBUTES) return false;

    std::vector<unsigned char> png;
    if (!read_whole_file(input, kMaxInputBytes, png)) return false;

    // Geometry and structural soundness first: nothing is decoded or written for
    // a file that is not a complete PNG.
    PngHeader header;
    if (!read_png_header(png, header, true)) return false;

    const WebpImage webp = shrink_png(png, max_edge);
    if (webp.bytes.empty() || webp.width == 0 || webp.height == 0) return false;
    return write_new_file(output, webp.bytes);
}

WebpImage shrink_png(std::span<const unsigned char> png, unsigned max_edge) {
    if (png.empty() || png.size() > kMaxInputBytes) return {};

    PngHeader header;
    if (!read_png_header(png, header, false)) return {};

    unsigned out_w = 0, out_h = 0;
    if (!fit_within(header.width, header.height, std::min(max_edge, kMaxExportEdge), out_w, out_h))
        return {};

    WicSource source;
    if (!open_wic(png, GUID_ContainerFormatPng, source)) return {};
    if (source.width != header.width || source.height != header.height) return {};

    std::vector<unsigned char> bgra;
    if (!render_wic(source, out_w, out_h, false, bgra)) return {};
    return encode_webp(bgra, out_w, out_h);
}

}  // namespace sbl
