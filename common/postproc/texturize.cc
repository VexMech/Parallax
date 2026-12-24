#include <postproc/texturize.h>

#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstring>
#include <time.h>
#include <png.h>
#include <turbojpeg.h>

#include <data/file3d.h>
#include <postproc/poisson.h>
#include <texture.h>
#include <thread/errors.h>

namespace oc {

    namespace {
        const float kPoissonSimplify = 5;   // Poisson makes a smooth surface, it needs no more
        const float kTooCoarse = 0.01f;     // m; with larger texture pixels the photos can hardly be recognized

        double Seconds() {
            struct timespec t;
            clock_gettime(CLOCK_MONOTONIC, &t);
            return t.tv_sec + t.tv_nsec * 1e-9;
        }

        parallax::Mesh ReadMesh(const std::string& path) {
            std::vector<Mesh> parts;
            File3d(path, false).ReadModel(INT_MAX, parts);
            std::vector<glm::vec3> corners, normals;
            for (Mesh& part : parts) {
                corners.insert(corners.end(), part.vertices.begin(), part.vertices.end());
                normals.insert(normals.end(), part.normals.begin(), part.normals.end());
                part.Destroy();
            }
            return parallax::Weld(corners, normals);
        }

        bool WriteMesh(const parallax::Mesh& mesh, const std::string& path) {
            FILE* file = fopen(path.c_str(), "w");
            if (!file) return false;
            for (size_t i = 0; i < mesh.vertices.size(); i++) {
                const glm::vec3 v = mesh.vertices[i], n = mesh.normals[i];
                fprintf(file, "v %f %f %f\nvn %f %f %f\n", v.x, v.y, v.z, n.x, n.y, n.z);
            }
            for (const glm::uvec3& triangle : mesh.triangles) {
                const glm::uvec3 t = triangle + 1u;
                fprintf(file, "f %u//%u %u//%u %u//%u\n", t.x, t.x, t.y, t.y, t.z, t.z);
            }
            const bool ok = !ferror(file);
            return (fclose(file) == 0) && ok;
        }

        // A closed surface made from the mesh; empty if that fails. Uses files starting with `base`.
        parallax::Mesh Close(const parallax::Mesh& mesh, const std::string& base) {
            const std::string path = base + ".obj";
            parallax::Mesh closed;
            if (WriteMesh(parallax::Simplify(mesh, kPoissonSimplify), path)) {
                Poisson().Process(path);
                closed = ReadMesh(path);
            }
            for (const char* end : {".obj", ".mtl", ".obj-before_poisson.ply", ".obj-after_poisson.ply"})
                remove((base + end).c_str());
            return closed;
        }

        // Reads a photo, 1/shrink of its size. It must have the size that the dataset says.
        bool ReadPhoto(const std::string& path, int width, int height, int shrink, parallax::Photo& photo) {
            FILE* file = fopen(path.c_str(), "rb");
            if (!file) return false;
            std::vector<unsigned char> jpeg;
            unsigned char buffer[65536];
            for (size_t size; (size = fread(buffer, 1, sizeof(buffer), file)) > 0;)
                jpeg.insert(jpeg.end(), buffer, buffer + size);
            fclose(file);
            tjhandle handle = tjInitDecompress();
            if (!handle) return false;
            int w = 0, h = 0, sampling = 0;
            bool ok = (tjDecompressHeader2(handle, jpeg.data(), jpeg.size(), &w, &h, &sampling) == 0) && (w == width) && (h == height);
            if (ok) {
                const tjscalingfactor scale = {1, shrink};
                photo.width = TJSCALED(w, scale);
                photo.height = TJSCALED(h, scale);
                photo.rgb.resize((size_t)photo.width * photo.height * 3);
                ok = tjDecompress2(handle, jpeg.data(), jpeg.size(), photo.rgb.data(), photo.width, 0, photo.height, TJPF_RGB, 0) == 0;
            }
            tjDestroy(handle);
            return ok;
        }

        bool WritePage(parallax::TexturePage& page, const std::string& path, bool alpha) {
            if (!alpha)
                for (size_t i = 0, count = page.rgba.size() / 4; i < count; i++)
                    memmove(&page.rgba[i * 3], &page.rgba[i * 4], 3);
            png_image image;
            memset(&image, 0, sizeof(image));
            image.version = PNG_IMAGE_VERSION;
            image.width = image.height = (png_uint_32)page.size;
            image.format = alpha ? PNG_FORMAT_RGBA : PNG_FORMAT_RGB;
            const bool ok = png_image_write_to_file(&image, path.c_str(), 0, page.rgba.data(), 0, nullptr) != 0;
            if (!ok) LOGE("Unable to write %s: %s", path.c_str(), image.message);
            std::vector<uint8_t>().swap(page.rgba);
            return ok;
        }

