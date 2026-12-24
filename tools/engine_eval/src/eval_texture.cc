// Puts the photos of a scan dataset onto a mesh with engine/texture.h, on the PC, as the app does after a scan.
//
// eval_texture --dataset DIR --mesh IN.obj --out OUT.obj [--world 1] [--pages 4] [--page-size 2048] [--simplify 1]
//              [--finest 0.0005] [--align 1] [--hide-unseen 1] [--fit 1] [--views FILE.txt]
// The mesh is in the frame of the app's saved models (so a model textured by Tango3DR can be textured again), with --world 1
// in ARCore's. --fit 0: never simplifies the mesh to make it fit.
// --views: writes which photo each triangle got.
#include <csetjmp>
#include <cstdio>

#include <jpeglib.h>
#include <png.h>

#include "common.h"
#include "texture.h"

using namespace eval;

struct JpegError {
    jpeg_error_mgr base;
    jmp_buf jump;
};

static bool readJpeg(const std::string& path, int shrink, parallax::Photo& out) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    jpeg_decompress_struct c;
    JpegError error;
    c.err = jpeg_std_error(&error.base);
    error.base.error_exit = [](j_common_ptr p) { longjmp(((JpegError*)p->err)->jump, 1); };
    if (setjmp(error.jump)) {
        jpeg_destroy_decompress(&c);
        fclose(f);
        return false;
    }
    jpeg_create_decompress(&c);
    jpeg_stdio_src(&c, f);
    jpeg_read_header(&c, TRUE);
    c.out_color_space = JCS_RGB;
    c.scale_num = 1;
    c.scale_denom = shrink;
    jpeg_start_decompress(&c);
    out.width = c.output_width;
    out.height = c.output_height;
    out.rgb.resize((size_t)out.width * out.height * 3);
    while (c.output_scanline < c.output_height) {
        uint8_t* row = &out.rgb[(size_t)c.output_scanline * out.width * 3];
        jpeg_read_scanlines(&c, &row, 1);
    }
    jpeg_finish_decompress(&c);
    jpeg_destroy_decompress(&c);
    fclose(f);
    return true;
}

static bool readObj(const std::string& path, const glm::mat3& turn, std::vector<glm::vec3>& corners) {
    FILE* f = fopen(path.c_str(), "r");
    if (!f) return false;
    std::vector<glm::vec3> vertices;
    char line[1024];
    while (fgets(line, sizeof(line), f)) {
        glm::vec3 v;
        if (sscanf(line, "v %f %f %f", &v.x, &v.y, &v.z) == 3) vertices.push_back(turn * v);
        if (line[0] != 'f' || line[1] != ' ') continue;
        const char* p = line + 1;
        for (int k = 0; k < 3; ++k) {
            corners.push_back(vertices.at(strtoul(p, nullptr, 10) - 1));
            for (++p; *p && *p != ' ';) ++p;
        }
    }
    fclose(f);
    return true;
}

