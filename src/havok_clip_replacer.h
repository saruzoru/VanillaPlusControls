// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

namespace VPC::ClipReplacer
{
	void Install();
	void OnDataLoaded();
	void ResetState();

	RE::hkaAnimationBinding* FindLoadedAnimation(const RE::hkbContext& ctx, std::string_view relHkxPath);
	void KeepLoaded(const RE::hkbContext& ctx, std::string_view relHkxPath);
	void ScheduleCustomClipPreload(RE::BShkbAnimationGraph& graph, bool a_player = false);
	void PollPendingLoads();

	bool DodgeClipsThere(RE::BShkbAnimationGraph& graph, std::string_view required);
	const char* NpcDodgeClip(RE::Actor* actor, const char* path);

	std::string GetBoundAnimationName(const RE::hkbContext& ctx, std::uint16_t bindingIndex);

	bool CanPlayPack(const std::filesystem::path& submod, std::string& a_why);
	void EvaluateClipReplacement(RE::hkbClipGenerator* clip, const RE::hkbContext& ctx, RE::Actor* actor);

	struct SheathedSprint
	{
		std::uint16_t index{ 0xFFFF };
		const char* path{ nullptr };
	};
	SheathedSprint FindSheathedSprint(const RE::hkbContext& ctx, RE::Actor* actor);

	std::uint16_t DrawnSprintBinding(const RE::hkbClipGenerator* clip, const RE::hkbContext& ctx, RE::Actor* actor, std::uint16_t curIdx);

	enum class SwimSlot : std::uint8_t
	{
		kNone,
		kForward,
		kBackward,
		kLeft,
		kRight,
		kIdle,
		kSprint
	};
	SwimSlot SwimSlotOf(const char* animationName, bool firstPerson = false);
	bool IsFirstPersonProject(const RE::hkbContext& ctx);

	std::uint16_t ProjectBinding(const RE::hkbContext& ctx, std::string_view rel);

	std::uint16_t SwimSlotBinding(const RE::hkbContext& ctx, SwimSlot slot);
	bool IsSwimSlotBinding(const RE::hkbContext& ctx, std::uint16_t bindingIndex);
	bool IsSprintSwimBinding(const RE::hkbContext& ctx, std::uint16_t bindingIndex);

	std::uint16_t HomeBinding(const RE::hkbClipGenerator* clip, const RE::hkbContext& ctx);

	std::uint16_t CustomBindingIfLoaded(const RE::hkbContext& ctx, std::string_view relHkxPath);

	void OnClipDeactivate(const RE::hkbClipGenerator* clip);
	void RefreshActiveClipOnStateChange(
		RE::hkbClipGenerator* clip,
		const RE::hkbContext& ctx,
		RE::Actor* actor,
		std::uint32_t curEpoch,
		void (*origDeactivate)(RE::hkbClipGenerator*, const RE::hkbContext&),
		void (*origActivate)(RE::hkbClipGenerator*, const RE::hkbContext&));
}