        std::vector<parallax::View> ReadViews(Dataset* dataset) {
            int count = 0, width = 0, height = 0;
            double cx = 0, cy = 0, fx = 0, fy = 0;
            dataset->ReadState(count, width, height, cx, cy, fx, fy);
            std::vector<parallax::View> views(std::max(0, count));
            for (int i = 0; i < count; i++) {
                if (!dataset->HasPose(i)) {
                    //with an identity pose the photo would be painted in the wrong place
                    Errors::Report("texture frame without pose", i);
                    continue;
                }
                parallax::View& view = views[i];
                view.width = width;
                view.height = height;
                view.camera_to_world = dataset->ReadPose(i)[COLOR_CAMERA];
                //old datasets have the last frame's camera only
                view.camera = {(float)fx, (float)fy, (float)cx, (float)cy};
                double info[6];
                const int known = dataset->ReadFrameInfo(i, info);
                if (known >= 1) view.time = info[0];
                if (known >= 6) view.camera = {(float)info[4], (float)info[5], (float)info[2], (float)info[3]};
            }
            return views;
        }

        Textured Run(Dataset* dataset, const std::string& input, const std::string& output, const TextureOptions& options,
                 const std::function<void(const std::string&)>& progress) {
            const double start = Seconds();
            progress("MERGE");
            parallax::Mesh mesh = ReadMesh(input);
            if (mesh.triangles.empty()) {
                Errors::Report("texturize: empty model", 0);
                return Textured::kNone;
            }
            if (options.poisson) {
                progress("POISSON");
                mesh = Close(mesh, output + "-closed");
                if (mesh.triangles.empty()) {
                    Errors::Report("texturize: poisson", 0);
                    return Textured::kNone;
                }
            }
            if (options.simplify > 1) {
                progress("SIMPLIFY");
                mesh = parallax::Simplify(mesh, options.simplify);
            }

            const std::vector<parallax::View> views = ReadViews(dataset);
            std::vector<char> broken(views.size(), 0);
            const auto load = [&](int view, int shrink, parallax::Photo& photo) {
                if (broken[view]) return false;
                if (ReadPhoto(dataset->GetFileName(view, ".jpg"), views[view].width, views[view].height, shrink, photo)) return true;
                Errors::Report("texture frame unreadable", view);
                broken[view] = 1;
                return false;
            };
            const auto show = [&](parallax::TextureStep step, int done, int count) {
                const std::string of = "/" + std::to_string(count);
                const int photos = (int)views.size();   //aligned once, looked at twice
                switch (step) {
                    case parallax::TextureStep::kAlign: progress("ANALYSE " + std::to_string(done) + "/" + std::to_string(3 * photos)); break;
                    case parallax::TextureStep::kLook: progress("ANALYSE " + std::to_string(photos + done) + "/" + std::to_string(3 * photos)); break;
                    case parallax::TextureStep::kPlan: progress("UNWRAP"); break;
                    case parallax::TextureStep::kPaint: progress("IMAGE " + std::to_string(done) + of); break;
                }
            };
            parallax::TextureSettings settings;
            settings.page_size = options.page_size;
            settings.max_pages = options.max_pages;
            settings.hide_unseen = options.poisson;
            parallax::TexturedMesh textured;
            if (!parallax::MakeTextures(mesh, views, settings, load, show, textured)) {
                Errors::Report("texturize: no room on the pages", options.max_pages);
                return Textured::kNone;
            }
            if (textured.views_used == 0) {
                Errors::Report("texturize: no photo on the model", (int)views.size());
                return Textured::kNone;
            }

            progress("CONVERT");
            const std::string folder = output.substr(0, output.find_last_of('/') + 1);
            for (int i = 0; i < (int)textured.pages.size(); i++)
                if (!WritePage(textured.pages[i], folder + parallax::PageName(output, i), options.poisson)) {
                    Errors::Report("texturize: writing a texture failed", errno);
                    return Textured::kNone;
                }
            const float yaw = glm::radians(dataset->ReadYaw()), s = glm::sin(-yaw), c = glm::cos(-yaw);
            if (!parallax::WriteObj(textured, output, glm::mat3(s, 0, c, 0, 1, 0, -c, 0, s))) {
                Errors::Report("texturize: writing the model failed", errno);
                return Textured::kNone;
            }
            LOGI("Texturize: %zu triangles, %d of %zu photos, %d pieces on %zu pages, %.2f mm per pixel, simplified %.0f, %.1f s", textured.triangles.size(),
                 textured.views_used, views.size(), textured.charts, textured.pages.size(), textured.texel * 1000, textured.simplified, Seconds() - start);
            if (textured.texel <= kTooCoarse) return Textured::kGood;
            Errors::Report("texturize: textures too coarse (mm)", (int)(textured.texel * 1000));
            return Textured::kCoarse;
        }
    }

    Textured Texturize(Dataset* dataset, const std::string& input, const std::string& output, const TextureOptions& options,
                   const std::function<void(const std::string&)>& progress) {
        Textured result = Textured::kNone;
        try {
            result = Run(dataset, input, output, options, progress);
        } catch (const std::exception& e) {   // mostly std::bad_alloc
            LOGE("Texturize failed: %s", e.what());
            Errors::Report("texturize", 0);
        }
        if (result == Textured::kNone) {
            remove(output.c_str());
            const std::string folder = output.substr(0, output.find_last_of('/') + 1);
            for (int i = 0; i < options.max_pages; i++)
                remove((folder + parallax::PageName(output, i)).c_str());
        }
        progress("");
        return result;
    }
}
