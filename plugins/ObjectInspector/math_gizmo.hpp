#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace object_inspector {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDegToRad = kPi / 180.0;
constexpr double kRadToDeg = 180.0 / kPi;

struct Vec2 {
    float x{}, y{};
};

struct Vec3 {
    double x{}, y{}, z{};

    constexpr Vec3 operator+(const Vec3& r) const noexcept { return {x + r.x, y + r.y, z + r.z}; }
    constexpr Vec3 operator-(const Vec3& r) const noexcept { return {x - r.x, y - r.y, z - r.z}; }
    constexpr Vec3 operator-() const noexcept { return {-x, -y, -z}; }
    constexpr Vec3 operator*(double s) const noexcept { return {x * s, y * s, z * s}; }
    constexpr Vec3 operator/(double s) const noexcept { return {x / s, y / s, z / s}; }

    double Dot(const Vec3& r) const noexcept { return x * r.x + y * r.y + z * r.z; }
    Vec3 Cross(const Vec3& r) const noexcept {
        return {y * r.z - z * r.y, z * r.x - x * r.z, x * r.y - y * r.x};
    }
    double LengthSq() const noexcept { return x * x + y * y + z * z; }
    double Length() const noexcept { return std::sqrt(LengthSq()); }
    bool IsFinite() const noexcept {
        return std::isfinite(x) && std::isfinite(y) && std::isfinite(z);
    }
    Vec3 Normalized(const Vec3& fallback = {0.0, 0.0, 0.0}) const noexcept {
        const double len = Length();
        if (!(len > 1e-12) || !std::isfinite(len)) return fallback;
        return *this / len;
    }
    double Component(int axis) const noexcept {
        return axis == 0 ? x : (axis == 1 ? y : z);
    }
    void SetComponent(int axis, double v) noexcept {
        if (axis == 0) x = v;
        else if (axis == 1) y = v;
        else z = v;
    }
};

// Unity left-handed quaternion stored as (w, x, y, z) internally.
struct Quat {
    double w{1.0}, x{0.0}, y{0.0}, z{0.0};

    static constexpr Quat Identity() noexcept { return {1.0, 0.0, 0.0, 0.0}; }

    bool IsFinite() const noexcept {
        return std::isfinite(w) && std::isfinite(x) && std::isfinite(y) && std::isfinite(z);
    }
    Quat Normalized() const noexcept {
        const double n = std::sqrt(w * w + x * x + y * y + z * z);
        if (!(n > 1e-12) || !std::isfinite(n)) return Identity();
        return {w / n, x / n, y / n, z / n};
    }
    Quat Inverse() const noexcept {
        const double n2 = w * w + x * x + y * y + z * z;
        if (!(n2 > 1e-12)) return Identity();
        return {w / n2, -x / n2, -y / n2, -z / n2};
    }
    Quat operator*(const Quat& r) const noexcept {
        return {
            w * r.w - x * r.x - y * r.y - z * r.z,
            w * r.x + x * r.w + y * r.z - z * r.y,
            w * r.y - x * r.z + y * r.w + z * r.x,
            w * r.z + x * r.y - y * r.x + z * r.w
        };
    }
    Vec3 Rotate(const Vec3& v) const noexcept {
        const Vec3 qv{x, y, z};
        const Vec3 t = qv.Cross(v) * 2.0;
        return v + t * w + qv.Cross(t);
    }

    static Quat FromAxisAngle(const Vec3& axis, double radians) noexcept {
        const Vec3 u = axis.Normalized();
        if (u.LengthSq() < 0.5 || !std::isfinite(radians)) return Identity();
        const double half = radians * 0.5;
        const double s = std::sin(half);
        return Quat{std::cos(half), u.x * s, u.y * s, u.z * s}.Normalized();
    }

    // Unity Euler convention: extrinsic Z then X then Y (q = qY * qX * qZ).
    static Quat FromUnityEuler(const Vec3& deg) noexcept {
        const Quat qx = FromAxisAngle({1.0, 0.0, 0.0}, deg.x * kDegToRad);
        const Quat qy = FromAxisAngle({0.0, 1.0, 0.0}, deg.y * kDegToRad);
        const Quat qz = FromAxisAngle({0.0, 0.0, 1.0}, deg.z * kDegToRad);
        return (qy * qx * qz).Normalized();
    }

    Vec3 ToUnityEuler() const noexcept {
        const Quat q = Normalized();
        // Rotation matrix elements for Y * X * Z intrinsic (Unity Quaternion.eulerAngles)
        const double m00 = 1.0 - 2.0 * (q.y * q.y + q.z * q.z);
        const double m02 = 2.0 * (q.x * q.z + q.y * q.w);
        const double m10 = 2.0 * (q.x * q.y + q.z * q.w);
        const double m11 = 1.0 - 2.0 * (q.x * q.x + q.z * q.z);
        const double m12 = 2.0 * (q.y * q.z - q.x * q.w);
        const double m20 = 2.0 * (q.x * q.z - q.y * q.w);
        const double m22 = 1.0 - 2.0 * (q.x * q.x + q.y * q.y);

        double rx{}, ry{}, rz{};
        const double sp = std::clamp(-m12, -1.0, 1.0);
        rx = std::asin(sp);
        if (std::fabs(sp) < 0.999999) {
            ry = std::atan2(m02, m22);
            rz = std::atan2(m10, m11);
        } else {
            ry = std::atan2(-m20, m00);
            rz = 0.0;
        }
        auto wrap360 = [](double d) {
            d = std::fmod(d, 360.0);
            if (d < 0.0) d += 360.0;
            if (std::fabs(d - 360.0) < 1e-4) d = 0.0;
            return d;
        };
        return {wrap360(rx * kRadToDeg), wrap360(ry * kRadToDeg), wrap360(rz * kRadToDeg)};
    }
};

