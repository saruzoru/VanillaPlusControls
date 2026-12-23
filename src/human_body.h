// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

namespace VPC
{
	inline bool HasHumanBody(const RE::Actor* a)
	{
		const auto* race = a ? a->GetRace() : nullptr;
		if (!race || race->data.flags.any(RE::RACE_DATA::Flag::kChild)) return false;
		if (race->data.flags.any(RE::RACE_DATA::Flag::kPlayable)) return true;

		bool human = false;
		for (const auto& slot : race->behaviorGraphs) {
			const char* graph = slot.GetModel();
			if (!graph || !*graph) continue;
			std::string_view name(graph);
			if (const auto cut = name.find_last_of("\\/"); cut != std::string_view::npos) name.remove_prefix(cut + 1);
			if (_strnicmp(name.data(), "DefaultMale", 11) != 0 && _strnicmp(name.data(), "DefaultFemale", 13) != 0) return false;
			human = true;
		}
		return human;
	}
}
