#include "imshell/video_js.hpp"

#include "imshell/embedded.hpp"
#include "imshell/image.hpp"
#include "imshell/video_cli.hpp"
#include "imshell/video_effects.hpp"
#include "imshell/video_footage.hpp"
#include "imshell/video_scenes.hpp"

#include "svg_path.hpp"

#include "imgui.h"
#include "quickjs.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

// the script's one JS context and the little state its calls share. a frame is a pure function of its number, so
// nothing here survives a draw: the layer is reset, Math.random is reseeded from the frame, Date.now is 0
namespace imshell::video {
    namespace {
        struct State {
            JSContext* ctx = nullptr;
            JSValue config = JS_UNDEFINED;
            std::string script;
            bool back = false;
            uint64_t rng = 1;
            ImFont* font = nullptr;
            std::map<std::string, ImFont*> fonts; // the named fonts of `fonts: { name: 'file.ttf' }`
            int fps = 30;
            std::map<std::string, std::unique_ptr<Footage>> footage;
            std::map<std::string, svg::Path> paths; // flattened once per (data, scale): a function of those only, so frames stay pure
        };
        State g;

        [[noreturn]] void fail(JSContext* c) {
            JSValue exc = JS_GetException(c);
            const char* message = JS_ToCString(c, exc);
            JSValue stack = JS_GetPropertyStr(c, exc, "stack");
            const char* where = JS_IsUndefined(stack) ? nullptr : JS_ToCString(c, stack);
            std::fprintf(stderr, "error: %s\n%s", message ? message : "(no message)", where ? where : "");
            std::fflush(stderr);
            std::exit(1);
        }

        double num(JSContext* c, int argc, JSValueConst* argv, int i, double fallback = 0.0) {
            double d = fallback;
            if (i < argc && !JS_IsUndefined(argv[i]) && !JS_IsNull(argv[i])) {
                JS_ToFloat64(c, &d, argv[i]);
            }
            return d;
        }

        std::string str(JSContext* c, JSValueConst v) {
            const char* s = JS_ToCString(c, v);
            std::string out = s ? s : "";
            JS_FreeCString(c, s);
            return out;
        }

        std::string text(JSContext* c, int argc, JSValueConst* argv, int i, const char* fallback = "") {
            return i < argc && !JS_IsUndefined(argv[i]) ? str(c, argv[i]) : fallback;
        }

        // "#rgb", "#rgba", "#rrggbb", "#rrggbbaa", "rgb(r, g, b)" and "rgba(r, g, b, a)" (a 0..1); false for anything else
        bool parseColour(std::string s, uint32_t& out) {
            if (!s.empty() && s[0] == '#') {
                s.erase(0, 1);
                if (s.size() == 3 || s.size() == 4) { // each digit doubled
                    std::string wide;
                    for (char ch : s) {
                        wide += ch;
                        wide += ch;
                    }
                    s = wide;
                }
                if ((s.size() != 6 && s.size() != 8) || s.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) {
                    return false;
                }
                const uint32_t v = static_cast<uint32_t>(std::strtoul(s.c_str(), nullptr, 16));
                out = s.size() == 8 ? IM_COL32((v >> 24) & 255, (v >> 16) & 255, (v >> 8) & 255, v & 255) : IM_COL32((v >> 16) & 255, (v >> 8) & 255, v & 255, 255);
                return true;
            }
            if (s.rfind("rgb", 0) == 0) {
                const size_t open = s.find('('), close = s.find(')');
                if (open == std::string::npos || close == std::string::npos || close < open) {
                    return false;
                }
                std::stringstream parts(s.substr(open + 1, close - open - 1));
                double v[4] = {0, 0, 0, 1};
                int n = 0;
                std::string piece;
                while (n < 4 && std::getline(parts, piece, ',')) {
                    char* end = nullptr;
                    v[n++] = std::strtod(piece.c_str(), &end);
                    if (end == piece.c_str()) {
                        return false;
                    }
                }
                if (n < 3) {
                    return false;
                }
                out = IM_COL32(static_cast<int>(std::clamp(v[0], 0.0, 255.0)), static_cast<int>(std::clamp(v[1], 0.0, 255.0)), static_cast<int>(std::clamp(v[2], 0.0, 255.0)),
                               static_cast<int>(std::clamp(v[3], 0.0, 1.0) * 255.0 + 0.5));
                return true;
            }
            return false;
        }

        // a colour is rgba(...)'s number or a string above; the current ImGui alpha scales it, so a scene's dissolve fades it
        ImU32 colour(JSContext* c, int argc, JSValueConst* argv, int i) {
            uint32_t value = 0xffffffffu;
            if (i < argc && JS_IsString(argv[i])) {
                const std::string s = str(c, argv[i]);
                if (!parseColour(s, value)) {
                    JS_ThrowTypeError(c, "not a colour: '%s' (use '#rrggbb', '#rrggbbaa', 'rgb(r, g, b)', 'rgba(r, g, b, a)' or rgba(r, g, b, a))", s.c_str());
                    fail(c);
                }
            } else if (i < argc) {
                value = static_cast<uint32_t>(num(c, argc, argv, i));
            }
            const float alpha = ImGui::GetStyle().Alpha * static_cast<float>(value >> IM_COL32_A_SHIFT) / 255.f;
            return (value & ~IM_COL32_A_MASK) | (static_cast<uint32_t>(std::clamp(alpha, 0.f, 1.f) * 255.f + 0.5f) << IM_COL32_A_SHIFT);
        }

        ImDrawList* list() { return g.back ? ImGui::GetBackgroundDrawList() : ImGui::GetForegroundDrawList(); }

        Ease easeNamed(const std::string& name) {
            if (name == "in") return Ease::InCubic;
            if (name == "out") return Ease::OutCubic;
            if (name == "inOut") return Ease::InOutCubic;
            if (name == "back") return Ease::OutBack;
            return Ease::Linear;
        }

        Fit fitNamed(const std::string& name) {
            if (name == "contain") return Fit::Contain;
            if (name == "stretch") return Fit::Stretch;
            return Fit::Cover;
        }

        // an array [a, b] argument
        Range range(JSContext* c, JSValueConst v) {
            Range r;
            JSValue a = JS_GetPropertyUint32(c, v, 0), b = JS_GetPropertyUint32(c, v, 1);
            double x = 0, y = 1;
            JS_ToFloat64(c, &x, a);
            JS_ToFloat64(c, &y, b);
            JS_FreeValue(c, a);
            JS_FreeValue(c, b);
            r.from = static_cast<float>(x);
            r.to = static_cast<float>(y);
            return r;
        }

#define FN(name) JSValue name(JSContext* c, JSValueConst, int argc, JSValueConst* argv)

        FN(jsRgba) {
            const float a = static_cast<float>(num(c, argc, argv, 3, 1.0));
            return JS_NewFloat64(c, static_cast<double>(IM_COL32(static_cast<int>(num(c, argc, argv, 0)), static_cast<int>(num(c, argc, argv, 1)), static_cast<int>(num(c, argc, argv, 2)),
                                                                 static_cast<int>(std::clamp(a, 0.f, 1.f) * 255.f + 0.5f))));
        }

