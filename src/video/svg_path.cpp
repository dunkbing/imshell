#include "svg_path.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>

namespace imshell::video::svg {
    namespace {
        float dist(Pt a, Pt b) { return std::hypot(b.x - a.x, b.y - a.y); }

        struct Reader {
            const char* p;
            const char* end;
            void skip() {
                while (p < end && (std::isspace(static_cast<unsigned char>(*p)) || *p == ',')) {
                    ++p;
                }
            }
            bool more() {
                skip();
                return p < end;
            }
            bool number(float& v) {
                skip();
                if (p >= end) {
                    return false;
                }
                char* stop = nullptr;
                const double d = std::strtod(p, &stop); // the data is a std::string copy, so this stops at its terminator
                if (stop == p) {
                    return false;
                }
                v = static_cast<float>(d);
                p = stop;
                return true;
            }
        };

        // points per curve: the control polygon at the output scale, a point every ~3 px. a function of the path and the scale only
        int steps(Pt a, Pt b, Pt c, Pt d, float scale) {
            const float length = (dist(a, b) + dist(b, c) + dist(c, d)) * scale;
            return std::clamp(static_cast<int>(std::ceil(length / 3.f)), 4, 128);
        }

        struct Builder {
            std::vector<std::vector<Pt>> sub;
            float scale = 1.f;
            void move(Pt p) {
                if (!sub.empty() && sub.back().size() < 2) {
                    sub.pop_back(); // a lone moveto draws nothing
                }
                sub.push_back({p});
            }
            void line(Pt p) { sub.back().push_back(p); }
            void cubic(Pt a, Pt b, Pt c, Pt d) {
                const int n = steps(a, b, c, d, scale);
                for (int i = 1; i <= n; ++i) {
                    const float t = static_cast<float>(i) / static_cast<float>(n), u = 1.f - t;
                    const float w0 = u * u * u, w1 = 3.f * u * u * t, w2 = 3.f * u * t * t, w3 = t * t * t;
                    sub.back().push_back({w0 * a.x + w1 * b.x + w2 * c.x + w3 * d.x, w0 * a.y + w1 * b.y + w2 * c.y + w3 * d.y});
                }
            }
        };

        // value noise in -1..1, smooth in x, the same for the same (seed, x)
        float lattice(int seed, int i) {
            uint32_t h = static_cast<uint32_t>(seed) * 374761393u + static_cast<uint32_t>(i) * 668265263u;
            h = (h ^ (h >> 13)) * 1274126177u;
            return static_cast<float>((h ^ (h >> 16)) & 0xffffu) / 32767.5f - 1.f;
        }
        float noise(int seed, float x) {
            const float f0 = std::floor(x), f = x - f0;
            const float s = f * f * (3.f - 2.f * f);
            const int i = static_cast<int>(f0);
            return lattice(seed, i) * (1.f - s) + lattice(seed, i + 1) * s;
        }

        float widthAt(const Stroke& s, float t) {
            if (s.widths.size() < 2) {
                return s.width;
            }
            const float x = std::clamp(t, 0.f, 1.f) * static_cast<float>(s.widths.size() - 1);
            const size_t i = std::min(static_cast<size_t>(x), s.widths.size() - 2);
            const float f = x - static_cast<float>(i);
            return s.widths[i] * (1.f - f) + s.widths[i + 1] * f;
        }
    } // namespace

