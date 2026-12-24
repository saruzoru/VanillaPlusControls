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

	bool LoadGraftData(std::string& a_why, const char* a_dir = nullptr, const char* a_plain = nullptr);

	const std::vector<std::string>& GraftTargets();
	const std::string& PlainJumpsProblem();

	struct GraftOptions
	{
		bool airJumps{ false };
		bool plainJumps{ false };
		bool holdOverOthers{ false };
		bool plainFirstPerson{ false };
		bool beastMoves{ false };
	};
	void SetGraftOptions(const GraftOptions& a_options);
	GraftResult ApplyGrafts(const std::string& a_path, std::span<const std::uint8_t> a_original);
}