// Row-major 4x4 matrix matching Cabbird/BetterPose CameraProjection convention.
struct Mat4 {
    float m[16]{
        1.f, 0.f, 0.f, 0.f,
        0.f, 1.f, 0.f, 0.f,
        0.f, 0.f, 1.f, 0.f,
        0.f, 0.f, 0.f, 1.f
    };

    float& At(int r, int c) noexcept { return m[r * 4 + c]; }
    float At(int r, int c) const noexcept { return m[r * 4 + c]; }

    bool IsFinite() const noexcept {
        for (float v : m) if (!std::isfinite(v)) return false;
        return true;
    }

    // Unity Matrix4x4 is column-major (m00, m10, m20, m30, m01, ...).
    static Mat4 FromUnityColumnMajor(const float src[16]) noexcept {
        Mat4 out;
        for (int c = 0; c < 4; ++c) {
            for (int r = 0; r < 4; ++r) {
                out.At(r, c) = src[c * 4 + r];
            }
        }
        return out;
    }

    static Mat4 Multiply(const Mat4& a, const Mat4& b) noexcept {
        Mat4 out{};
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) {
                double sum = 0.0;
                for (int k = 0; k < 4; ++k) {
                    sum += static_cast<double>(a.At(r, k)) * static_cast<double>(b.At(k, c));
                }
                out.At(r, c) = static_cast<float>(sum);
            }
        }
        return out;
    }

    Vec3 TransformPoint(const Vec3& p) const noexcept {
        return {
            static_cast<double>(m[0]) * p.x + static_cast<double>(m[1]) * p.y + static_cast<double>(m[2]) * p.z + static_cast<double>(m[3]),
            static_cast<double>(m[4]) * p.x + static_cast<double>(m[5]) * p.y + static_cast<double>(m[6]) * p.z + static_cast<double>(m[7]),
            static_cast<double>(m[8]) * p.x + static_cast<double>(m[9]) * p.y + static_cast<double>(m[10]) * p.z + static_cast<double>(m[11])
        };
    }

    Vec3 TransformVector(const Vec3& v) const noexcept {
        return {
            static_cast<double>(m[0]) * v.x + static_cast<double>(m[1]) * v.y + static_cast<double>(m[2]) * v.z,
            static_cast<double>(m[4]) * v.x + static_cast<double>(m[5]) * v.y + static_cast<double>(m[6]) * v.z,
            static_cast<double>(m[8]) * v.x + static_cast<double>(m[9]) * v.y + static_cast<double>(m[10]) * v.z
        };
    }

    bool Inverse(Mat4& out) const noexcept {
        double a[4][8]{};
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) {
                a[r][c] = static_cast<double>(At(r, c));
                a[r][c + 4] = (r == c) ? 1.0 : 0.0;
            }
        }
        for (int col = 0; col < 4; ++col) {
            int pivot = col;
            double best = std::fabs(a[col][col]);
            for (int r = col + 1; r < 4; ++r) {
                const double v = std::fabs(a[r][col]);
                if (v > best) { best = v; pivot = r; }
            }
            if (!(best > 1e-12) || !std::isfinite(best)) return false;
            if (pivot != col) {
                for (int c = 0; c < 8; ++c) std::swap(a[col][c], a[pivot][c]);
            }
            const double invPivot = 1.0 / a[col][col];
            for (int c = 0; c < 8; ++c) a[col][c] *= invPivot;
            for (int r = 0; r < 4; ++r) {
                if (r == col) continue;
                const double f = a[r][col];
                if (std::fabs(f) <= 1e-15) continue;
                for (int c = 0; c < 8; ++c) a[r][c] -= f * a[col][c];
            }
        }
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) {
                if (!std::isfinite(a[r][c + 4])) return false;
                out.At(r, c) = static_cast<float>(a[r][c + 4]);
            }
        }
        return true;
    }
};

struct CameraProjection {
    Mat4 viewProjection{};
    Vec3 cameraPos{};
    Quat cameraRot{Quat::Identity()};
    float viewportW{};
    float viewportH{};
    float verticalFovDeg{50.f};
    bool valid{};

    Vec3 Forward() const noexcept { return cameraRot.Rotate({0.0, 0.0, 1.0}).Normalized({0.0, 0.0, 1.0}); }
    Vec3 Right() const noexcept { return cameraRot.Rotate({1.0, 0.0, 0.0}).Normalized({1.0, 0.0, 0.0}); }
    Vec3 Up() const noexcept { return cameraRot.Rotate({0.0, 1.0, 0.0}).Normalized({0.0, 1.0, 0.0}); }