        FN(jsLayer) {
            g.back = text(c, argc, argv, 0) == "back";
            return JS_UNDEFINED;
        }

        FN(jsRect) {
            list()->AddRectFilled(ImVec2(static_cast<float>(num(c, argc, argv, 0)), static_cast<float>(num(c, argc, argv, 1))),
                                  ImVec2(static_cast<float>(num(c, argc, argv, 0) + num(c, argc, argv, 2)), static_cast<float>(num(c, argc, argv, 1) + num(c, argc, argv, 3))), colour(c, argc, argv, 4),
                                  static_cast<float>(num(c, argc, argv, 5)));
            return JS_UNDEFINED;
        }

        FN(jsStrokeRect) {
            list()->AddRect(ImVec2(static_cast<float>(num(c, argc, argv, 0)), static_cast<float>(num(c, argc, argv, 1))),
                            ImVec2(static_cast<float>(num(c, argc, argv, 0) + num(c, argc, argv, 2)), static_cast<float>(num(c, argc, argv, 1) + num(c, argc, argv, 3))), colour(c, argc, argv, 4),
                            static_cast<float>(num(c, argc, argv, 6)), 0, static_cast<float>(num(c, argc, argv, 5, 1.0)));
            return JS_UNDEFINED;
        }

        FN(jsCircle) {
            list()->AddCircleFilled(ImVec2(static_cast<float>(num(c, argc, argv, 0)), static_cast<float>(num(c, argc, argv, 1))), static_cast<float>(num(c, argc, argv, 2)), colour(c, argc, argv, 3), 64);
            return JS_UNDEFINED;
        }

        FN(jsRing) {
            list()->AddCircle(ImVec2(static_cast<float>(num(c, argc, argv, 0)), static_cast<float>(num(c, argc, argv, 1))), static_cast<float>(num(c, argc, argv, 2)), colour(c, argc, argv, 3), 64,
                              static_cast<float>(num(c, argc, argv, 4, 1.0)));
            return JS_UNDEFINED;
        }

        FN(jsLine) {
            list()->AddLine(ImVec2(static_cast<float>(num(c, argc, argv, 0)), static_cast<float>(num(c, argc, argv, 1))), ImVec2(static_cast<float>(num(c, argc, argv, 2)), static_cast<float>(num(c, argc, argv, 3))),
                            colour(c, argc, argv, 4), static_cast<float>(num(c, argc, argv, 5, 1.0)));
            return JS_UNDEFINED;
        }

        // a property of an options object (argv[i]); the fallback when it is missing
        double optNum(JSContext* c, JSValueConst opts, const char* key, double fallback) {
            if (!JS_IsObject(opts)) {
                return fallback;
            }
            JSValue v = JS_GetPropertyStr(c, opts, key);
            double d = fallback;
            if (!JS_IsUndefined(v) && !JS_IsNull(v)) {
                JS_ToFloat64(c, &d, v);
            }
            JS_FreeValue(c, v);
            return d;
        }

        std::string optStr(JSContext* c, JSValueConst opts, const char* key, const char* fallback = "") {
            if (!JS_IsObject(opts)) {
                return fallback;
            }
            JSValue v = JS_GetPropertyStr(c, opts, key);
            std::string out = JS_IsUndefined(v) || JS_IsNull(v) ? fallback : str(c, v);
            JS_FreeValue(c, v);
            return out;
        }

        // the font an options object names ({ font: 'bold' }), the video's default when it names none; false after throwing for an unknown name
        bool pickFont(JSContext* c, JSValueConst opts, const char* key, ImFont*& out) {
            const std::string name = optStr(c, opts, key);
            out = g.font;
            if (name.empty() || name == "default") {
                return true;
            }
            const auto it = g.fonts.find(name);
            if (it == g.fonts.end()) {
                JS_ThrowReferenceError(c, "no font named '%s' (the video's fonts: { ... } names them)", name.c_str());
                return false;
            }
            out = it->second;
            return true;
        }

        // text(s, x, y, size, color, { font: 'name' })
        FN(jsText) {
            const std::string s = text(c, argc, argv, 0);
            ImFont* font = nullptr;
            if (!pickFont(c, argc > 5 ? argv[5] : JS_UNDEFINED, "font", font)) {
                return JS_EXCEPTION;
            }
            list()->AddText(font, static_cast<float>(num(c, argc, argv, 3, 32.0)), ImVec2(static_cast<float>(num(c, argc, argv, 1)), static_cast<float>(num(c, argc, argv, 2))), colour(c, argc, argv, 4), s.c_str());
            return JS_UNDEFINED;
        }

        // ruby(base, ruby, x, y, size, color, { rubySize, gap, font, rubyFont }): furigana centred over the base text, whichever is wider;
        // y is the top of the base line, the ruby sits above it. returns [width, height] of the base line
        FN(jsRuby) {
            const std::string base = text(c, argc, argv, 0), ruby = text(c, argc, argv, 1);
            const JSValueConst opts = argc > 6 ? argv[6] : JS_UNDEFINED;
            ImFont *baseFont = nullptr, *rubyFont = nullptr;
            if (!pickFont(c, opts, "font", baseFont) || !pickFont(c, opts, "rubyFont", rubyFont)) {
                return JS_EXCEPTION;
            }
            if (!JS_IsObject(opts) || optStr(c, opts, "rubyFont").empty()) {
                rubyFont = baseFont;
            }
            const float x = static_cast<float>(num(c, argc, argv, 2)), y = static_cast<float>(num(c, argc, argv, 3)), size = static_cast<float>(num(c, argc, argv, 4, 32.0));
            const float rubySize = static_cast<float>(optNum(c, opts, "rubySize", size * 0.45)), gap = static_cast<float>(optNum(c, opts, "gap", size * 0.05));
            const ImVec2 b = baseFont->CalcTextSizeA(size, 1e9f, 0.f, base.c_str()), r = rubyFont->CalcTextSizeA(rubySize, 1e9f, 0.f, ruby.c_str());
            const float width = std::max(b.x, r.x);
            const ImU32 col = colour(c, argc, argv, 5);
            list()->AddText(baseFont, size, ImVec2(x + (width - b.x) * 0.5f, y), col, base.c_str());
            list()->AddText(rubyFont, rubySize, ImVec2(x + (width - r.x) * 0.5f, y - r.y - gap), col, ruby.c_str());
            JSValue out = JS_NewArray(c);
            JS_SetPropertyUint32(c, out, 0, JS_NewFloat64(c, width));
            JS_SetPropertyUint32(c, out, 1, JS_NewFloat64(c, b.y));
            return out;
        }

