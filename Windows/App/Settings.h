#pragma once

#include <string>

enum class BackgroundKind { Original, Blur, Color, Image, Screen };
enum class PersonStyle { Cutout, Box, Bubble };
enum class SegmentationQuality { Fast, Balanced, Accurate };

inline constexpr BackgroundKind kAllBackgrounds[] = {BackgroundKind::Original, BackgroundKind::Blur,
                                                     BackgroundKind::Color, BackgroundKind::Image,
                                                     BackgroundKind::Screen};
const wchar_t* Label(BackgroundKind kind);
const wchar_t* Label(PersonStyle style);
const wchar_t* Label(SegmentationQuality quality);

struct Rgb {
    float r = 0.12f, g = 0.14f, b = 0.18f;
    bool operator==(const Rgb&) const = default;
};

struct Point2 {
    double x = 0.5, y = 0.5;
    bool operator==(const Point2&) const = default;
};

struct CompositionSettings {
    BackgroundKind background = BackgroundKind::Blur;
    double blurRadius = 18;  // 4…40
    Rgb backgroundColor;
    std::wstring backgroundImagePath;

    PersonStyle personStyle = PersonStyle::Cutout;
    double personScale = 1.0;  // height of your video relative to the output height (1.0 = full height)
    Point2 personCenter;       // normalised 0…1, origin at the top-left
    bool mirror = false;
    double edgeSoftness = 3;  // 0…12
    SegmentationQuality quality = SegmentationQuality::Balanced;

    bool operator==(const CompositionSettings&) const = default;

    static CompositionSettings Load();
    void Save() const;
};

// One-click positions for your video.
enum class LayoutPreset { Full, BottomRight, BottomLeft, RightSide, LeftSide };
inline constexpr LayoutPreset kAllPresets[] = {LayoutPreset::Full, LayoutPreset::BottomRight, LayoutPreset::BottomLeft,
                                               LayoutPreset::RightSide, LayoutPreset::LeftSide};
const wchar_t* Label(LayoutPreset preset);
const wchar_t* ShortLabel(LayoutPreset preset);
double PresetScale(LayoutPreset preset);
Point2 PresetCenter(LayoutPreset preset);

// Other remembered choices, stored next to the composition settings.
std::wstring LoadPref(const wchar_t* key);
void SavePref(const wchar_t* key, const std::wstring& value);
