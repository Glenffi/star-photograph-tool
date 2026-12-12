#include "PreviewToneMapper.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>

namespace {

bool validPixelCount(int width, int height, size_t channels, size_t size) {
    if (width <= 0 || height <= 0 || channels == 0) return false;
    const size_t w = static_cast<size_t>(width);
    const size_t h = static_cast<size_t>(height);
    if (w > std::numeric_limits<size_t>::max() / h) return false;
    const size_t pixels = w * h;
    return pixels <= std::numeric_limits<size_t>::max() / channels
        && pixels * channels == size;
}

std::pair<uint16_t, uint16_t> displayRange(std::vector<uint16_t>& samples) {
    if (samples.empty()) return {0, 65535};

    const size_t blackIndex = samples.size() / 100;       // 1st percentile
    const size_t whiteIndex = samples.size() * 995 / 1000; // 99.5th percentile
    std::nth_element(samples.begin(), samples.begin() + blackIndex, samples.end());
    uint16_t black = samples[blackIndex];
    std::nth_element(samples.begin(), samples.begin() + whiteIndex, samples.end());
    uint16_t white = samples[whiteIndex];

    if (white <= black) {
        const auto range = std::minmax_element(samples.begin(), samples.end());
        white = *range.second;
        if (white <= black) {
            if (black == 65535) --black;
            else white = black + 1;
        }
    }
    return {black, white};
}

template <typename SampleFn>
std::vector<uint16_t> collectSamples(size_t pixelCount, SampleFn sample) {
    constexpr size_t maxSamples = 65536;
    const size_t step = std::max<size_t>(1, (pixelCount - 1) / maxSamples + 1);
    std::vector<uint16_t> samples;
    samples.reserve(std::min(pixelCount, maxSamples + 1));
    for (size_t i = 0; i < pixelCount; i += step) samples.push_back(sample(i));
    return samples;
}

template <size_t channels, typename SamplePixel>
PreviewImage8 render16(const std::vector<uint16_t>& data, int width, int height,
                       const PreviewToneMapper::TransferTable& table,
                       int maxLongSide, SamplePixel samplePixel) {
    PreviewImage8 result;
    if (!validPixelCount(width, height, channels, data.size())) {
        return result;
    }
    const auto [previewWidth, previewHeight] =
        PreviewToneMapper::previewDimensions(width, height, maxLongSide);
    result.width = previewWidth;
    result.height = previewHeight;
    result.rgb.resize(static_cast<size_t>(result.width) * result.height * 3);

    for (int y = 0; y < result.height; ++y) {
        const int sourceY = samplePixel(y, height, result.height);
        for (int x = 0; x < result.width; ++x) {
            const int sourceX = samplePixel(x, width, result.width);
            const size_t source =
                (static_cast<size_t>(sourceY) * width + sourceX) * channels;
            const size_t target =
                (static_cast<size_t>(y) * result.width + x) * 3;
            result.rgb[target] = table[data[source]];
            if constexpr (channels == 3) {
                result.rgb[target + 1] = table[data[source + 1]];
                result.rgb[target + 2] = table[data[source + 2]];
            } else {
                result.rgb[target + 1] = result.rgb[target];
                result.rgb[target + 2] = result.rgb[target];
            }
        }
    }
    return result;
}

int sourcePixelAtEdge(int previewPixel, int sourceLength, int previewLength) {
    return static_cast<int>(
        static_cast<int64_t>(previewPixel) * sourceLength / previewLength);
}

} // namespace

std::pair<int, int> PreviewToneMapper::previewDimensions(int width, int height,
                                                         int maxLongSide) {
    const int limit = std::max(1, maxLongSide);
    const int longSide = std::max(width, height);
    if (longSide <= limit) return {width, height};

    const double scale = static_cast<double>(limit) / longSide;
    return {std::max(1, static_cast<int>(std::lround(width * scale))),
            std::max(1, static_cast<int>(std::lround(height * scale)))};
}

int PreviewToneMapper::sourcePixelAtCenter(int previewPixel, int sourceLength,
                                            int previewLength) {
    return static_cast<int>(
        (static_cast<int64_t>(previewPixel) * 2 + 1) * sourceLength /
        (static_cast<int64_t>(previewLength) * 2));
}