    bool WorldToScreen(const Vec3& world, Vec2& outScreen, double* outDepth = nullptr) const noexcept {
        if (!valid || !(viewportW > 1.f) || !(viewportH > 1.f)) return false;
        const auto& vp = viewProjection.m;
        const double x = static_cast<double>(vp[0]) * world.x + static_cast<double>(vp[1]) * world.y +
                         static_cast<double>(vp[2]) * world.z + static_cast<double>(vp[3]);
        const double y = static_cast<double>(vp[4]) * world.x + static_cast<double>(vp[5]) * world.y +
                         static_cast<double>(vp[6]) * world.z + static_cast<double>(vp[7]);
        const double w = static_cast<double>(vp[12]) * world.x + static_cast<double>(vp[13]) * world.y +
                         static_cast<double>(vp[14]) * world.z + static_cast<double>(vp[15]);
        if (!(w > 1e-6)) return false;
        const double sx = (x / w * 0.5 + 0.5) * static_cast<double>(viewportW);
        const double sy = (0.5 - y / w * 0.5) * static_cast<double>(viewportH);
        if (!std::isfinite(sx) || !std::isfinite(sy)) return false;
        outScreen = {static_cast<float>(sx), static_cast<float>(sy)};
        if (outDepth) *outDepth = w;
        return true;
    }

    bool ScreenToWorldRay(float screenX, float screenY, Vec3& outOrigin, Vec3& outDir) const noexcept {
        if (!valid || !(viewportW > 1.f) || !(viewportH > 1.f)) return false;
        Mat4 invVp{};
        if (!viewProjection.Inverse(invVp)) return false;
        const double ndcX = (static_cast<double>(screenX) / static_cast<double>(viewportW)) * 2.0 - 1.0;
        const double ndcY = 1.0 - (static_cast<double>(screenY) / static_cast<double>(viewportH)) * 2.0;

        auto unproject = [&](double ndcZ, Vec3& pt) -> bool {
            const auto& im = invVp.m;
            const double rx = static_cast<double>(im[0]) * ndcX + static_cast<double>(im[1]) * ndcY +
                              static_cast<double>(im[2]) * ndcZ + static_cast<double>(im[3]);
            const double ry = static_cast<double>(im[4]) * ndcX + static_cast<double>(im[5]) * ndcY +
                              static_cast<double>(im[6]) * ndcZ + static_cast<double>(im[7]);
            const double rz = static_cast<double>(im[8]) * ndcX + static_cast<double>(im[9]) * ndcY +
                              static_cast<double>(im[10]) * ndcZ + static_cast<double>(im[11]);
            const double rw = static_cast<double>(im[12]) * ndcX + static_cast<double>(im[13]) * ndcY +
                              static_cast<double>(im[14]) * ndcZ + static_cast<double>(im[15]);
            if (!(std::fabs(rw) > 1e-12)) return false;
            pt = {rx / rw, ry / rw, rz / rw};
            return pt.IsFinite();
        };

        Vec3 pNear{}, pFar{};
        if (!unproject(-0.5, pNear) || !unproject(0.5, pFar)) return false;
        Vec3 dir = (pFar - pNear).Normalized();
        if (dir.LengthSq() < 0.5) return false;
        if (dir.Dot(Forward()) < 0.0) dir = -dir;
        outOrigin = cameraPos;
        outDir = dir;
        return true;
    }
};

struct Aabb {
    Vec3 center{};
    Vec3 extents{};

    bool IsValid() const noexcept {
        return center.IsFinite() && extents.IsFinite() &&
               extents.x >= 0.0 && extents.y >= 0.0 && extents.z >= 0.0 &&
               (extents.x + extents.y + extents.z) > 1e-5;
    }
    double Volume() const noexcept {
        return 8.0 * std::max(extents.x, 1e-3) * std::max(extents.y, 1e-3) * std::max(extents.z, 1e-3);
    }
    std::array<Vec3, 8> Corners() const noexcept {
        std::array<Vec3, 8> out{};
        for (int i = 0; i < 8; ++i) {
            out[static_cast<size_t>(i)] = {
                center.x + ((i & 1) ? extents.x : -extents.x),
                center.y + ((i & 2) ? extents.y : -extents.y),
                center.z + ((i & 4) ? extents.z : -extents.z)
            };
        }
        return out;
    }
};

struct RayHit {
    bool hit{};
    bool startedInside{};
    double tEnter{};
    double tExit{};
};

// Exact slab intersection of a ray (origin + dir * t, t >= 0) against an axis-aligned box.
inline RayHit IntersectRayAabb(const Vec3& origin, const Vec3& dir,
                               const Vec3& boxCenter, const Vec3& boxExtents,
                               double maxDist = 2000.0) noexcept {
    RayHit res{};
    double tMin = -std::numeric_limits<double>::infinity();
    double tMax = std::numeric_limits<double>::infinity();

    for (int axis = 0; axis < 3; ++axis) {
        const double o = origin.Component(axis);
        const double d = dir.Component(axis);
        const double bMin = boxCenter.Component(axis) - boxExtents.Component(axis);
        const double bMax = boxCenter.Component(axis) + boxExtents.Component(axis);
        if (std::fabs(d) < 1e-12) {
            if (o < bMin || o > bMax) return res;
        } else {
            double t1 = (bMin - o) / d;
            double t2 = (bMax - o) / d;
            if (t1 > t2) std::swap(t1, t2);
            tMin = std::max(tMin, t1);
            tMax = std::min(tMax, t2);
            if (tMin > tMax) return res;
        }
    }
    if (tMax < 0.0 || tMin > maxDist) return res;
    res.hit = true;
    res.startedInside = (tMin < 0.0);
    res.tEnter = std::max(0.0, tMin);
    res.tExit = tMax;
    return res;
}

