// The scan while it is being made. Overview: live.h.
// SPDX-FileCopyrightText: 2026 Parallax contributors
// SPDX-License-Identifier: BSD-3-Clause
#include "live.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <map>

namespace parallax {

namespace {
const glm::u8vec4 kNoColour(200, 200, 200, 255);
std::atomic<uint64_t> last_version{0};

void Complete(std::vector<BlockMesh>& meshes) {
    for (BlockMesh& b : meshes)
        for (glm::u8vec4& c : b.mesh.colours) if (!c.a) c = kNoColour;
}

template <class T> void Put(std::string& bytes, const T* data, size_t count) {
    if (count) bytes.append((const char*)data, count * sizeof(T));
}

// False if the bytes end too early.
template <class T> bool Take(const std::string& bytes, size_t& at, std::vector<T>& data, size_t count) {
    if (count > (bytes.size() - at) / sizeof(T)) return false;
    data.resize(count);
    if (count) std::memcpy((void*)data.data(), bytes.data() + at, count * sizeof(T));
    at += count * sizeof(T);
    return true;
}
}  // namespace

std::vector<BlockMesh> LiveScan::Fuse(const DepthMap& depth, const ColourImage& colour, const glm::mat4& camera_to_world) {
    bool usable = false;
    for (size_t i = 0; i < depth.depth.size() && !usable; ++i)
        usable = depth.depth[i] >= settings_.min_depth && depth.depth[i] <= settings_.max_depth && depth.weight[i] > 0;
    if (!usable) return {};
    engine_->Integrate(depth, colour, camera_to_world);
    std::vector<BlockMesh> changes = engine_->MeshChangedBlocks();
    Complete(changes);
    return changes;
}

int LiveScan::Past::Before(int frame) const {
    for (size_t i = changed.size(); i-- > 0;)
        if (changed[i].x <= frame) return std::min(changed[i].y, frame);
    return -1;
}

void LiveScan::Remember(int frame, const std::vector<BlockMesh>& changes) {
    for (const BlockMesh& b : changes) {
        if (b.mesh.triangles.empty() && !past_.count(b.block)) continue;  // never had a surface
        Past& past = past_[b.block];
        if (!past.changed.empty() && past.changed.back().y == frame - 1) past.changed.back().y = frame;
        else past.changed.emplace_back(frame, frame);
        past.shown = frame;
    }
}

// The same layout as the app's previews made by Tango3DR had, so tools/engine_eval/live_mesh.py reads both.
std::string LiveScan::Pack(const std::vector<BlockMesh>& changes) {
    std::string bytes;
    size_t size = sizeof(int32_t) + changes.size() * (sizeof(BlockIndex) + 2 * sizeof(uint32_t));
    for (const BlockMesh& b : changes) size += b.mesh.vertices.size() * 28 + b.mesh.triangles.size() * 12;
    bytes.reserve(size);
    const int32_t count = (int32_t)changes.size();
    Put(bytes, &count, 1);
    for (const BlockMesh& b : changes) Put(bytes, &b.block, 1);
    for (const BlockMesh& b : changes) {
        const uint32_t sizes[2] = {(uint32_t)b.mesh.triangles.size(), (uint32_t)b.mesh.vertices.size()};
        Put(bytes, sizes, 2);
        Put(bytes, b.mesh.vertices.data(), b.mesh.vertices.size());
        Put(bytes, b.mesh.normals.data(), b.mesh.normals.size());
        Put(bytes, b.mesh.colours.data(), b.mesh.colours.size());
        Put(bytes, b.mesh.triangles.data(), b.mesh.triangles.size());
    }
    return bytes;
}

std::vector<BlockMesh> LiveScan::Unpack(const std::string& bytes) {
    size_t at = 0;
    std::vector<int32_t> count;
    std::vector<BlockIndex> blocks;
    std::vector<uint32_t> sizes;
    std::vector<BlockMesh> changes;
    if (!Take(bytes, at, count, 1) || count[0] < 0 || !Take(bytes, at, blocks, count[0])) return changes;
    for (const BlockIndex& block : blocks) {
        BlockMesh b{block, Mesh()};
        if (!Take(bytes, at, sizes, 2) || !Take(bytes, at, b.mesh.vertices, sizes[1]) || !Take(bytes, at, b.mesh.normals, sizes[1]) ||
            !Take(bytes, at, b.mesh.colours, sizes[1]) || !Take(bytes, at, b.mesh.triangles, sizes[0])) break;  // cut off
        changes.push_back(std::move(b));
    }
    return changes;
}

std::vector<BlockMesh> LiveScan::LookBack(int frame, const std::function<std::string(int)>& read) {
    std::vector<BlockMesh> changes;
    std::map<int, std::unordered_set<BlockIndex, BlockHash>> wanted;  // from which frame which blocks
    for (auto& entry : past_) {
        const int from = entry.second.Before(frame);
        if (from == entry.second.shown) continue;
        entry.second.shown = from;
        if (from < 0) changes.push_back({entry.first, Mesh()});
        else wanted[from].insert(entry.first);
    }
    for (const auto& w : wanted)
        for (BlockMesh& b : Unpack(read(w.first)))
            if (w.second.count(b.block)) changes.push_back(std::move(b));
    return changes;
}

void LiveScan::StartAgain() {
    engine_.reset(new Engine(settings_));
    again_.clear();
    uncollected_ = 0;
}

void LiveScan::FuseAgain(const DepthMap& depth, const ColourImage& colour, const glm::mat4& camera_to_world) {
    engine_->Integrate(depth, colour, camera_to_world);
    if (++uncollected_ == 16) Collect();  // not every frame, but before max_blocks makes the engine forget them
}

void LiveScan::Collect() {
    for (BlockMesh& b : engine_->MeshChangedBlocks()) again_[b.block] = std::move(b.mesh);
    uncollected_ = 0;
}

std::vector<BlockMesh> LiveScan::FinishAgain(int frames) {
    Collect();
    std::vector<BlockMesh> all;
    for (auto& entry : again_)
        if (!entry.second.triangles.empty()) all.push_back({entry.first, std::move(entry.second)});
    again_.clear();
    Complete(all);
    for (auto it = past_.begin(); it != past_.end();) {
        std::vector<glm::ivec2>& changed = it->second.changed;
        while (!changed.empty() && changed.back().x >= frames) changed.pop_back();
        if (changed.empty()) { it = past_.erase(it); continue; }
        changed.back().y = std::min(changed.back().y, frames - 1);
        it->second.shown = changed.back().y;
        ++it;
    }
    return all;
}

void LiveScan::Clear() {
    StartAgain();
    past_.clear();
    HideAll();
}

void LiveScan::HideAll() {
    pieces_.clear();
    version_ = ++last_version;
}

void LiveScan::Show(std::vector<BlockMesh>& changes) {
    for (BlockMesh& b : changes) {
        const BlockIndex index = b.block >> 1;  // rounds down, also below zero
        const glm::ivec3 part = b.block & 1;
        auto it = pieces_.find(index);
        if (it == pieces_.end()) {
            if (b.mesh.triangles.empty()) continue;
            it = pieces_.emplace(index, Piece()).first;
        }
        Piece& piece = it->second;
        std::swap(piece.blocks[part.x + 2 * part.y + 4 * part.z], b.mesh);
        piece.version = version_ = ++last_version;
        if (std::all_of(piece.blocks, piece.blocks + 8, [](const Mesh& m) { return m.triangles.empty(); })) pieces_.erase(it);
    }
}

Mesh LiveScan::Piece::Joined() const {
    Mesh all;
    for (const Mesh& m : blocks) {
        const uint32_t first = (uint32_t)all.vertices.size();
        all.vertices.insert(all.vertices.end(), m.vertices.begin(), m.vertices.end());
        all.normals.insert(all.normals.end(), m.normals.begin(), m.normals.end());
        all.colours.insert(all.colours.end(), m.colours.begin(), m.colours.end());
        for (const glm::uvec3& t : m.triangles) all.triangles.push_back(t + first);
    }
    return all;
}

}  // namespace parallax
