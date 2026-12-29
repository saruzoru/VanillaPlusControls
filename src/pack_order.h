// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

#include <filesystem>

namespace VPC::PackOrder
{
	void Latch();
	void Apply();
	bool OthersFirst();

	const std::string& JumpPack(bool firstPerson = false);

	std::int64_t Priority(const std::filesystem::path& submod, std::int64_t fromFiles);
	bool HeldOff(const std::filesystem::path& submod);

	void KeepOff(const std::filesystem::path& submod);

	void OnDataLoaded();
	void CheckLightClips();
	bool OriginalLight(std::string_view path);
	bool OwnGetUp();
	bool PlayerGetUp();
	bool IsGetUpPack(const std::filesystem::path& submod);
	bool Served(std::string_view path);

	bool Foreign(std::string_view boundName, bool firstPerson = false);

	bool Has(std::string_view fileName, bool female, bool weaponOut);
	bool Swims(std::string_view fileName);
	std::string Summary();
}