// Refined ray-vs-OBB test by transforming the world ray into local space via worldToLocal.
// Note: worldToLocal may include scale, so t along the local ray matches world t because
// localRay(t) = W2L * (origin + t * dir) = W2L*origin + t * (W2L*dir) (no re-normalization!).
inline RayHit IntersectRayObb(const Vec3& worldOrigin, const Vec3& worldDir,
                              const Mat4& worldToLocal,
                              const Vec3& localCenter, const Vec3& localExtents,
                              double maxDist = 2000.0) noexcept {
    const Vec3 localOrigin = worldToLocal.TransformPoint(worldOrigin);
    const Vec3 localDir = worldToLocal.TransformVector(worldDir);
    if (!localOrigin.IsFinite() || !localDir.IsFinite() || localDir.LengthSq() < 1e-16) return {};
    return IntersectRayAabb(localOrigin, localDir, localCenter, localExtents, maxDist);
}

// ---------- CreativeMode-style 3D Transform Gizmo ----------

constexpr int kGizmoAxisNone = -1;
constexpr int kGizmoAxisX = 0;
constexpr int kGizmoAxisY = 1;
constexpr int kGizmoAxisZ = 2;
constexpr int kGizmoAxisUniform = 3;

constexpr int kGizmoRingSegments = 48;
constexpr float kGizmoMoveScreenLenPx = 112.f;
constexpr float kGizmoRotateScreenRadPx = 82.f;
constexpr float kGizmoScaleScreenLenPx = 152.f;
constexpr float kGizmoHitThresholdPx = 14.0f;

inline constexpr std::array<std::array<unsigned, 2>, 12> kBoxEdges{{
    {0, 1}, {2, 3}, {4, 5}, {6, 7},
    {0, 2}, {1, 3}, {4, 6}, {5, 7},
    {0, 4}, {1, 5}, {2, 6}, {3, 7}
}};

enum class GizmoMode : int {
    Move = 0,
    Rotate = 1,
    Scale = 2
};

struct TransformPose {
    Vec3 position{};
    Quat rotation{Quat::Identity()};
    Vec3 scale{1.0, 1.0, 1.0};
};

struct ProjectedBox {
    std::array<Vec2, 8> pts{};
    std::array<bool, 8> vis{};
    bool anyVisible{};
};

inline ProjectedBox ProjectWorldBox(const CameraProjection& cam, const std::array<Vec3, 8>& corners) noexcept {
    ProjectedBox out{};
    for (size_t i = 0; i < 8; ++i) {
        out.vis[i] = cam.WorldToScreen(corners[i], out.pts[i]);
        out.anyVisible = out.anyVisible || out.vis[i];
    }
    return out;
}

inline Vec3 GizmoUnitAxis(int axis) noexcept {
    if (axis == kGizmoAxisX) return {1.0, 0.0, 0.0};
    if (axis == kGizmoAxisY) return {0.0, 1.0, 0.0};
    if (axis == kGizmoAxisZ) return {0.0, 0.0, 1.0};
    return {0.0, 0.0, 0.0};
}

inline double ComputeGizmoWorldLength(const CameraProjection& cam, const Vec3& origin,
                                      float desiredPx) noexcept {
    Vec2 o2{};
    if (!cam.WorldToScreen(origin, o2)) return 0.5;
    const double probe = 0.2;
    double pxPerMeter = 0.0;
    Vec2 p2{};
    if (cam.WorldToScreen(origin + cam.Right() * probe, p2)) {
        const double d = std::hypot(static_cast<double>(p2.x - o2.x), static_cast<double>(p2.y - o2.y));
        if (d > 1e-3) pxPerMeter = d / probe;
    }
    if (pxPerMeter <= 1e-3 && cam.WorldToScreen(origin + cam.Up() * probe, p2)) {
        const double d = std::hypot(static_cast<double>(p2.x - o2.x), static_cast<double>(p2.y - o2.y));
        if (d > 1e-3) pxPerMeter = d / probe;
    }
    if (pxPerMeter <= 1e-3) return 0.5;
    return std::clamp(static_cast<double>(desiredPx) / pxPerMeter, 0.05, 50.0);
}