        // [width, height] of text(s, ..., size), in { font: 'name' } when given
        FN(jsMeasure) {
            const std::string s = text(c, argc, argv, 0);
            ImFont* font = nullptr;
            if (!pickFont(c, argc > 2 ? argv[2] : JS_UNDEFINED, "font", font)) {
                return JS_EXCEPTION;
            }
            const ImVec2 box = font->CalcTextSizeA(static_cast<float>(num(c, argc, argv, 1, 32.0)), 1e9f, 0.f, s.c_str());
            JSValue out = JS_NewArray(c);
            JS_SetPropertyUint32(c, out, 0, JS_NewFloat64(c, box.x));
            JS_SetPropertyUint32(c, out, 1, JS_NewFloat64(c, box.y));
            return out;
        }

        // image(path, x, y, w, h, rounding, "cover" | "contain" | "stretch"): a png or jpeg, or a frame of a video (at `time` seconds)
        FN(jsImage) {
            const std::string path = text(c, argc, argv, 0);
            std::unique_ptr<Footage>& clip = g.footage[path];
            if (!clip) {
                clip = std::make_unique<Footage>(path, g.fps);
            }
            if (!clip->ok()) {
                return JS_ThrowReferenceError(c, "cannot read image %s", path.c_str());
            }
            clip->Draw(list(), num(c, argc, argv, 7), ImVec2(static_cast<float>(num(c, argc, argv, 1)), static_cast<float>(num(c, argc, argv, 2))),
                       ImVec2(static_cast<float>(num(c, argc, argv, 3)), static_cast<float>(num(c, argc, argv, 4))), fitNamed(text(c, argc, argv, 6, "cover")),
                       IM_COL32(255, 255, 255, static_cast<int>(ImGui::GetStyle().Alpha * static_cast<float>(std::clamp(num(c, argc, argv, 8, 1.0), 0.0, 1.0)) * 255.f + 0.5f)), static_cast<float>(num(c, argc, argv, 5)),
                       ImVec4(static_cast<float>(num(c, argc, argv, 9, 0.0)), static_cast<float>(num(c, argc, argv, 10, 0.0)), static_cast<float>(num(c, argc, argv, 11, 1.0)), static_cast<float>(num(c, argc, argv, 12, 1.0))));
            return JS_UNDEFINED;
        }

        // interpolate(position, [inFrom, inTo], [outFrom, outTo], "linear" | "in" | "out" | "inOut" | "back")
        FN(jsInterpolate) {
            if (argc < 3) {
                return JS_ThrowTypeError(c, "interpolate(position, [from, to], [from, to], ease)");
            }
            return JS_NewFloat64(c, Interpolate(num(c, argc, argv, 0), range(c, argv[1]), range(c, argv[2]), easeNamed(text(c, argc, argv, 3))));
        }

        // spring(position, fps, from, to, start): a damped spring released at `start`
        FN(jsSpring) {
            return JS_NewFloat64(c, Spring(num(c, argc, argv, 0), static_cast<int>(num(c, argc, argv, 1, g.fps)), static_cast<float>(num(c, argc, argv, 2)), static_cast<float>(num(c, argc, argv, 3, 1.0)),
                                           static_cast<int>(num(c, argc, argv, 4))));
        }

        // springIn(position, fps, from, to, start, frames): the spring, eased so it is at `to` after `frames`
        FN(jsSpringIn) {
            return JS_NewFloat64(c, SpringIn(num(c, argc, argv, 0), static_cast<int>(num(c, argc, argv, 1, g.fps)), static_cast<float>(num(c, argc, argv, 2)), static_cast<float>(num(c, argc, argv, 3, 1.0)),
                                             static_cast<int>(num(c, argc, argv, 4)), static_cast<int>(num(c, argc, argv, 5, 30.0))));
        }

        // gradientRect(x, y, w, h, from, to, "v" | "h"): top to bottom (default) or left to right; square corners
        FN(jsGradientRect) {
            const ImVec2 a(static_cast<float>(num(c, argc, argv, 0)), static_cast<float>(num(c, argc, argv, 1)));
            const ImVec2 b(static_cast<float>(num(c, argc, argv, 0) + num(c, argc, argv, 2)), static_cast<float>(num(c, argc, argv, 1) + num(c, argc, argv, 3)));
            const ImU32 from = colour(c, argc, argv, 4), to = colour(c, argc, argv, 5);
            if (text(c, argc, argv, 6, "v") == "h") {
                list()->AddRectFilledMultiColor(a, b, from, to, to, from);
            } else {
                list()->AddRectFilledMultiColor(a, b, from, from, to, to);
            }
            return JS_UNDEFINED;
        }

        // meshRect(x, y, w, h, topLeft, topRight, bottomRight, bottomLeft): a rect with a colour in each corner (an aurora background)
        FN(jsMeshRect) {
            const ImVec2 a(static_cast<float>(num(c, argc, argv, 0)), static_cast<float>(num(c, argc, argv, 1)));
            const ImVec2 b(static_cast<float>(num(c, argc, argv, 0) + num(c, argc, argv, 2)), static_cast<float>(num(c, argc, argv, 1) + num(c, argc, argv, 3)));
            list()->AddRectFilledMultiColor(a, b, colour(c, argc, argv, 4), colour(c, argc, argv, 5), colour(c, argc, argv, 6), colour(c, argc, argv, 7));
            return JS_UNDEFINED;
        }

        // glow(x, y, r, color): a soft round light, the colour at the centre fading to nothing at r (three rings, so the falloff is not a cone)
        FN(jsGlow) {
            const ImVec2 mid(static_cast<float>(num(c, argc, argv, 0)), static_cast<float>(num(c, argc, argv, 1)));
            const float r = static_cast<float>(num(c, argc, argv, 2));
            const ImU32 col = colour(c, argc, argv, 3);
            const uint32_t rgb = col & ~IM_COL32_A_MASK, alpha = col >> IM_COL32_A_SHIFT;
            constexpr int seg = 48, rings = 3;
            const float radius[rings] = {r * 0.35f, r * 0.7f, r}, level[rings] = {0.55f, 0.18f, 0.f};
            ImDrawList* dl = list();
            dl->PrimReserve(seg * 3 + seg * 6 * (rings - 1), 1 + seg * rings);
            const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
            dl->PrimWriteVtx(mid, uv, col);
            for (int k = 0; k < rings; ++k) {
                const ImU32 ring = rgb | (static_cast<uint32_t>(static_cast<float>(alpha) * level[k] + 0.5f) << IM_COL32_A_SHIFT);
                for (int i = 0; i < seg; ++i) {
                    const float t = 6.2831853f * static_cast<float>(i) / static_cast<float>(seg);
                    dl->PrimWriteVtx(ImVec2(mid.x + std::cos(t) * radius[k], mid.y + std::sin(t) * radius[k]), uv, ring);
                }
            }
            const ImDrawIdx base = static_cast<ImDrawIdx>(dl->_VtxCurrentIdx - (1 + seg * rings));
            auto at = [&](int k, int i) { return static_cast<ImDrawIdx>(base + 1 + k * seg + (i % seg)); };
            for (int i = 0; i < seg; ++i) {
                dl->PrimWriteIdx(base);
                dl->PrimWriteIdx(at(0, i));
                dl->PrimWriteIdx(at(0, i + 1));
            }
            for (int k = 0; k + 1 < rings; ++k) {
                for (int i = 0; i < seg; ++i) {
                    dl->PrimWriteIdx(at(k, i));
                    dl->PrimWriteIdx(at(k + 1, i));
                    dl->PrimWriteIdx(at(k + 1, i + 1));
                    dl->PrimWriteIdx(at(k, i));
                    dl->PrimWriteIdx(at(k + 1, i + 1));
                    dl->PrimWriteIdx(at(k, i + 1));
                }
            }
            return JS_UNDEFINED;
        }

