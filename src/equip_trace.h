// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

namespace VPC::EquipTrace
{
	void OnDataLoaded();
	void AttackExit(const RE::BSFixedString& event, bool accepted);
}
