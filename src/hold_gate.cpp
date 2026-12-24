// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "hold_gate.h"

#include "attack_compat.h"
#include "config.h"
#include "havok_ctx_call.h"

namespace VPC::HoldGate
{
	namespace
	{
		namespace Off
		{
			constexpr std::size_t kBindableVBS = 0x10;
			constexpr std::size_t kNodeName = 0x38;
			constexpr std::size_t kMSGSelected = 0x58;
			constexpr std::size_t kSMStartStateID = 0x68;
			constexpr std::size_t kSMStates = 0x90;
			constexpr std::size_t kSIGenerator = 0x58;
			constexpr std::size_t kSIStateId = 0x68;
		}

		using FnNodeActivate = void (*)(void*, const RE::hkbContext&);
		FnNodeActivate g_origSMActivate{ nullptr };
		FnNodeActivate g_origMSGActivate{ nullptr };

		struct Name
		{
			char text[64]{};
			std::string_view View() const { return text; }
		};

		struct Unbound
		{
			std::uintptr_t bindings{};
			std::uintptr_t vtable{};
			std::int8_t selected{};
			std::string name;
		};

		struct Swing
		{
			std::string clip;
			float start{};
		};
		std::mutex g_mutex;
		std::unordered_map<std::uintptr_t, Unbound> g_unbound;
		std::unordered_map<const void*, Swing> g_swings;
		std::atomic_bool g_wasOff{ false };
		std::atomic_bool g_haveSwings{ false };
		std::atomic_bool g_strayPose{ false };
		std::atomic_int g_logs{ 0 };

		bool Log() { return GetConfig().logDiagnostics && g_logs.fetch_add(1) < 200; }

		bool SafeRead(std::uintptr_t a_src, void* a_dst, std::size_t a_size) noexcept
		{
			if (a_src < 0x10000 || a_src > 0x00007FFFFFFFFFFFull) return false;
			__try {
				std::memcpy(a_dst, reinterpret_cast<const void*>(a_src), a_size);
				return true;
			} __except (1) {
				return false;
			}
		}

		template <class T>
		bool SafeWrite(std::uintptr_t a_dst, T a_value) noexcept
		{
			if (a_dst < 0x10000 || a_dst % sizeof(T) != 0) return false;
			__try {
				*reinterpret_cast<volatile T*>(a_dst) = a_value;
				return true;
			} __except (1) {
				return false;
			}
		}

		std::uintptr_t ReadPtr(std::uintptr_t a_addr) noexcept
		{
			std::uintptr_t p{};
			return SafeRead(a_addr, &p, sizeof(p)) && p >= 0x10000 && (p & 7) == 0 ? p : 0;
		}

		bool CopyText(std::uintptr_t a_from, char* a_to, std::size_t a_size) noexcept
		{
			__try {
				const auto* s = reinterpret_cast<const char*>(a_from);
				std::size_t i = 0;
				for (; i + 1 < a_size && s[i]; ++i) a_to[i] = s[i];
				a_to[i] = '\0';
				return true;
			} __except (1) {
				a_to[0] = '\0';
				return false;
			}
		}

		Name NameOf(std::uintptr_t a_node) noexcept
		{
			Name n;
			std::uintptr_t p{};
			if (SafeRead(a_node + Off::kNodeName, &p, sizeof(p))) {
				p &= ~std::uintptr_t{ 1 };
				if (p >= 0x10000) CopyText(p, n.text, sizeof(n.text));
			}
			return n;
		}

		bool ContextIsPlayer(const RE::hkbContext& ctx)
		{
			if (!ctx.character) return false;
			auto* graph = reinterpret_cast<RE::BShkbAnimationGraph*>(
				reinterpret_cast<std::uintptr_t>(ctx.character) - offsetof(RE::BShkbAnimationGraph, characterInstance));
			static const auto graphVtable = RE::VTABLE_BShkbAnimationGraph[0].address();
			std::uintptr_t vtable{};
			if (!SafeRead(reinterpret_cast<std::uintptr_t>(graph), &vtable, sizeof(vtable)) || vtable != graphVtable) return false;
			auto* holder = graph->holder;
			return holder && holder == RE::PlayerCharacter::GetSingleton();
		}

		bool IsHoldSelector(std::string_view a_name)
		{
			return a_name.starts_with("JLHA_") && (a_name.ends_with("_PlayerOrNPC_MSG") || a_name.ends_with("_ByType_MSG"));
		}

		bool IsHoldMachine(std::string_view a_name)
		{
			return a_name.starts_with("JLHA_") && a_name.ends_with("Hold_SM");
		}

