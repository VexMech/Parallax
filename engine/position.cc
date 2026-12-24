// Is the camera where it says it is? Overview: position.h.
// SPDX-FileCopyrightText: 2026 Parallax contributors
// SPDX-License-Identifier: BSD-3-Clause
#include "position.h"

#include <algorithm>

#include <glm/gtc/matrix_transform.hpp>

namespace parallax {

bool PositionCheck::Add(const Engine& map, const DepthMap& depth, const glm::mat4& camera_to_world) {
    if (map.BlockCount() == 0) return true;
    Image image;
    image.here = map.Compare(depth, camera_to_world);
    size_t n = 0;
    for (int x = -1; x <= 1; ++x) for (int y = -1; y <= 1; ++y) for (int z = -1; z <= 1; ++z) {
        if (!x && !y && !z) continue;
        glm::mat4 moved = camera_to_world;
        moved[3] += glm::vec4(0.2f * glm::normalize(glm::vec3(x, y, z)), 0);
        image.elsewhere[n++] = map.Compare(depth, moved).close;
    }
    for (int axis = 0; axis < 3; ++axis) for (float angle : {-10.0f, 10.0f}) {
        glm::vec3 around(0);
        around[axis] = 1;
        glm::mat4 turned = glm::rotate(glm::mat4(1), glm::radians(angle), around) * camera_to_world;
        turned[3] = camera_to_world[3];
        image.elsewhere[n++] = map.Compare(depth, turned).close;
    }
    images_.push_back(image);
    if (images_.size() > (size_t)kImages) images_.pop_front();

    Image sum{};
    for (const Image& i : images_) {
        sum.here.points += i.here.points;
        sum.here.known += i.here.known;
        sum.here.close += i.here.close;
        for (size_t k = 0; k < n; ++k) sum.elsewhere[k] += i.elsewhere[k];
    }
    overlap = sum.here.known / std::max(1.0f, (float)sum.here.points);
    agreement = sum.here.close / std::max(1.0f, (float)sum.here.known);
    elsewhere = *std::max_element(sum.elsewhere.begin(), sum.elsewhere.end()) / std::max(1.0f, (float)sum.here.close);
    return images_.size() == (size_t)kImages && sum.here.known >= kPoints * kImages && overlap >= kOverlap &&
           agreement >= kAgreement && elsewhere <= kElsewhere;
}

}  // namespace parallax
