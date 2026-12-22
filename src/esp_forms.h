// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include <RE/Skyrim.h>
#include <cstdint>

namespace VPC::Forms
{
	inline constexpr const char* kPluginName = "VanillaPlusControls.esp";

	inline constexpr RE::FormID GLOB_H2HDB_H2HEnable = 0x800;
	inline constexpr RE::FormID GLOB_H2HDB_DWEnable = 0x801;
	inline constexpr RE::FormID GLOB_H2HDB_H2HBack = 0x802;
	inline constexpr RE::FormID GLOB_H2HDB_DWBack = 0x803;
	inline constexpr RE::FormID GLOB_DualWieldAddonGlobal = 0x808;
	inline constexpr RE::FormID GLOB_DualWieldAddonVampire = 0x809;
	inline constexpr RE::FormID GLOB_DualWieldAddonWerewolf = 0x80A;
	inline constexpr RE::FormID UD_UDRollDirtSD = 0x851;
}
