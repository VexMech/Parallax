// Is the camera where it says it is? Overview: position.h.
// SPDX-FileCopyrightText: 2026 Parallax contributors
// SPDX-License-Identifier: BSD-3-Clause
#include "position.h"

#include <algorithm>

#include <glm/gtc/matrix_transform.hpp>

namespace parallax {

namespace {
glm::mat4 Moved(glm::mat4 pose, const glm::vec3& by) {
    pose[3] += glm::vec4(by, 0);
    return pose;
}
glm::mat4 Turned(const glm::mat4& pose, int axis, float degrees, const glm::vec3& centre) {
    glm::vec3 around(0);
    around[axis] = 1;
    const glm::mat4 turn = glm::rotate(glm::mat4(1), glm::radians(degrees), around);
    return Moved(turn * Moved(pose, -centre), centre);
}
}  // namespace

bool PositionCheck::Add(const Engine& map, const DepthMap& depth, const glm::mat4& camera_to_world) {
    if (map.BlockCount() == 0) return sure = true;
    Image image;
    image.here = map.Compare(depth, camera_to_world);
    size_t n = 0;
    const auto other = [&](const glm::mat4& pose) { image.others[n++] = map.Compare(depth, pose); };
    for (int x = -1; x <= 1; ++x) for (int y = -1; y <= 1; ++y) for (int z = -1; z <= 1; ++z)
        if (x || y || z) other(Moved(camera_to_world, 0.2f * glm::normalize(glm::vec3(x, y, z))));
    for (int axis = 0; axis < 3; ++axis) for (float angle : {-10.0f, 10.0f})
        other(Turned(camera_to_world, axis, angle, glm::vec3(camera_to_world[3])));
    for (int axis = 0; axis < 3; ++axis) for (float side : {-1.0f, 1.0f}) {
        glm::vec3 by(0);
        by[axis] = 0.1f * side;
        other(Moved(camera_to_world, by));
        other(Turned(camera_to_world, axis, 6 * side, image.here.middle));
    }
    // between the axes too: which way they point to the walls is chance
    for (float x : {-1.0f, 1.0f}) for (float z : {-1.0f, 1.0f})
        other(Moved(camera_to_world, 0.1f * glm::normalize(glm::vec3(x, 0, z))));
    images_.push_back(image);
    if (images_.size() > (size_t)kImages) images_.pop_front();

    Image sum{};
    const auto add = [](Engine::Fit& to, const Engine::Fit& fit) {
        to.points += fit.points;
        to.known += fit.known;
        to.close += fit.close;
        to.distance += fit.distance;
    };
    for (const Image& i : images_) {
        add(sum.here, i.here);
        for (size_t k = 0; k < n; ++k) add(sum.others[k], i.others[k]);
    }
    int far_close = 0;
    for (int k = 0; k < kFar; ++k) far_close = std::max(far_close, sum.others[k].close);
    // a point that is known from one position but hidden behind a wall from another one is as wrong as can be there
    int known = sum.here.known;
    for (int k = kFar; k < kFar + kNear; ++k) known = std::max(known, sum.others[k].known);
    const auto distance = [&](const Engine::Fit& fit) { return fit.distance + (known - fit.known) * Engine::Fit::kFarthest; };
    double near_distance = distance(sum.others[kFar]);
    for (int k = kFar + 1; k < kFar + kNear; ++k) near_distance = std::min(near_distance, distance(sum.others[k]));
    overlap = sum.here.known / std::max(1.0f, (float)sum.here.points);
    agreement = sum.here.close / std::max(1.0f, (float)sum.here.known);
    elsewhere = far_close / std::max(1.0f, (float)sum.here.close);
    beside = (float)(distance(sum.here) / std::max(1e-6, near_distance));
    const bool fits = images_.size() == (size_t)kImages && sum.here.known >= kPoints * kImages && overlap >= kOverlap &&
                      agreement >= kAgreement && elsewhere <= kElsewhere && beside <= kBeside;
    fits_ = fits_ << 1 | (fits ? 1 : 0);
    ++tried_;
    return sure = fits && (tried_ <= kFirst || (fits_ >> kImages & 1));
}

}  // namespace parallax
