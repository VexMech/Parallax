#ifndef DATA_FRAMES_H
#define DATA_FRAMES_H

#include <data/dataset.h>
#include <data/image.h>
#include <engine.h>

namespace oc {

    /** Writes the frames of a running scan into its dataset: photo, camera and pose. */
    class ScanFrames {
    public:
        /** The files are written asynchronously (Dataset); the image may change right after this returns. */
        void Add(Image* image, double timestamp, const parallax::Camera& camera, const std::vector<glm::mat4>& pose, Dataset* dataset);
        void Clear(Dataset* dataset);
        void DeleteLast(Dataset* dataset);
        int GetLatestIndex(Dataset* dataset);
        /** Index of the last frame added by Add, without reading the dataset (live scan). */
        int GetLastAdded() { return count - 1; }

    private:
        void Read(Dataset* dataset);
        void Write(Dataset* dataset);

        int count = 0;
        int width = 0, height = 0;
        double cx = 0, cy = 0, fx = 0, fy = 0;
    };
}
#endif
