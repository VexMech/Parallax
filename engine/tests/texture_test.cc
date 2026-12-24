// Tests of the texturing on a made-up scene. No dataset, no test framework: build with engine/build.ps1, run
// texture_test.exe; exit code 0 = all passed.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <random>
#include <string>

#include "texture.h"

using namespace parallax;

static int failures = 0;
#define CHECK(condition) \
    do { if (!(condition)) { failures++; printf("  FAILED line %d: %s\n", __LINE__, #condition); } } while (0)

// The scene: a wall at z = 2 (3 x 2 m) and a red plate (0.6 x 0.6 m) at z = 1.6 in front of it, both facing the cameras at
// z = 0. The back of the plate is a surface too, which no photo shows.
static const float kWall = 2.0f, kPlate = 1.6f, kHalf = 0.3f;

static glm::vec3 Paint(const glm::vec3& p, bool plate) {
    const float wave = std::sin(p.x * 25) * std::cos(p.y * 21 + p.x * 4), slow = std::sin(p.x * 5 + p.y * 7);
    return plate ? glm::vec3(200 + 20 * wave, 30, 30) : glm::vec3(60 + 20 * slow, 120 + 50 * wave, 130 + 40 * slow);
}

static void Grid(std::vector<glm::vec3>& corners, glm::vec2 low, glm::vec2 high, float z, int nx, int ny, bool away = false) {
    const auto at = [&](int x, int y) { return glm::vec3(low.x + (high.x - low.x) * x / nx, low.y + (high.y - low.y) * y / ny, z); };
    for (int y = 0; y < ny; ++y) for (int x = 0; x < nx; ++x) {
        const glm::vec3 a = at(x, y), b = at(x + 1, y), c = at(x + 1, y + 1), d = at(x, y + 1);
        // seen from z = 0 looking along +z, with the normal towards -z
        if (away) corners.insert(corners.end(), {a, b, c, a, c, d});
        else corners.insert(corners.end(), {a, c, b, a, d, c});
    }
}

static Mesh Scene() {
    std::vector<glm::vec3> corners;
    Grid(corners, {-1.5f, -1}, {1.5f, 1}, kWall, 75, 50);
    Grid(corners, {-kHalf, -kHalf}, {kHalf, kHalf}, kPlate, 15, 15);
    Grid(corners, {-kHalf, -kHalf}, {kHalf, kHalf}, kPlate + 0.02f, 15, 15, true);
    return Weld(corners);
}

static bool OnPlate(const glm::vec3& p) { return p.z < kPlate + 0.01f; }
static bool OnBack(const glm::vec3& p) { return !OnPlate(p) && p.z < kPlate + 0.1f; }

static std::vector<View> Cameras() {
    std::vector<View> views;
    for (int i = 0; i < 9; ++i) {
        View view;
        view.camera = {500, 500, 239.5f, 319.5f};
        view.width = 480;
        view.height = 640;
        const float angle = 0.12f * (i - 4);
        view.camera_to_world[0] = glm::vec4(std::cos(angle), 0, -std::sin(angle), 0);
        view.camera_to_world[2] = glm::vec4(std::sin(angle), 0, std::cos(angle), 0);
        view.camera_to_world[3] = glm::vec4(0.25f * (i - 4), 0.1f * (i % 3 - 1), 0, 1);
        views.push_back(view);
    }
    return views;
}

// The photo a camera at the view's place takes.
static Photo Take(const View& view, int shrink, float light = 1) {
    Photo photo;
    photo.width = view.width / shrink;
    photo.height = view.height / shrink;
    const glm::vec3 from(view.camera_to_world[3]);
    for (int y = 0; y < photo.height; ++y) for (int x = 0; x < photo.width; ++x) {
        const glm::vec2 at = (glm::vec2(x, y) + 0.5f) * (float)shrink - 0.5f;
        const glm::vec3 ray = glm::mat3(view.camera_to_world) * glm::vec3((at.x - view.camera.cx) / view.camera.fx, (at.y - view.camera.cy) / view.camera.fy, 1);
        const glm::vec3 near = from + ray * ((kPlate - from.z) / ray.z), far = from + ray * ((kWall - from.z) / ray.z);
        const bool plate = std::max(std::fabs(near.x), std::fabs(near.y)) <= kHalf;
        const glm::vec3 colour = glm::clamp(Paint(plate ? near : far, plate) * light, 0.0f, 255.0f);
        for (int k = 0; k < 3; ++k) photo.rgb.push_back((uint8_t)(colour[k] + 0.5f));
    }
    return photo;
}

// Mean over (2 r + 1)^2 pixels.
static Photo Blurred(const Photo& photo, int r) {
    Photo out = photo;
    for (int y = 0; y < photo.height; ++y) for (int x = 0; x < photo.width; ++x) for (int k = 0; k < 3; ++k) {
        int sum = 0;
        for (int dy = -r; dy <= r; ++dy) for (int dx = -r; dx <= r; ++dx)
            sum += photo.rgb[(size_t)(glm::clamp(y + dy, 0, photo.height - 1) * photo.width + glm::clamp(x + dx, 0, photo.width - 1)) * 3 + k];
        out.rgb[(size_t)(y * photo.width + x) * 3 + k] = (uint8_t)(sum / ((2 * r + 1) * (2 * r + 1)));
    }
    return out;
}

// Mean over 2 r + 1 pixels along x, as if the phone had turned.
static Photo Smeared(const Photo& photo, int r) {
    Photo out = photo;
    for (int y = 0; y < photo.height; ++y) for (int x = 0; x < photo.width; ++x) for (int k = 0; k < 3; ++k) {
        int sum = 0;
        for (int dx = -r; dx <= r; ++dx) sum += photo.rgb[(size_t)(y * photo.width + glm::clamp(x + dx, 0, photo.width - 1)) * 3 + k];
        out.rgb[(size_t)(y * photo.width + x) * 3 + k] = (uint8_t)(sum / (2 * r + 1));
    }
    return out;
}

// The colour of the page at a place of a triangle, given by the weights of its corners.
static glm::vec3 PageAt(const TexturedMesh& mesh, size_t t, const glm::vec3& w) {
    const glm::uvec3 i = mesh.uv_triangles[t];
    const TexturePage& page = mesh.pages[mesh.page[t]];
    const glm::vec2 uv = mesh.uvs[i.x] * w.x + mesh.uvs[i.y] * w.y + mesh.uvs[i.z] * w.z;
    const glm::vec2 at = glm::vec2(uv.x, 1 - uv.y) * (float)page.size - 0.5f;
    const int x = (int)at.x, y = (int)at.y;
    const float fx = at.x - x, fy = at.y - y;
    glm::vec3 sum(0);
    for (int k = 0; k < 4; ++k) {
        const uint8_t* p = &page.rgba[((size_t)(y + k / 2) * page.size + x + k % 2) * 4];
        sum += glm::vec3(p[0], p[1], p[2]) * (k % 2 ? fx : 1 - fx) * (k / 2 ? fy : 1 - fy);
    }
    return sum;
}

static const TextureProgress kQuiet = [](TextureStep, int, int) {};

static glm::vec4 Texel(const TexturedMesh& mesh, size_t t) {  // in the middle of a triangle
    const glm::uvec3 i = mesh.uv_triangles[t];
    const TexturePage& page = mesh.pages[mesh.page[t]];
    const glm::vec2 uv = (mesh.uvs[i.x] + mesh.uvs[i.y] + mesh.uvs[i.z]) / 3.0f;
    const int x = (int)(uv.x * page.size), y = (int)((1 - uv.y) * page.size);
    const uint8_t* p = &page.rgba[((size_t)y * page.size + x) * 4];
    return glm::vec4(p[0], p[1], p[2], p[3]);
}

static glm::vec3 Middle(const TexturedMesh& mesh, size_t t) {
    const glm::uvec3 i = mesh.triangles[t];
    return (mesh.vertices[i.x] + mesh.vertices[i.y] + mesh.vertices[i.z]) / 3.0f;
}

// The mean difference between the texture and the paint where photos show it; the worst 1 % is left out.
static float Error(const TexturedMesh& mesh) {
    std::vector<float> errors;
    for (size_t t = 0; t < mesh.triangles.size(); ++t) {
        if (mesh.view[t] < 0) continue;
        const glm::vec3 p = Middle(mesh, t), d = glm::abs(glm::vec3(Texel(mesh, t)) - Paint(p, OnPlate(p)));
        errors.push_back((d.x + d.y + d.z) / 3);
    }
    std::sort(errors.begin(), errors.end());
    errors.resize(errors.size() * 99 / 100);
    float sum = 0;
    for (float e : errors) sum += e;
    return errors.empty() ? 1e9f : sum / errors.size();
}

static bool Sound(const TexturedMesh& mesh, size_t triangles) {  // all indices and places are valid
    bool ok = mesh.triangles.size() == triangles && mesh.uv_triangles.size() == triangles && mesh.page.size() == triangles &&
              mesh.view.size() == triangles && mesh.normals.size() == mesh.vertices.size() && std::is_sorted(mesh.page.begin(), mesh.page.end());
    for (size_t t = 0; ok && t < triangles; ++t) {
        ok = mesh.page[t] >= 0 && mesh.page[t] < (int)mesh.pages.size();
        for (int k = 0; k < 3; ++k) ok = ok && mesh.triangles[t][k] < mesh.vertices.size() && mesh.uv_triangles[t][k] < mesh.uvs.size();
    }
    for (const glm::vec2& uv : mesh.uvs) ok = ok && uv.x > 0 && uv.y > 0 && uv.x < 1 && uv.y < 1;
    return ok;
}

static void TestColours() {
    printf("colours, hidden places, unseen triangles\n");
    const Mesh scene = Scene();
    const std::vector<View> views = Cameras();
    TextureSettings settings;
    settings.page_size = 1024;
    TexturedMesh out;
    int alone = 0, most = 0;  // photos are read one by one
    const LoadPhoto load = [&](int v, int shrink, Photo& photo) { most = std::max(most, ++alone); photo = Take(views[v], shrink); --alone; return true; };
    CHECK(MakeTextures(scene, views, settings, load, kQuiet, out));
    CHECK(Sound(out, scene.triangles.size()));
    CHECK(most == 1);
    CHECK((int)out.pages.size() <= settings.max_pages);
    const float error = Error(out);
    printf("  %d charts, %d photos, %zu pages, error %.2f\n", out.charts, out.views_used, out.pages.size(), error);
    CHECK(error < 1.2f);      // half a photo pixel beside: 1.3 to 1.7
    CHECK(out.charts < 25);   // few seams
    size_t black = 0;         // between the pieces are the colours around them, for smaller versions of the page
    for (const TexturePage& page : out.pages) for (size_t i = 0; i < page.rgba.size(); i += 4) black += page.rgba[i] + page.rgba[i + 1] + page.rgba[i + 2] < 60;
    CHECK(black == 0);
    size_t unseen = 0, wrong = 0, wall = 0, wall_unseen = 0;
    for (size_t t = 0; t < out.triangles.size(); ++t) {
        const glm::vec3 p = Middle(out, t), colour(Texel(out, t));
        if (OnBack(p)) {
            unseen += out.view[t] < 0;
            wrong += out.view[t] >= 0;
            wrong += colour.r < 150 || colour.g > 60;  // like the plate, the nearest thing with a colour
        } else if (!OnPlate(p)) {
            ++wall;
            wall_unseen += out.view[t] < 0;
            wrong += colour.r > 150;  // the plate's red on the wall
            wrong += colour.g < 50;   // the wall has no such colour, also where no photo shows it
        } else {
            wrong += colour.r < 120;
        }
        CHECK(Texel(out, t).a == 255);
    }
    CHECK(unseen == 450);
    CHECK(out.views_used > 3 && out.views_used <= (int)views.size());
    CHECK(wrong < 20);  // of 8400; photo and mesh don't end at the same pixel
    CHECK(wall_unseen < wall / 10);

    settings.hide_unseen = true;
    CHECK(MakeTextures(scene, views, settings, load, kQuiet, out));
    for (size_t t = 0; t < out.triangles.size(); ++t) CHECK(Texel(out, t).a == (out.view[t] < 0 ? 0 : 255));
}

static void TestExposure() {
    printf("photos of different brightness\n");
    const Mesh scene = Scene();
    std::vector<View> views = Cameras();
    const auto light = [](int v) { return v % 2 ? 0.75f : 1.1f; };
    const LoadPhoto load = [&](int v, int shrink, Photo& photo) { photo = Take(views[v], shrink, light(v)); return true; };
    TextureSettings settings;
    settings.page_size = 1024;
    TexturedMesh out;
    CHECK(MakeTextures(scene, views, settings, load, kQuiet, out));
    std::vector<float> ratios;  // to the real colour: any, but the same everywhere
    for (size_t t = 0; t < out.triangles.size(); ++t)
        if (out.view[t] >= 0) ratios.push_back(Texel(out, t).g / Paint(Middle(out, t), OnPlate(Middle(out, t))).g);
    std::sort(ratios.begin(), ratios.end());
    const float spread = ratios[ratios.size() * 9 / 10] / ratios[ratios.size() / 10];
    printf("  brightness varies by %.1f %% (photos: 47 %%)\n", 100 * (spread - 1));
    CHECK(spread < 1.12f);
    // a known exposure can be given
    for (int v = 0; v < (int)views.size(); ++v) views[v].gain = glm::vec3(1 / light(v));
    CHECK(MakeTextures(scene, views, settings, load, kQuiet, out));
    CHECK(Error(out) < 4);
}

// Darker towards the corners: that no single factor per photo evens out.
static void TestSeams() {
    printf("seams\n");
    const Mesh scene = Scene();
    const std::vector<View> views = Cameras();
    const LoadPhoto load = [&](int v, int shrink, Photo& photo) {
        photo = Take(views[v], shrink);
        for (int y = 0; y < photo.height; ++y) for (int x = 0; x < photo.width; ++x) {
            const float dx = 2.0f * x / photo.width - 1, dy = 2.0f * y / photo.height - 1, light = 1 - 0.2f * (dx * dx + dy * dy);
            for (int k = 0; k < 3; ++k) photo.rgb[(size_t)(y * photo.width + x) * 3 + k] = (uint8_t)(photo.rgb[(size_t)(y * photo.width + x) * 3 + k] * light);
        }
        return true;
    };
    TextureSettings settings;
    settings.page_size = 1024;
    TexturedMesh out;
    CHECK(MakeTextures(scene, views, settings, load, kQuiet, out));
    std::map<std::pair<uint32_t, uint32_t>, size_t> edges;
    double step[2] = {}, count[2] = {};  // of the error across an edge: within a photo, between two
    for (size_t t = 0; t < out.triangles.size(); ++t) for (int k = 0; k < 3; ++k) {
        const uint32_t a = out.triangles[t][k], b = out.triangles[t][(k + 1) % 3];
        const auto other = edges.find({b, a});
        edges[{a, b}] = t;
        if (other == edges.end() || out.view[t] < 0 || out.view[other->second] < 0) continue;
        const auto off = [&](size_t i) { return Texel(out, i).g / Paint(Middle(out, i), OnPlate(Middle(out, i))).g; };
        const int seam = out.view[t] != out.view[other->second];
        step[seam] += std::fabs(off(t) - off(other->second));
        ++count[seam];
    }
    printf("  brightness changes by %.1f %% at %.0f seams, %.1f %% elsewhere\n", 100 * step[1] / count[1], count[1], 100 * step[0] / count[0]);
    CHECK(count[1] > 50);
    CHECK(step[1] / count[1] < 1.3 * step[0] / count[0] + 0.002);
}

// Every photo has its own fine stripes, which no correction of colours evens out. At a seam both photos are mixed, so the
// page shows the same on both sides of it.
static void TestFade() {
    printf("photos fade into each other\n");
    const Mesh scene = Scene();
    const std::vector<View> views = Cameras();
    TextureSettings settings;
    settings.page_size = 1024;
    settings.align = false;
    TexturedMesh out;
    CHECK(MakeTextures(scene, views, settings, [&](int v, int shrink, Photo& photo) {
        photo = Take(views[v], shrink);
        for (int y = 0; y < photo.height; ++y) for (int x = 0; x < photo.width; ++x) for (int k = 0; k < 3; ++k) {
            uint8_t& value = photo.rgb[(size_t)(y * photo.width + x) * 3 + k];
            value = (uint8_t)glm::clamp(value + 25 * std::sin((v % 2 ? x : y) * shrink * 0.25f + v), 0.0f, 255.0f);
        }
        return true;
    }, kQuiet, out));
    std::map<std::pair<uint32_t, uint32_t>, std::pair<size_t, int>> edges;
    double step = 0;
    int count = 0;
    for (size_t t = 0; t < out.triangles.size(); ++t) for (int k = 0; k < 3; ++k) {
        const uint32_t a = out.triangles[t][k], b = out.triangles[t][(k + 1) % 3];
        const auto other = edges.find({b, a});
        edges[{a, b}] = {t, k};
        if (other == edges.end() || out.view[t] < 0 || out.view[other->second.first] < 0 || out.view[t] == out.view[other->second.first]) continue;
        for (float along : {0.25f, 0.5f, 0.75f}) {
            glm::vec3 here(0), there(0);
            here[k] = 1 - along, here[(k + 1) % 3] = along;
            there[other->second.second] = along, there[(other->second.second + 1) % 3] = 1 - along;
            step += std::fabs(PageAt(out, t, here).g - PageAt(out, other->second.first, there).g);
            ++count;
        }
    }
    printf("  the two sides of a seam differ by %.1f\n", step / count);
    CHECK(count > 100);
    CHECK(step / count < 11);
}

// Something stands in front of one photo, each of them in turn.
static void TestPasserBy() {
    printf("something only one photo shows\n");
    const Mesh scene = Scene();
    const std::vector<View> views = Cameras();
    TextureSettings settings;
    settings.page_size = 1024;
    settings.align = false;
    TexturedMesh out;
    size_t wrong = 0;
    for (int bad = 0; bad < (int)views.size(); ++bad) {
        CHECK(MakeTextures(scene, views, settings, [&](int v, int shrink, Photo& photo) {
            photo = Take(views[v], shrink);
            for (int y = 0; v == bad && y < photo.height; ++y) for (int x = photo.width / 3; x < photo.width * 2 / 3; ++x)
                for (int k = 0; k < 3; ++k) photo.rgb[(size_t)(y * photo.width + x) * 3 + k] = k == 1 ? 10 : 240;
            return true;
        }, kQuiet, out));
        for (size_t t = 0; t < out.triangles.size(); ++t) wrong += Texel(out, t).b > 200 && Texel(out, t).g < 50;
    }
    printf("  %zu triangles show it\n", wrong);
    CHECK(wrong < 40);  // of all 9 times 8400
}

static void TestSharpness() {
    printf("blurred photos\n");
    const Mesh scene = Scene();
    std::vector<View> views = Cameras();
    const auto blurred = [](int v) { return v % 2 == 1; };
    TextureSettings settings;
    settings.page_size = 1024;
    TexturedMesh out;
    CHECK(MakeTextures(scene, views, settings, [&](int v, int shrink, Photo& photo) {
        photo = blurred(v) ? Blurred(Take(views[v], shrink), 8 / shrink) : Take(views[v], shrink);
        return true;
    }, kQuiet, out));
    size_t bad = 0, all = 0;
    for (int v : out.view) if (v >= 0) bad += blurred(v), ++all;
    printf("  %.1f %% of the triangles have a blurred photo\n", 100.0 * bad / all);
    CHECK(bad < all / 20);
}

// Two passes over the same place: first slow, then fast and nearer, so that all photos of that one are smeared alike and
// comparing each with those before and after it shows nothing. Without a pattern only the speed tells them apart.
static void TestFastPass() {
    printf("a fast pass, nearer than the slow one\n");
    const Mesh scene = Scene();
    const int slow = 9;
    std::vector<View> views = Cameras();
    for (int i = 0; i < slow; ++i) {
        views[i].time = 100 + 0.9 * i;
        View view = views[i];
        view.time = 200 + 0.1 * i;
        view.camera_to_world[3].z = 0.4f;
        views.push_back(view);
    }
    TextureSettings settings;
    settings.page_size = 1024;
    settings.align = false;
    TexturedMesh out;
    for (int kind = 0; kind < 4; ++kind) {  // pattern and speed, only the pattern, only the speed, thirty fast passes and only the pattern
        if (kind == 1) for (View& view : views) view.time = -1;
        if (kind == 2) for (int i = 0; i < 2 * slow; ++i) views[i].time = i < slow ? 100 + 0.9 * i : 200 + 0.1 * (i - slow);
        if (kind == 3) {
            for (int i = slow; i < 30 * slow; ++i) views.push_back(views[i]);
            for (View& view : views) view.time = -1;
        }
        CHECK(MakeTextures(scene, views, settings, [&](int v, int shrink, Photo& photo) {
            photo = Take(views[v], shrink);
            if (v >= slow) photo = Smeared(photo, 24 / shrink);
            if (kind == 2) std::fill(photo.rgb.begin(), photo.rgb.end(), (uint8_t)128);
            return true;
        }, kQuiet, out));
        size_t bad = 0, all = 0;  // where both passes show it
        for (size_t t = 0; t < out.triangles.size(); ++t) {
            const glm::vec3 p = Middle(out, t);
            if (out.view[t] < 0 || std::fabs(p.x) > 1 || std::fabs(p.y) > 0.6f) continue;
            bad += out.view[t] >= slow;
            ++all;
        }
        printf("  %.1f %% of the triangles have a smeared photo\n", 100.0 * bad / all);
        CHECK(all > 1000 && bad < all / 20);
    }
}

// A small picture on a plain wall. The grain of the photos is all there is to see on the wall, and the nearer a photo, the
// more grain per metre: if that counted as detail, the nearer, smeared pass would be the sharper one.
static void TestGrain() {
    printf("grain on a plain wall\n");
    std::vector<glm::vec3> corners;
    Grid(corners, {-1.5f, -1}, {1.5f, 1}, kWall, 75, 50);
    const Mesh scene = Weld(corners);
    const int slow = 9;
    std::vector<View> views = Cameras();
    for (int i = 0; i < slow; ++i) {
        views.push_back(views[i]);
        views.back().camera_to_world[3].z = 0.4f;
    }
    const float half = 0.25f;  // of the picture (m)
    TextureSettings settings;
    settings.page_size = 1024;
    settings.align = false;
    TexturedMesh out;
    for (const float light : {25.0f, 60.0f, 120.0f}) for (const float grain : {1.0f, 2.0f, 3.0f}) {
        CHECK(MakeTextures(scene, views, settings, [&](int v, int shrink, Photo& photo) {
            const View& view = views[v];
            photo.width = view.width / shrink;
            photo.height = view.height / shrink;
            photo.rgb.clear();
            for (int y = 0; y < photo.height; ++y) for (int x = 0; x < photo.width; ++x) {
                const glm::vec2 at = (glm::vec2(x, y) + 0.5f) * (float)shrink - 0.5f;
                const glm::vec3 from(view.camera_to_world[3]);
                const glm::vec3 ray = glm::mat3(view.camera_to_world) * glm::vec3((at.x - view.camera.cx) / view.camera.fx, (at.y - view.camera.cy) / view.camera.fy, 1);
                const glm::vec3 p = from + ray * ((kWall - from.z) / ray.z);
                const bool picture = std::max(std::fabs(p.x), std::fabs(p.y)) <= half;
                const float value = light * (picture ? 1 + 0.5f * std::sin(p.x * 60) * std::cos(p.y * 50) : 1);
                photo.rgb.insert(photo.rgb.end(), 3, (uint8_t)(value + 0.5f));
            }
            if (v >= slow) photo = Smeared(photo, 24 / shrink);
            std::mt19937 random(v);  // the grain comes after the smear
            std::normal_distribution<float> any(0, grain);
            for (size_t i = 0; i < photo.rgb.size(); i += 3)
                photo.rgb[i] = photo.rgb[i + 1] = photo.rgb[i + 2] = (uint8_t)glm::clamp(photo.rgb[i] + any(random) + 0.5f, 0.0f, 255.0f);
            return true;
        }, kQuiet, out));
        size_t bad = 0, all = 0;
        for (size_t t = 0; t < out.triangles.size(); ++t) {
            const glm::vec3 p = Middle(out, t);
            if (out.view[t] < 0 || std::max(std::fabs(p.x), std::fabs(p.y)) > half) continue;
            bad += out.view[t] >= slow;
            ++all;
        }
        printf("  brightness %.0f, grain %.0f: %.1f %% of the picture has a smeared photo\n", light, grain, 100.0 * bad / all);
        CHECK(all > 200 && bad < all / 20);
    }
}

// A part of a board in front of the wall is missing in the mesh. The photos from the front show that part of the board and are
// the best ones by all else; it must not be painted on the wall behind. Photos from the side see the wall there.
static void TestHole() {
    printf("a hole in the mesh\n");
    const float board = 1.6f, left = -0.5f, end = -0.1f, right = 0.1f, half = 0.5f;  // the mesh ends at `end`, the board at `right`
    std::vector<glm::vec3> corners;
    Grid(corners, {-1.5f, -1}, {1.5f, 1}, kWall, 75, 50);
    Grid(corners, {left, -half}, {end, half}, board, 10, 25);
    const int front = 4;
    std::vector<View> views;
    for (int i = 0; i < 7; ++i) {
        View view = Cameras()[4];
        const bool side = i >= front;
        const float angle = side ? -0.61f : 0;
        view.camera_to_world[0] = glm::vec4(std::cos(angle), 0, -std::sin(angle), 0);
        view.camera_to_world[2] = glm::vec4(std::sin(angle), 0, std::cos(angle), 0);
        view.camera_to_world[3] = side ? glm::vec4(1.4f, 0.05f * (i - 5), 0, 1) : glm::vec4(0.03f * (i - 1.5f), 0, 0, 1);
        views.push_back(view);
    }
    TextureSettings settings;
    settings.align = false;
    TexturedMesh out;
    CHECK(MakeTextures(Weld(corners), views, settings, [&](int v, int shrink, Photo& photo) {
        const View& view = views[v];
        const glm::vec3 from(view.camera_to_world[3]);
        photo.width = view.width / shrink;
        photo.height = view.height / shrink;
        photo.rgb.clear();
        for (int y = 0; y < photo.height; ++y) for (int x = 0; x < photo.width; ++x) {
            const glm::vec2 at = (glm::vec2(x, y) + 0.5f) * (float)shrink - 0.5f;
            const glm::vec3 ray = glm::mat3(view.camera_to_world) * glm::vec3((at.x - view.camera.cx) / view.camera.fx, (at.y - view.camera.cy) / view.camera.fy, 1);
            const glm::vec3 near = from + ray * ((board - from.z) / ray.z), far = from + ray * ((kWall - from.z) / ray.z);
            const bool on = near.x >= left && near.x <= right && std::fabs(near.y) <= half;
            const glm::vec3 colour = Paint(on ? near : far, on);
            for (int k = 0; k < 3; ++k) photo.rgb.push_back((uint8_t)(colour[k] + 0.5f));
        }
        return true;
    }, kQuiet, out));
    size_t bad = 0, all = 0;
    for (size_t t = 0; t < out.triangles.size(); ++t) {
        const glm::vec3 p = Middle(out, t);
        if (p.z < 1.9f || p.x < -0.1f || p.x > 0.1f || std::fabs(p.y) > 0.4f) continue;
        bad += out.view[t] < front;
        ++all;
    }
    printf("  %.1f %% of the wall behind the hole shows the board\n", 100.0 * bad / all);
    CHECK(all > 100 && bad < all / 20);
}

// A thing in front of a large triangle, which none of its corners and not its middle shows.
static void TestLargeTriangles() {
    printf("large triangles\n");
    std::vector<glm::vec3> corners;
    Grid(corners, {-0.8f, -0.6f}, {0.8f, 0.6f}, kWall, 1, 1);
    Grid(corners, {-0.035f, -0.035f}, {0.035f, 0.035f}, 0.8f, 2, 2);
    std::vector<View> views(2, Cameras()[4]);
    views[0].camera_to_world = views[1].camera_to_world = glm::mat4(1.0f);
    views[1].camera_to_world[3].x = 0.75f;  // from here it isn't in front
    views[1].camera.cx += 180;
    TextureSettings settings;
    settings.align = false;
    TexturedMesh out;
    CHECK(MakeTextures(Weld(corners), views, settings, [&](int v, int shrink, Photo& photo) { photo = Take(views[v], shrink); return true; }, kQuiet, out));
    int wall = 0;
    for (size_t t = 0; t < out.triangles.size(); ++t) {
        if (Middle(out, t).z < 1.5f) continue;
        CHECK(out.view[t] == 1);
        ++wall;
    }
    CHECK(wall == 2);
}

static void TestPlaces() {
    printf("photos from slightly wrong places\n");
    const Mesh scene = Scene();
    const std::vector<View> real = Cameras();
    std::vector<View> views = real;
    std::mt19937 random(3);
    std::normal_distribution<float> any(0, 1);
    for (View& view : views) for (int k = 0; k < 3; ++k) view.camera_to_world[3][k] += 0.012f * any(random);
    const LoadPhoto load = [&](int v, int shrink, Photo& photo) { photo = Take(real[v], shrink); return true; };
    // how far apart the photos show the same place (pixels)
    const auto apart = [&](const std::vector<PhotoPlace>& places) {
        double sum = 0;
        int count = 0;
        for (float x = -1; x <= 1; x += 0.25f) for (float y = -0.8f; y <= 0.8f; y += 0.2f) {
            std::vector<glm::vec2> shifts;
            for (size_t v = 0; v < places.size(); ++v) {
                const glm::vec4 p(x, y, kWall, 1);
                const glm::vec2 now = places[v].At(glm::vec3(places[v].to_camera * p)), right = PhotoPlace(real[v]).At(glm::vec3(PhotoPlace(real[v]).to_camera * p));
                if (right.x > 20 && right.y > 20 && right.x < 460 && right.y < 620) shifts.push_back(now - right);
            }
            glm::vec2 mean(0);
            for (const glm::vec2& s : shifts) mean += s / (float)shifts.size();
            for (const glm::vec2& s : shifts) sum += glm::dot(s - mean, s - mean), ++count;
        }
        return std::sqrt(sum / count);
    };
    std::vector<PhotoPlace> places, before;
    for (const View& view : views) before.emplace_back(view);
    AlignPhotos(scene, views, load, [](int) {}, places);
    printf("  photos disagree by %.2f pixels, %.2f before\n", apart(places), apart(before));
    CHECK(apart(places) < 0.4 * apart(before));
    for (size_t v = 0; v < places.size(); ++v)  // never far from where the phone was
        CHECK(glm::distance(glm::vec3(glm::inverse(places[v].to_camera)[3]), glm::vec3(views[v].camera_to_world[3])) < 0.0501f);
}

// Tiles that all look the same: the photos agree at many wrong places too.
static void TestPattern() {
    printf("regular pattern\n");
    const Mesh scene = Scene();
    const std::vector<View> views = Cameras();
    const auto tiles = [](const View& view, int shrink) {
        Photo photo = Take(view, shrink);
        const glm::vec3 from(view.camera_to_world[3]);
        for (int y = 0; y < photo.height; ++y) for (int x = 0; x < photo.width; ++x) {
            const glm::vec2 at = (glm::vec2(x, y) + 0.5f) * (float)shrink - 0.5f;
            const glm::vec3 ray = glm::mat3(view.camera_to_world) * glm::vec3((at.x - view.camera.cx) / view.camera.fx, (at.y - view.camera.cy) / view.camera.fy, 1);
            const glm::vec3 p = from + ray * ((kWall - from.z) / ray.z);
            const uint8_t value = (int)(std::floor(p.x / 0.03f) + std::floor(p.y / 0.03f)) & 1 ? 200 : 60;
            for (int k = 0; k < 3; ++k) photo.rgb[(size_t)(y * photo.width + x) * 3 + k] = value;
        }
        return photo;
    };
    std::vector<PhotoPlace> places;
    AlignPhotos(scene, views, [&](int v, int shrink, Photo& photo) { photo = tiles(views[v], shrink); return true; }, [](int) {}, places);
    float worst = 0, off = 0;
    for (size_t v = 0; v < places.size(); ++v) {
        worst = std::max(worst, glm::distance(glm::vec3(glm::inverse(places[v].to_camera)[3]), glm::vec3(views[v].camera_to_world[3])));
        const glm::vec4 middle = views[v].camera_to_world * glm::vec4(0, 0, 2, 1);
        off = std::max(off, glm::distance(places[v].At(glm::vec3(places[v].to_camera * middle)), glm::vec2(views[v].camera.cx, views[v].camera.cy)));
    }
    printf("  moved by at most %.0f mm, %.1f pixels\n", 1000 * worst, off);
    CHECK(worst < 0.0501f);

    // photos that only fit if one place was wrong by 9 cm: the phone is never that wrong, so the photo stays where it was
    std::vector<View> moved = views;
    moved[4].camera_to_world[3].x += 0.09f;
    AlignPhotos(scene, moved, [&](int v, int shrink, Photo& photo) { photo = Take(views[v], shrink); return true; }, [](int) {}, places);
    const float off_by = glm::distance(glm::vec3(glm::inverse(places[4].to_camera)[3]), glm::vec3(moved[4].camera_to_world[3]));
    printf("  one photo from 90 mm beside its place: moved by %.0f mm\n", 1000 * off_by);
    CHECK(off_by < 0.0501f);
}

static void TestBrokenPhotos() {
    printf("missing and broken photos\n");
    const Mesh scene = Scene();
    std::vector<View> views = Cameras();
    TextureSettings settings;
    settings.page_size = 1024;
    TexturedMesh out;
    views[0].width = views[0].height = 0;  // left out by the caller
    CHECK(MakeTextures(scene, views, settings, [&](int v, int shrink, Photo& photo) {
        CHECK(v != 0);
        if (v == 3) return false;                   // can't be read
        photo = Take(views[v], shrink);
        if (v == 5) photo = Photo();                // nothing in it
        return true;
    }, kQuiet, out));
    CHECK(Sound(out, scene.triangles.size()));
    for (int v : out.view) CHECK(v != 0 && v != 3 && v != 5);
    CHECK(Error(out) < 4);

    // breaks after it was chosen: its triangles still get about the right colour
    CHECK(MakeTextures(scene, views, settings, [&](int v, int shrink, Photo& photo) {
        if (shrink == 1 && v == 4) return false;
        photo = Take(views[v], shrink);
        if (shrink == 1 && v == 2) photo.width = photo.height = 5, photo.rgb.resize(75);
        return true;
    }, kQuiet, out));
    CHECK(Sound(out, scene.triangles.size()));
    CHECK(Error(out) < 25);

    // no photo at all
    CHECK(MakeTextures(scene, views, settings, [](int, int, Photo&) { return false; }, kQuiet, out));
    CHECK(Sound(out, scene.triangles.size()) && out.views_used == 0);
    CHECK(MakeTextures(scene, {}, settings, [](int, int, Photo&) { return false; }, kQuiet, out));
    CHECK(Sound(out, scene.triangles.size()) && Texel(out, 0).a == 255);
    CHECK(!MakeTextures(Mesh(), views, settings, [](int, int, Photo&) { return false; }, kQuiet, out));
}

// Closing a surface (Poisson) makes such triangles. Pixels beside them once got a place in the photo beyond any int.
static void TestNeedles() {
    printf("triangles thin as needles\n");
    std::mt19937 random(5);
    std::uniform_real_distribution<float> one(0, 1);
    std::vector<glm::vec3> corners;
    for (int i = 0; i < 20000; ++i) {
        const glm::vec3 a(one(random) * 2.4f - 1.2f, one(random) * 1.4f - 0.7f, kWall);
        const float angle = one(random) * 6.283f, thin = std::pow(10.0f, -7 + 4 * one(random));
        const glm::vec3 along = (0.01f + 0.05f * one(random)) * glm::vec3(std::cos(angle), std::sin(angle), one(random) - 0.5f);
        const glm::vec3 b = a + along, c = a + along * one(random) + thin * glm::vec3(-std::sin(angle), std::cos(angle), 0);
        corners.insert(corners.end(), {a, c, b});
    }
    const Mesh needles = Weld(corners);
    const std::vector<View> views = Cameras();
    TextureSettings settings;
    settings.page_size = 1024;
    TexturedMesh out;
    CHECK(MakeTextures(needles, views, settings, [&](int v, int shrink, Photo& photo) { photo = Take(views[v], shrink); return true; }, kQuiet, out));
    CHECK(Sound(out, needles.triangles.size()));
}

// Noise gives thousands of pieces of one triangle, more than there is room for.
static void TestSpecks() {
    printf("many tiny pieces\n");
    std::vector<glm::vec3> corners;
    Grid(corners, {-1.5f, -1}, {1.5f, 1}, kWall, 75, 50);
    std::mt19937 random(7);
    std::uniform_real_distribution<float> one(0, 1);
    for (int i = 0; i < 30000; ++i) {  // most behind the wall, half of them facing the cameras
        glm::vec3 a(one(random) * 3 - 1.5f, one(random) * 2 - 1, kWall + 0.1f + one(random));
        if (i < 3000) a.z = kWall - 0.1f;  // in front: the cameras see some of them
        corners.insert(corners.end(), {a, a + glm::vec3(0, 0.01f, 0), a + glm::vec3(i % 2 ? 0.01f : -0.01f, 0, 0)});
    }
    const Mesh scene = Weld(corners);
    const std::vector<View> views = Cameras();
    TextureSettings settings;
    settings.page_size = 512;  // room for 4096 pieces at 64 pixels
    settings.max_pages = 1;
    const LoadPhoto load = [&](int v, int shrink, Photo& photo) { photo = Take(views[v], shrink); return true; };
    TexturedMesh out;
    CHECK(MakeTextures(scene, views, settings, load, kQuiet, out));
    CHECK(out.pages.size() == 1 && out.simplified == 1 && Sound(out, scene.triangles.size()));
    float error = 0;
    int wall = 0;
    for (size_t t = 0; t < out.triangles.size(); ++t) {
        const glm::vec3 p = Middle(out, t);
        if (std::fabs(p.z - kWall) > 0.05f || out.view[t] < 0 || std::max(std::fabs(p.x), std::fabs(p.y)) < 0.8f) continue;  // no plate in front
        error += std::fabs(Texel(out, t).g - Paint(p, false).g);
        ++wall;
    }
    printf("  %d pieces, one pixel is %.0f mm, error %.1f\n", out.charts, out.texel * 1000, error / wall);
    CHECK(out.charts > 30000 && out.texel < 0.012f && error / wall < 8);
    settings.hide_unseen = true;
    CHECK(MakeTextures(scene, views, settings, load, kQuiet, out));
    int specks = 0;
    for (size_t t = 0; t < out.triangles.size(); ++t) {
        CHECK(Texel(out, t).a == (out.view[t] < 0 ? 0 : 255));
        specks += out.view[t] >= 0 && Middle(out, t).z < kWall - 0.05f;
    }
    CHECK(specks > 100);
    // so little room that the mesh has to become simpler, but never none at all
    settings.page_size = 32;
    CHECK(MakeTextures(scene, views, settings, load, kQuiet, out));
    printf("  hardly any room: simplified %.0f, one pixel is %.0f mm\n", out.simplified, out.texel * 1000);
    CHECK(Sound(out, out.triangles.size()));
    double left = 0;  // m2 of the wall
    for (const glm::uvec3& t : out.triangles) {
        const glm::vec3 a = out.vertices[t.x], n = glm::cross(out.vertices[t.y] - a, out.vertices[t.z] - a);
        if (std::fabs(a.z - kWall) < 0.01f) left += glm::length(n) / 2;
    }
    printf("  %.2f of 6 m2 of the wall are left\n", left);
    CHECK(left > 5.7);
}

// Pieces of a few pixels, close together on the page: those that share cells and those that just don't.
static void TestTinyPieces() {
    printf("colours of tiny pieces\n");
    std::vector<glm::vec3> corners;
    for (float x = -1.2f; x < 1.2f; x += 0.02f) for (float y = -0.8f; y < 0.8f; y += 0.02f) {
        if (std::max(std::fabs(x), std::fabs(y)) < 0.7f) continue;  // no plate in front
        const glm::vec3 a(x, y, kWall);
        corners.insert(corners.end(), {a, a + glm::vec3(0, 0.012f, 0), a + glm::vec3(0.012f, 0, 0)});
    }
    const Mesh scene = Weld(corners);
    const std::vector<View> views = Cameras();
    for (int side : {256, 1024}) {
        TextureSettings settings;
        settings.page_size = side;
        settings.max_pages = 1;
        settings.align = false;
        TexturedMesh out;
        CHECK(MakeTextures(scene, views, settings, [&](int v, int shrink, Photo& photo) { photo = Take(views[v], shrink); return true; }, kQuiet, out));
        CHECK(Sound(out, scene.triangles.size()));
        double error = 0;  // at the corners, where the colours beside the piece count too
        for (size_t t = 0; t < out.triangles.size(); ++t) for (int k = 0; k < 3; ++k) {
            glm::vec3 w(0);
            w[k] = 1;
            const glm::vec3 d = glm::abs(PageAt(out, t, w) - Paint(out.vertices[out.triangles[t][k]], false));
            error += (d.x + d.y + d.z) / 9 / out.triangles.size();
        }
        std::vector<glm::vec2> places;
        for (const glm::uvec3& t : out.uv_triangles) places.push_back(out.uvs[t.x]);
        std::sort(places.begin(), places.end(), [](const glm::vec2& a, const glm::vec2& b) { return a.x != b.x ? a.x < b.x : a.y < b.y; });
        const size_t different = std::unique(places.begin(), places.end()) - places.begin();
        printf("  page of %d: %zu places for %zu pieces, one pixel is %.1f mm, error %.1f\n", side, different, places.size(), out.texel * 1000, error);
        CHECK(error < (side < 1000 ? 3 : 0.4));
        size_t strange = 0;  // colours that the wall doesn't have, also between the pieces
        for (size_t i = 0; i < out.pages[0].rgba.size(); i += 4) {
            const uint8_t* p = &out.pages[0].rgba[i];
            strange += p[0] < 35 || p[0] > 85 || p[1] < 65 || p[1] > 175 || p[2] < 85 || p[2] > 175;
        }
        CHECK(strange == 0);
    }
}

static void TestFewPages() {
    printf("little room\n");
    const Mesh scene = Scene();
    const std::vector<View> views = Cameras();
    TextureSettings settings;
    settings.page_size = 256;
    settings.max_pages = 1;
    TexturedMesh out;
    CHECK(MakeTextures(scene, views, settings, [&](int v, int shrink, Photo& photo) { photo = Take(views[v], shrink); return true; }, kQuiet, out));
    CHECK(out.pages.size() == 1 && Sound(out, scene.triangles.size()));
    printf("  one pixel is %.0f mm, error %.1f\n", out.texel * 1000, Error(out));
    CHECK(Error(out) < 12);
}

static void TestPack() {
    printf("pages\n");
    std::mt19937 random(5);
    std::vector<Shape> shapes;
    size_t cells = 0;
    for (int i = 0; i < 400; ++i) {
        Shape shape;
        shape.width = 1 + random() % (i < 10 ? 100 : 20);
        shape.height = 1 + random() % (i < 10 ? 100 : 20);
        shape.used.resize(shape.width * shape.height);
        for (int y = 0; y < shape.height; ++y) for (int x = 0; x < shape.width; ++x)  // triangles and boxes
            cells += shape.used[y * shape.width + x] = i % 2 || x * shape.height <= y * shape.width;
        shapes.push_back(shape);
    }
    std::vector<Place> places;
    CHECK(Pack(shapes, 200, 4, places));
    std::map<int, std::vector<int>> pages;
    bool overlap = false, outside = false;
    for (size_t i = 0; i < shapes.size(); ++i) {
        std::vector<int>& page = pages[places[i].page];
        page.resize(200 * 200);
        for (int y = 0; y < shapes[i].height; ++y) for (int x = 0; x < shapes[i].width; ++x) {
            if (!shapes[i].used[y * shapes[i].width + x]) continue;
            const int px = places[i].x + x, py = places[i].y + y;
            if (px < 0 || py < 0 || px >= 200 || py >= 200) { outside = true; continue; }
            overlap = overlap || page[py * 200 + px]++;
        }
    }
    CHECK(!overlap);
    CHECK(!outside);
    printf("  %zu cells on %zu pages of 40000\n", cells, pages.size());
    CHECK(pages.size() <= cells / 40000 / 0.75 + 1);
    CHECK(!Pack(shapes, 200, 1, places) || cells < 40000);
    CHECK(!Pack({Shape{201, 1, std::vector<uint8_t>(201, 1)}}, 200, 4, places));
}

static void TestSimplify() {
    printf("fewer triangles\n");
    // a ball
    std::vector<glm::vec3> corners;
    const int n = 60;
    const auto at = [&](int i, int j) {
        const float a = 2 * 3.14159265f * (j % n) / n, b = 3.14159265f * i / n;
        return i == 0 ? glm::vec3(0, 0, 1) : i == n ? glm::vec3(0, 0, -1) : glm::vec3(std::sin(b) * std::cos(a), std::sin(b) * std::sin(a), std::cos(b));
    };
    for (int i = 0; i < n; ++i) for (int j = 0; j < n; ++j) {
        if (i > 0) corners.insert(corners.end(), {at(i, j), at(i + 1, j), at(i, j + 1)});
        if (i < n - 1) corners.insert(corners.end(), {at(i, j + 1), at(i + 1, j), at(i + 1, j + 1)});
    }
    const Mesh ball = Weld(corners), small = Simplify(ball, 5);
    printf("  ball: %zu -> %zu vertices\n", ball.vertices.size(), small.vertices.size());
    CHECK(small.vertices.size() < ball.vertices.size() / 4);
    std::map<std::pair<uint32_t, uint32_t>, int> edges;
    for (const glm::uvec3& t : small.triangles) for (int k = 0; k < 3; ++k) ++edges[{t[k], t[(k + 1) % 3]}];
    bool closed = true;
    for (const auto& e : edges) closed = closed && e.second == 1 && edges.count({e.first.second, e.first.first});
    CHECK(closed);
    float worst = 0, inward = 0;
    for (size_t i = 0; i < small.vertices.size(); ++i) {
        worst = std::max(worst, std::fabs(glm::length(small.vertices[i]) - 1));
        inward = std::max(inward, -glm::dot(small.normals[i], small.vertices[i]));
    }
    CHECK(worst < 0.02f);
    CHECK(inward == 0);

    // a flat piece keeps its outline
    corners.clear();
    Grid(corners, {0, 0}, {1, 1}, 0, 30, 30);
    const Mesh flat = Simplify(Weld(corners), 10);
    double area = 0;
    for (const glm::uvec3& t : flat.triangles) area += 0.5 * glm::length(glm::cross(flat.vertices[t.y] - flat.vertices[t.x], flat.vertices[t.z] - flat.vertices[t.x]));
    printf("  square: %zu vertices, area %.4f\n", flat.vertices.size(), area);
    CHECK(std::fabs(area - 1) < 0.001);
    CHECK(flat.vertices.size() < 200);

    // many loose pieces: they stay, and the surface keeps as much as without them
    corners.clear();
    Grid(corners, {0, 0}, {3, 2}, 0, 150, 100);
    const size_t alone = Simplify(Weld(corners), 3).triangles.size();
    std::mt19937 random(9);
    std::uniform_real_distribution<float> one(0, 1);
    for (int i = 0; i < 10000; ++i) {
        const glm::vec3 a(3 * one(random), 2 * one(random), 1 + one(random)), x(0.01f, 0, 0), y(0, 0.01f, 0), z(0, 0, 0.01f);
        if (i % 4) {
            corners.insert(corners.end(), {a, a + x, a + y});
        } else {  // closed
            for (int k = 0; k < 8; ++k) {
                const glm::vec3 p = k & 1 ? x : -x, q = k & 2 ? y : -y, r = k & 4 ? z : -z;
                if ((k ^ k >> 1 ^ k >> 2) & 1) corners.insert(corners.end(), {a + p, a + q, a + r});
                else corners.insert(corners.end(), {a + p, a + r, a + q});
            }
        }
    }
    const Mesh many = Simplify(Weld(corners), 3);
    size_t surface = 0;
    for (const glm::uvec3& t : many.triangles) surface += many.vertices[t.x].z < 0.5f;
    printf("  wall: %zu triangles, %zu with 10000 loose pieces; %zu of those\n", alone, surface, many.triangles.size() - surface);
    CHECK(surface > alone * 0.95 && surface < alone * 1.05);
    CHECK(many.triangles.size() - surface >= 7500 + 2500 * 4 && many.triangles.size() - surface < 7500 + 2500 * 8);

    // joining
    const Mesh joined = Weld({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}, {5, 5, 5}, {5, 5, 5}, {6, 6, 6}});
    CHECK(joined.vertices.size() == 4 && joined.triangles.size() == 2);
}

static void TestFile() {
    printf("files\n");
    TexturedMesh mesh;
    mesh.vertices = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}};
    mesh.normals.assign(4, {0, 0, 1});
    mesh.uvs = {{0.1f, 0.1f}, {0.2f, 0.1f}, {0.1f, 0.2f}, {0.5f, 0.5f}, {0.6f, 0.6f}, {0.5f, 0.6f}};
    mesh.triangles = {{0, 1, 2}, {1, 3, 2}};
    mesh.uv_triangles = {{0, 1, 2}, {3, 4, 5}};
    mesh.page = {0, 1};
    mesh.pages.resize(2);
    const std::string path = "texture_test.obj";
    CHECK(PageName("a/b.c.obj", 1) == "b.c_1.png");
    CHECK(WriteObj(mesh, path, glm::mat3(0, 0, -1, 0, 1, 0, 1, 0, 0)));
    std::FILE* file = std::fopen(path.c_str(), "r");
    std::string text;
    char line[200];
    while (file && std::fgets(line, sizeof(line), file)) text += line;
    if (file) std::fclose(file);
    CHECK(text.find("mtllib texture_test.mtl\n") == 0);
    CHECK(text.find("v 0.000000 0.000000 -1.000000\n") != std::string::npos);  // (1, 0, 0), turned
    CHECK(text.find("usemtl texture_test_0\nf 1/1/1 2/2/2 3/3/3\nusemtl texture_test_1\nf 2/4/2 4/5/4 3/6/3\n") != std::string::npos);
    CHECK(!WriteObj(mesh, "no/such/folder/x.obj"));
    std::remove(path.c_str());
    std::remove("texture_test.mtl");
}

int main(int argc, char** argv) {
    const std::pair<const char*, void (*)()> tests[] = {{"colours", TestColours}, {"exposure", TestExposure}, {"seams", TestSeams}, {"fade", TestFade}, {"passer", TestPasserBy}, {"sharp", TestSharpness}, {"fast", TestFastPass}, {"grain", TestGrain}, {"hole", TestHole},
        {"large", TestLargeTriangles}, {"places", TestPlaces}, {"pattern", TestPattern}, {"broken", TestBrokenPhotos}, {"needles", TestNeedles}, {"specks", TestSpecks},
        {"tiny", TestTinyPieces}, {"few", TestFewPages}, {"pack", TestPack}, {"simplify", TestSimplify}, {"file", TestFile}};
    for (const auto& test : tests) if (argc < 2 || !std::strcmp(argv[1], test.first)) test.second();
    printf(failures ? "%d checks FAILED\n" : "all tests passed\n", failures);
    return failures ? 1 : 0;
}