    bool flatten(std::string_view d, float scale, Path& out, std::string& error) {
        const std::string data(d);
        Reader in{data.data(), data.data() + data.size()};
        Builder b;
        b.scale = scale;
        Pt cur, startPt, lastCubic, lastQuad;
        char cmd = 0, prev = 0;
        auto fail = [&](const std::string& why) {
            error = why;
            return false;
        };
        while (in.more()) {
            if (std::isalpha(static_cast<unsigned char>(*in.p))) {
                cmd = *in.p++;
            } else if (cmd == 0) {
                return fail("path data must start with a command (M or m)");
            } else if (cmd == 'M') {
                cmd = 'L'; // numbers after a moveto are linetos
            } else if (cmd == 'm') {
                cmd = 'l';
            } else if (cmd == 'Z' || cmd == 'z') {
                return fail("unexpected number after Z");
            }
            const bool rel = std::islower(static_cast<unsigned char>(cmd)) != 0;
            const char op = static_cast<char>(std::toupper(static_cast<unsigned char>(cmd)));
            auto num = [&](float& v) { return in.number(v); };
            auto pt = [&](float x, float y) { return Pt{rel ? cur.x + x : x, rel ? cur.y + y : y}; };
            float v[6];
            auto need = [&](int n) {
                for (int i = 0; i < n; ++i) {
                    if (!num(v[i])) {
                        return false;
                    }
                }
                return true;
            };
            switch (op) {
            case 'M':
                if (!need(2)) return fail("M needs x y");
                cur = pt(v[0], v[1]);
                startPt = cur;
                b.move(cur);
                break;
            case 'L':
                if (!need(2)) return fail("L needs x y");
                cur = pt(v[0], v[1]);
                b.line(cur);
                break;
            case 'H':
                if (!need(1)) return fail("H needs x");
                cur = {rel ? cur.x + v[0] : v[0], cur.y};
                b.line(cur);
                break;
            case 'V':
                if (!need(1)) return fail("V needs y");
                cur = {cur.x, rel ? cur.y + v[0] : v[0]};
                b.line(cur);
                break;
            case 'C': {
                if (!need(6)) return fail("C needs x1 y1 x2 y2 x y");
                const Pt c1 = pt(v[0], v[1]), c2 = pt(v[2], v[3]), e = pt(v[4], v[5]);
                b.cubic(cur, c1, c2, e);
                lastCubic = c2;
                cur = e;
                break;
            }
            case 'S': {
                if (!need(4)) return fail("S needs x2 y2 x y");
                const bool chained = prev == 'C' || prev == 'S';
                const Pt c1 = chained ? Pt{2.f * cur.x - lastCubic.x, 2.f * cur.y - lastCubic.y} : cur;
                const Pt c2 = pt(v[0], v[1]), e = pt(v[2], v[3]);
                b.cubic(cur, c1, c2, e);
                lastCubic = c2;
                cur = e;
                break;
            }
            case 'Q': {
                if (!need(4)) return fail("Q needs x1 y1 x y");
                const Pt q = pt(v[0], v[1]), e = pt(v[2], v[3]);
                b.cubic(cur, {cur.x + 2.f / 3.f * (q.x - cur.x), cur.y + 2.f / 3.f * (q.y - cur.y)}, {e.x + 2.f / 3.f * (q.x - e.x), e.y + 2.f / 3.f * (q.y - e.y)}, e);
                lastQuad = q;
                cur = e;
                break;
            }
            case 'T': {
                if (!need(2)) return fail("T needs x y");
                const bool chained = prev == 'Q' || prev == 'T';
                const Pt q = chained ? Pt{2.f * cur.x - lastQuad.x, 2.f * cur.y - lastQuad.y} : cur;
                const Pt e = pt(v[0], v[1]);
                b.cubic(cur, {cur.x + 2.f / 3.f * (q.x - cur.x), cur.y + 2.f / 3.f * (q.y - cur.y)}, {e.x + 2.f / 3.f * (q.x - e.x), e.y + 2.f / 3.f * (q.y - e.y)}, e);
                lastQuad = q;
                cur = e;
                break;
            }
            case 'Z':
                if (b.sub.empty()) return fail("Z before any M");
                b.line(startPt);
                cur = startPt;
                break;
            case 'A':
                return fail("arcs (A, a) are not supported; convert them to curves");
            default:
                return fail(std::string("unknown path command '") + cmd + "'");
            }
            prev = op;
        }
        if (!b.sub.empty() && b.sub.back().size() < 2) {
            b.sub.pop_back();
        }
        out = Path{};
        float total = 0.f;
        for (auto& pts : b.sub) {
            for (Pt& p : pts) {
                p.x *= scale;
                p.y *= scale;
            }
            std::vector<float> cum(pts.size(), 0.f);
            for (size_t i = 1; i < pts.size(); ++i) {
                cum[i] = cum[i - 1] + dist(pts[i - 1], pts[i]);
            }
            out.start.push_back(total);
            total += cum.back();
            out.cum.push_back(std::move(cum));
            out.sub.push_back(std::move(pts));
        }
        out.length = total;
        return true;
    }

