// Internal storage of the engine: one 8x8x8 voxel block. Not part of the API.
// SPDX-FileCopyrightText: 2026 Parallax contributors
// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include <cstdio>

#include "engine.h"

namespace parallax {

struct Engine::Block {
    static constexpr int kVoxels = kSide * kSide * kSide;
    static constexpr size_t kBytes = kVoxels * 12;  // in the file
    explicit Block(const BlockIndex& i) : index(i) {}

    bool Write(std::FILE* f) const {
        return fwrite(tsdf, sizeof tsdf, 1, f) == 1 && fwrite(weight, sizeof weight, 1, f) == 1 && fwrite(colour, sizeof colour, 1, f) == 1;
    }
    bool Read(std::FILE* f) {
        return fread(tsdf, sizeof tsdf, 1, f) == 1 && fread(weight, sizeof weight, 1, f) == 1 && fread(colour, sizeof colour, 1, f) == 1;
    }

    static int At(int x, int y, int z) { return (z * kSide + y) * kSide + x; }

    const BlockIndex index;
    float tsdf[kVoxels] = {};          // distance to the surface / truncation, -1 (behind) to 1 (free)
    float weight[kVoxels] = {};        // 0 = never seen
    glm::u8vec4 colour[kVoxels] = {};  // r, g, b, state (see AddColour)
};

}  // namespace parallax
