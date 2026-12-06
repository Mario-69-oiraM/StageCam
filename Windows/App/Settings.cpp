#include "Settings.h"

#include <windows.h>
#include <shlobj.h>

#include <cwchar>
#include <string>

namespace {

// %APPDATA%\StageCam\settings.ini
const std::wstring& SettingsPath() {
    static const std::wstring path = [] {
        PWSTR appData = nullptr;
        std::wstring dir;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData))) {
            dir = std::wstring(appData) + L"\\StageCam";
            CoTaskMemFree(appData);
        } else {
            dir = L".";
        }
        CreateDirectoryW(dir.c_str(), nullptr);
        return dir + L"\\settings.ini";
    }();
    return path;
}

constexpr wchar_t kSection[] = L"StageCam";

std::wstring Read(const wchar_t* key, const wchar_t* fallback = L"") {
    wchar_t buffer[2048];
    GetPrivateProfileStringW(kSection, key, fallback, buffer, ARRAYSIZE(buffer), SettingsPath().c_str());
    return buffer;
}

void Write(const wchar_t* key, const std::wstring& value) {
    WritePrivateProfileStringW(kSection, key, value.c_str(), SettingsPath().c_str());
}

double ReadDouble(const wchar_t* key, double fallback, double lo, double hi) {
    const std::wstring s = Read(key);
    if (s.empty()) return fallback;
    wchar_t* end = nullptr;
    const double v = wcstod(s.c_str(), &end);
    if (end == s.c_str()) return fallback;
    return v < lo ? lo : v > hi ? hi : v;
}

int ReadInt(const wchar_t* key, int fallback, int lo, int hi) {
    return static_cast<int>(ReadDouble(key, fallback, lo, hi));
}

std::wstring Num(double v) {
    wchar_t buffer[64];
    swprintf_s(buffer, L"%.4f", v);
    return buffer;
}

}  // namespace

const wchar_t* Label(BackgroundKind kind) {
    switch (kind) {
    case BackgroundKind::Original: return L"Original";
    case BackgroundKind::Blur: return L"Blur";
    case BackgroundKind::Color: return L"Solid color";
    case BackgroundKind::Image: return L"Image";
    case BackgroundKind::Screen: return L"My screen";
    }
    return L"";
}

const wchar_t* Label(PersonStyle style) {
    switch (style) {
    case PersonStyle::Cutout: return L"Cut-out";
    case PersonStyle::Box: return L"Box";
    case PersonStyle::Bubble: return L"Bubble";
    }
    return L"";
}

const wchar_t* Label(SegmentationQuality quality) {
    switch (quality) {
    case SegmentationQuality::Fast: return L"Fast";
    case SegmentationQuality::Balanced: return L"Balanced";
    case SegmentationQuality::Accurate: return L"Accurate";
    }
    return L"";
}

const wchar_t* Label(LayoutPreset preset) {
    switch (preset) {
    case LayoutPreset::Full: return L"Full";
    case LayoutPreset::BottomRight: return L"Corner ↘";
    case LayoutPreset::BottomLeft: return L"Corner ↙";
    case LayoutPreset::RightSide: return L"Right";
    case LayoutPreset::LeftSide: return L"Left";
    }
    return L"";
}

const wchar_t* ShortLabel(LayoutPreset preset) {
    switch (preset) {
    case LayoutPreset::Full: return L"Full";
    case LayoutPreset::BottomRight: return L"↘";
    case LayoutPreset::BottomLeft: return L"↙";
    case LayoutPreset::RightSide: return L"Right";
    case LayoutPreset::LeftSide: return L"Left";
    }
    return L"";
}

double PresetScale(LayoutPreset preset) {
    switch (preset) {
    case LayoutPreset::Full: return 1.0;
    case LayoutPreset::BottomRight:
    case LayoutPreset::BottomLeft: return 0.42;
    case LayoutPreset::RightSide:
    case LayoutPreset::LeftSide: return 0.85;
    }
    return 1.0;
}

Point2 PresetCenter(LayoutPreset preset) {
    switch (preset) {
    case LayoutPreset::Full: return {0.5, 0.5};
    case LayoutPreset::BottomRight: return {0.84, 0.79};
    case LayoutPreset::BottomLeft: return {0.16, 0.79};
    case LayoutPreset::RightSide: return {0.8, 0.575};
    case LayoutPreset::LeftSide: return {0.2, 0.575};
    }
    return {0.5, 0.5};
}

CompositionSettings CompositionSettings::Load() {
    CompositionSettings s;
    s.background = static_cast<BackgroundKind>(ReadInt(L"background", static_cast<int>(s.background), 0, 4));
    s.blurRadius = ReadDouble(L"blurRadius", s.blurRadius, 4, 40);
    s.backgroundColor.r = static_cast<float>(ReadDouble(L"colorR", s.backgroundColor.r, 0, 1));
    s.backgroundColor.g = static_cast<float>(ReadDouble(L"colorG", s.backgroundColor.g, 0, 1));
    s.backgroundColor.b = static_cast<float>(ReadDouble(L"colorB", s.backgroundColor.b, 0, 1));
    s.backgroundImagePath = Read(L"backgroundImagePath");
    s.personStyle = static_cast<PersonStyle>(ReadInt(L"personStyle", static_cast<int>(s.personStyle), 0, 2));
    s.personScale = ReadDouble(L"personScale", s.personScale, 0.12, 1.6);
    s.personCenter.x = ReadDouble(L"personCenterX", s.personCenter.x, -0.2, 1.2);
    s.personCenter.y = ReadDouble(L"personCenterY", s.personCenter.y, -0.2, 1.2);
    s.mirror = ReadInt(L"mirror", s.mirror ? 1 : 0, 0, 1) != 0;
    s.edgeSoftness = ReadDouble(L"edgeSoftness", s.edgeSoftness, 0, 12);
    s.quality = static_cast<SegmentationQuality>(ReadInt(L"quality", static_cast<int>(s.quality), 0, 2));
    return s;
}

void CompositionSettings::Save() const {
    Write(L"background", std::to_wstring(static_cast<int>(background)));
    Write(L"blurRadius", Num(blurRadius));
    Write(L"colorR", Num(backgroundColor.r));
    Write(L"colorG", Num(backgroundColor.g));
    Write(L"colorB", Num(backgroundColor.b));
    Write(L"backgroundImagePath", backgroundImagePath);
    Write(L"personStyle", std::to_wstring(static_cast<int>(personStyle)));
    Write(L"personScale", Num(personScale));
    Write(L"personCenterX", Num(personCenter.x));
    Write(L"personCenterY", Num(personCenter.y));
    Write(L"mirror", mirror ? L"1" : L"0");
    Write(L"edgeSoftness", Num(edgeSoftness));
    Write(L"quality", std::to_wstring(static_cast<int>(quality)));
}

std::wstring LoadPref(const wchar_t* key) { return Read(key); }

void SavePref(const wchar_t* key, const std::wstring& value) { Write(key, value); }
