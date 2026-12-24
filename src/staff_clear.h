// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

#include "step_core.h"

#include <functional>

namespace VPC::GripCore { struct Arms; }

namespace VPC::StaffClear
{
	struct Input
	{
		bool punching{ false };
		std::int8_t left{ 0 }, right{ 0 };
		bool allowed{ false };
		bool casting[2]{};
	};
	void Update(const Input& in, float dt);
	void Reset();

	bool PoseActive();

	struct PoseContext
	{
		RE::hkQsTransform* pose{ nullptr };
		std::int32_t numBones{ 0 };
		StepCore::Rig rig{};
		const std::vector<std::uint8_t>* arm[2]{};
		int hand[2]{ -1, -1 }, held[2]{ -1, -1 };
		bool ground{ true };

		std::function<bool(const char*, float, float, const std::vector<std::uint8_t>&, RE::hkQsTransform*)> sample;
	};
	void ApplyPose(const PoseContext& c);
	void ClearMelee(StepCore::Bone* pose, const StepCore::Rig& rig, const GripCore::Arms& arms, bool left, float grip, float weight, bool ground, bool attacking);
}
