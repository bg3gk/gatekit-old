#pragma once

#include <Extender/Client/IMGUI/ProjectedClipSurface.h>
#include <glm/glm.hpp>

namespace bg3se::dx11_projected_clip
{
using Polygon = std::vector<glm::dvec2>;
using Region = std::array<glm::vec4, 4>;

// A zero-padded region is interpreted as the intersection of its four
// half-spaces. Every output region is disjoint in projected XY.
inline constexpr size_t MaxRegions = 32;

struct Cell
{
    Polygon PolygonXY;
    std::optional<glm::dvec3> Depth;
};

inline glm::dvec3 Edge(glm::dvec2 a, glm::dvec2 b)
{
    auto d = b - a;
    return {-d.y, d.x, d.y * a.x - d.x * a.y};
}

inline double Evaluate(glm::dvec3 line, glm::dvec2 p)
{
    return glm::dot(line, glm::dvec3(p, 1.0));
}

inline double OrientedArea(glm::dvec2 a, glm::dvec2 b, glm::dvec2 c)
{
    auto u = b - a;
    auto v = c - a;
    return u.x * v.y - u.y * v.x;
}

inline bool HasArea(Polygon const& polygon, double tolerance)
{
    for (size_t i = 1; i + 1 < polygon.size(); ++i) {
        if (OrientedArea(polygon.front(), polygon[i], polygon[i + 1]) > tolerance) return true;
    }
    return false;
}

inline void Split(Polygon const& polygon, glm::dvec3 line, Polygon& inside, Polygon& outside)
{
    if (polygon.empty()) return;
    auto a = polygon.back();
    auto da = Evaluate(line, a);
    for (auto b : polygon) {
        auto db = Evaluate(line, b);
        if ((da < 0 && db > 0) || (da > 0 && db < 0)) {
            auto p = a + (b - a) * (da / (da - db));
            inside.push_back(p);
            outside.push_back(p);
        }
        if (db >= 0) inside.push_back(b);
        if (db <= 0) outside.push_back(b);
        a = b;
        da = db;
    }
}

inline glm::vec4 VerticalPlane(glm::dvec3 line)
{
    auto length = std::hypot(line.x, line.y);
    return {line.x / length, line.y / length, 0.0, line.z / length};
}

inline std::optional<std::vector<Region>> Partition(projected_clip_surface::Surface const& surface, float bias)
{
    if (surface.Triangles.empty() || surface.Triangles.size() > MaxRegions || !std::isfinite(bias)) return {};
    auto [minX, minY, maxX, maxY] = surface.Extent;
    auto extentArea = (static_cast<double>(maxX) - minX) * (static_cast<double>(maxY) - minY);
    auto roundoffArea = extentArea * (64.0 * std::numeric_limits<double>::epsilon());
    std::vector<Cell> cells{{{{minX, minY}, {maxX, minY}, {maxX, maxY}, {minX, maxY}}, {}}};

    for (auto const& triangle : surface.Triangles) {
        auto [a, b, c] = triangle.Vertices;
        auto points = std::array{glm::dvec2(a.X, a.Y), glm::dvec2(b.X, b.Y), glm::dvec2(c.X, c.Y)};
        auto area = OrientedArea(points[0], points[1], points[2]);
        if (area < 0.0) {
            std::swap(points[1], points[2]);
            std::swap(b, c);
            area = -area;
        }
        if (area == 0.0) continue;
        std::array edges{Edge(points[0], points[1]), Edge(points[1], points[2]), Edge(points[2], points[0])};
        auto depth = (edges[1] * static_cast<double>(a.Depth) + edges[2] * static_cast<double>(b.Depth)
            + edges[0] * static_cast<double>(c.Depth)) / area;

        std::vector<Cell> next;
        auto add = [&](Polygon poly, std::optional<glm::dvec3> z) {
            if (HasArea(poly, roundoffArea)) next.push_back({std::move(poly), z});
        };
        for (auto& cell : cells) {
            // Traverse three disjoint exteriors of the triangle. Only the
            // final intersection can acquire the incoming depth plane.
            auto intersection = cell.PolygonXY;
            std::array<Polygon, 3> exteriors;
            for (size_t i = 0; i < edges.size(); ++i) {
                Polygon in;
                Split(intersection, edges[i], in, exteriors[i]);
                intersection = std::move(in);
            }
            if (!HasArea(intersection, roundoffArea)) {
                next.push_back(std::move(cell));
            } else {
                for (auto& exterior : exteriors) add(std::move(exterior), cell.Depth);
                if (!cell.Depth || depth == *cell.Depth) {
                    add(std::move(intersection), depth);
                } else {
                    Polygon above, below;
                    Split(intersection, depth - *cell.Depth, above, below);
                    add(std::move(above), depth);
                    add(std::move(below), cell.Depth);
                }
            }
            if (next.size() > MaxRegions) return {};
        }
        cells = std::move(next);
    }

    auto left = glm::vec4(1, 0, 0, -minX);
    auto right = glm::vec4(-1, 0, 0, maxX);
    auto below = glm::vec4(0, 1, 0, -minY);
    auto above = glm::vec4(0, -1, 0, maxY);
    std::vector<Region> regions{{-left}, {left, -right}, {left, right, -below}, {left, right, -above}};
    for (auto const& cell : cells) {
        auto const& polygon = cell.PolygonXY;
        auto a = polygon.front();
        for (size_t i = 1; i + 1 < polygon.size(); ++i) {
            auto b = polygon[i];
            auto c = polygon[i + 1];
            auto ab = Edge(a, b);
            if (OrientedArea(a, b, c) <= roundoffArea) continue;
            Region region{VerticalPlane(ab), VerticalPlane(Edge(b, c)), VerticalPlane(Edge(c, a)), {}};
            if (cell.Depth) region[3] = {cell.Depth->x, cell.Depth->y, -1.0, cell.Depth->z + bias};
            for (auto const& plane : region) {
                if (!std::isfinite(plane.x) || !std::isfinite(plane.y) || !std::isfinite(plane.w)) return {};
            }
            regions.push_back(region);
            if (regions.size() > MaxRegions) return {};
        }
    }
    return regions;
}
}
