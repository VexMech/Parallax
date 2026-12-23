// Turning voxels into triangles (marching cubes). Overview: engine.h.
//
// Derived from supereight2's marching_cube_impl.hpp. Rewritten so that each cell edge gives one shared
// vertex (no welding needed) and a block is copied before it is meshed (no lock held meanwhile).
// SPDX-FileCopyrightText: 2016-2019 Emanuele Vespa
// SPDX-FileCopyrightText: 2020-2021 Smart Robotics Lab, Imperial College London, Technical University of Munich
// SPDX-FileCopyrightText: 2020-2021 Nils Funk
// SPDX-FileCopyrightText: 2021 Sotiris Papatheodorou
// SPDX-FileCopyrightText: 2026 Parallax contributors
// SPDX-License-Identifier: BSD-3-Clause
#include <algorithm>
#include <cmath>
#include <numeric>

#include "block.h"
#include "engine.h"
#include "mc_table.h"

namespace parallax {

namespace {
const float kUnseen = 2.0f;  // no real value: those are -1 .. 1

// Cell corners in the order of the triangle table, and its 12 edges as (lower corner, axis).
const int kCorner[8][3] = {{0, 0, 0}, {1, 0, 0}, {1, 0, 1}, {0, 0, 1}, {0, 1, 0}, {1, 1, 0}, {1, 1, 1}, {0, 1, 1}};
const int kEdge[12][4] = {{0, 0, 0, 0}, {1, 0, 0, 2}, {0, 0, 1, 0}, {0, 0, 0, 2}, {0, 1, 0, 0}, {1, 1, 0, 2},
                          {0, 1, 1, 0}, {0, 1, 0, 2}, {0, 0, 0, 1}, {1, 0, 0, 1}, {1, 0, 1, 1}, {0, 0, 1, 1}};
// the three corners next to each corner, as bits
const int kNext[8] = {1 << 1 | 1 << 3 | 1 << 4, 1 << 0 | 1 << 2 | 1 << 5, 1 << 1 | 1 << 3 | 1 << 6, 1 << 0 | 1 << 2 | 1 << 7,
                      1 << 5 | 1 << 7 | 1 << 0, 1 << 4 | 1 << 6 | 1 << 1, 1 << 5 | 1 << 7 | 1 << 2, 1 << 4 | 1 << 6 | 1 << 3};

// A corner that was never seen takes the side (inside or not) of the corners next to it, if all of
// them agree; no triangle then touches an edge of that corner. Typically it lies too deep behind a
// surface seen at an angle. supereight2 leaves a hole there. False: the cell must stay empty.
bool FillUnseen(int& inside, int unseen) {
    for (int i = 0; i < 8; ++i)
        if (unseen >> i & 1 && (inside & kNext[i] & ~unseen)) inside |= 1 << i;
    for (int i = 0; i < 8; ++i) {
        if (!(unseen >> i & 1)) continue;
        if (!(kNext[i] & ~unseen)) return false;  // nothing seen next to it
        if ((inside & kNext[i]) != (inside >> i & 1 ? kNext[i] : 0)) return false;
    }
    return true;
}
}  // namespace

// The voxels needed to mesh one block: its own, one layer after it (cells span to the next voxel) and
// one more on every side for the normals.
struct Engine::Samples {
    static constexpr int kSize = kSide + 3;  // voxels -1 .. kSide + 1
    static constexpr int kStep[3] = {1, kSize, kSize * kSize};
    static int At(int x, int y, int z) { return ((z + 1) * kSize + y + 1) * kSize + x + 1; }
    BlockIndex index;
    float tsdf[kSize * kSize * kSize];  // or kUnseen
    glm::u8vec4 colour[kSize * kSize * kSize];
};

// Fills `out`; false if there is no surface in the block. Needs the lock.
bool Engine::CopySamples(const BlockIndex& index, Samples& out) const {
    if (!Find(index)) return false;
    out.index = index;
    bool inside = false, outside = false;
    for (int bz = -1; bz <= 1; ++bz) for (int by = -1; by <= 1; ++by) for (int bx = -1; bx <= 1; ++bx) {
        const Block* block = Find(index + glm::ivec3(bx, by, bz));
        // the part of this block that falls into voxels -1 .. kSide + 1
        const int x0 = bx < 0 ? kSide - 1 : 0, x1 = bx > 0 ? 2 : kSide;
        const int y0 = by < 0 ? kSide - 1 : 0, y1 = by > 0 ? 2 : kSide;
        const int z0 = bz < 0 ? kSide - 1 : 0, z1 = bz > 0 ? 2 : kSide;
        for (int z = z0; z < z1; ++z) for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) {
            const int to = Samples::At(x + bx * kSide, y + by * kSide, z + bz * kSide);
            const int from = Block::At(x, y, z);
            const float value = block && block->weight[from] > 0 ? block->tsdf[from] : kUnseen;
            out.tsdf[to] = value;
            if (block) out.colour[to] = block->colour[from];
            inside |= value < 0;
            outside |= value >= 0 && value != kUnseen;
        }
    }
    return inside && outside;
}

