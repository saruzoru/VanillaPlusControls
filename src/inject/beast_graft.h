// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once

#include "graph_graft.h"

namespace VPC::Inject
{
	struct BeastFile
	{
		std::string path;
		std::string needs;
		std::vector<std::string> clips;
	};
	const std::vector<BeastFile>& BeastFiles();
	const BeastFile* FindBeastFile(const std::string& a_path);
	GraftResult ApplyBeastMoves(const std::string& a_path, std::span<const std::uint8_t> a_original);
}