inline double PointToSegmentClosest(Vec2 p, Vec2 a, Vec2 b, Vec2& outClosest) noexcept {
    const double abx = static_cast<double>(b.x - a.x);
    const double aby = static_cast<double>(b.y - a.y);
    const double lenSq = abx * abx + aby * aby;
    if (lenSq <= 1e-9) {
        outClosest = a;
        const double dx = static_cast<double>(p.x - a.x);
        const double dy = static_cast<double>(p.y - a.y);
        return dx * dx + dy * dy;
    }
    const double t = std::clamp(
        ((static_cast<double>(p.x - a.x) * abx + static_cast<double>(p.y - a.y) * aby) / lenSq),
        0.0, 1.0);
    const double cx = static_cast<double>(a.x) + t * abx;
    const double cy = static_cast<double>(a.y) + t * aby;
    outClosest = {static_cast<float>(cx), static_cast<float>(cy)};
    const double dx = static_cast<double>(p.x) - cx;
    const double dy = static_cast<double>(p.y) - cy;
    return dx * dx + dy * dy;
}

inline void BuildRingBasis(const Quat& orientation, int axis,
                           Vec3& outAxisWorld, Vec3& outU, Vec3& outV) noexcept {
    const Vec3 lx = orientation.Rotate({1.0, 0.0, 0.0}).Normalized({1.0, 0.0, 0.0});
    const Vec3 ly = orientation.Rotate({0.0, 1.0, 0.0}).Normalized({0.0, 1.0, 0.0});
    const Vec3 lz = orientation.Rotate({0.0, 0.0, 1.0}).Normalized({0.0, 0.0, 1.0});
    if (axis == kGizmoAxisX) {
        outAxisWorld = lx; outU = ly; outV = lz;
    } else if (axis == kGizmoAxisY) {
        outAxisWorld = ly; outU = lz; outV = lx;
    } else {
        outAxisWorld = lz; outU = lx; outV = ly;
    }
}

struct GizmoRingSeg {
    Vec2 a{}, b{};
    bool frontFacing{true};
};

struct GizmoArrowGeo {
    Vec2 base{}, tip{};
    Vec3 axisWorld{};
    double worldLen{};
    bool visible{};
};

struct GizmoFrame {
    Vec3 anchor{};
    Vec2 originScreen{};
    bool visible{};
    bool showMove{};
    bool showRotate{};
    bool showScale{};
    bool localSpace{};
    Quat moveRot{Quat::Identity()};
    Quat rotRot{Quat::Identity()};
    Quat scaleRot{Quat::Identity()};
    std::array<GizmoArrowGeo, 3> moveArrows{};
    std::array<GizmoArrowGeo, 3> scaleArrows{};
    double rotateWorldRadius{};
    std::array<std::vector<GizmoRingSeg>, 3> rotateRings{};
    ProjectedBox boundsBox{};
    bool hasBoundsBox{};
};

inline GizmoFrame BuildGizmoFrame(const CameraProjection& cam, const TransformPose& pose,
                                  const Vec3& anchor, bool showMove, bool showRotate, bool showScale,
                                  bool localSpace, const std::array<Vec3, 8>* boundsCorners = nullptr) {
    GizmoFrame g{};
    g.anchor = anchor;
    g.showMove = showMove;
    g.showRotate = showRotate;
    g.showScale = showScale;
    g.localSpace = localSpace;

    if (boundsCorners) {
        g.boundsBox = ProjectWorldBox(cam, *boundsCorners);
        g.hasBoundsBox = g.boundsBox.anyVisible;
    }

    if (!cam.WorldToScreen(anchor, g.originScreen)) return g;
    g.visible = true;

    g.moveRot = localSpace ? pose.rotation : Quat::Identity();
    g.rotRot = localSpace ? pose.rotation : Quat::Identity();
    g.scaleRot = pose.rotation; // Scale is always along local axes in Unity

    if (showMove) {
        const double worldLen = ComputeGizmoWorldLength(cam, anchor, kGizmoMoveScreenLenPx);
        for (int axis = 0; axis < 3; ++axis) {
            auto& arr = g.moveArrows[static_cast<size_t>(axis)];
            arr.base = g.originScreen;
            arr.worldLen = worldLen;
            arr.axisWorld = g.moveRot.Rotate(GizmoUnitAxis(axis)).Normalized();
            arr.visible = cam.WorldToScreen(anchor + arr.axisWorld * worldLen, arr.tip);
        }
    }

    if (showScale) {
        const double worldLen = ComputeGizmoWorldLength(cam, anchor, kGizmoScaleScreenLenPx);
        for (int axis = 0; axis < 3; ++axis) {
            auto& arr = g.scaleArrows[static_cast<size_t>(axis)];
            arr.base = g.originScreen;
            arr.worldLen = worldLen;
            arr.axisWorld = g.scaleRot.Rotate(GizmoUnitAxis(axis)).Normalized();
            arr.visible = cam.WorldToScreen(anchor + arr.axisWorld * worldLen, arr.tip);
        }
    }

    if (showRotate) {
        g.rotateWorldRadius = ComputeGizmoWorldLength(cam, anchor, kGizmoRotateScreenRadPx);
        const Vec3 toCam = (cam.cameraPos - anchor).Normalized();
        for (int axis = 0; axis < 3; ++axis) {
            auto& segs = g.rotateRings[static_cast<size_t>(axis)];
            segs.reserve(kGizmoRingSegments);
            Vec3 axisW{}, u{}, v{};
            BuildRingBasis(g.rotRot, axis, axisW, u, v);
            std::array<Vec2, kGizmoRingSegments + 1> pts{};
            std::array<bool, kGizmoRingSegments + 1> ok{};
            std::array<bool, kGizmoRingSegments + 1> front{};
            for (int i = 0; i <= kGizmoRingSegments; ++i) {
                const double ang = (2.0 * kPi * static_cast<double>(i)) / static_cast<double>(kGizmoRingSegments);
                const Vec3 radial = u * std::cos(ang) + v * std::sin(ang);
                ok[static_cast<size_t>(i)] = cam.WorldToScreen(anchor + radial * g.rotateWorldRadius, pts[static_cast<size_t>(i)]);
                front[static_cast<size_t>(i)] = radial.Dot(toCam) >= -1e-6;
            }
            for (int i = 0; i < kGizmoRingSegments; ++i) {
                if (!ok[static_cast<size_t>(i)] || !ok[static_cast<size_t>(i + 1)]) continue;
                segs.push_back({
                    pts[static_cast<size_t>(i)],
                    pts[static_cast<size_t>(i + 1)],
                    front[static_cast<size_t>(i)] || front[static_cast<size_t>(i + 1)]
                });
            }
        }
    }
    return g;
}

