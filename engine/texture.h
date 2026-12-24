// Photos onto a finished mesh: a mesh and the photos of a scan in, a mesh with texture pages out.
//
// Every triangle gets the photo that shows it best: not hidden (tested against the mesh), sharp, straight on and near,
// and agreeing with the other photos of the same place. Neighbours share a photo where that costs little. The colours of
// the photos are evened out, and at the seams that are left one photo fades into the next. Overview: README.md.
//
// SPDX-FileCopyrightText: 2026 Parallax contributors
// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include <array>
#include <functional>
#include <string>

#include "engine.h"

namespace parallax {

struct Photo {
    int width = 0, height = 0;
    std::vector<uint8_t> rgb;  // top row first
};

// Where a photo was taken.
struct View {
    Camera camera;              // in pixels of the full photo
    int width = 0, height = 0;  // of the full photo; 0: leave this photo out
    glm::mat4 camera_to_world{1.0f};
    double time = -1;           // when it was taken (s); negative: unknown
    glm::vec3 gain{1.0f};       // its colours are multiplied by this first, e.g. to undo a known exposure
};

struct TextureSettings {
    int page_size = 2048;           // pixels; a multiple of 4
    int max_pages = 4;
    float finest = 0.0005f;         // texture pixels are never smaller than this on the surface (m)
    bool align = true;              // correct the places of the photos first, so that they agree with each other
    bool hide_unseen = false;       // what no photo shows becomes transparent instead of getting the colours around it
    bool simplify = true;           // simplify the mesh (Simplify) if its many small pieces leave too little room on the pages
};

struct TexturePage {
    int size = 0;
    std::vector<uint8_t> rgba;      // top row first
};

struct TexturedMesh {
    std::vector<glm::vec3> vertices, normals;  // the normals belong to the vertices
    std::vector<glm::vec2> uvs;                // 0..1, v = 1 is the top of the page (as in OBJ files)
    std::vector<glm::uvec3> triangles;         // vertices; sorted by page
    std::vector<glm::uvec3> uv_triangles;      // the same triangles, indices into uvs
    std::vector<int> page;                     // of every triangle
    std::vector<TexturePage> pages;
    // for logs and tests
    std::vector<int> view;                     // of every triangle; -1: no photo shows it
    int charts = 0;
    int views_used = 0;                        // photos on the pages. 0: only one colour, the textures say nothing
    float texel = 0;                           // size of a texture pixel on the surface (m), where the photos are fine enough
    float simplified = 1;                      // the factor, if it had to be
};

// Reads photo `view`, at least 1/shrink of its size in each direction. False: it can't be read and is left out.
using LoadPhoto = std::function<bool(int view, int shrink, Photo& photo)>;

// align photo done of count; compare photo done of count; choose and pack; paint photo done of count
enum class TextureStep { kAlign, kLook, kPlan, kPaint };
using TextureProgress = std::function<void(TextureStep step, int done, int count)>;

// The photos are read one by one, up to four times: small to align them, to see how sharp they are and to compare
// them, then in full those that are used. The mesh must have
// shared vertices, triangles counter-clockwise seen from outside. False: it has no triangles, or doesn't fit in the pages.
bool MakeTextures(const Mesh& mesh, const std::vector<View>& views, const TextureSettings& settings, const LoadPhoto& load,
                  const TextureProgress& progress, TexturedMesh& out);

// The same shape with about 1/factor of the vertices; flat areas lose the most. Normals are made new, colours dropped.
// No edge gets longer than `longest` (m): a large triangle often has no photo that shows all of it.
Mesh Simplify(const Mesh& mesh, float factor, float longest = 0.2f);

// Unit normals of the vertices from the triangles around them.
void MakeNormals(Mesh& mesh);

// Joins vertices at exactly the same place and drops triangles without area and vertices without triangles.
// Three corners per triangle; their normals, if there are any for all of them, are kept.
Mesh Weld(const std::vector<glm::vec3>& corners, const std::vector<glm::vec3>& normals = {});

// The name of page `page` of the model `path` ("a/b.obj": "b_0.png"). Writing the pages is up to the caller.
std::string PageName(const std::string& path, int page);

// Writes the model as path (.obj) and its material file (.mtl). `turn` is applied to everything first. Either both are
// complete or, on failure, path isn't there.
bool WriteObj(const TexturedMesh& mesh, const std::string& path, const glm::mat3& turn = glm::mat3(1.0f));

// --- parts of the above, public for the tests ---

// As int, not outside low..high; low if it is not a number. A plain cast of such a value is undefined, and differs
// between PC and phone.
inline int ToInt(float value, int low, int high) { return value > low ? (value < high ? (int)value : high) : low; }

// The corrected place of a photo.
struct PhotoPlace {
    explicit PhotoPlace(const View& view);
    glm::mat4 to_camera;
    Camera camera;
    int width, height;            // of the full photo
    std::vector<glm::vec2> bend;  // pixels, at the points of a coarse grid over the photo; empty: none

    glm::vec2 Straight(const glm::vec3& p) const { return glm::vec2(camera.fx * p.x / p.z + camera.cx, camera.fy * p.y / p.z + camera.cy); }
    glm::vec2 At(const glm::vec3& p) const;  // where a point in the camera's axes is in the photo (pixels)
    glm::ivec2 Grid() const;                 // points of the grid
    void Corners(const glm::vec2& at, int* index, float* part) const;  // the four around a place, and how much of each
};
void AlignPhotos(const Mesh& mesh, const std::vector<View>& views, const LoadPhoto& load,
                 const std::function<void(int done)>& progress, std::vector<PhotoPlace>& places);

// A piece of texture as a grid of cells, some of them used.
struct Shape {
    int width = 0, height = 0;   // cells
    std::vector<uint8_t> used;   // width * height
};
struct Place {
    int page = -1, x = 0, y = 0;  // cells
};
// Finds places without overlap on square pages of `side` cells. False: they don't fit on max_pages.
bool Pack(const std::vector<Shape>& shapes, int side, int max_pages, std::vector<Place>& places);

}  // namespace parallax
