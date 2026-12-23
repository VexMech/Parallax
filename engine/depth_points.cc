// Points of a depth image -> that depth image again. Overview: engine.h.
// SPDX-FileCopyrightText: 2026 Parallax contributors
// SPDX-License-Identifier: BSD-3-Clause
#include <algorithm>
#include <cmath>

#include "engine.h"

namespace parallax {

namespace {

const int kMaxSide = 640;  // pixels; larger than any depth image of a phone

// Pixel columns (or rows) of the depth image, seen in camera pixels: position = first + pitch * n.
struct Grid {
    float first = 0, pitch = 0;
    int count = 0;
};

// The samples of a column share one coordinate up to rounding, so the coordinates form tight groups.
// The pitch is the median gap between groups; a line fit through all groups then refines it.
Grid FitGrid(const std::vector<float>& x) {
    const float bin = 0.125f;  // camera pixels
    const auto range = std::minmax_element(x.begin(), x.end());
    const float low = *range.first, high = *range.second;
    std::vector<char> used((size_t)((high - low) / bin) + 1, 0);
    for (float v : x) used[(size_t)((v - low) / bin)] = 1;
    std::vector<float> groups, gaps;
    for (size_t i = 0; i < used.size(); ++i) {
        if (!used[i]) continue;
        const size_t begin = i;
        while (i + 1 < used.size() && used[i + 1]) ++i;
        groups.push_back(low + bin * 0.5f * (begin + i + 1));
    }
    for (size_t i = 1; i < groups.size(); ++i) gaps.push_back(groups[i] - groups[i - 1]);
    Grid grid;
    grid.first = groups[0];
    grid.pitch = 1;
    grid.count = 1;
    if (gaps.empty()) return grid;
    std::nth_element(gaps.begin(), gaps.begin() + gaps.size() / 2, gaps.end());
    grid.pitch = gaps[gaps.size() / 2];
    if ((high - low) / grid.pitch > kMaxSide) {  // no regular grid: just cover the range
        grid.first = low;
        grid.pitch = (high - low) / kMaxSide;
        grid.count = kMaxSide + 1;
        return grid;
    }
    double n = 0, sn = 0, sx = 0, snn = 0, snx = 0;
    double column = 0;
    for (size_t i = 0; i < groups.size(); ++i) {
        if (i) column += std::round((groups[i] - groups[i - 1]) / grid.pitch);
        n += 1; sn += column; sx += groups[i]; snn += column * column; snx += column * groups[i];
    }
    const double spread = n * snn - sn * sn;
    if (spread > 0) {
        grid.pitch = (float)((n * snx - sn * sx) / spread);
        grid.first = (float)((sx - grid.pitch * sn) / n);
    }
    grid.count = (int)column + 1;
    return grid;
}

// Mean distance of the coordinates from their column, in columns: 0 on a grid, 0.25 for random points.
float Misfit(const std::vector<float>& x, const Grid& grid) {
    double sum = 0;
    for (float v : x) {
        const float n = (v - grid.first) / grid.pitch;
        sum += std::fabs(n - std::round(n));
    }
    return (float)(sum / x.size());
}

Grid Cover(const std::vector<float>& x, float pitch) {
    const auto range = std::minmax_element(x.begin(), x.end());
    Grid grid;
    grid.first = *range.first;
    grid.pitch = std::max(pitch, (*range.second - *range.first) / kMaxSide);
    grid.count = (int)std::lround((*range.second - *range.first) / grid.pitch) + 1;
    return grid;
}

}  // namespace

DepthMap DepthFromPoints(const glm::vec4* points, size_t count, const Camera& camera) {
    DepthMap map;
    // camera pixel of every usable point (in front of the camera, not at a grazing angle)
    std::vector<float> us, vs;
    std::vector<const glm::vec4*> usable;
    us.reserve(count);
    vs.reserve(count);
    usable.reserve(count);
    for (const glm::vec4* p = points; p != points + count; ++p) {
        if (!(p->z > 0.001f && p->w > 0 && std::fabs(p->x) < 4 * p->z && std::fabs(p->y) < 4 * p->z)) continue;
        us.push_back(camera.fx * p->x / p->z + camera.cx);
        vs.push_back(camera.fy * p->y / p->z + camera.cy);
        usable.push_back(p);
    }
    if (usable.empty()) return map;
    Grid gu = FitGrid(us), gv = FitGrid(vs);
    if (Misfit(us, gu) > 0.15f || Misfit(vs, gv) > 0.15f) {  // no grid: about one pixel per point
        const auto u = std::minmax_element(us.begin(), us.end()), v = std::minmax_element(vs.begin(), vs.end());
        const float pitch = std::max(1.0f, std::sqrt((*u.second - *u.first) * (*v.second - *v.first) / us.size()));
        gu = Cover(us, pitch);
        gv = Cover(vs, pitch);
    }
    map.width = gu.count;
    map.height = gv.count;
    map.camera.fx = camera.fx / gu.pitch;
    map.camera.fy = camera.fy / gv.pitch;
    map.camera.cx = (camera.cx - gu.first) / gu.pitch;
    map.camera.cy = (camera.cy - gv.first) / gv.pitch;
    map.depth.assign((size_t)map.width * map.height, 0.0f);
    map.weight.assign(map.depth.size(), 0.0f);
    for (size_t i = 0; i < usable.size(); ++i) {
        const int u = (int)std::lround((us[i] - gu.first) / gu.pitch), v = (int)std::lround((vs[i] - gv.first) / gv.pitch);
        if (u < 0 || v < 0 || u >= map.width || v >= map.height) continue;
        const size_t pixel = (size_t)v * map.width + u;
        if (map.depth[pixel] == 0 || usable[i]->z < map.depth[pixel]) {  // nearest point wins
            map.depth[pixel] = usable[i]->z;
            map.weight[pixel] = usable[i]->w;
        }
    }
    return map;
}

}  // namespace parallax
