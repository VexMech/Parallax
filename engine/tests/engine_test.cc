// Tests of the reconstruction engine on synthetic scenes. No dataset, no test framework: build with
// engine/build.ps1, run engine_test.exe; exit code 0 = all passed.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <random>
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

using Preview = std::unordered_map<BlockIndex, Mesh, BlockHash>;
static void Refresh(Engine& engine, Preview& preview) {
    for (BlockMesh& b : engine.MeshChangedBlocks()) preview[b.block] = std::move(b.mesh);
}
static size_t Triangles(const Preview& preview) {
    size_t n = 0;
    for (auto& p : preview) n += p.second.triangles.size();
    return n;
}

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

// 15 mm of noise on every depth: the mean of the frames has to take most of it away.
static void TestNoise() {
    std::mt19937 random(1);  // same numbers on every machine; bell curve = sum of 12 even ones
    Engine engine(Voxel(0.02f));
    for (int i = 0; i < 40; ++i)
        engine.Integrate(Render([&](glm::vec2) {
            double sum = -6;
            for (int k = 0; k < 12; ++k) sum += random() / 4294967296.0;
            return 1.5f + 0.015f * (float)sum;
        }), kNoColour, kIdentity);
    const Mesh mesh = engine.FullMesh();
    double square = 0, mean = 0;
    for (const glm::vec3& v : mesh.vertices) { square += (v.z - 1.5) * (v.z - 1.5); mean += v.z - 1.5; }
    square = std::sqrt(square / mesh.vertices.size()); mean /= mesh.vertices.size();
    printf("  15 mm of noise becomes %.1f mm rms, %.1f mm shift\n", 1000 * square, 1000 * mean);
    CHECK(square < 0.0025 && std::fabs(mean) < 0.001);
}

// A board scanned from both sides comes out too thick: each side's band behind the surface pushes the other
// side out. Known and accepted (docs/engine_own/RESULTS.md); it must not get worse.
static void TestThinBoard() {
    for (float voxel : {0.02f, 0.04f}) for (float thick : {0.05f, 0.02f}) {
        Engine engine(Voxel(voxel));
        const glm::mat4 back = LookAt(glm::vec3(0, 0, 2 + thick), glm::vec3(0, 0, 1));
        for (int i = 0; i < 20; ++i) { engine.Integrate(Wall(1), kNoColour, kIdentity); engine.Integrate(Wall(1), kNoColour, back); }
        const Mesh mesh = engine.FullMesh();
        double front = 0, rear = 0; int nf = 0, nr = 0;
        for (const glm::vec3& v : mesh.vertices) if (std::fabs(v.x) < 0.3f && std::fabs(v.y) < 0.3f) {
            if (v.z < 1 + thick / 2) { front += v.z; nf++; } else { rear += v.z; nr++; }
        }
        const double measured = nf && nr ? rear / nr - front / nf : 0;
        printf("  a %.0f cm board is %.1f cm thick at %.0f cm voxels\n", 100 * thick, 100 * measured, 100 * voxel);
        CHECK(measured > thick && measured < thick + 1.3f * std::max(3 * voxel, 0.08f));
    }
}

// Every frame is a few percent off as a whole, and more on one side. Aligned to the model of all frames they must
// agree with each other, while something that is not in the model stays where it was measured.
static void TestAlign() {
    std::vector<DepthMap> frames;
    std::vector<glm::mat4> poses;
    for (int i = 0; i < 20; ++i) {
        const float whole = 0.03f * std::sin(i * 2.4f), side = 0.03f * std::cos(i * 1.7f);
        const float dx = 0.03f * i;
        frames.push_back(Render([=](glm::vec2 r) { return (1.5f + 0.2f * dx) / (1 - 0.2f * r.x) * (1 + whole + side * r.x); }));
        poses.push_back(glm::translate(kIdentity, glm::vec3(dx, 0, 0)));
    }
    auto spread = [&] {  // of the measured points about the plane z = 1.5 + 0.2 x
        double sum = 0, square = 0, n = 0;
        for (size_t i = 0; i < frames.size(); ++i) for (int u = 0; u < 90; ++u) {
            const float d = frames[i].depth[80 * 90 + u], x = (u - kCamera.cx) / kCamera.fx * d + poses[i][3].x;
            const double e = d - (1.5 + 0.2 * x);
            sum += e; square += e * e; n++;
        }
        return std::sqrt(square / n - sum / n * sum / n);
    };
    Engine engine(Voxel(0.02f));
    for (size_t i = 0; i < frames.size(); ++i) engine.Integrate(frames[i], kNoColour, poses[i]);
    const Mesh model = engine.FullMesh();
    const double before = spread();
    for (int k = 0; k < 90 * 20; ++k) frames[0].depth[k] = 1.0f;  // a thing the model does not have
    for (size_t i = 0; i < frames.size(); ++i) AlignToModel(frames[i], model, poses[i]);
    const double after = spread();
    printf("  frames that differ by %.0f mm differ by %.0f mm once aligned\n", 1000 * before, 1000 * after);
    CHECK(before > 0.025 && after < 0.35 * before);
    CHECK(std::fabs(frames[0].depth[90 * 5 + 45] - 1) < 0.04f);
    DepthMap nothing;
    AlignToModel(nothing, model, kIdentity);
    AlignToModel(frames[0], Mesh(), kIdentity);
}

