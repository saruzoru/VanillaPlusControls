// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once

namespace VPC::Inject
{
	void Install();

	void OnDataLoaded();

	bool ReadFile(const char* a_path, std::vector<std::uint8_t>& a_out);
	bool ServeFile(const char* a_path, std::vector<std::uint8_t> a_bytes);
	bool CanServe();
}