// edge_ids (optional): for every vertex, a number that names its voxel edge in the whole map.
void Engine::Extract(const Samples& s, float voxel, Mesh& mesh, std::vector<uint64_t>* edge_ids) {
    const int n = Samples::kSize;
    std::vector<int> vertex_on(3 * n * n * n, -1);  // the vertex on each voxel edge, once made

    // slope of the distance field at a voxel, from the neighbours that were seen
    auto gradient = [&](int at) {
        glm::vec3 g;
        for (int axis = 0; axis < 3; ++axis) {
            const float before = s.tsdf[at - Samples::kStep[axis]], after = s.tsdf[at + Samples::kStep[axis]];
            const bool has_before = before != kUnseen, has_after = after != kUnseen;
            const float here = s.tsdf[at];
            g[axis] = ((has_after ? after : here) - (has_before ? before : here)) / std::max(1, has_before + has_after);
        }
        return g;
    };

    auto vertex = [&](int x, int y, int z, int axis) {
        const int a = Samples::At(x, y, z), b = a + Samples::kStep[axis];
        int& id = vertex_on[3 * a + axis];
        if (id >= 0) return id;
        id = (int)mesh.vertices.size();
        // where the distance crosses zero between voxels a and b
        const float t = s.tsdf[a] / (s.tsdf[a] - s.tsdf[b]);
        const glm::ivec3 from = s.index * kSide + glm::ivec3(x, y, z);
        glm::vec3 position(from);
        position[axis] += t;
        mesh.vertices.push_back(position * voxel);

        glm::vec3 normal = gradient(a) * (1 - t) + gradient(b) * t;
        const float length = glm::length(normal);
        if (length > 1e-6f) {
            normal /= length;
        } else {
            normal = glm::vec3(0);
            normal[axis] = s.tsdf[a] < 0 ? 1.0f : -1.0f;
        }
        mesh.normals.push_back(normal);

        const glm::u8vec4 ca = s.colour[a], cb = s.colour[b];
        glm::u8vec4 colour(0);
        if (ca.a && cb.a) colour = glm::u8vec4(glm::vec4(ca) * (1 - t) + glm::vec4(cb) * t + 0.5f);
        else if (ca.a) colour = ca;
        else if (cb.a) colour = cb;
        colour.a = ca.a || cb.a ? 255 : 0;
        mesh.colours.push_back(colour);

        if (edge_ids) {
            const glm::uvec3 u(from + (1 << 19));  // 20 bits per axis: +-7.8 km at 1.5 cm
            edge_ids->push_back(((uint64_t)u.x << 42 | (uint64_t)u.y << 22 | (uint64_t)u.z << 2) | (uint64_t)axis);
        }
        return id;
    };

    for (int z = 0; z < kSide; ++z) for (int y = 0; y < kSide; ++y) for (int x = 0; x < kSide; ++x) {
        int inside = 0, unseen = 0;  // bit i = corner i
        for (int i = 0; i < 8; ++i) {
            const float value = s.tsdf[Samples::At(x + kCorner[i][0], y + kCorner[i][1], z + kCorner[i][2])];
            inside |= (value < 0) << i;
            unseen |= (value == kUnseen) << i;
        }
        if (unseen && !FillUnseen(inside, unseen)) continue;
        for (const int8_t* e = kTriangles[inside]; *e >= 0; e += 3) {
            glm::uvec3 triangle;
            for (int k = 0; k < 3; ++k) {
                const int* edge = kEdge[e[k]];
                triangle[k] = vertex(x + edge[0], y + edge[1], z + edge[2], edge[3]);
            }
            mesh.triangles.push_back(triangle);
        }
    }
}