// Updating a preview with only the changed blocks must give the same surface as meshing everything.
static void TestChangedBlocks() {
    Engine engine(Voxel(0.03f));
    Preview preview;
    const glm::vec3 centre(0.05f, 0.02f, 0.03f);
    for (int i = 0; i < 12; ++i) {
        const glm::mat4 pose = LookAt(centre + glm::vec3(std::sin(i * 0.5f), 0.3f, std::cos(i * 0.5f)), centre);
        engine.Integrate(Sphere(centre, 0.3f + 0.002f * i, pose), kNoColour, pose);
        Refresh(engine, preview);
        const Mesh full = engine.FullMesh(0);
        CHECK(Triangles(preview) == full.triangles.size());
        // border vertices are bit-identical: every preview vertex exists in the full mesh
        auto less = [](const glm::vec3& a, const glm::vec3& b) { return a.x != b.x ? a.x < b.x : a.y != b.y ? a.y < b.y : a.z < b.z; };
        std::vector<glm::vec3> all = full.vertices;
        std::sort(all.begin(), all.end(), less);
        size_t missing = 0;
        for (auto& p : preview) for (auto& v : p.second.vertices) missing += !std::binary_search(all.begin(), all.end(), v, less);
        CHECK(missing == 0);
    }
    CHECK(Triangles(preview) > 0);
    CHECK(engine.MeshChangedBlocks().empty());

    // after Clear() the preview must become empty too
    engine.Clear();
    CHECK(engine.BlockCount() == 0 && engine.FullMesh().vertices.empty());
    Refresh(engine, preview);
    CHECK(Triangles(preview) == 0);

    // seeing the same thing again changes nothing
    Engine still(Voxel(0.04f));
    still.Integrate(Wall(1), kNoColour, kIdentity);
    CHECK(!still.MeshChangedBlocks().empty());
    still.Integrate(Wall(1), kNoColour, kIdentity);
    CHECK(still.MeshChangedBlocks().size() * 4 < still.BlockCount());  // only rounding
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
    // the same wall at twice the sure depth counts a quarter
    Settings far = Voxel(0.02f);
    far.sure_depth = 1;
    Engine fading(far);
    fading.Integrate(Wall(1.00f), kNoColour, kIdentity);
    fading.Integrate(Wall(2.00f), kNoColour, glm::translate(kIdentity, glm::vec3(0, 0, -0.95f)));  // says 1.05 m
    mean = 0;
    const Mesh faded = fading.FullMesh();
    size_t middle = 0;
    for (const glm::vec3& v : faded.vertices) if (std::fabs(v.x) < 0.3f && std::fabs(v.y) < 0.3f) { mean += v.z; middle++; }
    CHECK(middle && std::fabs(mean / middle - 1.01) < 0.001);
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
}

static void TestSpaceClearing() {
    // a box stands at 1 m for a long time, then it is gone and the camera sees what is behind it: a wall at
    // 2 m, or something too far away to be stored
    for (float behind : {2.0f, 20.0f}) {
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
        while (box_vertices() > 0 && frames < 100) { engine.Integrate(Wall(behind), kNoColour, kIdentity); frames++; }
        printf("  a box seen 200 times disappears after %d frames\n", frames);
        CHECK(frames <= 12);
    }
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

    // the light changes: the colour has to follow, also by small steps
    for (int level : {100, 130, 128}) {
        for (uint8_t& p : pixels) p = (uint8_t)level;
        for (int i = 0; i < 150; ++i) a.Integrate(Wall(1), image, kIdentity);
        size_t off = 0;
        const Mesh now = a.FullMesh();
        for (size_t i = 0; i < now.vertices.size(); ++i)
            off += now.vertices[i].y < -0.05f && now.colours[i] != glm::u8vec4(level, level, level, 255);
        CHECK(off == 0);
    }

    // depth that jumps by more than two voxels still gives every vertex a colour
    Engine jumpy(Voxel(0.02f));
    for (float z : {1.0f, 1.07f}) jumpy.Integrate(Wall(z), image, kIdentity);
    size_t none = 0;
    const Mesh between = jumpy.FullMesh();
    for (size_t i = 0; i < between.vertices.size(); ++i) none += between.vertices[i].y < -0.05f && between.colours[i].a == 0;
    CHECK(none == 0);
}

