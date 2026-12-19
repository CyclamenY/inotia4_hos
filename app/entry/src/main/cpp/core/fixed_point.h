#ifndef INOTIA4_CORE_FIXED_POINT_H
#define INOTIA4_CORE_FIXED_POINT_H

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace inotia4::core {

// OpenGL ES 1.1 uses 16.16 signed fixed-point numbers (GLfixed = int32_t).
// 1.0 corresponds to 65536 (1 << 16).
constexpr float kFixedScale = 65536.0f;

inline constexpr float FixedToFloat(int32_t value) {
    return static_cast<float>(value) / kFixedScale;
}

inline int32_t FloatToFixed(float value) {
    return static_cast<int32_t>(std::lround(static_cast<double>(value) * kFixedScale));
}

// Column-major 4x4 matrix matching OpenGL / GLES memory layout:
// element at (row, col) is stored at m[col * 4 + row].
struct Mat4 {
    std::array<float, 16> m{};

    static constexpr Mat4 Identity() {
        Mat4 out{};
        out.m[0] = 1.0f;
        out.m[5] = 1.0f;
        out.m[10] = 1.0f;
        out.m[15] = 1.0f;
        return out;
    }

    static constexpr Mat4 Translation(float tx, float ty, float tz) {
        Mat4 out = Identity();
        out.m[12] = tx;
        out.m[13] = ty;
        out.m[14] = tz;
        return out;
    }

    static constexpr Mat4 Scale(float sx, float sy, float sz) {
        Mat4 out{};
        out.m[0] = sx;
        out.m[5] = sy;
        out.m[10] = sz;
        out.m[15] = 1.0f;
        return out;
    }

    static constexpr Mat4 FromFloat(const float values[16]) {
        Mat4 out{};
        if (values == nullptr) {
            return Identity();
        }
        for (size_t i = 0; i < 16; ++i) {
            out.m[i] = values[i];
        }
        return out;
    }

    static constexpr Mat4 FromFixed(const int32_t values[16]) {
        Mat4 out{};
        if (values == nullptr) {
            return Identity();
        }
        for (size_t i = 0; i < 16; ++i) {
            out.m[i] = FixedToFloat(values[i]);
        }
        return out;
    }

    void ToFixed(int32_t out[16]) const {
        if (out == nullptr) {
            return;
        }
        for (size_t i = 0; i < 16; ++i) {
            out[i] = FloatToFixed(m[i]);
        }
    }

    static constexpr Mat4 Ortho(
        float left, float right, float bottom, float top, float zNear, float zFar) {
        const float dx = right - left;
        const float dy = top - bottom;
        const float dz = zFar - zNear;
        if (dx == 0.0f || dy == 0.0f || dz == 0.0f) {
            return Identity();
        }
        Mat4 out{};
        out.m[0] = 2.0f / dx;
        out.m[5] = 2.0f / dy;
        out.m[10] = -2.0f / dz;
        out.m[12] = -(right + left) / dx;
        out.m[13] = -(top + bottom) / dy;
        out.m[14] = -(zFar + zNear) / dz;
        out.m[15] = 1.0f;
        return out;
    }

    static constexpr Mat4 Frustum(
        float left, float right, float bottom, float top, float zNear, float zFar) {
        const float dx = right - left;
        const float dy = top - bottom;
        const float dz = zFar - zNear;
        if (zNear <= 0.0f || zFar <= 0.0f || dx == 0.0f || dy == 0.0f || dz == 0.0f) {
            return Identity();
        }
        Mat4 out{};
        out.m[0] = (2.0f * zNear) / dx;
        out.m[5] = (2.0f * zNear) / dy;
        out.m[8] = (right + left) / dx;
        out.m[9] = (top + bottom) / dy;
        out.m[10] = -(zFar + zNear) / dz;
        out.m[11] = -1.0f;
        out.m[14] = -(2.0f * zFar * zNear) / dz;
        return out;
    }

    static Mat4 Rotation(float angleDeg, float x, float y, float z) {
        const float len = std::sqrt(x * x + y * y + z * z);
        if (len <= 0.0f) {
            return Identity();
        }
        const float nx = x / len;
        const float ny = y / len;
        const float nz = z / len;
        constexpr double kDegToRad = 3.14159265358979323846 / 180.0;
        const double rad = static_cast<double>(angleDeg) * kDegToRad;
        const float c = static_cast<float>(std::cos(rad));
        const float s = static_cast<float>(std::sin(rad));
        const float omc = 1.0f - c;

        Mat4 out = Identity();
        out.m[0] = nx * nx * omc + c;
        out.m[1] = ny * nx * omc + nz * s;
        out.m[2] = nz * nx * omc - ny * s;

        out.m[4] = nx * ny * omc - nz * s;
        out.m[5] = ny * ny * omc + c;
        out.m[6] = nz * ny * omc + nx * s;

        out.m[8] = nx * nz * omc + ny * s;
        out.m[9] = ny * nz * omc - nx * s;
        out.m[10] = nz * nz * omc + c;
        return out;
    }

    constexpr float At(size_t row, size_t col) const {
        return m[col * 4 + row];
    }

    constexpr Mat4 Multiply(const Mat4& rhs) const {
        Mat4 out{};
        for (size_t col = 0; col < 4; ++col) {
            for (size_t row = 0; row < 4; ++row) {
                float sum = 0.0f;
                for (size_t k = 0; k < 4; ++k) {
                    sum += At(row, k) * rhs.At(k, col);
                }
                out.m[col * 4 + row] = sum;
            }
        }
        return out;
    }
};

// Minimal fixed-depth matrix stack used by the GLES 1.1 -> 2.0 shim.
class MatrixStack {
public:
    explicit MatrixStack(size_t maxDepth = 32)
        : maxDepth_(maxDepth > 0 ? maxDepth : 1) {
        stack_.reserve(maxDepth_);
        stack_.push_back(Mat4::Identity());
    }

    bool Push() {
        if (stack_.size() >= maxDepth_) {
            return false;
        }
        stack_.push_back(stack_.back());
        return true;
    }

    bool Pop() {
        if (stack_.size() <= 1) {
            return false;
        }
        stack_.pop_back();
        return true;
    }

    void LoadIdentity() {
        stack_.back() = Mat4::Identity();
    }

    void Load(const Mat4& mat) {
        stack_.back() = mat;
    }

    void Multiply(const Mat4& rhs) {
        stack_.back() = stack_.back().Multiply(rhs);
    }

    const Mat4& Top() const {
        return stack_.back();
    }

    size_t Depth() const {
        return stack_.size();
    }

    size_t MaxDepth() const {
        return maxDepth_;
    }

private:
    size_t maxDepth_;
    std::vector<Mat4> stack_;
};

} // namespace inotia4::core

#endif // INOTIA4_CORE_FIXED_POINT_H
