#ifndef ARCORE_GUIDANCE_H
#define ARCORE_GUIDANCE_H

#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace oc {

    // Scanning messages (scanner/.../main/ScanGuidance.java mirrors these values).
    enum ScanHint {
        HINT_NONE = 0,
        HINT_TOO_FAST = 1,          // ARCore says "excessive motion", or the camera moves/turns too fast
        HINT_TURNING = 2,           // the camera turns, and no new depth comes: that needs sideways motion
        HINT_FEW_FEATURES = 3,      // ARCore: insufficient features
        HINT_DARK = 4,              // ARCore: insufficient light
        HINT_LITTLE_DEPTH = 5,      // few confident raw depth pixels
        HINT_WAITING = 6            // the scan can't go on by itself after the position was lost
    };

    // Which message to show. Call Update() with every camera frame. Needs no ARCore, so that
    // engine/tests/scan_rules_test.cc can replay scans on the PC.
    class Guidance {
    public:
        struct Frame {
            int64_t time_ns = 0;
            bool tracking = false;
            ScanHint failure = HINT_NONE;   // what ARCore says while it does not track
            bool waiting = false;           // for a view of what is scanned already, to be sure of the position
            bool uses_depth = true;
            bool new_depth = false;         // a raw depth image that was not there before
            float coverage = 0;             // share of confident pixels in the raw depth images, smoothed
            glm::vec3 position = glm::vec3(0);
            glm::quat rotation = glm::quat(1, 0, 0, 0);
        };

        int Update(const Frame& f) {
            Move(f);
            const ScanHint wanted = Wanted(f);
            if (wanted != wanted_) {
                wanted_ = wanted;
                wanted_since_ = f.time_ns;
            }
            // "Turning" has waited for its time without depth already
            const int64_t hold = wanted == HINT_NONE ? kHideAfter : (wanted == HINT_TURNING ? 0 : kShowAfter);
            if ((wanted != shown_) && (f.time_ns - wanted_since_ >= hold) &&
                ((shown_ == HINT_NONE) || (f.time_ns - shown_since_ >= kShowAtLeast))) {
                shown_ = wanted;
                shown_since_ = f.time_ns;
            }
            return shown_;
        }

        // After a pause: forgets everything, nothing is shown.
        void Reset() { *this = Guidance(); }

        float AngularSpeed() const { return angular_speed_; }   // degrees/s, smoothed
        float LinearSpeed() const { return linear_speed_; }     // m/s, smoothed

    private:
        static constexpr int64_t kMs = 1000000;
        static constexpr int64_t kNoDepth = 600 * kMs;      // no new raw depth image for so long, and ...
        static constexpr float kTurned = 5;                 // ... turned by so many degrees since the last one
        static constexpr float kStill = 5;                  // degrees/s; a hand that holds still is slower
        static constexpr int64_t kForget = 2000 * kMs;      // held still for so long: the turn before does not matter
        static constexpr int64_t kWaiting = 3000 * kMs;     // the scan mostly goes on by itself before that
        static constexpr int64_t kShowAfter = 500 * kMs;    // a reason must last before its message comes
        static constexpr int64_t kHideAfter = 800 * kMs;    // more than kNoDepth: one depth image hides nothing
        static constexpr int64_t kShowAtLeast = 1500 * kMs; // time to read it, before nothing or another one

        static float Degrees(const glm::quat& a, const glm::quat& b) {
            return glm::degrees(2.0f * std::acos(glm::min(std::fabs(glm::dot(a, b)), 1.0f)));
        }

        void Move(const Frame& f) {
            // counted from when ARCore has nothing to complain about any more
            const bool failure = !f.tracking && (f.failure != HINT_NONE);
            if (!f.waiting || failure || (waiting_since_ == 0)) waiting_since_ = f.time_ns;
            if (!f.tracking) {
                tracking_since_ = 0;
                return;
            }
            if (tracking_since_ == 0) {
                tracking_since_ = depth_time_ = moving_time_ = f.time_ns;
                turned_from_ = f.rotation;
            } else if (f.time_ns > last_.time_ns) {
                const float dt = (f.time_ns - last_.time_ns) * 1e-9f;
                const float k = glm::min(dt / 0.3f, 1.0f);   // ~0.3 s smoothing
                linear_speed_ += (glm::distance(f.position, last_.position) / dt - linear_speed_) * k;
                angular_speed_ += (Degrees(f.rotation, last_.rotation) / dt - angular_speed_) * k;
            }
            last_ = f;
            if (f.new_depth) depth_time_ = f.time_ns;
            // the slow drift of a phone that is held still never adds up to a turn
            if (angular_speed_ >= kStill) moving_time_ = f.time_ns;
            const bool still = f.time_ns > moving_time_;
            const bool turned = Degrees(f.rotation, turned_from_) >= kTurned;
            if (f.new_depth || (still && !turned) || (f.time_ns - moving_time_ >= kForget)) turned_from_ = f.rotation;
        }

        ScanHint Wanted(const Frame& f) const {
            if (!f.tracking && (f.failure != HINT_NONE)) return f.failure;
            if (f.waiting) return f.time_ns - waiting_since_ >= kWaiting ? HINT_WAITING : HINT_NONE;
            if (!f.tracking) return HINT_NONE;
            const bool no_depth = f.uses_depth && (f.time_ns - depth_time_ >= kNoDepth);
            if (no_depth && (Degrees(f.rotation, turned_from_) >= kTurned)) return HINT_TURNING;
            if ((angular_speed_ > 50.0f) || (linear_speed_ > 0.6f)) return HINT_TOO_FAST;
            // without new depth the coverage is an old one, and a phone held still gets none: say nothing
            if (f.uses_depth && !no_depth && (f.time_ns - tracking_since_ > 3000 * kMs) && (f.coverage < 0.10f))
                return HINT_LITTLE_DEPTH;
            return HINT_NONE;
        }

        Frame last_;                                    // the last one with tracking
        float angular_speed_ = 0, linear_speed_ = 0;
        int64_t tracking_since_ = 0;                    // 0: not tracking
        int64_t waiting_since_ = 0;
        int64_t depth_time_ = 0;                        // when the last new raw depth image came
        int64_t moving_time_ = 0;                       // when the camera turned the last time
        glm::quat turned_from_ = glm::quat(1, 0, 0, 0); // the rotation at that time
        ScanHint wanted_ = HINT_NONE, shown_ = HINT_NONE;
        int64_t wanted_since_ = 0, shown_since_ = 0;
    };
}

#endif
