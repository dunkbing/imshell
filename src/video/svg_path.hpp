// svg path data (the `d` of a <path>) turned into a polyline, and a stroke ribbon cut from it: pure, no ImGui, so a frame that
// draws one depends only on its numbers. flattening depends on the path and the scale alone, never on the frame
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace imshell::video::svg {
    struct Pt {
        float x = 0.f, y = 0.f;
    };

    // a flattened path, in output pixels (the path's own units times the scale). `start[i]` is the arc length where sub-path i begins
    struct Path {
        std::vector<std::vector<Pt>> sub;
        std::vector<std::vector<float>> cum; // arc length from the sub-path's first point, per point
        std::vector<float> start;
        float length = 0.f;
    };

    // M m L l H h V v C c S s Q q T t Z z; an arc (A a) is refused. false with `error` set when the data is malformed
    bool flatten(std::string_view d, float scale, Path& out, std::string& error);

    struct Sample {
        Pt p, tangent; // tangent is a unit vector
    };
    // the point and direction at fraction t (0..1) of the whole arc length
    Sample at(const Path& path, float t);

    struct Stroke {
        float width = 4.f;
        std::vector<float> widths; // two or more: the width along the whole path, interpolated; the trim does not move it
        float t0 = 0.f, t1 = 1.f;  // trim: the part of the arc length that is drawn
        float jitter = 0.f;        // 0..1: a smooth, seeded wobble of the width and of the line
        int seed = 0;
    };
    // a run of points with a radius each; consecutive points are joined by round-capped segments
    struct Run {
        std::vector<Pt> p;
        std::vector<float> r;
    };
    std::vector<Run> ribbon(const Path& path, const Stroke& stroke);
} // namespace imshell::video::svg
