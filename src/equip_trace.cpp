// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "equip_trace.h"

#include "config.h"
#include "offsets.h"

extern "C"
{
	__declspec(dllimport) unsigned short __stdcall RtlCaptureStackBackTrace(unsigned long a_skip, unsigned long a_count, void** a_frames, unsigned long* a_hash);
	__declspec(dllimport) void* __stdcall RtlPcToFileHeader(void* a_pc, void** a_base);
}

namespace VPC::EquipTrace
{
	namespace
	{
		using InnerFn = void (*)(RE::ActorEquipManager*, RE::Actor*, RE::TESBoundObject*, std::uint64_t);
		using OuterFn = void (*)(RE::ActorEquipManager*, RE::Actor*, RE::TESBoundObject*, RE::ExtraDataList*, std::uint32_t,
			const RE::BGSEquipSlot*, bool, bool, bool, bool);

		InnerFn g_origEquipInner = nullptr;
		InnerFn g_origUnequipInner = nullptr;
		OuterFn g_origEquipMenu = nullptr;

		std::string ModuleOf(void* a_pc)
		{
			void* base = nullptr;
			if (!RtlPcToFileHeader(a_pc, &base) || !base) {
				return "?";
			}
			char path[512]{};
			const auto len = GetModuleFileNameA(static_cast<HMODULE>(base), path, static_cast<std::uint32_t>(sizeof(path) - 1));
			std::string_view name{ path, len };
			if (const auto slash = name.find_last_of("\\/"); slash != std::string_view::npos) {
				name.remove_prefix(slash + 1);
			}
			return std::format("{}+{:X}", name, reinterpret_cast<std::uintptr_t>(a_pc) - reinterpret_cast<std::uintptr_t>(base));
		}

		std::string Callers()
		{
			void* frames[14]{};
			const auto n = RtlCaptureStackBackTrace(2, 14, frames, nullptr);
			std::string out;
			for (unsigned short i = 0; i < n; ++i) {
				if (!out.empty()) out += " < ";
				out += ModuleOf(frames[i]);
			}
			return out;
		}

		std::string Name(const RE::TESForm* a_form)
		{
			if (!a_form) return "nothing";
			const char* n = a_form->GetName();
			return std::format("{} [{:08X}]", (n && n[0]) ? n : "(no name)", a_form->GetFormID());
		}

		std::string State(RE::Actor* a_actor)
		{
			const auto* st = a_actor->AsActorState();
			const auto* race = a_actor->GetRace();
			return std::format("R={} L={} weaponState={} race={} thread={}", Name(a_actor->GetEquippedObject(false)),
				Name(a_actor->GetEquippedObject(true)), st ? static_cast<int>(st->GetWeaponState()) : -1,
				race ? race->GetFormEditorID() : "?", ::GetCurrentThreadId());
		}

		void EquipInnerThunk(RE::ActorEquipManager* a_mgr, RE::Actor* a_actor, RE::TESBoundObject* a_object, std::uint64_t a_unk)
		{
			if (a_actor && a_object && a_actor->IsPlayerRef()) {
				logger::info("Equip trace: EQUIP call {} | {} | {}", Name(a_object), State(a_actor), Callers());
			}
			g_origEquipInner(a_mgr, a_actor, a_object, a_unk);
		}

		void UnequipInnerThunk(RE::ActorEquipManager* a_mgr, RE::Actor* a_actor, RE::TESBoundObject* a_object, std::uint64_t a_unk)
		{
			if (a_actor && a_object && a_actor->IsPlayerRef()) {
				logger::info("Equip trace: UNEQUIP call {} | {} | {}", Name(a_object), State(a_actor), Callers());
			}
			g_origUnequipInner(a_mgr, a_actor, a_object, a_unk);
		}

		void EquipMenuThunk(RE::ActorEquipManager* a_mgr, RE::Actor* a_actor, RE::TESBoundObject* a_object, RE::ExtraDataList* a_extra,
			std::uint32_t a_count, const RE::BGSEquipSlot* a_slot, bool a_queue, bool a_force, bool a_sounds, bool a_applyNow)
		{
			if (a_actor && a_object && a_actor->IsPlayerRef()) {
				logger::info("Equip trace: EQUIP call (menu / hotkey site) {} slot={:08X} | {} | {}", Name(a_object),
					a_slot ? a_slot->GetFormID() : 0u, State(a_actor), Callers());
			}
			g_origEquipMenu(a_mgr, a_actor, a_object, a_extra, a_count, a_slot, a_queue, a_force, a_sounds, a_applyNow);
		}

		template <class Fn>
		Fn Chain(const char* a_name, std::uintptr_t a_site, Fn a_thunk)
		{
			if (*reinterpret_cast<const std::uint8_t*>(a_site) != 0xE8) {
				logger::warn("Equip trace: {} NOT installed, no CALL at {:X}", a_name, a_site);
				return nullptr;
			}
			const auto prev = SKSE::GetTrampoline().write_call<5>(a_site, a_thunk);
			logger::info("Equip trace: {} installed at {:X} (previous target {:X}, {})", a_name, a_site, prev,
				Offsets::IsInsideGameImage(prev) ? "game" : "another plugin");
			return reinterpret_cast<Fn>(prev);
		}

		class EquipSink final : public RE::BSTEventSink<RE::TESEquipEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::TESEquipEvent* a_event, RE::BSTEventSource<RE::TESEquipEvent>*) override
			{
				if (a_event && a_event->actor && a_event->actor->IsPlayerRef()) {
					auto* pc = RE::PlayerCharacter::GetSingleton();
					logger::info("Equip trace: EVENT {} {} | {} | {}", a_event->equipped ? "equipped" : "unequipped",
						Name(RE::TESForm::LookupByID(a_event->baseObject)), pc ? State(pc) : std::string{}, Callers());
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
	}

	void AttackExit(const RE::BSFixedString& event, bool accepted)
	{
		if (!GetConfig().logDiagnostics || !event.c_str()) return;
		if (event != "attackStop" && event != "PowerAttackStop" && event != "recoilStart" &&
			event != "recoilLargeStart" && event != "Collision_Recoil") return;
		static std::atomic_uint logged{};
		if (logged.fetch_add(1) < 64)
			logger::info("Player attack exit: {} accepted={} | {}", event.c_str(), accepted, Callers());
	}

	void OnDataLoaded()
	{
		if (!GetConfig().equipTrace || REL::Module::IsVR()) return;

		g_origEquipInner = Chain("EquipObject inner call", RELOCATION_ID(37938, 38894).address() + REL::Relocate(0xE5, 0x170), &EquipInnerThunk);
		g_origUnequipInner = Chain("UnequipObject inner call", RELOCATION_ID(37945, 38901).address() + REL::Relocate(0x138, 0x1B9), &UnequipInnerThunk);
		g_origEquipMenu = Chain("EquipObject menu call", RELOCATION_ID(37951, 38907).address() + REL::Relocate(0x2E0, 0x2E0), &EquipMenuThunk);
		if (auto* holder = RE::ScriptEventSourceHolder::GetSingleton()) {
			static EquipSink sink;
			holder->AddEventSink<RE::TESEquipEvent>(&sink);
			logger::info("Equip trace: TESEquipEvent sink registered");
		}
	}
}
