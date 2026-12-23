#include "data/dataset.h"
#include "gl/opengl.h"
#include "thread/errors.h"
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <sstream>
#include <sys/stat.h>
#ifdef ANDROID
#include <sys/system_properties.h>
#include "thread/worker.h"
#endif

namespace oc {

#ifdef ANDROID
    namespace {
        // One writer thread for the process, never destroyed (see Worker). 16 jobs: a
        // fused frame queues about 5 (texture frame, pose, state, preview, point cloud),
        // so the queue holds about three frames; then the frame worker waits.
        Worker* Writer() {
            static Worker* writer = new Worker("3dr-writer", 16);
            return writer;
        }

        bool SyncWritesRequested() {
            char value[PROP_VALUE_MAX] = {0};
            __system_property_get("debug.scanner.dataset_sync", value);
            return strcmp(value, "1") == 0;
        }
    }
#endif

    Dataset::Dataset(std::string path) {
        dataset = path;
#ifdef ANDROID
        sync_ = SyncWritesRequested();
        LOGI("Dataset %s: %s writes", path.c_str(), sync_ ? "synchronous" : "asynchronous");
#else
        sync_ = true;
#endif
    }

    Dataset::~Dataset() {
        Flush();
    }

    void Dataset::Flush() {
#ifdef ANDROID
        if (!sync_)
            Writer()->WaitIdle();
#endif
    }

    int Dataset::Pending() {
#ifdef ANDROID
        if (!sync_)
            return (int)Writer()->Pending();
#endif
        return 0;
    }

    void Dataset::Post(std::function<void()> job) {
#ifdef ANDROID
        // on the writer itself (a job that writes more): run inline, PostWait would wait
        // for room that only this thread can make
        if (!sync_ && !Writer()->IsWorkerThread() && Writer()->PostWait(job))
            return;
#endif
        job();
    }

    bool Dataset::WriteFile(const std::string& filename, const void* data, size_t size) {
        FILE* file = fopen(filename.c_str(), "wb");
        if (!file) {
            LOGE("Dataset: cannot create %s", filename.c_str());
            return false;
        }
        bool ok = fwrite(data, 1, size, file) == size;
        if (fclose(file) != 0)
            ok = false;
        if (!ok)
            LOGE("Dataset: writing %s failed", filename.c_str());
        return ok;
    }

    bool Dataset::WriteFileReported(const std::string& filename, const void* data, size_t size) {
        if (WriteFile(filename, data, size))
            return true;
        //the scan goes on, but the user should know the dataset is incomplete
        Errors::Report("dataset write", errno);
        return false;
    }

    void Dataset::WriteAsync(const std::string& filename, std::string bytes, std::function<void(bool)> done) {
        if (sync_) {
            bool ok = WriteFileReported(filename, bytes.data(), bytes.size());
            if (done) done(ok);
            return;
        }
        // the lambda owns the bytes: the caller's data may change or be freed at once
        auto shared = std::make_shared<std::string>(std::move(bytes));
        Post([filename, shared, done] {
            bool ok = WriteFileReported(filename, shared->data(), shared->size());
            if (done) done(ok);
        });
    }

    std::string Dataset::GetFileName(int index, std::string extension) {
        std::ostringstream ss;
        ss << index;
        std::string number = ss.str();
        while(number.size() < 8)
            number = "0" + number;
        return dataset + "/" + number + extension;
    }

    std::vector<float> Dataset::ReadDistortion() {
        Flush();
        std::vector<float> output;

        int size = 0;
        FILE* file = fopen((dataset + "/distortion.txt").c_str(), "r");
        if (file) {
            fscanf(file, "%d\n", &size);
            for (int i = 0; i < size; i++) {
                float value = 0;
                fscanf(file, "%f\n", &value);
                output.push_back(value);
            }
            fclose(file);
        } else {
            for (int i = 0; i < 3; i++) {
                output.push_back(0);
            }
        }

        return output;
    }

    bool Dataset::HasPose(int index) {
        Flush();
        FILE* file = fopen(GetFileName(index, ".mat").c_str(), "r");
        if (!file)
            return false;
        fclose(file);
        return true;
    }

    std::vector<glm::mat4> Dataset::ReadPose(int index) {
        Flush();
        std::vector<glm::mat4> output;
        FILE* file = fopen(GetFileName(index, ".mat").c_str(), "r");
        if (!file) {
            LOGE("Dataset: no pose file %d", index);
            return std::vector<glm::mat4>(MAX_CAMERA, glm::mat4(1));
        }
        for (int i = 0; i < MAX_CAMERA; i++) {
            glm::mat4 mat(0);
            for (int j = 0; j < 4; j++) {
                if (feof(file)) {
                    break;
                }
                fscanf(file, "%f %f %f %f\n", &mat[j][0], &mat[j][1], &mat[j][2], &mat[j][3]);
            }
            output.push_back(mat);
        }
        fclose(file);
        return output;
    }

    void Dataset::ReadState(int &count, int &width, int &height, double& cx, double& cy, double& fx, double& fy) {
        Flush();
        FILE* file = fopen((dataset + "/state.txt").c_str(), "r");
        if (file) {
            fscanf(file, "%d %d %d %lf %lf %lf %lf\n", &count, &width, &height, &cx, &cy, &fx, &fy);
            fclose(file);
        }
    }

