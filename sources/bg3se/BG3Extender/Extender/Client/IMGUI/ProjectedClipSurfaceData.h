#pragma once

#include <Extender/Client/IMGUI/ProjectedClipSurface.h>
#include <bit>

namespace bg3se::projected_clip_surface
{
using Word = std::array<uint32_t, 4>;

struct PackedSurface
{
    // Tile dimensions, first triangle-reference word, first vertex word.
    Word Layout;
    Bounds Extent;
    std::vector<Word> Data;
};

namespace detail
{
// Bound the fragment shader's floating-point edge tests over the full
// surface. This includes the negative barycentric tolerance at silhouettes.
inline float ConservativeMinimumDepth(Triangle const& triangle, Bounds extent)
{
    auto const& [a, b, c] = triangle.Vertices;
    auto width = static_cast<double>(extent.MaxX) - extent.MinX;
    auto height = static_cast<double>(extent.MaxY) - extent.MinY;
    constexpr auto disabled = -std::numeric_limits<float>::infinity();
    if (!(width >= 1e-25 && width <= 1e25 && height >= 1e-25 && height <= 1e25)) return disabled;
    auto scale = [&](Vertex const& from, Vertex const& to) {
        return std::abs(static_cast<double>(to.X) - from.X) * height
            + std::abs(static_cast<double>(to.Y) - from.Y) * width;
    };
    auto maxTerm = (std::max)({scale(a, b), scale(b, c), scale(c, a)});
    auto area = std::abs(Edge(a, b, c.X, c.Y));
    constexpr auto floatError = static_cast<double>(std::numeric_limits<float>::epsilon());
    auto weightError = 64.0 * floatError * maxTerm / area;
    if (!(maxTerm >= 1e-25 && maxTerm <= 1e25 && weightError < 0.025)) return disabled;

    auto low = static_cast<double>((std::min)({a.Depth, b.Depth, c.Depth}));
    auto high = static_cast<double>((std::max)({a.Depth, b.Depth, c.Depth}));
    auto magnitude = (std::max)({std::abs(low), std::abs(high), 1e-30});
    if (magnitude > 1e25) return disabled;
    auto silhouette = 3.0 * (1e-6 + weightError) * (high - low);
    auto arithmetic = (3.0 * weightError + 16.0 * floatError) * magnitude;
    return std::nextafter(static_cast<float>(low - silhouette - arithmetic), disabled);
}
}

inline std::optional<PackedSurface> Pack(Surface const& surface)
{
    if (surface.TileOffsets.empty()) return {};
    auto tiles = surface.TileOffsets.size() - 1;
    auto references = (surface.TriangleIndices.size() + 3) / 4;
    auto triangles = tiles + references;
    PackedSurface result{
        {surface.Width, surface.Height, static_cast<uint32_t>(tiles), static_cast<uint32_t>(triangles)},
        surface.Extent,
        std::vector<Word>(triangles + 3 * surface.Triangles.size())
    };
    std::vector<float> triangleMinima;
    triangleMinima.reserve(surface.Triangles.size());
    for (auto const& triangle : surface.Triangles)
        triangleMinima.push_back(detail::ConservativeMinimumDepth(triangle, surface.Extent));
    for (size_t tile = 0; tile < tiles; ++tile) {
        auto begin = surface.TileOffsets[tile];
        auto end = surface.TileOffsets[tile + 1];
        auto nearest = std::numeric_limits<float>::infinity();
        for (auto i = begin; i < end; ++i)
            nearest = (std::min)(nearest, triangleMinima[surface.TriangleIndices[i]]);
        result.Data[tile] = {begin, end, std::bit_cast<uint32_t>(nearest), 0};
    }
    for (size_t i = 0; i < surface.TriangleIndices.size(); ++i) {
        result.Data[tiles + i / 4][i % 4] = surface.TriangleIndices[i];
    }
    auto target = triangles;
    for (auto const& triangle : surface.Triangles) {
        for (auto const& v : triangle.Vertices) {
            result.Data[target++] = {std::bit_cast<uint32_t>(v.X), std::bit_cast<uint32_t>(v.Y),
                std::bit_cast<uint32_t>(v.Depth), 0};
        }
    }
    return result;
}
}