// The points of a depth image, with some missing, as the app hands them over.
static std::vector<glm::vec4> Points(const DepthMap& map) {
    std::vector<glm::vec4> points;
    const Camera& c = map.camera;
    for (int v = 0; v < map.height; ++v) for (int u = 0; u < map.width; ++u) {
        const int i = v * map.width + u;
        const float d = map.depth[i];
        if (d > 0 && (u * 7 + v * 3) % 11) points.emplace_back((u - c.cx) / c.fx * d, (v - c.cy) / c.fy * d, d, map.weight[i]);
    }
    return points;
}

static void TestDepthFromPoints() {
    const DepthMap original = Render([](glm::vec2 r) { return r.x < -0.3f ? 0.0f : 1.5f + r.x + 0.3f * r.y; }, 0.7f);
    const std::vector<glm::vec4> points = Points(original);
    // the points are given in the pixels of a larger colour camera
    Camera colour;
    for (float ratio : {12.0f, 12.3f, 2.05f}) {
        colour = {100 * ratio, 100 * ratio, 45.5f * ratio - 0.5f, 80.5f * ratio - 0.5f};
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
    }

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

// The live scan with AI depth: every frame is ARCore's sparse sure depth, then a denser unsure one.
static void TestDepthPairs() {
    Engine engine(Voxel(0.02f));
    const Camera colour{1200, 1200, 545.5f, 965.5f};
    DepthMap ai;
    ai.camera = {250, 250, 112.5f, 200};
    ai.width = 225; ai.height = 400;
    ai.depth.assign(225 * 400, 1.52f);
    ai.weight.assign(225 * 400, 0.25f);
    for (int i = 0; i < 60; ++i) {
        const glm::mat4 pose = glm::translate(kIdentity, glm::vec3(0.01f * i, 0, 0));
        for (const DepthMap& map : {Wall(1.5f), ai}) {
            const std::vector<glm::vec4> points = Points(map);
            const DepthMap back = DepthFromPoints(points.data(), points.size(), colour);
            size_t filled = 0;
            for (float d : back.depth) filled += d > 0;
            CHECK(filled == points.size());
            engine.Integrate(back, kNoColour, pose);
        }
    }
    const Mesh mesh = engine.FullMesh();
    double mean = 0;
    size_t off = 0;
    for (const glm::vec3& v : mesh.vertices) { mean += v.z; off += v.z < 1.4995f || v.z > 1.5205f; }
    CHECK(off == 0);
    CHECK(std::fabs(mean / mesh.vertices.size() - 1.504) < 0.002);
    CHECK(Area(mesh) > 0.9f * (0.9f * 1.5f + 0.6f) * 1.6f * 1.5f);
}

// Mesh on one thread while a walking camera fuses on another: must not crash, and every block of the
// preview must end exactly as if all had been meshed at the end.
static void TestThreads() {
    auto walk = [](Engine& engine) {
        for (int i = 0; i < 90; ++i) {
            const glm::mat4 pose = glm::rotate(glm::translate(kIdentity, glm::vec3(0.04f * i, 0, 0)), 0.3f * std::sin(i * 0.2f), glm::vec3(0, 1, 0));
            // a wavy wall at z = 1.5 with a ball in front of it
            engine.Integrate(Render([&](glm::vec2 r) { return 1.5f + 0.1f * std::sin(5 * r.x + 0.1f * i) + 0.05f * r.y; }), kNoColour, pose);
            const DepthMap ball = Sphere(glm::vec3(2, 0, 1), 0.25f, pose);
            engine.Integrate(ball, kNoColour, pose);
        }
    };
    Engine engine(Voxel(0.03f)), reference(Voxel(0.03f));
    Preview preview, expected;
    std::atomic<bool> done{false};
    std::thread mesher([&] {
        for (bool last = false;; last = done) {
            Refresh(engine, preview);
            if (last) break;
        }
    });
    walk(engine);
    done = true;
    mesher.join();
    walk(reference);
    Refresh(reference, expected);
    size_t different = 0;
    for (auto& p : expected) different += preview[p.first].vertices != p.second.vertices || preview[p.first].triangles != p.second.triangles;
    CHECK(expected.size() > 200 && preview.size() == expected.size());
    CHECK(different == 0);
}

int main() {
    const std::pair<const char*, void (*)()> tests[] = {
        {"plane", TestPlane}, {"sphere is closed", TestSphereIsClosed}, {"noise", TestNoise},
        {"thin board", TestThinBoard}, {"changed blocks", TestChangedBlocks},
        {"weights", TestWeights}, {"align", TestAlign}, {"growth", TestGrowth}, {"space clearing", TestSpaceClearing},
        {"small pieces", TestSmallPieces}, {"colour", TestColour}, {"depth from points", TestDepthFromPoints},
        {"ARCore and AI depth in turn", TestDepthPairs}, {"threads", TestThreads}};
    for (auto& test : tests) {
        printf("%s\n", test.first);
        test.second();
    }
    printf(failures ? "%d check(s) FAILED\n" : "all tests passed\n", failures);
    return failures ? 1 : 0;
}