		struct KnownSwing
		{
			std::string_view clip;
			float start;
		};
		constexpr KnownSwing kKnownSwings[] = {
			{ "1HM_AttackPower", 0.3f },
			{ "1HM_AttackPowerBwdUncropped", 0.6f },
			{ "1HM_AttackPowerFwdUncropped", 0.4f },
			{ "1HM_AttackPowerLeftUncropped", 0.467f },
			{ "1HM_AttackPowerRightUncropped", 0.326f },
			{ "2HM_AttackPower", 0.567f },
			{ "2HM_AttackPowerBwdUncropped", 0.673f },
			{ "2HM_AttackPowerFwdUncropped", 0.8f },
			{ "2HM_AttackPowerLeftUncropped", 0.626f },
			{ "2HM_AttackPowerRightUncropped", 0.827f },
			{ "2HW_AttackPower", 0.567f },
			{ "2HW_AttackPowerBwdUncropped", 0.673f },
			{ "2HW_AttackPowerFwdUncropped", 0.8f },
			{ "2HW_AttackPowerLeftUncropped", 0.626f },
			{ "2HW_AttackPowerRightUncropped", 0.827f },
			{ "DW1HM1HM_PowerAttackStab", 0.3f },
			{ "DW1HM1HM_SpecialAttackPower", 0.3f },
			{ "DWDagDag_SpecialAttackPower", 0.133f },
			{ "DW_AttackPowerForward", 0.4f },
			{ "DW_attackPowerBack", 0.6f },
			{ "DW_attackPowerLeft", 0.326f },
			{ "DW_attackPowerRight", 0.467f },
			{ "H2H_AttackPowerForwardLeftHand", 0.448f },
			{ "H2H_AttackPowerForwardRightHand", 0.448f },
			{ "H2H_AttackRightPowerForward", 0.333f },
		};

		bool SwingClip(std::uintptr_t a_machine, Swing& a_out)
		{
			const auto states = ReadPtr(a_machine + Off::kSMStates);
			std::int32_t count{};
			if (!states) return true;
			if (!SafeRead(a_machine + Off::kSMStates + 8, &count, sizeof(count)) || count != 2) return false;
			for (std::int32_t i = 0; i < count; ++i) {
				const auto info = ReadPtr(states + static_cast<std::size_t>(i) * 8);
				std::int32_t id{ -1 };
				if (!info || !SafeRead(info + Off::kSIStateId, &id, sizeof(id)) || id != 1) continue;
				const auto clip = ReadPtr(info + Off::kSIGenerator);
				static const auto clipVtable = RE::VTABLE_hkbClipGenerator[0].address();
				if (!clip) return true;
				if (ReadPtr(clip) != clipVtable) return false;
				float start{};
				if (SafeRead(clip + offsetof(RE::hkbClipGenerator, startTime), &start, sizeof(start)) && start > 0.0f && start < 2.0f) {
					a_out.clip = NameOf(clip).text;
					a_out.start = start;
				}
				return true;
			}
			return true;
		}

		void OnSelector(std::uintptr_t a_node, const RE::hkbContext& ctx, bool a_on)
		{
			const auto name = NameOf(a_node);
			if (!IsHoldSelector(name.View()) || !ContextIsPlayer(ctx)) return;
			const auto bindings = ReadPtr(a_node + Off::kBindableVBS);
			std::lock_guard lk(g_mutex);
			if (a_on) {
				const auto it = g_unbound.find(a_node);
				if (it == g_unbound.end()) return;
				if (!bindings && it->second.name == name.text && ReadPtr(it->second.bindings) == it->second.vtable) {
					SafeWrite(a_node + Off::kMSGSelected, it->second.selected);
					SafeWrite(a_node + Off::kBindableVBS, it->second.bindings);
					if (Log()) logger::info("Hold power attacks on: {} chooses by itself again", name.text);
				}
				g_unbound.erase(it);
				return;
			}
			if (!bindings) return;
			const auto vtable = ReadPtr(bindings);
			std::int8_t selected{};
			SafeRead(a_node + Off::kMSGSelected, &selected, sizeof(selected));
			if (name.View().ends_with("_PlayerOrNPC_MSG")) selected = 1;

			if (!vtable || !SafeWrite(a_node + Off::kMSGSelected, std::int8_t{ 0 }) || !SafeWrite(a_node + Off::kBindableVBS, std::uintptr_t{ 0 })) return;
			if (g_unbound.size() > 4096) g_unbound.clear();
			g_unbound[a_node] = { bindings, vtable, selected, name.text };
			if (Log()) logger::info("Hold power attacks off: {} -> the game's own power attack", name.text);
		}

		void OnMachine(std::uintptr_t a_node, const RE::hkbContext& ctx, bool a_on)
		{
			const auto name = NameOf(a_node);
			if (!IsHoldMachine(name.View()) || !ContextIsPlayer(ctx)) return;
			std::int32_t start{ -1 };
			if (!SafeRead(a_node + Off::kSMStartStateID, &start, sizeof(start)) || (start != 0 && start != 1)) return;
			std::lock_guard lk(g_mutex);
			if (a_on) {
				if (start == 1) SafeWrite(a_node + Off::kSMStartStateID, std::int32_t{ 0 });
				g_swings.erase(ctx.character);
				return;
			}
			Swing swing;
			if (!SwingClip(a_node, swing)) {
				if (Log()) logger::warn("Hold power attacks off: {} has another layout, left alone (a hold in it is let go at once)", name.text);
				return;
			}
			if (g_swings.size() > 32) g_swings.clear();
			if (start != 1) SafeWrite(a_node + Off::kSMStartStateID, std::int32_t{ 1 });
			if (Log()) logger::info("Hold power attacks off: {} starts with its swing, {} from 0 instead of {:.3f} s", name.text, swing.clip.empty() ? "its clip" : swing.clip.c_str(), swing.start);
			g_swings[ctx.character] = std::move(swing);
			g_haveSwings.store(true);
		}