// Leaves out the pieces with fewer than min_piece_vertices, counted over all these blocks. A piece that
// reaches into a block that is not among them may be part of more, so it stays.
void Engine::DropSmallPieces(std::vector<BlockMesh>& blocks, const std::vector<std::vector<uint64_t>>& edge_ids) const {
    std::vector<uint32_t> start(1, 0);  // number of each block's first vertex
    for (const BlockMesh& b : blocks) start.push_back(start.back() + (uint32_t)b.mesh.vertices.size());
    std::vector<uint32_t> parent(start.back());
    std::iota(parent.begin(), parent.end(), 0);
    auto piece = [&](uint32_t v) {
        while (parent[v] != v) v = parent[v] = parent[parent[v]];
        return v;
    };

    // The blocks that share a vertex: more than one if its voxel edge lies in a side of a block.
    auto sharing = [](uint64_t id, BlockIndex* out) {
        const int axis = (int)(id & 3);
        const glm::ivec3 from = glm::ivec3((int)(id >> 42 & 0xFFFFF), (int)(id >> 22 & 0xFFFFF), (int)(id >> 2 & 0xFFFFF)) - (1 << 19);
        int n = 1;
        for (int k = 0; k < 3; ++k) out[0][k] = (from[k] - (from[k] & (kSide - 1))) / kSide;
        for (int k = 0; k < 3; ++k) {
            if (k == axis || from[k] & (kSide - 1)) continue;
            for (int i = 0; i < n; ++i) { out[n + i] = out[i]; out[n + i][k]--; }
            n *= 2;
        }
        return n;
    };

    BlockIndex at[4];
    std::unordered_map<uint64_t, uint32_t> shared;
    std::vector<char> repeated(parent.size(), 0);  // the same vertex was counted in another block
    for (size_t b = 0; b < blocks.size(); ++b) {
        for (const glm::uvec3& t : blocks[b].mesh.triangles) {
            parent[piece(start[b] + t.y)] = piece(start[b] + t.x);
            parent[piece(start[b] + t.z)] = piece(start[b] + t.x);
        }
        for (size_t v = 0; v < edge_ids[b].size(); ++v) {
            if (sharing(edge_ids[b][v], at) == 1) continue;
            const auto found = shared.emplace(edge_ids[b][v], start[b] + (uint32_t)v);
            if (found.second) continue;
            repeated[start[b] + v] = 1;
            parent[piece(start[b] + (uint32_t)v)] = piece(found.first->second);
        }
    }
    std::vector<int> size(parent.size(), 0);
    for (uint32_t v = 0; v < parent.size(); ++v) size[piece(v)] += !repeated[v];

    std::unordered_set<BlockIndex, BlockHash> here;
    for (const BlockMesh& b : blocks) here.insert(b.block);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& s : shared) {
            const uint32_t p = piece(s.second);
            if (size[p] >= settings_.min_piece_vertices) continue;
            for (int i = sharing(s.first, at) - 1; i >= 0; --i)
                if (!here.count(at[i]) && Find(at[i])) size[p] = settings_.min_piece_vertices;
        }
    }

    for (size_t b = 0; b < blocks.size(); ++b) {
        Mesh& mesh = blocks[b].mesh;
        std::vector<uint32_t> renumber(mesh.vertices.size());
        uint32_t kept = 0;
        for (uint32_t v = 0; v < mesh.vertices.size(); ++v) {
            if (size[piece(start[b] + v)] < settings_.min_piece_vertices) { renumber[v] = UINT32_MAX; continue; }
            mesh.vertices[kept] = mesh.vertices[v];
            mesh.normals[kept] = mesh.normals[v];
            mesh.colours[kept] = mesh.colours[v];
            renumber[v] = kept++;
        }
        if (kept == mesh.vertices.size()) continue;
        mesh.vertices.resize(kept);
        mesh.normals.resize(kept);
        mesh.colours.resize(kept);
        size_t triangles = 0;
        for (const glm::uvec3& t : mesh.triangles)
            if (renumber[t.x] != UINT32_MAX) mesh.triangles[triangles++] = glm::uvec3(renumber[t.x], renumber[t.y], renumber[t.z]);
        mesh.triangles.resize(triangles);
    }
}

