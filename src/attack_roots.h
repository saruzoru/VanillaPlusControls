// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once

#include "config.h"

namespace VPC::AttackRoots
{
	using Function = RE::FUNCTION_DATA::FunctionID;
	using Op = RE::CONDITION_ITEM_DATA::OpCode;

	struct Test
	{
		Function function;
		Op op;
		float value;
		const char* variable{ nullptr };
		char axis{ 0 };
	};

	struct Root
	{
		RE::FormID id;
		const char* what;
		std::vector<std::vector<Test>> out;
	};

	inline bool Copy(const void* a_from, void* a_to, std::size_t a_size) noexcept
	{
		if (reinterpret_cast<std::uintptr_t>(a_from) < 0x10000) return false;
		__try {
			std::memcpy(a_to, a_from, a_size);
			return true;
		} __except (1) {
			return false;
		}
	}

	inline bool Says(const void* a_param, std::string_view a_name)
	{
		const auto same = [&](const void* a_text) {
			char text[32]{};
			return a_name.size() + 1 < sizeof(text) && Copy(a_text, text, a_name.size() + 1) && _stricmp(text, a_name.data()) == 0;
		};
		const void* inner = nullptr;
		return same(a_param) || (Copy(a_param, &inner, sizeof(inner)) && same(inner));
	}

	inline bool Same(const RE::TESConditionItem& a_item, const Test& a_test)
	{
		const auto& d = a_item.data;
		if (d.functionData.function != a_test.function || d.flags.global || d.flags.opCode != a_test.op || d.object != RE::CONDITIONITEMOBJECT::kSelf) return false;
		if (std::abs(d.comparisonValue.f - a_test.value) > 0.01f) return false;
		if (a_test.variable) return Says(d.functionData.params[0], a_test.variable);
		return !a_test.axis || static_cast<char>(reinterpret_cast<std::uintptr_t>(d.functionData.params[0])) == a_test.axis;
	}

	inline int Open(RE::TESIdleForm& a_idle, const Root& a_root)
	{
		int taken = 0;
		for (auto** at = &a_idle.conditions.head; *at;) {
			auto* last = *at;
			int size = 1;
			for (; last->data.flags.isOR && last->next; ++size) last = last->next;
			const bool out = std::ranges::any_of(a_root.out, [&](const auto& a_group) {
				if (std::ssize(a_group) != size) return false;
				const auto* item = *at;
				return std::ranges::all_of(a_group, [&](const Test& t) { return Same(*std::exchange(item, item->next), t); });
			});
			if (out) {
				*at = last->next;
				taken += size;
			} else {
				at = &last->next;
			}
		}
		return taken;
	}

	inline bool Ours(const RE::TESFile* a_file) { return a_file && _stricmp(a_file->fileName, "VanillaPlusControls.esp") == 0; }

	inline std::string EventInFile(const char* a_plugin, RE::FormID a_id)
	{
		struct Head
		{
			char type[4];
			std::uint32_t size, flags, id;
			char rest[8];
		};
		static_assert(sizeof(Head) == 24);
		Head head{};
		std::ifstream f(std::string("Data/") + a_plugin, std::ios::binary);
		if (!f.read(reinterpret_cast<char*>(&head), sizeof(head))) return {};
		f.seekg(head.size, std::ios::cur);
		while (f.read(reinterpret_cast<char*>(&head), sizeof(head)) && std::memcmp(head.type, "GRUP", 4) == 0 && head.size >= sizeof(head)) {
			if (std::memcmp(&head.flags, "IDLE", 4) != 0) {
				f.seekg(head.size - sizeof(head), std::ios::cur);
				continue;
			}
			std::string group(head.size - sizeof(head), '\0');
			if (!f.read(group.data(), static_cast<std::streamsize>(group.size()))) return {};
			for (std::size_t at = 0; at + sizeof(head) <= group.size(); at += head.size) {
				std::memcpy(&head, group.data() + at, sizeof(head));
				at += sizeof(head);
				if (head.size > group.size() - at) return {};
				if (head.id != a_id || (head.flags & 0x40000) != 0) continue;
				for (std::size_t part = at; part + 6 <= at + head.size;) {
					std::uint16_t size = 0;
					std::memcpy(&size, group.data() + part + 4, sizeof(size));
					if (part + 6 + size > at + head.size) return {};
					if (std::memcmp(group.data() + part, "ENAM", 4) == 0) return std::string(group.data() + part + 6, strnlen(group.data() + part + 6, size));
					part += 6 + size;
				}
				return {};
			}
			return {};
		}
		return {};
	}

	inline void TakeEvent(RE::TESIdleForm& a_idle, const RE::TESFileArray& a_files)
	{
		if (a_idle.GetFormID() > 0xFFFFFF || a_idle.animEventName.empty()) return;
		const auto* before = a_files[a_files.size() - 2];
		for (const char* game : { "Skyrim.esm", "Update.esm", "Dawnguard.esm", "HearthFires.esm", "Dragonborn.esm" }) {
			if (!before || _stricmp(before->fileName, game) == 0) return;
		}
		const auto event = EventInFile(before->fileName, a_idle.GetFormID());
		if (event.empty() || _stricmp(event.c_str(), a_idle.animEventName.c_str()) == 0) return;
		logger::info("Attack records: {:06X} sends {} as in {}, not {}", a_idle.GetFormID(), event, before->fileName, a_idle.animEventName.c_str());
		a_idle.animEventName = event;
	}