        // triangle(x1, y1, x2, y2, x3, y3, color): filled, either winding (a pointer, an arrowhead)
        FN(jsTriangle) {
            ImVec2 p[3];
            for (int i = 0; i < 3; ++i) {
                p[i] = ImVec2(static_cast<float>(num(c, argc, argv, i * 2)), static_cast<float>(num(c, argc, argv, i * 2 + 1)));
            }
            if ((p[1].x - p[0].x) * (p[2].y - p[0].y) - (p[1].y - p[0].y) * (p[2].x - p[0].x) < 0.f) {
                std::swap(p[1], p[2]); // anti-aliased fills want clockwise
            }
            list()->AddTriangleFilled(p[0], p[1], p[2], colour(c, argc, argv, 6));
            return JS_UNDEFINED;
        }

        // shadow(x, y, w, h, rounding, blur, color): a soft shadow under a rounded rect, drawn as stacked rounded rects that fade outwards
        FN(jsShadow) {
            constexpr int steps = 14;
            const float x = static_cast<float>(num(c, argc, argv, 0)), y = static_cast<float>(num(c, argc, argv, 1)), w = static_cast<float>(num(c, argc, argv, 2)), h = static_cast<float>(num(c, argc, argv, 3));
            const float rounding = static_cast<float>(num(c, argc, argv, 4)), blur = static_cast<float>(num(c, argc, argv, 5, 20.0));
            const ImU32 base = colour(c, argc, argv, 6);
            const float peak = static_cast<float>(base >> IM_COL32_A_SHIFT) / 255.f;
            for (int i = steps - 1; i >= 0; --i) {
                const float t = static_cast<float>(i) / static_cast<float>(steps - 1); // 0 = the rect, 1 = the far edge of the blur
                const float grow = blur * t;
                const float a = peak * (1.f - t) * (1.f - t) * 0.45f;
                list()->AddRectFilled(ImVec2(x - grow, y - grow), ImVec2(x + w + grow, y + h + grow), (base & ~IM_COL32_A_MASK) | (static_cast<uint32_t>(std::clamp(a, 0.f, 1.f) * 255.f + 0.5f) << IM_COL32_A_SHIFT),
                                      rounding + grow);
            }
            return JS_UNDEFINED;
        }

        // clip(x, y, w, h, () => { ... }): what the callback draws is cut to the rectangle (an image panning inside a frame)
        FN(jsClip) {
            if (argc < 5 || !JS_IsFunction(c, argv[4])) {
                return JS_ThrowTypeError(c, "clip(x, y, w, h, () => { ... })");
            }
            ImDrawList* dl = list();
            dl->PushClipRect(ImVec2(static_cast<float>(num(c, argc, argv, 0)), static_cast<float>(num(c, argc, argv, 1))),
                             ImVec2(static_cast<float>(num(c, argc, argv, 0) + num(c, argc, argv, 2)), static_cast<float>(num(c, argc, argv, 1) + num(c, argc, argv, 3))), true);
            JSValue result = JS_Call(c, argv[4], JS_UNDEFINED, 0, nullptr);
            dl->PopClipRect();
            if (JS_IsException(result)) {
                fail(c);
            }
            JS_FreeValue(c, result);
            return JS_UNDEFINED;
        }

        // the flattened path for (d, scale), cached: the same inputs give the same points on every frame, played or sought
        const svg::Path* flattened(JSContext* c, const std::string& d, float scale) {
            const std::string key = d + '|' + std::to_string(scale);
            auto it = g.paths.find(key);
            if (it == g.paths.end()) {
                svg::Path p;
                std::string error;
                if (!svg::flatten(d, scale, p, error)) {
                    JS_ThrowTypeError(c, "bad path data: %s", error.c_str());
                    return nullptr;
                }
                it = g.paths.emplace(key, std::move(p)).first;
            }
            return &it->second;
        }

        // path(d, { x, y, scale, color, width, widths, trim: [from, to], jitter, seed }): an svg path's stroke with round caps and joins.
        // x, y and scale place the path's own units (a 109 unit viewBox at scale 6 is 654 px); width and widths are in output pixels;
        // trim draws that part of the arc length (0..1), so a stroke can be revealed; widths [a, b, c] taper along the whole path;
        // jitter 0..1 wobbles width and line smoothly, from `seed`. Opaque colours: the stroke is made of overlapping pieces
        FN(jsPath) {
            const JSValueConst opts = argc > 1 ? argv[1] : JS_UNDEFINED;
            const std::string d = text(c, argc, argv, 0);
            const float scale = static_cast<float>(optNum(c, opts, "scale", 1.0));
            const svg::Path* path = flattened(c, d, scale);
            if (!path) {
                return JS_EXCEPTION;
            }
            svg::Stroke stroke;
            stroke.width = static_cast<float>(optNum(c, opts, "width", 4.0));
            stroke.jitter = static_cast<float>(optNum(c, opts, "jitter", 0.0));
            stroke.seed = static_cast<int>(optNum(c, opts, "seed", 0.0));
            if (JS_IsObject(opts)) {
                JSValue trim = JS_GetPropertyStr(c, opts, "trim");
                if (JS_IsArray(trim)) {
                    const Range r = range(c, trim);
                    stroke.t0 = r.from;
                    stroke.t1 = r.to;
                }
                JS_FreeValue(c, trim);
                JSValue widths = JS_GetPropertyStr(c, opts, "widths");
                for (uint32_t i = 0; JS_IsArray(widths); ++i) {
                    JSValue w = JS_GetPropertyUint32(c, widths, i);
                    if (JS_IsUndefined(w)) {
                        break;
                    }
                    double v = 0;
                    JS_ToFloat64(c, &v, w);
                    stroke.widths.push_back(static_cast<float>(v));
                    JS_FreeValue(c, w);
                }
                JS_FreeValue(c, widths);
            }
            JSValue color = JS_IsObject(opts) ? JS_GetPropertyStr(c, opts, "color") : JS_UNDEFINED;
            const ImU32 col = JS_IsUndefined(color) ? colour(c, 0, nullptr, 0) : colour(c, 1, &color, 0);
            JS_FreeValue(c, color);
            const float ox = static_cast<float>(optNum(c, opts, "x", 0.0)), oy = static_cast<float>(optNum(c, opts, "y", 0.0));
            ImDrawList* dl = list();
            for (const svg::Run& run : svg::ribbon(*path, stroke)) {
                for (size_t i = 0; i < run.p.size(); ++i) {
                    const ImVec2 a(ox + run.p[i].x, oy + run.p[i].y);
                    dl->AddCircleFilled(a, run.r[i], col);
                    if (i == 0) {
                        continue;
                    }
                    const ImVec2 b(ox + run.p[i - 1].x, oy + run.p[i - 1].y);
                    const float dx = a.x - b.x, dy = a.y - b.y, len = std::sqrt(dx * dx + dy * dy);
                    if (len < 1e-4f) {
                        continue;
                    }
                    const float nx = -dy / len, ny = dx / len; // the quad between two circles
                    ImVec2 quad[4] = {ImVec2(b.x + nx * run.r[i - 1], b.y + ny * run.r[i - 1]), ImVec2(a.x + nx * run.r[i], a.y + ny * run.r[i]),
                                      ImVec2(a.x - nx * run.r[i], a.y - ny * run.r[i]), ImVec2(b.x - nx * run.r[i - 1], b.y - ny * run.r[i - 1])};
                    // ImGui's anti-aliased fill wants clockwise on screen
                    if ((quad[2].x - quad[1].x) * (quad[1].y - quad[0].y) - (quad[1].x - quad[0].x) * (quad[2].y - quad[1].y) <= 0.f) {
                        std::swap(quad[0], quad[3]);
                        std::swap(quad[1], quad[2]);
                    }
                    dl->AddConvexPolyFilled(quad, 4, col);
                }
            }
            return JS_UNDEFINED;
        }

