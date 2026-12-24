#ifndef POSTPROC_TEXTURIZE_H
#define POSTPROC_TEXTURIZE_H

#include <functional>
#include <string>
#include <data/dataset.h>

namespace oc {

    struct TextureOptions {
        float simplify = 1;     // about this many times fewer triangles; 1: all of them
        int page_size = 2048;   // pixels
        int max_pages = 4;
        bool poisson = false;   // close the surface first; what no photo sees becomes transparent
    };

    /**
     * The last step after a scan: puts the photos of the dataset onto the untextured model `input` (OBJ, in the dataset's
     * world frame) with engine/texture.h and writes `output` (OBJ), its .mtl and its textures <output>_<n>.png, turned by
     * the dataset's yaw. `output` is complete or not there at all.
     *
     * A photo that can't be read is reported (Errors) and left out. kNone (reported too): there is no textured model, also
     * if no photo got onto it. kCoarse (reported too): there is one, but it shows little of the photos; keep the scan.
     * `progress` gets the texts for JNI.getEvent.
     */
    enum class Textured { kNone, kCoarse, kGood };  // the same numbers in JNI.java
    Textured Texturize(Dataset* dataset, const std::string& input, const std::string& output, const TextureOptions& options,
                   const std::function<void(const std::string&)>& progress);
}

#endif
