// Internal storage of the engine: one 8x8x8 voxel block. Not part of the API.
// SPDX-FileCopyrightText: 2026 Parallax contributors
// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include "engine.h"

namespace parallax {

struct Engine::Block {
    static constexpr int kVoxels = kSide * kSide * kSide;
    explicit Block(const BlockIndex& i) : index(i) {}

    static int At(int x, int y, int z) { return (z * kSide + y) * kSide + x; }

    const BlockIndex index;
    float tsdf[kVoxels] = {};          // distance to the surface / truncation, -1 (behind) to 1 (free)
    float weight[kVoxels] = {};        // 0 = never seen
    glm::u8vec4 colour[kVoxels] = {};  // r, g, b, number of colours averaged
};

}  // namespace parallax
