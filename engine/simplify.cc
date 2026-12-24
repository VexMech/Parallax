// Fewer triangles for the same shape: joins the two ends of an edge, the least visible change first
// (quadric error metrics, Garland and Heckbert 1997), and small helpers for meshes.
// SPDX-FileCopyrightText: 2026 Parallax contributors
// SPDX-License-Identifier: BSD-3-Clause
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <numeric>
#include <queue>

#include "texture.h"

namespace parallax {

namespace {

// The sum of squared distances to some planes, as a function of the point.
struct Quadric {
    double a[10] = {};  // xx xy xz xw yy yz yw zz zw ww
    void Add(const glm::dvec3& n, double d, double weight) {
        const double p[4] = {n.x, n.y, n.z, d};
        for (int i = 0, k = 0; i < 4; ++i) for (int j = i; j < 4; ++j) a[k++] += weight * p[i] * p[j];
    }
    void Add(const Quadric& q) { for (int i = 0; i < 10; ++i) a[i] += q.a[i]; }
    double At(const glm::dvec3& p) const {
        return a[0] * p.x * p.x + a[4] * p.y * p.y + a[7] * p.z * p.z + a[9] +
               2 * (a[1] * p.x * p.y + a[2] * p.x * p.z + a[3] * p.x + a[5] * p.y * p.z + a[6] * p.y + a[8] * p.z);
    }
    // The point with the least error; false if there is no clear one, as on a plane.
    bool Best(glm::dvec3& p) const {
        const glm::dmat3 m(a[0], a[1], a[2], a[1], a[4], a[5], a[2], a[5], a[7]);
        const double size = a[0] + a[4] + a[7], det = glm::determinant(m);
        if (!(std::fabs(det) > 1e-5 * size * size * size)) return false;
        p = -(glm::inverse(m) * glm::dvec3(a[3], a[6], a[8]));
        return true;
    }
};

struct Collapse {
    double cost;
    uint32_t a, b;
    uint32_t version;  // of both ends together, when this was computed
    bool operator<(const Collapse& o) const { return cost > o.cost; }
};

const double kBorder = 10;      // keeps the borders of the mesh in place
const double kInPlane = 1e-3;   // on flat areas, where nothing else counts, prefers short edges
const size_t kLeast = 4;        // vertices that a piece keeps

}  // namespace

void MakeNormals(Mesh& mesh) {
    mesh.normals.assign(mesh.vertices.size(), glm::vec3(0));
    for (const glm::uvec3& t : mesh.triangles) {
        const glm::vec3 a = mesh.vertices[t.x], n = glm::cross(mesh.vertices[t.y] - a, mesh.vertices[t.z] - a);
        for (int k = 0; k < 3; ++k) mesh.normals[t[k]] += n;
    }
    for (glm::vec3& n : mesh.normals) {
        const float length = glm::length(n);
        n = length > 0 ? n / length : glm::vec3(0, 1, 0);
    }
}

Mesh Weld(const std::vector<glm::vec3>& corners, const std::vector<glm::vec3>& normals) {
    struct Hash {
        size_t operator()(const glm::vec3& v) const {
            uint32_t bits[3];
            std::memcpy(bits, &v, sizeof(bits));
            return (size_t)(bits[0] * 73856093ull ^ bits[1] * 19349663ull ^ bits[2] * 83492791ull);
        }
    };
    Mesh mesh;
    std::unordered_map<glm::vec3, uint32_t, Hash> known;
    const auto vertex = [&](const glm::vec3& v) {
        const auto it = known.emplace(v + 0.0f, (uint32_t)mesh.vertices.size());  // + 0: -0 and 0 are the same place
        if (it.second) mesh.vertices.push_back(v);
        return it.first->second;
    };
    for (size_t i = 0; i + 2 < corners.size(); i += 3) {
        const glm::vec3 a = corners[i], b = corners[i + 1], c = corners[i + 2];
        const float area = glm::length(glm::cross(b - a, c - a));
        if (!(area > 0) || !std::isfinite(area)) continue;
        mesh.triangles.emplace_back(vertex(a), vertex(b), vertex(c));
    }
    MakeNormals(mesh);
    if (normals.size() != corners.size()) return mesh;
    std::vector<glm::vec3> sum(mesh.vertices.size(), glm::vec3(0));
    for (size_t i = 0; i < corners.size(); ++i) {
        const auto it = known.find(corners[i] + 0.0f);
        if (it != known.end()) sum[it->second] += normals[i];
    }
    for (size_t i = 0; i < sum.size(); ++i) {
        const float length = glm::length(sum[i]);
        if (length > 0 && std::isfinite(length)) mesh.normals[i] = sum[i] / length;
    }
    return mesh;
}

Mesh Simplify(const Mesh& mesh, float factor, float longest) {
    std::vector<glm::dvec3> at(mesh.vertices.begin(), mesh.vertices.end());
    std::vector<glm::uvec3> triangles = mesh.triangles;
    std::vector<std::vector<uint32_t>> around(at.size());  // triangles of each vertex
    std::vector<Quadric> error(at.size());
    std::vector<uint32_t> version(at.size(), 0);
    std::vector<char> alive(triangles.size(), 1);
    std::vector<std::pair<uint64_t, uint32_t>> edges;      // (both ends, triangle)
    const auto normal = [&](const glm::uvec3& t) { return glm::cross(at[t.y] - at[t.x], at[t.z] - at[t.x]); };
    for (uint32_t i = 0; i < triangles.size(); ++i) {
        const glm::uvec3 t = triangles[i];
        glm::dvec3 n = normal(t);
        const double length = glm::length(n);
        if (length > 0) n /= length;
        for (int k = 0; k < 3; ++k) {
            around[t[k]].push_back(i);
            error[t[k]].Add(n, -glm::dot(n, at[t.x]), length / 2);
            const uint32_t a = t[k], b = t[(k + 1) % 3];
            edges.emplace_back((uint64_t)std::min(a, b) << 32 | std::max(a, b), i);
        }
    }
    std::sort(edges.begin(), edges.end());

    // Loose pieces too small for so many fewer vertices are counted one by one: together they would use up what the rest may keep.
    std::vector<uint32_t> piece(at.size());  // of each vertex: another vertex of it, in the end always the same one
    std::iota(piece.begin(), piece.end(), 0);
    const auto piece_of = [&](uint32_t v) {
        while (piece[v] != v) v = piece[v] = piece[piece[v]];
        return v;
    };
    for (const auto& edge : edges) piece[piece_of((uint32_t)(edge.first >> 32))] = piece_of((uint32_t)edge.first);
    std::vector<size_t> count(at.size(), 0);  // vertices of each piece
    for (uint32_t v = 0; v < at.size(); ++v) count[piece_of(v)] += !around[v].empty();
    const auto small = [&](size_t vertices) { return vertices < kLeast * std::max(factor, 1.0f); };
    size_t rest = 0;                          // vertices of all other pieces together
    for (size_t& c : count) if (!small(c)) rest += c, c = 0;
    const size_t wanted = std::max(kLeast, (size_t)(rest / std::max(factor, 1.0f)));

    std::priority_queue<Collapse> queue;
    const auto target = [&](uint32_t a, uint32_t b, double& cost) {
        Quadric q = error[a];
        q.Add(error[b]);
        const glm::dvec3 middle = (at[a] + at[b]) * 0.5;
        const double length2 = glm::dot(at[a] - at[b], at[a] - at[b]);
        glm::dvec3 best = middle, p;
        cost = q.At(middle);
        for (const glm::dvec3& end : {at[a], at[b]}) if (q.At(end) < cost * 0.999) cost = q.At(best = end);
        if (q.Best(p) && glm::dot(p - middle, p - middle) < 4 * length2 && q.At(p) < cost) cost = q.At(best = p);
        cost = std::max(cost, 0.0) + kInPlane * length2 * length2;
        return best;
    };
    const auto offer = [&](uint32_t a, uint32_t b) {
        double cost;
        target(a, b, cost);
        queue.push({cost, a, b, version[a] + version[b]});
    };
    for (size_t i = 0, j; i < edges.size(); i = j) {
        for (j = i; j < edges.size() && edges[j].first == edges[i].first;) ++j;
        if (j - i != 1) continue;
        const uint32_t a = (uint32_t)(edges[i].first >> 32), b = (uint32_t)edges[i].first;
        const glm::dvec3 along = at[b] - at[a];
        glm::dvec3 side = glm::cross(along, normal(triangles[edges[i].second]));
        const double length = glm::length(side);
        if (!(length > 0)) continue;
        side /= length;
        for (uint32_t v : {a, b}) error[v].Add(side, -glm::dot(side, at[a]), kBorder * glm::dot(along, along));
    }
    for (size_t i = 0; i < edges.size(); ++i)
        if (i == 0 || edges[i].first != edges[i - 1].first) offer((uint32_t)(edges[i].first >> 32), (uint32_t)edges[i].first);
    std::vector<std::pair<uint64_t, uint32_t>>().swap(edges);

    std::vector<uint32_t> near_a, near_b, common;
    const auto neighbours = [&](uint32_t v, std::vector<uint32_t>& list) {
        list.clear();
        for (uint32_t i : around[v]) for (int k = 0; k < 3; ++k) if (triangles[i][k] != v) list.push_back(triangles[i][k]);
        std::sort(list.begin(), list.end());
        list.erase(std::unique(list.begin(), list.end()), list.end());
    };
    while (!queue.empty()) {
        const Collapse c = queue.top();
        queue.pop();
        size_t& own = count[piece_of(c.a)];
        const bool loose = own > 0;
        if (loose ? own <= kLeast : rest <= wanted) continue;
        if (around[c.a].empty() || around[c.b].empty() || version[c.a] + version[c.b] != c.version) continue;
        // the ends may only share the vertices of the triangles that disappear, or the surface would touch itself
        size_t shared = 0;
        for (uint32_t i : around[c.a]) for (int k = 0; k < 3; ++k) shared += triangles[i][k] == c.b;
        neighbours(c.a, near_a);
        neighbours(c.b, near_b);
        common.clear();
        std::set_intersection(near_a.begin(), near_a.end(), near_b.begin(), near_b.end(), std::back_inserter(common));
        if (common.size() != shared || shared == 0 || shared > 2) continue;
        if (shared == 1 && near_a.size() == 2 && near_b.size() == 2 && around[common[0]].size() == 1) continue;  // the last triangle of a piece
        // nor may two borders be joined across the surface (a vertex on a border has one neighbour more than triangles)
        if (shared == 2 && near_a.size() != around[c.a].size() && near_b.size() != around[c.b].size()) continue;
        double cost;
        const glm::dvec3 p = target(c.a, c.b, cost);
        bool flips = false;
        for (const std::vector<uint32_t>* list : {&near_a, &near_b})
            for (uint32_t v : *list) flips = flips || (v != c.a && v != c.b && glm::distance(at[v], p) > longest);
        if (flips) continue;
        for (uint32_t v : {c.a, c.b})
            for (uint32_t i : around[v]) {
                const glm::uvec3 t = triangles[i];
                if ((t.x == c.a || t.y == c.a || t.z == c.a) && (t.x == c.b || t.y == c.b || t.z == c.b)) continue;
                glm::dvec3 corner[3];
                for (int k = 0; k < 3; ++k) corner[k] = t[k] == v ? p : at[t[k]];
                const glm::dvec3 before = normal(t), after = glm::cross(corner[1] - corner[0], corner[2] - corner[0]);
                flips = flips || glm::dot(before, after) <= 0.2 * glm::length(before) * glm::length(after);
            }
        if (flips) continue;

        at[c.a] = p;
        error[c.a].Add(error[c.b]);
        for (uint32_t i : around[c.b]) {
            glm::uvec3& t = triangles[i];
            if (t.x == c.a || t.y == c.a || t.z == c.a) {
                alive[i] = 0;
                for (int k = 0; k < 3; ++k) {
                    if (t[k] == c.b) continue;
                    std::vector<uint32_t>& list = around[t[k]];
                    list.erase(std::find(list.begin(), list.end(), i));
                }
            } else {
                for (int k = 0; k < 3; ++k) if (t[k] == c.b) t[k] = c.a;
                around[c.a].push_back(i);
            }
        }
        std::vector<uint32_t>().swap(around[c.b]);
        --(loose ? own : rest);
        neighbours(c.a, near_a);
        // only the edges of this vertex have a new cost; its version makes the old entries invalid
        ++version[c.a];
        for (uint32_t v : near_a) offer(c.a, v);
    }

    Mesh out;
    std::vector<uint32_t> index(at.size(), UINT32_MAX);
    for (size_t i = 0; i < triangles.size(); ++i) {
        if (!alive[i]) continue;
        glm::uvec3 t = triangles[i];
        for (int k = 0; k < 3; ++k) {
            if (index[t[k]] == UINT32_MAX) {
                index[t[k]] = (uint32_t)out.vertices.size();
                out.vertices.push_back(glm::vec3(at[t[k]]));
            }
            t[k] = index[t[k]];
        }
        out.triangles.push_back(t);
    }
    MakeNormals(out);
    return out;
}

}  // namespace parallax