const PreviewToneMapper::TransferTable& PreviewToneMapper::linearToSrgb8Table() {
    static const TransferTable table = [] {
        TransferTable values{};
        for (size_t value = 0; value < values.size(); ++value) {
            const float linear = static_cast<float>(value) / 65535.0f;
            const float srgb = linear <= 0.0031308f
                ? linear * 12.92f
                : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
            values[value] = static_cast<uint8_t>(
                std::clamp(static_cast<int>(srgb * 255.0f + 0.5f), 0, 255));
        }
        return values;
    }();
    return table;
}

PreviewToneMapper::TransferTable PreviewToneMapper::scientificStretchTable(
    uint16_t black, uint16_t white) {
    TransferTable table{};
    const double range = std::max(1, static_cast<int>(white) - static_cast<int>(black));
    constexpr double stretch = 8.0;
    const double denominator = std::asinh(stretch);
    for (size_t i = 0; i < table.size(); ++i) {
        const double normalized = std::clamp(
            (static_cast<double>(i) - black) / range, 0.0, 1.0);
        const double mapped = std::asinh(normalized * stretch) / denominator;
        table[i] = static_cast<uint8_t>(std::lround(mapped * 255.0));
    }
    return table;
}

PreviewImage8 PreviewToneMapper::mapSrgb16(const std::vector<uint16_t>& rgb,
                                          int width, int height, int maxLongSide) {
    return mapRgb16WithTransfer(rgb, width, height, linearToSrgb8Table(), maxLongSide);
}

PreviewImage8 PreviewToneMapper::mapSrgbMono16(const std::vector<uint16_t>& data,
                                              int width, int height, int maxLongSide) {
    return render16<1>(data, width, height, linearToSrgb8Table(), maxLongSide,
                       sourcePixelAtCenter);
}

PreviewImage8 PreviewToneMapper::mapRgb16WithTransfer(
    const std::vector<uint16_t>& rgb, int width, int height,
    const TransferTable& table, int maxLongSide) {
    return render16<3>(rgb, width, height, table, maxLongSide, sourcePixelAtCenter);
}

PreviewImage8 PreviewToneMapper::mapMono16(const std::vector<uint16_t>& data,
                                            int width,
                                            int height,
                                            int maxLongSide) {
    if (!validPixelCount(width, height, 1, data.size())) return {};

    const size_t pixelCount = static_cast<size_t>(width) * height;
    auto samples = collectSamples(pixelCount, [&](size_t i) { return data[i]; });
    const auto [black, white] = displayRange(samples);
    auto result = render16<1>(data, width, height, scientificStretchTable(black, white),
                               maxLongSide, sourcePixelAtEdge);
    result.blackPoint = black;
    result.whitePoint = white;
    return result;
}

std::pair<uint16_t, uint16_t> PreviewToneMapper::rgbStretchRange(
    const std::vector<uint16_t>& rgb, int width, int height) {
    if (!validPixelCount(width, height, 3, rgb.size())) return {0, 65535};
    const size_t pixelCount = static_cast<size_t>(width) * height;
    auto samples = collectSamples(pixelCount, [&](size_t i) {
        const size_t base = i * 3;
        const uint32_t luminance = 13933U * rgb[base] + 46871U * rgb[base + 1]
                                 + 4732U * rgb[base + 2];
        return static_cast<uint16_t>(luminance >> 16);
    });
    return displayRange(samples);
}

PreviewImage8 PreviewToneMapper::mapRgb16(const std::vector<uint16_t>& rgb,
                                           int width, int height, int maxLongSide) {
    if (!validPixelCount(width, height, 3, rgb.size())) return {};
    const auto [black, white] = rgbStretchRange(rgb, width, height);
    return mapRgb16WithRange(rgb, width, height, black, white, maxLongSide);
}

PreviewImage8 PreviewToneMapper::mapRgb16WithRange(
    const std::vector<uint16_t>& rgb, int width, int height,
    uint16_t blackPoint, uint16_t whitePoint, int maxLongSide) {
    if (whitePoint <= blackPoint) return {};
    auto result = render16<3>(
        rgb, width, height, scientificStretchTable(blackPoint, whitePoint),
        maxLongSide, sourcePixelAtEdge);
    result.blackPoint = blackPoint;
    result.whitePoint = whitePoint;
    return result;
}
