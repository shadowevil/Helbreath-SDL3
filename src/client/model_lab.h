#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace hb::client::model_lab
{
	// CIE Lab of an sRGB colour (D65), the convention of the texture tool's region recolour (OpenCV RGB2Lab), so the
	// shader's body recolour (skinned_mesh.hlsl rgb_to_lab / lab_to_rgb, keep in step) and the CPU means agree.
	using lab = std::array<float, 3>; // L 0..100, a, b
	using rgb = std::array<float, 3>; // sRGB-encoded, 0..1

	inline constexpr float srgb_toe = 0.04045f;      // the encoded value below which sRGB is a straight line
	inline constexpr float srgb_toe_slope = 12.92f;
	inline constexpr float srgb_offset = 0.055f;
	inline constexpr float srgb_gamma = 2.4f;
	inline constexpr float linear_toe = 0.0031308f;  // the same knee in linear light

	// linear sRGB -> XYZ (D65) and back
	inline constexpr std::array<std::array<float, 3>, 3> to_xyz{{{0.412453f, 0.357580f, 0.180423f},
	                                                             {0.212671f, 0.715160f, 0.072169f},
	                                                             {0.019334f, 0.119193f, 0.950227f}}};
	inline constexpr std::array<std::array<float, 3>, 3> from_xyz{{{3.240479f, -1.537150f, -0.498535f},
	                                                               {-0.969256f, 1.875991f, 0.041556f},
	                                                               {0.055648f, -0.204043f, 1.057311f}}};
	inline constexpr std::array<float, 3> white_point{0.950456f, 1.0f, 1.088754f}; // D65 in the XYZ above

	inline constexpr float epsilon = 0.008856f;     // (6/29)^3: where Lab's cube root meets its linear part
	inline constexpr float linear_slope = 7.787f;
	inline constexpr float linear_offset = 16.0f / 116.0f;
	inline constexpr float lightness_scale = 116.0f;
	inline constexpr float lightness_offset = 16.0f;
	inline constexpr float a_scale = 500.0f;
	inline constexpr float b_scale = 200.0f;
	inline constexpr float lightness_max = 100.0f;

	[[nodiscard]] inline float linear_of(float encoded)
	{
		return encoded <= srgb_toe ? encoded / srgb_toe_slope
		                           : std::pow((encoded + srgb_offset) / (1.0f + srgb_offset), srgb_gamma);
	}

	[[nodiscard]] inline float encoded_of(float linear)
	{
		return linear <= linear_toe ? linear * srgb_toe_slope
		                            : (1.0f + srgb_offset) * std::pow(linear, 1.0f / srgb_gamma) - srgb_offset;
	}

	[[nodiscard]] inline float curve(float t)
	{
		return t > epsilon ? std::cbrt(t) : linear_slope * t + linear_offset;
	}

	[[nodiscard]] inline float curve_inverse(float f)
	{
		const float cubed = f * f * f;
		return cubed > epsilon ? cubed : (f - linear_offset) / linear_slope;
	}

	// from linear-light channels (the caller decodes bytes through linear_of, or a table of it)
	[[nodiscard]] inline lab from_linear(const rgb& linear)
	{
		std::array<float, 3> f{};
		for (std::size_t axis = 0; axis < f.size(); ++axis)
		{
			const float xyz = to_xyz[axis][0] * linear[0] + to_xyz[axis][1] * linear[1] + to_xyz[axis][2] * linear[2];
			f[axis] = curve(xyz / white_point[axis]);
		}
		return {lightness_scale * f[1] - lightness_offset, a_scale * (f[0] - f[1]), b_scale * (f[1] - f[2])};
	}

	[[nodiscard]] inline lab from_srgb(const rgb& encoded)
	{
		return from_linear({linear_of(encoded[0]), linear_of(encoded[1]), linear_of(encoded[2])});
	}

	// back to sRGB-encoded channels, each clamped to 0..1
	[[nodiscard]] inline rgb to_srgb(const lab& colour)
	{
		const float fy = (colour[0] + lightness_offset) / lightness_scale;
		const std::array<float, 3> xyz{white_point[0] * curve_inverse(fy + colour[1] / a_scale), white_point[1] * curve_inverse(fy),
		                               white_point[2] * curve_inverse(fy - colour[2] / b_scale)};
		rgb out{};
		for (std::size_t channel = 0; channel < out.size(); ++channel)
		{
			const float linear = from_xyz[channel][0] * xyz[0] + from_xyz[channel][1] * xyz[1] + from_xyz[channel][2] * xyz[2];
			out[channel] = std::clamp(encoded_of(std::max(linear, 0.0f)), 0.0f, 1.0f);
		}
		return out;
	}
}