	inline void TakeDirections(RE::TESIdleForm& a_idle)
	{
		constexpr const char* bfco = "SCSI-ACTbfco-Main.esp";
		auto* setting = RE::TESDataHandler::GetSingleton()->LookupForm<RE::TESGlobal>(0x84E, bfco);
		const char* name = setting ? setting->GetFormEditorID() : nullptr;
		if (!name || _stricmp(name, "bfcoTG_DirPowerAttack") != 0) return;

		if (auto* list = a_idle.parentIdle && a_idle.parentIdle->Is(RE::FormType::Idle) ? a_idle.parentIdle->childIdles : nullptr) {
			const auto rank = [&](const RE::TESForm* a_form) {
				const auto* file = a_form->GetFile(0);
				return Ours(file) ? 0 : file && _stricmp(file->fileName, bfco) == 0 ? 1 : 2;
			};
			std::vector<RE::TESForm**> places;
			for (std::uint32_t i = 0; i < list->capacity() && places.size() < list->size(); ++i) {
				if (list->begin()[i]) places.push_back(list->begin() + i);
			}
			std::vector<RE::TESForm*> order;
			for (auto** place : places) order.push_back(*place);
			std::stable_sort(order.begin(), order.end(), [&](const RE::TESForm* a, const RE::TESForm* b) { return rank(a) < rank(b); });
			for (std::size_t i = 0; i < order.size(); ++i) *places[i] = order[i];
			logger::info("Attack records: {} directional power attacks of BFCO go before the game's", std::count_if(order.begin(), order.end(), [&](const RE::TESForm* f) { return rank(f) == 1; }));
		}

		auto* standing = a_idle.conditions.head;
		if (!standing || standing->next || !Same(*standing, { Function::kGetMovementDirection, Op::kEqualTo, 0.0f })) return;
		const auto more = [&](Function a_function, void* a_param) {
			auto* item = new RE::TESConditionItem(*standing);
			item->data.functionData.function = a_function;
			item->data.functionData.params[0] = a_param;
			return item;
		};
		auto* off = more(Function::kGetGlobalValue, setting);
		auto* again = more(Function::kGetMovementDirection, nullptr);
		auto* third = more(Function::kIsPC1stPerson, nullptr);
		standing->data.flags.isOR = again->data.flags.isOR = true;
		standing->next = off;
		off->next = again;
		again->next = third;
		logger::info("Attack records: BFCO's setting for directional power attacks counts, now {}", setting->value);
	}

	inline void TakeNoFall()
	{
		auto* fall = RE::TESForm::LookupByID<RE::TESIdleForm>(0x0A790E);
		const auto* land = RE::TESForm::LookupByID<RE::TESIdleForm>(0x0A790F);
		if (!fall || !land || !Ours(fall->GetFile())) return;
		for (const auto* item = land->conditions.head; item; item = item->next) {
			if (!Same(*item, { Function::kGetGraphVariableInt, Op::kEqualTo, 0.0f, "ADTF_ShouldDelay" })) continue;
			auto* more = new RE::TESConditionItem(*item);
			more->next = nullptr;
			more->data.flags.isOR = false;
			auto** at = &fall->conditions.head;
			while (*at) at = &(*at)->next;
			*at = more;
			logger::info("Air attacks: FallRoot: no fall while an attack of BFCO runs, as in its own version");
			return;
		}
	}

	inline void OnDataLoaded()
	{
		const Root roots[]{
			{ 0x088302, "JumpRoot (attacks in a jump)",
				{ { { Function::kIsCasting, Op::kEqualTo, 0.0f } }, { { Function::kIsAttacking, Op::kEqualTo, 0.0f } },
					{ { Function::kGetGraphVariableInt, Op::kEqualTo, 0.0f, "IsEquipping" } }, { { Function::kGetGraphVariableInt, Op::kEqualTo, 0.0f, "IsUnequipping" } } } },
			{ 0x0A790E, "FallRoot (attacks in a fall)",
				{ { { Function::kIsCasting, Op::kEqualTo, 0.0f }, { Function::kGetVelocity, Op::kLessThan, -1000.0f, nullptr, 'Z' } } } },
			{ 0x050CA5, "DualAttackRoot (dual attacks)", { { { Function::kGetGraphVariableInt, Op::kEqualTo, 0.0f, "bInJumpState" } } } },
		};
		const auto& cfg = GetConfig();
		for (const auto& root : roots) {
			auto* idle = RE::TESForm::LookupByID<RE::TESIdleForm>(root.id);
			const auto* file = idle ? idle->GetFile() : nullptr;
			if (!file || Ours(file)) continue;
			if (cfg.enabled && cfg.jumpAttacks) logger::info("Air attacks: {} from {}: {} conditions taken out in memory", root.what, file->fileName, Open(*idle, root));
			else logger::info("Air attacks: {} comes from {}, left as it is (bJumpAttacks=0)", root.what, file->fileName);
		}

		auto* data = RE::TESDataHandler::GetSingleton();
		if (!data) return;
		std::string others;
		int count = 0;
		for (auto* idle : data->GetFormArray<RE::TESIdleForm>()) {
			const auto* files = idle ? idle->sourceFiles.array : nullptr;
			if (!files || files->size() < 2) continue;
			if (Ours(files->back())) {
				if (cfg.enabled && cfg.packPowerAttacks) TakeEvent(*idle, *files);
				continue;
			}
			if (std::ranges::any_of(roots, [&](const auto& r) { return r.id == idle->GetFormID(); })) continue;
			if (std::none_of(files->begin(), files->end(), [](const auto* f) { return Ours(f); })) continue;
			others += fmt::format("{}{:06X} from {}", count++ ? ", " : "", idle->GetFormID() & 0xFFFFFF, files->back()->fileName);
		}
		if (count) logger::info("Attack records: {} of VPC's come from another plugin: {}", count, others);
		TakeNoFall();
		auto* standing = RE::TESForm::LookupByID<RE::TESIdleForm>(0x019B26);
		if (standing && cfg.enabled && cfg.packPowerAttacks) TakeDirections(*standing);
	}
}