    float Dataset::ReadYaw() {
        Flush();
        float yaw = -90;
        FILE* file = fopen((dataset + "/rotation.txt").c_str(), "r");
        if (file) {
            fscanf(file, "%f\n", &yaw);
            fclose(file);
        }
        return yaw;
    }

    void Dataset::WriteDistortion(const std::vector<float>& data) {
        // Called for every fused frame with the same values (ARCore reports none): write
        // only when it changes.
        if (distortion_written && (data == written_distortion) && !distortion_failed_)
            return;
        std::ostringstream ss;
        char buffer[64];
        snprintf(buffer, sizeof(buffer), "%d\n", (int)data.size());
        ss << buffer;
        for (float value : data) {
            snprintf(buffer, sizeof(buffer), "%f\n", value);
            ss << buffer;
        }
        //remembered at once (so it is not queued again for every frame), but written again
        //if the queued write fails (distortion_failed_, set by the writer)
        distortion_failed_ = false;
        WriteAsync(dataset + "/distortion.txt", ss.str(), [this](bool ok) { if (!ok) distortion_failed_ = true; });
        written_distortion = data;
        distortion_written = true;
    }

    int Dataset::ReadFrameInfo(int index, double* values) {
        Flush();
        int count = 0;
        FILE* file = fopen(GetFileName(index, ".tms").c_str(), "r");
        if (file) {
            while ((count < 6) && (fscanf(file, "%lf", &values[count]) == 1))
                count++;
            fclose(file);
        }
        return count;
    }

    void Dataset::WritePose(int index, const std::vector<glm::mat4>& pose) {
        std::ostringstream ss;
        char buffer[256];
        for (int k = 0; k < MAX_CAMERA; k++)
            for (int i = 0; i < 4; i++) {
                snprintf(buffer, sizeof(buffer), "%f %f %f %f\n", pose[k][i][0], pose[k][i][1],
                                                               pose[k][i][2], pose[k][i][3]);
                ss << buffer;
            }
        WriteAsync(GetFileName(index, ".mat"), ss.str());
    }

    void Dataset::WriteState(int count, int width, int height, double cx, double cy, double fx, double fy) {
        char buffer[256];
        int size = snprintf(buffer, sizeof(buffer), "%d %d %d %lf %lf %lf %lf\n", count, width, height, cx, cy, fx, fy);
        //renamed when complete: without it all frames would be lost if the app is killed here
        const std::string path = dataset + "/state.txt", temp = path + ".tmp";
        WriteAsync(temp, std::string(buffer, (size_t)std::max(0, size)),
                   [path, temp](bool ok) { if (ok) rename(temp.c_str(), path.c_str()); });
    }

    void Dataset::WriteYaw(float yaw) {
        // rotation.txt is written once per session from the GL thread: never queue there
        // (PostWait could block the frame), write directly.
        char buffer[64];
        int size = snprintf(buffer, sizeof(buffer), "%f\n", yaw);
        WriteFileReported(dataset + "/rotation.txt", buffer, (size_t)std::max(0, size));
    }

    bool Dataset::HasPointCloud(int index) {
        Flush();
        //at least the point count: a process killed while writing leaves an empty file
        struct stat info;
        return (stat(GetFileName(index, ".pcl").c_str(), &info) == 0) &&
               (info.st_size >= (off_t)sizeof(uint32_t));
    }

    std::vector<glm::vec4> Dataset::ReadPointCloud(int index) {
        Flush();
        std::vector<glm::vec4> points;
        FILE* file = fopen(GetFileName(index, ".pcl").c_str(), "rb");
        uint32_t count = 0;
        struct stat info;
        if (!file) {
            //written last for a frame (reconstr.cc): a killed process can leave it out
            Errors::Report("dataset: frame without point cloud", index);
            return points;
        }
        if ((fread(&count, sizeof(uint32_t), 1, file) != 1) || (fstat(fileno(file), &info) != 0)) {
            Errors::Report("dataset: empty point cloud file", index);
        } else {
            points.resize(std::min((size_t)count, (size_t)info.st_size / sizeof(glm::vec4)));
            points.resize(points.empty() ? 0 : fread(points.data(), sizeof(glm::vec4), points.size(), file));
            if (points.size() != count)
                Errors::Report("dataset: truncated point cloud", index);
        }
        fclose(file);
        return points;
    }

    void Dataset::WritePointCloud(int index, const std::vector<glm::vec4>& points) {
        const uint32_t count = (uint32_t)points.size();
        std::string bytes((const char*)&count, sizeof(count));
        bytes.append((const char*)points.data(), points.size() * sizeof(glm::vec4));
        WriteAsync(GetFileName(index, ".pcl"), std::move(bytes));
    }

    std::string Dataset::ReadPreview(int index) {
        Flush();
        std::string bytes;
        FILE* file = fopen(GetFileName(index, ".bin").c_str(), "rb");
        struct stat info;
        if (!file || (fstat(fileno(file), &info) != 0)) {
            LOGE("Dataset: no preview file %d", index);
        } else {
            bytes.resize((size_t)info.st_size);
            bytes.resize(bytes.empty() ? 0 : fread(&bytes[0], 1, bytes.size(), file));
        }
        if (file)
            fclose(file);
        return bytes;
    }

    void Dataset::WritePreview(int index, std::string preview) {
        WriteAsync(GetFileName(index, ".bin"), std::move(preview));
    }
}