        // pathLength(d, { scale }): the arc length in output pixels
        FN(jsPathLength) {
            const svg::Path* path = flattened(c, text(c, argc, argv, 0), static_cast<float>(optNum(c, argc > 1 ? argv[1] : JS_UNDEFINED, "scale", 1.0)));
            return path ? JS_NewFloat64(c, path->length) : JS_EXCEPTION;
        }

        // pathAt(d, t, { x, y, scale }): { x, y, tx, ty, angle } at fraction t of the arc length: a brush tip that follows a reveal
        FN(jsPathAt) {
            const JSValueConst opts = argc > 2 ? argv[2] : JS_UNDEFINED;
            const svg::Path* path = flattened(c, text(c, argc, argv, 0), static_cast<float>(optNum(c, opts, "scale", 1.0)));
            if (!path) {
                return JS_EXCEPTION;
            }
            const svg::Sample s = svg::at(*path, static_cast<float>(num(c, argc, argv, 1)));
            JSValue o = JS_NewObject(c);
            JS_SetPropertyStr(c, o, "x", JS_NewFloat64(c, optNum(c, opts, "x", 0.0) + s.p.x));
            JS_SetPropertyStr(c, o, "y", JS_NewFloat64(c, optNum(c, opts, "y", 0.0) + s.p.y));
            JS_SetPropertyStr(c, o, "tx", JS_NewFloat64(c, s.tangent.x));
            JS_SetPropertyStr(c, o, "ty", JS_NewFloat64(c, s.tangent.y));
            JS_SetPropertyStr(c, o, "angle", JS_NewFloat64(c, std::atan2(s.tangent.y, s.tangent.x)));
            return o;
        }

        // window(name, x, y, w, h, () => { label(...); button(...); progress(...) }): a real ImGui window, drawn in the theme
        FN(jsWindow) {
            if (argc < 6 || !JS_IsFunction(c, argv[5])) {
                return JS_ThrowTypeError(c, "window(name, x, y, w, h, () => { ... })");
            }
            ImGui::SetNextWindowPos(ImVec2(static_cast<float>(num(c, argc, argv, 1)), static_cast<float>(num(c, argc, argv, 2))));
            ImGui::SetNextWindowSize(ImVec2(static_cast<float>(num(c, argc, argv, 3)), static_cast<float>(num(c, argc, argv, 4))));
            const std::string name = text(c, argc, argv, 0);
            ImGui::Begin(name.c_str(), nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse);
            JSValue result = JS_Call(c, argv[5], JS_UNDEFINED, 0, nullptr);
            ImGui::End();
            if (JS_IsException(result)) {
                fail(c);
            }
            JS_FreeValue(c, result);
            return JS_UNDEFINED;
        }

        FN(jsLabel) {
            ImGui::TextUnformatted(text(c, argc, argv, 0).c_str());
            return JS_UNDEFINED;
        }

        FN(jsButton) {
            ImGui::Button(text(c, argc, argv, 0).c_str());
            return JS_UNDEFINED;
        }

        FN(jsCheckbox) {
            bool value = argc > 1 && JS_ToBool(c, argv[1]) > 0;
            ImGui::Checkbox(text(c, argc, argv, 0).c_str(), &value);
            return JS_UNDEFINED;
        }

        FN(jsProgress) {
            ImGui::ProgressBar(static_cast<float>(num(c, argc, argv, 0)), ImVec2(-1.f, 0.f));
            return JS_UNDEFINED;
        }

        FN(jsSeparator) {
            ImGui::Separator();
            return JS_UNDEFINED;
        }

        FN(jsSameLine) {
            ImGui::SameLine();
            return JS_UNDEFINED;
        }

        // Math.random: the same numbers for the same frame, whichever way it is reached
        FN(jsRandom) {
            g.rng ^= g.rng << 13;
            g.rng ^= g.rng >> 7;
            g.rng ^= g.rng << 17;
            return JS_NewFloat64(c, static_cast<double>(g.rng >> 11) / 9007199254740992.0);
        }

        FN(jsNow) { return JS_NewFloat64(c, 0.0); }

#undef FN

        void define(const char* name, JSCFunction* fn, int length) {
            JSValue global = JS_GetGlobalObject(g.ctx);
            JS_SetPropertyStr(g.ctx, global, name, JS_NewCFunction(g.ctx, fn, name, length));
            JS_FreeValue(g.ctx, global);
        }

        double number(JSValueConst obj, const char* key, double fallback) {
            JSValue v = JS_GetPropertyStr(g.ctx, obj, key);
            double d = fallback;
            if (!JS_IsUndefined(v) && !JS_IsNull(v)) {
                JS_ToFloat64(g.ctx, &d, v);
            }
            JS_FreeValue(g.ctx, v);
            return d;
        }

        std::string string(JSValueConst obj, const char* key, const char* fallback = "") {
            JSValue v = JS_GetPropertyStr(g.ctx, obj, key);
            std::string out = JS_IsUndefined(v) ? fallback : str(g.ctx, v);
            JS_FreeValue(g.ctx, v);
            return out;
        }

