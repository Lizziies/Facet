#include "Image.hpp"

#include <wincodec.h>

#include <vector>

namespace {

template <class T>
struct Com {
    T* p = nullptr;
    ~Com() {
        if (p) p->Release();
    }
    T** put() { return &p; }
    T* operator->() const { return p; }
};

bool decode(IWICImagingFactory* wic, IWICBitmapDecoder* decoder, std::vector<unsigned char>& pixels, UINT& w, UINT& h) {
    Com<IWICBitmapFrameDecode> frame;
    Com<IWICFormatConverter> rgba;
    if (FAILED(decoder->GetFrame(0, frame.put())) || FAILED(wic->CreateFormatConverter(rgba.put()))) return false;
    if (FAILED(rgba->Initialize(frame.p, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) return false;
    if (FAILED(rgba->GetSize(&w, &h)) || !w || !h || w > 8192 || h > 8192) return false;
    pixels.resize(size_t(w) * h * 4);
    return SUCCEEDED(rgba->CopyPixels(nullptr, w * 4, UINT(pixels.size()), pixels.data()));
}

}

Picture loadPicture(ID3D11Device* device, const std::filesystem::path& file, int resource) {
    Picture pic;
    Com<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(wic.put())))) return pic;

    std::vector<unsigned char> pixels;
    UINT w = 0, h = 0;
    bool ok = false;
    std::error_code ec;
    if (!file.empty() && std::filesystem::exists(file, ec)) {
        Com<IWICBitmapDecoder> decoder;
        ok = SUCCEEDED(wic->CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, decoder.put())) &&
             decode(wic.p, decoder.p, pixels, w, h);
    }
    if (!ok) {
        HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(resource), MAKEINTRESOURCEW(10));
        HGLOBAL g = r ? LoadResource(nullptr, r) : nullptr;
        auto* data = static_cast<BYTE*>(g ? LockResource(g) : nullptr);
        Com<IWICStream> stream;
        Com<IWICBitmapDecoder> decoder;
        ok = data && SUCCEEDED(wic->CreateStream(stream.put())) && SUCCEEDED(stream->InitializeFromMemory(data, SizeofResource(nullptr, r))) &&
             SUCCEEDED(wic->CreateDecoderFromStream(stream.p, nullptr, WICDecodeMetadataCacheOnDemand, decoder.put())) && decode(wic.p, decoder.p, pixels, w, h);
    }
    if (!ok) return pic;

    D3D11_TEXTURE2D_DESC td{};
    td.Width = w;
    td.Height = h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{pixels.data(), w * 4, 0};
    ID3D11Texture2D* tex = nullptr;
    if (FAILED(device->CreateTexture2D(&td, &init, &tex))) return pic;
    device->CreateShaderResourceView(tex, nullptr, &pic.view);
    tex->Release();
    if (pic.view) pic.width = int(w), pic.height = int(h);
    return pic;
}