    Sample at(const Path& path, float t) {
        Sample s;
        if (path.sub.empty()) {
            return s;
        }
        const float d = std::clamp(t, 0.f, 1.f) * path.length;
        size_t k = 0;
        while (k + 1 < path.sub.size() && d > path.start[k + 1]) {
            ++k;
        }
        const auto& cum = path.cum[k];
        const float local = std::clamp(d - path.start[k], 0.f, cum.back());
        const size_t hi = std::clamp(static_cast<size_t>(std::lower_bound(cum.begin(), cum.end(), local) - cum.begin()), static_cast<size_t>(1), cum.size() - 1);
        const Pt a = path.sub[k][hi - 1], b = path.sub[k][hi];
        const float seg = cum[hi] - cum[hi - 1], f = seg > 0.f ? (local - cum[hi - 1]) / seg : 0.f;
        s.p = {a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f};
        const float len = dist(a, b);
        s.tangent = len > 0.f ? Pt{(b.x - a.x) / len, (b.y - a.y) / len} : Pt{1.f, 0.f};
        return s;
    }

    std::vector<Run> ribbon(const Path& path, const Stroke& stroke) {
        std::vector<Run> runs;
        if (path.length <= 0.f) {
            return runs;
        }
        const float lo = std::clamp(stroke.t0, 0.f, 1.f) * path.length, hi = std::clamp(stroke.t1, 0.f, 1.f) * path.length;
        if (hi <= lo) {
            return runs;
        }
        const float amount = std::clamp(stroke.jitter, 0.f, 1.f);
        auto emit = [&](Run& run, Pt a, Pt b, float dist0, float f) {
            const float t = std::clamp(dist0 / path.length, 0.f, 1.f);
            float radius = widthAt(stroke, t) * 0.5f;
            Pt p{a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f};
            if (amount > 0.f) {
                const float len = dist(a, b);
                const float nx = len > 0.f ? -(b.y - a.y) / len : 0.f, ny = len > 0.f ? (b.x - a.x) / len : 0.f;
                const float wobble = amount * radius * 0.5f * noise(stroke.seed + 101, t * 6.f);
                p.x += nx * wobble;
                p.y += ny * wobble;
                radius *= 1.f + amount * 0.5f * noise(stroke.seed, t * 9.f);
            }
            run.p.push_back(p);
            run.r.push_back(std::max(radius, 0.f));
        };
        for (size_t k = 0; k < path.sub.size(); ++k) {
            const auto& pts = path.sub[k];
            const auto& cum = path.cum[k];
            Run run;
            for (size_t i = 1; i < pts.size(); ++i) {
                const float a = path.start[k] + cum[i - 1], b = path.start[k] + cum[i];
                if (b <= lo || a >= hi) {
                    continue;
                }
                const float seg = b - a;
                const float f0 = seg > 0.f ? std::max(lo - a, 0.f) / seg : 0.f, f1 = seg > 0.f ? std::min(hi - a, seg) / seg : 1.f;
                if (run.p.empty()) {
                    emit(run, pts[i - 1], pts[i], a + f0 * seg, f0);
                }
                emit(run, pts[i - 1], pts[i], a + f1 * seg, f1);
            }
            if (run.p.size() >= 2) {
                runs.push_back(std::move(run));
            }
        }
        return runs;
    }
} // namespace imshell::video::svg
