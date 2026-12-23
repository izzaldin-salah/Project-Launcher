#include "icon_codec.hpp"
#include <windows.h>
#include <wincodec.h>
#include <slint.h>
#include <algorithm>
#include <fstream>
#include <cmath>

namespace {
template<class T> class Com {
    T* value = nullptr;
public:
    ~Com() { if (value) value->Release(); }
    T** put() { return &value; }
    T* get() const { return value; }
    T* operator->() const { return value; }
};
struct Apartment {
    HRESULT initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~Apartment() { if (SUCCEEDED(initialized)) CoUninitialize(); }
};
bool factory(Com<IWICImagingFactory>& result) {
    return SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
        IID_IWICImagingFactory, reinterpret_cast<void**>(result.put())));
}
std::pair<unsigned, unsigned> fit(unsigned width, unsigned height) {
    const auto factor = std::min(1.0, 96.0 / std::max(width, height));
    return {std::max(1u, unsigned(width * factor)), std::max(1u, unsigned(height * factor))};
}
bool standalone_svg(const std::string& data) {
    auto text = data;
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return std::tolower(c); });
    if (text.find("<!doctype") != std::string::npos || text.find("<!entity") != std::string::npos
        || text.find("<script") != std::string::npos || text.find("<foreignobject") != std::string::npos) return false;
    for (size_t position = 0; (position = text.find("href", position)) != std::string::npos; position += 4) {
        auto start = text.find('=', position + 4);
        if (start == std::string::npos) return false;
        start = text.find_first_not_of(" \t\r\n", start + 1);
        if (start == std::string::npos || (text[start] != '\'' && text[start] != '\"') ||
            start + 1 >= text.size() || text[start + 1] != '#') return false;
    }
    for (size_t position = 0; (position = text.find("url(", position)) != std::string::npos; position += 4) {
        const auto start = text.find_first_not_of(" \t\r\n'\"", position + 4);
        if (start == std::string::npos || text[start] != '#') return false;
    }
    return true;
}
}
IconResult IconCodec::decode(const std::filesystem::path& path) {
    IconResult result;
    auto fail = [&](const char* error) { result.error = error; return result; };
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec || !size || size > 8 * 1024 * 1024) return fail("Choose a local icon file smaller than 8 MB.");
    auto extension = path.extension().wstring();
    std::transform(extension.begin(), extension.end(), extension.begin(), [](wchar_t c) { return std::towlower(c); });
    auto pixels = std::make_shared<IconPixels>();
    if (extension == L".svg") {
        if (size > 2 * 1024 * 1024) return fail("Choose an SVG smaller than 2 MB.");
        std::ifstream stream(path, std::ios::binary);
        const std::string data((std::istreambuf_iterator<char>(stream)), {});
        if (!standalone_svg(data)) return fail("Choose a standalone SVG without external images, scripts or fonts.");
        // These Slint objects stay on this decoding thread. Only owned RGBA
        // bytes leave it; no Image or shared Slint object crosses threads.
        const auto image = slint::Image::load_from_data(std::span(reinterpret_cast<const uint8_t*>(data.data()), data.size()), "svg");
        const auto dimensions = image.size();
        if (!dimensions.width || !dimensions.height || dimensions.width > 4096 || dimensions.height > 4096
            || uint64_t(dimensions.width) * dimensions.height > 16 * 1024 * 1024) return fail("Invalid SVG dimensions (maximum 4096 px).");
        const auto buffer = image.to_rgba8();
        if (!buffer) return fail("This SVG could not be rasterized.");
        std::tie(pixels->width, pixels->height) = fit(dimensions.width, dimensions.height);
        pixels->rgba.resize(pixels->width * pixels->height * 4);
        for (unsigned y = 0; y < pixels->height; ++y) for (unsigned x = 0; x < pixels->width; ++x) {
            const float sx = (x + 0.5f) * dimensions.width / pixels->width - 0.5f;
            const float sy = (y + 0.5f) * dimensions.height / pixels->height - 0.5f;
            const unsigned x0 = std::clamp(int(std::floor(sx)), 0, int(dimensions.width) - 1);
            const unsigned y0 = std::clamp(int(std::floor(sy)), 0, int(dimensions.height) - 1);
            const unsigned x1 = std::min(x0 + 1, dimensions.width - 1), y1 = std::min(y0 + 1, dimensions.height - 1);
            const float fx = std::clamp(sx - x0, 0.f, 1.f), fy = std::clamp(sy - y0, 0.f, 1.f);
            const auto* bytes = reinterpret_cast<const uint8_t*>(buffer->begin());
            for (unsigned channel = 0; channel < 4; ++channel) {
                const float top = bytes[(y0 * dimensions.width + x0) * 4 + channel] * (1 - fx) + bytes[(y0 * dimensions.width + x1) * 4 + channel] * fx;
                const float bottom = bytes[(y1 * dimensions.width + x0) * 4 + channel] * (1 - fx) + bytes[(y1 * dimensions.width + x1) * 4 + channel] * fx;
                pixels->rgba[(y * pixels->width + x) * 4 + channel] = static_cast<uint8_t>(top * (1 - fy) + bottom * fy);
            }
        }
    } else {
        if (extension != L".png" && extension != L".jpg" && extension != L".jpeg" && extension != L".ico") {
            return fail("Choose a PNG, JPG, ICO or SVG icon.");
        }
        Apartment apartment;
        Com<IWICImagingFactory> imaging;
        Com<IWICBitmapDecoder> decoder;
        Com<IWICBitmapFrameDecode> frame;
        Com<IWICBitmapScaler> scaler;
        Com<IWICFormatConverter> converter;
        if (!factory(imaging) || FAILED(imaging->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
            WICDecodeMetadataCacheOnDemand, decoder.put()))) return fail("The image file could not be decoded.");
        UINT frame_count = 0;
        if (FAILED(decoder->GetFrameCount(&frame_count)) || frame_count == 0) return fail("The image file could not be decoded.");
        UINT best_index = 0;
        uint64_t best_area = 0;
        for (UINT idx = 0; idx < frame_count; ++idx) {
            Com<IWICBitmapFrameDecode> cand;
            UINT cw = 0, ch = 0;
            if (SUCCEEDED(decoder->GetFrame(idx, cand.put())) && SUCCEEDED(cand->GetSize(&cw, &ch)) && cw > 0 && ch > 0) {
                const uint64_t area = uint64_t(cw) * ch;
                if (area > best_area) { best_area = area; best_index = idx; }
            }
        }
        if (FAILED(decoder->GetFrame(best_index, frame.put()))) return fail("The image file could not be decoded.");
        UINT width = 0, height = 0;
        if (FAILED(frame->GetSize(&width, &height)) || !width || !height || width > 8192 || height > 8192
            || uint64_t(width) * height > 16 * 1024 * 1024) return fail("Choose an image up to 16 megapixels.");
        std::tie(pixels->width, pixels->height) = fit(width, height);
        pixels->rgba.resize(pixels->width * pixels->height * 4);
        if (FAILED(imaging->CreateBitmapScaler(scaler.put())) || FAILED(scaler->Initialize(frame.get(), pixels->width,
            pixels->height, WICBitmapInterpolationModeFant)) || FAILED(imaging->CreateFormatConverter(converter.put()))
            || FAILED(converter->Initialize(scaler.get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone,
                nullptr, 0, WICBitmapPaletteTypeCustom)) || FAILED(converter->CopyPixels(nullptr, pixels->width * 4,
                    static_cast<UINT>(pixels->rgba.size()), pixels->rgba.data()))) return fail("The image could not be resized.");
    }
    result.pixels = pixels; return result;
}
bool IconCodec::save_png(const std::filesystem::path& path, const IconPixels& pixels) {
    Apartment apartment;
    Com<IWICImagingFactory> imaging;
    Com<IWICStream> stream;
    Com<IWICBitmapEncoder> encoder;
    Com<IWICBitmapFrameEncode> frame;
    Com<IPropertyBag2> properties;
    auto format = GUID_WICPixelFormat32bppBGRA;
    auto bgra = pixels.rgba;
    for (size_t i = 0; i + 3 < bgra.size(); i += 4) std::swap(bgra[i], bgra[i + 2]);
    return factory(imaging) && SUCCEEDED(imaging->CreateStream(stream.put()))
        && SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))
        && SUCCEEDED(imaging->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.put()))
        && SUCCEEDED(encoder->Initialize(stream.get(), WICBitmapEncoderNoCache))
        && SUCCEEDED(encoder->CreateNewFrame(frame.put(), properties.put()))
        && SUCCEEDED(frame->Initialize(properties.get())) && SUCCEEDED(frame->SetSize(pixels.width, pixels.height))
        && SUCCEEDED(frame->SetPixelFormat(&format)) && IsEqualGUID(format, GUID_WICPixelFormat32bppBGRA)
        && SUCCEEDED(frame->WritePixels(pixels.height, pixels.width * 4, static_cast<UINT>(pixels.rgba.size()),
            bgra.data())) && SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
}
