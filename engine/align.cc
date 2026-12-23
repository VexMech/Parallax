// Making the depth of single frames agree with the model of all frames. Overview: engine.h.
// SPDX-FileCopyrightText: 2026 Parallax contributors
// SPDX-License-Identifier: BSD-3-Clause
#include <algorithm>
#include <cmath>

#include "engine.h"

namespace parallax {

namespace {
const int kCells = 4;              // the factor is measured in this many cells across the image
const float kLimit = 0.1f;         // larger differences (log of the ratio) are not this error, but another surface
const size_t kMinPixels = 200;     // too few to say anything
const float kFew = 50;             // a cell with this many pixels counts half, the whole image the rest

float Median(std::vector<float>& values) {
    std::nth_element(values.begin(), values.begin() + values.size() / 2, values.end());
    return values[values.size() / 2];
}
}  // namespace

std::vector<float> DrawDepth(const Mesh& mesh, const glm::mat4& world_to_camera, const Camera& camera, int width, int height) {
    std::vector<glm::vec3> screen(mesh.vertices.size());  // u, v, 1/z; z < 0: not in front of the camera
    for (size_t i = 0; i < screen.size(); ++i) {
        const glm::vec3 p(world_to_camera * glm::vec4(mesh.vertices[i], 1.0f));
        screen[i] = p.z > 0.05f ? glm::vec3(camera.fx * p.x / p.z + camera.cx, camera.fy * p.y / p.z + camera.cy, 1 / p.z)
                                : glm::vec3(0, 0, -1);
    }
    std::vector<float> image((size_t)width * height, 0.0f);  // 1/z, which is linear on the screen
    for (const glm::uvec3& t : mesh.triangles) {
        const glm::vec3 a = screen[t.x], b = screen[t.y] - a, c = screen[t.z] - a;
        if (a.z <= 0 || screen[t.y].z <= 0 || screen[t.z].z <= 0) continue;
        const float area = b.x * c.y - b.y * c.x;
        if (area == 0) continue;
        const float left = a.x + std::min({0.0f, b.x, c.x}), right = a.x + std::max({0.0f, b.x, c.x});
        const float top = a.y + std::min({0.0f, b.y, c.y}), bottom = a.y + std::max({0.0f, b.y, c.y});
        if (!(right >= 0 && bottom >= 0 && left < width && top < height)) continue;
        const int u0 = (int)std::ceil(std::max(left, 0.0f)), u1 = (int)std::min(right, width - 1.0f);
        const int v0 = (int)std::ceil(std::max(top, 0.0f)), v1 = (int)std::min(bottom, height - 1.0f);
        for (int v = v0; v <= v1; ++v) for (int u = u0; u <= u1; ++u) {
            const float x = u - a.x, y = v - a.y;
            const float wb = (x * c.y - y * c.x) / area, wc = (b.x * y - b.y * x) / area;
            if (wb < 0 || wc < 0 || wb + wc > 1) continue;
            float& pixel = image[(size_t)v * width + u];
            pixel = std::max(pixel, a.z + wb * b.z + wc * c.z);
        }
    }
    for (float& pixel : image) pixel = pixel > 0 ? 1 / pixel : 0;
    return image;
}

void AlignToModel(DepthMap& depth, const Mesh& model, const glm::mat4& camera_to_world) {
    const int width = depth.width, height = depth.height;
    if (depth.depth.empty()) return;
    const std::vector<float> seen = DrawDepth(model, glm::inverse(camera_to_world), depth.camera, width, height);

    // the usual difference between model and depth, in the whole image and per cell
    const int columns = kCells, rows = std::max(1, (int)std::lround((float)kCells * height / width));
    std::vector<float> all;
    std::vector<std::vector<float>> cells(columns * rows);
    for (int v = 0; v < height; ++v) for (int u = 0; u < width; ++u) {
        const float d = depth.depth[v * width + u], m = seen[v * width + u];
        if (!(d > 0 && m > 0 && std::fabs(std::log(m / d)) < kLimit)) continue;
        all.push_back(std::log(m / d));
        cells[v * rows / height * columns + u * columns / width].push_back(all.back());
    }
    if (all.size() < kMinPixels) return;
    const float whole = Median(all);
    std::vector<float> factor;
    for (std::vector<float>& cell : cells)
        factor.push_back(cell.empty() ? whole : (Median(cell) * cell.size() + whole * kFew) / (cell.size() + kFew));

    // smooth between the centres of the cells
    for (int v = 0; v < height; ++v) for (int u = 0; u < width; ++u) {
        const float x = glm::clamp((u + 0.5f) * columns / width - 0.5f, 0.0f, columns - 1.0f);
        const float y = glm::clamp((v + 0.5f) * rows / height - 0.5f, 0.0f, rows - 1.0f);
        const int x0 = (int)x, y0 = (int)y, x1 = std::min(x0 + 1, columns - 1), y1 = std::min(y0 + 1, rows - 1);
        const float upper = glm::mix(factor[y0 * columns + x0], factor[y0 * columns + x1], x - x0);
        const float lower = glm::mix(factor[y1 * columns + x0], factor[y1 * columns + x1], x - x0);
        depth.depth[v * width + u] *= std::exp(glm::mix(upper, lower, y - y0));
    }
}

}  // namespace parallax
