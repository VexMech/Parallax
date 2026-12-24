#include <memory>
#include <time.h>
#include <turbojpeg.h>
#include "data/frames.h"
#include "thread/errors.h"

namespace oc {

    namespace {
        // Written on the dataset writer thread. 95 instead of image.cc's 85, and full colour
        // resolution: these JPEGs are the only source of the final texture.
        const int kTextureFrameJpegQuality = 95;

        bool WriteFrameJpeg(const unsigned char* rgba, int width, int height, const std::string& filename, int quality) {
            tjhandle handle = tjInitCompress();
            if (!handle)
                return false;
            unsigned char* dst = nullptr;
            unsigned long size = 0;
            int ret = tjCompress2(handle, const_cast<unsigned char*>(rgba), width, 0, height,
                                  TJPF_RGBA, &dst, &size, TJSAMP_444, quality, TJFLAG_BOTTOMUP | TJFLAG_FASTDCT);
            bool ok = (ret == 0) && dst && Dataset::WriteFile(filename, dst, size);
            if (dst) tjFree(dst);
            tjDestroy(handle);
            return ok;
        }

        // Variance of the Laplacian of the luma on a 4x subsampled grid: a standard
        // focus / motion-blur measure (higher = sharper), like the texture measure in
        // tools/mesh_stats.py. Stored in <frame>.tms; texturing prefers sharp photos.
        float Sharpness(const unsigned char* d, int w, int h) {
            auto luma = [&](int x, int y) {
                const unsigned char* p = d + (y * w + x) * 4;
                return (77 * p[0] + 150 * p[1] + 29 * p[2]) >> 8;
            };
            double sum = 0, sum2 = 0;
            long count = 0;
            for (int y = 2; y < h - 2; y += 4) {
                for (int x = 2; x < w - 2; x += 4) {
                    int lap = luma(x - 2, y) + luma(x + 2, y) + luma(x, y - 2) + luma(x, y + 2) - 4 * luma(x, y);
                    sum += lap;
                    sum2 += (double)lap * lap;
                    count++;
                }
            }
            if (count == 0) return 0;
            double mean = sum / count;
            return (float)(sum2 / count - mean * mean);
        }
    }

    void ScanFrames::Add(Image *image, double timestamp, const parallax::Camera& camera,
                         const std::vector<glm::mat4>& pose, Dataset* dataset) {
        if (count == 0)
            Read(dataset);

        //JPEG encoding, the sharpness measure and the file writes run on the dataset writer
        //thread, from a copy of the frame (the GL thread replaces frame_image with the next frame)
        width = image->GetWidth();
        height = image->GetHeight();
        const int index = count++;
        int w = width, h = height;
        auto rgba = std::make_shared<std::vector<unsigned char> >(image->GetData(), image->GetData() + (size_t)w * h * 4);
        const double cx = this->cx = camera.cx, cy = this->cy = camera.cy, fx = this->fx = camera.fx, fy = this->fy = camera.fy;
        std::string jpg = dataset->GetFileName(index, ".jpg");
        std::string tms = dataset->GetFileName(index, ".tms");
        dataset->Post([rgba, w, h, index, jpg, tms, timestamp, cx, cy, fx, fy] {
            struct timespec t0, t1, t2;
            clock_gettime(CLOCK_MONOTONIC, &t0);
            if (!WriteFrameJpeg(rgba->data(), w, h, jpg, kTextureFrameJpegQuality))
                Errors::Report("texture frame JPEG", index);
            clock_gettime(CLOCK_MONOTONIC, &t1);

            //sharpness (texturing prefers sharp photos)
            float value = Sharpness(rgba->data(), w, h);
            clock_gettime(CLOCK_MONOTONIC, &t2);
            LOGI("texture frame %d: %dx%d, jpeg %.0f ms, sharpness %.0f (%.0f ms)", index, w, h,
                 (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) * 1e-6, value,
                 (t2.tv_sec - t1.tv_sec) * 1e3 + (t2.tv_nsec - t1.tv_nsec) * 1e-6);

            //timestamp, sharpness and this frame's intrinsics (autofocus moves them;
            //texturing and Undo use them per frame): "timestamp sharpness cx cy fx fy"
            char buffer[256];
            int size = snprintf(buffer, sizeof(buffer), "%lf %f %lf %lf %lf %lf", timestamp, value, cx, cy, fx, fy);
            Dataset::WriteFileReported(tms, buffer, (size_t)std::max(0, size));
        });

        dataset->WritePose(index, pose);
        Write(dataset);
    }

    void ScanFrames::Clear(Dataset* dataset) {
        count = 0;
        Write(dataset);
    }

    void ScanFrames::DeleteLast(Dataset* dataset) {
        Read(dataset);
        if (count > 0) {
            count--;
            Write(dataset);
        }
    }

    int ScanFrames::GetLatestIndex(Dataset* dataset) {
        Read(dataset);
        return count - 1;
    }

    void ScanFrames::Read(Dataset* dataset) {
        dataset->ReadState(count, width, height, cx, cy, fx, fy);
    }

    void ScanFrames::Write(Dataset* dataset) {
        dataset->WriteState(count, width, height, cx, cy, fx, fy);
    }
}
