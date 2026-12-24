#ifndef THREAD_RECORDING_H
#define THREAD_RECORDING_H

#include <atomic>
#include <position.h>

namespace oc {

    // Does the scan record, wait, or pause? And is the position to be trusted, after ARCore lost it or the app was
    // away? Needs no ARCore, so that engine/tests/scan_rules_test.cc can test it.
    // The GL thread calls Frame() with every camera frame. What changes the state needs Reconstruction::binder_;
    // GetState(), Doubtful() and Changed() can be asked by any thread.
    class Recording {
    public:
        static constexpr float kJump = 25;      // ARCoreService::GetPoseDiff(), cm or degrees in one frame
        static constexpr float kSteady = 10;

        enum State { PAUSED, RECORDING, WAITING };  // JNI.java mirrors these
        /** WAITING: it was recording when the position was lost, and goes on by itself as soon as it is right. */
        State GetState() const { return running_ ? RECORDING : (goes_on_ ? WAITING : PAUSED); }
        /** It waits for a view of what is scanned already. After Home before the first frame there is nothing yet, and
         *  the first depth image ends the wait. */
        bool WaitsForPlace() const { return goes_on_ && scanned_; }
        /** Paused, and the scan may lie beside its place now: the user has to look before recording. */
        bool Doubtful() const { return doubtful_ && !goes_on_; }

        /** Remembers what happens until the worker is free for Decide(). */
        void Frame(bool tracking, float pose_diff) {
            if (tracked_ && !tracking) untracked_ = true;
            // after a jump the difference sinks slowly: only a rise is a new one
            if ((pose_diff >= kJump) && (pose_diff > pose_diff_)) jumped_ = true;
            if (pose_diff >= kSteady) moved_ = true;
            tracked_ = tracking;
            pose_diff_ = pose_diff;
        }
        /** ARCore starts again: it does not track yet, which is no loss. GL thread. */
        void CameraStarted() { tracked_ = false; }
        /** Something happened that Decide() has not seen yet. GL thread. */
        bool Undecided() const { return untracked_ || jumped_; }

        /** GL thread. `can_check`: jobs with NeedsCheck() can find out if the position is right. If not, only a
         *  jump stops the scan. `scanned`: the map holds something, to which the position could be wrong. */
        void Decide(bool can_check, bool scanned, parallax::PositionCheck& check) {
            scanned_ = scanned;
            const bool lost = jumped_ || (untracked_ && can_check);
            if (lost || moved_) {
                check.Restart();    // its images are from before, also those of a job that has just ended
            } else if (check.sure) {
                doubtful_ = false;
                if (goes_on_) {
                    running_ = changed_ = true;
                    goes_on_ = false;
                }
                check.Restart();
            }
            untracked_ = jumped_ = moved_ = false;
            if (lost && scanned) Stop(can_check, true, check);
        }
        /** GL thread, after Decide(). */
        bool NeedsCheck(bool can_check) const { return doubtful_ && !running_ && can_check && (pose_diff_ < kSteady); }

        /** The user presses the button, or a dialog pauses the scan: it does not go on by itself any more. */
        void Set(bool on) {
            if (on) doubtful_ = false;
            running_ = on;
            goes_on_ = false;
        }
        void SetPhotoMode(bool on) {
            photo_mode_ = on;
            Set(false);
        }
        /** A frame was added. */
        void Fused() {
            if (photo_mode_) running_ = false;
        }
        /** The app goes to the background. */
        void AppPaused(bool can_check, bool scanned, parallax::PositionCheck& check) {
            check.Restart();
            scanned_ = scanned;
            const bool active = running_ || goes_on_;
            if (can_check) Stop(true, scanned || active, check);
            running_ = false;
            changed_ = false;       // Main shows it anyway
        }
        /** The scan was cleared: there is nothing that the position could be wrong to. */
        void Cleared() { doubtful_ = goes_on_ = false; }

        /** Tells once that it stopped or went on, not by the user. */
        bool Changed() { return changed_.exchange(false); }

    private:
        void Stop(bool can_check, bool doubtful, parallax::PositionCheck& check) {
            if (!doubtful_) check.Begin();      // lost again while it waits: still the same wait
            goes_on_ = (running_ || goes_on_) && can_check && !photo_mode_;
            doubtful_ = doubtful;
            if (running_) changed_ = true;
            running_ = false;
        }

        std::atomic<bool> running_{false}, goes_on_{false}, doubtful_{false}, changed_{false}, scanned_{false};
        bool photo_mode_ = false;                                       // binder_
        bool tracked_ = false;                                          // GL thread, like the next ones
        bool untracked_ = false, jumped_ = false, moved_ = false;       // since the last Decide()
        float pose_diff_ = 0;
    };
}

#endif
