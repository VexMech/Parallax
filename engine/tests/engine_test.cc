// Tests of the reconstruction engine on synthetic scenes. No dataset, no test framework: build with
// engine/build.ps1, run engine_test.exe; exit code 0 = all passed.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <thread>

#include <glm/gtc/matrix_transform.hpp>

#include "engine.h"

using namespace parallax;

static int failures = 0;
#define CHECK(condition) \
    do { if (!(condition)) { failures++; printf("  FAILED line %d: %s\n", __LINE__, #condition); } } while (0)

static const Camera kCamera{100, 100, 45, 80};  // a 90 x 160 depth image, about ARCore's view

// Renders a scene: `depthOf` gives the depth along z for a ray (x / z, y / z), 0 = nothing.
static DepthMap Render(const std::function<float(glm::vec2)>& depthOf, float weight = 1) {
    DepthMap map;
    map.camera = kCamera;
    map.width = 90;
    map.height = 160;
    for (int v = 0; v < map.height; ++v) for (int u = 0; u < map.width; ++u) {
        const float d = depthOf(glm::vec2((u - kCamera.cx) / kCamera.fx, (v - kCamera.cy) / kCamera.fy));
        map.depth.push_back(d);
        map.weight.push_back(d > 0 ? weight : 0);
    }
    return map;
}

static DepthMap Wall(float z, float weight = 1) { return Render([=](glm::vec2) { return z; }, weight); }

// Depth of a sphere seen by a camera (camera to world in `pose`), 0 beside it.
static DepthMap Sphere(glm::vec3 centre, float radius, const glm::mat4& pose) {
    const glm::vec3 c(glm::inverse(pose) * glm::vec4(centre, 1));
    return Render([=](glm::vec2 ray) {
        const glm::vec3 r(ray, 1);
        const float a = glm::dot(r, r), b = glm::dot(r, c), k = b * b - a * (glm::dot(c, c) - radius * radius);
        return k > 0 ? (b - std::sqrt(k)) / a : 0.0f;
    });
}

static glm::mat4 LookAt(glm::vec3 from, glm::vec3 to) {
    const glm::vec3 z = glm::normalize(to - from), up = std::fabs(z.y) < 0.9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0);
    const glm::vec3 x = glm::normalize(glm::cross(up, z));
    return glm::mat4(glm::vec4(x, 0), glm::vec4(glm::cross(z, x), 0), glm::vec4(z, 0), glm::vec4(from, 1));
}

// Directed edges that have no partner in the opposite direction = the rim of the surface.
static std::vector<glm::uvec2> Rim(const Mesh& mesh) {
    std::map<std::pair<uint32_t, uint32_t>, int> count;
    for (const glm::uvec3& t : mesh.triangles)
        for (int i = 0; i < 3; ++i) count[{t[i], t[(i + 1) % 3]}]++;
    std::vector<glm::uvec2> rim;
    for (auto& e : count) if (!count.count({e.first.second, e.first.first})) rim.emplace_back(e.first.first, e.first.second);
    return rim;
}

static float Area(const Mesh& m) {
    float area = 0;
    for (const glm::uvec3& t : m.triangles)
        area += 0.5f * glm::length(glm::cross(m.vertices[t.y] - m.vertices[t.x], m.vertices[t.z] - m.vertices[t.x]));
    return area;
}

static Settings Voxel(float size) { Settings s; s.voxel = size; return s; }
static const glm::mat4 kIdentity(1.0f);
static const ColourImage kNoColour;

static void TestPlane() {
    for (float voxel : {0.04f, 0.015f}) {  // live and after the scan
        Engine engine(Voxel(voxel));
        for (int i = 0; i < 3; ++i) engine.Integrate(Wall(1.237f), kNoColour, kIdentity);
        const Mesh mesh = engine.FullMesh();
        float worst = 0, normal = 1;
        for (const glm::vec3& v : mesh.vertices) worst = std::max(worst, std::fabs(v.z - 1.237f));
        for (const glm::vec3& n : mesh.normals) normal = std::min(normal, -n.z);  // towards the camera
        CHECK(!mesh.triangles.empty());
        CHECK(worst < 0.0005f);
        CHECK(normal > 0.99f);
        // the view at this distance is 0.9 x 1.6 m at 1 m, minus up to a voxel at the rim
        const float seen = 0.9f * 1.6f * 1.237f * 1.237f;
        CHECK(Area(mesh) > 0.88f * seen && Area(mesh) < 1.02f * seen);
        // triangles face the camera
        for (const glm::uvec3& t : mesh.triangles) {
            const glm::vec3 a = mesh.vertices[t.x];
            if (glm::cross(mesh.vertices[t.y] - a, mesh.vertices[t.z] - a).z > 1e-9f) { CHECK(!"triangle faces away"); break; }
        }
    }
}

static void FuseSphere(Engine& engine, glm::vec3 centre, float radius) {
    for (glm::vec3 d : {glm::vec3(1, 0, 0), glm::vec3(-1, 0, 0), glm::vec3(0, 1, 0), glm::vec3(0, -1, 0), glm::vec3(0, 0, 1),
                        glm::vec3(0, 0, -1), glm::vec3(1, 1, 1), glm::vec3(-1, 1, -1), glm::vec3(1, -1, -1), glm::vec3(-1, -1, 1)}) {
        const glm::mat4 pose = LookAt(centre + glm::normalize(d) * 1.2f, centre);
        engine.Integrate(Sphere(centre, radius, pose), kNoColour, pose);
    }
}

static void TestSphereIsClosed() {
    Engine engine(Voxel(0.02f));
    const glm::vec3 centre(0.13f, -0.21f, 0.08f);  // spans many blocks and both signs
    FuseSphere(engine, centre, 0.4f);
    const Mesh mesh = engine.FullMesh();
    double error = 0;
    for (const glm::vec3& v : mesh.vertices) error += std::fabs(glm::length(v - centre) - 0.4f);
    size_t skewed = 0;
    float worst = 1;
    for (size_t i = 0; i < mesh.vertices.size(); ++i) {
        const float cosine = glm::dot(mesh.normals[i], glm::normalize(mesh.vertices[i] - centre));
        worst = std::min(worst, cosine);
        skewed += cosine < 0.9f;
    }
    printf("  %zu of %zu normals more than 26 degrees off, worst cosine %.3f\n", skewed, mesh.vertices.size(), worst);
    CHECK(skewed < mesh.vertices.size() / 100);  // a few at the limit of what the cameras saw
    CHECK(worst > 0.8f);
    CHECK(error / mesh.vertices.size() < 0.004);
    CHECK(Rim(mesh).empty());  // no hole anywhere, so no crack between blocks
    CHECK(std::fabs(Area(mesh) / (4 * 3.14159f * 0.16f) - 1) < 0.05f);
}

// Updating a preview with only the changed blocks must give the same surface as meshing everything.
static void TestChangedBlocks() {
    Engine engine(Voxel(0.03f));
    std::unordered_map<BlockIndex, Mesh, BlockHash> preview;
    const glm::vec3 centre(0.05f, 0.02f, 0.03f);
    size_t updates = 0;
    for (int i = 0; i < 12; ++i) {
        const glm::mat4 pose = LookAt(centre + glm::vec3(std::sin(i * 0.5f), 0.3f, std::cos(i * 0.5f)), centre);
        engine.Integrate(Sphere(centre, 0.3f + 0.002f * i, pose), kNoColour, pose);
        for (const BlockIndex& b : engine.TakeChangedBlocks()) { preview[b] = engine.MeshBlock(b); updates++; }
        size_t triangles = 0;
        for (auto& p : preview) triangles += p.second.triangles.size();
        const Mesh full = engine.FullMesh(0);
        CHECK(triangles == full.triangles.size());
        // border vertices are bit-identical: every preview vertex exists in the full mesh
        auto less = [](const glm::vec3& a, const glm::vec3& b) { return a.x != b.x ? a.x < b.x : a.y != b.y ? a.y < b.y : a.z < b.z; };
        std::vector<glm::vec3> all = full.vertices;
        std::sort(all.begin(), all.end(), less);
        size_t missing = 0;
        for (auto& p : preview) for (auto& v : p.second.vertices) missing += !std::binary_search(all.begin(), all.end(), v, less);
        CHECK(missing == 0);
    }
    CHECK(engine.TakeChangedBlocks().empty());
    CHECK(updates > 0);

    // seeing the same thing again changes nothing
    Engine still(Voxel(0.04f));
    still.Integrate(Wall(1), kNoColour, kIdentity);
    CHECK(!still.TakeChangedBlocks().empty());
    still.Integrate(Wall(1), kNoColour, kIdentity);
    CHECK(still.TakeChangedBlocks().size() * 4 < still.BlockCount());  // only rounding
}

static void TestWeights() {
    // a confident wall at 1.00 m and an uncertain one at 1.04 m: the result is the weighted mean
    Engine engine(Voxel(0.02f));
    engine.Integrate(Wall(1.00f, 0.9f), kNoColour, kIdentity);
    engine.Integrate(Wall(1.04f, 0.3f), kNoColour, kIdentity);
    double mean = 0;
    const Mesh mesh = engine.FullMesh();
    for (const glm::vec3& v : mesh.vertices) mean += v.z;
    mean /= (double)mesh.vertices.size();
    CHECK(std::fabs(mean - 1.01) < 0.001);
    // weight 0 does nothing
    engine.Clear();
    engine.Integrate(Wall(1.0f, 0.0f), kNoColour, kIdentity);
    CHECK(engine.BlockCount() == 0);
}

static void TestGrowth() {
    // walk 60 m away and back in y; no size was given anywhere
    Engine engine(Voxel(0.04f));
    size_t last = 0;
    for (int i = -3; i <= 3; ++i) {
        engine.Integrate(Wall(1.5f), kNoColour, glm::translate(kIdentity, glm::vec3(20.0f * i, -10.0f * i, 5.0f * i)));
        CHECK(engine.BlockCount() > last);
        last = engine.BlockCount();
    }
    const Mesh mesh = engine.FullMesh();
    CHECK(std::fabs(Area(mesh) / (7 * 0.9f * 1.6f * 1.5f * 1.5f) - 1) < 0.1f);
    engine.Clear();
    CHECK(engine.BlockCount() == 0 && engine.FullMesh().vertices.empty() && engine.TakeChangedBlocks().empty());
}

static void TestSpaceClearing() {
    // a box stands at 1 m for a long time, then it is gone and the camera sees the wall at 2 m
    Engine engine(Voxel(0.04f));
    const DepthMap box = Render([](glm::vec2 r) { return glm::length(r) < 0.2f ? 1.0f : 2.0f; });
    auto box_vertices = [&] {
        size_t n = 0;
        const Mesh mesh = engine.FullMesh();
        for (const glm::vec3& v : mesh.vertices) n += v.z < 1.5f;
        return n;
    };
    for (int i = 0; i < 200; ++i) engine.Integrate(box, kNoColour, kIdentity);
    CHECK(box_vertices() > 50);
    int frames = 0;
    while (box_vertices() > 0 && frames < 100) { engine.Integrate(Wall(2.0f), kNoColour, kIdentity); frames++; }
    printf("  a box seen 200 times disappears after %d frames\n", frames);
    CHECK(frames <= 25);
}

static void TestSmallPieces() {
    // one stray depth pixel (a 1 cm speck) floats in front of a wall
    Engine engine(Voxel(0.01f));
    engine.Integrate(Render([](glm::vec2 r) { return glm::length(r - glm::vec2(0.2f, 0.3f)) < 0.005f ? 1.0f : 2.0f; }), kNoColour, kIdentity);
    size_t near_all = 0, near_kept = 0;
    const Mesh all = engine.FullMesh(0), kept = engine.FullMesh();
    for (const glm::vec3& v : all.vertices) near_all += v.z < 1.5f;
    for (const glm::vec3& v : kept.vertices) near_kept += v.z < 1.5f;
    CHECK(near_all > 0);
    CHECK(near_kept == 0);
    CHECK(kept.triangles.size() > 1000);
}

static void TestColour() {
    // left half red, right half blue; the image covers only the upper half of the depth
    std::vector<uint8_t> pixels;
    for (int v = 0; v < 80; ++v) for (int u = 0; u < 90; ++u) {
        const bool left = u < 45;
        pixels.insert(pixels.end(), {(uint8_t)(left ? 200 : 0), 10, (uint8_t)(left ? 0 : 200), 255});
    }
    ColourImage image;
    image.camera = kCamera;
    image.width = 90; image.height = 80; image.stride = 90 * 4; image.pixel_bytes = 4;
    image.data = pixels.data();
    // the same picture stored bottom row first (as the app's Image class) must give the same result
    std::vector<uint8_t> flipped;
    for (int v = 79; v >= 0; --v) flipped.insert(flipped.end(), pixels.begin() + v * 360, pixels.begin() + (v + 1) * 360);
    ColourImage bottom_up = image;
    bottom_up.data = flipped.data() + 79 * 360;
    bottom_up.stride = -360;

    Engine a(Voxel(0.02f)), b(Voxel(0.02f));
    for (int i = 0; i < 40; ++i) { a.Integrate(Wall(1), image, kIdentity); b.Integrate(Wall(1), bottom_up, kIdentity); }
    const Mesh mesh = a.FullMesh();
    size_t wrong = 0, uncoloured = 0;
    for (size_t i = 0; i < mesh.vertices.size(); ++i) {
        const glm::vec3 v = mesh.vertices[i];
        const glm::u8vec4 c = mesh.colours[i];
        if (v.y < -0.05f && std::fabs(v.x) > 0.05f)
            wrong += c.a != 255 || c != (v.x < 0 ? glm::u8vec4(200, 10, 0, 255) : glm::u8vec4(0, 10, 200, 255));
        if (v.y > 0.05f) uncoloured += c.a == 0;
        if (v.y > 0.05f) wrong += c.a != 0;
    }
    CHECK(wrong == 0);
    CHECK(uncoloured > 0);
    CHECK(mesh.colours == b.FullMesh().colours);
}

static void TestDepthFromPoints() {
    const DepthMap original = Render([](glm::vec2 r) { return r.x < -0.3f ? 0.0f : 1.5f + r.x + 0.3f * r.y; }, 0.7f);
    // the points are given in the pixels of a 12 x larger colour camera
    const Camera colour{1200, 1200, 545.5f, 965.5f};
    std::vector<glm::vec4> points;
    for (int v = 0; v < 160; ++v) for (int u = 0; u < 90; ++u) {
        const float d = original.depth[v * 90 + u];
        if (d > 0 && (u * 7 + v * 3) % 11) points.emplace_back((u - 45) * d / 100, (v - 80) * d / 100, d, 0.7f);
    }
    const DepthMap map = DepthFromPoints(points.data(), points.size(), colour);
    size_t filled = 0;
    float worst = 0;
    for (int v = 0; v < map.height; ++v) for (int u = 0; u < map.width; ++u) {
        const float d = map.depth[v * map.width + u];
        if (d <= 0) continue;
        filled++;
        const glm::vec2 r((u - map.camera.cx) / map.camera.fx, (v - map.camera.cy) / map.camera.fy);
        worst = std::max(worst, std::fabs(d - (1.5f + r.x + 0.3f * r.y)));
    }
    CHECK(filled == points.size());  // nothing lost
    CHECK(worst < 0.0005f);

    // junk and irregular points must not crash or allocate wildly
    std::vector<glm::vec4> junk{{0, 0, 0, 1}, {1, 1, NAN, 1}, {INFINITY, 0, 1, 1}, {0, 0, -1, 1}, {5, 0, 1e-4f, 1}};
    CHECK(DepthFromPoints(junk.data(), junk.size(), colour).depth.empty());
    CHECK(DepthFromPoints(nullptr, 0, colour).depth.empty());
    for (int i = 0; i < 5000; ++i) junk.emplace_back(std::sin(i * 1.7f), std::cos(i * 2.3f), 1.5f, 0.5f);
    const DepthMap scattered = DepthFromPoints(junk.data(), junk.size(), colour);
    CHECK(scattered.depth.size() > 1000 && scattered.depth.size() < 500000);
    const DepthMap one = DepthFromPoints(&points[0], 1, colour);
    CHECK(one.width == 1 && one.height == 1);
    Engine engine(Voxel(0.04f));
    engine.Integrate(DepthMap(), kNoColour, kIdentity);
    engine.Integrate(one, kNoColour, kIdentity);

    // unusable values handed in directly change nothing
    const size_t blocks = engine.BlockCount();
    for (float bad : {NAN, INFINITY, -1.0f, 0.0f, 100.0f}) engine.Integrate(Wall(bad), kNoColour, kIdentity);
    engine.Integrate(Wall(1), kNoColour, glm::mat4(NAN));
    CHECK(engine.BlockCount() == blocks);
}

// Mesh on one thread while another fuses: must not crash, and end in the exact final surface.
static void TestThreads() {
    Engine engine(Voxel(0.03f));
    std::unordered_map<BlockIndex, Mesh, BlockHash> preview;
    std::atomic<bool> done{false};
    std::thread mesher([&] {
        for (bool last = false;; last = done) {
            for (const BlockIndex& b : engine.TakeChangedBlocks()) preview[b] = engine.MeshBlock(b);
            if (last) break;
        }
    });
    for (int i = 0; i < 60; ++i) {
        const glm::mat4 pose = LookAt(glm::vec3(std::sin(i * 0.1f), 0.2f, std::cos(i * 0.1f)), glm::vec3(0));
        engine.Integrate(Sphere(glm::vec3(0), 0.3f, pose), kNoColour, pose);
    }
    done = true;
    mesher.join();
    size_t triangles = 0;
    for (auto& p : preview) triangles += p.second.triangles.size();
    CHECK(triangles == engine.FullMesh(0).triangles.size());
}

int main() {
    const std::pair<const char*, void (*)()> tests[] = {
        {"plane", TestPlane}, {"sphere is closed", TestSphereIsClosed}, {"changed blocks", TestChangedBlocks},
        {"weights", TestWeights}, {"growth", TestGrowth}, {"space clearing", TestSpaceClearing},
        {"small pieces", TestSmallPieces}, {"colour", TestColour}, {"depth from points", TestDepthFromPoints},
        {"threads", TestThreads}};
    for (auto& test : tests) {
        printf("%s\n", test.first);
        test.second();
    }
    printf(failures ? "%d check(s) FAILED\n" : "all tests passed\n", failures);
    return failures ? 1 : 0;
}
