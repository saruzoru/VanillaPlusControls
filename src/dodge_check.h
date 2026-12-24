// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include <cmath>
#include <cstdint>
#include <span>
#include <string_view>

namespace VPC::DodgeCheck
{
	struct Bone
	{
		std::int16_t index;
		std::string_view name;
		float length;
	};
	inline constexpr Bone kBones[] = { { 5, "NPC Pelvis [Pelv]", 0.0f }, { 6, "NPC L Thigh [LThg]", 6.62f }, { 7, "NPC L Calf [LClf]", 35.60f },
		{ 8, "NPC L Foot [Lft ]", 27.95f }, { 9, "NPC R Thigh [RThg]", 6.62f }, { 10, "NPC R Calf [RClf]", 35.60f }, { 11, "NPC R Foot [Rft ]", 27.95f },
		{ 24, "NPC Spine [Spn0]", 6.47f }, { 25, "NPC Spine1 [Spn1]", 8.75f }, { 26, "NPC Spine2 [Spn2]", 9.86f }, { 28, "NPC L UpperArm [LUar]", 14.04f },
		{ 29, "NPC L Forearm [LLar]", 22.83f }, { 31, "NPC R UpperArm [RUar]", 14.04f }, { 32, "NPC R Forearm [RLar]", 22.83f },
		{ 35, "NPC Neck [Neck]", 22.04f }, { 38, "NPC L Hand [LHnd]", 16.05f }, { 39, "NPC R Hand [RHnd]", 16.05f } };

	inline constexpr std::int32_t kGameBones = 99;

	inline std::string_view OutOfPlace(std::span<const std::string_view> names)
	{
		for (const auto& b : kBones) {
			if (static_cast<std::size_t>(b.index) >= names.size() || names[b.index] != b.name) return b.name;
		}
		return {};
	}

	inline std::string_view WithoutTrack(std::span<const std::int16_t> map, std::int32_t tracks)
	{
		for (const auto& b : kBones) {
			bool there = map.empty() && b.index < tracks;
			for (std::int32_t i = 0; !there && i < tracks && static_cast<std::size_t>(i) < map.size(); ++i) there = map[i] == b.index;
			if (!there) return b.name;
		}
		return {};
	}

	inline bool Limb(const Bone& b) { return b.length > 13.0f && b.index != 35; }

	inline bool WrongLength(const Bone& b, float length, float rest)
	{
		const auto off = [length](float of) { return !(length > of * 0.65f && length < of * 1.35f); };
		return off(b.length) && (rest < 1.0f || off(rest));
	}

	inline bool Broken(const float* at, const float* turn)
	{
		const float n = turn[0] * turn[0] + turn[1] * turn[1] + turn[2] * turn[2] + turn[3] * turn[3];
		if (!(n > 0.8f && n < 1.25f)) return true;
		for (int k = 0; k < 3; ++k) {
			if (!(std::fabs(at[k]) < 5000.0f)) return true;
		}
		return false;
	}
}
