// Packing pieces of texture onto pages by their real shape, so that small ones fill the gaps of large ones.
// SPDX-FileCopyrightText: 2026 Parallax contributors
// SPDX-License-Identifier: BSD-3-Clause
#include <algorithm>
#include <numeric>

#include "texture.h"

namespace parallax {

namespace {
using Row = std::vector<uint64_t>;  // one bit per cell

// to |= from >> shift
void OrShifted(const Row& from, int shift, Row& to) {
    const size_t words = shift / 64, bits = shift % 64;
    for (size_t i = 0; i + words < from.size(); ++i) {
        uint64_t value = from[i + words] >> bits;
        if (bits && i + words + 1 < from.size()) value |= from[i + words + 1] << (64 - bits);
        to[i] |= value;
    }
}

struct Run { int y, x, length; };  // used cells side by side
}  // namespace

bool Pack(const std::vector<Shape>& shapes, int side, int max_pages, std::vector<Place>& places) {
    places.assign(shapes.size(), Place());
    std::vector<size_t> order(shapes.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {  // large ones first
        const auto size = [&](size_t i) { return std::max(shapes[i].width, shapes[i].height); };
        return size(a) != size(b) ? size(a) > size(b) : shapes[a].width * shapes[a].height > shapes[b].width * shapes[b].height;
    });

    const size_t words = (side + 63) / 64;
    std::vector<std::vector<Row>> pages;
    std::vector<std::vector<int>> left;  // free cells of each row
    std::vector<Run> runs;
    std::vector<int> need;
    Row blocked(words), wide(words), next(words);
    for (size_t index : order) {
        const Shape& shape = shapes[index];
        if (shape.width > side || shape.height > side) return false;
        runs.clear();
        need.assign(shape.height, 0);
        for (int y = 0; y < shape.height; ++y)
            for (int x = 0; x < shape.width; ++x) {
                if (!shape.used[(size_t)y * shape.width + x]) continue;
                if (!runs.empty() && runs.back().y == y && runs.back().x + runs.back().length == x) runs.back().length++;
                else runs.push_back({y, x, 1});
                need[y]++;
            }
        // the longest first: they rule out the most places
        std::sort(runs.begin(), runs.end(), [](const Run& a, const Run& b) { return a.length > b.length; });

        Place& place = places[index];
        for (int p = 0; place.page < 0; ++p) {
            if (p == (int)pages.size()) {
                if (p == max_pages) return false;
                pages.emplace_back(side, Row(words, 0));
                left.emplace_back(side, side);
            }
            for (int y = 0; y + shape.height <= side && place.page < 0; ++y) {
                bool room = true;
                for (int r = 0; r < shape.height && room; ++r) room = left[p][y + r] >= need[r];
                if (!room) continue;
                // bit x of `blocked`: the shape can't be at (x, y)
                std::fill(blocked.begin(), blocked.end(), 0);
                for (int x = side - shape.width + 1; x < (int)words * 64; ++x) blocked[x / 64] |= 1ull << (x % 64);
                bool full = false;
                for (size_t i = 0; i < runs.size() && !full; ++i) {
                    std::fill(wide.begin(), wide.end(), 0);
                    OrShifted(pages[p][y + runs[i].y], runs[i].x, wide);
                    for (int done = 1; done < runs[i].length;) {
                        const int step = std::min(done, runs[i].length - done);
                        next = wide;
                        OrShifted(wide, step, next);
                        wide.swap(next);
                        done += step;
                    }
                    full = true;
                    for (size_t w = 0; w < words; ++w) full = !~(blocked[w] |= wide[w]) && full;
                }
                if (full) continue;
                int x = 0;
                while (blocked[x / 64] >> (x % 64) & 1) ++x;
                place = {p, x, y};
                for (const Run& run : runs)
                    for (int i = 0; i < run.length; ++i) pages[p][y + run.y][(x + run.x + i) / 64] |= 1ull << ((x + run.x + i) % 64);
                for (int r = 0; r < shape.height; ++r) left[p][y + r] -= need[r];
            }
        }
    }
    return true;
}

}  // namespace parallax
