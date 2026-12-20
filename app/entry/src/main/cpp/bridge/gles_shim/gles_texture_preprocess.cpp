#include "bridge/gles_shim/gles_texture_preprocess.h"

#include <algorithm>
#include <array>
#include <limits>
#include <vector>

#include "bridge/gles_shim/gles_enums.h"

namespace inotia4::bridge::gles_shim {
namespace {

struct NeighborOffset {
    int32_t dx;
    int32_t dy;
    uint32_t spatialWeight;
};

// 8-neighborhood with cardinal weight 2 and diagonal weight 1.
constexpr std::array<NeighborOffset, 8> kNeighbors = {{
    { 0, -1, 2},
    {-1,  0, 2},
    { 1,  0, 2},
    { 0,  1, 2},
    {-1, -1, 1},
    { 1, -1, 1},
    {-1,  1, 1},
    { 1,  1, 1},
}};

struct DilationSample {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
    uint8_t weight = 0;
    bool valid = false;
};

template <typename Fn>
void ForEachNeighborIndex(int32_t x, int32_t y, int32_t width, int32_t height, Fn&& fn) {
    const size_t w = static_cast<size_t>(width);
    for (const auto& nb : kNeighbors) {
        const int32_t nx = x + nb.dx;
        const int32_t ny = y + nb.dy;
        if (nx < 0 || ny < 0 || nx >= width || ny >= height) {
            continue;
        }
        const size_t nIdx = static_cast<size_t>(ny) * w + static_cast<size_t>(nx);
        fn(nIdx, nb.spatialWeight);
    }
}

bool HasValidImageDimensions(int32_t width, int32_t height) {
    if (width <= 0 || height <= 0) {
        return false;
    }
    const uint64_t pixels = static_cast<uint64_t>(width) * static_cast<uint64_t>(height);
    return pixels <= (std::numeric_limits<size_t>::max() / 4ULL);
}

DilationSample ComputeDilationSample(
    const uint8_t* rgba,
    const std::vector<uint8_t>& weightMap,
    int32_t width,
    int32_t height,
    int32_t x,
    int32_t y) {
    uint64_t sumR = 0;
    uint64_t sumG = 0;
    uint64_t sumB = 0;
    uint64_t sumW = 0;
    uint8_t maxA = 0;

    ForEachNeighborIndex(x, y, width, height, [&](size_t nIdx, uint32_t spatialWeight) {
        const uint8_t nw = weightMap[nIdx];
        if (nw == 0) {
            return;
        }
        const uint64_t w = static_cast<uint64_t>(spatialWeight) * static_cast<uint64_t>(nw);
        const size_t pOff = nIdx * 4U;
        sumR += static_cast<uint64_t>(rgba[pOff + 0]) * w;
        sumG += static_cast<uint64_t>(rgba[pOff + 1]) * w;
        sumB += static_cast<uint64_t>(rgba[pOff + 2]) * w;
        sumW += w;
        maxA = std::max(maxA, nw);
    });

    if (sumW == 0) {
        return DilationSample{};
    }
    const uint64_t halfW = sumW / 2ULL;
    // Preserve relative alpha confidence across ring-2 candidates while staying >= 1.
    return DilationSample{
        static_cast<uint8_t>((sumR + halfW) / sumW),
        static_cast<uint8_t>((sumG + halfW) / sumW),
        static_cast<uint8_t>((sumB + halfW) / sumW),
        (maxA > 0) ? maxA : static_cast<uint8_t>(1),
        true,
    };
}

} // namespace

bool ShouldDilateStaticRgbaUpload(
    uint32_t target,
    int32_t level,
    int32_t xoffset,
    int32_t yoffset,
    int32_t width,
    int32_t height,
    uint32_t format,
    uint32_t type,
    const void* pixels,
    uint32_t priorSubImageUpdateCount,
    int32_t maxTextureSize) {
    if (pixels == nullptr ||
        target != gl_const::kTexture2D ||
        level != 0 ||
        xoffset != 0 ||
        yoffset != 0 ||
        priorSubImageUpdateCount != 0 ||
        format != gl_const::kRgba ||
        type != gl_const::kUnsignedByte) {
        return false;
    }
    const int32_t sizeCap = (maxTextureSize > 0)
        ? std::min(maxTextureSize, kMaxPreprocessTextureSize)
        : kMaxPreprocessTextureSize;
    if (width <= 1 || height <= 1 || width > sizeCap || height > sizeCap) {
        return false;
    }
    return HasValidImageDimensions(width, height);
}

bool HasDilatableTransparentEdge(
    const uint8_t* rgba,
    int32_t width,
    int32_t height) {
    if (rgba == nullptr || !HasValidImageDimensions(width, height)) {
        return false;
    }
    const size_t w = static_cast<size_t>(width);
    const size_t h = static_cast<size_t>(height);

    for (size_t y = 0; y < h; ++y) {
        const size_t rowBase = y * w;
        for (size_t x = 0; x < w; ++x) {
            const size_t idx = rowBase + x;
            if (rgba[idx * 4U + 3U] != 0) {
                continue;
            }
            bool hasOpaqueNeighbor = false;
            ForEachNeighborIndex(
                static_cast<int32_t>(x),
                static_cast<int32_t>(y),
                width,
                height,
                [&](size_t nIdx, uint32_t /*spatialWeight*/) {
                    if (rgba[nIdx * 4U + 3U] != 0) {
                        hasOpaqueNeighbor = true;
                    }
                });
            if (hasOpaqueNeighbor) {
                return true;
            }
        }
    }
    return false;
}

size_t DilateRgbaTransparentEdges(
    uint8_t* rgba,
    int32_t width,
    int32_t height,
    int32_t iterations) {
    if (rgba == nullptr || iterations <= 0 || !HasValidImageDimensions(width, height)) {
        return 0;
    }
    const size_t w = static_cast<size_t>(width);
    const size_t h = static_cast<size_t>(height);
    const size_t pixelCount = w * h;

    std::vector<uint8_t> weightMap(pixelCount, 0);
    bool anyOpaque = false;
    for (size_t i = 0; i < pixelCount; ++i) {
        const uint8_t a = rgba[i * 4U + 3U];
        weightMap[i] = a;
        if (a != 0) {
            anyOpaque = true;
        }
    }
    if (!anyOpaque) {
        return 0;
    }

    // Collect only transparent pixels currently touching at least one visible
    // pixel as the initial BFS frontier so subsequent rings run in O(perimeter).
    std::vector<uint8_t> queued(pixelCount, 0);
    std::vector<size_t> frontier;
    for (size_t y = 0; y < h; ++y) {
        const size_t rowBase = y * w;
        for (size_t x = 0; x < w; ++x) {
            const size_t idx = rowBase + x;
            if (weightMap[idx] != 0) {
                continue;
            }
            bool touchesValid = false;
            ForEachNeighborIndex(
                static_cast<int32_t>(x),
                static_cast<int32_t>(y),
                width,
                height,
                [&](size_t nIdx, uint32_t /*spatialWeight*/) {
                    if (weightMap[nIdx] != 0) {
                        touchesValid = true;
                    }
                });
            if (touchesValid) {
                queued[idx] = 1;
                frontier.push_back(idx);
            }
        }
    }

    if (frontier.empty()) {
        return 0;
    }

    struct PendingWrite {
        size_t idx;
        uint8_t r;
        uint8_t g;
        uint8_t b;
        uint8_t weight;
    };

    size_t totalFilled = 0;
    std::vector<PendingWrite> writes;
    std::vector<size_t> nextFrontier;

    for (int32_t iter = 0; iter < iterations && !frontier.empty(); ++iter) {
        writes.clear();
        writes.reserve(frontier.size());
        nextFrontier.clear();

        // Read strictly from weightMap/rgba snapshot at the start of this ring
        // so scan order never biases averaged colors.
        for (const size_t idx : frontier) {
            const int32_t x = static_cast<int32_t>(idx % w);
            const int32_t y = static_cast<int32_t>(idx / w);
            const DilationSample sample =
                ComputeDilationSample(rgba, weightMap, width, height, x, y);
            if (sample.valid) {
                writes.push_back(PendingWrite{idx, sample.r, sample.g, sample.b, sample.weight});
            }
        }

        if (writes.empty()) {
            break;
        }

        // Commit ring RGB + weights (NEVER touch alpha byte at pOff + 3).
        for (const auto& pw : writes) {
            const size_t pOff = pw.idx * 4U;
            rgba[pOff + 0] = pw.r;
            rgba[pOff + 1] = pw.g;
            rgba[pOff + 2] = pw.b;
            weightMap[pw.idx] = pw.weight;
        }
        totalFilled += writes.size();

        if (iter + 1 < iterations) {
            for (const auto& pw : writes) {
                const int32_t x = static_cast<int32_t>(pw.idx % w);
                const int32_t y = static_cast<int32_t>(pw.idx / w);
                ForEachNeighborIndex(
                    x, y, width, height, [&](size_t nIdx, uint32_t /*spatialWeight*/) {
                        if (weightMap[nIdx] == 0 && queued[nIdx] == 0) {
                            queued[nIdx] = 1;
                            nextFrontier.push_back(nIdx);
                        }
                    });
            }
            frontier.swap(nextFrontier);
        }
    }

    return totalFilled;
}

} // namespace inotia4::bridge::gles_shim
