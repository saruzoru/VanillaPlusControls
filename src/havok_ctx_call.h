// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once

namespace VPC::HavokCtxCall
{
	using ClipFn = void (*)(RE::hkbClipGenerator*, const RE::hkbContext&);

	bool Install();

	void Call(ClipFn fn, RE::hkbClipGenerator* clip, const RE::hkbContext& ctx);
}
