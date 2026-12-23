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

namespace {
// The blocks that share a vertex: more than one if its voxel edge lies in a side of a block.
int BlocksOf(uint64_t edge_id, BlockIndex* out) {
    const int axis = (int)(edge_id & 3), side = Engine::kSide;
    const glm::ivec3 from = glm::ivec3((int)(edge_id >> 42 & 0xFFFFF), (int)(edge_id >> 22 & 0xFFFFF), (int)(edge_id >> 2 & 0xFFFFF)) - (1 << 19);
    int n = 1;
    for (int k = 0; k < 3; ++k) out[0][k] = (from[k] - (from[k] & (side - 1))) / side;
    for (int k = 0; k < 3; ++k) {
        if (k == axis || from[k] & (side - 1)) continue;
        for (int i = 0; i < n; ++i) { out[n + i] = out[i]; out[n + i][k]--; }
        n *= 2;
    }
    return n;
}

// The connected pieces of the meshes of some blocks (union-find).
struct Pieces {
    std::vector<uint32_t> start;                    // number of each block's first vertex
    std::vector<uint32_t> parent;
    std::vector<int> size;                          // of a piece, at its root
    std::unordered_map<uint64_t, uint32_t> shared;  // the vertices in the sides of blocks, by edge

    uint32_t Root(uint32_t v) {
        while (parent[v] != v) v = parent[v] = parent[parent[v]];
        return v;
    }
    void Join(uint32_t a, uint32_t b) {
        a = Root(a); b = Root(b);
        if (a == b) return;
        parent[b] = a;
        size[a] += size[b];
    }
    void Add(const Mesh& mesh, const std::vector<uint64_t>& edge_ids) {
        const uint32_t first = (uint32_t)parent.size();
        start.push_back(first);
        parent.resize(first + edge_ids.size());
        std::iota(parent.begin() + first, parent.end(), first);
        size.resize(parent.size(), 1);
        BlockIndex at[4];
        for (uint32_t v = first; v < parent.size(); ++v) {
            if (BlocksOf(edge_ids[v - first], at) == 1) continue;
            const auto found = shared.emplace(edge_ids[v - first], v);
            if (found.second) continue;
            size[v] = 0;  // counted in the other block
            Join(found.first->second, v);
        }
        for (const glm::uvec3& t : mesh.triangles) { Join(first + t.x, first + t.y); Join(first + t.x, first + t.z); }
    }
};
}  // namespace

std::vector<BlockMesh> Engine::MeshChangedBlocks() {
    const int smallest = settings_.min_piece_vertices;
    std::vector<BlockMesh> result;
    std::vector<std::vector<uint64_t>> edge_ids;
    std::unordered_set<BlockIndex, BlockHash> listed;
    Pieces pieces;
    size_t changed = 0;
    for (size_t done = 0;;) {
        std::vector<Samples> samples;  // of the blocks with a surface
        std::vector<size_t> owner;     // whose they are in `result`
        {
            // all copied at once, or a frame fused halfway would leave gaps between blocks
            std::lock_guard<std::mutex> lock(mutex_);
            if (!done) {
                for (const BlockIndex& index : changed_) result.push_back({index, Mesh()});
                if (smallest > 1) listed = std::move(changed_);
                changed_.clear();
                changed = result.size();
            }
            // Also the blocks that a piece reaches into, if it looks too small so far, or if it was left out
            // there because it was too small then.
            BlockIndex at[4];
            for (const auto& s : pieces.shared)
                for (int i = BlocksOf(s.first, at) - 1; i >= 0; --i)
                    if (!listed.count(at[i]) && Find(at[i]) && (pieces.size[pieces.Root(s.second)] < smallest || left_out_.count(s.first))) {
                        listed.insert(at[i]);
                        result.push_back({at[i], Mesh()});
                    }
            samples.reserve(result.size() - done);
            for (size_t i = done; i < result.size(); ++i) {
                samples.emplace_back();
                if (CopySamples(result[i].block, samples.back())) owner.push_back(i);
                else samples.pop_back();
            }
        }
        if (result.size() == done) break;
        edge_ids.resize(result.size());
        for (size_t i = 0; i < samples.size(); ++i)
            Extract(samples[i], settings_.voxel, result[owner[i]].mesh, smallest > 1 ? &edge_ids[owner[i]] : nullptr);
        if (smallest <= 1) return result;
        for (; done < result.size(); ++done) pieces.Add(result[done].mesh, edge_ids[done]);
    }

    // Leave out the small ones. A block that did not change is only returned if this changes something there.
    std::vector<char> same(result.size(), 0);
    {
        BlockIndex at[4];
        std::lock_guard<std::mutex> lock(mutex_);
        for (size_t b = changed; b < result.size(); ++b) {
            same[b] = 1;
            for (size_t v = 0; v < edge_ids[b].size() && same[b]; ++v)
                if (BlocksOf(edge_ids[b][v], at) > 1)
                    same[b] = (pieces.size[pieces.Root(pieces.start[b] + (uint32_t)v)] < smallest) == (left_out_.count(edge_ids[b][v]) > 0);
        }
        for (const auto& s : pieces.shared) {
            if (pieces.size[pieces.Root(s.second)] < smallest) left_out_.insert(s.first);
            else left_out_.erase(s.first);
        }
    }
    size_t returned = 0;
    for (size_t b = 0; b < result.size(); ++b) {
        if (same[b]) continue;
        Mesh& mesh = result[b].mesh;
        std::vector<uint32_t> renumber(mesh.vertices.size(), UINT32_MAX);
        uint32_t kept = 0;
        for (uint32_t v = 0; v < mesh.vertices.size(); ++v) {
            if (pieces.size[pieces.Root(pieces.start[b] + v)] < smallest) continue;
            mesh.vertices[kept] = mesh.vertices[v];
            mesh.normals[kept] = mesh.normals[v];
            mesh.colours[kept] = mesh.colours[v];
            renumber[v] = kept++;
        }
        mesh.vertices.resize(kept);
        mesh.normals.resize(kept);
        mesh.colours.resize(kept);
        size_t triangles = 0;
        for (const glm::uvec3& t : mesh.triangles)
            if (renumber[t.x] != UINT32_MAX) mesh.triangles[triangles++] = glm::uvec3(renumber[t.x], renumber[t.y], renumber[t.z]);
        mesh.triangles.resize(triangles);
        if (returned != b) result[returned] = std::move(result[b]);
        returned++;
    }
    result.resize(returned);
    return result;
}

Mesh Engine::FullMesh(float min_piece_area) const {
    std::vector<BlockIndex> indices;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& entry : blocks_) indices.push_back(entry.first);
        for (const auto& entry : stored_) indices.push_back(entry.first);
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
