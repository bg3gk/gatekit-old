#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace bg3se::projected_clip_surface
{
struct Vertex
{
    float X, Y, Depth;
};

struct Bounds
{
    float MinX, MinY, MaxX, MaxY;
};

struct DepthRange
{
    // Depth increases along the projection direction selected by the caller.
    float Nearest, Farthest;
};

struct Triangle
{
    std::array<Vertex, 3> Vertices;
};

inline constexpr uint32_t MaxGridAxis = 256;
inline constexpr size_t MaxTriangles = 65536;
inline constexpr size_t MaxTileReferences = 2 * 1024 * 1024;

namespace detail
{
inline double Edge(Vertex const& a, Vertex const& b, double x, double y)
{
    return (static_cast<double>(b.X) - a.X) * (y - a.Y)
         - (static_cast<double>(b.Y) - a.Y) * (x - a.X);
}

inline Bounds TriangleBounds(Triangle const& t)
{
    auto const& [a, b, c] = t.Vertices;
    return {(std::min)({a.X, b.X, c.X}), (std::min)({a.Y, b.Y, c.Y}),
            (std::max)({a.X, b.X, c.X}), (std::max)({a.Y, b.Y, c.Y})};
}

inline uint32_t Tile(float x, float low, float high, uint32_t count)
{
    auto relative = (static_cast<double>(x) - low) / (static_cast<double>(high) - low);
    return (std::min)(count - 1, static_cast<uint32_t>(relative * count));
}
}

struct Surface
{
    Bounds Extent{};
    uint32_t Width{}, Height{};
    std::vector<Triangle> Triangles;
    // Row-major cells store a half-open range in TriangleIndices.
    std::vector<uint32_t> TileOffsets;
    std::vector<uint32_t> TriangleIndices;

    std::optional<DepthRange> Query(float x, float y) const
    {
        if (TileOffsets.empty() || !std::isfinite(x) || !std::isfinite(y)
            || x < Extent.MinX || x > Extent.MaxX || y < Extent.MinY || y > Extent.MaxY) return {};
        auto const tx = detail::Tile(x, Extent.MinX, Extent.MaxX, Width);
        auto const ty = detail::Tile(y, Extent.MinY, Extent.MaxY, Height);
        auto const cell = ty * Width + tx;
        std::optional<DepthRange> result;
        for (auto i = TileOffsets[cell]; i < TileOffsets[cell + 1]; ++i) {
            auto const& [a, b, c] = Triangles[TriangleIndices[i]].Vertices;
            auto const ea = detail::Edge(b, c, x, y);
            auto const eb = detail::Edge(c, a, x, y);
            auto const ec = detail::Edge(a, b, x, y);
            if ((ea < 0 || eb < 0 || ec < 0) && (ea > 0 || eb > 0 || ec > 0)) continue;
            auto const area = detail::Edge(a, b, c.X, c.Y);
            auto const depth = static_cast<float>((ea * a.Depth + eb * b.Depth + ec * c.Depth) / area);
            if (!result) result = DepthRange{depth, depth};
            else {
                result->Nearest = (std::min)(result->Nearest, depth);
                result->Farthest = (std::max)(result->Farthest, depth);
            }
        }
        return result;
    }
};

inline std::optional<Surface> Build(std::span<Vertex const> vertices, std::span<uint32_t const> indices,
    uint32_t width, uint32_t height)
{
    if (!width || !height || width > MaxGridAxis || height > MaxGridAxis
        || indices.empty() || indices.size() % 3 || indices.size() / 3 > MaxTriangles) return {};
    Surface result;
    result.Width = width;
    result.Height = height;
    auto const infinity = std::numeric_limits<float>::infinity();
    result.Extent = {infinity, infinity, -infinity, -infinity};
    result.Triangles.reserve(indices.size() / 3);
    for (size_t i = 0; i < indices.size(); i += 3) {
        if (indices[i] >= vertices.size() || indices[i + 1] >= vertices.size() || indices[i + 2] >= vertices.size())
            return {};
        Triangle triangle{{vertices[indices[i]], vertices[indices[i + 1]], vertices[indices[i + 2]]}};
        for (auto const& v : triangle.Vertices)
            if (!std::isfinite(v.X) || !std::isfinite(v.Y) || !std::isfinite(v.Depth)) return {};
        auto const& [a, b, c] = triangle.Vertices;
        if (detail::Edge(a, b, c.X, c.Y) == 0.0) continue;
        auto const bounds = detail::TriangleBounds(triangle);
        auto& extent = result.Extent;
        extent = {(std::min)(extent.MinX, bounds.MinX), (std::min)(extent.MinY, bounds.MinY),
                  (std::max)(extent.MaxX, bounds.MaxX), (std::max)(extent.MaxY, bounds.MaxY)};
        result.Triangles.push_back(triangle);
    }
    if (result.Triangles.empty()) return {};

    auto visitTiles = [&](Triangle const& triangle, auto visit) {
        auto const b = detail::TriangleBounds(triangle);
        auto const x0 = detail::Tile(b.MinX, result.Extent.MinX, result.Extent.MaxX, width);
        auto const x1 = detail::Tile(b.MaxX, result.Extent.MinX, result.Extent.MaxX, width);
        auto const y0 = detail::Tile(b.MinY, result.Extent.MinY, result.Extent.MaxY, height);
        auto const y1 = detail::Tile(b.MaxY, result.Extent.MinY, result.Extent.MaxY, height);
        for (auto y = y0; y <= y1; ++y)
            for (auto x = x0; x <= x1; ++x) visit(y * width + x);
    };

    result.TileOffsets.resize(width * height + 1);
    size_t references = 0;
    for (auto const& triangle : result.Triangles) {
        visitTiles(triangle, [&](uint32_t cell) { ++result.TileOffsets[cell + 1]; ++references; });
        if (references > MaxTileReferences) return {};
    }
    for (size_t i = 1; i < result.TileOffsets.size(); ++i) result.TileOffsets[i] += result.TileOffsets[i - 1];
    auto next = result.TileOffsets;
    result.TriangleIndices.resize(references);
    for (uint32_t i = 0; i < result.Triangles.size(); ++i)
        visitTiles(result.Triangles[i], [&](uint32_t cell) { result.TriangleIndices[next[cell]++] = i; });
    return result;
}

struct SamplePoint
{
    float Nearest{}, Farthest{};
    uint32_t Covered{};
};

// Point-sampled depth for bounded GPU use. Exact silhouettes and depth tests
// use the tile candidates rather than interpolating across uncovered texels.
inline std::vector<SamplePoint> Sample(Surface const& surface, uint32_t width, uint32_t height)
{
    if (!width || !height || width > MaxGridAxis || height > MaxGridAxis) return {};
    std::vector<SamplePoint> grid(width * height);
    for (uint32_t y = 0; y < height; ++y) {
        auto const py = std::lerp(surface.Extent.MinY, surface.Extent.MaxY, (y + .5f) / height);
        for (uint32_t x = 0; x < width; ++x) {
            auto const px = std::lerp(surface.Extent.MinX, surface.Extent.MaxX, (x + .5f) / width);
            if (auto range = surface.Query(px, py)) grid[y * width + x] = {range->Nearest, range->Farthest, 1};
        }
    }
    return grid;
}
}