        JSValue frameObject(const Frame& f) {
            JSValue o = JS_NewObject(g.ctx);
            JS_SetPropertyStr(g.ctx, o, "index", JS_NewInt32(g.ctx, f.index));
            JS_SetPropertyStr(g.ctx, o, "frames", JS_NewInt32(g.ctx, f.frames));
            JS_SetPropertyStr(g.ctx, o, "fps", JS_NewInt32(g.ctx, f.fps));
            JS_SetPropertyStr(g.ctx, o, "width", JS_NewInt32(g.ctx, f.width));
            JS_SetPropertyStr(g.ctx, o, "height", JS_NewInt32(g.ctx, f.height));
            JS_SetPropertyStr(g.ctx, o, "scene", JS_NewInt32(g.ctx, f.scene));
            JS_SetPropertyStr(g.ctx, o, "time", JS_NewFloat64(g.ctx, f.time()));
            JS_SetPropertyStr(g.ctx, o, "position", JS_NewFloat64(g.ctx, f.position()));
            JS_SetPropertyStr(g.ctx, o, "progress", JS_NewFloat64(g.ctx, f.progress()));
            return o;
        }

        void callDraw(JSValueConst fn, const Frame& f) {
            g.back = false;
            g.rng = static_cast<uint64_t>(f.index) * 2654435761ull + static_cast<uint64_t>(f.scene) * 40503ull + 88172645463325252ull;
            JSValue frame = frameObject(f);
            JSValue result = JS_Call(g.ctx, fn, JS_UNDEFINED, 1, &frame);
            JS_FreeValue(g.ctx, frame);
            if (JS_IsException(result)) {
                fail(g.ctx);
            }
            JS_FreeValue(g.ctx, result);
        }

        struct Post {
            std::string effect;
            std::map<std::string, double> p;
            std::map<std::string, std::string> s; // string parameters: image, fit
            double get(const char* k, double fallback) const {
                auto it = p.find(k);
                return it == p.end() ? fallback : it->second;
            }
        };

        // a picture decoded once to rgba for the multiply effect (imshell::LoadTexture hands the pixels to the callback)
        const Image* texture(const std::string& path) {
            static std::map<std::string, Image> cache;
            auto it = cache.find(path);
            if (it == cache.end()) {
                Image img;
                std::ifstream in(path, std::ios::binary);
                const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                imshell::LoadTexture(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size(), [&img](const uint8_t* rgba, int w, int h) {
                    img.width = w;
                    img.height = h;
                    img.rgba.assign(rgba, rgba + static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
                    return ImTextureID{1}; // not a texture: only the pixels are wanted
                });
                if (img.width == 0) {
                    std::fprintf(stderr, "error: multiply: cannot read image %s\n", path.c_str());
                    std::exit(1);
                }
                it = cache.emplace(path, std::move(img)).first;
            }
            return &it->second;
        }

        void applyPost(const std::vector<Post>& posts, const Frame& f, Image& image) {
            for (const Post& e : posts) {
                if (e.effect == "glow") Glow(image, static_cast<float>(e.get("threshold", 0.7)), static_cast<float>(e.get("radius", 0.02)), static_cast<float>(e.get("intensity", 0.6)));
                else if (e.effect == "grade") Grade(image, static_cast<float>(e.get("brightness", 0)), static_cast<float>(e.get("contrast", 1)), static_cast<float>(e.get("saturation", 1)), static_cast<float>(e.get("gamma", 1)));
                else if (e.effect == "vignette") Vignette(image, static_cast<float>(e.get("strength", 0.5)), static_cast<float>(e.get("radius", 0.6)));
                else if (e.effect == "grain") Grain(image, static_cast<float>(e.get("amount", 0.05)), static_cast<uint32_t>(f.index)); // moves with the frame
                else if (e.effect == "blur") Blur(image, static_cast<float>(e.get("radius", 0.01)));
                else if (e.effect == "chromatic") Chromatic(image, static_cast<float>(e.get("shift", 0.004)));
                else if (e.effect == "pixelate") Pixelate(image, static_cast<float>(e.get("cell", 0.01)));
                else if (e.effect == "multiply") Multiply(image, *texture(e.s.at("image")), static_cast<float>(e.get("opacity", 1)), e.s.count("fit") && e.s.at("fit") == "stretch" ? 1 : e.s.count("fit") && e.s.at("fit") == "tile" ? 2 : 0);
            }
        }

        const char* kApi =
            "imshell-video scene.js <command>   commands: timeline, frame T, strip RANGE, inspect, verify, render -o out.mp4, preview, bench (imshell-video scene.js help)\n"
            "\n"
            "a scene calls video({...}) once:\n"
            "  video({ width: 1920, height: 1080, fps: 30, frames: 120,\n"
            "          draw(f) { ... },                       // f: index, frames, fps, width, height, time (s), position (the frame number the motion helpers take; inside a scene it counts from the scene's own start, like index), progress (0..1)\n"
            "          scenes: [{ name, frames, overlap, crossfade, draw(f) }],   // instead of frames/draw: scenes crossfade over `overlap` frames (crossfade: false fades both, for scenes with no background); f.index and f.position count from the scene's start\n"
            "          audio: [{ path, start, offset, duration, volume, fadeIn, fadeOut }],   // silentAudio: true writes a silent track when there is none (App Store previews need one)\n"
            "          post: [{ effect: 'glow', threshold, radius, intensity }, 'multiply' image opacity fit ('cover' | 'stretch' | 'tile': a paper or grain png times the frame), 'grade' brightness contrast saturation gamma, 'vignette' strength radius,\n"
            "                 'grain' amount, 'blur' radius, 'chromatic' shift, 'pixelate' cell],   // sizes are fractions of the height\n"
            "          font: 'path/to/font.ttf' })             // the default is JetBrains Mono\n"
            "\n"
            "drawing (colours: rgba(r, g, b, a 0..1) or '#rrggbb' / '#rrggbbaa'; the scene's fade scales them):\n"
            "  layer('back'|'front')  rect(x, y, w, h, color, rounding)  strokeRect(x, y, w, h, color, thickness, rounding)  circle(x, y, r, color)\n"
            "  ring(x, y, r, color, thickness)  line(x1, y1, x2, y2, color, thickness)  text(s, x, y, size, color)  measure(s, size) -> [w, h]\n"
            "  meshRect(x, y, w, h, tl, tr, br, bl) (a colour per corner)  glow(x, y, r, color) (a soft round light)  triangle(x1, y1, x2, y2, x3, y3, color)\n"
            "  gradientRect(x, y, w, h, fromColor, toColor, 'v'|'h')  shadow(x, y, w, h, rounding, blur, color)  clip(x, y, w, h, () => { ... })   // clip cuts what the callback draws, e.g. an image panning in a frame\n"
            "  image(path, x, y, w, h, rounding, mode, videoSeconds, alpha, u0, v0, u1, v1)   png/jpeg (decoded once, cached for the run) or a video frame; alpha 0..1 crossfades two shots; u0..v1 (fractions) crop to a part of the picture, drawn with the rounded corners: a camera zoom\n"
            "  path(d, { x, y, scale, color, width, widths: [a, b, c], trim: [from, to], jitter, seed })   an svg path's stroke (M L H V C S Q T Z, absolute or relative; no arcs), round caps and joins. x, y, scale place its own units; width(s) are output px; trim draws that part of the arc length (0..1) to reveal a stroke; widths taper along the whole path; jitter 0..1 wobbles it, seeded. Use opaque colours\n"
            "  pathLength(d, { scale }) -> px   pathAt(d, t, { x, y, scale }) -> { x, y, tx, ty, angle } at fraction t of the arc length (a brush tip following a reveal)\n"
            "  text(s, x, y, size, color, { font: 'name' })  measure(s, size, { font })  ruby(base, ruby, x, y, size, color, { rubySize, gap, font, rubyFont }) -> [w, h]: furigana centred over the base (y = top of the base line)\n"
            "  fonts: { name: 'file.ttf' } in video({ ... }) names more fonts; --data file.json makes the parsed file the global `data`\n"
            "widgets, drawn in the real ImGui theme: window(name, x, y, w, h, () => { label(s); button(s); checkbox(s, on); progress(0..1); separator(); sameLine(); })\n"
            "motion: interpolate(f.position, [inFrom, inTo], [outFrom, outTo], 'linear'|'in'|'out'|'inOut'|'back')\n"
            "        spring(f.position, f.fps, from, to, startFrame)  springIn(f.position, f.fps, from, to, startFrame, frames)\n"
            "args: imshell-video scene.js render --set name=Ada --set plan=pro -o ada.mp4 gives the script args.name and args.plan (strings), so one script makes many videos\n"
            "determinism: a frame must depend only on its number. Math.random is reseeded from the frame and Date.now is 0; do not keep state in globals between frames (verify catches it).\n"
            "a thrown error prints its message and stack and exits 1.\n";
    } // namespace

