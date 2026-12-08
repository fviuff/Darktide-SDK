#include "stingray/unit/wrap_deform.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace dtglb::stingray::unit {
namespace {

#include "stingray/unit/wrap_cages.inc"

struct Cage {
    std::uint32_t width;
    const float (*points)[3];
    const std::uint16_t (*triangles)[3];
    std::size_t triangle_count;
};

Cage cage_of(WrapCage cage) {
    switch (cage) {
        case WrapCage::Body: return {580, kBodyPoints, kBodyTriangles, std::size(kBodyTriangles)};
        case WrapCage::Head: return {428, kHeadPoints, kHeadTriangles, std::size(kHeadTriangles)};
        case WrapCage::OgrynHead: return {504, kOgrynHeadPoints, kOgrynHeadTriangles, std::size(kOgrynHeadTriangles)};
        default: return {0, nullptr, nullptr, 0};
    }
}

using V = std::array<double, 3>;
V sub(const V& a, const V& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
double dot(const V& a, const V& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// barycentric weights of the point of triangle abc closest to p (Ericson, Real-Time Collision Detection 5.1.5)
std::array<double, 3> closest_weights(const V& p, const V& a, const V& b, const V& c) {
    const V ab = sub(b, a), ac = sub(c, a), ap = sub(p, a);
    const double d1 = dot(ab, ap), d2 = dot(ac, ap);
    if (d1 <= 0 && d2 <= 0) return {1, 0, 0};
    const V bp = sub(p, b);
    const double d3 = dot(ab, bp), d4 = dot(ac, bp);
    if (d3 >= 0 && d4 <= d3) return {0, 1, 0};
    const double vc = d1 * d4 - d3 * d2;
    if (vc <= 0 && d1 >= 0 && d3 <= 0) { const double v = d1 / (d1 - d3); return {1 - v, v, 0}; }
    const V cp = sub(p, c);
    const double d5 = dot(ab, cp), d6 = dot(ac, cp);
    if (d6 >= 0 && d5 <= d6) return {0, 0, 1};
    const double vb = d5 * d2 - d1 * d6;
    if (vb <= 0 && d2 >= 0 && d6 <= 0) { const double w = d2 / (d2 - d6); return {1 - w, 0, w}; }
    const double va = d3 * d6 - d5 * d4;
    if (va <= 0 && (d4 - d3) >= 0 && (d5 - d6) >= 0) { const double w = (d4 - d3) / ((d4 - d3) + (d5 - d6)); return {0, 1 - w, w}; }
    const double denom = 1.0 / (va + vb + vc), v = vb * denom, w = vc * denom;
    return {1 - v - w, v, w};
}

std::uint16_t half(float value) {
    std::uint32_t bits;
    std::memcpy(&bits, &value, 4);
    const std::uint32_t sign = (bits >> 16) & 0x8000u;
    const int exponent = static_cast<int>((bits >> 23) & 0xff) - 127 + 15;
    std::uint32_t mantissa = bits & 0x7fffffu;
    if (exponent <= 0) return static_cast<std::uint16_t>(sign);  // texel coordinates are never that small
    // round to nearest even
    std::uint32_t result = (static_cast<std::uint32_t>(exponent) << 10) | (mantissa >> 13);
    const std::uint32_t rest = mantissa & 0x1fffu;
    if (rest > 0x1000u || (rest == 0x1000u && (result & 1u))) ++result;
    return static_cast<std::uint16_t>(sign | result);
}

}  // namespace

bool wrap_cage_from_name(const std::string& name, WrapCage& out) {
    if (name.empty() || name == "none") out = WrapCage::None;
    else if (name == "body") out = WrapCage::Body;
    else if (name == "head") out = WrapCage::Head;
    else if (name == "ogryn_head") out = WrapCage::OgrynHead;
    else return false;
    return true;
}

const char* wrap_input_prefix(WrapCage cage) {
    return cage == WrapCage::Body ? "body" : "headgear";
}

bool wrap_deform_stream(WrapCage cage, const std::vector<std::array<float, 3>>& positions,
                        std::vector<std::uint8_t>& out, std::string& error) {
    const Cage c = cage_of(cage);
    if (!c.width) { error = "no wrap deform cage"; return false; }
    // per triangle its corners and a bounding sphere, so most triangles are skipped per vertex
    struct Triangle { V a, b, c, centre; double radius; std::array<std::uint16_t, 3> texels; };
    std::vector<Triangle> triangles(c.triangle_count);
    for (std::size_t t = 0; t < c.triangle_count; ++t) {
        auto& tri = triangles[t];
        const auto point = [&](std::uint16_t i) { return V{c.points[i][0], c.points[i][1], c.points[i][2]}; };
        tri.texels = {c.triangles[t][0], c.triangles[t][1], c.triangles[t][2]};
        tri.a = point(tri.texels[0]); tri.b = point(tri.texels[1]); tri.c = point(tri.texels[2]);
        for (int k = 0; k < 3; ++k) tri.centre[k] = (tri.a[k] + tri.b[k] + tri.c[k]) / 3.0;
        tri.radius = std::sqrt(std::max({dot(sub(tri.a, tri.centre), sub(tri.a, tri.centre)),
                                         dot(sub(tri.b, tri.centre), sub(tri.b, tri.centre)),
                                         dot(sub(tri.c, tri.centre), sub(tri.c, tri.centre))}));
    }
    out.clear();
    out.reserve(positions.size() * 8);
    for (const auto& position : positions) {
        const V p{position[0], position[1], position[2]};
        double best = std::numeric_limits<double>::max();
        const Triangle* chosen = nullptr;
        std::array<double, 3> weights{};
        for (const auto& tri : triangles) {
            const V d = sub(p, tri.centre);
            const double reach = std::sqrt(dot(d, d)) - tri.radius;
            if (reach > 0 && reach * reach >= best) continue;
            const auto w = closest_weights(p, tri.a, tri.b, tri.c);
            V q;
            for (int k = 0; k < 3; ++k) q[k] = tri.a[k] * w[0] + tri.b[k] * w[1] + tri.c[k] * w[2];
            const V e = sub(p, q);
            const double distance = dot(e, e);
            if (distance < best) { best = distance; chosen = &tri; weights = w; }
        }
        if (!chosen) { error = "wrap deform: a vertex position is not finite"; return false; }
        for (int k = 0; k < 3; ++k) {
            const std::uint16_t h = half((chosen->texels[k] + 0.5f) / static_cast<float>(c.width));
            out.push_back(static_cast<std::uint8_t>(h & 0xff));
            out.push_back(static_cast<std::uint8_t>(h >> 8));
        }
        int second = static_cast<int>(std::lround(std::clamp(weights[1], 0.0, 1.0) * 255.0));
        int third = static_cast<int>(std::lround(std::clamp(weights[2], 0.0, 1.0) * 255.0));
        if (second + third > 255) third = 255 - second;
        out.push_back(static_cast<std::uint8_t>(third));
        out.push_back(static_cast<std::uint8_t>(second));
    }
    return true;
}

}
