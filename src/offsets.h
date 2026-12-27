// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once

#include <REL/Relocation.h>
#include <RE/Skyrim.h>
#include <SKSE/API.h>
#include <SKSE/Logger.h>
#include <SKSE/Trampoline.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace VPC::Offsets
{
	inline constexpr auto MainUpdate = RELOCATION_ID(35565, 36564);
	inline constexpr auto MainDraw = RELOCATION_ID(35556, 36555);

	inline constexpr auto GetSubmergeLevel = RELOCATION_ID(36452, 37448);

	inline constexpr auto ActorDealDamage = RELOCATION_ID(37673, 38627);
	inline constexpr auto HitPopulate = RELOCATION_ID(42832, 44001);
	inline constexpr auto MeleeCollision = RELOCATION_ID(37650, 38603);
	inline constexpr auto StaminaRegen = RELOCATION_ID(37510, 38452);
	inline constexpr REL::VariantID ProcessHit{ 37633, 38586, 0x62F270 };
	inline constexpr REL::VariantID DealDamageCallee{ 37673, 38627, 0x631AF0 };
	inline constexpr REL::VariantID ActorStateHasFlags{ 38030, 38986, 0x6453A0 };

	inline constexpr REL::VariantID GamepadProcessInput{ 67497, 68808, 0xC5FE20 };
	inline constexpr std::ptrdiff_t GamepadLeftStickCallOffset = 0x13F;

	inline constexpr auto ActorSetRotationCaller1 = RELOCATION_ID(36365, 37356);
	inline constexpr std::ptrdiff_t AIProcessSetRotSpeedZ1OffsetAE = 0x3EF;
	inline constexpr std::ptrdiff_t AIProcessSetRotSpeedZ1OffsetSE = 0x356;
	inline constexpr std::ptrdiff_t AIProcessSetRotSpeedZ2OffsetAE = 0x632;
	inline constexpr std::ptrdiff_t AIProcessSetRotSpeedZ2OffsetSE = 0x5E4;
	inline constexpr std::ptrdiff_t ActorSetRotationZ1OffsetAE = 0xA87;
	inline constexpr std::ptrdiff_t ActorSetRotationZ1OffsetSE = 0x9C7;
	inline constexpr auto ActorSetRotationCaller2 = RELOCATION_ID(38613, 39644);
	inline constexpr std::ptrdiff_t ActorSetRotationZ2OffsetAE = 0x5C5;
	inline constexpr std::ptrdiff_t ActorSetRotationZ2OffsetSE = 0x59A;
	inline constexpr auto AIProcessSetRotSpeedCaller3 = RELOCATION_ID(41293, 42373);
	inline constexpr std::ptrdiff_t AIProcessSetRotSpeedZ3OffsetAE = 0x49;
	inline constexpr std::ptrdiff_t AIProcessSetRotSpeedZ3OffsetSE = 0x49;

	inline bool IsInsideGameImage(std::uintptr_t a_addr)
	{
		const auto base = REL::Module::get().base();
		const auto ntOffset = *reinterpret_cast<const std::int32_t*>(base + 0x3C);
		const auto sizeOfImage = *reinterpret_cast<const std::uint32_t*>(base + ntOffset + 0x50);
		return a_addr >= base && a_addr < base + sizeOfImage;
	}

	inline std::uintptr_t CallTarget(std::uintptr_t site) noexcept
	{
		__try {
			const auto* p = reinterpret_cast<const std::uint8_t*>(site);
			if (!p || *p != 0xE8) return 0;
			std::int32_t disp;
			std::memcpy(&disp, p + 1, sizeof(disp));
			return site + 5 + disp;
		} __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
	}

	inline bool ExecutablePage(std::uintptr_t addr, bool imageOnly = false) noexcept
	{
		MEMORY_BASIC_INFORMATION page{};
		if (!addr || !::VirtualQuery(reinterpret_cast<const void*>(addr), &page, sizeof(page)) ||
			page.State != MEM_COMMIT || (page.Protect & PAGE_GUARD) || (imageOnly && page.Type != MEM_IMAGE)) return false;
		return (page.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
	}

	inline bool IsNullsubOrHooked(std::uintptr_t site, bool allowHook, bool allowForeign = false, bool allowRet0 = false) noexcept
	{
		__try {
			const auto dest = CallTarget(site);
			if (!ExecutablePage(dest)) return false;
			const auto* p = reinterpret_cast<const std::uint8_t*>(dest);
			if (p[0] == 0xC3 || (allowRet0 && p[0] == 0xC2 && p[1] == 0 && p[2] == 0)) return true;
			if (!allowHook) return false;
			if (p[0] == 0xE9 || (p[0] == 0xFF && p[1] == 0x25)) return true;

			if (!allowForeign || IsInsideGameImage(dest)) return false;
			if (ExecutablePage(dest, true)) return true;
			const bool rax = p[0] == 0x48 && p[1] == 0xB8 && p[10] == 0xFF && p[11] == 0xE0;
			const bool r11 = p[0] == 0x49 && p[1] == 0xBB && p[10] == 0x41 && p[11] == 0xFF && p[12] == 0xE3;
			if (!rax && !r11) return false;
			std::uintptr_t next{};
			std::memcpy(&next, p + 2, sizeof(next));
			return ExecutablePage(next);
		} __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
	}

	inline std::uintptr_t FindNullsubCall(std::uintptr_t base, std::uintptr_t draw) noexcept
	{
		if (!base || !draw) return 0;

		const auto hint = base + (REL::Module::get().version() >= REL::Version(1, 7, 99, 0) ? 0xC38 : REL::Relocate(0x748, 0xC26, 0x748));
		if (IsNullsubOrHooked(hint, true)) return hint;
		std::uintptr_t afterDraw = 0;
		for (auto site = base; site + 5 <= hint; ++site) {
			if (CallTarget(site) == draw) afterDraw = site + 5;
		}
		if (afterDraw && IsNullsubOrHooked(hint, true, true)) return hint;
		for (const bool ret0 : { false, true }) {
			std::uintptr_t match = 0;
			for (auto site = std::max(afterDraw, hint - 0x180); site <= hint + 0x180; ++site) {
				if (!IsNullsubOrHooked(site, false, false, ret0)) continue;
				if (match) return 0;
				match = site;
			}
			if (match) return match;
		}
		return 0;
	}

	inline std::uintptr_t FindCallTo(std::uintptr_t hint, std::uintptr_t expected) noexcept
	{
		if (!hint || !expected) return 0;
		const auto prior = CallTarget(hint);

		if (prior == expected || (prior && !IsInsideGameImage(prior) && ExecutablePage(prior))) return hint;
		std::uintptr_t match = 0;
		for (auto site = hint - 0x50; site < hint + 0x50; ++site) {
			if (CallTarget(site) != expected) continue;
			if (match) return 0;
			match = site;
		}
		return match;
	}

	template <class Callback>
	Callback InstallVerifiedCall(std::string_view name, std::uintptr_t hint, std::uintptr_t expected, Callback hook,
		bool siteProven = false)
	{
		auto site = FindCallTo(hint, expected);
		if (!site && siteProven) {
			const auto callee = CallTarget(hint);
			if (callee && IsInsideGameImage(callee) && ExecutablePage(callee, true)) {
				const auto base = REL::Module::get().base();
				SKSE::log::warn("{}: the call at RVA {:X} reaches RVA {:X}, not RVA {:X}; installing, the site is proven", name,
					hint - base, callee - base, expected - base);
				expected = callee;
				site = hint;
			}
		}
		if (!site) {
			SKSE::log::warn("{} hook not installed: no matching call at {:X}", name, hint);
			return nullptr;
		}
		const auto* instruction = reinterpret_cast<const std::uint8_t*>(site);
		const bool vanilla = CallTarget(site) == expected;
		if (!vanilla) {
			if (instruction[0] != 0xE8) {
				SKSE::log::warn("Skipping {} hook at {:X}: expected CALL (E8), found opcode {:02X}", name, site, instruction[0]);
				return nullptr;
			}
			std::int32_t disp{};
			std::memcpy(&disp, instruction + 1, sizeof(disp));
			const auto existingTarget = site + 5 + static_cast<std::intptr_t>(disp);
			if (IsInsideGameImage(existingTarget)) {
				SKSE::log::warn("Skipping {} hook at {:X}: CALL targets game code {:X}, not the expected function (wrong site for this runtime)",
					name, site, existingTarget);
				return nullptr;
			}
			auto original = SKSE::GetTrampoline().write_call<5>(site, hook);
			SKSE::log::info("Installed {} hook at {:X}, chained onto another plugin's hook (previous target {:X})",
				name, site, original);
			return reinterpret_cast<Callback>(original);
		}
		auto original = SKSE::GetTrampoline().write_call<5>(site, hook);
		SKSE::log::info("Installed {} hook at {:X}", name, site);
		return reinterpret_cast<Callback>(original);
	}

	template <class Callback>
	Callback InstallVerifiedOpcode5(std::string_view name, std::uintptr_t site,
		std::uint8_t expectedOpcode, Callback hook)
	{
		if (expectedOpcode == 0xE8 && !CallTarget(site)) {
			SKSE::log::warn("{} hook not installed: no call at {:X}", name, site);
			return nullptr;
		}
		const auto actual = *reinterpret_cast<const std::uint8_t*>(site);
		if (actual != expectedOpcode) {
			SKSE::log::warn("Skipping {} hook at {:X}: expected opcode {:02X}, found {:02X}",
				name, site, expectedOpcode, actual);
			return nullptr;
		}
		auto original = (expectedOpcode == 0xE9)
			? SKSE::GetTrampoline().write_branch<5>(site, hook)
			: SKSE::GetTrampoline().write_call<5>(site, hook);
		SKSE::log::info("Installed {} hook at {:X} (opcode {:02X})", name, site, expectedOpcode);
		return reinterpret_cast<Callback>(original);
	}

	inline constexpr REL::VariantID LoadClipsCaller{ 63028, 63846, 0xB414B0 };
	inline constexpr REL::VariantID LoadClipsCallee{ 63032, 63950, 0xB41E00 };
	inline std::ptrdiff_t LoadClipsCallOffset() { return static_cast<std::ptrdiff_t>(REL::Relocate(0x8D, 0x101, 0x8D)); }

	inline std::atomic<std::uint32_t> g_airInputSeq{ 0 };
	inline std::atomic<std::uint32_t> g_airInputThread{ 0 };

	struct AirFrame
	{
		bool nested{ (g_airInputSeq.load() & 1u) != 0 && g_airInputThread.load() == ::GetCurrentThreadId() };
		AirFrame()
		{
			if (nested) g_airInputThread.store(0);
		}
		~AirFrame()
		{
			if (nested) g_airInputThread.store(::GetCurrentThreadId());
		}
	};

	inline bool InMidair(const RE::Actor* a_actor)
	{
		const auto before = g_airInputSeq.load();
		if (a_actor->IsInMidair()) return true;
		const auto after = g_airInputSeq.load();
		return (((before | after) & 1u) != 0 || before != after) && a_actor->IsPlayerRef() && g_airInputThread.load() != ::GetCurrentThreadId();
	}

	inline constexpr auto FlashHUDMeterID = RELOCATION_ID(51907, 52845);
	inline void FlashHUDMeter(RE::ActorValue av)
	{
		using Fn = void (*)(RE::ActorValue);
		static REL::Relocation<Fn> fn{ FlashHUDMeterID };
		fn(av);
	}

	inline constexpr auto AnimationFileManagerSingleton = RELOCATION_ID(520994, 407512);

	inline bool SetGraphVariableBool(RE::BShkbAnimationGraph* graph, const RE::BSFixedString& name, bool value)
	{
		return graph && graph->SetGraphVariableBool(name, value);
	}
	inline bool SetGraphVariableFloat(RE::BShkbAnimationGraph* graph, const RE::BSFixedString& name, float value)
	{
		return graph && graph->SetGraphVariableFloat(name, value);
	}
	inline bool SetGraphVariableInt(RE::BShkbAnimationGraph* graph, const RE::BSFixedString& name, std::int32_t value)
	{
		return graph && graph->SetGraphVariableInt(name, value);
	}

}

namespace VPC::HavokLayout
{
	struct TrackHeader
	{
		std::int16_t  capacity;
		std::int16_t  numData;
		std::int16_t  dataOffset;
		std::int16_t  elementSize;
		float         weight;
		std::uint8_t  flags;
		std::uint8_t  type;
		std::uint16_t pad0E;
	};
	static_assert(sizeof(TrackHeader) == 0x10);

	struct GeneratorOutputTracks
	{
		std::int32_t  numBytes;
		std::int32_t  numTracks;
		std::uint64_t pad08;
		TrackHeader   tracks[3];
	};
	static_assert(offsetof(GeneratorOutputTracks, tracks) + 2 * sizeof(TrackHeader) + offsetof(TrackHeader, numData) == 0x32);
	static_assert(offsetof(GeneratorOutputTracks, tracks) + 2 * sizeof(TrackHeader) + offsetof(TrackHeader, dataOffset) == 0x34);
	static_assert(offsetof(GeneratorOutputTracks, tracks) + 2 * sizeof(TrackHeader) + offsetof(TrackHeader, weight) == 0x38);

	struct hkbGeneratorOutput
	{
		GeneratorOutputTracks* tracks;
	};
}