struct GizmoPick {
    bool hit{};
    GizmoMode mode{GizmoMode::Move};
    int axis{kGizmoAxisNone};
    Vec3 axisWorld{};
    Vec2 grabScreen{};
    Vec2 tangent2D{1.f, 0.f};
    double openness{0.0};
    double pxPerMeter{100.0};
    double distPx{1e9};
};

// Matches CreativeMode priority: Scale tips/center/corners -> Move arrows -> Rotate rings.
inline GizmoPick PickGizmoHandle(const CameraProjection& cam, const GizmoFrame& g, Vec2 mouse) noexcept {
    GizmoPick best{};
    if (!g.visible) return best;

    const double threshSq = static_cast<double>(kGizmoHitThresholdPx) * static_cast<double>(kGizmoHitThresholdPx);

    // 1. Scale handles (center cube, axis tip cubes, scale shaft, or bounding box corners when Scale is shown)
    if (g.showScale) {
        const double centerD = std::hypot(mouse.x - g.originScreen.x, mouse.y - g.originScreen.y);
        if (centerD < 16.0) {
            best.hit = true;
            best.mode = GizmoMode::Scale;
            best.axis = kGizmoAxisUniform;
            best.grabScreen = g.originScreen;
            best.distPx = centerD;
            return best;
        }
        if (g.hasBoundsBox) {
            for (size_t i = 0; i < 8; ++i) {
                if (!g.boundsBox.vis[i]) continue;
                const double d = std::hypot(mouse.x - g.boundsBox.pts[i].x, mouse.y - g.boundsBox.pts[i].y);
                if (d < 13.0) {
                    best.hit = true;
                    best.mode = GizmoMode::Scale;
                    best.axis = kGizmoAxisUniform;
                    best.grabScreen = g.boundsBox.pts[i];
                    best.distPx = d;
                    return best;
                }
            }
        }
        const double scaleShaftStart = g.showMove ? 0.72 : 0.14;
        for (int axis = 0; axis < 3; ++axis) {
            const auto& arr = g.scaleArrows[static_cast<size_t>(axis)];
            if (!arr.visible) continue;
            const double ax = static_cast<double>(arr.tip.x - arr.base.x);
            const double ay = static_cast<double>(arr.tip.y - arr.base.y);
            const double segLen = std::hypot(ax, ay);
            if (segLen < 12.0) continue;
            const double tipD = std::hypot(mouse.x - arr.tip.x, mouse.y - arr.tip.y);
            if (tipD < 17.0 && tipD < best.distPx) {
                best.hit = true;
                best.mode = GizmoMode::Scale;
                best.axis = axis;
                best.axisWorld = arr.axisWorld;
                best.grabScreen = arr.tip;
                best.tangent2D = {static_cast<float>(ax / segLen), static_cast<float>(ay / segLen)};
                best.pxPerMeter = segLen; // normalized to full handle length = 1x scale travel
                best.distPx = tipD;
            }
            const Vec2 shaftStart{
                static_cast<float>(static_cast<double>(arr.base.x) + ax * scaleShaftStart),
                static_cast<float>(static_cast<double>(arr.base.y) + ay * scaleShaftStart)
            };
            Vec2 closest{};
            const double dSq = PointToSegmentClosest(mouse, shaftStart, arr.tip, closest);
            const double d = std::sqrt(dSq);
            if (dSq <= threshSq && d < best.distPx) {
                best.hit = true;
                best.mode = GizmoMode::Scale;
                best.axis = axis;
                best.axisWorld = arr.axisWorld;
                best.grabScreen = closest;
                best.tangent2D = {static_cast<float>(ax / segLen), static_cast<float>(ay / segLen)};
                best.pxPerMeter = segLen;
                best.distPx = d;
            }
        }
        if (best.hit) return best;
    }

    // 2. Move arrows (outer 80% of shaft so center doesn't clash with Scale center cube)
    if (g.showMove) {
        const double innerRatio = g.showScale ? 0.22 : 0.10;
        for (int axis = 0; axis < 3; ++axis) {
            const auto& arr = g.moveArrows[static_cast<size_t>(axis)];
            if (!arr.visible || !(arr.worldLen > 1e-6)) continue;
            const double ax = static_cast<double>(arr.tip.x - arr.base.x);
            const double ay = static_cast<double>(arr.tip.y - arr.base.y);
            const double segLen = std::hypot(ax, ay);
            if (segLen < 12.0) continue;
            const Vec2 start{
                static_cast<float>(static_cast<double>(arr.base.x) + ax * innerRatio),
                static_cast<float>(static_cast<double>(arr.base.y) + ay * innerRatio)
            };
            Vec2 closest{};
            const double dSq = PointToSegmentClosest(mouse, start, arr.tip, closest);
            if (dSq <= threshSq && std::sqrt(dSq) < best.distPx) {
                best.hit = true;
                best.mode = GizmoMode::Move;
                best.axis = axis;
                best.axisWorld = arr.axisWorld;
                best.grabScreen = closest;
                best.tangent2D = {static_cast<float>(ax / segLen), static_cast<float>(ay / segLen)};
                best.pxPerMeter = segLen / arr.worldLen;
                best.distPx = std::sqrt(dSq);
            }
        }
        if (best.hit) return best;
    }

    // 3. Rotate rings (front-facing segments only)
    if (g.showRotate && g.rotateWorldRadius > 1e-6) {
        const Vec3 toCam = (cam.cameraPos - g.anchor).Normalized();
        for (int axis = 0; axis < 3; ++axis) {
            Vec3 axisW{}, u{}, v{};
            BuildRingBasis(g.rotRot, axis, axisW, u, v);
            const double openness = std::fabs(axisW.Dot(toCam));
            Vec2 prev{};
            Vec3 prevWorld{};
            bool prevOk = false, prevFront = false;
            for (int i = 0; i <= kGizmoRingSegments; ++i) {
                const double ang = (2.0 * kPi * static_cast<double>(i)) / static_cast<double>(kGizmoRingSegments);
                const Vec3 radial = u * std::cos(ang) + v * std::sin(ang);
                const Vec3 wp = g.anchor + radial * g.rotateWorldRadius;
                Vec2 sp{};
                const bool curOk = cam.WorldToScreen(wp, sp);
                const bool curFront = radial.Dot(toCam) >= -1e-6;
                if (prevOk && curOk && (prevFront || curFront)) {
                    Vec2 closest{};
                    const double dSq = PointToSegmentClosest(mouse, prev, sp, closest);
                    if (dSq <= threshSq && std::sqrt(dSq) < best.distPx) {
                        const double segDx = static_cast<double>(sp.x - prev.x);
                        const double segDy = static_cast<double>(sp.y - prev.y);
                        const double segLenSq = segDx * segDx + segDy * segDy;
                        double t = 0.5;
                        if (segLenSq > 1e-9) {
                            t = std::clamp(
                                ((static_cast<double>(closest.x - prev.x) * segDx +
                                  static_cast<double>(closest.y - prev.y) * segDy) / segLenSq),
                                0.0, 1.0);
                        }
                        const Vec3 hitWorld = prevWorld + (wp - prevWorld) * t;
                        const Vec3 hitRadial = (hitWorld - g.anchor).Normalized(radial);
                        const Vec3 turnedWorld = g.anchor + Quat::FromAxisAngle(axisW, 0.05).Rotate(hitRadial) * g.rotateWorldRadius;
                        best.hit = true;
                        best.mode = GizmoMode::Rotate;
                        best.axis = axis;
                        best.axisWorld = axisW;
                        best.grabScreen = closest;
                        best.openness = openness;
                        best.distPx = std::sqrt(dSq);
                        Vec2 gProj{}, tProj{};
                        if (cam.WorldToScreen(hitWorld, gProj) && cam.WorldToScreen(turnedWorld, tProj)) {
                            const double tx = static_cast<double>(tProj.x - gProj.x);
                            const double ty = static_cast<double>(tProj.y - gProj.y);
                            const double tl = std::hypot(tx, ty);
                            if (tl > 1e-4) {
                                best.tangent2D = {static_cast<float>(tx / tl), static_cast<float>(ty / tl)};
                            }
                        }
                    }
                }
                prev = sp; prevWorld = wp; prevOk = curOk; prevFront = curFront;
            }
        }
    }
    return best;
}