std::vector<BlockMesh> Engine::MeshChangedBlocks() {
    std::vector<BlockMesh> result;
    std::vector<Samples> samples;  // of the blocks with a surface
    std::vector<size_t> owner;     // whose they are in `result`
    {
        // all copied at once, or a frame fused halfway would leave gaps between blocks
        std::lock_guard<std::mutex> lock(mutex_);
        result.reserve(changed_.size());
        samples.reserve(changed_.size());
        for (const BlockIndex& index : changed_) {
            samples.emplace_back();
            if (CopySamples(index, samples.back())) owner.push_back(result.size());
            else samples.pop_back();
            result.push_back({index, Mesh()});
        }
        changed_.clear();
    }
    const bool filter = settings_.min_piece_vertices > 1;
    std::vector<std::vector<uint64_t>> edge_ids(filter ? result.size() : 0);
    for (size_t i = 0; i < samples.size(); ++i)
        Extract(samples[i], settings_.voxel, result[owner[i]].mesh, filter ? &edge_ids[owner[i]] : nullptr);
    if (filter) DropSmallPieces(result, edge_ids);
    return result;
}

Mesh Engine::FullMesh(float min_piece_area) const {
    std::vector<BlockIndex> indices;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& entry : blocks_) indices.push_back(entry.first);
    }
    // fixed order: the same map always gives the same mesh
    std::sort(indices.begin(), indices.end(), [](const BlockIndex& a, const BlockIndex& b) {
        return a.z != b.z ? a.z < b.z : a.y != b.y ? a.y < b.y : a.x < b.x;
    });

    // Append all blocks; vertices on the same voxel edge become one.
    Mesh all;
    std::unordered_map<uint64_t, uint32_t> vertex_of_edge;
    for (const BlockIndex& index : indices) {
        Samples samples;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!CopySamples(index, samples)) continue;
        }
        Mesh part;
        std::vector<uint64_t> edges;
        Extract(samples, settings_.voxel, part, &edges);
        std::vector<uint32_t> id(edges.size());
        for (size_t i = 0; i < edges.size(); ++i) {
            const auto found = vertex_of_edge.emplace(edges[i], (uint32_t)all.vertices.size());
            id[i] = found.first->second;
            if (!found.second) continue;
            all.vertices.push_back(part.vertices[i]);
            all.normals.push_back(part.normals[i]);
            all.colours.push_back(part.colours[i]);
        }
        for (const glm::uvec3& t : part.triangles) all.triangles.emplace_back(id[t.x], id[t.y], id[t.z]);
    }

    // Join the vertices of every triangle into pieces (union-find) and add up the pieces' areas.
    std::vector<uint32_t> parent(all.vertices.size());
    std::iota(parent.begin(), parent.end(), 0);
    auto piece = [&](uint32_t v) {
        while (parent[v] != v) v = parent[v] = parent[parent[v]];
        return v;
    };
    for (const glm::uvec3& t : all.triangles) {
        parent[piece(t.y)] = piece(t.x);
        parent[piece(t.z)] = piece(t.x);
    }
    std::vector<float> area(all.vertices.size(), 0.0f);
    for (const glm::uvec3& t : all.triangles) {
        const glm::vec3 a = all.vertices[t.x];
        area[piece(t.x)] += 0.5f * glm::length(glm::cross(all.vertices[t.y] - a, all.vertices[t.z] - a));
    }

    // Keep the large pieces and renumber their vertices.
    Mesh kept;
    std::vector<uint32_t> renumber(all.vertices.size());
    for (uint32_t v = 0; v < all.vertices.size(); ++v) {
        if (area[piece(v)] < min_piece_area) continue;
        renumber[v] = (uint32_t)kept.vertices.size();
        kept.vertices.push_back(all.vertices[v]);
        kept.normals.push_back(all.normals[v]);
        kept.colours.push_back(all.colours[v]);
    }
    for (const glm::uvec3& t : all.triangles)
        if (area[piece(t.x)] >= min_piece_area) kept.triangles.emplace_back(renumber[t.x], renumber[t.y], renumber[t.z]);
    return kept;
}

}  // namespace parallax
