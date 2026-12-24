// The textured model as files other programs can read.
// SPDX-FileCopyrightText: 2026 Parallax contributors
// SPDX-License-Identifier: BSD-3-Clause
#include <cstdio>

#include "texture.h"

namespace parallax {

namespace {
std::string Base(const std::string& path) {  // "a/b.obj": "b"
    const size_t slash = path.find_last_of("/\\"), start = slash == std::string::npos ? 0 : slash + 1;
    return path.substr(start, path.rfind('.') - start);
}

// Everything `write` prints, under a temporary name until it is complete.
template <typename F>
bool WriteWhole(const std::string& path, const F& write) {
    const std::string temporary = path + ".tmp";
    std::FILE* file = std::fopen(temporary.c_str(), "w");
    if (!file) return false;
    write(file);
    bool ok = !std::ferror(file);
    ok = std::fclose(file) == 0 && ok;
#ifdef _WIN32
    if (ok) std::remove(path.c_str());  // rename() replaces files everywhere else
#endif
    ok = ok && std::rename(temporary.c_str(), path.c_str()) == 0;
    if (!ok) std::remove(temporary.c_str());
    return ok;
}
}  // namespace

std::string PageName(const std::string& path, int page) { return Base(path) + "_" + std::to_string(page) + ".png"; }

bool WriteObj(const TexturedMesh& mesh, const std::string& path, const glm::mat3& turn) {
    const std::string base = Base(path);
    std::remove(path.c_str());
    if (!WriteWhole(path.substr(0, path.rfind('.')) + ".mtl", [&](std::FILE* file) {
            for (int i = 0; i < (int)mesh.pages.size(); ++i) {
                const std::string image = PageName(path, i);
                std::fprintf(file, "newmtl %s_%d\nKa 1.00 1.00 1.00\nKd 1.00 1.00 1.00\nKs 0.00 0.00 0.00\nNs 20.00\nillum 2\n"
                             "map_Ka %s\nmap_Kd %s\n\n", base.c_str(), i, image.c_str(), image.c_str());
            }
        })) return false;
    return WriteWhole(path, [&](std::FILE* file) {
        std::fprintf(file, "mtllib %s.mtl\n", base.c_str());
        for (const glm::vec3& vertex : mesh.vertices) {
            const glm::vec3 v = turn * vertex;
            std::fprintf(file, "v %f %f %f\n", v.x, v.y, v.z);
        }
        for (const glm::vec3& normal : mesh.normals) {
            const glm::vec3 n = turn * normal;
            std::fprintf(file, "vn %.4f %.4f %.4f\n", n.x, n.y, n.z);
        }
        for (const glm::vec2& t : mesh.uvs) std::fprintf(file, "vt %.6f %.6f\n", t.x, t.y);
        int page = -1;
        for (size_t i = 0; i < mesh.triangles.size(); ++i) {
            if (mesh.page[i] != page) std::fprintf(file, "usemtl %s_%d\n", base.c_str(), page = mesh.page[i]);
            const glm::uvec3 v = mesh.triangles[i] + 1u, t = mesh.uv_triangles[i] + 1u;
            std::fprintf(file, "f %u/%u/%u %u/%u/%u %u/%u/%u\n", v.x, t.x, v.x, v.y, t.y, v.y, v.z, t.z, v.z);
        }
    });
}

}  // namespace parallax