struct GizmoDragState {
    bool active{};
    uint64_t targetObjId{0};
    GizmoMode mode{GizmoMode::Move};
    int axis{kGizmoAxisNone};
    TransformPose startPose{};
    Vec3 startAnchor{};
    Vec3 axisWorld{};
    Vec2 originScreen{};
    Vec2 startMouse{};
    Vec2 tangent2D{1.f, 0.f};
    double pxPerMeter{100.0};
    double openness{0.0};
    double sweepSign{1.0};
    bool sweepReady{};
    double sweepLast{};
    double sweepAccum{};
    double lastDelta{};
    TransformPose currentPose{};

    void Begin(uint64_t objId, const GizmoPick& pick, const GizmoFrame& frame, const TransformPose& pose, Vec2 mouse) noexcept {
        active = true;
        targetObjId = objId;
        mode = pick.mode;
        axis = pick.axis;
        startPose = pose;
        currentPose = pose;
        startAnchor = frame.anchor;
        axisWorld = pick.axisWorld;
        originScreen = frame.originScreen;
        startMouse = mouse;
        tangent2D = pick.tangent2D;
        pxPerMeter = std::max(pick.pxPerMeter, 1.0);
        openness = pick.openness;
        lastDelta = (mode == GizmoMode::Scale) ? 1.0 : 0.0;

        const double rx = static_cast<double>(pick.grabScreen.x - originScreen.x);
        const double ry = static_cast<double>(pick.grabScreen.y - originScreen.y);
        const double cross = rx * static_cast<double>(tangent2D.y) - ry * static_cast<double>(tangent2D.x);
        sweepSign = (cross >= 0.0) ? 1.0 : -1.0;

        const double dx = static_cast<double>(mouse.x - originScreen.x);
        const double dy = static_cast<double>(mouse.y - originScreen.y);
        sweepReady = (dx * dx + dy * dy) > 16.0;
        sweepLast = sweepReady ? std::atan2(dy, dx) : 0.0;
        sweepAccum = 0.0;
    }

