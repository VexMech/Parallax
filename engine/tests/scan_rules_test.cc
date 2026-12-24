// Tests of what the live scan decides by itself: which message it shows (common/arcore/guidance.h).
// scan_rules_test [FOLDER]: also replays the scans by hand of 2026-12-24, if the folder has them (docs/TESTING.md).
// They show a private home and are not in git. Exit code 0 = all passed.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include "../../common/arcore/guidance.h"
#include "../../tools/engine_eval/src/dataset.h"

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

int main(int argc, char** argv) {
    std::vector<std::pair<const char*, std::function<void()>>> tests = {
        {"turning without depth", TestTurning}, {"held still", TestStill}, {"no flicker", TestNoFlicker},
        {"other messages", TestOtherMessages}};
    const std::string folder = argc > 1 ? argv[1] : "";
    if (!folder.empty() && std::ifstream(folder + "/scan1.txt").good()) {
        tests.push_back({"messages in the room scan", [&] { ReplayRoom(folder); }});
        tests.push_back({"messages while the user waited", [&] { ReplayWaiting(folder); }});
    } else {
        printf("SKIPPED: the scans by hand are not here\n");
    }
    for (auto& test : tests) {
        printf("%s\n", test.first);
        test.second();
    }
    printf(failures ? "%d check(s) FAILED\n" : "all tests passed\n", failures);
    return failures ? 1 : 0;
}
