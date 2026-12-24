// Is the camera where it says it is? For going on with a scan after the tracking was lost. Overview: README.md.
// SPDX-FileCopyrightText: 2026 Parallax contributors
// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include <array>
#include <cstdint>
#include <deque>

#include "engine.h"

namespace parallax {

// Compares the last depth images with the map. The position is sure if together they lie on the surfaces that are
// there already, and clearly better than from other positions:
// - 32 far ones, 20 cm to every side or turned by 10 degrees: along a bare wall or floor every position fits.
// - 16 near ones, 10 cm up, down or to 8 level sides, or turned by 6 degrees around the middle of what the camera
//   sees. This finds small errors, and slides that a turn hides at the surfaces in view.
// Every image is another chance for a wrong position to look right. So that a long wait is not riskier than a short
// one, after kFirst images it must be sure twice in a row, from images that the two do not share.
// It rather says no: from the right place the depth of a phone, and ARCore after a loss, can be some cm off too.
class PositionCheck {
public:
    // A new wait begins.
    void Begin() {
        Restart();
        tried_ = 0;
    }
    // The camera jumped during the wait: the images before say nothing any more.
    void Restart() {
        images_.clear();
        fits_ = 0;
        sure = false;
    }
    // One more depth image. Returns `sure`. An empty map fits to every position.
    bool Add(const Engine& map, const DepthMap& depth, const glm::mat4& camera_to_world);

    bool sure = false;
    // Of the last images together, for the log. 1 = 100 %.
    float overlap = 0;    // depth where the map has seen something
    float agreement = 0;  // of that, on a surface of the map
    float elsewhere = 0;  // as much as that lies on surfaces from the best of the far positions
    float beside = 0;     // distance to the surfaces, divided by that from the best of the near positions

private:
    static constexpr int kImages = 8;           // about 1 s
    static constexpr float kOverlap = 0.3f;     // at least
    static constexpr float kAgreement = 0.75f;  // at least; the rest is noise, moved things and drift
    static constexpr float kElsewhere = 0.82f;  // at most
    static constexpr float kBeside = 0.86f;     // at most; both chosen with the scans by hand, docs/TESTING.md
    static constexpr int kFar = 32, kNear = 16;
    static constexpr int kFirst = 40;           // about 5 s
    static constexpr int kPoints = 250;         // that the map knows, for each image: about a sixth of a full one
    struct Image {
        Engine::Fit here;
        std::array<Engine::Fit, kFar + kNear> others;
    };
    std::deque<Image> images_;
    int tried_ = 0;      // images since the wait began
    uint32_t fits_ = 0;  // did the last images together fit? One bit for each image, the newest is the lowest
};

}  // namespace parallax
