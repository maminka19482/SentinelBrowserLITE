#include "svg.h"
#include <windows.h>
#include <d2d1_3.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>

namespace sbl {
using Microsoft::WRL::ComPtr;
namespace {
bool set_attribute(ID2D1SvgElement* node, const wchar_t* name, const wchar_t* value) {
    return SUCCEEDED(node->SetAttributeValue(name, D2D1_SVG_ATTRIBUTE_STRING_TYPE_SVG, value));
}

// Split the native drawing into paint passes without passing markup or URLs
// from the page back into the XML reader. A child with its own fill or stroke
// keeps it, so an inherited image only covers the shapes that inherit it.
bool isolate(ID2D1SvgElement* node, SvgPaint::Part part, bool root) {
    using Part = SvgPaint::Part;
    const bool fill = part == Part::fill || part == Part::fill_mask || part == Part::interior;
    const bool mask = part == Part::fill_mask || part == Part::stroke_mask || part == Part::interior;
    const auto other = fill ? L"stroke" : L"fill";
    const auto active = fill ? L"fill" : L"stroke";
    if ((root || node->IsAttributeSpecified(other)) && !set_attribute(node,other,L"none")) return false;
    BOOL inherited = FALSE;
    if (mask && (root || (node->IsAttributeSpecified(active,&inherited) && !inherited))) {
        if (root || part == Part::interior) {
            if (!set_attribute(node,active,L"white")) return false;
        } else {
            // Opaque children obscure any inherited paint underneath. Leave
            // explicitly unpainted shapes transparent in the coverage mask.
            ComPtr<ID2D1SvgPaint> paint;
            if (FAILED(node->GetAttributeValue(active,&paint)) || !paint) return false;
            if (paint->GetPaintType() != D2D1_SVG_PAINT_TYPE_NONE && !set_attribute(node,active,L"black")) return false;
        }
    }
    if (part == Part::interior && (root || node->IsAttributeSpecified(L"fill-opacity")))
        if (!set_attribute(node,L"fill-opacity",L"1")) return false;
    ComPtr<ID2D1SvgElement> child;
    node->GetFirstChild(&child);
    while (child) {
        if (!isolate(child.Get(),part,false)) return false;
        ComPtr<ID2D1SvgElement> next;
        if (FAILED(node->GetNextChild(child.Get(), &next))) return false;
        child = std::move(next);
    }
    return true;
}
}

Raster render_svg(const SvgSource& svg, unsigned width, unsigned height, const SvgPaint* style) {
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmap> bitmap;
    ComPtr<ID2D1Factory> factory;
    ComPtr<ID2D1RenderTarget> target;
    ComPtr<ID2D1DeviceContext5> dc;
    auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&wic))) ||
        FAILED(wic->CreateBitmap(width,height,GUID_WICPixelFormat32bppPBGRA,WICBitmapCacheOnLoad,&bitmap)) ||
        FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,factory.GetAddressOf())) ||
        FAILED(factory->CreateWicBitmapRenderTarget(bitmap.Get(),props,&target)) || FAILED(target.As(&dc))) return {};
    const auto draw = [&](std::string_view xml) {
        ComPtr<IStream> stream;
        stream.Attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(xml.data()),static_cast<UINT>(xml.size())));
        ComPtr<ID2D1SvgDocument> doc;
        auto viewport = D2D1::SizeF(static_cast<float>(svg.width),static_cast<float>(svg.height));
        if (!stream || FAILED(dc->CreateSvgDocument(stream.Get(),viewport,&doc))) return false;
        if (style) {
            ComPtr<ID2D1SvgElement> root;
            doc->GetRoot(&root);
            if (!root) return false;
            for (const auto& [name,value] : style->attributes) {
                std::string checked;
                if (!append_svg_attribute(checked,name,value) || checked.empty()) return false;
                const std::wstring key(name.begin(),name.end()), text(value.begin(),value.end());
                if (!set_attribute(root.Get(),key.c_str(),text.c_str())) return false;
            }
            if (style->part != SvgPaint::Part::both && !isolate(root.Get(),style->part,true)) return false;
        }
        dc->BeginDraw();
        dc->Clear(D2D1::ColorF(0,0.0f));
        if (style ? style->aliased : svg.aliased) dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
        dc->SetTransform(D2D1::Matrix3x2F::Scale(width/viewport.width,height/viewport.height));
        dc->DrawSvgDocument(doc.Get());
        return SUCCEEDED(dc->EndDraw());
    };
    Raster out{width,height,svg.width,svg.height,{}};
    out.view = svg.view;
    out.vector = true;
    out.pixels.resize(width*height*4);
    if (svg.layers.empty()) {
        if (!draw(svg.xml) || FAILED(bitmap->CopyPixels(nullptr,width*4,width*height*4,out.pixels.data()))) return {};
    } else {
        // Reuse the WIC target and the output raster for every pass. A filter
        // runs in place on premultiplied pixels before source-over composition.
        size_t start = 0;
        for (const auto& layer : svg.layers) {
            if (!draw(std::string_view(svg.xml).substr(start,layer.end-start))) return {};
            start = layer.end;
            ComPtr<IWICBitmapLock> lock;
            BYTE* data = nullptr;
            UINT size = 0, stride = 0;
            if (FAILED(bitmap->Lock(nullptr,WICBitmapLockRead|WICBitmapLockWrite,&lock)) ||
                FAILED(lock->GetStride(&stride)) || FAILED(lock->GetDataPointer(&size,&data)) ||
                stride < 4*width || size < size_t(stride)*(height-1) + width*4) return {};
            layer.apply(data,width,height,stride,style ? style->current : SvgColor{0,0,0,255});
            auto* dest = out.pixels.data();
            for (unsigned y=0; y<height; ++y) {
                const auto* pixel = data+stride*y;
                for (unsigned x=0; x<width; ++x, pixel+=4, dest+=4) {
                    const auto inverse = 255 - pixel[3];
                    for (int c=0; c<4; ++c)
                        dest[c] = static_cast<unsigned char>(std::min(255,pixel[c] + (dest[c]*inverse+127)/255));
                }
            }
        }
    }
    return out;
}
}
