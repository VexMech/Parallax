// Fusing depth into the voxel map. Overview: engine.h.
//
// Derived from supereight2: allocation from raycast_carver_impl.hpp, the voxel update from
// singleres_tsdf_updater_impl.hpp and data_field_impl.hpp.
// SPDX-FileCopyrightText: 2016-2019 Emanuele Vespa
// SPDX-FileCopyrightText: 2021-2024 Smart Robotics Lab, Imperial College London, Technical University of Munich
// SPDX-FileCopyrightText: 2021 Nils Funk
// SPDX-FileCopyrightText: 2021-2024 Sotiris Papatheodorou
// SPDX-FileCopyrightText: 2026 Parallax contributors
// SPDX-License-Identifier: BSD-3-Clause
#include "engine.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "block.h"

namespace parallax {

namespace {
const BlockIndex kNoBlock(std::numeric_limits<int>::max());
const int kColourMemory = 20;  // colour is the mean of about this many frames, so it follows new light

// Averages one pixel into a voxel's colour. mean.a: 0 = none yet, 1 = only one from far off the surface
// or beside the picture, which the first close one replaces, above that = close ones + 1.
void AddColour(glm::u8vec4& mean, const uint8_t* rgb, bool close) {
    if (!close && mean.a) return;
    const int share = std::max<int>(mean.a, 1);
    for (int k = 0; k < 3; ++k) {
        const int difference = rgb[k] - mean[k];
        const int step = difference / share;
        mean[k] = (uint8_t)(mean[k] + (step ? step : (difference > 0) - (difference < 0)));  // never stuck
    }
    mean.a = (uint8_t)(close ? std::min(share + 1, kColourMemory) : 1);
}

Settings Complete(Settings s) {
    if (s.truncation <= 0) s.truncation = std::max(3 * s.voxel, 0.08f);
    return s;
}
}  // namespace

Engine::Engine(const Settings& settings) : settings_(Complete(settings)) {}
Engine::~Engine() = default;

Engine::Block* Engine::Find(const BlockIndex& index) const {
    auto it = blocks_.find(index);
    return it == blocks_.end() ? nullptr : it->second.get();
}

// False for everything unusable, NaN included.
bool Engine::Usable(float depth, float weight) const {
    return depth > 0 && depth >= settings_.min_depth && std::isfinite(depth) && weight > 0;
}

void Engine::Integrate(const DepthMap& depth, const ColourImage& colour, const glm::mat4& camera_to_world) {
    if (depth.depth.empty()) return;
    for (int i = 0; i < 4; ++i)
        if (!std::isfinite(glm::dot(camera_to_world[i], glm::vec4(1)))) return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (settings_.max_blocks && blocks_.size() > settings_.max_blocks) ForgetFarBlocks(glm::vec3(camera_to_world[3]));
    Allocate(depth, camera_to_world);

    // Update every block the camera sees; blocks behind the farthest depth can't change.
    const glm::mat4 world_to_camera = glm::inverse(camera_to_world);
    const Camera& c = depth.camera;
    float farthest = 0;
    for (float d : depth.depth) farthest = std::isfinite(d) ? std::max(farthest, d) : farthest;
    const float side = kSide * settings_.voxel;
    const float radius = 0.5f * std::sqrt(3.0f) * side;
    // inward normals of the four side planes of the view
    const glm::vec3 planes[4] = {
        glm::normalize(glm::vec3(c.fx, 0, c.cx + 0.5f)), glm::normalize(glm::vec3(-c.fx, 0, depth.width - 0.5f - c.cx)),
        glm::normalize(glm::vec3(0, c.fy, c.cy + 0.5f)), glm::normalize(glm::vec3(0, -c.fy, depth.height - 0.5f - c.cy))};
    for (auto& entry : blocks_) {
        const glm::vec3 centre(world_to_camera * glm::vec4((glm::vec3(entry.first) + 0.5f) * side, 1.0f));
        if (centre.z < -radius || centre.z > farthest + settings_.truncation + radius) continue;
        bool visible = true;
        for (const glm::vec3& plane : planes) visible = visible && glm::dot(plane, centre) > -radius;
        if (visible) Update(*entry.second, depth, colour, world_to_camera);
    }
}

// Creates the blocks that the band around each measured point passes through.
void Engine::Allocate(const DepthMap& depth, const glm::mat4& camera_to_world) {
    const Camera& c = depth.camera;
    const float to_block = 1.0f / (kSide * settings_.voxel);
    const glm::vec3 origin(camera_to_world[3]);
    const int steps = (int)std::ceil(settings_.truncation / settings_.voxel);
    BlockIndex last = kNoBlock;
    for (int v = 0; v < depth.height; ++v) {
        for (int u = 0; u < depth.width; ++u) {
            const float d = depth.depth[v * depth.width + u];
            if (!Usable(d, depth.weight[v * depth.width + u]) || d > settings_.max_depth) continue;
            const glm::vec3 point(camera_to_world * glm::vec4((u - c.cx) / c.fx * d, (v - c.cy) / c.fy * d, d, 1.0f));
            const glm::vec3 step = glm::normalize(point - origin) * (settings_.truncation / steps);
            for (int i = -steps; i <= steps; ++i) {
                const BlockIndex index(glm::floor((point + (float)i * step) * to_block));
                if (index == last) continue;
                last = index;
                std::unique_ptr<Block>& block = blocks_[index];
                if (!block) block.reset(new Block(index));
            }
        }
    }
}

// Makes room for a while (a tenth of the limit), so that this is rare.
void Engine::ForgetFarBlocks(const glm::vec3& camera) {
    const glm::vec3 here = camera / (kSide * settings_.voxel) - 0.5f;
    std::vector<std::pair<float, BlockIndex>> far;
    for (const auto& entry : blocks_) {
        if (changed_.count(entry.first)) continue;  // not meshed yet
        const glm::vec3 d = glm::vec3(entry.first) - here;
        far.emplace_back(glm::dot(d, d), entry.first);
    }
    const size_t excess = std::min(far.size(), blocks_.size() - (settings_.max_blocks - settings_.max_blocks / 10));
    std::nth_element(far.begin(), far.begin() + excess, far.end(),
                     [](const auto& a, const auto& b) { return a.first > b.first; });
    for (size_t i = 0; i < excess; ++i) blocks_.erase(far[i].second);
}

// Projects every voxel of the block into the depth image and averages in the distance measured there.
void Engine::Update(Block& block, const DepthMap& depth, const ColourImage& colour, const glm::mat4& world_to_camera) {
    const Camera& dc = depth.camera;
    const Camera& cc = colour.camera;
    const float truncation = settings_.truncation;
    const glm::vec3 step_x = glm::vec3(world_to_camera[0]) * settings_.voxel;  // one voxel along x, in camera axes
    bool changed = false;                                // the surface in this block may have moved
    int changed_x0 = 0, changed_y0 = 0, changed_z0 = 0;  // ... in its first layer along x, y, z

    for (int z = 0; z < kSide; ++z) {
        for (int y = 0; y < kSide; ++y) {
            const glm::vec3 row = glm::vec3(block.index * kSide + glm::ivec3(0, y, z)) * settings_.voxel;
            const glm::vec3 start(world_to_camera * glm::vec4(row, 1.0f));
            for (int x = 0; x < kSide; ++x) {
                const glm::vec3 p = start + (float)x * step_x;
                if (!(p.z > 0 && p.z >= settings_.min_depth)) continue;
                const float px = p.x / p.z, py = p.y / p.z;
                const float du = dc.fx * px + dc.cx + 0.5f, dv = dc.fy * py + dc.cy + 0.5f;
                if (!(du >= 0 && dv >= 0 && du < depth.width && dv < depth.height)) continue;
                const int pixel = (int)dv * depth.width + (int)du;
                const float d = depth.depth[pixel];
                float w = depth.weight[pixel];
                if (!Usable(d, w)) continue;
                if (d > settings_.sure_depth && settings_.sure_depth > 0) w *= settings_.sure_depth * settings_.sure_depth / (d * d);

                // distance to the measured point along the viewing ray
                const float distance = (d - p.z) * std::sqrt(px * px + py * py + 1.0f);
                if (distance < -truncation) continue;  // hidden behind the surface: unknown
                if (distance >= truncation && !settings_.clear_space) continue;
                if (d > settings_.max_depth && distance < truncation) continue;  // too far for a surface
                const float measured = std::min(distance / truncation, 1.0f);

                const int i = Block::At(x, y, z);
                float& tsdf = block.tsdf[i];
                float& weight = block.weight[i];
                const float updated = (tsdf * weight + measured * w) / (weight + w);
                if (weight == 0 || (updated != tsdf && (std::fabs(tsdf) < 1 || std::fabs(updated) < 1))) {
                    changed = true;
                    changed_x0 |= x == 0;
                    changed_y0 |= y == 0;
                    changed_z0 |= z == 0;
                }
                tsdf = updated;
                weight = std::min(weight + w, settings_.max_weight);

                if (colour.data && distance < truncation) {  // only voxels at the surface
                    float cu = cc.fx * px + cc.cx + 0.5f, cv = cc.fy * py + cc.cy + 0.5f;
                    const bool seen = cu >= 0 && cv >= 0 && cu < colour.width && cv < colour.height;
                    if (!seen && !colour.extend) continue;
                    cu = glm::clamp(cu, 0.0f, colour.width - 1.0f);
                    cv = glm::clamp(cv, 0.0f, colour.height - 1.0f);
                    const uint8_t* rgb = colour.data + (ptrdiff_t)colour.stride * (int)cv + colour.pixel_bytes * (int)cu;
                    AddColour(block.colour[i], rgb, seen && std::fabs(distance) < 2 * settings_.voxel);
                }
            }
        }
    }

    // The last cells of the blocks before this one also use its first layers.
    if (!changed) return;
    for (int dz = 0; dz <= changed_z0; ++dz)
        for (int dy = 0; dy <= changed_y0; ++dy)
            for (int dx = 0; dx <= changed_x0; ++dx) {
                const BlockIndex index = block.index - glm::ivec3(dx, dy, dz);
                if (Find(index)) changed_.insert(index);  // one that is not there has no mesh, or was forgotten
            }
}

void Engine::Clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& entry : blocks_) changed_.insert(entry.first);
    blocks_.clear();
    left_out_.clear();
}

size_t Engine::BlockCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return blocks_.size();
}

size_t Engine::MemoryBytes() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return blocks_.size() * sizeof(Block);
}

}  // namespace parallax
