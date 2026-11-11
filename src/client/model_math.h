#pragma once

#include <array>
#include <cmath>
#include <cstddef>

// The small vector / quaternion / matrix set the 3D player models need (glTF conventions: right-handed, Y-up,
// metres, quaternions x y z w, matrices COLUMN-MAJOR so they upload to the GPU as they are).
namespace hb::client::model_math
{

	// Above this |dot| two rotations are so close that slerp's sin(theta) loses precision: normalized lerp instead.
	constexpr float slerp_linear_threshold = 0.9995f;
	constexpr std::size_t mat4_size = 16;
	constexpr std::size_t mat4_rows = 4;

	struct vec3
	{
		float x = 0.0f;
		float y = 0.0f;
		float z = 0.0f;
	};

	struct quat
	{
		float x = 0.0f;
		float y = 0.0f;
		float z = 0.0f;
		float w = 1.0f; // identity rotation
	};

	// Column-major: element (row, col) is m[col * 4 + row]; the translation is m[12..14].
	struct mat4
	{
		std::array<float, mat4_size> m = {1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,
		                                  0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};

		[[nodiscard]] float at(std::size_t row, std::size_t col) const
		{
			return m[col * mat4_rows + row];
		}
	};

	// One joint's local transform; the defaults are the identity.
	struct joint_transform
	{
		vec3 translation{};
		quat rotation{};
		vec3 scale{1.0f, 1.0f, 1.0f};
	};

	[[nodiscard]] inline vec3 lerp(const vec3& a, const vec3& b, float t)
	{
		return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
	}

	[[nodiscard]] inline float dot(const quat& a, const quat& b)
	{
		return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
	}

	// Unit length; a zero quaternion (corrupt data) becomes the identity rather than NaN.
	[[nodiscard]] inline quat normalize(const quat& q)
	{
		const float length = std::sqrt(dot(q, q));
		if (length <= 0.0f)
		{
			return {};
		}
		const float inverse = 1.0f / length;
		return {q.x * inverse, q.y * inverse, q.z * inverse, q.w * inverse};
	}

	// Shortest-arc spherical interpolation between two unit rotations (glTF LINEAR rotation channels, crossfades):
	// the rotation overload of lerp, so a keyframe track blends either value type by one name.
	[[nodiscard]] inline quat lerp(const quat& a, const quat& b_in, float t)
	{
		quat b = b_in;
		float cosine = dot(a, b);
		if (cosine < 0.0f)
		{
			b = {-b.x, -b.y, -b.z, -b.w};
			cosine = -cosine;
		}
		float weight_a = 1.0f - t;
		float weight_b = t;
		if (cosine < slerp_linear_threshold)
		{
			const float theta = std::acos(cosine);
			const float inverse_sine = 1.0f / std::sin(theta);
			weight_a = std::sin(weight_a * theta) * inverse_sine;
			weight_b = std::sin(weight_b * theta) * inverse_sine;
		}
		return normalize({a.x * weight_a + b.x * weight_b, a.y * weight_a + b.y * weight_b,
		                  a.z * weight_a + b.z * weight_b, a.w * weight_a + b.w * weight_b});
	}

	// A rotation of angle_radians about the unit axis.
	[[nodiscard]] inline quat axis_angle(const vec3& axis, float angle_radians)
	{
		const float half = angle_radians * 0.5f;
		const float sine = std::sin(half);
		return {axis.x * sine, axis.y * sine, axis.z * sine, std::cos(half)};
	}

	// The Hamilton product: b applied first, then a.
	[[nodiscard]] inline quat multiply(const quat& a, const quat& b)
	{
		return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
		        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
	}

	// A unit rotation's inverse.
	[[nodiscard]] inline quat inverse(const quat& q)
	{
		return {-q.x, -q.y, -q.z, q.w};
	}

	// The twist of a unit rotation about the unit axis (its swing-twist split), signed by the right-hand rule, in
	// radians within (-pi, pi]: the share of the turn about that axis, whatever it swings about any other. A pure swing
	// (and a half turn about a perpendicular axis) is 0.
	[[nodiscard]] inline float twist_radians(const quat& rotation, const vec3& axis)
	{
		// q and -q are one rotation: take the w >= 0 one, so the half angle lies in [-pi/2, pi/2]
		const float sign = rotation.w < 0.0f ? -1.0f : 1.0f;
		const float along = (rotation.x * axis.x + rotation.y * axis.y + rotation.z * axis.z) * sign;
		return 2.0f * std::atan2(along, rotation.w * sign);
	}

	[[nodiscard]] inline mat4 multiply(const mat4& a, const mat4& b)
	{
		// raw floats, the sum written out: checked indexing was the cost in Debug (same terms, same order)
		constexpr std::size_t column_x = 0;
		constexpr std::size_t column_y = 1;
		constexpr std::size_t column_z = 2;
		constexpr std::size_t column_w = 3;
		mat4 out{};
		const float* const left = a.m.data();
		const float* const right = b.m.data();
		float* const result = out.m.data();
		for (std::size_t col = 0; col < mat4_rows; ++col)
		{
			const float* const column = right + col * mat4_rows;
			for (std::size_t row = 0; row < mat4_rows; ++row)
			{
				result[col * mat4_rows + row] = left[column_x * mat4_rows + row] * column[column_x]
				                                + left[column_y * mat4_rows + row] * column[column_y]
				                                + left[column_z * mat4_rows + row] * column[column_z]
				                                + left[column_w * mat4_rows + row] * column[column_w];
			}
		}
		return out;
	}

	// m * (p, 1): a point through an affine transform.
	[[nodiscard]] inline vec3 transform_point(const mat4& m, const vec3& p)
	{
		constexpr std::size_t x_col = 0;
		constexpr std::size_t y_col = 1;
		constexpr std::size_t z_col = 2;
		constexpr std::size_t w_col = 3;
		const auto row = [&m, &p](std::size_t r)
		{
			return m.at(r, x_col) * p.x + m.at(r, y_col) * p.y + m.at(r, z_col) * p.z + m.at(r, w_col);
		};
		return {row(0), row(1), row(2)};
	}

	// T * R * S, the glTF node transform order.
	[[nodiscard]] inline mat4 from_transform(const joint_transform& transform)
	{
		const quat q = normalize(transform.rotation);
		const vec3& s = transform.scale;
		const float xx = q.x * q.x;
		const float yy = q.y * q.y;
		const float zz = q.z * q.z;
		const float xy = q.x * q.y;
		const float xz = q.x * q.z;
		const float yz = q.y * q.z;
		const float wx = q.w * q.x;
		const float wy = q.w * q.y;
		const float wz = q.w * q.z;
		mat4 out{};
		out.m = {(1.0f - 2.0f * (yy + zz)) * s.x, 2.0f * (xy + wz) * s.x, 2.0f * (xz - wy) * s.x, 0.0f,
		         2.0f * (xy - wz) * s.y, (1.0f - 2.0f * (xx + zz)) * s.y, 2.0f * (yz + wx) * s.y, 0.0f,
		         2.0f * (xz + wy) * s.z, 2.0f * (yz - wx) * s.z, (1.0f - 2.0f * (xx + yy)) * s.z, 0.0f,
		         transform.translation.x, transform.translation.y, transform.translation.z, 1.0f};
		return out;
	}

} // namespace hb::client::model_math
