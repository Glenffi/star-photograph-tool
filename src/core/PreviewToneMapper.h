#pragma once

#include <array>
#include <cstdint>
#include <utility>
#include <vector>

struct PreviewImage8 {
    std::vector<uint8_t> rgb;
    int width = 0;
    int height = 0;
    uint16_t blackPoint = 0;
    uint16_t whitePoint = 65535;
};

// Converts linear 16-bit processing data into a bounded 8-bit display preview.
class PreviewToneMapper {
public:
    using TransferTable = std::array<uint8_t, 65536>;
    static constexpr int kDisplayLongSide = 2400;

    static PreviewImage8 mapSrgb16(const std::vector<uint16_t>& rgb,
                                   int width, int height,
                                   int maxLongSide = kDisplayLongSide);
    static PreviewImage8 mapSrgbMono16(const std::vector<uint16_t>& data,
                                       int width, int height,
                                       int maxLongSide = kDisplayLongSide);

    // Display previews and saved output share the same encoding and sampling.
    static const TransferTable& linearToSrgb8Table();
    static std::pair<int, int> previewDimensions(int width, int height,
                                                 int maxLongSide);
    static int sourcePixelAtCenter(int previewPixel, int sourceLength,
                                    int previewLength);

    static std::pair<uint16_t, uint16_t> rgbStretchRange(
        const std::vector<uint16_t>& rgb, int width, int height);
    static TransferTable scientificStretchTable(uint16_t black, uint16_t white);
    static PreviewImage8 mapRgb16WithTransfer(
        const std::vector<uint16_t>& rgb, int width, int height,
        const TransferTable& table, int maxLongSide = kDisplayLongSide);

    // The analysis paths use an asinh stretch with percentile black and white points.
    static PreviewImage8 mapMono16(const std::vector<uint16_t>& data,
                                   int width,
                                   int height,
                                   int maxLongSide = 4096);

    static PreviewImage8 mapRgb16(const std::vector<uint16_t>& rgb,
                                  int width,
                                  int height,
                                  int maxLongSide = 4096);

    // Uses an explicit display range so related images can be compared under
    // the same transfer curve instead of receiving independent auto-stretches.
    static PreviewImage8 mapRgb16WithRange(const std::vector<uint16_t>& rgb,
                                           int width,
                                           int height,
                                           uint16_t blackPoint,
                                           uint16_t whitePoint,
                                           int maxLongSide = 4096);
};