    int RunScript(int argc, char** argv) {
        if (argc < 2 || std::strcmp(argv[1], "--help") == 0 || std::strcmp(argv[1], "-h") == 0) {
            std::fprintf(stderr, "usage: imshell-video scene.js <command> ...   (imshell-video api: what a scene can do)\n");
            return argc < 2 ? 1 : 0;
        }
        if (std::strcmp(argv[1], "api") == 0) {
            std::fputs(kApi, stdout);
            return 0;
        }
        g.script = argv[1];
        std::ifstream in(g.script, std::ios::binary);
        if (!in) {
            std::fprintf(stderr, "cannot read %s\n", g.script.c_str());
            return 1;
        }
        std::stringstream source;
        source << in.rdbuf();

        JSRuntime* rt = JS_NewRuntime();
        g.ctx = JS_NewContext(rt);
        JSValue global = JS_GetGlobalObject(g.ctx);
        JSValue math = JS_GetPropertyStr(g.ctx, global, "Math");
        JS_SetPropertyStr(g.ctx, math, "random", JS_NewCFunction(g.ctx, jsRandom, "random", 0));
        JSValue date = JS_GetPropertyStr(g.ctx, global, "Date");
        JS_SetPropertyStr(g.ctx, date, "now", JS_NewCFunction(g.ctx, jsNow, "now", 0));
        JS_FreeValue(g.ctx, date);
        JS_FreeValue(g.ctx, math);
        JS_FreeValue(g.ctx, global);
        define("rgba", jsRgba, 4);
        define("layer", jsLayer, 1);
        define("rect", jsRect, 6);
        define("strokeRect", jsStrokeRect, 7);
        define("gradientRect", jsGradientRect, 7);
        define("shadow", jsShadow, 7);
        define("meshRect", jsMeshRect, 8);
        define("glow", jsGlow, 4);
        define("triangle", jsTriangle, 7);
        define("clip", jsClip, 5);
        define("circle", jsCircle, 4);
        define("ring", jsRing, 5);
        define("line", jsLine, 6);
        define("text", jsText, 5);
        define("measure", jsMeasure, 2);
        define("image", jsImage, 8);
        define("path", jsPath, 2);
        define("pathLength", jsPathLength, 2);
        define("pathAt", jsPathAt, 3);
        define("ruby", jsRuby, 7);
        define("interpolate", jsInterpolate, 4);
        define("spring", jsSpring, 5);
        define("springIn", jsSpringIn, 6);
        define("window", jsWindow, 6);
        define("label", jsLabel, 1);
        define("button", jsButton, 1);
        define("checkbox", jsCheckbox, 2);
        define("progress", jsProgress, 1);
        define("separator", jsSeparator, 0);
        define("sameLine", jsSameLine, 0);
        // video(config): remembers the config; the composition is built from it below
        JS_SetPropertyStr(
            g.ctx, JS_GetGlobalObject(g.ctx), "video",
            JS_NewCFunction(
                g.ctx,
                [](JSContext* c, JSValueConst, int argc, JSValueConst* argv) -> JSValue {
                    if (argc < 1 || !JS_IsObject(argv[0])) {
                        return JS_ThrowTypeError(c, "video({ width, height, fps, frames, draw(f) { ... } })");
                    }
                    g.config = JS_DupValue(c, argv[0]);
                    return JS_UNDEFINED;
                },
                "video", 1));

        // --set key=value (any number of them) becomes args.key, a string: one script, many videos
        {
            JSValue args = JS_NewObject(g.ctx);
            for (int i = 2; i + 1 < argc; ++i) {
                if (std::strcmp(argv[i], "--set") == 0) {
                    const std::string pair = argv[i + 1];
                    const size_t eq = pair.find('=');
                    if (eq == std::string::npos || eq == 0) {
                        std::fprintf(stderr, "--set wants key=value, not '%s'\n", pair.c_str());
                        return 1;
                    }
                    JS_SetPropertyStr(g.ctx, args, pair.substr(0, eq).c_str(), JS_NewString(g.ctx, pair.c_str() + eq + 1));
                }
            }
            JSValue global2 = JS_GetGlobalObject(g.ctx);
            JS_SetPropertyStr(g.ctx, global2, "args", args);
            // --data file.json: the parsed file is the global `data` ({} without the flag), so a template needs no concatenated data script
            JSValue data = JS_NewObject(g.ctx);
            for (int i = 2; i + 1 < argc; ++i) {
                if (std::strcmp(argv[i], "--data") == 0) {
                    std::ifstream in(argv[i + 1], std::ios::binary);
                    if (!in) {
                        std::fprintf(stderr, "--data: cannot read %s\n", argv[i + 1]);
                        return 1;
                    }
                    std::stringstream json;
                    json << in.rdbuf();
                    JS_FreeValue(g.ctx, data);
                    data = JS_ParseJSON(g.ctx, json.str().c_str(), json.str().size(), argv[i + 1]);
                    if (JS_IsException(data)) {
                        fail(g.ctx);
                    }
                }
            }
            JS_SetPropertyStr(g.ctx, global2, "data", data);
            JS_FreeValue(g.ctx, global2);
        }

        JSValue ran = JS_Eval(g.ctx, source.str().c_str(), source.str().size(), g.script.c_str(), JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(ran)) {
            fail(g.ctx);
        }
        JS_FreeValue(g.ctx, ran);
        if (JS_IsUndefined(g.config)) {
            std::fprintf(stderr, "error: %s never called video({ ... }); see `imshell-video api`\n", g.script.c_str());
            return 1;
        }

        Composition comp;
        comp.width = static_cast<int>(number(g.config, "width", 1920));
        comp.height = static_cast<int>(number(g.config, "height", 1080));
        comp.fps = static_cast<int>(number(g.config, "fps", 30));
        comp.frames = static_cast<int>(number(g.config, "frames", 90));
        comp.silentAudio = number(g.config, "silentAudio", 0) != 0;
        g.fps = comp.fps;

        JSValue scenes = JS_GetPropertyStr(g.ctx, g.config, "scenes");
        JSValue draw = JS_GetPropertyStr(g.ctx, g.config, "draw");
        if (JS_IsArray(scenes)) {
            std::vector<Scene> list;
            for (uint32_t i = 0;; ++i) {
                JSValue s = JS_GetPropertyUint32(g.ctx, scenes, i);
                if (JS_IsUndefined(s)) {
                    break;
                }
                JSValue sceneDraw = JS_GetPropertyStr(g.ctx, s, "draw");
                if (!JS_IsFunction(g.ctx, sceneDraw)) {
                    std::fprintf(stderr, "error: scenes[%u] has no draw(f) function\n", i);
                    return 1;
                }
                Scene scene;
                scene.name = string(s, "name");
                scene.frames = static_cast<int>(number(s, "frames", 60));
                scene.overlap = static_cast<int>(number(s, "overlap", 0));
                scene.crossfade = number(s, "crossfade", 1) != 0; // scripts crossfade by default; crossfade: false fades both scenes
                scene.draw = [sceneDraw](const Frame& f) { callDraw(sceneDraw, f); };
                list.push_back(std::move(scene));
                JS_FreeValue(g.ctx, s);
            }
            comp = MakeComposition(comp.width, comp.height, comp.fps, std::move(list));
        } else if (JS_IsFunction(g.ctx, draw)) {
            comp.draw = [draw](const Frame& f) { callDraw(draw, f); };
        } else {
            std::fprintf(stderr, "error: video({ ... }) needs a draw(f) function or scenes: [...]\n");
            return 1;
        }

        const std::string fontFile = string(g.config, "font");
        // fonts: { name: 'file.ttf' }, picked per call with { font: 'name' }
        std::vector<std::pair<std::string, std::string>> namedFonts;
        {
            JSValue fonts = JS_GetPropertyStr(g.ctx, g.config, "fonts");
            JSPropertyEnum* props = nullptr;
            uint32_t count = 0;
            if (JS_IsObject(fonts) && JS_GetOwnPropertyNames(g.ctx, &props, &count, fonts, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) == 0) {
                for (uint32_t i = 0; i < count; ++i) {
                    const char* name = JS_AtomToCString(g.ctx, props[i].atom);
                    namedFonts.emplace_back(name, string(fonts, name));
                    JS_FreeCString(g.ctx, name);
                    JS_FreeAtom(g.ctx, props[i].atom);
                }
                js_free(g.ctx, props);
            }
            JS_FreeValue(g.ctx, fonts);
        }
        comp.setup = [fontFile, namedFonts] {
            ImGuiIO& io = ImGui::GetIO();
            io.Fonts->TexGlyphPadding = 3; // glyphs packed in a different order sample their neighbours' edge pixels differently
            if (!fontFile.empty()) {
                g.font = io.Fonts->AddFontFromFileTTF(fontFile.c_str(), 0.f);
            } else if (getEmbeddedFontCount() > 0) {
                ImFontConfig cfg;
                cfg.FontDataOwnedByAtlas = false;
                g.font = io.Fonts->AddFontFromMemoryTTF(const_cast<uint8_t*>(getEmbeddedFonts()[0].data), static_cast<int>(getEmbeddedFonts()[0].size), 0.f, &cfg);
            }
            if (!g.font) {
                std::fprintf(stderr, "error: font could not be loaded (%s)\n", fontFile.empty() ? "embedded" : fontFile.c_str());
                std::exit(1);
            }
            for (const auto& [name, file] : namedFonts) {
                ImFont* font = io.Fonts->AddFontFromFileTTF(file.c_str(), 0.f);
                if (!font) {
                    std::fprintf(stderr, "error: font '%s' could not be loaded (%s)\n", name.c_str(), file.c_str());
                    std::exit(1);
                }
                g.fonts[name] = font;
            }
        };

        JSValue audio = JS_GetPropertyStr(g.ctx, g.config, "audio");
        for (uint32_t i = 0; JS_IsArray(audio); ++i) {
            JSValue a = JS_GetPropertyUint32(g.ctx, audio, i);
            if (JS_IsUndefined(a)) {
                break;
            }
            AudioClip clip;
            clip.path = string(a, "path");
            clip.scene = string(a, "scene");
            clip.start = number(a, "start", 0.0);
            clip.offset = number(a, "offset", 0.0);
            clip.duration = number(a, "duration", -1.0);
            clip.volume = static_cast<float>(number(a, "volume", 1.0));
            clip.fadeIn = number(a, "fadeIn", 0.0);
            clip.fadeOut = number(a, "fadeOut", 0.0);
            comp.audio.push_back(clip);
            JS_FreeValue(g.ctx, a);
        }

        JSValue post = JS_GetPropertyStr(g.ctx, g.config, "post");
        std::vector<Post> posts;
        for (uint32_t i = 0; JS_IsArray(post); ++i) {
            JSValue e = JS_GetPropertyUint32(g.ctx, post, i);
            if (JS_IsUndefined(e)) {
                break;
            }
            Post p;
            p.effect = string(e, "effect");
            for (const char* key : {"image", "fit"}) {
                const std::string value = string(e, key);
                if (!value.empty()) {
                    p.s[key] = value;
                }
            }
            if (p.effect == "multiply") {
                if (!p.s.count("image")) {
                    std::fprintf(stderr, "error: post effect 'multiply' needs image: 'file.png'\n");
                    return 1;
                }
                texture(p.s["image"]); // read now, so a missing file stops before the first frame
            }
            for (const char* key : {"threshold", "radius", "intensity", "brightness", "contrast", "saturation", "gamma", "strength", "amount", "shift", "cell", "opacity"}) {
                JSValue v = JS_GetPropertyStr(g.ctx, e, key);
                if (!JS_IsUndefined(v)) {
                    p.p[key] = number(e, key, 0.0);
                }
                JS_FreeValue(g.ctx, v);
            }
            posts.push_back(std::move(p));
            JS_FreeValue(g.ctx, e);
        }
        if (!posts.empty()) {
            comp.post = [posts](const Frame& f, Image& image) { applyPost(posts, f, image); };
        }

        // Cli expects argv[0] to be the program: the script stands in for it, so `scene.js render` reads like `video render`
        return Cli(comp, argc - 1, argv + 1, "imshell-video scene.js");
    }
} // namespace imshell::video
