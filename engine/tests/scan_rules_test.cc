// Tests of what the live scan decides by itself: which message it shows (common/arcore/guidance.h), whether it records,
// waits or pauses (common/thread/recording.h), and whether the position is right after the tracking was lost (position.h).
// scan_rules_test [FOLDER [all]]: also replays the stored scans in FOLDER/20261224_hand and FOLDER/20261208_0343_capture,
// as far as they are there (docs/TESTING.md). They show a private home and are not in git. That takes about a minute;
// with "all" it tries twice as many wrong positions. Exit code 0 = all passed.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include "../../common/arcore/guidance.h"
#include "../../common/thread/recording.h"
#include "../../tools/engine_eval/src/dataset.h"
#include "position.h"

using namespace oc;

static int failures = 0;
#define CHECK(condition) \
    do { if (!(condition)) { failures++; printf("  FAILED line %d: %s\n", __LINE__, #condition); } } while (0)

struct Shown {
    int hint;
    double from, to;  // seconds
};

// 30 camera frames per second from `from` to `to`. `look` fills in what the camera does at a time; it gets the
// time of the frame before too. Returns the messages in turn.
using Look = std::function<void(double before, double now, Guidance::Frame&)>;
static std::vector<Shown> Play(Guidance& guidance, double from, double to, const Look& look) {
    std::vector<Shown> shown;
    int last = HINT_NONE;
    for (double t = from; t < to; t += 1 / 30.0) {
        Guidance::Frame f;
        f.time_ns = (int64_t)(t * 1e9);
        f.tracking = true;
        f.coverage = 0.5f;
        look(t - 1 / 30.0, t, f);
        const int hint = guidance.Update(f);
        if (hint != HINT_NONE && hint != last) shown.push_back({hint, t, to});
        if (last != HINT_NONE && hint != last) shown[shown.size() - (hint == HINT_NONE ? 1 : 2)].to = t;
        last = hint;
    }
    return shown;
}

static void Print(const std::vector<Shown>& shown) {
    for (const Shown& s : shown) printf("  message %d from %.2f to %.2f s\n", s.hint, s.from, s.to);
}

static glm::quat Yaw(double degrees) { return glm::angleAxis((float)glm::radians(degrees), glm::vec3(0, 1, 0)); }
static bool Every(double seconds, double before, double now) { return (int)(before / seconds) != (int)(now / seconds); }

static void TestTurning() {
    Guidance guidance;
    // depth until 5 s, then the camera turns at 20 degrees/s without any until 8 s
    const auto shown = Play(guidance, 1, 12, [](double before, double now, Guidance::Frame& f) {
        f.rotation = Yaw(20 * now);
        f.new_depth = (now < 5 || now > 8) && Every(0.1, before, now);
    });
    Print(shown);
    CHECK(shown.size() == 1 && shown[0].hint == HINT_TURNING);
    CHECK(shown[0].from > 5.5 && shown[0].from < 5.7);
    CHECK(shown[0].to > 8 && shown[0].to < 9);
}

static void TestStill() {
    // no depth at all: held still with a trembling hand that drifts by 2 degrees/s, then moved sideways
    Guidance guidance;
    const auto shown = Play(guidance, 1, 60, [](double, double now, Guidance::Frame& f) {
        f.coverage = 0;
        f.rotation = Yaw(2 * now + 0.1 * sin(now * 40));
        if (now > 50) f.position.x = (float)(0.2 * (now - 50));
    });
    CHECK(shown.empty());

    // a turn of 40 degrees without depth, then held still for a minute: the message goes away
    guidance.Reset();
    const auto after_turn = Play(guidance, 1, 70, [](double before, double now, Guidance::Frame& f) {
        f.rotation = Yaw(20 * glm::clamp(now, 3.0, 5.0) + 2 * now + 0.1 * sin(now * 40));
        f.new_depth = now < 3 && Every(0.1, before, now);
    });
    Print(after_turn);
    CHECK(after_turn.size() == 1 && after_turn[0].hint == HINT_TURNING && after_turn[0].to > 5 && after_turn[0].to < 9);
}

static void TestNoFlicker() {
    // turning, and only one depth image per second: one message all the time
    Guidance guidance;
    auto shown = Play(guidance, 1, 10, [](double before, double now, Guidance::Frame& f) {
        f.rotation = Yaw(20 * now);
        f.new_depth = Every(1, before, now);
    });
    Print(shown);
    CHECK(shown.size() == 1 && shown[0].hint == HINT_TURNING);

    // the reason changes every 0.7 s: every message stays for 1.5 s
    guidance.Reset();
    shown = Play(guidance, 1, 30, [](double, double now, Guidance::Frame& f) {
        f.tracking = false;
        f.failure = (int)(now / 0.7) % 2 ? HINT_DARK : HINT_FEW_FEATURES;
    });
    CHECK(shown.size() >= 2);
    for (const Shown& s : shown) CHECK(s.to - s.from >= 1.45 || &s == &shown.back());

    // a short turn: long enough to be read
    guidance.Reset();
    shown = Play(guidance, 1, 10, [](double before, double now, Guidance::Frame& f) {
        f.rotation = Yaw(20 * glm::clamp(now, 3.0, 4.0));
        f.new_depth = (now < 3 || now > 3.7) && Every(0.1, before, now);
    });
    CHECK(shown.size() == 1 && shown[0].to - shown[0].from >= 1.45 && shown[0].to - shown[0].from < 1.6);
}

static void TestOtherMessages() {
    Guidance guidance;
    // covered from 5 to 9 s
    auto shown = Play(guidance, 1, 15, [](double before, double now, Guidance::Frame& f) {
        f.tracking = now < 5 || now > 9;
        f.failure = HINT_DARK;
        f.new_depth = f.tracking && Every(0.1, before, now);
    });
    CHECK(shown.size() == 1 && shown[0].hint == HINT_DARK && shown[0].from < 5.6 && shown[0].to > 9 && shown[0].to < 10);
    // depth comes, but nearly nothing is sure
    guidance.Reset();
    shown = Play(guidance, 1, 15, [](double before, double now, Guidance::Frame& f) {
        f.new_depth = Every(0.1, before, now);
        f.coverage = 0.05f;
    });
    CHECK(shown.size() == 1 && shown[0].hint == HINT_LITTLE_DEPTH && shown[0].from > 4);
    // turning fast with depth
    guidance.Reset();
    shown = Play(guidance, 1, 5, [](double before, double now, Guidance::Frame& f) {
        f.rotation = Yaw(80 * now);
        f.new_depth = Every(0.1, before, now);
    });
    CHECK(shown.size() == 1 && shown[0].hint == HINT_TOO_FAST);
    // no Depth API: nothing about depth
    guidance.Reset();
    shown = Play(guidance, 1, 15, [](double, double now, Guidance::Frame& f) {
        f.uses_depth = false;
        f.coverage = 0;
        f.rotation = Yaw(20 * now);
    });
    CHECK(shown.empty());
}

static void TestWaiting() {
    // covered at 5 s, tracking is back at 9 s, the scan goes on at 16 s: no "move sideways" meanwhile
    Guidance guidance;
    const auto shown = Play(guidance, 1, 25, [](double before, double now, Guidance::Frame& f) {
        f.tracking = now < 5 || now > 9;
        f.failure = f.tracking ? HINT_NONE : HINT_DARK;
        f.waiting = now > 5 && now < 16;
        f.rotation = Yaw(20 * glm::clamp(now, 5.0, 16.0));
        f.new_depth = !f.waiting && Every(0.1, before, now);
    });
    Print(shown);
    CHECK(shown.size() == 2 && shown[0].hint == HINT_DARK && shown[1].hint == HINT_WAITING);
    CHECK(shown.back().from > 12 && shown.back().from < 13 && shown.back().to > 16 && shown.back().to < 17);
    // it goes on after 2 s: no message
    guidance.Reset();
    CHECK(Play(guidance, 1, 10, [](double before, double now, Guidance::Frame& f) {
        f.waiting = now > 5 && now < 7;
        f.new_depth = Every(0.1, before, now);
    }).empty());
}

// ---- Recording, waiting, paused ----

// The app without ARCore: camera frames, and jobs that end with the given answer.
struct Phone {
    Recording recording;
    parallax::PositionCheck check;
    bool can_check = true, scanned = true, tracking = true;
    float diff = 1;
    void Frames(int n) {
        for (int i = 0; i < n; ++i) {
            recording.Frame(tracking, diff);
            diff = std::max(1.0f, diff * 0.95f);
        }
    }
    void Decide(int frames = 1) {  // the worker is free after so many frames
        Frames(frames);
        recording.Decide(can_check, scanned, check);
    }
    void Prove() {
        CHECK(recording.NeedsCheck(can_check));
        check.sure = true;
        Decide();
    }
    void Settle() { for (int i = 0; i < 100; ++i) Decide(); }
    bool Is(Recording::State state, bool doubtful) const { return recording.GetState() == state && recording.Doubtful() == doubtful; }
};

static void TestRecording() {
    {   // lost, back, proven: goes on; Main hears of both once
        Phone p;
        p.Decide();
        p.recording.Set(true);
        p.Decide(5);
        CHECK(p.Is(Recording::RECORDING, false) && !p.recording.Changed() && !p.recording.NeedsCheck(true));
        p.tracking = false;
        p.Decide();
        CHECK(p.Is(Recording::WAITING, false) && p.recording.Changed() && !p.recording.Changed());
        CHECK(p.recording.WaitsForPlace());
        p.tracking = true;
        p.diff = 60;
        p.Decide();
        CHECK(!p.recording.NeedsCheck(true));  // not steady yet
        p.Settle();
        p.Prove();
        CHECK(p.Is(Recording::RECORDING, false) && p.recording.Changed() && !p.recording.Changed());
    }
    for (int button = 0; button < 2; ++button) {  // a press while it waits: records, or stays paused (Undo, Save, Clear)
        Phone p;
        p.recording.Set(true);
        p.diff = 30;
        p.Decide();
        CHECK(p.Is(Recording::WAITING, false));
        p.recording.Set(button);
        p.Settle();
        CHECK(button ? p.Is(Recording::RECORDING, false) : p.Is(Recording::PAUSED, true));
        if (!button) p.Prove();  // the message goes away, but it does not record
        CHECK(button ? p.Is(Recording::RECORDING, false) : p.Is(Recording::PAUSED, false));
    }
    for (bool photo : {false, true}) {  // lost while paused by hand, or between two photos
        Phone p;
        p.recording.SetPhotoMode(photo);
        p.Decide();
        p.tracking = false;
        p.Decide(20);
        p.tracking = true;
        p.diff = 50;
        p.Settle();
        CHECK(p.Is(Recording::PAUSED, true) && !p.recording.Changed());
        p.recording.Set(true);  // the user has looked
        p.Decide();
        CHECK(p.Is(Recording::RECORDING, false));
        p.recording.Fused();
        CHECK(p.Is(photo ? Recording::PAUSED : Recording::RECORDING, false));
        p.recording.Set(false);
        p.diff = 50;
        p.Settle();
        CHECK(p.Is(Recording::PAUSED, true));
        p.Prove();
        CHECK(p.Is(Recording::PAUSED, false) && !p.recording.Changed());
    }
    {   // a photo while ARCore does not track, and then it comes back somewhere else: not taken
        Phone p;
        p.recording.SetPhotoMode(true);
        p.Decide();
        p.tracking = false;
        p.Decide();
        p.recording.Set(true);
        p.Decide(10);
        p.tracking = true;
        p.diff = 50;
        p.Decide();
        CHECK(p.Is(Recording::PAUSED, true));
        // photo mode does not leave the recording on
        Phone q;
        q.recording.Set(true);
        q.recording.SetPhotoMode(true);
        CHECK(q.Is(Recording::PAUSED, false));
    }
    for (bool was : {false, true}) {  // Home and back
        Phone p;
        p.Decide();
        p.recording.Set(was);
        p.recording.AppPaused(true, true, p.check);
        CHECK(was ? p.Is(Recording::WAITING, false) : p.Is(Recording::PAUSED, true));
        p.recording.CameraStarted();
        p.tracking = false;
        p.Decide();
        p.recording.Set(true);  // pressed before ARCore tracks: that it does not is no new loss
        p.Decide(5);
        CHECK(p.Is(Recording::RECORDING, false));
    }
    {   // a press while the difference sinks after a jump stays, a new jump stops it
        Phone p;
        p.recording.Set(true);
        p.diff = 100;
        p.Decide();
        p.recording.Set(true);
        p.Decide(5);
        CHECK(p.diff > Recording::kJump && p.Is(Recording::RECORDING, false));
        p.diff = 110;
        p.Decide();
        CHECK(p.Is(Recording::WAITING, false));
    }
    {   // moved by 15 cm while the last job of a check runs: its answer is about another place
        Phone p;
        p.recording.Set(true);
        p.diff = 30;
        p.Settle();
        p.check.sure = true;
        p.Frames(2);
        p.diff = 15;
        p.Frames(1);
        p.diff = 1;
        p.Decide(1);
        CHECK(p.Is(Recording::WAITING, false) && !p.check.sure);
    }
    {   // without the Depth API: only a jump stops it, for good
        Phone p;
        p.can_check = false;
        p.Decide();
        p.recording.Set(true);
        p.tracking = false;
        p.Decide();
        p.tracking = true;
        p.Decide();
        CHECK(p.Is(Recording::RECORDING, false));
        p.diff = 30;
        p.Decide();
        CHECK(p.Is(Recording::PAUSED, true) && !p.recording.NeedsCheck(false) && p.recording.Changed());
        p.recording.Set(true);
        p.recording.AppPaused(false, true, p.check);
        CHECK(p.Is(Recording::PAUSED, false));
    }
    {   // nothing scanned: nothing to be wrong to
        Phone p;
        p.scanned = false;
        p.recording.Set(true);
        p.diff = 100;
        p.Decide();
        CHECK(p.Is(Recording::RECORDING, false));
        p.recording.AppPaused(true, false, p.check);
        CHECK(p.Is(Recording::WAITING, false) && !p.recording.WaitsForPlace());  // no "point at something scanned"
        p.Settle();
        p.Prove();  // an empty map is always right
        CHECK(p.Is(Recording::RECORDING, false));
        p.recording.Set(false);
        p.recording.AppPaused(true, false, p.check);
        CHECK(p.Is(Recording::PAUSED, false));
        // cleared while in doubt
        p.scanned = true;
        p.diff = 50;
        p.Settle();
        CHECK(p.Is(Recording::PAUSED, true));
        p.recording.Cleared();
        CHECK(p.Is(Recording::PAUSED, false));
    }
}

// ---- Is the position right? ----

struct View {
    glm::mat4 pose;
    parallax::DepthMap depth;
};

// What a camera sees in a room of 4 x 2.5 x 5 m with a cupboard, a chest and a box; or only an endless wall.
static View Room(glm::vec3 from, glm::vec3 to, bool wall_only = false) {
    const glm::vec3 z = glm::normalize(to - from), x = glm::normalize(glm::cross(glm::vec3(0, 1, 0), z));
    View view;
    view.pose = glm::mat4(glm::vec4(x, 0), glm::vec4(glm::cross(z, x), 0), glm::vec4(z, 0), glm::vec4(from, 1));
    parallax::DepthMap& map = view.depth;
    map.camera = {100, 100, 45, 80};
    map.width = 90;
    map.height = 160;
    for (int v = 0; v < map.height; ++v) for (int u = 0; u < map.width; ++u) {
        const glm::vec3 ray = glm::mat3(view.pose) * glm::vec3((u - 45) / 100.0f, (v - 80) / 100.0f, 1);
        float d = 1e9f;
        const glm::vec3 half(2, 1.25f, 2.5f);
        for (int k = 0; k < 3; ++k) {
            if (wall_only && (k != 2 || ray.z <= 0)) continue;
            if (ray[k] != 0) d = std::min(d, ((ray[k] > 0 ? half[k] : -half[k]) - from[k]) / ray[k]);
        }
        const glm::vec3 things[][2] = {{{-0.4f, -1.25f, 1.7f}, {0.5f, 0.6f, 2.5f}},
                                       {{1.3f, -1.25f, 0.9f}, {2, -0.4f, 1.7f}}, {{0.3f, -1.25f, 0.8f}, {0.8f, -0.7f, 1.2f}}};
        for (const auto& [low, high] : things) {
            float in = 0, out = 1e9f;
            for (int k = 0; k < 3; ++k) {
                const float a = (low[k] - from[k]) / ray[k], b = (high[k] - from[k]) / ray[k];
                in = std::max(in, std::min(a, b));
                out = std::min(out, std::max(a, b));
            }
            if (!wall_only && in < out) d = std::min(d, in);
        }
        map.depth.push_back(d < 1e8f ? d : 0);
        map.weight.push_back(d < 1e8f ? 1.0f : 0.0f);
    }
    return view;
}

static glm::mat4 Shift(glm::vec3 by) { return glm::translate(glm::mat4(1), by); }
static glm::mat4 Turn(float degrees, glm::vec3 around, glm::vec3 centre) {
    return Shift(centre) * glm::rotate(glm::mat4(1), glm::radians(degrees), around) * Shift(-centre);
}

// How many images it takes until the position is sure, if every pose is wrong in the same way; 0 = never.
static int ImagesUntilSure(const parallax::Engine& map, const std::vector<View>& views, size_t first, size_t count, const glm::mat4& error) {
    parallax::PositionCheck check;
    for (size_t i = first; i < std::min(first + count, views.size()); ++i)
        if (check.Add(map, views[i].depth, error * views[i].pose)) return (int)(i - first + 1);
    return 0;
}

static void TestPosition() {
    parallax::Settings settings;
    std::vector<View> views, walls;
    for (int i = 0; i < 20; ++i) {
        const glm::vec3 from(0.03f * i - 1.2f, 0, 0.02f * i), to(0.9f, -0.7f, 1.6f);
        views.push_back(Room(from, to));
        walls.push_back(Room(from, to, true));
    }
    parallax::Engine room(settings), wall(settings), nothing(settings);
    for (int i = 0; i < 10; ++i) {
        room.Integrate(views[i].depth, parallax::ColourImage(), views[i].pose);
        wall.Integrate(walls[i].depth, parallax::ColourImage(), walls[i].pose);
    }
    CHECK(ImagesUntilSure(room, views, 10, 10, glm::mat4(1)) == 8);
    CHECK(ImagesUntilSure(room, views, 10, 10, Shift(glm::vec3(0.02f, 0.02f, 0.02f))) == 8);
    for (int axis = 0; axis < 3; ++axis) for (float by : {-0.5f, -0.2f, -0.1f, 0.1f, 0.2f, 0.5f}) {
        glm::vec3 shift(0);
        shift[axis] = by;
        CHECK(!ImagesUntilSure(room, views, 10, 10, Shift(shift)));
        CHECK(!ImagesUntilSure(room, views, 10, 10, Turn(by * 40, glm::vec3(0, 1, 0), views[10].pose[3])));
    }
    CHECK(!ImagesUntilSure(room, views, 10, 10, Shift(glm::vec3(20, 0, 0))));  // nothing known there
    // a bare wall fits from everywhere along it, so it proves nothing, even at the right place
    CHECK(!ImagesUntilSure(wall, walls, 10, 10, glm::mat4(1)));
    CHECK(!ImagesUntilSure(wall, walls, 10, 10, Shift(glm::vec3(0.3f, 0, 0))));
    // before anything is scanned every position is right
    CHECK(ImagesUntilSure(nothing, views, 0, 10, glm::mat4(1)) == 1);

    // a jump: the images before it do not count
    parallax::PositionCheck check;
    for (int i = 0; i < 7; ++i) CHECK(!check.Add(room, views[i].depth, views[i].pose));
    check.Restart();
    for (int i = 0; i < 7; ++i) CHECK(!check.Add(room, views[i].depth, views[i].pose));
    CHECK(check.Add(room, views[7].depth, views[7].pose));

    // a long wait: later it must be sure twice, with 8 images each. A second loss during the wait does not start it again,
    // a new wait does.
    Recording recording;
    const auto jump = [&] {
        recording.Frame(true, 1);
        recording.Frame(true, 50);
        recording.Decide(true, true, check);
        CHECK(recording.GetState() == Recording::WAITING);
    };
    const auto images_until_sure = [&] {
        for (int i = 0; i < 30; ++i) if (check.Add(room, views[10 + i % 10].depth, views[10 + i % 10].pose)) return i + 1;
        return 0;
    };
    recording.Set(true);
    jump();
    for (int i = 0; i < 40; ++i) CHECK(!check.Add(room, views[10 + i % 10].depth, Shift(glm::vec3(0.3f, 0, 0)) * views[10 + i % 10].pose));
    jump();
    CHECK(images_until_sure() == 16);
    recording.Frame(true, 1);
    recording.Decide(true, true, check);
    CHECK(recording.GetState() == Recording::RECORDING);
    jump();
    CHECK(images_until_sure() == 8);
}

// ---- The scans by hand ----

static double Seconds(const std::string& line) {  // of the day; "12-24 01:28:25.478 ..."
    int h = 0, m = 0;
    double s = 0;
    return sscanf(line.c_str(), "%*d-%*d %d:%d:%lf", &h, &m, &s) == 3 ? h * 3600 + m * 60 + s : -1;
}
static std::string Clock(double s) {
    char text[32];
    snprintf(text, sizeof text, "%02d:%02d:%04.1f", (int)(s / 3600), (int)(s / 60) % 60, s - 60 * (int)(s / 60));
    return text;
}

struct Pose {
    double time;
    glm::vec3 position;
    glm::quat rotation;
};

// The fused frames of the room scan stand for its raw depth images (the log does not have the others); between
// them the camera is taken to turn evenly.
static void ReplayRoom(const std::string& folder) {
    const eval::Dataset data(folder + "/room_012856.dataset");
    std::vector<Pose> poses;
    for (int i = 0; data.HasPose(i); ++i) {
        eval::Mat4 m;
        CHECK(data.ReadColorPose(i, m));
        glm::mat3 r;
        for (int c = 0; c < 3; ++c) for (int k = 0; k < 3; ++k) r[c][k] = m.m[c][k];
        poses.push_back({data.ReadFrameInfo(i).v[0], glm::vec3(m.m[3][0], m.m[3][1], m.m[3][2]), glm::quat_cast(r)});
    }
    // the clock of the log: the job of a frame ends a few ms after the frame
    double offset = 1e9;
    std::ifstream log(folder + "/scan1.txt");
    for (std::string line; std::getline(log, line);) {
        const size_t at = line.find("3DScanJob: frame ");
        if (at == std::string::npos) continue;
        const size_t frame = atoi(line.c_str() + at + 17);
        if (frame < poses.size()) offset = std::min(offset, Seconds(line) - poses[frame].time);
    }
    CHECK(poses.size() == 587 && offset < 1e8);
    if (poses.size() != 587 || offset >= 1e8) return;

    Guidance guidance;
    size_t next = 0;
    const auto shown = Play(guidance, poses[0].time + 0.001, poses.back().time, [&](double, double now, Guidance::Frame& f) {
        while (poses[next].time <= now) { next++; f.new_depth = true; }
        const Pose& a = poses[next - 1];
        const Pose& b = poses[next];
        const float k = (float)((now - a.time) / (b.time - a.time));
        f.position = glm::mix(a.position, b.position, k);
        f.rotation = glm::slerp(a.rotation, b.rotation, k);
    });
    double total = 0;
    int turning = 0;
    const Shown* ceiling = nullptr;
    for (const Shown& s : shown) {
        printf("  message %d at %s for %.1f s\n", s.hint, Clock(s.from + offset).c_str(), s.to - s.from);
        turning += s.hint == HINT_TURNING;
        total += s.hint == HINT_TURNING ? s.to - s.from : 0;
        if (s.hint == HINT_TURNING && Clock(s.from + offset) > "01:28:25.4" && Clock(s.from + offset) < "01:28:27.7") ceiling = &s;
    }
    printf("  \"move sideways\" %d times, %.1f of %.0f s\n", turning, total, poses.back().time - poses[0].time);
    CHECK(ceiling && Clock(ceiling->from + offset) < "01:28:26.5");  // depth came back at 27.7
    CHECK(turning <= 9);
}

// The log says once per second how fast the camera turned and how many depth images came. The worst case for a phone
// that is held still: all of the trembling goes the same way.
static void ReplayWaiting(const std::string& folder) {
    struct Second { double time, depth, speed; };
    std::vector<Second> seconds;
    std::ifstream log(folder + "/scan2_all.txt");
    for (std::string line; std::getline(log, line);) {
        const size_t depth = line.find("raw depth new "), speed = line.find("| ang ");
        if (line.find("3DScanDepth: fps") == std::string::npos || depth == std::string::npos || speed == std::string::npos) continue;
        const double t = Seconds(line);
        if (t > 6042 && t < 6073) seconds.push_back({t, atof(line.c_str() + depth + 14), atof(line.c_str() + speed + 6)});
    }
    CHECK(seconds.size() > 25);
    if (seconds.size() <= 25) return;
    Guidance guidance;
    size_t now_in = 0;
    double angle = 0, images = 0;
    const auto shown = Play(guidance, seconds[0].time, seconds.back().time, [&](double, double now, Guidance::Frame& f) {
        while (seconds[now_in].time < now) now_in++;
        angle += seconds[now_in].speed / 30;
        const double before = images;
        images += seconds[now_in].depth / 30;
        f.new_depth = (int)before != (int)images;
        f.rotation = Yaw(angle);
    });
    for (const Shown& s : shown) printf("  message %d at %s for %.1f s\n", s.hint, Clock(s.from).c_str(), s.to - s.from);
    // the only turn: 65-75 degrees/s from 01:41:00 to 01:41:02
    for (const Shown& s : shown) CHECK(Clock(s.from) > "01:41:00" && Clock(s.to) < "01:41:06");
    CHECK(!shown.empty());
}

static std::vector<View> ReadViews(const std::string& dataset) {
    const eval::Dataset data(dataset);
    std::vector<View> views;
    for (int i = 0; data.HasPose(i); ++i) {
        View view;
        eval::Mat4 m;
        data.ReadColorPose(i, m);
        for (int c = 0; c < 4; ++c) for (int k = 0; k < 4; ++k) view.pose[c][k] = m.m[c][k];
        const eval::FrameInfo info = data.ReadFrameInfo(i);
        const std::vector<eval::Point> points = data.ReadPointCloud(i);
        view.depth = parallax::DepthFromPoints((const glm::vec4*)points.data(), points.size(),
                                               {(float)info.v[4], (float)info.v[5], (float)info.v[2], (float)info.v[3]});
        views.push_back(std::move(view));
    }
    return views;
}

static glm::vec3 Level(float degrees) { return glm::vec3(cos(glm::radians(degrees)), 0, sin(glm::radians(degrees))); }

// The map of the frames before a place; then the next frames, where they are and at wrong positions: does the check
// tell them apart? The first three places are the real breaks of the scans. The limits of the check were chosen at
// other places and in other directions of the same scans (docs/TESTING.md).
static void ReplayPositions(const std::string& folder, bool all) {
    struct Place { std::string dataset; size_t frame; bool long_wait; };
    const std::string hand = "20261224_hand/", a = "20261208_0343_capture/A_dataset/dataset", b = "20261208_0343_capture/B_dataset/20261208_035636.dataset";
    const std::string lost1 = hand + "lost_014139.dataset", lost2 = hand + "lost_014412.dataset", room = hand + "room_012856.dataset";
    std::vector<Place> places = {{lost1, 200}, {lost2, 117}, {lost2, 198}, {lost1, 85}, {lost1, 130}, {lost2, 85},
                                 {room, 85}, {room, 171}, {room, 195}, {room, 265}, {room, 355}, {room, 445}, {room, 495},
                                 {a, 90}, {a, 150}, {a, 210}, {b, 90}, {b, 210}, {b, 330}, {b, 570},
                                 {room, 310, true}, {a, 80, true}, {b, 390, true}};
    std::map<std::string, std::vector<View>> scans;
    for (const Place& p : places) if (!scans.count(p.dataset)) scans[p.dataset] = ReadViews(folder + "/" + p.dataset);
    for (const auto& scan : scans) if (scan.second.empty()) printf("  SKIPPED: %s is not here\n", scan.first.c_str());
    places.erase(std::remove_if(places.begin(), places.end(), [&](const Place& p) { return scans[p.dataset].size() <= p.frame; }), places.end());
    if (places.empty()) return;

    // every error at the scan as a whole: level slides, turns around the camera or around the middle of what it sees, both
    enum Centre { CAMERA, VIEW };
    struct Error { std::string name; int size; glm::vec3 shift; float degrees; int axis; Centre centre; bool long_wait; int direction = 0; };
    std::vector<Error> errors;
    for (int cm : {5, 8, 10, 12, 15, 20, 30}) for (int k = 0; k < 12; ++k)
        errors.push_back({"slide " + std::to_string(cm) + " cm", cm, cm * 0.01f * Level(30 * k + 10.0f), 0, 1, CAMERA, cm <= 15 && cm != 12, k});
    for (int cm : {10, 20}) for (float up : {-0.01f, 0.01f})
        errors.push_back({"up or down " + std::to_string(cm) + " cm", cm, glm::vec3(0, cm * up, 0), 0, 1, CAMERA, false});
    for (Centre centre : {CAMERA, VIEW}) for (int degrees : {3, 5, 8}) for (int axis = 0; axis < 3; ++axis) for (float side : {-1.0f, 1.0f})
        errors.push_back({"turn " + std::to_string(degrees) + (centre == VIEW ? ", middle of view" : ", camera"), degrees == 8 ? 20 : degrees == 5 ? 10 : 5,
                          glm::vec3(0), degrees * side, axis, centre, centre == VIEW && degrees > 3});
    for (glm::ivec2 e : {glm::ivec2(8, 4), glm::ivec2(15, 4), glm::ivec2(30, 8)}) for (int k = 0; k < 12; ++k)
        errors.push_back({"slide " + std::to_string(e.x) + " cm, turn " + std::to_string(e.y) + ", view", e.x, e.x * 0.01f * Level(30 * k + 10.0f),
                          k % 4 < 2 ? 1.0f * e.y : -1.0f * e.y, 1, VIEW, e.x == 8, k});
    for (float back : {0.2f, 0.25f, 0.3f}) errors.push_back({"along z 20, 25, 30 cm", 20, glm::vec3(0, 0, -back), 0, 1, CAMERA, false});
    errors.push_back({"30 m", 3000, glm::vec3(0, 0, 30), 0, 1, CAMERA, false});

    struct Count { int sure = 0, of = 0; };
    struct Result { int voxel; size_t place; int right; double ms; std::vector<int> sure; };  // -1: not tried
    std::vector<Result> results;
    for (int voxel : {4, 2, 8}) for (size_t p = 0; p < places.size(); ++p)
        if (voxel < 8 || (places[p].dataset != room && p < 3)) results.push_back({voxel, p, 0, 0, {}});
    // the long ones first, so that no thread is left alone with one in the end
    std::stable_sort(results.begin(), results.end(), [&](const Result& x, const Result& y) { return places[x.place].long_wait > places[y.place].long_wait; });
    std::atomic<size_t> next{0};
    std::vector<std::thread> threads;
    for (unsigned t = 0; t < std::max(2u, std::thread::hardware_concurrency() - 2); ++t) threads.emplace_back([&] {
        for (size_t job; (job = next++) < results.size();) {
            Result& r = results[job];
            const Place& place = places[r.place];
            const std::vector<View>& views = scans[place.dataset];
            parallax::Settings settings;
            settings.voxel = r.voxel * 0.01f;
            settings.max_depth = 4;
            parallax::Engine map(settings);
            for (size_t i = 0; i < place.frame; ++i) map.Integrate(views[i].depth, parallax::ColourImage(), views[i].pose);
            r.right = ImagesUntilSure(map, views, place.frame, place.long_wait ? 200 : 80, glm::mat4(1));
            const glm::vec3 centres[] = {glm::vec3(views[place.frame].pose[3]), map.Compare(views[place.frame].depth, views[place.frame].pose).middle};
            const size_t images = place.long_wait ? 200 : 40;
            int tried = 0;
            const auto t0 = std::chrono::steady_clock::now();
            for (const Error& e : errors) {
                if ((place.long_wait && !e.long_wait) || (!all && (e.direction + r.place) % 2 == 0)) { r.sure.push_back(-1); continue; }
                glm::vec3 axis(0);
                axis[e.axis] = 1;
                r.sure.push_back(ImagesUntilSure(map, views, place.frame, images, Shift(e.shift) * Turn(e.degrees, axis, centres[e.centre])));
                tried += r.sure.back() ? r.sure.back() : (int)std::min(images, views.size() - place.frame);
            }
            r.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / tried;
        }
    });
    for (std::thread& t : threads) t.join();

    // [long wait][voxel]; of a long wait also how many were accepted in the first 40 images
    std::map<std::string, std::map<int, Count>> table[2];
    Count right[2], small[2], large[2];
    int early = 0;
    double ms[9] = {};
    for (const Result& r : results) {
        const Place& place = places[r.place];
        const bool lost = (place.dataset == lost1 && place.frame == 200) || (place.dataset == lost2 && (place.frame == 117 || place.frame == 198));
        printf("  %s %3zu, %d cm%s: %s%s\n", place.dataset.c_str(), place.frame, r.voxel, place.long_wait ? ", long wait" : "",
               r.right ? ("sure after " + std::to_string(r.right) + " images").c_str() : "not sure", lost ? " (real break)" : "");
        ms[r.voxel] = std::max(ms[r.voxel], r.ms);
        const int l = place.long_wait;
        if (r.voxel < 8) { right[l].of++; right[l].sure += r.right > 0; }
        for (size_t e = 0; e < errors.size(); ++e) {
            if (r.sure[e] < 0) continue;
            Count& c = table[l][errors[e].name][r.voxel];
            c.of++;
            c.sure += r.sure[e] > 0;
            if (r.sure[e] > 0 && errors[e].size >= 8) printf("    accepted: %s, after %d images\n", errors[e].name.c_str(), r.sure[e]);
            Count& sum = errors[e].size >= 15 ? large[l] : small[l];
            if (errors[e].size >= 8) { sum.of++; sum.sure += r.sure[e] > 0; early += l && r.sure[e] > 0 && r.sure[e] <= 40; }
        }
    }
    for (int l : {0, 1}) {
        std::string last;
        printf("  wrong positions taken for right within %d images, with voxels of 2, 4%s cm:\n", l ? 200 : 40, l ? "" : " and 8");
        for (const Error& e : errors) if (e.name != last && table[l].count(e.name)) {
            last = e.name;
            printf("  %31s", e.name.c_str());
            for (int voxel : {2, 4, 8}) if (voxel < 8 || !l) printf("  %3d of %3d", table[l][e.name][voxel].sure, table[l][e.name][voxel].of);
            printf("\n");
        }
        printf("  from 15 cm on (or 8 degrees): %d of %d; 8 to 12 cm (or 5 degrees): %d of %d; right position found: %d of %d\n",
               large[l].sure, large[l].of, small[l].sure, small[l].of, right[l].sure, right[l].of);
    }
    printf("  up to %.1f, %.1f and %.1f ms per image\n", ms[2], ms[4], ms[8]);
    for (int l : {0, 1}) {
        CHECK(large[l].sure == 0);
        CHECK(small[l].sure * 50 <= small[l].of);
    }
    CHECK(small[1].sure + large[1].sure - early <= 1);  // the later part of a long wait adds nearly nothing
    CHECK(right[0].sure * 3 >= right[0].of);
}

int main(int argc, char** argv) {
    std::vector<std::pair<const char*, std::function<void()>>> tests = {
        {"turning without depth", TestTurning}, {"held still", TestStill}, {"no flicker", TestNoFlicker},
        {"other messages", TestOtherMessages}, {"waiting for the position", TestWaiting},
        {"recording, waiting, paused", TestRecording}, {"right and wrong positions", TestPosition}};
    const std::string folder = argc > 1 ? argv[1] : "", hand = folder + "/20261224_hand";
    if (!folder.empty() && std::ifstream(hand + "/scan1.txt").good()) {
        tests.push_back({"messages in the room scan", [&] { ReplayRoom(hand); }});
        tests.push_back({"messages while the user waited", [&] { ReplayWaiting(hand); }});
    } else {
        printf("SKIPPED: the scans by hand are not here\n");
    }
    if (!folder.empty()) tests.push_back({"positions after the tracking was lost", [&] { ReplayPositions(folder, argc > 2 && std::string(argv[2]) == "all"); }});
    for (auto& test : tests) {
        printf("%s\n", test.first);
        test.second();
    }
    printf(failures ? "%d check(s) FAILED\n" : "all tests passed\n", failures);
    return failures ? 1 : 0;
}