int main(int argc, char** argv) {
    auto args = parseArgs(argc, argv);
    const auto number = [&](const char* key, double fallback) { return args.count(key) ? atof(args[key].c_str()) : fallback; };
    const Dataset ds(args["dataset"]);
    int count = 0, width = 0, height = 0;
    double cx = 0, cy = 0, fx = 0, fy = 0;
    if (!ds.ReadState(count, width, height, cx, cy, fx, fy)) return fprintf(stderr, "no dataset\n"), 1;
    const ExportFrame frame(ds.ReadYaw());
    const glm::mat3 to_export(glm::vec3(frame.s, 0, frame.c), glm::vec3(0, 1, 0), glm::vec3(-frame.c, 0, frame.s));
    std::vector<glm::vec3> corners;
    if (!readObj(args["mesh"], args.count("world") ? glm::mat3(1.0f) : glm::transpose(to_export), corners)) return fprintf(stderr, "no mesh\n"), 1;
    parallax::Mesh mesh = parallax::Weld(corners);
    std::vector<glm::vec3>().swap(corners);

    std::vector<parallax::View> views(count);
    for (int i = 0; i < count; ++i) {
        parallax::View& view = views[i];
        Mat4 pose;
        if (!ds.ReadColorPose(i, pose)) continue;
        for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r) view.camera_to_world[c][r] = pose.m[c][r];
        view.width = width;
        view.height = height;
        const FrameInfo info = ds.ReadFrameInfo(i);
        if (info.count >= 2) view.sharpness = (float)info.v[1];
        view.camera = info.count == 6 ? parallax::Camera{(float)info.v[4], (float)info.v[5], (float)info.v[2], (float)info.v[3]}
                                      : parallax::Camera{(float)fx, (float)fy, (float)cx, (float)cy};
    }
    parallax::TextureSettings settings;
    settings.max_pages = (int)number("pages", 4);
    settings.page_size = (int)number("page-size", 2048);
    settings.finest = (float)number("finest", settings.finest);
    settings.align = number("align", 1) > 0;
    settings.hide_unseen = args.count("hide-unseen") > 0;
    settings.simplify = number("fit", 1) > 0;
    Clock clock;
    double read = 0, paint = 0, plan = 0, look = 0;
    if (number("simplify", 1) > 1) {
        const size_t before = mesh.triangles.size();
        mesh = parallax::Simplify(mesh, (float)number("simplify", 1));
        printf("simplified %zu -> %zu triangles, %.1f s\n", before, mesh.triangles.size(), clock.ms() / 1000);
    }
    const double start = clock.ms();
    parallax::TexturedMesh out;
    const bool ok = parallax::MakeTextures(mesh, views, settings, [&](int i, int shrink, parallax::Photo& photo) {
        const double t = clock.ms();
        const bool good = readJpeg(ds.FileName(i, ".jpg"), shrink, photo);
        read += clock.ms() - t;
        return good;
    }, [&](parallax::TextureStep step, int done, int) {
        if (step == parallax::TextureStep::kLook && !look) look = clock.ms();
        if (step == parallax::TextureStep::kPlan) plan = clock.ms();
        if (step == parallax::TextureStep::kPaint && done == 1) paint = clock.ms();
    }, out);
    const double end = clock.ms();
    if (!ok) return fprintf(stderr, "no textures\n"), 1;
    const std::string path = args["out"];
    const std::string folder = path.substr(0, path.find_last_of("/\\") + 1);
    for (int i = 0; i < (int)out.pages.size(); ++i) {
        png_image image;
        memset(&image, 0, sizeof(image));
        image.version = PNG_IMAGE_VERSION;
        image.width = image.height = out.pages[i].size;
        image.format = PNG_FORMAT_RGBA;
        if (!png_image_write_to_file(&image, (folder + parallax::PageName(path, i)).c_str(), 0, out.pages[i].rgba.data(), 0, nullptr)) return 1;
    }
    if (!parallax::WriteObj(out, path, to_export)) return 1;
    double unseen = 0, all = 0;  // m2
    for (size_t t = 0; t < out.view.size(); ++t) {
        const glm::vec3 a = out.vertices[out.triangles[t].x], b = out.vertices[out.triangles[t].y] - a, c = out.vertices[out.triangles[t].z] - a;
        const double area = glm::length(glm::cross(b, c)) / 2;
        all += area;
        if (out.view[t] < 0) unseen += area;
    }
    printf("%zu triangles, %.2f %% of the surface unseen, %d charts, %d of %d photos, %zu pages, %.2f mm | align %.1f s, look %.1f s, plan %.1f s, paint %.1f s, "
           "all %.1f s, of that reading %.1f s | peak %.0f MB | simplified %.0f\n",
           out.triangles.size(), 100 * unseen / all, out.charts, out.views_used, count, out.pages.size(), out.texel * 1000,
           (look - start) / 1000, (plan - look) / 1000, (paint - plan) / 1000, (end - paint) / 1000, (end - start) / 1000, read / 1000, processMemory().peak_private_mb, out.simplified);
    if (args.count("views")) {
        FILE* f = fopen(args["views"].c_str(), "w");
        for (int v : out.view) fprintf(f, "%d\n", v);
        fclose(f);
    }
    return 0;
}
