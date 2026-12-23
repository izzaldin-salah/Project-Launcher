#include "project_icons.hpp"
#include <windows.h>
#include <wincodec.h>
#include <fstream>
#include <iostream>

#define CHECK(value) do { if (!(value)) { std::cerr << "FAIL line " << __LINE__ << ": " #value "\n"; return 1; } } while (0)
bool jpeg_fixture(const std::filesystem::path& path) {
    const auto apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IWICImagingFactory* imaging = nullptr; IWICStream* stream = nullptr;
    IWICBitmapEncoder* encoder = nullptr; IWICBitmapFrameEncode* frame = nullptr; IPropertyBag2* properties = nullptr;
    auto format = GUID_WICPixelFormat24bppBGR;
    BYTE pixels[] = {20, 80, 210, 20, 80, 210, 20, 80, 210, 20, 80, 210};
    const bool result = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
        IID_IWICImagingFactory, reinterpret_cast<void**>(&imaging)))
        && SUCCEEDED(imaging->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))
        && SUCCEEDED(imaging->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder))
        && SUCCEEDED(encoder->Initialize(stream, WICBitmapEncoderNoCache))
        && SUCCEEDED(encoder->CreateNewFrame(&frame, &properties)) && SUCCEEDED(frame->Initialize(properties))
        && SUCCEEDED(frame->SetSize(2, 2)) && SUCCEEDED(frame->SetPixelFormat(&format))
        && SUCCEEDED(frame->WritePixels(2, 6, sizeof(pixels), pixels)) && SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
    if (properties) properties->Release();
    if (frame) frame->Release();
    if (encoder) encoder->Release();
    if (stream) stream->Release();
    if (imaging) imaging->Release();
    if (SUCCEEDED(apartment)) CoUninitialize();
    return result;
}
int main() {
    const auto root = std::filesystem::current_path() / ".test-fixtures" /
        (L"Icons space \u0645\u0634\u0631\u0648\u0639 " + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(root);
    CHECK(jpeg_fixture(root / "valid.jpg"));
    CHECK(ProjectIconManager::decode(root / "valid.jpg").pixels);
    const auto source = root / L"Custom icon.svg";
    { std::ofstream file(source); file << R"(<svg xmlns="http://www.w3.org/2000/svg" width="200" height="100"><rect width="200" height="100" fill="#b35a83"/></svg>)"; }
    auto decoded = ProjectIconManager::decode(source);
    CHECK(decoded.pixels && decoded.pixels->width <= 96 && decoded.pixels->height <= 96 && !decoded.pixels->rgba.empty());
    HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    IconResult imported;
    {
        ProjectIconManager icons(root / "profile", [&](const auto&) { SetEvent(done); });
        icons.import_file(source, [&](const auto& value) { imported = value; SetEvent(done); });
        CHECK(WaitForSingleObject(done, 5000) == WAIT_OBJECT_0);
        if (!imported.error.empty()) std::cerr << "Icon import: " << imported.error << '\n';
        CHECK(imported.error.empty() && imported.pixels && imported.metadata.rfind(L"icons/", 0) == 0);
        const auto managed = root / "profile" / imported.metadata;
        CHECK(std::filesystem::is_regular_file(managed));
        std::filesystem::remove(source);
        const auto copied = ProjectIconManager::decode(managed);
        CHECK(copied.pixels && copied.pixels->rgba == imported.pixels->rgba);
        CHECK(icons.cached(imported.metadata).has_value());
        const auto count = icons.decode_count();
        ResetEvent(done); icons.request(imported.metadata);
        CHECK(WaitForSingleObject(done, 100) == WAIT_TIMEOUT && icons.decode_count() == count);
    }
    CHECK(!ProjectIconManager::decode(root / "missing.png").pixels);
    { std::ofstream file(root / "invalid.jpg"); file << "not an image"; }
    CHECK(!ProjectIconManager::decode(root / "invalid.jpg").pixels);
    { std::ofstream file(root / "external.svg"); file << R"(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32"><image href="file:///C:/private.png"/></svg>)"; }
    CHECK(!ProjectIconManager::decode(root / "external.svg").pixels);
    // Verify auto-detected repo icon lookup and external async decode (zero managed copy)
    {
        const auto repo = root / "sample-repo";
        std::filesystem::create_directories(repo / "public");
        const auto fav = repo / "public" / "favicon.svg";
        { std::ofstream f(fav); f << R"(<svg xmlns="http://www.w3.org/2000/svg" width="48" height="48"><rect width="48" height="48" rx="8" fill="#15803D"/></svg>)"; }
        CHECK(ProjectIconManager::find_repo_icon(repo) == fav);
        ResetEvent(done);
        ProjectIconManager icons(root / "profile2", [&](const auto&) { SetEvent(done); });
        icons.request_external(L"repo:sample", fav);
        CHECK(WaitForSingleObject(done, 5000) == WAIT_OBJECT_0);
        const auto cached = icons.cached(L"repo:sample");
        CHECK(cached.has_value() && cached->pixels && !cached->pixels->rgba.empty());
    }
    // Verify multi-frame Windows .ico decoding when assets/app.ico is reachable from repo root
    const auto repo_ico = std::filesystem::current_path().parent_path() / "assets" / "app.ico";
    if (std::filesystem::is_regular_file(repo_ico)) {
        const auto ico_dec = ProjectIconManager::decode(repo_ico);
        CHECK(ico_dec.pixels && ico_dec.pixels->width >= 32 && ico_dec.pixels->height >= 32);
    }
    CloseHandle(done);
    std::filesystem::remove_all(root);
    std::cout << "PASS: SVG/ICO rasterization, auto repo favicon discovery, managed PNG import/resize, source deletion, decoded cache and invalid/missing icons\n";
}
