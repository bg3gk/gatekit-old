#pragma once

#include <algorithm>
#include <cmath>
#include <optional>
#include <span>
#include <vector>
#include <glm/glm.hpp>

namespace bg3se::triangle_mesh_query
{
class Mesh
{
public:
    static constexpr size_t MaxTriangles = 32768;

    struct Range
    {
        float first{1.0f};
        float last{0.0f};
        bool found{false};
    };

    static std::optional<Mesh> Build(std::span<glm::vec3 const> vertices, std::span<uint32_t const> indices)
    {
        if (indices.empty() || indices.size() % 3 != 0 || indices.size() / 3 > MaxTriangles) return {};
        auto finite = [](glm::vec3 const& p) {
            return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
        };
        Mesh mesh;
        mesh.triangles_.reserve(indices.size() / 3);
        for (size_t i = 0; i < indices.size(); i += 3) {
            auto a = indices[i], b = indices[i + 1], c = indices[i + 2];
            if (a >= vertices.size() || b >= vertices.size() || c >= vertices.size()) return {};
            auto const& p = vertices[a];
            auto const& q = vertices[b];
            auto const& r = vertices[c];
            if (!finite(p) || !finite(q) || !finite(r)) return {};
            mesh.triangles_.push_back({p, q, r, p / 3.0f + q / 3.0f + r / 3.0f});
        }
        mesh.BuildNode(0, static_cast<uint32_t>(mesh.triangles_.size()));
        return mesh;
    }

    Range Trace(glm::vec3 const& start, glm::vec3 const& end) const
    {
        auto delta = end - start;
        auto lengthSquared = glm::dot(delta, delta);
        Range range;
        if (std::isfinite(lengthSquared) && lengthSquared > 0.0f) TraceNode(0, start, delta, range);
        return range;
    }

    size_t Bytes() const
    {
        return triangles_.capacity() * sizeof(Triangle) + nodes_.capacity() * sizeof(Node);
    }

private:
    struct Triangle { glm::vec3 a, b, c, centre; };
    struct Node
    {
        glm::vec3 lo, hi;
        uint32_t start, count, right;
    };

    uint32_t BuildNode(uint32_t start, uint32_t end)
    {
        auto index = static_cast<uint32_t>(nodes_.size());
        glm::vec3 lo = triangles_[start].a, hi = lo;
        glm::vec3 centreLo = triangles_[start].centre, centreHi = centreLo;
        for (auto i = start; i < end; ++i) {
            auto const& t = triangles_[i];
            lo = glm::min(lo, glm::min(t.a, glm::min(t.b, t.c)));
            hi = glm::max(hi, glm::max(t.a, glm::max(t.b, t.c)));
            centreLo = glm::min(centreLo, t.centre);
            centreHi = glm::max(centreHi, t.centre);
        }
        nodes_.push_back({lo, hi, start, end - start, 0});
        if (end - start <= 8) return index;

        auto extent = centreHi - centreLo;
        int axis = extent.x >= extent.y ? 0 : 1;
        if (extent.z > extent[axis]) axis = 2;
        auto middle = start + (end - start) / 2;
        std::nth_element(triangles_.begin() + start, triangles_.begin() + middle, triangles_.begin() + end,
            [axis](Triangle const& a, Triangle const& b) { return a.centre[axis] < b.centre[axis]; });
        BuildNode(start, middle);
        auto right = BuildNode(middle, end);
        nodes_[index].right = right;
        nodes_[index].count = 0;
        return index;
    }

    static bool Intersects(Node const& node, glm::vec3 const& start, glm::vec3 const& delta)
    {
        float enter = 0.0f, exit = 1.0f;
        for (int axis = 0; axis < 3; ++axis) {
            constexpr float tolerance = 1e-6f;
            auto lower = node.lo[axis] - tolerance;
            auto upper = node.hi[axis] + tolerance;
            if (delta[axis] == 0.0f) {
                if (start[axis] < lower || start[axis] > upper) return false;
            } else {
                auto a = (lower - start[axis]) / delta[axis];
                auto b = (upper - start[axis]) / delta[axis];
                enter = std::max(enter, std::min(a, b));
                exit = std::min(exit, std::max(a, b));
                if (enter > exit) return false;
            }
        }
        return true;
    }

    static void Intersect(Triangle const& triangle, glm::vec3 const& start, glm::vec3 const& delta, Range& range)
    {
        glm::dvec3 edgeA = glm::dvec3(triangle.b) - glm::dvec3(triangle.a);
        glm::dvec3 edgeB = glm::dvec3(triangle.c) - glm::dvec3(triangle.a);
        glm::dvec3 direction(delta);
        auto cross = glm::cross(direction, edgeB);
        auto det = glm::dot(edgeA, cross);
        if (std::abs(det) <= 1e-12 * glm::length(edgeA) * glm::length(edgeB) * glm::length(direction)) return;
        auto fromTriangle = glm::dvec3(start) - glm::dvec3(triangle.a);
        auto u = glm::dot(fromTriangle, cross) / det;
        auto normal = glm::cross(fromTriangle, edgeA);
        auto v = glm::dot(direction, normal) / det;
        constexpr double tolerance = 1e-6;
        if (u < -tolerance || v < -tolerance || u + v > 1.0 + tolerance) return;
        auto time = glm::dot(edgeB, normal) / det;
        if (time < -tolerance || time > 1.0 + tolerance) return;
        auto fraction = static_cast<float>(std::clamp(time, 0.0, 1.0));
        range.first = std::min(range.first, fraction);
        range.last = std::max(range.last, fraction);
        range.found = true;
    }

    void TraceNode(uint32_t index, glm::vec3 const& start, glm::vec3 const& delta, Range& range) const
    {
        auto const& node = nodes_[index];
        if (!Intersects(node, start, delta)) return;
        if (node.count != 0) {
            for (auto i = node.start; i < node.start + node.count; ++i) Intersect(triangles_[i], start, delta, range);
        } else {
            TraceNode(index + 1, start, delta, range);
            TraceNode(node.right, start, delta, range);
        }
    }

    std::vector<Triangle> triangles_;
    std::vector<Node> nodes_;
};
}