		void HookedSMActivate(void* node, const RE::hkbContext& ctx)
		{
			const bool on = Enabled();
			if (!on) g_wasOff.store(true);
			if (!on || g_wasOff.load()) OnMachine(reinterpret_cast<std::uintptr_t>(node), ctx, on);
			HavokCtxCall::Call(reinterpret_cast<HavokCtxCall::ClipFn>(g_origSMActivate), static_cast<RE::hkbClipGenerator*>(node), ctx);
		}

		void HookedMSGActivate(void* node, const RE::hkbContext& ctx)
		{
			const bool on = Enabled();
			if (!on) g_wasOff.store(true);
			if (!on || g_wasOff.load()) OnSelector(reinterpret_cast<std::uintptr_t>(node), ctx, on);
			HavokCtxCall::Call(reinterpret_cast<HavokCtxCall::ClipFn>(g_origMSGActivate), static_cast<RE::hkbClipGenerator*>(node), ctx);
		}
	}

	bool Enabled()
	{
		const auto& cfg = GetConfig();
		return cfg.enabled && cfg.holdAttack && !AttackCompat::HoldAside();
	}

	float PowerDelay()
	{
		return Enabled() ? std::max(0.05f, GetConfig().initialPowerAttackDelay) : GamePowerDelay();
	}

	float GamePowerDelay()
	{
		static RE::Setting* setting = [] {
			auto* ini = RE::INISettingCollection::GetSingleton();
			return ini ? ini->GetSetting("fInitialPowerAttackDelay:Controls") : nullptr;
		}();
		return std::max(0.05f, setting && setting->GetType() == RE::Setting::Type::kFloat ? setting->GetFloat() : 0.3f);
	}

	void Install()
	{
		if (g_origSMActivate) return;
		REL::Relocation<std::uintptr_t> sm{ RE::VTABLE_hkbStateMachine[0] };
		REL::Relocation<std::uintptr_t> msg{ RE::VTABLE_hkbManualSelectorGenerator[0] };
		g_origSMActivate = reinterpret_cast<FnNodeActivate>(sm.write_vfunc(0x04, &HookedSMActivate));
		g_origMSGActivate = reinterpret_cast<FnNodeActivate>(msg.write_vfunc(0x04, &HookedMSGActivate));
		logger::info("Hold power attacks: Activate hooks on hkbStateMachine / hkbManualSelectorGenerator installed");
	}

	void OnSettings()
	{
		static int s_last = -1;
		const int now = GetConfig().enabled && GetConfig().holdAttack ? 1 : 0;
		if (std::exchange(s_last, now) == now) return;
		logger::info("Hold power attacks: {}. Power attack after {:.2f} s where VPC decides the press", now ? "on" : "off, the game's own power attacks", PowerDelay());
	}

	bool BeforeClipActivate(RE::hkbClipGenerator* clip, const RE::hkbContext& ctx, float& savedStart)
	{
		const bool on = Enabled();
		if (!clip || (on && !g_haveSwings.load())) return false;
		const char* text = clip->name.c_str();
		if (!text) return false;
		const std::string_view name{ text };
		if (!on && name.starts_with("JLHA_") && name.ends_with("_HoldPose") && ContextIsPlayer(ctx)) {
			g_strayPose.store(true);
			return false;
		}
		if (!g_haveSwings.load() || clip->startTime <= 0.0f) return false;
		std::lock_guard lk(g_mutex);
		const auto it = g_swings.find(ctx.character);
		if (it == g_swings.end()) return false;
		const auto is = [&](std::string_view a_clip, float a_start) { return name == a_clip && std::fabs(clip->startTime - a_start) < 0.002f; };
		if (it->second.clip.empty() ? std::ranges::none_of(kKnownSwings, [&](const KnownSwing& k) { return is(k.clip, k.start); }) :
			!is(it->second.clip, it->second.start)) return false;
		savedStart = clip->startTime;
		clip->startTime = 0.0f;
		return true;
	}

	bool IsSwing(const RE::hkbClipGenerator* clip)
	{
		const char* text = clip ? clip->name.c_str() : nullptr;
		if (!text || clip->startTime <= 0.0f) return false;
		return std::ranges::any_of(kKnownSwings, [&](const KnownSwing& k) { return k.clip == text && std::fabs(clip->startTime - k.start) < 0.002f; });
	}

	bool TakeStrayPose()
	{
		return g_strayPose.exchange(false);
	}
}
