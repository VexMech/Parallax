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
#include <cstdlib>
#include <limits>
#include <string>
#ifndef _WIN32
#include <unistd.h>
#endif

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
    const auto it = blocks_.find(index);
    if (it != blocks_.end()) return it->second.get();
    const auto stored = stored_.empty() ? stored_.end() : stored_.find(index);
    if (stored == stored_.end()) return nullptr;
    std::unique_ptr<Block> block(new Block(index));
    const bool read = !std::fseek(file_.get(), stored->second, SEEK_SET) && block->Read(file_.get());
    free_places_.push_back(stored->second);
    stored_.erase(stored);
    return read ? (blocks_[index] = std::move(block)).get() : nullptr;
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
    const auto centre = [&](const BlockIndex& index) {
        return glm::vec3(world_to_camera * glm::vec4((glm::vec3(index) + 0.5f) * side, 1.0f));
    };
    const auto visible = [&](const glm::vec3& at) {
        if (at.z < -radius || at.z > farthest + settings_.truncation + radius) return false;
        for (const glm::vec3& plane : planes) if (!(glm::dot(plane, at) > -radius)) return false;
        return true;
    };

    std::vector<BlockIndex> back;
    for (const auto& entry : stored_) if (visible(centre(entry.first))) back.push_back(entry.first);
    for (const BlockIndex& index : back) Find(index);
    Allocate(depth, camera_to_world);

    const bool full = settings_.max_blocks && can_store_ && blocks_.size() > settings_.max_blocks;
    std::vector<std::pair<float, BlockIndex>> unseen;  // with the distance
    for (auto& entry : blocks_) {
        const glm::vec3 at = centre(entry.first);
        if (visible(at)) Update(*entry.second, depth, colour, world_to_camera);
        else if (full) unseen.emplace_back(glm::length(at), entry.first);
    }
    if (full) StoreBlocks(unseen);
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
                if (!Find(index)) blocks_[index].reset(new Block(index));
            }
        }
    }
}

// Has no name any more, and is gone when the app ends.
static std::FILE* TemporaryFile() {
#ifndef _WIN32
    // tmpfile() does not look here on older Android versions
    if (const char* folder = std::getenv("TMPDIR")) {
        std::string path = std::string(folder) + "/blocksXXXXXX";
        const int file = mkstemp(&path[0]);
        if (file >= 0) {
            unlink(path.c_str());
            if (std::FILE* f = fdopen(file, "w+b")) return f;
            close(file);
        }
    }
#endif
    return std::tmpfile();
}

// Makes room for a while (a tenth of the limit), so that this is rare.
void Engine::StoreBlocks(std::vector<std::pair<float, BlockIndex>>& unseen) {
    if (!file_) file_.reset(TemporaryFile());
    const size_t excess = std::min(unseen.size(), blocks_.size() - (settings_.max_blocks - settings_.max_blocks / 10));
    std::nth_element(unseen.begin(), unseen.begin() + excess, unseen.end(),
                     [](const auto& a, const auto& b) { return a.first > b.first; });
    unseen.resize(excess);
    std::vector<long> places;
    can_store_ = file_ != nullptr;
    for (size_t i = 0; i < excess && can_store_; ++i) {
        const size_t used = stored_.size() + free_places_.size();  // places in the file so far
        const bool again = i < free_places_.size();
        places.push_back(again ? free_places_[free_places_.size() - 1 - i] : (long)((used + i - free_places_.size()) * Block::kBytes));
        can_store_ = !std::fseek(file_.get(), places[i], SEEK_SET) && blocks_[unseen[i].second]->Write(file_.get());
    }
    // also after a failed write: what is left of it in the buffer would make the next read of a stored block fail
    const bool flushed = file_ && !std::fflush(file_.get());
    can_store_ = can_store_ && flushed;
    if (!can_store_) return;  // the storage is full: everything stays in memory from now on
    free_places_.resize(free_places_.size() - std::min(free_places_.size(), excess));
    for (size_t i = 0; i < excess; ++i) {
        stored_[unseen[i].second] = places[i];
        blocks_.erase(unseen[i].second);
    }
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
                if (blocks_.count(index) || stored_.count(index)) changed_.insert(index);  // one that is not there has no mesh
            }
}

Engine::Fit Engine::Compare(const DepthMap& depth, const glm::mat4& camera_to_world) const {
    Fit fit;
    const float close = std::min(0.75f, 0.09f / settings_.truncation);  // part of the stored band
    std::lock_guard<std::mutex> lock(mutex_);
    const Camera& c = depth.camera;
    const Block* block = nullptr;
    BlockIndex last = kNoBlock;
    for (int v = 0; v < depth.height; v += 3) {
        for (int u = 0; u < depth.width; u += 3) {
            const float d = depth.depth[v * depth.width + u];
            if (!Usable(d, depth.weight[v * depth.width + u]) || d > settings_.max_depth) continue;
            fit.points++;
            const glm::vec3 point(camera_to_world * glm::vec4((u - c.cx) / c.fx * d, (v - c.cy) / c.fy * d, d, 1.0f));
            fit.middle += point;
            const glm::ivec3 voxel(glm::floor(point / settings_.voxel + 0.5f));  // the nearest one
            const BlockIndex index(glm::floor(glm::vec3(voxel) / (float)kSide));
            if (index != last) block = Find(last = index);
            if (!block) continue;
            const glm::ivec3 at = voxel - index * kSide;
            const int i = Block::At(at.x, at.y, at.z);
            if (block->weight[i] <= 0) continue;
            fit.known++;
            fit.close += std::fabs(block->tsdf[i]) <= close;
            fit.distance += std::min(std::fabs(block->tsdf[i]) * settings_.truncation, Fit::kFarthest);
        }
    }
    fit.middle /= std::max(fit.points, 1);
    return fit;
}

void Engine::Clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& entry : blocks_) changed_.insert(entry.first);
    for (const auto& entry : stored_) changed_.insert(entry.first);
    blocks_.clear();
    stored_.clear();
    free_places_.clear();
    left_out_.clear();
}

size_t Engine::BlockCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return blocks_.size() + stored_.size();
}

size_t Engine::MemoryBytes() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return blocks_.size() * sizeof(Block);
}

}  // namespace parallax
