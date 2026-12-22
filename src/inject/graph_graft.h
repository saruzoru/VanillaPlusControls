// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace VPC::Inject
{
	struct GraftResult
	{
		std::optional<std::vector<std::uint8_t>> bytes;
		std::string summary;
	};

	bool LoadGraftData(std::string& a_why, const char* a_dir = nullptr);

	const std::vector<std::string>& GraftTargets();
	GraftResult ApplyGrafts(const std::string& a_path, std::span<const std::uint8_t> a_original);
}
