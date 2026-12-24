// Is the camera where it says it is? For going on with a scan after the tracking was lost. Overview: README.md.
// SPDX-FileCopyrightText: 2026 Parallax contributors
// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include <array>
#include <deque>

#include "engine.h"

namespace parallax {

// Compares the last depth images with the map. The position is sure if together they lie on the surfaces that are
// there already, and lie there clearly better than from 32 other positions around it (20 cm to every side, or turned
// by 10 degrees). The second part is what finds a wrong position: along a bare wall or floor every position fits.
class PositionCheck {
public:
    void Restart() { images_.clear(); }  // the camera jumped: the images before say nothing any more
    // One more depth image. True: the position is sure. An empty map fits to every position.
    bool Add(const Engine& map, const DepthMap& depth, const glm::mat4& camera_to_world);

    // Of the last images together, for the log. 1 = 100 %.
    float overlap = 0;    // depth where the map has seen something
    float agreement = 0;  // of that, on a surface of the map
    float elsewhere = 0;  // as much as that lies on surfaces from the best of the other positions

private:
    static constexpr int kImages = 8;           // about 1 s
    static constexpr float kOverlap = 0.3f;     // at least
    static constexpr float kAgreement = 0.75f;  // at least; the rest is noise, moved things and drift
    static constexpr float kElsewhere = 0.85f;  // at most; wrong positions of the scans by hand: 0.87 and more
    static constexpr int kPoints = 250;         // that the map knows, for each image: about a sixth of a full one
    struct Image {
        Engine::Fit here;
        std::array<int, 32> elsewhere;
    };
    std::deque<Image> images_;
};

}  // namespace parallax
