// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once

#include "beast_view_core.h"

namespace VPC::BeastView
{
	inline std::uint32_t Family(std::string_view name)
	{
		const auto has = [](std::string_view in, std::string_view part) { return in.find(part) != std::string_view::npos; };
		if (has(name, "howlexplode")) return 0x100;
		const auto at = name.rfind("attack");
		if (at == std::string_view::npos) return 0;
		auto tail = name.substr(at + 6);
		if (const auto dot = tail.find('.'); dot != std::string_view::npos) tail = tail.substr(0, dot);
		if (has(name, "dualattack") || tail.starts_with("both") || tail.starts_with("shove")) {
			std::uint32_t h = 2166136261u;
			for (const char c : tail.starts_with("both") ? std::string_view("both") : tail) h = (h ^ static_cast<unsigned char>(c)) * 16777619u;
			return (h & ~0x200u) | 0x100u | (has(name, "_vpc_") ? 0x200u : 0u);
		}
		const bool backhand = has(tail, "backhand") && !has(tail, "combo");
		const bool left = backhand ? has(tail, "backhandl") : tail.starts_with("left") || (!tail.starts_with("right") && has(name, "left"));
		const bool power = has(name, "power") || has(tail, "side") || name == "ww_attackright.hkx" || name == "ww_attackleft.hkx";
		return 1u | (left ? 2u : 0u) | (power ? 4u : 0u) | (has(name, "combo") ? 8u : 0u) | (backhand ? 16u : 0u);
	}

	struct Running
	{
		const void* clip{ nullptr };
		std::uint32_t family{ 0 };
		float time{ 0.0f };
		float firstHit{ 0.0f };
		bool any{ false };
	};
	enum class Same : std::uint8_t
	{
		kGoesOn,
		kBeside,
		kNew,
	};

	inline Same Compare(const Running& n, const void* clip, std::uint32_t family, float at, float begin, float since, bool led)
	{
		if (!n.any || since >= 0.30f) return Same::kNew;
		if (clip == n.clip) return at + 0.15f > n.time ? Same::kGoesOn : Same::kNew;
		const float expect = n.time + since;
		if (family == n.family && std::abs(at - expect) < 0.15f) return led ? Same::kBeside : Same::kGoesOn;
		if (family == n.family && (family & 0x200u) && since < 0.15f) return Same::kBeside;
		if (at < begin + 0.12f + since && (family != n.family || expect > n.firstHit + 0.05f || !led)) return Same::kNew;
		return Same::kBeside;
	}

	inline bool Fades(const Running& before, const Running& run, std::uint32_t family, float fresh, float begun)
	{
		if (!before.any || !run.any || family != before.family || family == run.family || begun >= 0.35f) return false;
		return fresh <= 0.06f || fresh >= begun - 0.15f;
	}

	inline float ElbowOut(const Arm& a, float fore, const Lens& k)
	{
		const V3& e = a.fore.t;
		if (e.y < 1.0f) return 99.0f;
		const float hx = kHalf * k.x / k.y, hz = kHalf * 9.0f / 16.0f * k.z / k.y;
		const float side = (std::abs(e.x) - e.y * hx) / std::sqrt(1.0f + hx * hx), down = (-e.z - e.y * hz) / std::sqrt(1.0f + hz * hz);
		return std::max(side, down) - fore * 0.20f;
	}
}