    TransformPose Update(Vec2 mouse, bool fine, bool snap, double gridStep, double angleStepDeg) noexcept {
        if (!active) return currentPose;
        const double factor = fine ? 0.1 : 1.0;
        TransformPose pose = startPose;

        if (mode == GizmoMode::Move) {
            const double dx = static_cast<double>(mouse.x - startMouse.x);
            const double dy = static_cast<double>(mouse.y - startMouse.y);
            const double projPx = dx * static_cast<double>(tangent2D.x) + dy * static_cast<double>(tangent2D.y);
            double meters = (projPx / pxPerMeter) * factor;
            if (snap && gridStep > 1e-4) {
                meters = std::round(meters / gridStep) * gridStep;
            }
            pose.position = startPose.position + axisWorld * meters;
            lastDelta = meters;
        } else if (mode == GizmoMode::Rotate) {
            const double dx = static_cast<double>(mouse.x - originScreen.x);
            const double dy = static_cast<double>(mouse.y - originScreen.y);
            if (dx * dx + dy * dy > 16.0) {
                const double raw = std::atan2(dy, dx);
                if (!sweepReady) {
                    sweepReady = true;
                    sweepLast = raw;
                } else {
                    sweepAccum += std::remainder(raw - sweepLast, 2.0 * kPi);
                    sweepLast = raw;
                }
            }
            const double around = sweepAccum * sweepSign;
            const double mx = static_cast<double>(mouse.x - startMouse.x);
            const double my = static_cast<double>(mouse.y - startMouse.y);
            const double along = (mx * static_cast<double>(tangent2D.x) + my * static_cast<double>(tangent2D.y)) /
                                 static_cast<double>(kGizmoRotateScreenRadPx);
            const double w = std::clamp((openness - 0.25) / 0.5, 0.0, 1.0);
            double radians = (around * w + along * (1.0 - w)) * factor;
            if (snap && angleStepDeg > 1e-3) {
                const double stepRad = angleStepDeg * kDegToRad;
                radians = std::round(radians / stepRad) * stepRad;
            }
            const Quat dq = Quat::FromAxisAngle(axisWorld, radians);
            pose.rotation = (dq * startPose.rotation).Normalized();
            // Rotate position around bounds anchor if pivot != anchor
            pose.position = startAnchor + dq.Rotate(startPose.position - startAnchor);
            lastDelta = radians * kRadToDeg;
        } else {
            double travel = 0.0;
            if (axis == kGizmoAxisUniform) {
                const double sx = static_cast<double>(startMouse.x - originScreen.x);
                const double sy = static_cast<double>(startMouse.y - originScreen.y);
                const double dx = static_cast<double>(mouse.x - startMouse.x);
                const double dy = static_cast<double>(mouse.y - startMouse.y);
                const double lenSq = sx * sx + sy * sy;
                travel = lenSq >= 64.0 ? (dx * sx + dy * sy) / lenSq : (dx - dy) / 120.0;
            } else {
                const double dx = static_cast<double>(mouse.x - startMouse.x);
                const double dy = static_cast<double>(mouse.y - startMouse.y);
                const double projPx = dx * static_cast<double>(tangent2D.x) + dy * static_cast<double>(tangent2D.y);
                travel = projPx / std::max(pxPerMeter, 20.0);
            }
            double ratio = std::max(0.01, 1.0 + travel * factor);
            if (snap) ratio = std::max(0.1, std::round(ratio * 10.0) / 10.0);
            if (axis == kGizmoAxisUniform) {
                pose.scale = {
                    std::clamp(startPose.scale.x * ratio, 0.005, 1000.0),
                    std::clamp(startPose.scale.y * ratio, 0.005, 1000.0),
                    std::clamp(startPose.scale.z * ratio, 0.005, 1000.0)
                };
            } else {
                pose.scale = startPose.scale;
                pose.scale.SetComponent(axis, std::clamp(startPose.scale.Component(axis) * ratio, 0.005, 1000.0));
            }
            lastDelta = ratio;
        }
        currentPose = pose;
        return pose;
    }

    void Clear() noexcept { active = false; targetObjId = 0; axis = kGizmoAxisNone; }
};

} // namespace object_inspector
