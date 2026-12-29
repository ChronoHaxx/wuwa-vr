#include "WuWaMenuPictures.hpp"

// One little 3D scene (hills, a tower, trees, a figure), flat shaded with ImGui polygons and seen the way each option
// would show it. Original shapes: nothing here comes from the game. Every loop is 4 seconds.
#include <imgui.h>
#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <utility>

namespace wuwa_pictures {
namespace {
struct V { float x{}, y{}, z{}; };
V operator+(V a, V b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V operator-(V a, V b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V operator*(V a, float k) { return {a.x * k, a.y * k, a.z * k}; }
float dot(V a, V b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V cross(V a, V b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
V unit(V a) { const float l = std::sqrt(dot(a, a)); return l > 0.0f ? a * (1.0f / l) : a; }
V mix(V a, V b, float t) { return a + (b - a) * t; }
constexpr float pi = 3.14159265f;
float ease(float t) { t = std::clamp(t, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }

// A few values in place: the pictures are drawn every frame on the game's thread, so nothing in them may ask for memory
// face by face (28 Dec 2026: 40,000 requests a frame).
template <class T, int N> struct Few {
    T value[N]{};
    int count{};
    Few() = default;
    Few(std::initializer_list<T> list) { for (const auto& one : list) push_back(one); }
    void push_back(const T& one) { if (count < N) value[count++] = one; }
    void pop_back() { --count; }
    void pop_front() { for (int i = 1; i < count; ++i) value[i - 1] = value[i]; --count; }
    size_t size() const { return static_cast<size_t>(count); }
    bool empty() const { return count == 0; }
    T* begin() { return value; }
    T* end() { return value + count; }
    const T* begin() const { return value; }
    const T* end() const { return value + count; }
    const T* data() const { return value; }
    T& operator[](size_t i) { return value[i]; }
    const T& operator[](size_t i) const { return value[i]; }
    T& front() { return value[0]; }
    T& back() { return value[count - 1]; }
};
using Profile = Few<ImVec2, 12>;
using Points = Few<V, 40>;
struct Face { Few<V, 4> at; V color; float glow{}; bool both{}; };
using Mesh = std::vector<Face>;
void add(Mesh& to, const Mesh& more) { to.insert(to.end(), more.begin(), more.end()); }

struct Camera {
    V at{}; float yaw{}, pitch{}, lens{1.0f}; // lens: 1 / tan(half the picture's height)
    float nearest{0.12f};                     // nothing nearer is drawn
    V see(V p) const;
};
struct Eye { // a camera with its angles worked out, for many points
    V at; float cy, sy, cp, sp;
    explicit Eye(const Camera& camera) : at{camera.at}, cy{std::cos(camera.yaw)}, sy{std::sin(camera.yaw)}, cp{std::cos(camera.pitch)}, sp{std::sin(camera.pitch)} {}
    V see(V p) const {
        const V d = p - at;
        const float x = d.x * cy - d.z * sy, z = d.x * sy + d.z * cy;
        return {x, d.y * cp - z * sp, z * cp + d.y * sp};
    }
};
V Camera::see(V p) const { return Eye{*this}.see(p); }

// ---- shapes ----
void lathe(Mesh& mesh, V base, const Profile& profile, int sides, V color, float squash = 1.0f,
    bool (*keep)(V) = nullptr, float glow = 0.0f) {
    Few<ImVec2, 28> round; // sine and cosine of each side
    for (int i = 0; i <= sides; ++i) round.push_back({std::sin(2.0f * pi * i / sides), std::cos(2.0f * pi * i / sides)});
    for (size_t ring = 0; ring + 1 < profile.size(); ++ring) for (int i = 0; i < sides; ++i) {
        const auto on = [&](const ImVec2& p, const ImVec2& way) { return base + V{p.x * way.x, p.y, p.x * way.y * squash}; };
        Face face{{on(profile[ring], round[i]), on(profile[ring], round[i + 1]), on(profile[ring + 1], round[i + 1]), on(profile[ring + 1], round[i])}, color, glow};
        if (profile[ring + 1].x < 1e-4f) face.at.pop_back();
        else if (profile[ring].x < 1e-4f) face.at.pop_front();
        V middle{};
        for (const auto& p : face.at) middle = middle + p;
        if (!keep || keep(middle * (1.0f / face.at.size()) - base)) mesh.push_back(face);
    }
}
void limb(Mesh& mesh, V from, V to, float r0, float r1, V color, int sides = 7) {
    const V axis = unit(to - from), side = unit(cross(axis, std::fabs(axis.z) > 0.9f ? V{1, 0, 0} : V{0, 0, 1})), up = cross(axis, side);
    V last = side; // the way out from the axis, side by side
    for (int i = 0; i < sides; ++i) {
        const float b = 2.0f * pi * (i + 1) / sides;
        const V next = side * std::cos(b) + up * std::sin(b);
        mesh.push_back({{from + last * r0, from + next * r0, to + next * r1, to + last * r1}, color, 0.0f, true});
        last = next;
    }
}
Profile ball(float r, float middle, int rings = 7) {
    Profile out;
    for (int i = 0; i <= rings; ++i) out.push_back({r * std::sin(pi * i / rings), middle - r * std::cos(pi * i / rings)});
    out.front().x = out.back().x = 0.0f;
    return out;
}

struct Look { V hair, coat, trim, skin{0.93f, 0.77f, 0.66f}, eyes{0.35f, 0.62f, 0.75f}; bool headset{}; };
// A figure 1.7 tall at `base`, facing `turn` (0: away from a camera that looks along +z). stride: how far a foot goes out.
Mesh figure(V base, float turn, const Look& look, float t, float stride = 0.0f, float phase = 0.0f) {
    Mesh mesh;
    mesh.reserve(420);
    const float sway = 0.012f * std::sin(t * 2.0f * pi / 4.0f);
    const V boot{0.13f, 0.12f, 0.14f};
    for (const float side : {-1.0f, 1.0f}) {
        const float swing = side * stride * std::sin(phase), lift = stride * 0.55f * (std::max)(0.0f, side * std::cos(phase));
        const V foot{side * 0.075f, lift, swing}, knee{side * 0.07f, 0.34f + lift * 0.55f, swing * 0.35f + lift * 0.5f};
        limb(mesh, foot, knee, 0.06f, 0.055f, boot);
        limb(mesh, knee, {side * 0.06f, 0.72f, 0.0f}, 0.052f, 0.07f, look.skin * 0.95f);
        limb(mesh, {side * 0.17f, 1.23f, 0.0f}, {side * (0.255f + sway), 0.98f, -0.02f - swing * 0.3f}, 0.055f, 0.045f, look.coat);
        limb(mesh, {side * (0.255f + sway), 0.98f, -0.02f - swing * 0.3f}, {side * (0.25f + sway), 0.77f, 0.05f - swing * 0.7f}, 0.05f, 0.032f, look.coat * 1.15f);
        limb(mesh, {side * (0.25f + sway), 0.77f, 0.05f - swing * 0.7f}, {side * (0.248f + sway), 0.70f, 0.06f - swing * 0.8f}, 0.03f, 0.02f, look.skin);
    }
    lathe(mesh, {}, {{0.29f, 0.57f}, {0.285f, 0.60f}}, 12, look.trim, 0.8f, {}, 0.25f);
    lathe(mesh, {}, {{0.285f, 0.60f}, {0.21f, 0.80f}, {0.135f, 1.0f}}, 12, look.coat, 0.8f);
    lathe(mesh, {}, {{0.14f, 0.99f}, {0.14f, 1.03f}}, 12, look.trim, 0.8f, {}, 0.25f);
    lathe(mesh, {}, {{0.135f, 1.03f}, {0.165f, 1.16f}, {0.185f, 1.25f}, {0.06f, 1.33f}}, 12, look.coat * 1.1f, 0.72f);
    lathe(mesh, {}, {{0.05f, 1.31f}, {0.045f, 1.40f}}, 8, look.skin);
    lathe(mesh, {0.0f, 1.51f, 0.012f}, ball(0.122f, 0.0f, 8), 14, look.skin, 1.0f, [](V p) { return p.z > -0.05f; });
    // Hair: a cap open at the face, a fringe, and a long tail.
    lathe(mesh, {0.0f, 1.53f, -0.008f}, ball(0.147f, 0.0f, 9), 16, look.hair, 1.0f, [](V p) { return p.y > 0.055f || p.z < 0.035f || std::fabs(p.x) > 0.118f; });
    for (int i = -2; i <= 2; ++i) {
        const float x = i * 0.043f;
        mesh.push_back({{{x - 0.026f, 1.60f, 0.125f - std::fabs(x) * 0.25f}, {x + 0.026f, 1.60f, 0.125f - std::fabs(x) * 0.25f},
            {x * 1.12f + 0.004f, 1.525f - 0.012f * std::abs(i), 0.135f - std::fabs(x) * 0.35f}}, look.hair * 1.08f, 0.0f, true});
    }
    limb(mesh, {0.0f, 1.55f, -0.10f}, {sway * 1.5f, 1.20f, -0.19f}, 0.105f, 0.10f, look.hair * 0.96f, 9);
    limb(mesh, {sway * 1.5f, 1.20f, -0.19f}, {sway * 4.0f, 0.82f, -0.17f}, 0.10f, 0.02f, look.hair * 0.9f, 9);
    if (look.headset) {
        const V shell{0.80f, 0.81f, 0.84f}; // light: it has to show in a dark room
        const auto box = [&](V lo, V hi, V color, float glow) {
            const V p[8]{{lo.x, lo.y, lo.z}, {hi.x, lo.y, lo.z}, {hi.x, hi.y, lo.z}, {lo.x, hi.y, lo.z}, {lo.x, lo.y, hi.z}, {hi.x, lo.y, hi.z}, {hi.x, hi.y, hi.z}, {lo.x, hi.y, hi.z}};
            constexpr int sides[6][4]{{0, 3, 2, 1}, {4, 5, 6, 7}, {0, 4, 7, 3}, {1, 2, 6, 5}, {3, 7, 6, 2}, {0, 1, 5, 4}};
            for (const auto& f : sides) {
                Face face{{}, color, glow, true};
                for (const int i : f) face.at.push_back(p[i]);
                mesh.push_back(face);
            }
        };
        box({-0.125f, 1.455f, 0.10f}, {0.125f, 1.590f, 0.25f}, shell, 0.0f);
        box({-0.10f, 1.50f, 0.251f}, {0.10f, 1.55f, 0.254f}, {0.95f, 0.74f, 0.36f}, 1.0f);
        lathe(mesh, {0.0f, 1.525f, -0.01f}, {{0.205f, -0.028f}, {0.205f, 0.028f}}, 14, shell); // its strap, over the hair
    } else {
        for (const float side : {-1.0f, 1.0f}) {
            const float x = side * 0.049f;
            const auto patch = [&](float half, float low, float high, float z, V color, float glow, float slant = 0.0f) {
                mesh.push_back({{{x - half, low + slant * side, z}, {x + half, low - slant * side, z}, {x + half * 1.04f, high - slant * side, z - 0.002f}, {x - half * 1.04f, high + slant * side, z - 0.002f}}, color, glow, true});
            };
            patch(0.027f, 1.478f, 1.523f, 0.1335f, {0.97f, 0.96f, 0.95f}, 0.5f);
            patch(0.0175f, 1.478f, 1.522f, 0.1365f, look.eyes, 0.6f);
            patch(0.008f, 1.488f, 1.512f, 0.1385f, look.eyes * 0.35f, 0.6f);
            patch(0.031f, 1.522f, 1.531f, 0.1385f, {0.16f, 0.12f, 0.13f}, 0.0f, 0.002f);
            patch(0.024f, 1.549f, 1.554f, 0.1340f, look.hair * 0.55f, 0.3f, 0.002f);
        }
        mesh.push_back({{{-0.014f, 1.440f, 0.120f}, {0.014f, 1.440f, 0.120f}, {0.010f, 1.446f, 0.123f}, {-0.010f, 1.446f, 0.123f}}, {0.72f, 0.38f, 0.36f}, 0.2f, true});
    }
    const float c = std::cos(turn), n = std::sin(turn);
    for (auto& face : mesh) for (auto& p : face.at) p = base + V{p.x * c + p.z * n, p.y, -p.x * n + p.z * c};
    return mesh;
}
const Look& hero() { static const Look look{{0.91f, 0.86f, 0.76f}, {0.20f, 0.23f, 0.36f}, {0.93f, 0.72f, 0.34f}}; return look; }
const Look& friend_() { static const Look look{{0.56f, 0.24f, 0.22f}, {0.82f, 0.79f, 0.74f}, {0.93f, 0.72f, 0.34f}, {0.94f, 0.78f, 0.68f}, {0.78f, 0.52f, 0.24f}}; return look; }

void tree(Mesh& mesh, V base, float k, bool simple = false) {
    if (simple) {
        lathe(mesh, base, {{0.10f * k, 0.0f}, {0.10f * k, 0.75f * k}}, 3, {0.24f, 0.18f, 0.15f});
        lathe(mesh, base, {{0.0f, 0.75f * k}, {0.95f * k, 0.8f * k}, {0.0f, 3.5f * k}}, 3, V{0.17f, 0.30f, 0.27f});
        return;
    }
    limb(mesh, base, base + V{0, 1.0f * k, 0}, 0.13f * k, 0.10f * k, {0.24f, 0.18f, 0.15f}, 6);
    const V leaf{0.16f, 0.31f, 0.29f};
    lathe(mesh, base, {{0.0f, 0.75f * k}, {1.05f * k, 0.8f * k}, {0.0f, 2.3f * k}}, 8, leaf * 0.9f);
    lathe(mesh, base, {{0.0f, 1.65f * k}, {0.8f * k, 1.7f * k}, {0.0f, 3.0f * k}}, 8, leaf);
    lathe(mesh, base, {{0.0f, 2.45f * k}, {0.52f * k, 2.5f * k}, {0.0f, 3.6f * k}}, 8, leaf * 1.15f);
}
struct World { Mesh far_away, things, simple; std::vector<V> feet; };
const World& world() {
    static const World built = [] {
        World w;
        unsigned seed = 11;
        const auto random = [&] { seed = seed * 1103515245u + 12345u; return ((seed >> 16) & 0x7fff) / 32767.0f; };
        for (int layer = 0; layer < 2; ++layer) for (int i = 0; i < 30; ++i) {
            const float a = 2.0f * pi * (i + 0.5f * layer) / 30.0f, d = layer ? 120.0f : 190.0f;
            const float half = d * 0.17f, high = (layer ? 13.0f : 34.0f) * (0.55f + 0.9f * random());
            const V middle{d * std::sin(a), -1.0f, d * std::cos(a)}, along{std::cos(a), 0, -std::sin(a)};
            const V top = middle + V{0, high, 0} + along * (half * (random() - 0.5f)), color = layer ? V{0.20f, 0.25f, 0.33f} : V{0.25f, 0.29f, 0.42f};
            const V foot = middle + along * (half * 0.15f);
            w.far_away.push_back({{middle - along * half, foot, top}, color * 0.86f, 0.75f, true});
            w.far_away.push_back({{foot, middle + along * half, top}, color * 1.12f, 0.75f, true});
        }
        // The tower, with a ring of light.
        const V at{7.5f, 0.0f, 46.0f}, stone{0.50f, 0.46f, 0.43f};
        lathe(w.things, at, {{4.2f, 0.0f}, {3.2f, 2.0f}, {2.2f, 2.2f}, {1.5f, 13.0f}, {2.3f, 14.2f}, {2.3f, 15.2f}, {0.0f, 21.0f}}, 8, stone);
        lathe(w.simple, at, {{3.6f, 0.0f}, {1.7f, 13.0f}, {0.0f, 20.0f}}, 4, stone);
        lathe(w.things, at + V{0, 16.6f, 0}, {{4.0f, 0.0f}, {4.4f, 0.25f}, {4.0f, 0.5f}}, 18, {1.0f, 0.80f, 0.42f}, 1.0f, {}, 1.0f);
        for (const auto& [x, z, k] : {std::array{-4.2f, 9.0f, 1.0f}, {-7.5f, 15.0f, 1.35f}, {5.6f, 13.0f, 1.1f}, {-11.0f, 25.0f, 1.6f}, {13.5f, 24.0f, 1.5f},
                 {-3.5f, 33.0f, 1.4f}, {18.0f, 38.0f, 1.8f}, {-20.0f, 40.0f, 1.9f}, {-9.0f, 3.0f, 1.2f}, {9.5f, 4.5f, 1.25f}, {-14.0f, 11.0f, 1.5f}, {15.0f, 12.0f, 1.4f},
                 {24.0f, 20.0f, 1.8f}, {-25.0f, 22.0f, 1.8f}, {-6.0f, -9.0f, 1.3f}, {7.0f, -10.0f, 1.4f}}) {
            tree(w.things, {x, 0, z}, k); tree(w.simple, {x, 0, z}, k, true); w.feet.push_back({x, 1.1f * k, z});
        }
        for (const auto& [x, z, k] : {std::array{2.6f, 6.5f, 0.55f}, {-2.3f, 13.5f, 0.8f}, {3.6f, 20.0f, 1.0f}, {-1.9f, 5.0f, 0.3f}}) {
            lathe(w.things, {x, 0, z}, {{0.95f * k, 0.0f}, {0.8f * k, 0.5f * k}, {0.35f * k, 0.85f * k}, {0.0f, 0.9f * k}}, 6, {0.42f, 0.40f, 0.40f});
            lathe(w.simple, {x, 0, z}, {{0.9f * k, 0.0f}, {0.0f, 0.9f * k}}, 4, {0.42f, 0.40f, 0.40f});
            w.feet.push_back({x, 1.1f * k, z});
        }
        return w;
    }();
    return built;
}

// ---- drawing ----
struct Style {
    float blur{};          // how soft what lies far behind the subject gets
    float focus{4.0f};     // where it is sharp
    bool contact{true};    // soft shadows at the feet of things
    float shadow{1.0f};    // how dark they are
    float path{};          // how far the path has moved towards you
    float hills{1.0f};     // how bright the far hills are
};
struct Canvas {
    ImDrawList* list; ImVec2 min, max; // the picture; may be larger than the clip
    ImFont* font{};
    ImVec2 middle() const { return {(min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f}; }
    float half() const { return (max.y - min.y) * 0.5f; }
};
ImU32 paint(V c, float alpha = 1.0f) {
    const auto to = [](float v) { return static_cast<int>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    return IM_COL32(to(c.x), to(c.y), to(c.z), to(alpha));
}
constexpr V sky_top{0.075f, 0.095f, 0.185f}, sky_low{0.86f, 0.60f, 0.38f}, haze{0.60f, 0.47f, 0.43f};

using Shape = Few<ImVec2, 42>;
template <class Out, class In> Out project(const Canvas& to, const Eye& eye, float nearest, float lens, const In& points, float* depth = nullptr) {
    Out out;
    const auto c = to.middle();
    const float k = to.half() * lens;
    float sum = 0.0f;
    const auto keep = [&](V p) { out.push_back({c.x + p.x / p.z * k, c.y - p.y / p.z * k}); sum += p.z; };
    const int count = static_cast<int>(points.size());
    if (count == 0) return out;
    V a = eye.see(points[0]);
    const V first = a;
    for (int i = 0; i < count; ++i) {
        const V b = i + 1 < count ? eye.see(points[i + 1]) : first;
        if (a.z >= nearest) keep(a);
        if ((a.z >= nearest) != (b.z >= nearest)) keep(mix(a, b, (nearest - a.z) / (b.z - a.z)));
        a = b;
    }
    if (depth) *depth = out.empty() ? 0.0f : sum / out.size();
    return out;
}
Shape project(const Canvas& to, const Camera& camera, const Points& points) { return project<Shape>(to, Eye{camera}, camera.nearest, camera.lens, points); }
using Small = Few<ImVec2, 6>; // a face cut by the near plane has five corners

template <class Any> void fill(const Canvas& to, const Any& shape, V color, float alpha, float soft) {
    if (shape.size() < 3) return;
    auto* list = to.list;
    const int count = static_cast<int>(shape.size());
    const auto flags = list->Flags;
    if (soft < 0.6f) {
        if (alpha > 0.95f) { // a little larger, with soft edges: neighbours overlap, so no seams between them
            ImVec2 middle{};
            for (const auto& p : shape) { middle.x += p.x / count; middle.y += p.y / count; }
            auto larger = shape;
            for (auto& p : larger) {
                const float x = p.x - middle.x, y = p.y - middle.y, far_ = std::sqrt(x * x + y * y);
                if (far_ > 0.01f) { p.x += x / far_ * 0.7f; p.y += y / far_ * 0.7f; }
            }
            list->Flags |= ImDrawListFlags_AntiAliasedFill;
            list->AddConvexPolyFilled(larger.data(), count, paint(color, alpha));
        } else {
            list->Flags &= ~ImDrawListFlags_AntiAliasedFill;
            list->AddConvexPolyFilled(shape.data(), count, paint(color, alpha));
        }
        list->Flags = flags;
        return;
    }
    // Out of focus: the same shape around a circle, more often the softer it is. Together they cover as one does.
    const int copies = std::clamp(4 + static_cast<int>(soft * 1.1f), 5, 16);
    const auto one = paint(color, (1.0f - std::pow(0.04f, 1.0f / copies)) * alpha);
    auto moved = shape;
    list->Flags &= ~ImDrawListFlags_AntiAliasedFill;
    for (int i = 0; i < copies; ++i) {
        const float a = i * 2.39996f, r = soft * std::sqrt((i + 0.5f) / copies), x = r * std::cos(a), y = r * std::sin(a);
        for (int p = 0; p < count; ++p) moved[p] = {shape[p].x + x, shape[p].y + y};
        list->AddConvexPolyFilled(moved.data(), count, one);
    }
    list->Flags = flags;
}
float horizon_y(const Canvas& to, const Camera& camera) { return to.middle().y + std::tan(camera.pitch) * to.half() * camera.lens; }

struct Ready { Small shape; V color; float depth{}, soft{}; };
// Farthest first. The list is used again by the next call.
const std::vector<Ready>& ready_faces(const Canvas& to, const Camera& camera, std::initializer_list<const Mesh*> meshes, const Style& style) {
    static thread_local std::vector<Ready> found, ready;
    static thread_local std::vector<std::pair<float, int>> order;
    found.clear(); ready.clear(); order.clear();
    const Eye eye{camera};
    const V sun = unit({-0.55f, 0.62f, -0.35f}), rim = unit({0.5f, 0.25f, 0.8f});
    for (const auto* mesh : meshes) for (const auto& face : *mesh) {
        V normal = unit(cross(face.at[1] - face.at[0], face.at[2] - face.at[0]));
        if (dot(normal, camera.at - face.at[0]) < 0.0f) {
            if (!face.both) continue;
            normal = normal * -1.0f;
        }
        Ready one;
        one.shape = project<Small>(to, eye, camera.nearest, camera.lens, face.at, &one.depth);
        if (one.shape.size() < 3) continue;
        bool seen = false;
        for (const auto& p : one.shape) seen |= p.x > to.min.x - 40 && p.x < to.max.x + 40 && p.y > to.min.y - 40 && p.y < to.max.y + 40;
        if (!seen && one.depth > 6.0f) continue;
        const float light = 0.52f + 0.52f * (std::max)(0.0f, dot(normal, sun)) + 0.22f * (std::max)(0.0f, dot(normal, rim));
        const V lit = mix(V{face.color.x * light * 1.06f, face.color.y * light, face.color.z * light * 0.97f}, face.color, face.glow);
        const float fog = 1.0f - std::exp(-(std::max)(0.0f, one.depth - 5.0f) / 95.0f);
        one.color = mix(lit, haze, fog * (face.glow >= 1.0f ? 0.25f : 0.8f));
        one.soft = style.blur * to.half() * (face.glow >= 1.0f ? 0.035f : 0.085f) * std::clamp(1.0f - style.focus * 1.6f / (std::max)(one.depth, 0.1f), 0.0f, 1.0f);
        order.push_back({-one.depth, static_cast<int>(found.size())});
        found.push_back(one);
    }
    std::sort(order.begin(), order.end());
    for (const auto& [depth, index] : order) ready.push_back(found[index]);
    return ready;
}
void draw_faces(const Canvas& to, const Camera& camera, std::initializer_list<const Mesh*> meshes, const Style& style, float alpha = 1.0f) {
    for (const auto& one : ready_faces(to, camera, meshes, style)) fill(to, one.shape, one.color, alpha, one.soft);
}
void draw_faces(const Canvas& to, const Camera& camera, const Mesh& mesh, const Style& style, float alpha = 1.0f) { draw_faces(to, camera, {&mesh}, style, alpha); }

void blob_shadow(const Canvas& to, const Camera& camera, V at, float strength, float stretch = 1.0f) {
    for (int ring = 6; ring >= 1; --ring) {
        Points points;
        for (int i = 0; i < 18; ++i) {
            const float a = 2.0f * pi * i / 18, r = at.y * ring / 6.0f;
            points.push_back({at.x + r * std::cos(a) * stretch, 0.004f, at.z + r * std::sin(a)});
        }
        const auto shape = project(to, camera, points);
        if (shape.size() >= 3) to.list->AddConvexPolyFilled(shape.data(), static_cast<int>(shape.size()), paint({0.02f, 0.03f, 0.05f}, strength));
    }
}
void draw_place(const Canvas& to, const Camera& camera, const Style& style) {
    auto* list = to.list;
    const float line = horizon_y(to, camera), k = to.half() * camera.lens;
    // Sky: night blue above, the last light at the horizon, a low sun.
    const float up = line - 1.05f * k;
    list->AddRectFilled(to.min, {to.max.x, (std::max)(up, to.min.y)}, paint(sky_top));
    list->AddRectFilledMultiColor({to.min.x, up}, {to.max.x, line - 0.33f * k}, paint(sky_top), paint(sky_top), paint(mix(sky_top, sky_low, 0.38f)), paint(mix(sky_top, sky_low, 0.38f)));
    list->AddRectFilledMultiColor({to.min.x, line - 0.33f * k}, {to.max.x, line + 2.0f}, paint(mix(sky_top, sky_low, 0.38f)), paint(mix(sky_top, sky_low, 0.38f)), paint(sky_low), paint(sky_low));
    const V sun = camera.see(camera.at + V{-30.0f, 26.0f, 100.0f});
    if (sun.z > 1.0f) {
        const ImVec2 at{to.middle().x + sun.x / sun.z * k, to.middle().y - sun.y / sun.z * k};
        for (int i = 9; i >= 1; --i) list->AddCircleFilled(at, k * (0.075f + 0.03f * i), paint({1.0f, 0.80f, 0.50f}, 0.035f), 40);
        list->AddCircleFilled(at, k * 0.075f, paint({1.0f, 0.90f, 0.70f}), 40);
    }
    // Ground: bands that fade into the haze, then the path.
    list->AddRectFilled({to.min.x, line}, to.max, paint(mix(V{0.20f, 0.25f, 0.23f}, haze, 0.62f)));
    float from = 170.0f;
    for (const float next : {110.0f, 74.0f, 50.0f, 34.0f, 23.0f, 15.0f, 10.0f, 6.0f, 3.0f, 0.0f}) {
        const float fog = 1.0f - std::exp(-(std::max)(0.0f, next - 5.0f) / 60.0f);
        Points ring;
        for (int i = 0; i < 40; ++i) { const float a = 2.0f * pi * i / 40; ring.push_back({camera.at.x + from * std::cos(a), 0.0f, camera.at.z + from * std::sin(a)}); }
        const auto shape = project(to, camera, ring);
        if (shape.size() >= 3) list->AddConvexPolyFilled(shape.data(), static_cast<int>(shape.size()), paint(mix(V{0.20f, 0.25f, 0.23f}, haze, fog * 0.62f)));
        from = next;
    }
    draw_faces(to, camera, world().far_away, style);
    if (style.hills < 1.0f) for (const auto& one : ready_faces(to, camera, {&world().far_away}, style)) fill(to, one.shape, {0.03f, 0.04f, 0.07f}, 1.0f - style.hills, 0.0f);
    for (int i = 26; i >= -4; --i) {
        const float z0 = i * 1.8f - style.path, z1 = z0 + 1.35f;
        const auto bend = [](float z) { return 0.0045f * z * z * (z > 0.0f ? 1.0f : 0.0f); };
        const float fog = 1.0f - std::exp(-(std::max)(0.0f, z0 - camera.at.z - 5.0f) / 60.0f);
        const auto shape = project(to, camera, {{bend(z0) - 0.62f, 0.002f, z0}, {bend(z0) + 0.62f, 0.002f, z0}, {bend(z1) + 0.62f, 0.002f, z1}, {bend(z1) - 0.62f, 0.002f, z1}});
        const float soft = style.blur * to.half() * 0.085f * std::clamp(1.0f - style.focus * 1.6f / (std::max)(z0 - camera.at.z, 0.1f), 0.0f, 1.0f);
        fill(to, shape, mix(V{0.40f, 0.36f, 0.31f}, haze, fog * 0.62f), 1.0f, soft);
    }
    if (style.contact) for (const auto& foot : world().feet) blob_shadow(to, camera, foot, 0.075f * style.shadow);
}
// The place with figures in it.
struct Who { V at; float turn; const Look* look; float stride{}, phase{}; };
void draw_scene(const Canvas& to, const Camera& camera, const std::vector<Who>& people, const Style& style, float t) {
    draw_place(to, camera, style);
    Mesh figures;
    for (const auto& who : people) {
        if (style.contact) blob_shadow(to, camera, {who.at.x, 0.42f, who.at.z}, 0.10f * style.shadow);
        add(figures, figure(who.at, who.turn, *who.look, t, who.stride, who.phase));
    }
    draw_faces(to, camera, {&world().things, &figures}, style);
}
Camera behind(float yaw, float pitch, float distance, float aim = 1.25f) {
    Camera camera;
    camera.yaw = yaw; camera.pitch = pitch; camera.lens = 1.35f;
    const V ahead{std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch)};
    camera.at = V{0.0f, aim, 0.0f} - ahead * distance;
    camera.at.y = (std::max)(camera.at.y, 0.25f);
    return camera;
}

// The HUD as a sheet in the room: map, party, bars, buttons.
void hud_sheet(const Canvas& to, const Camera& camera, V middle, V right, V up, float alpha) {
    const auto quad = [&](float x0, float y0, float x1, float y1, V color, float a) {
        const auto shape = project(to, camera, {middle + right * x0 + up * y0, middle + right * x1 + up * y0, middle + right * x1 + up * y1, middle + right * x0 + up * y1});
        if (shape.size() >= 3) to.list->AddConvexPolyFilled(shape.data(), static_cast<int>(shape.size()), paint(color, a * alpha));
    };
    const auto disc = [&](float x, float y, float r, V color, float a, float line = 0.0f) {
        Points points;
        for (int i = 0; i < 20; ++i) points.push_back(middle + right * (x + r * std::cos(2 * pi * i / 20)) + up * (y + r * std::sin(2 * pi * i / 20)));
        const auto shape = project(to, camera, points);
        if (shape.size() < 3) return;
        if (line > 0.0f) to.list->AddPolyline(shape.data(), static_cast<int>(shape.size()), paint(color, a * alpha), ImDrawFlags_Closed, line);
        else to.list->AddConvexPolyFilled(shape.data(), static_cast<int>(shape.size()), paint(color, a * alpha));
    };
    const V gold{1.0f, 0.83f, 0.48f}, white{0.96f, 0.95f, 0.92f};
    quad(-1.0f, -0.5625f, 1.0f, 0.5625f, {0.55f, 0.62f, 0.80f}, 0.16f);
    const auto edge = project(to, camera, {middle + right * -1.0f + up * -0.5625f, middle + right * 1.0f + up * -0.5625f, middle + right * 1.0f + up * 0.5625f, middle + right * -1.0f + up * 0.5625f});
    if (edge.size() >= 3) to.list->AddPolyline(edge.data(), static_cast<int>(edge.size()), paint(gold, 0.75f * alpha), ImDrawFlags_Closed, 1.6f);
    disc(-0.79f, 0.36f, 0.14f, {0.12f, 0.15f, 0.22f}, 0.75f); disc(-0.79f, 0.36f, 0.14f, gold, 0.95f, 1.6f); disc(-0.79f, 0.36f, 0.03f, white, 1.0f);
    for (int i = 0; i < 3; ++i) quad(0.78f, 0.22f - i * 0.17f, 0.92f, 0.35f - i * 0.17f, i ? V{0.60f, 0.62f, 0.68f} : gold, 0.9f);
    quad(-0.34f, -0.47f, 0.34f, -0.43f, {0.16f, 0.17f, 0.20f}, 0.85f); quad(-0.34f, -0.47f, 0.20f, -0.43f, {0.55f, 0.86f, 0.60f}, 1.0f);
    for (int i = 0; i < 3; ++i) disc(0.48f + i * 0.19f, -0.40f, 0.075f, i == 2 ? gold : white, 0.9f);
}
// ---- rooms, screens, eyes ----
using Draw = std::function<void(const Canvas&)>;
void clipped(const Canvas& to, const Draw& draw) {
    to.list->PushClipRect(to.min, to.max, true);
    draw(to);
    to.list->PopClipRect();
}
void dark_room(const Canvas& to) {
    to.list->AddRectFilledMultiColor(to.min, to.max, IM_COL32(15, 15, 22, 255), IM_COL32(15, 15, 22, 255), IM_COL32(30, 27, 30, 255), IM_COL32(30, 27, 30, 255));
}
// A part of the picture: its middle and height as shares of the whole, and its shape.
Canvas part(const Canvas& to, float x, float y, float tall, float shape = 16.0f / 9.0f) {
    const float w = to.max.x - to.min.x, h = to.max.y - to.min.y, half = h * tall * 0.5f;
    const ImVec2 at{to.min.x + w * x, to.min.y + h * y};
    return {to.list, {at.x - half * shape, at.y - half}, {at.x + half * shape, at.y + half}, to.font};
}
void glow_round(const Canvas& to, float reach) {
    for (int i = 5; i >= 1; --i) to.list->AddRectFilled({to.min.x - i * reach, to.min.y - i * reach}, {to.max.x + i * reach, to.max.y + i * reach}, paint({0.9f, 0.65f, 0.4f}, 0.03f), reach * 2.3f);
}
constexpr V gold{1.0f, 0.83f, 0.48f};
// A screen in a dark room, straight ahead.
Canvas on_screen(const Canvas& to, const Draw& show) {
    dark_room(to);
    const Canvas screen = part(to, 0.5f, 0.54f, 0.80f);
    glow_round(screen, (to.max.y - to.min.y) * 0.022f);
    clipped(screen, show);
    to.list->AddRect(screen.min, screen.max, paint(gold, 0.55f), 3.0f, 0, 2.0f);
    return screen;
}
// A picture on a flat sheet that stands somewhere in the room, cut off at its edges. right and up: half its size.
struct Sheet { V middle, right, up; };
void on_sheet(const Canvas& to, const Camera& camera, const Sheet& sheet, const Draw& show) {
    static thread_local std::vector<ImDrawVert> from, out;
    static thread_local std::vector<unsigned> index, made;
    static thread_local std::vector<int> moved;
    auto* list = to.list;
    const float h = to.max.y - to.min.y, w = h * 16.0f / 9.0f, x0 = to.middle().x - w * 0.5f;
    const Canvas flat{list, {x0, to.min.y}, {x0 + w, to.max.y}, to.font};
    const int first_point = list->VtxBuffer.Size, first_index = list->IdxBuffer.Size;
    const unsigned base = list->_VtxCurrentIdx;
    show(flat);
    from.assign(list->VtxBuffer.Data + first_point, list->VtxBuffer.Data + list->VtxBuffer.Size);
    index.clear();
    for (int i = first_index; i < list->IdxBuffer.Size; ++i) index.push_back(list->IdxBuffer[i] - base);
    list->PrimUnreserve(static_cast<int>(index.size()), static_cast<int>(from.size()));
    list->_VtxCurrentIdx = base;
    out.clear(); made.clear(); moved.assign(from.size(), -1);
    const Eye eye{camera};
    const float k = to.half() * camera.lens;
    const auto place = [&](ImDrawVert point) {
        const V at = eye.see(sheet.middle + sheet.right * ((point.pos.x - x0) / w * 2.0f - 1.0f) + sheet.up * (1.0f - (point.pos.y - to.min.y) / h * 2.0f));
        const float z = (std::max)(at.z, 0.05f);
        point.pos = {to.middle().x + at.x / z * k, to.middle().y - at.y / z * k};
        out.push_back(point);
        return static_cast<unsigned>(out.size() - 1);
    };
    const auto off = [&](const ImDrawVert& point, int side) { // how far inside this edge
        return side == 0 ? point.pos.x - flat.min.x : side == 1 ? flat.max.x - point.pos.x : side == 2 ? point.pos.y - flat.min.y : flat.max.y - point.pos.y;
    };
    for (size_t i = 0; i + 2 < index.size(); i += 3) {
        bool inside = true, outside = false;
        for (int side = 0; side < 4; ++side) {
            int in = 0;
            for (int c = 0; c < 3; ++c) in += off(from[index[i + c]], side) >= 0.0f;
            inside &= in == 3; outside |= in == 0;
        }
        if (outside) continue;
        if (inside) {
            for (int c = 0; c < 3; ++c) {
                auto& to_ = moved[index[i + c]];
                if (to_ < 0) to_ = static_cast<int>(place(from[index[i + c]]));
                made.push_back(static_cast<unsigned>(to_));
            }
            continue;
        }
        Few<ImDrawVert, 9> shape;
        for (int c = 0; c < 3; ++c) shape.push_back(from[index[i + c]]);
        for (int side = 0; side < 4; ++side) {
            Few<ImDrawVert, 9> kept;
            for (size_t c = 0; c < shape.size(); ++c) {
                const auto &a = shape[c], &b = shape[(c + 1) % shape.size()];
                const float da = off(a, side), db = off(b, side);
                if (da >= 0.0f) kept.push_back(a);
                if ((da >= 0.0f) == (db >= 0.0f)) continue;
                const float t = da / (da - db);
                ImDrawVert cut = a;
                cut.pos = {a.pos.x + (b.pos.x - a.pos.x) * t, a.pos.y + (b.pos.y - a.pos.y) * t};
                cut.uv = {a.uv.x + (b.uv.x - a.uv.x) * t, a.uv.y + (b.uv.y - a.uv.y) * t};
                const auto ca = ImGui::ColorConvertU32ToFloat4(a.col), cb = ImGui::ColorConvertU32ToFloat4(b.col);
                cut.col = ImGui::ColorConvertFloat4ToU32({ca.x + (cb.x - ca.x) * t, ca.y + (cb.y - ca.y) * t, ca.z + (cb.z - ca.z) * t, ca.w + (cb.w - ca.w) * t});
                kept.push_back(cut);
            }
            shape = kept;
        }
        if (shape.size() < 3) continue;
        const unsigned first = place(shape[0]);
        for (size_t c = 1; c < shape.size(); ++c) place(shape[c]);
        for (unsigned c = 1; c + 1 < shape.size(); ++c) for (const unsigned corner : {0u, c, c + 1}) made.push_back(first + corner);
    }
    if (made.empty()) return;
    list->PrimReserve(static_cast<int>(made.size()), static_cast<int>(out.size()));
    std::memcpy(list->_VtxWritePtr, out.data(), out.size() * sizeof(ImDrawVert));
    for (size_t i = 0; i < made.size(); ++i) list->_IdxWritePtr[i] = static_cast<ImDrawIdx>(base + made[i]);
    list->_VtxWritePtr += out.size(); list->_IdxWritePtr += made.size(); list->_VtxCurrentIdx += static_cast<unsigned>(out.size());
}
// What the left and the right eye see, side by side.
void both_eyes(const Canvas& to, const std::function<void(const Canvas&, bool right)>& show) {
    dark_room(to);
    const float w = to.max.x - to.min.x, h = to.max.y - to.min.y, edge = h * 0.06f;
    for (const bool right : {false, true}) {
        const float x = to.min.x + (right ? w * 0.5f + edge * 0.35f : edge);
        const Canvas eye{to.list, {x, to.min.y + edge}, {x + w * 0.5f - edge * 1.35f, to.max.y - edge}, to.font};
        clipped(eye, [&](const Canvas& inner) { show(inner, right); });
        to.list->AddRect(eye.min, eye.max, paint(gold, 0.45f), 4.0f, 0, 1.6f);
    }
}
void black_bars(const Canvas& to, float share) {
    const float h = (to.max.y - to.min.y) * share;
    to.list->AddRectFilled(to.min, {to.max.x, to.min.y + h}, IM_COL32_BLACK);
    to.list->AddRectFilled({to.min.x, to.max.y - h}, to.max, IM_COL32_BLACK);
}
// The HUD straight ahead of the eyes. right / up: how far it is moved, in metres.
void hud_ahead(const Canvas& to, float distance = 2.0f, float size = 0.95f, float right = 0.0f, float up = 0.0f, float shape = 1.0f) {
    Camera eye;
    eye.lens = 1.2f;
    hud_sheet(to, eye, {right, up, distance}, {size, 0, 0}, {0, size * shape, 0}, 1.0f);
}
// A pad on its own. push: its left stick, -1 to 1. In grey: nothing gets through.
void pad(const Canvas& to, float x, float y, float tall, float push, bool lit) {
    auto* list = to.list;
    const float h = (to.max.y - to.min.y) * tall * 1.6f;
    const ImVec2 c{to.min.x + (to.max.x - to.min.x) * x, to.min.y + (to.max.y - to.min.y) * y};
    const V body{0.23f, 0.22f, 0.24f}, white{0.92f, 0.90f, 0.85f}, grey{0.45f, 0.44f, 0.45f};
    for (const float side : {-1.0f, 1.0f}) list->AddCircleFilled({c.x + side * h * 0.30f, c.y + h * 0.10f}, h * 0.155f, paint({0.05f, 0.05f, 0.065f}, 0.9f), 24);
    list->AddRectFilled({c.x - h * 0.385f, c.y - h * 0.225f}, {c.x + h * 0.385f, c.y + h * 0.145f}, paint({0.05f, 0.05f, 0.065f}, 0.9f), h * 0.14f);
    list->AddRectFilled({c.x - h * 0.36f, c.y - h * 0.20f}, {c.x + h * 0.36f, c.y + h * 0.12f}, paint(body), h * 0.13f);
    for (const float side : {-1.0f, 1.0f}) list->AddCircleFilled({c.x + side * h * 0.30f, c.y + h * 0.10f}, h * 0.13f, paint(body), 24);
    list->AddCircleFilled({c.x - h * 0.23f, c.y - h * 0.08f}, h * 0.085f, paint({0.10f, 0.10f, 0.12f}), 20);
    list->AddCircleFilled({c.x - h * (0.23f - 0.045f * push), c.y - h * 0.08f}, h * 0.06f, paint(lit ? gold : grey), 20);
    list->AddCircleFilled({c.x + h * 0.12f, c.y + h * 0.03f}, h * 0.06f, paint(lit ? white : grey, 0.7f), 16);
    for (int i = 0; i < 4; ++i) list->AddCircleFilled({c.x + h * (0.24f + 0.065f * std::cos(pi * 0.5f * i)), c.y - h * (0.09f + 0.065f * std::sin(pi * 0.5f * i))}, h * 0.028f, paint(lit ? (i == 1 ? gold : white) : grey), 12);
}
// The controls card: a pad between two columns of lines.
void controls_card(const Canvas& to, float x, float y, float wide, float alpha) {
    auto* list = to.list;
    const float w = (to.max.y - to.min.y) * wide, h = w * 0.40f;
    const ImVec2 c{to.min.x + (to.max.x - to.min.x) * x, to.min.y + (to.max.y - to.min.y) * y};
    list->AddRectFilled({c.x - w * 0.5f, c.y - h * 0.5f}, {c.x + w * 0.5f, c.y + h * 0.5f}, paint({0.05f, 0.05f, 0.065f}, 0.93f * alpha), h * 0.14f);
    list->AddRect({c.x - w * 0.5f, c.y - h * 0.5f}, {c.x + w * 0.5f, c.y + h * 0.5f}, paint(gold, 0.85f * alpha), h * 0.14f, 0, 1.8f);
    const V body{0.23f, 0.22f, 0.24f}, white{0.92f, 0.90f, 0.85f};
    list->AddRectFilled({c.x - h * 0.36f, c.y - h * 0.20f}, {c.x + h * 0.36f, c.y + h * 0.12f}, paint(body, alpha), h * 0.13f);
    for (const float side : {-1.0f, 1.0f}) list->AddCircleFilled({c.x + side * h * 0.30f, c.y + h * 0.10f}, h * 0.14f, paint(body, alpha), 20);
    list->AddCircleFilled({c.x - h * 0.23f, c.y - h * 0.08f}, h * 0.07f, paint(gold, alpha), 16);
    list->AddCircleFilled({c.x + h * 0.12f, c.y + h * 0.03f}, h * 0.06f, paint(white, 0.7f * alpha), 16);
    for (int i = 0; i < 4; ++i) list->AddCircleFilled({c.x + h * (0.24f + 0.065f * std::cos(pi * 0.5f * i)), c.y - h * (0.09f + 0.065f * std::sin(pi * 0.5f * i))}, h * 0.028f, paint(i == 1 ? gold : white, alpha), 10);
    for (const float side : {-1.0f, 1.0f}) for (int i = 0; i < 4; ++i) {
        const float y0 = c.y + h * (-0.30f + 0.20f * i), inner = c.x + side * h * 0.56f, outer = c.x + side * (w * 0.5f - h * (0.12f + 0.10f * (i % 3)));
        list->AddRectFilled({(std::min)(inner, outer), y0 - h * 0.026f}, {(std::max)(inner, outer), y0 + h * 0.026f}, paint(i == 1 ? gold : white, (i == 1 ? 0.95f : 0.55f) * alpha), h * 0.02f);
    }
}
// A short note, high in view.
void note_card(const Canvas& to, float alpha) {
    const Canvas card = part(to, 0.5f, 0.20f, 0.20f, 4.4f);
    const float h = card.max.y - card.min.y;
    to.list->AddRectFilled(card.min, card.max, paint({0.05f, 0.05f, 0.065f}, 0.92f * alpha), h * 0.2f);
    to.list->AddRect(card.min, card.max, paint(gold, 0.85f * alpha), h * 0.2f, 0, 1.8f);
    to.list->AddRectFilled({card.min.x + h * 0.35f, card.min.y + h * 0.24f}, {card.min.x + h * 2.2f, card.min.y + h * 0.40f}, paint(gold, alpha), 3.0f);
    to.list->AddRectFilled({card.min.x + h * 0.35f, card.min.y + h * 0.60f}, {card.max.x - h * 0.55f, card.min.y + h * 0.72f}, paint({0.92f, 0.90f, 0.85f}, 0.65f * alpha), 3.0f);
}
// Large blocks for few pixels, fine ones for many: the figure's head and shoulders, `rows` pixels tall.
void in_pixels(const Canvas& to, const Camera& camera, const Mesh& mesh, int rows) {
    const float cell = (to.max.y - to.min.y) / rows;
    const int columns = static_cast<int>(std::ceil((to.max.x - to.min.x) / cell));
    const float line = horizon_y(to, camera), k = to.half() * camera.lens;
    std::vector<ImU32> pixels(static_cast<size_t>(rows * columns));
    for (int y = 0; y < rows; ++y) {
        const float up = (line - (to.min.y + (y + 0.5f) * cell)) / k;
        const V color = up > 0.0f ? mix(sky_low, sky_top, std::clamp(up / 0.75f, 0.0f, 1.0f)) : mix({0.42f, 0.36f, 0.33f}, {0.20f, 0.25f, 0.23f}, std::clamp(-up * 2.5f, 0.0f, 1.0f));
        std::fill_n(pixels.begin() + y * columns, columns, paint(color));
    }
    for (const auto& one : ready_faces(to, camera, {&mesh}, {})) {
        ImVec2 low = one.shape[0], high = low;
        for (const auto& p : one.shape) { low = {(std::min)(low.x, p.x), (std::min)(low.y, p.y)}; high = {(std::max)(high.x, p.x), (std::max)(high.y, p.y)}; }
        const int x0 = (std::max)(0, static_cast<int>((low.x - to.min.x) / cell)), x1 = (std::min)(columns - 1, static_cast<int>((high.x - to.min.x) / cell));
        const int y0 = (std::max)(0, static_cast<int>((low.y - to.min.y) / cell)), y1 = (std::min)(rows - 1, static_cast<int>((high.y - to.min.y) / cell));
        for (int y = y0; y <= y1; ++y) for (int x = x0; x <= x1; ++x) {
            const ImVec2 p{to.min.x + (x + 0.5f) * cell, to.min.y + (y + 0.5f) * cell};
            bool left = false, right = false;
            for (size_t i = 0; i < one.shape.size(); ++i) {
                const auto a = one.shape[i], b = one.shape[(i + 1) % one.shape.size()];
                const float side = (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
                left |= side < 0.0f; right |= side > 0.0f;
            }
            if (!left || !right) pixels[y * columns + x] = paint(one.color);
        }
    }
    const auto flags = to.list->Flags;
    to.list->Flags &= ~ImDrawListFlags_AntiAliasedFill;
    for (int y = 0; y < rows; ++y) for (int x = 0; x < columns;) {
        int end = x + 1;
        while (end < columns && pixels[y * columns + end] == pixels[y * columns + x]) ++end;
        to.list->AddRectFilled({to.min.x + x * cell, to.min.y + y * cell}, {to.min.x + end * cell, to.min.y + (y + 1) * cell}, pixels[y * columns + x]);
        x = end;
    }
    to.list->Flags = flags;
}
void box(Mesh& mesh, V lo, V hi, V color, float glow = 0.0f) {
    const V p[8]{{lo.x, lo.y, lo.z}, {hi.x, lo.y, lo.z}, {hi.x, hi.y, lo.z}, {lo.x, hi.y, lo.z}, {lo.x, lo.y, hi.z}, {hi.x, lo.y, hi.z}, {hi.x, hi.y, hi.z}, {lo.x, hi.y, hi.z}};
    constexpr int sides[6][4]{{0, 3, 2, 1}, {4, 5, 6, 7}, {0, 4, 7, 3}, {1, 2, 6, 5}, {3, 7, 6, 2}, {0, 1, 5, 4}};
    for (const auto& side : sides) {
        Face face{{}, color, glow, true};
        for (const int i : side) face.at.push_back(p[i]);
        mesh.push_back(face);
    }
}
Mesh scaled(const Mesh& mesh, float k, V to = {}) {
    Mesh out = mesh;
    for (auto& face : out) for (auto& p : face.at) p = to + p * k;
    return out;
}

// ---- the pictures ----
const std::vector<Who> alone{{{0, 0, 0}, 0.0f, &hero()}};
const std::vector<Who> talking{{{0, 0, 0}, pi + 0.10f, &friend_()}};
const Look& player() { // you, at home: plain clothes and the headset, so nobody takes you for the character
    static const Look you = [] { Look look = hero(); look.hair = {0.34f, 0.24f, 0.19f}; look.coat = {0.42f, 0.50f, 0.49f}; look.trim = {0.70f, 0.73f, 0.72f}; look.headset = true; return look; }();
    return you;
}

// A friend talks to you: far and small at 0, right in front of you at 1.
void friend_at(const Canvas& to, float near_, float t, float sway = 0.0f, float lens = 1.5f) {
    Camera camera;
    camera.at = {0.14f + sway, 1.42f, -(3.1f + (0.72f - 3.1f) * std::pow(std::clamp(near_, 0.0f, 1.0f), 0.72f))};
    camera.lens = lens; camera.pitch = -0.015f; camera.yaw = -0.04f;
    Style style;
    style.blur = 0.35f; style.focus = 2.5f;
    draw_scene(to, camera, talking, style, t);
}
// What you see from your own eyes in the world: the path, the tower, a friend a few steps away.
void from_your_eyes(const Canvas& to, float yaw, float pitch, float t, float height = 1.55f, bool company = true) {
    Camera camera;
    camera.at = {0, height, 0}; camera.yaw = yaw; camera.pitch = pitch; camera.lens = 1.2f;
    std::vector<Who> people;
    if (company) people.push_back({{-0.75f, 0, 3.0f}, pi - 0.2f, &friend_()});
    draw_scene(to, camera, people, {}, t);
}
// You from the side, wearing the headset, and what floats in front of you.
Camera from_the_side() {
    Camera camera;
    camera.yaw = -0.74f; camera.pitch = -0.13f; camera.lens = 1.52f; camera.at = {3.05f, 1.95f, -2.05f};
    return camera;
}
void sight_line(const Canvas& to, const Camera& camera, V from, V until) {
    for (int i = 0; i < 12; ++i) {
        const auto a = project(to, camera, {mix(from, until, (i + 0.1f) / 12.0f), mix(from, until, (i + 0.6f) / 12.0f), mix(from, until, (i + 0.6f) / 12.0f)});
        if (a.size() >= 2) to.list->AddLine(a[0], a[1], paint({1.0f, 0.86f, 0.52f}, 0.95f), 2.2f);
    }
}
void story_picture(const Canvas& to, float t) { // a painting: the tower at night
    Camera camera = behind(0.16f, 0.05f, 0.0f, 2.2f);
    camera.at.z = 6.0f; camera.lens = 1.9f;
    draw_scene(to, camera, {}, {}, t);
    to.list->AddRectFilled(to.min, to.max, IM_COL32(40, 24, 78, 84));
}

struct Shown { const Canvas& to; float option, t, loop, wave; };
using Picture = void (*)(const Shown&);
// You from the side, and what your eyes get: the world around you, or a screen in a dark room. Every picture about views
// and screens is seen from here, so what differs between two options is all that differs.
Camera beside_you() {
    Camera camera;
    camera.yaw = -0.575f; camera.pitch = -0.105f; camera.lens = 3.75f; camera.at = {2.75f, 1.90f, -2.75f};
    return camera;
}
const Sheet big_screen{{0.0f, 1.50f, 2.75f}, {1.50f, 0, 0}, {0, 0.844f, 0}};
void outline(const Canvas& to, const Camera& camera, const Sheet& sheet, float alpha) {
    const auto shape = project(to, camera, {sheet.middle - sheet.right - sheet.up, sheet.middle + sheet.right - sheet.up, sheet.middle + sheet.right + sheet.up, sheet.middle - sheet.right + sheet.up});
    if (shape.size() >= 3) to.list->AddPolyline(shape.data(), static_cast<int>(shape.size()), paint(gold, alpha), ImDrawFlags_Closed, 2.2f);
}
void you_in_the_world(const Shown& p, const Mesh& others, float turn = 0.0f) {
    const Camera camera = beside_you();
    draw_place(p.to, camera, {});
    for (const float z : {0.0f, 2.3f}) if (z == 0.0f || !others.empty()) blob_shadow(p.to, camera, {0.0f, 0.42f, z}, 0.10f);
    Mesh all = figure({0, 0, 0}, turn, player(), p.t);
    add(all, others);
    draw_faces(p.to, camera, {&world().things, &all}, {});
}
// out: what stands out of the screen.
void you_at_a_screen(const Shown& p, const Draw& show, const Mesh& out = {}) {
    const Camera camera = beside_you();
    dark_room(p.to);
    const auto light = project(p.to, camera, {{-1.5f, 0, 2.6f}, {1.5f, 0, 2.6f}, {0.9f, 0, 0.5f}, {-0.9f, 0, 0.5f}}); // its light on the floor
    if (light.size() >= 3) p.to.list->AddConvexPolyFilled(light.data(), static_cast<int>(light.size()), paint({0.95f, 0.70f, 0.45f}, 0.07f));
    on_sheet(p.to, camera, big_screen, show);
    outline(p.to, camera, big_screen, 0.85f);
    Mesh all = figure({0, 0, 0}, 0.0f, player(), p.t);
    add(all, out);
    draw_faces(p.to, camera, all, {});
}
Mesh out_of_the_screen(const Look& look, float turn, float t, float k, float how_far) {
    return scaled(figure({0, 0, 0}, turn, look, t), k, {0.0f, big_screen.middle.y - big_screen.up.y * 0.97f, big_screen.middle.z - 0.06f - how_far});
}
Mesh scene_out_of_the_screen(const Look& look, float turn, float t, float out) { // out: 0 to 1
    Mesh all = out_of_the_screen(look, turn, t, 0.62f + 0.20f * out, 1.75f * out);
    for (const auto& [x, size, how] : {std::array{-1.05f, 0.40f, 0.62f}, {1.0f, 0.44f, 0.55f}}) {
        Mesh one;
        tree(one, {}, size);
        add(all, scaled(one, 1.0f, {x, big_screen.middle.y - big_screen.up.y * 0.97f, big_screen.middle.z - 0.06f - 1.75f * out * how}));
    }
    return all;
}
// How the camera moves in these four seconds: a jump or a curve, and where it is now.
void motion_line(const Shown& p, const std::function<float(float)>& at) {
    const float w = p.to.max.x - p.to.min.x, h = p.to.max.y - p.to.min.y, wide = (std::min)(w * 0.34f, h * 1.1f);
    const ImVec2 low{p.to.max.x - wide - h * 0.07f, p.to.max.y - h * 0.36f}, high{p.to.max.x - h * 0.07f, p.to.max.y - h * 0.07f};
    p.to.list->AddRectFilled(low, high, IM_COL32(10, 10, 14, 190), h * 0.04f);
    const auto on = [&](float loop) { return ImVec2{low.x + h * 0.05f + (wide - h * 0.10f) * loop / 4.0f, high.y - h * 0.055f - (high.y - low.y - h * 0.11f) * std::clamp(at(loop), 0.0f, 1.0f)}; };
    Few<ImVec2, 97> line;
    for (int i = 0; i < 97; ++i) line.push_back(on(4.0f * i / 96));
    p.to.list->AddPolyline(line.data(), 97, paint({0.95f, 0.93f, 0.88f}, 0.75f), 0, 2.0f);
    p.to.list->AddCircleFilled(on(p.loop), h * 0.028f, paint(gold), 16);
}
// The whole picture leans, as your view does.
void leaning(const Canvas& to, float angle, const std::function<void(const Canvas&, float)>& show) {
    const float aspect = (to.max.x - to.min.x) / (to.max.y - to.min.y), larger = 1.0f + aspect * 0.30f, c = std::cos(angle) * larger, n = std::sin(angle) * larger;
    const int first = to.list->VtxBuffer.Size;
    show(to, 1.0f / larger);
    const auto m = to.middle();
    for (int i = first; i < to.list->VtxBuffer.Size; ++i) {
        auto& at = to.list->VtxBuffer[i].pos;
        const float x = at.x - m.x, y = at.y - m.y;
        at = {m.x + x * c - y * n, m.y + x * n + y * c};
    }
}
void fly_by(const Shown& p, float pace, float stride, float beat) { // walking or running on the spot, the path passing below
    Style style;
    style.path = std::fmod(p.t * pace, 1.8f);
    const Camera camera = behind(1.22f, -0.20f, 2.35f, 0.80f);
    draw_place(p.to, camera, style);
    const float step = stride * 3.6f, gone = std::fmod(p.t * pace, step * 2.0f);
    for (int i = 0; i < 12; ++i) { // the footprints tell the length of a step
        const V at{i % 2 ? 0.10f : -0.10f, 0.004f, 0.10f - gone - (i - 1) * step};
        Points print;
        for (int c = 0; c < 12; ++c) print.push_back(at + V{0.075f * std::sin(2.0f * pi * c / 12), 0.0f, 0.17f * std::cos(2.0f * pi * c / 12)});
        if (at.z < 0.12f) fill(p.to, project(p.to, camera, print), {0.13f, 0.12f, 0.12f}, 0.85f, 0.0f);
    }
    blob_shadow(p.to, camera, {0, 0.42f, 0}, 0.10f);
    Mesh all;
    for (int i = -1; i < 6; ++i) {
        const float z = i * 3.6f - std::fmod(p.t * pace, 3.6f);
        lathe(all, {i % 2 ? 1.5f : 1.3f, 0, z}, {{0.20f, 0.0f}, {0.15f, 0.16f}, {0.0f, 0.20f}}, 6, {0.42f, 0.40f, 0.40f});
        lathe(all, {-1.5f, 0, z + 1.5f}, {{0.28f, 0.0f}, {0.20f, 0.20f}, {0.0f, 0.26f}}, 6, {0.40f, 0.39f, 0.40f});
    }
    Mesh runner = figure({0, 0, 0}, 0.0f, hero(), p.t, stride, p.t * beat * 2.0f * pi);
    if (stride > 0.3f) for (auto& face : runner) for (auto& at : face.at) at.z += 0.24f * (std::max)(0.0f, at.y - 0.35f); // it leans into a run
    add(all, runner);
    draw_faces(p.to, camera, all, style);
}
void turning(const Shown& p, float length, bool tilt) { // the game camera swings and comes back, in `length` seconds
    const auto at = [length](float loop) { return ease((loop - 0.7f) / length) - ease((loop - 2.7f) / (std::min)(length, 1.25f)); };
    const float turn = at(p.loop);
    Camera camera = tilt ? behind(0.0f, -0.22f + 0.36f * turn, 2.9f) : behind(0.95f * turn - 0.45f, -0.10f, 2.9f);
    camera.lens = 1.15f;
    draw_scene(p.to, camera, alone, {}, p.t);
    motion_line(p, [&](float loop) { return 0.08f + 0.84f * at(loop); });
}
void horizon_line(const Canvas& to, const Camera& camera) {
    const float y = horizon_y(to, camera), step = (to.max.x - to.min.x) / 21.0f;
    for (float x = to.min.x; x < to.max.x; x += step) to.list->AddLine({x, y}, {x + step * 0.55f, y}, paint({1.0f, 0.86f, 0.52f}, 0.95f), 2.2f);
}
void tilting(const Shown& p, bool level) {
    Camera camera = behind(0.0f, -0.10f + 0.34f * p.wave, 2.9f);
    if (level) camera.pitch = 0.0f;
    camera.lens = 1.15f;
    draw_scene(p.to, camera, alone, {}, p.t);
    horizon_line(p.to, camera);
}
void moved_viewpoint(const Shown& p, V by) {
    Camera camera = behind(0.0f, -0.08f, 2.9f);
    camera.at = camera.at + by;
    camera.at.y = (std::max)(camera.at.y, 0.2f);
    draw_scene(p.to, camera, alone, {}, p.t);
}
void soft_background(const Shown& p, float strength) {
    Style style;
    style.blur = 1.5f * std::pow(strength, 0.6f); style.focus = 1.9f; // 4x would leave nothing to see
    draw_scene(p.to, behind(0.30f + 0.05f * p.wave, -0.02f, 1.55f, 1.38f), {{{0, 0, 0}, 0.30f + 2.75f, &hero()}}, style, p.t);
}
void hud_from_the_side(const Shown& p, float distance, float size, float head = 0.0f, bool follows = true) { // head: how far you turn it
    Camera camera = from_the_side();
    camera.lens *= 1.2f;
    const float way = follows ? head : 0.0f;
    draw_place(p.to, camera, {});
    draw_faces(p.to, camera, world().things, {});
    blob_shadow(p.to, camera, {0, 0.42f, 0}, 0.10f);
    const V ahead{std::sin(head), 0.0f, std::cos(head)}, eye = V{0.0f, 1.52f, 0.0f} + ahead * 0.2f;
    const V middle = V{0.0f, 1.55f + 0.012f * p.wave, 0.0f} + V{std::sin(way), 0.0f, std::cos(way)} * (0.2f + distance);
    sight_line(p.to, camera, eye, V{0.0f, 1.55f, 0.0f} + ahead * (0.2f + distance));
    hud_sheet(p.to, camera, middle, V{std::cos(way), 0, -std::sin(way)} * size, V{0, size, 0}, 1.0f);
    draw_faces(p.to, camera, figure({0, 0, 0}, head, player(), p.t), {});
}
void miniature(const Shown& p, float smaller, V moved = {}) { // you, as large as you are, over a small world
    Camera camera;
    camera.yaw = -0.60f; camera.pitch = -0.300f; camera.lens = 3.70f; camera.at = {2.95f, 2.45f, -3.1f};
    dark_room(p.to);
    const V table = V{0.05f, 0.80f, 1.55f} + moved;
    Mesh all;
    lathe(all, {table.x, table.y - 0.10f, table.z}, {{0.0f, 0.0f}, {1.05f, 0.0f}, {1.15f, 0.10f}, {0.0f, 0.10f}}, 26, {0.24f, 0.30f, 0.27f}, 1.0f, {}, 0.1f);
    draw_faces(p.to, camera, all, {});
    const float k = 1.0f / smaller;
    Mesh small = scaled(figure({0, 0, 0}, 0.6f, hero(), p.t), k, table);
    for (const auto& [x, z, size] : {std::array{-1.6f, 1.0f, 0.55f}, {1.7f, 1.5f, 0.62f}, {0.4f, 2.6f, 0.8f}, {-2.4f, -1.4f, 0.6f}, {2.4f, -1.2f, 0.55f}, {-0.6f, -2.2f, 0.45f}}) {
        const float reach = std::sqrt(x * x + z * z) * k;
        if (reach > 0.98f) continue; // off the small world's edge
        Mesh one;
        tree(one, {x, 0, z}, size);
        one = scaled(one, k, table);
        add(small, one);
    }
    draw_faces(p.to, camera, small, {});
    draw_faces(p.to, camera, figure({0, 0, 0}, 0.0f, player(), p.t), {});
}
void light_shafts(const Canvas& to, const Camera& camera, float aside) {
    const V sun = camera.see(camera.at + V{-30.0f, 26.0f, 100.0f});
    if (sun.z <= 1.0f) return;
    const float k = to.half() * camera.lens;
    const ImVec2 cloud{to.middle().x + sun.x / sun.z * k, to.middle().y - sun.y / sun.z * k}, from{cloud.x + aside * k, cloud.y};
    for (int i = 0; i < 6; ++i) {
        const float a = 0.25f + 0.24f * i, spread = 0.045f + 0.02f * (i % 2), far_ = 2.6f * k;
        to.list->AddTriangleFilled(from, {from.x + far_ * std::cos(a - spread), from.y + far_ * std::sin(a - spread)},
            {from.x + far_ * std::cos(a + spread), from.y + far_ * std::sin(a + spread)}, paint({1.0f, 0.86f, 0.58f}, 0.30f));
    }
    for (const auto& [x, y, r] : {std::array{-0.20f, 0.02f, 0.12f}, {-0.06f, -0.05f, 0.16f}, {0.11f, -0.02f, 0.14f}, {0.23f, 0.03f, 0.10f}, {0.02f, 0.05f, 0.13f}}) // the storm cloud they come from
        to.list->AddCircleFilled({cloud.x + x * k, cloud.y + y * k}, r * k, paint({0.17f, 0.18f, 0.25f}), 24);
}
void mirror_floor(const Canvas& to, bool wrong, bool right, float t) { // you on a mirrored floor
    Camera camera = behind(0.0f, -0.24f, 2.5f, 0.42f);
    camera.at.x += right ? 0.05f : -0.05f;
    draw_place(to, camera, {});
    const float line = horizon_y(to, camera);
    to.list->AddRectFilledMultiColor({to.min.x, line}, to.max, IM_COL32(70, 62, 74, 255), IM_COL32(70, 62, 74, 255), IM_COL32(24, 28, 44, 255), IM_COL32(24, 28, 44, 255));
    Mesh all = figure({0, 0, 0}, 0.0f, hero(), t), below = all;
    for (auto& face : below) {
        for (auto& p : face.at) { p.y = -p.y; if (wrong && right) p.x += 0.55f; }
        std::reverse(face.at.begin(), face.at.end());
    }
    draw_faces(to, camera, below, {}, 0.70f);
    to.list->AddRectFilled({to.min.x, line}, to.max, IM_COL32(40, 40, 58, 90));
    draw_faces(to, camera, all, {});
}

struct Entry { const char* id; Picture draw; };
const Entry pictures[]{
    // The Help page's tiles: the trouble, and without it
    {"slow", [](const Shown& p) { // five pictures a second, or all of them
        const float t = p.option > 0.5f ? p.t : std::floor(p.t * 5.0f) / 5.0f;
        draw_scene(p.to, behind(0.42f * std::sin(2.0f * pi * t / 4.0f), -0.08f, 2.9f), {{{0, 0, 0}, 0.0f, &hero(), 0.24f, t * 5.6f}}, {}, t);
    }},
    {"pad", [](const Shown& p) { // the pad's stick and buttons move: nobody follows, or your character runs
        const bool works = p.option > 0.5f;
        const float push = 0.5f + 0.5f * p.wave, at = works ? 1.1f * p.wave : 0.0f;
        draw_scene(p.to, behind(0.0f, -0.10f, 3.4f), {{{at, 0, 0}, works ? 0.5f * pi * (std::cos(2.0f * pi * p.loop / 4.0f) > 0.0f ? 1.0f : -1.0f) : 0.0f, &hero(), works ? 0.24f : 0.0f, works ? p.t * 5.6f : 0.0f}}, {}, p.t);
        pad(p.to, 0.5f, 0.80f, 0.42f, push * 2.0f - 1.0f, works);
    }},
    {"hud-read", [](const Shown& p) { from_your_eyes(p.to, 0.05f * p.wave, 0.0f, p.t); hud_ahead(p.to, p.option > 0.5f ? 1.55f : 3.2f, p.option > 0.5f ? 1.05f : 0.75f); }},
    // How you see it all
    {"view", [](const Shown& p) { // the world around you, a screen that things stand out of, or the same screen, flat
        if (p.option < 0.5f) { you_in_the_world(p, figure({0, 0, 2.3f}, 0.0f, hero(), p.t)); return; }
        const bool flat = p.option > 1.5f;
        you_at_a_screen(p, [&](const Canvas& to) { draw_scene(to, behind(0.0f, -0.05f, 2.4f, 1.05f), flat ? alone : std::vector<Who>{}, {}, p.t); },
            flat ? Mesh{} : scene_out_of_the_screen(hero(), 0.0f, p.t, 0.76f + 0.07f * p.wave));
    }},
    {"story", [](const Shown& p) {
        if (p.option < 0.5f) { you_in_the_world(p, figure({0, 0, 1.9f}, pi, friend_(), p.t)); return; }
        const bool flat = p.option > 1.5f;
        you_at_a_screen(p, [&](const Canvas& to) { draw_scene(to, behind(0.0f, -0.05f, 2.4f, 1.05f), flat ? talking : std::vector<Who>{}, {}, p.t); },
            flat ? Mesh{} : scene_out_of_the_screen(friend_(), pi, p.t, 0.76f + 0.07f * p.wave));
    }},
    {"story-picture", [](const Shown& p) { // a painting: flat on either screen, or floating in the world
        const auto painting = [&](const Canvas& to) { story_picture(to, p.t); };
        if (p.option > 0.5f) { you_at_a_screen(p, painting); return; }
        you_in_the_world(p, {});
        const Sheet panel{{0.0f, 1.50f, 2.2f}, {1.05f, 0, 0}, {0, 0.59f, 0}};
        on_sheet(p.to, beside_you(), panel, painting);
        outline(p.to, beside_you(), panel, 0.7f);
        draw_faces(p.to, beside_you(), figure({0, 0, 0}, 0.0f, player(), p.t), {});
    }},
    {"cinema", [](const Shown& p) { // through your eyes: you play, a video starts, and you play on
        if (p.loop < 0.55f || p.loop > 3.6f) { draw_scene(p.to, behind(0.0f, -0.08f, 2.9f), alone, {}, p.t); return; }
        const auto film = [&](const Canvas& to) {
            friend_at(to, 0.35f + 0.12f * p.wave, p.t);
            black_bars(to, 0.11f);
            const auto m = to.middle(); // the sign of a video
            const float size = to.half() * 0.30f;
            to.list->AddCircleFilled(m, size, IM_COL32(10, 10, 14, 150), 28);
            to.list->AddTriangleFilled({m.x - size * 0.32f, m.y - size * 0.50f}, {m.x + size * 0.55f, m.y}, {m.x - size * 0.32f, m.y + size * 0.50f}, IM_COL32(255, 255, 255, 225));
        };
        if (p.option > 0.5f) { on_screen(p.to, film); return; }
        const float w = p.to.max.x - p.to.min.x, h = w * 9.0f / 16.0f * 1.25f, y = p.to.middle().y; // over all of your view and past it
        film({p.to.list, {p.to.min.x - w * 0.125f, y - h * 0.5f}, {p.to.max.x + w * 0.125f, y + h * 0.5f}, p.to.font});
    }},
    {"lens", [](const Shown& p) {
        on_screen(p.to, [&](const Canvas& to) {
            if (p.option < 0.5f) friend_at(to, 0.80f, p.t, 0.02f * p.wave);
            else friend_at(to, 0.42f, p.t, 0.02f * p.wave, 1.0f);
        });
    }},
    {"depth", [](const Shown& p) { // how far things stand out of the screen
        const bool flat = p.option < 0.02f;
        you_at_a_screen(p, [&](const Canvas& to) { draw_scene(to, behind(0.0f, -0.05f, 2.4f, 1.05f), flat ? alone : std::vector<Who>{}, {}, p.t); },
            flat ? Mesh{} : scene_out_of_the_screen(hero(), 0.0f, p.t, p.option));
    }},
    {"resolution", [](const Shown& p) {
        Camera camera;
        camera.at = {0.10f, 1.47f, -1.05f}; camera.lens = 1.75f; camera.yaw = -0.04f + 0.05f * p.wave;
        const auto you = figure({0, 0, 0}, pi + 0.25f, friend_(), 0.0f);
        const bool sharp = p.option > 3.5f; // 100% and more: as sharp as the headset can show
        in_pixels(p.to, camera, sharp ? Mesh{} : you, sharp ? 60 : static_cast<int>(26.0f + 9.0f * p.option));
        if (sharp) draw_faces(p.to, camera, you, {});
    }},
    {"blur", [](const Shown& p) { soft_background(p, p.option); }},
    {"blur-strength", [](const Shown& p) { soft_background(p, 0.25f + 3.75f * p.option); }}, // 1x is the game's own, as "blur" shows it
    {"bars", [](const Shown& p) { friend_at(p.to, 0.55f, p.t, 0.02f * p.wave); if (p.option < 0.5f) black_bars(p.to, 0.17f); }},
    {"contact", [](const Shown& p) { // feet and a rock on the ground, near
        Style style;
        style.contact = p.option > 0.5f; style.shadow = 1.4f;
        Camera camera = behind(0.30f + 0.08f * p.wave, -0.42f, 1.75f, 0.12f);
        draw_place(p.to, camera, style);
        if (style.contact) for (const V at : {V{0.0f, 0.40f, 0.0f}, V{-0.85f, 0.75f, 0.55f}, V{0.95f, 0.62f, 0.75f}}) blob_shadow(p.to, camera, at, 0.115f);
        Mesh all = figure({0, 0, 0}, 0.30f + 2.6f, hero(), p.t);
        lathe(all, {-0.85f, 0, 0.55f}, {{0.52f, 0.0f}, {0.46f, 0.28f}, {0.24f, 0.50f}, {0.0f, 0.54f}}, 7, {0.46f, 0.44f, 0.43f});
        lathe(all, {0.95f, 0, 0.75f}, {{0.42f, 0.0f}, {0.34f, 0.24f}, {0.0f, 0.40f}}, 6, {0.43f, 0.41f, 0.41f});
        draw_faces(p.to, camera, all, style);
    }},
    {"ground", [](const Shown& p) { // stone steps, or the dirt that covers them
        const Camera camera = behind(0.55f + 0.10f * p.wave, -0.24f, 2.5f, 0.62f);
        const bool full = p.option > 0.5f;
        draw_place(p.to, camera, {});
        Mesh all;
        for (int i = 0; i < 4; ++i) box(all, {-0.95f, 0.0f, 0.25f + 0.34f * i}, {0.95f, 0.16f * (i + 1), 0.25f + 0.34f * (i + 1)}, V{0.56f, 0.52f, 0.48f} * (1.0f + 0.05f * i));
        if (!full) for (const auto& [x, z, r, h] : {std::array{-0.5f, 0.35f, 1.0f, 0.42f}, {0.65f, 0.65f, 1.0f, 0.55f}, {0.0f, 0.05f, 0.85f, 0.30f}, {0.1f, 1.25f, 1.1f, 0.82f}})
            lathe(all, {x, -0.02f, z}, {{r, 0.0f}, {r * 0.72f, h * 0.62f}, {r * 0.35f, h * 0.94f}, {0.0f, h}}, 9, {0.33f, 0.27f, 0.21f});
        add(all, figure({-0.25f, full ? 0.32f : 0.12f, 0.76f}, 0.0f, hero(), p.t));
        draw_faces(p.to, camera, {&world().things, &all}, {});
    }},
    {"detail", [](const Shown& p) {
        Camera camera = behind(0.10f + 0.10f * p.wave, 0.02f, 3.4f, 1.7f);
        draw_place(p.to, camera, {});
        const auto you = figure({0, 0, 0}, 0.0f, hero(), p.t);
        draw_faces(p.to, camera, {p.option > 0.5f ? &world().things : &world().simple, &you}, {});
    }},
    {"blink", [](const Shown& p) { // lit windows on a wall
        Camera camera;
        camera.at = {-1.6f, 1.7f, -6.2f}; camera.yaw = 0.20f + 0.04f * p.wave; camera.pitch = 0.09f; camera.lens = 1.5f;
        draw_place(p.to, camera, {});
        Mesh all;
        box(all, {-3.4f, 0.0f, 0.0f}, {3.4f, 5.2f, 2.0f}, {0.44f, 0.41f, 0.42f});
        draw_faces(p.to, camera, all, {});
        for (int y = 0; y < 3; ++y) for (int x = 0; x < 6; ++x) {
            const int beat = static_cast<int>(p.loop * 4.0f);
            if (p.option < 0.5f && (x * 7 + y * 5 + beat * 3) % 4 == 0) continue;
            const float x0 = -2.95f + x * 1.05f, y0 = 0.7f + y * 1.5f;
            const auto pane = project(p.to, camera, {{x0, y0, -0.02f}, {x0 + 0.62f, y0, -0.02f}, {x0 + 0.62f, y0 + 0.95f, -0.02f}, {x0, y0 + 0.95f, -0.02f}});
            fill(p.to, pane, {1.0f, 0.80f, 0.46f}, 1.0f, 0.0f);
        }
    }},
    // One eye against the other
    {"eye-framing", [](const Shown& p) {
        both_eyes(p.to, [&](const Canvas& to, bool right) {
            const bool off = right && p.option < 0.5f;
            friend_at(to, off ? 0.78f : 0.50f, p.t, off ? 0.13f : right ? 0.03f : -0.03f);
            black_bars(to, off ? 0.05f : 0.13f);
        });
    }},
    {"eye-effects", [](const Shown& p) { // the shot has a warm tint and dark corners: in one eye, or in both
        both_eyes(p.to, [&](const Canvas& to, bool right) {
            friend_at(to, 0.55f, p.t, right ? 0.03f : -0.03f);
            if (right && p.option < 0.5f) return; // the plain eye: the blur, and nothing else of the shot
            to.list->AddRectFilled(to.min, to.max, IM_COL32(255, 130, 30, 62));
            const float w = (to.max.x - to.min.x) * 0.30f, h = (to.max.y - to.min.y) * 0.30f;
            constexpr ImU32 dark = IM_COL32(0, 0, 0, 165), none = IM_COL32(0, 0, 0, 0);
            to.list->AddRectFilledMultiColor(to.min, {to.min.x + w, to.max.y}, dark, none, none, dark);
            to.list->AddRectFilledMultiColor({to.max.x - w, to.min.y}, to.max, none, dark, dark, none);
            to.list->AddRectFilledMultiColor(to.min, {to.max.x, to.min.y + h}, dark, dark, none, none);
            to.list->AddRectFilledMultiColor({to.min.x, to.max.y - h}, to.max, none, none, dark, dark);
        });
    }},
    {"eye-detail", [](const Shown& p) {
        both_eyes(p.to, [&](const Canvas& to, bool right) {
            Camera camera = behind(0.05f, 0.03f, 3.0f, 1.7f);
            camera.at.x += right ? 0.05f : -0.05f;
            draw_place(to, camera, {});
            draw_faces(to, camera, right && p.option < 0.5f ? world().simple : world().things, {});
        });
    }},
    {"eye-rays", [](const Shown& p) {
        both_eyes(p.to, [&](const Canvas& to, bool right) {
            Camera camera = behind(-0.22f, 0.14f, 3.0f, 1.7f);
            camera.at.x += right ? 0.05f : -0.05f;
            draw_scene(to, camera, {}, {}, p.t);
            light_shafts(to, camera, right && p.option < 0.5f ? 0.85f + 0.06f * p.wave : 0.0f);
        });
    }},
    {"eye-mirror", [](const Shown& p) { both_eyes(p.to, [&](const Canvas& to, bool right) { mirror_floor(to, p.option < 0.5f, right, p.t); }); }},
    {"eye-light", [](const Shown& p) {
        both_eyes(p.to, [&](const Canvas& to, bool right) {
            Camera camera = behind(0.45f, 0.05f, 3.0f, 1.7f);
            camera.at.x += right ? 0.05f : -0.05f; camera.lens = 1.8f;
            Style style;
            if (right && p.option < 0.5f) style.hills = 0.35f;
            draw_scene(to, camera, {}, style, p.t);
        });
    }},
    // The camera
    {"camera", [](const Shown& p) {
        if (p.option < 0.5f) draw_scene(p.to, behind(0.95f * p.wave, -0.14f - 0.10f * p.wave, 3.1f + 0.7f * p.wave), alone, {}, p.t); // it swings and moves on its own
        else if (p.option < 1.5f) draw_scene(p.to, behind(0.0f, -0.12f, 2.3f, 1.35f), alone, {}, p.t);
        else if (p.option < 2.5f) {
            Camera camera = behind(0.5f + 0.35f * p.wave, -0.42f, 7.5f, 1.0f);
            camera.lens = 1.2f;
            draw_scene(p.to, camera, alone, {}, p.t);
        } else { // your own hands
            from_your_eyes(p.to, 0.10f * p.wave, -0.02f, p.t);
            Camera camera;
            camera.lens = 1.2f;
            Mesh arms;
            for (const float side : {-1.0f, 1.0f}) {
                const V elbow{side * 0.34f, -0.52f, 0.42f}, wrist{side * 0.21f, -0.31f + 0.012f * p.wave * side, 0.70f};
                limb(arms, elbow, wrist, 0.075f, 0.055f, hero().coat * 1.25f, 9);
                limb(arms, wrist, wrist + V{-side * 0.02f, 0.05f, 0.10f}, 0.042f, 0.038f, hero().skin, 9);
            }
            draw_faces(p.to, camera, arms, {});
        }
    }},
    {"closer", [](const Shown& p) { friend_at(p.to, p.option, p.t, 0.02f * p.wave); }},
    {"closest", [](const Shown& p) { friend_at(p.to, 1.0f - 0.75f * p.option, p.t, 0.02f * p.wave); }},
    {"nudge", [](const Shown& p) { // nearer and back, as you press
        const bool on = p.option > 0.5f;
        friend_at(p.to, 0.46f + (on ? 0.36f * p.wave : 0.0f), p.t);
        if (!on) return;
        const float h = p.to.max.y - p.to.min.y, x = p.to.max.x - h * 0.30f, y = p.to.middle().y + h * 0.10f, r = h * 0.085f;
        const bool nearer = std::cos(2.0f * pi * p.loop / 4.0f) > 0.0f;
        p.to.list->AddRectFilled({x - r * 1.9f, y - r * 3.1f}, {x + r * 1.9f, y + r * 3.1f}, IM_COL32(10, 10, 14, 190), r * 0.8f);
        p.to.list->AddTriangleFilled({x - r, y - r * 0.7f}, {x, y - r * 2.3f}, {x + r, y - r * 0.7f}, paint(nearer ? gold : V{0.45f, 0.44f, 0.45f}));
        p.to.list->AddTriangleFilled({x + r, y + r * 0.7f}, {x, y + r * 2.3f}, {x - r, y + r * 0.7f}, paint(nearer ? V{0.45f, 0.44f, 0.45f} : gold));
    }},
    {"in-the-way", [](const Shown& p) { // someone's head right at your eyes
        Camera camera;
        camera.at = {0.14f, 1.50f, -1.75f}; camera.lens = 1.4f; camera.yaw = -0.02f + 0.02f * p.wave;
        auto people = talking;
        if (p.option < 0.5f) people.push_back({{0.40f, 0.0f, -1.20f}, 0.0f, &hero()});
        draw_scene(p.to, camera, people, {}, p.t);
    }},
    {"clip", [](const Shown& p) {
        Camera camera;
        camera.at = {0.30f, 1.50f, -0.42f}; camera.lens = 1.05f; camera.yaw = -0.55f + 0.05f * p.wave; camera.nearest = 0.10f + 0.40f * p.option;
        draw_scene(p.to, camera, talking, {}, p.t);
    }},
    {"smooth", [](const Shown& p) { turning(p, p.option > 0.5f ? 1.25f : 0.10f, false); }},
    {"smooth-tilt", [](const Shown& p) { turning(p, p.option > 0.5f ? 1.25f : 0.10f, true); }},
    {"smooth-speed", [](const Shown& p) { turning(p, 1.9f - 1.75f * std::sqrt(p.option), false); }},
    {"level", [](const Shown& p) { tilting(p, p.option > 0.5f); }},
    {"level-hud", [](const Shown& p) { tilting(p, true); hud_ahead(p.to, 2.0f, 0.95f, 0.0f, p.option > 0.5f ? 0.0f : -0.65f * p.wave); }},
    {"level-once", [](const Shown& p) { // before, after
        Camera camera = behind(0.03f * p.wave, p.option > 0.5f ? 0.0f : -0.38f, 2.9f);
        draw_scene(p.to, camera, alone, {}, p.t);
    }},
    {"recenter", [](const Shown& p) { from_your_eyes(p.to, (p.option > 0.5f ? 0.0f : 0.52f) + 0.03f * p.wave, 0.0f, p.t); }},
    {"world-scale", [](const Shown& p) { // your eyes and steps count for more above 1: the world is smaller, you look down on them
        const float k = 1.0f / (0.5f + 1.5f * p.option), high = 1.55f / k, away = 2.5f / std::sqrt(k);
        Camera camera;
        camera.at = {0.35f, high, -away}; camera.yaw = -0.10f + 0.03f * p.wave; camera.pitch = std::atan((1.05f - high) / away); camera.lens = 1.15f;
        draw_scene(p.to, camera, talking, {}, p.t);
    }},
    {"move-forward", [](const Shown& p) { moved_viewpoint(p, {0, 0, (p.option - 0.5f) * 3.0f}); }},
    {"move-right", [](const Shown& p) { moved_viewpoint(p, {(p.option - 0.5f) * 2.6f, 0, 0}); }},
    {"move-up", [](const Shown& p) { moved_viewpoint(p, {0, (p.option - 0.5f) * 2.4f, 0}); }},
    {"fixed-distance", [](const Shown& p) { draw_scene(p.to, behind(0.03f * p.wave, -0.12f, 0.8f + 8.0f * p.option, 1.35f), alone, {}, p.t); }},
    {"fixed-height", [](const Shown& p) { moved_viewpoint(p, {0, -0.7f + 3.4f * p.option, 0}); }},
    {"eye-height", [](const Shown& p) { from_your_eyes(p.to, 0.05f * p.wave, 0.0f, p.t, 0.75f + 1.6f * p.option); }},
    {"diorama", [](const Shown& p) { if (p.option > 0.5f) miniature(p, 8.0f); else from_your_eyes(p.to, 0.12f * p.wave, 0.0f, p.t); }},
    {"diorama-scale", [](const Shown& p) { miniature(p, 2.6f + 7.4f * p.option); }},
    {"portal", [](const Shown& p) {
        if (p.option < 0.5f) { draw_scene(p.to, behind(0.16f * p.wave, -0.06f, 2.7f, 1.35f), alone, {}, p.t); return; }
        dark_room(p.to);
        const auto window = part(p.to, 0.5f, 0.5f, 0.74f, 1.45f);
        glow_round(window, (p.to.max.y - p.to.min.y) * 0.02f);
        clipped(window, [&](const Canvas& to) {
            Camera camera = behind(0.12f * p.wave, -0.06f, 2.7f, 1.3f);
            camera.at.x += 0.3f * p.wave;
            draw_scene(to, camera, alone, {}, p.t);
        });
        p.to.list->AddRect(window.min, window.max, paint({0.45f, 0.36f, 0.24f}), 4.0f, 0, 7.0f);
        p.to.list->AddRect(window.min, window.max, paint(gold, 0.8f), 4.0f, 0, 1.8f);
    }},
    {"walk", [](const Shown& p) { if (p.option > 0.5f) fly_by(p, 1.35f, 0.20f, 0.9f); else fly_by(p, 5.4f, 0.48f, 1.6f); }},
    {"tilt-scenes", [](const Shown& p) { // a story shot that looks up and down, or stays level
        Camera camera;
        camera.at = {0.14f, 1.42f, -1.9f}; camera.lens = 1.4f; camera.yaw = -0.04f; camera.pitch = p.option > 0.5f ? 0.30f * p.wave : 0.0f;
        draw_scene(p.to, camera, talking, {}, p.t);
        horizon_line(p.to, camera);
    }},
    {"level-first", [](const Shown& p) { // the same through your own eyes
        Camera camera;
        camera.at = {0.0f, 1.55f, 0.0f}; camera.lens = 1.2f; camera.pitch = p.option > 0.5f ? 0.0f : 0.34f * p.wave;
        from_your_eyes(p.to, 0.0f, camera.pitch, p.t);
        horizon_line(p.to, camera);
    }},
    {"nudge-back", [](const Shown& p) { friend_at(p.to, p.option > 0.5f ? 0.46f : 0.95f, p.t, 0.02f * p.wave); }}, // before, after
    {"diorama-ultimate", [](const Shown& p) { // a small world; the ultimate, in the middle of the loop; and small again
        const bool ultimate = p.loop > 1.0f && p.loop < 3.2f;
        if (!ultimate || p.option < 0.5f) miniature(p, 5.0f);
        else draw_scene(p.to, behind(2.7f + 0.25f * p.wave, 0.06f, 1.9f, 1.05f), alone, {}, p.t);
        if (!ultimate) return;
        const auto m = p.to.middle(); // its flash
        const float h = p.to.max.y - p.to.min.y, k = ease((p.loop - 1.0f) / 0.5f) - ease((p.loop - 2.7f) / 0.5f);
        const ImVec2 at = p.option < 0.5f ? ImVec2{m.x + h * 0.10f, m.y - h * 0.10f} : m;
        const float r = h * (p.option < 0.5f ? 0.16f : 0.62f) * k;
        for (int i = 0; i < 12; ++i) {
            const float a = 2.0f * pi * i / 12 + 0.3f * p.t;
            p.to.list->AddLine({at.x + r * 0.55f * std::cos(a), at.y + r * 0.55f * std::sin(a)}, {at.x + r * std::cos(a), at.y + r * std::sin(a)}, paint(gold, 0.85f * k), h * 0.012f + 0.8f);
        }
    }},
    {"offset-back", [](const Shown& p) { moved_viewpoint(p, p.option > 0.5f ? V{0.03f * p.wave, 0, 0} : V{1.15f + 0.03f * p.wave, 0.85f, 0.4f}); }}, // before, after
    {"diorama-forward", [](const Shown& p) { miniature(p, 5.0f, {0, 0, (0.5f - p.option) * 1.5f + 0.25f}); }},
    {"diorama-right", [](const Shown& p) { miniature(p, 5.0f, {(0.5f - p.option) * 1.7f, 0, 0}); }},
    {"diorama-up", [](const Shown& p) { miniature(p, 5.0f, {0, (0.5f - p.option) * 1.0f, 0}); }},
    {"diorama-back", [](const Shown& p) { miniature(p, 5.0f, p.option > 0.5f ? V{} : V{0.75f, -0.35f, 0.65f}); }}, // before, after
    {"lean", [](const Shown& p) { // flying sideways: level, or leaning into it
        leaning(p.to, p.option > 0.5f ? 0.26f * p.wave : 0.0f, [&](const Canvas& to, float lens) {
            Camera camera = behind(0.0f, -0.16f, 5.0f, 1.6f);
            camera.at.x += 1.6f * std::cos(2.0f * pi * p.loop / 4.0f); camera.lens = 1.35f * lens;
            draw_scene(to, camera, alone, {}, p.t);
        });
    }},
    {"drone-tilt", [](const Shown& p) { // the drone's camera, level or turned up
        Camera camera = behind(0.0f, 0.0f, 5.5f, 2.6f);
        camera.pitch = -0.25f + 0.62f * p.option; camera.lens = 1.15f; camera.at.x += 0.25f * p.wave;
        draw_scene(p.to, camera, alone, {}, p.t);
    }},
    {"collide", [](const Shown& p) { // flying at a wall: through it, or up to it
        Camera camera;
        const float way = 4.2f * ease(p.loop / 2.6f);
        camera.at = {-0.4f, 1.6f, -4.4f + (p.option > 0.5f ? (std::min)(way, 2.7f) : way)}; camera.lens = 1.2f; camera.yaw = 0.10f;
        draw_place(p.to, camera, {});
        Mesh all;
        for (int row = 0; row < 7; ++row) for (int i = -7; i < 7; ++i) {
            const float x = i * 0.85f + (row % 2) * 0.42f;
            box(all, {x, row * 0.42f, -1.0f}, {x + 0.80f, row * 0.42f + 0.38f, -0.6f}, V{0.50f, 0.42f, 0.38f} * (0.92f + 0.05f * ((i * 5 + row * 3 + 40) % 4)));
        }
        draw_faces(p.to, camera, {&world().things, &all}, {});
    }},
    {"body", [](const Shown& p) { // what is left of you: all, nothing, all but the head; and its shadow
        const int choice = static_cast<int>(p.option + 0.5f);
        Camera camera = behind(0.95f + 0.10f * p.wave, -0.18f, 2.15f, 0.98f);
        draw_place(p.to, camera, {});
        const Mesh whole = figure({0, 0, 0}, 0.0f, hero(), p.t);
        Mesh seen, shadow;
        for (const auto& face : whole) {
            V middle{};
            for (const auto& at : face.at) middle = middle + at * (1.0f / face.at.size());
            const bool head = middle.y > 1.34f || middle.z < -0.13f; // with the long hair
            if (choice == 0 || ((choice == 2 || choice == 4) && !head)) seen.push_back(face);
            if (choice == 0 || choice == 3 || choice == 4 || (choice == 2 && !head)) shadow.push_back(face);
        }
        for (const auto& face : shadow) {
            Points flat;
            for (const auto& at : face.at) flat.push_back({at.x + at.y * 0.85f, 0.006f, at.z + at.y * 0.30f});
            fill(p.to, project(p.to, camera, flat), {0.07f, 0.09f, 0.10f}, 1.0f, 0.0f);
        }
        draw_faces(p.to, camera, seen, {});
        const V eye{0.0f, 1.55f, 0.13f}; // where you look from
        const auto view = project(p.to, camera, {eye, eye + V{-0.30f, 0.17f, 0.85f}, eye + V{0.30f, -0.17f, 0.85f}});
        if (view.size() >= 3) p.to.list->AddConvexPolyFilled(view.data(), static_cast<int>(view.size()), paint(gold, 0.38f));
        const auto dot_ = project(p.to, camera, {eye, eye, eye});
        if (!dot_.empty()) p.to.list->AddCircleFilled(dot_[0], (p.to.max.y - p.to.min.y) * 0.035f, paint(gold), 16);
    }},
    // The HUD and the cards
    {"hud-repair", [](const Shown& p) { // before: squashed and cut off; after
        from_your_eyes(p.to, 0.0f, 0.0f, p.t);
        if (p.option > 0.5f) hud_ahead(p.to, 1.45f, 1.0f); else hud_ahead(p.to, 1.45f, 1.0f, 0.42f, -0.30f, 0.50f);
    }},
    {"game-ui", [](const Shown& p) { draw_scene(p.to, behind(0.05f * p.wave, -0.08f, 2.9f), alone, {}, p.t); if (p.option > 0.5f) hud_ahead(p.to, 1.35f, 1.0f); }},
    {"hud-size", [](const Shown& p) { hud_from_the_side(p, 1.9f, 0.40f + 0.95f * p.option); }},
    {"hud-distance", [](const Shown& p) { hud_from_the_side(p, 0.75f + 2.7f * std::sqrt(p.option), 0.98f); }},
    {"hud-up", [](const Shown& p) { from_your_eyes(p.to, 0.0f, 0.0f, p.t); hud_ahead(p.to, 2.3f, 0.95f, 0.0f, (p.option - 0.5f) * 1.7f); }},
    {"hud-right", [](const Shown& p) { from_your_eyes(p.to, 0.0f, 0.0f, p.t); hud_ahead(p.to, 2.3f, 0.95f, (p.option - 0.5f) * 2.2f); }},
    {"hud-follow", [](const Shown& p) { hud_from_the_side(p, 1.7f, 0.80f, 0.75f * p.wave, p.option > 0.5f); }}, // you look left and right
    {"hud-layout", [](const Shown& p) { from_your_eyes(p.to, 0.0f, 0.0f, p.t); hud_ahead(p.to, 1.45f, 1.0f, 0.0f, 0.0f, p.option > 0.5f ? 1.0f : 0.62f); }}, // off: flatter, its round icons are ovals
    {"hud-shape", [](const Shown& p) { from_your_eyes(p.to, 0.0f, 0.0f, p.t); hud_ahead(p.to, 1.9f, 0.62f, 0.0f, 0.0f, (0.5f + 1.5f * p.option) / 1.33f); }}, // 1.33 is round
    {"card", [](const Shown& p) {
        from_your_eyes(p.to, 0.0f, -0.05f, p.t);
        if (p.option < 0.5f) return;
        const float up = ease((p.loop - 0.4f) / 0.5f) - ease((p.loop - 3.3f) / 0.5f); // it rises, stays, and sinks away
        controls_card(p.to, 0.5f, 1.25f - 0.50f * up, 1.05f, 1.0f);
    }},
    {"card-kept", [](const Shown& p) { from_your_eyes(p.to, 0.06f * p.wave, -0.05f, p.t); if (p.option > 0.5f) controls_card(p.to, 0.5f, 0.75f, 1.05f, 1.0f); }},
    {"card-size", [](const Shown& p) { from_your_eyes(p.to, 0.0f, -0.05f, p.t); controls_card(p.to, 0.5f, 0.72f, 0.55f + 0.95f * p.option, 1.0f); }},
    {"card-distance", [](const Shown& p) { from_your_eyes(p.to, 0.0f, -0.05f, p.t); controls_card(p.to, 0.5f, 0.72f, 1.40f - 0.80f * p.option, 1.0f); }},
    {"card-place", [](const Shown& p) { from_your_eyes(p.to, 0.0f, 0.0f, p.t); controls_card(p.to, 0.5f, p.option > 0.5f ? 0.23f : 0.77f, 0.95f, 1.0f); }},
    {"card-height", [](const Shown& p) { from_your_eyes(p.to, 0.0f, 0.0f, p.t); controls_card(p.to, 0.5f, 0.60f + 0.22f * p.option, 0.95f, 1.0f); }},
    {"note", [](const Shown& p) { friend_at(p.to, 0.45f, p.t, 0.02f * p.wave); if (p.option > 0.5f) note_card(p.to, ease(p.loop / 0.4f) - ease((p.loop - 3.4f) / 0.4f)); }},
    // Recording
    {"player-id", [](const Shown& p) {
        draw_scene(p.to, behind(0.05f * p.wave, -0.08f, 2.9f), alone, {}, p.t);
        if (p.option > 0.5f || !p.to.font) return;
        const float px = (p.to.max.y - p.to.min.y) * 0.115f;
        const char* text = "UID: 123456789";
        const auto size = p.to.font->CalcTextSizeA(px, FLT_MAX, 0.0f, text);
        const ImVec2 at{p.to.max.x - size.x - px * 0.6f, p.to.max.y - size.y - px * 0.5f};
        p.to.list->AddRectFilled({at.x - px * 0.3f, at.y - px * 0.1f}, {at.x + size.x + px * 0.3f, at.y + size.y + px * 0.1f}, IM_COL32(200, 40, 40, 150), px * 0.2f);
        p.to.list->AddText(p.to.font, px, at, IM_COL32_WHITE, text);
    }},
    {"video", [](const Shown& p) {
        dark_room(p.to);
        const auto eye = [&](const Canvas& frame, float aside, bool hud) {
            clipped(frame, [&](const Canvas& to) {
                Camera camera = behind(0.05f * p.wave, -0.08f, 2.9f);
                camera.at.x += aside; camera.lens = hud ? 1.35f : 1.0f;
                draw_scene(to, camera, alone, {}, p.t);
                if (hud) hud_ahead(to, 1.5f, 0.95f);
            });
            p.to.list->AddRect(frame.min, frame.max, paint(gold, 0.55f), 2.0f, 0, 1.6f);
        };
        const float h = p.to.max.y - p.to.min.y, x = p.to.middle().x, wide = (std::min)(h * 0.76f, (p.to.max.x - p.to.min.x) * 0.9f), y = p.to.min.y + h * 0.59f;
        const auto frame = [&](float x0, float x1, float tall) { return Canvas{p.to.list, {x + wide * x0, y - tall * 0.5f}, {x + wide * x1, y + tall * 0.5f}, p.to.font}; };
        if (p.option < 0.5f) { eye(frame(-0.5f, -0.01f, wide * 0.49f), -0.06f, false); eye(frame(0.01f, 0.5f, wide * 0.49f), 0.06f, false); }
        else if (p.option < 1.5f) eye(frame(-0.45f, 0.45f, wide * 0.9f * 9.0f / 16.0f), 0.0f, true);
        else eye(frame(-0.5f, 0.5f, wide), p.option < 2.5f ? -0.06f : 0.06f, false);
    }},
    {"video-height", [](const Shown& p) { Camera camera = behind(0.0f, -0.10f, 2.9f); camera.pitch = (-40.0f + 60.0f * p.option) * pi / 180.0f; draw_scene(p.to, camera, alone, {}, p.t); }},
    {"window-hud", [](const Shown& p) { // a monitor
        dark_room(p.to);
        const auto screen = part(p.to, 0.5f, 0.46f, 0.74f);
        clipped(screen, [&](const Canvas& to) {
            draw_scene(to, behind(0.10f * p.wave, -0.08f, 2.9f), alone, {}, p.t);
            if (p.option > 0.5f) hud_ahead(to, 1.2f, 1.72f); else hud_ahead(to, 1.9f, 0.95f, -0.24f * p.wave);
        });
        p.to.list->AddRect(screen.min, screen.max, paint({0.33f, 0.32f, 0.35f}), 4.0f, 0, 6.0f);
        const float x = p.to.middle().x, h = p.to.max.y - p.to.min.y;
        p.to.list->AddRectFilled({x - h * 0.05f, screen.max.y + 3.0f}, {x + h * 0.05f, screen.max.y + h * 0.09f}, paint({0.33f, 0.32f, 0.35f}));
        p.to.list->AddRectFilled({x - h * 0.22f, screen.max.y + h * 0.09f}, {x + h * 0.22f, screen.max.y + h * 0.12f}, paint({0.33f, 0.32f, 0.35f}), 3.0f);
    }},
    {"steady", [](const Shown& p) {
        const float shake = 1.0f - 0.94f * p.option;
        const auto at = [shake](float loop) { const float a = 2.0f * pi * loop / 4.0f; return shake * (0.045f * std::sin(a * 9.0f) + 0.03f * std::sin(a * 15.0f)); };
        const float a = 2.0f * pi * p.loop / 4.0f;
        draw_scene(p.to, behind(0.05f * p.wave + at(p.loop), -0.08f + shake * (0.035f * std::sin(a * 11.0f) + 0.02f * std::sin(a * 19.0f)), 2.9f), alone, {}, p.t);
        motion_line(p, [&](float loop) { return 0.5f + 0.22f * std::sin(2.0f * pi * loop / 4.0f) + at(loop) * 3.4f; });
    }},
};
const Entry* find(std::string_view id) {
    for (const auto& entry : pictures) if (id == entry.id) return &entry;
    return nullptr;
}

// Shaping a picture takes a while (0.5 to 1 ms) and the menu is drawn 72 to 120 times a second, so each is made 30 times a
// second and shown again in between. They are made in turn: one frame never has to make them all.
struct Made {
    const Entry* entry{};
    float option{}, t{-1.0f};
    ImVec2 min, max;
    ImDrawListSharedData* shared{};
    ImDrawList* list{};
    int used{}; // the frame it was last shown in
};
void show(const Canvas& to, const Entry& entry, float option, float t) {
    static auto* const kept = new std::array<Made, 8>; // never destroyed: the game may close while ImGui is already gone
    auto* shared = ImGui::GetDrawListSharedData();
    const int frame = ImGui::GetFrameCount();
    static int last_frame{-1}, made_now{}, new_now{};
    if (std::exchange(last_frame, frame) != frame) made_now = new_now = 0;
    Made* slot = nullptr;
    for (auto& one : *kept) if (one.entry == &entry && one.shared == shared && one.min.x == to.min.x && one.min.y == to.min.y && one.max.x == to.max.x && one.max.y == to.max.y &&
        std::fabs(one.option - option) < 1e-4f) slot = &one;
    const bool fresh = slot == nullptr;
    if (fresh && new_now >= 1 && !all_at_once) { // another row: its pictures appear one after the other, a frame apart
        to.list->AddRectFilled(to.min, to.max, IM_COL32(14, 14, 18, 255));
        return;
    }
    if (fresh) slot = &*std::min_element(kept->begin(), kept->end(), [](const Made& a, const Made& b) { return a.used < b.used; });
    const float age = std::fabs(t - slot->t);
    if (fresh || age > 0.10f || (age > 0.030f && made_now < 2)) {
        ++(fresh ? new_now : made_now);
        if (slot->shared != shared) { // the first time, or ImGui was started again
            slot->list = new ImDrawList{shared};
            slot->shared = shared;
        }
        slot->list->_ResetForNewFrame();
        slot->list->PushTextureID(to.list->_CmdHeader.TextureId);
        slot->list->PushClipRect(to.min, to.max);
        const float loop = std::fmod(t, 4.0f);
        entry.draw({{slot->list, to.min, to.max, to.font}, option, t, loop, std::sin(2.0f * pi * loop / 4.0f)});
        slot->entry = &entry; slot->option = option; slot->t = t; slot->min = to.min; slot->max = to.max;
    }
    slot->used = frame;
    const auto& from = *slot->list;
    for (const auto& part : from.CmdBuffer) {
        const int count = static_cast<int>(part.ElemCount);
        if (count == 0) continue;
        const ImDrawIdx* index = from.IdxBuffer.Data + part.IdxOffset;
        const auto [low, high] = std::minmax_element(index, index + count);
        const unsigned first = *low, points = *high - first + 1u;
        to.list->PushClipRect({part.ClipRect.x, part.ClipRect.y}, {part.ClipRect.z, part.ClipRect.w}, true);
        to.list->PrimReserve(count, static_cast<int>(points));
        std::memcpy(to.list->_VtxWritePtr, from.VtxBuffer.Data + part.VtxOffset + first, points * sizeof(ImDrawVert));
        const unsigned at = to.list->_VtxCurrentIdx;
        for (int i = 0; i < count; ++i) to.list->_IdxWritePtr[i] = static_cast<ImDrawIdx>(index[i] - first + at);
        to.list->_VtxWritePtr += points; to.list->_IdxWritePtr += count; to.list->_VtxCurrentIdx += points;
        to.list->PopClipRect();
    }
}
}

bool known(std::string_view id) { return find(id) != nullptr; }
std::vector<std::string_view> all() {
    std::vector<std::string_view> out;
    for (const auto& entry : pictures) out.push_back(entry.id);
    return out;
}

bool draw(ImDrawList* list, ImFont* font, ImVec2 min, ImVec2 max, std::string_view id, float option, const std::string& name, const std::string& first, const std::string& second, Mark mark, double time, float s) {
    const bool current = mark == Mark::in_use;
    const auto* entry = find(id);
    if (!entry) return true;
    list->PushClipRect(min, max, true);
    const float t = static_cast<float>(std::fmod((std::max)(time, 0.0), 3600.0));
    const Canvas to{list, min, max, font};
    show(to, *entry, option, t);
    // The option's name: smaller, then on two lines, when it is long.
    float px = 23.0f * s;
    const float room = max.x - min.x - 40.0f * s;
    std::string text = name, below;
    const auto wide = [&](const std::string& part) { return font->CalcTextSizeA(px, FLT_MAX, 0.0f, part.c_str()).x; };
    float width = wide(text);
    if (width > room) { px = (std::max)(17.0f * s, px * room / width); width = wide(text); }
    if (width > room + 0.5f && !second.empty()) { text = first; below = second; width = (std::max)(wide(text), wide(below)); }
    if (width > room) { px = (std::max)(14.0f * s, px * room / width); width = below.empty() ? wide(text) : (std::max)(wide(text), wide(below)); }
    const float line = px * 1.18f, tall = below.empty() ? line : 2.0f * line;
    list->AddRectFilled({min.x + 10 * s, min.y + 9 * s}, {(std::min)(min.x + 30 * s + width, max.x - 6 * s), min.y + 13 * s + tall}, current ? IM_COL32(230, 186, 88, 255) : IM_COL32(12, 12, 16, 205), 8.0f * s);
    const auto ink = current ? IM_COL32(24, 18, 6, 255) : IM_COL32(243, 237, 224, 255);
    list->AddText(font, px, {min.x + 20 * s, min.y + 11 * s}, ink, text.c_str());
    if (!below.empty()) list->AddText(font, px, {min.x + 20 * s, min.y + 11 * s + line}, ink, below.c_str());
    list->PopClipRect();
    // Round the corners: the menu's own background over them.
    const float r = 11.0f * s;
    for (int corner = 0; corner < 4; ++corner) {
        const bool east = corner == 1 || corner == 2, south = corner >= 2;
        const ImVec2 tip{east ? max.x : min.x, south ? max.y : min.y}, centre{tip.x + (east ? -r : r), tip.y + (south ? -r : r)};
        for (int i = 0; i < 6; ++i) {
            const auto on = [&](int step) { const float a = pi * 0.5f * step / 6.0f; return ImVec2{centre.x + (east ? r : -r) * std::cos(a), centre.y + (south ? r : -r) * std::sin(a)}; };
            list->AddTriangleFilled(tip, on(i), on(i + 1), IM_COL32(10, 10, 14, 255));
        }
    }
    list->AddRect(min, max, current ? IM_COL32(255, 216, 128, 255) : IM_COL32(112, 90, 46, 200), r, 0, (current ? 3.0f : 1.6f) * s);
    return width <= room + 1.0f;
}
}
