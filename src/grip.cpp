// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#undef GetObject
#include "grip.h"
#include <RE/B/BSLight.h>
#include <RE/N/NiLight.h>

#include "config.h"
#include "custom_keys.h"
#include "dodge_sneak.h"
#include "dual_mounted.h"
#include "havok_pose_engine.h"
#include "human_body.h"
#include "keys.h"
#include "mounted_left_swing.h"
#include "movement_sprint_jump.h"
#include "offsets.h"
#include "player_step.h"

namespace VPC::Grip
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		constexpr RE::FormID kUnarmed = 0x000001F4;
		constexpr float kBlend = 0.28f;
		constexpr float kMeleeBlend = 0.095f;
		constexpr float kReadyBlend = 0.055f;
		constexpr float kSettleMax = 2.0f;
		constexpr float kLoadMax = 8.0f;
		constexpr RE::FormID kBothHands = 0x00013F45;
		constexpr RE::FormID kIronWarhammer = 0x00013981;
		constexpr RE::FormID kIronMace = 0x00013982;
		constexpr RE::FormID kBluntSwing = 0x00105D43, kBluntBash = 0x000193C7;
		constexpr RE::FormID kBluntImpact = 0x000193B7, kBluntImpactTwo = 0x000E4CB0;
		constexpr RE::FormID kSwordKeyword = 0x0001E711, kWarAxeKeyword = 0x0001E712, kMaceKeyword = 0x0001E714, kStaffKeyword = 0x0001E716;
		constexpr RE::FormID kGreatswordKeyword = 0x0006D931, kBattleaxeKeyword = 0x0006D932, kWarhammerKeyword = 0x0006D930;

		std::recursive_mutex g_lock;

		struct Swap
		{
			bool active{ false };
			bool staff{ false };
			bool dual{ false };
			bool left{ false };
			RE::TESObjectWEAP* original{ nullptr };
			RE::TESObjectWEAP* second{ nullptr };
			RE::InventoryEntryData* entry{ nullptr };
			RE::InventoryEntryData* wasEntry[2]{};
			RE::TESForm* wasObject[2]{};
			bool charge{ false };
			float rightCharge{ 0.0f }, leftCharge{ 0.0f };
		};
		Swap g_swap;

		struct Shadow
		{
			RE::TESObjectWEAP* weapon{};
			std::atomic<RE::FormID> id{};
			std::atomic<const void*> form{};
			std::atomic<RE::TESObjectWEAP*> real{}, active{};
			std::atomic_bool left{};
			std::atomic_int extra{};

			void Bind(RE::TESObjectWEAP* item, bool wornLeft)
			{
				left = wornLeft;
				real = item;
				active = item;
			}
		};
		Shadow g_main, g_second;

		Shadow* ShadowOf(const void* object)
		{
			if (!object) return nullptr;
			if (object == g_main.form.load(std::memory_order_relaxed)) return &g_main;
			if (object == g_second.form.load(std::memory_order_relaxed)) return &g_second;
			return nullptr;
		}

		bool g_hooksOk = false;
		std::atomic_bool g_two{ false }, g_staff{ false };

		std::atomic<int> g_kind{ 0 };
		std::atomic<float> g_hands{ 0.0f }, g_toWeapon{ 0.0f }, g_staffAt[2]{}, g_secondAt[2]{};
		float g_handsT = 0.0f, g_toWeaponT = 0.0f;
		bool g_nodeMoved = false;

		using EquippedFn = void (*)(RE::PlayerCharacter*, bool);
		EquippedFn g_prevEquipped{ nullptr };
		std::atomic<std::uint64_t> g_quiet{ 0 };
		std::atomic<std::int64_t> g_strideUntil{ 0 };
		Clock::time_point g_movesUntil{};

		struct Settle
		{
			struct View
			{
				RE::BSTSmartPointer<RE::BShkbAnimationGraph> graph;
				float original{};
			};
			std::array<View, 2> views{};
			float fade{ kBlend }, exitAt{ -1.0f };
			bool timingClosed{};
			bool on{ false };
			bool melee{ false };
			std::uint64_t motion{};
			std::uint64_t next{};
			bool fist{ false };
			bool stride{ false };
			bool two{ false };
			bool sawEquip{ false };
			bool forced{ false };
			bool sprint{ false };
			bool late{ false };
			bool plain{ false };
			bool lost{ false };
			bool run{ false };
			bool shown{ false };
			bool owed{ false };
			std::array<RE::FormID, 2> hands{};
			int right{ 0 }, left{ 0 };
			int frames{ 0 }, outs{ 0 }, calm{ 0 };
			float t{ 0.0f };

			void SetOut()
			{
				if (!next) return;
				motion = std::exchange(next, 0);
				stride = true;
				g_movesUntil = Clock::now() + std::chrono::milliseconds(400);
			}

			void SyncHandTypes(RE::PlayerCharacter* pc)
			{
				if (!motion || right < 1 || right > 6 || left < 0 || left > 6) return;
				RE::BSTSmartPointer<RE::BSAnimationGraphManager> manager;
				if (!pc->GetAnimationGraphManager(manager) || !manager) return;
				for (auto& graph : manager->graphs) {
					int r = -1, l = -1, state = -1;
					if (!graph || !graph->GetGraphVariableInt("currentDefaultState", state) || (state != 1 && state != 10) ||
						!graph->GetGraphVariableInt("iRightHandType", r) || !graph->GetGraphVariableInt("iLeftHandType", l)) continue;
					if (r != right) Offsets::SetGraphVariableInt(graph.get(), "iRightHandType", right);
					if (l != left) Offsets::SetGraphVariableInt(graph.get(), "iLeftHandType", left);
				}
			}

			void QuickExit(RE::PlayerCharacter* pc)
			{
				if (timingClosed || views.back().graph) return;
				if (exitAt < 0.0f) exitAt = t;
				RE::BSTSmartPointer<RE::BSAnimationGraphManager> manager;
				if (!pc->GetAnimationGraphManager(manager) || !manager) return;
				const RE::BSFixedString blend("blendDefault");
				std::size_t n = views.front().graph ? 1 : 0;
				for (auto& graph : manager->graphs) {
					if (n == views.size()) break;
					if (!graph || graph.get() == views.front().graph.get()) continue;
					int r = -1, l = -1, state = -1;
					float value = 0.0f;
					if (!graph->GetGraphVariableInt("currentDefaultState", state) || state != 10 ||
						!graph->GetGraphVariableInt("iRightHandType", r) || r != right ||
						!graph->GetGraphVariableInt("iLeftHandType", l) || l != left ||
						!graph->GetGraphVariableFloat(blend, value) || !(value > kReadyBlend && value <= 0.5f)) continue;
					if (Offsets::SetGraphVariableFloat(graph.get(), blend, kReadyBlend)) views[n++] = { graph, value };
				}
			}

			void RestoreTiming()
			{
				timingClosed = true;
				for (auto& view : views) {
					if (!view.graph) continue;
					const RE::BSFixedString blend("blendDefault");
					float current = 0.0f;
					if (view.graph->GetGraphVariableFloat(blend, current) && current == kReadyBlend)
						Offsets::SetGraphVariableFloat(view.graph.get(), blend, view.original);
					view = {};
				}
			}

			void Stop()
			{
				RestoreTiming();
				on = false;
				g_strideUntil.store(0);
				if (std::exchange(sprint, false)) g_quiet.store(0);
			}
		};
		Settle g_settle;

		std::atomic_bool g_showExit{ false };
		std::atomic_bool g_sheathe{ false };
		float g_waitSheathe = 0.0f;
		RE::FormID g_saved = 0;
		std::atomic<RE::FormID> g_remember{ 0 };
		struct SpellHands
		{
			RE::AIProcess* owner{};
			RE::FormID id[2]{};
		};
		SpellHands g_spells, g_resume;
		std::atomic_bool g_fists{ false };
		struct HandArt
		{
			RE::NiPointer<RE::NiNode> node;
			RE::NiPointer<RE::NiLight> light;
			float fade{};
			bool culled{};
		};
		HandArt g_art[2];

		struct Key
		{
			bool down{ false };
			bool taken{ false };
			bool done{ false };
			bool told{ false };
			bool waits{ false };
			bool own{ false };
			bool afterSwing{ false };
			bool meleeTap{ false };
			RE::FormID melee{};
			bool two{ false }, fists{ false };
			float duration{ 0.0f }, swingTime{ 0.0f }, recovery{ 0.0f }, age{ 0.0f };
			std::array<RE::FormID, 2> hands{};
			int held{ 0 };
			int frames{ 0 };
			const char* why{ nullptr };
			const char* say{ nullptr };
			RE::PlayerInputHandler* handler{ nullptr };
			RE::INPUT_DEVICE device{};
			std::uint32_t code{ 0 };
			Clock::time_point at{}, last{};
			float quiet{ 0.0f };
		};
		Key g_key, g_request;
		bool g_toldOff = false;
		std::map<std::string_view, int> g_toldHands;

		bool Logs()
		{
			static std::atomic_int s_lines{ 0 };
			return GetConfig().logDiagnostics && s_lines.fetch_add(1) < 600;
		}

		std::string Name(const RE::TESForm* a_form)
		{
			if (!a_form) return "nothing";
			const char* n = a_form->GetName();
			return std::format("{} [{:08X}]", n && n[0] ? n : "(no name)", a_form->GetFormID());
		}

		bool EmptyHand(const RE::TESForm* a_form) { return !a_form || a_form->GetFormID() == kUnarmed; }

		bool HandSpell(const RE::TESForm* a_form)
		{
			const auto* spell = a_form && a_form->Is(RE::FormType::Spell) ? a_form->As<RE::SpellItem>() : nullptr;
			return spell && spell->GetSpellType() == RE::MagicSystem::SpellType::kSpell && !spell->IsTwoHanded();
		}

		bool CompanionWeapon(const RE::TESForm* form)
		{
			const auto* w = form ? form->As<RE::TESObjectWEAP>() : nullptr;
			return w && !w->IsBound() && (w->IsOneHandedSword() || w->IsOneHandedAxe() || w->IsOneHandedMace() || w->IsOneHandedDagger());
		}

		RE::TESObjectWEAP* CompanionStaff(RE::TESForm* form)
		{
			auto* w = form ? form->As<RE::TESObjectWEAP>() : nullptr;
			return w && w->IsStaff() && !w->IsBound() ? w : nullptr;
		}

		bool CanGripBeside(const RE::TESObjectWEAP* a_weapon, RE::TESForm* a_other)
		{
			return EmptyHand(a_other) || (a_weapon->IsStaff() && (HandSpell(a_other) || CompanionWeapon(a_other) || CompanionStaff(a_other)));
		}

		bool SpellPair(const RE::PlayerCharacter* pc)
		{
			return HandSpell(pc->GetEquippedObject(true)) && HandSpell(pc->GetEquippedObject(false));
		}

		bool ToFists(RE::PlayerCharacter* pc, const SpellHands* expected = nullptr)
		{
			std::lock_guard lk(g_lock);
			auto* p = pc->GetActorRuntimeData().currentProcess;
			if (!p || g_two || g_fists || !SpellPair(pc)) return false;
			SpellHands next{ p, { p->equippedObjects[0]->GetFormID(), p->equippedObjects[1]->GetFormID() } };
			if (expected && (expected->owner != p || expected->id[0] != next.id[0] || expected->id[1] != next.id[1])) return false;
			g_spells = next;
			p->equippedObjects[0] = p->equippedObjects[1] = nullptr;
			g_remember = 0;
			g_showExit = false;
			g_fists = true;
			if (Logs()) logger::info("Grip: fists, spells L={:08X} R={:08X}", next.id[0], next.id[1]);
			return true;
		}

		bool RestoreSpells(RE::PlayerCharacter* pc, const char* why)
		{
			std::lock_guard lk(g_lock);
			if (!g_fists.exchange(false)) return false;
			const auto hands = std::exchange(g_spells, SpellHands{});
			auto* p = pc ? pc->GetActorRuntimeData().currentProcess : nullptr;
			if (!p || p != hands.owner) return false;
			for (int i = 0; i < 2; ++i) {
				if (!p->equippedObjects[i]) p->equippedObjects[i] = RE::TESForm::LookupByID<RE::SpellItem>(hands.id[i]);
			}
			if (Logs()) logger::info("Grip: spells back ({}), left {}, right {}", why, Name(p->equippedObjects[0]), Name(p->equippedObjects[1]));
			return true;
		}

		void SpellArt(RE::PlayerCharacter* pc)
		{
			if (!g_fists && !g_staff && !g_art[0].node && !g_art[1].node && !g_art[0].light && !g_art[1].light) return;
			unsigned mask = 0;
			if (pc && GetConfig().hideStanceSpellGlow) {
				std::lock_guard lk(g_lock);
				if (g_fists) mask = 3;
				else if (g_swap.active && g_swap.staff) {
					const auto i = g_swap.left ? 1 : 0;
					mask = g_swap.second || HandSpell(g_swap.wasObject[i]) ? 3u : (1u << (1 - i));
				}
			}
			for (int i = 0; i < 2; ++i) {
				auto& art = g_art[i];
				auto* c = mask & (1u << i) ? static_cast<RE::ActorMagicCaster*>(pc->GetMagicCaster(i ? RE::MagicSystem::CastingSource::kRightHand : RE::MagicSystem::CastingSource::kLeftHand)) : nullptr;
				auto* node = c ? c->castingArtData.attachedArt.get() : nullptr;
				if (art.node.get() != node) {
					if (art.node) art.node->SetAppCulled(art.culled);
					art.node.reset(node);
					art.culled = node && node->GetAppCulled();
					if (Logs()) logger::info("Grip: spell glow hand {} {}", i, node ? "hidden" : "restored");
				}
				if (node && !node->GetAppCulled()) node->SetAppCulled(true);
				auto* light = c && c->light ? c->light->light.get() : nullptr;
				if (art.light.get() != light) {
					if (art.light && art.light->GetLightRuntimeData().fade == 0.0f) art.light->GetLightRuntimeData().fade = art.fade;
					art.light.reset(light);
					art.fade = 0.0f;
				}
				if (light) {
					auto& fade = light->GetLightRuntimeData().fade;
					if (fade != 0.0f) art.fade = std::exchange(fade, 0.0f);
				}
			}
		}

		int GraphInt(const RE::PlayerCharacter* a_pc, const char* a_name)
		{
			std::int32_t v = -1;
			return a_pc->GetGraphVariableInt(a_name, v) ? v : -1;
		}

		bool GraphBool(const RE::PlayerCharacter* a_pc, const char* a_name)
		{
			bool v = false;
			return a_pc->GetGraphVariableBool(a_name, v) && v;
		}

		void SetGraphInts(RE::PlayerCharacter* a_pc, const char* a_name, int a_value)
		{
			RE::BSTSmartPointer<RE::BSAnimationGraphManager> manager;
			if (!a_pc->GetAnimationGraphManager(manager) || !manager) return;
			const RE::BSFixedString name(a_name);
			for (auto& graph : manager->graphs) Offsets::SetGraphVariableInt(graph.get(), name, a_value);
		}

		GripCore::Kind KindOf(const RE::TESObjectWEAP* a_weapon)
		{
			return a_weapon->IsStaff() ? GripCore::Kind::kStaff : a_weapon->IsOneHandedSword() ? GripCore::Kind::kSword : GripCore::Kind::kShaft;
		}

		bool MakeShadow(Shadow& shadow)
		{
			if (!shadow.weapon) {
				auto* factory = RE::IFormFactory::GetConcreteFormFactoryByType<RE::TESObjectWEAP>();
				shadow.weapon = factory ? factory->Create() : nullptr;
				if (!shadow.weapon) {
					logger::error("Grip: the game made no weapon form, both-handed grip is not available");
					return false;
				}
				shadow.form.store(shadow.weapon);
			}
			if (shadow.id) return true;

			for (RE::FormID id = 0xFFF5C0D0; id < 0xFFF5C1D0; ++id) {
				if (id == g_main.id || id == g_second.id || RE::TESForm::LookupByID(id)) continue;
				shadow.weapon->SetFormID(id, false);
				shadow.id = id;
				return true;
			}
			return false;
		}

		void FillShadow(Shadow& shadow, RE::TESObjectWEAP* a_from, bool dual)
		{
			const auto& cfg = GetConfig();
			auto& to = *shadow.weapon;
			const auto kind = KindOf(a_from);
			const bool staff = kind == GripCore::Kind::kStaff;
			to.formFlags = a_from->formFlags;
			to.boundData = a_from->boundData;
			to.fullName = a_from->fullName;
			to.SetModel(a_from->GetModel());
			to.formEnchanting = staff ? nullptr : a_from->formEnchanting;
			to.castingType = a_from->castingType;
			to.amountofEnchantment = staff ? std::uint16_t{ 0 } : a_from->amountofEnchantment;
			to.value = a_from->value;
			to.weight = a_from->weight;
			to.SetEquipSlot(dual ? a_from->GetEquipSlot() : RE::TESForm::LookupByID<RE::BGSEquipSlot>(kBothHands));
			to.pickupSound = a_from->pickupSound;
			to.putdownSound = a_from->putdownSound;
			to.blockBashImpactDataSet = a_from->blockBashImpactDataSet;
			to.altBlockMaterialType = a_from->altBlockMaterialType;

			auto* const ranged = to.weaponData.rangedData;
			const auto* melee = staff ? RE::TESForm::LookupByID<RE::TESObjectWEAP>(dual ? kIronMace : kIronWarhammer) : nullptr;
			const auto* base = melee ? melee : a_from;
			to.weaponData = base->weaponData;
			to.weaponData.rangedData = ranged;
			if (ranged && base->weaponData.rangedData) *ranged = *base->weaponData.rangedData;
			to.criticalData = base->criticalData;
			to.attackSound = a_from->attackSound;
			to.attackSound2D = a_from->attackSound2D;
			to.attackLoopSound = base->attackLoopSound;
			to.attackFailSound = a_from->attackFailSound;
			to.idleSound = a_from->idleSound;
			to.equipSound = a_from->equipSound;
			to.unequipSound = a_from->unequipSound;
			to.impactDataSet = a_from->impactDataSet;
			to.firstPersonModelObject = a_from->firstPersonModelObject;
			to.templateWeapon = staff ? nullptr : a_from->templateWeapon;
			to.soundLevel = a_from->soundLevel;

			to.weaponData.animationType = kind == GripCore::Kind::kSword ? RE::WEAPON_TYPE::kTwoHandSword : RE::WEAPON_TYPE::kTwoHandAxe;
			to.weaponData.skill = RE::ActorValue::kTwoHanded;
			if (staff) {
				if (dual) {
					to.weaponData.animationType = RE::WEAPON_TYPE::kOneHandMace;
					to.weaponData.skill = RE::ActorValue::kOneHanded;
				}
				to.castingType = base->castingType;
				to.attackDamage = static_cast<std::uint16_t>(std::lround(std::clamp(cfg.staffMeleeDamage * (dual ? 0.7f : 1.0f), 1.0f, 200.0f)));
				to.weaponData.speed = std::clamp(cfg.staffMeleeSpeed * (dual ? 1.2f : 1.0f), 0.3f, 1.5f);
				to.weaponData.reach = dual ? 1.15f : 1.3f;
				to.weaponData.staggerValue = dual ? 0.75f : 1.0f;
				to.weaponData.resistance = RE::ActorValue::kNone;
				to.criticalData.effect = nullptr;
				to.criticalData.damage = static_cast<std::uint16_t>(to.attackDamage / 2);
				to.criticalData.prcntMult = 1.0f;
				if (melee) {
					to.blockBashImpactDataSet = melee->blockBashImpactDataSet;
					to.altBlockMaterialType = melee->altBlockMaterialType;
					to.impactDataSet = melee->impactDataSet;
					to.attackSound = melee->attackSound;
					to.attackSound2D = melee->attackSound2D;
					to.attackFailSound = melee->attackFailSound;
					to.equipSound = melee->equipSound;
					to.unequipSound = melee->unequipSound;
					to.idleSound = nullptr;
					to.soundLevel = melee->soundLevel;
				}

				if (auto* swing = RE::TESForm::LookupByID<RE::BGSSoundDescriptorForm>(kBluntSwing)) to.attackFailSound = swing;
				if (auto* impact = RE::TESForm::LookupByID<RE::BGSImpactDataSet>(dual ? kBluntImpact : kBluntImpactTwo)) to.impactDataSet = impact;
				if (auto* bash = RE::TESForm::LookupByID<RE::BGSImpactDataSet>(kBluntBash)) to.blockBashImpactDataSet = bash;
				if (Logs()) logger::info("Grip: staff melee sound swing {:08X}, impact {:08X}, bash {:08X}",
					to.attackFailSound ? to.attackFailSound->GetFormID() : 0u, to.impactDataSet ? to.impactDataSet->GetFormID() : 0u,
					to.blockBashImpactDataSet ? to.blockBashImpactDataSet->GetFormID() : 0u);
			} else {
				const float more = 1.0f + std::clamp(cfg.twoHandGripDamage, 0.0f, 200.0f) * 0.01f;
				to.attackDamage = static_cast<std::uint16_t>(std::min(60000.0f, std::round(static_cast<float>(a_from->attackDamage) * more)));
				to.weaponData.speed = std::max(0.2f, a_from->weaponData.speed * std::clamp(cfg.twoHandGripSpeed, 0.3f, 1.5f));
				to.weaponData.staggerValue = a_from->weaponData.staggerValue * 1.2f;
			}

			RE::FormID add = kGreatswordKeyword;
			if (dual) add = kMaceKeyword;
			else if (staff || a_from->IsOneHandedMace()) add = kWarhammerKeyword;
			else if (a_from->IsOneHandedAxe()) add = kBattleaxeKeyword;
			std::vector<RE::BGSKeyword*> words;
			for (auto* word : a_from->GetKeywords()) {
				if (!word) continue;
				const auto id = word->GetFormID();
				if (id != kSwordKeyword && id != kWarAxeKeyword && id != kMaceKeyword && id != kStaffKeyword) words.push_back(word);
			}
			if (auto* word = RE::TESForm::LookupByID<RE::BGSKeyword>(add)) words.push_back(word);
			while (to.GetNumKeywords() > 0 && to.RemoveKeyword(0u)) {}
			to.AddKeywords(words);
		}

		void MoveCharge(RE::PlayerCharacter* a_pc, bool a_in)
		{
			auto* av = a_pc->AsActorValueOwner();
			if (!av) return;
			const auto put = [av](RE::ActorValue a_which, float a_want) {
				const float off = a_want - av->GetActorValue(a_which);
				if (std::abs(off) > 0.001f) av->SetBaseActorValue(a_which, av->GetBaseActorValue(a_which) + off);
			};
			auto& s = g_swap;
			if (a_in) {
				s.charge = true;
				s.rightCharge = av->GetActorValue(RE::ActorValue::kRightItemCharge);
				s.leftCharge = av->GetActorValue(RE::ActorValue::kLeftItemCharge);
				put(RE::ActorValue::kRightItemCharge, s.leftCharge);
			} else if (s.charge) {
				s.charge = false;
				const float left = av->GetActorValue(RE::ActorValue::kLeftItemCharge);

				if (std::abs(left - s.leftCharge) < 0.01f) put(RE::ActorValue::kLeftItemCharge, av->GetActorValue(RE::ActorValue::kRightItemCharge));
				put(RE::ActorValue::kRightItemCharge, s.rightCharge);
			}
		}

		const char* g_noSwap = nullptr;

		bool SwapIn(RE::PlayerCharacter* a_pc, RE::TESObjectWEAP* a_weapon, bool a_left)
		{
			g_noSwap = "this weapon stays in one hand";
			auto* process = a_pc->GetActorRuntimeData().currentProcess;
			auto* mid = process ? process->middleHigh : nullptr;
			if (!mid) return false;
			std::lock_guard lk(g_lock);
			auto& s = g_swap;
			if (s.active) return true;
			auto* entry = a_left ? mid->leftHand : mid->rightHand;
			if (!entry || entry->object != a_weapon || process->equippedObjects[a_left ? 0 : 1] != a_weapon) return false;
			auto* other = process->equippedObjects[a_left ? 1 : 0];
			if (!CanGripBeside(a_weapon, other)) return false;
			auto* second = CompanionStaff(other);
			auto* secondEntry = second ? mid->leftHand : nullptr;
			if (second && (a_left || (secondEntry ? secondEntry->object != second : second != a_weapon))) return false;
			for (const auto* held : { entry, secondEntry }) {
				if (!a_weapon->IsStaff() || !held || !held->extraLists) continue;
				for (const auto* list : *held->extraLists) {
					if (!list || !list->HasType(RE::ExtraDataType::kEnchantment)) continue;
					g_noSwap = "not with an enchanted staff of your own";
					return false;
				}
			}
			if (!MakeShadow(g_main) || (second && !MakeShadow(g_second))) return false;
			const bool dual = second || (a_weapon->IsStaff() && CompanionWeapon(other));
			FillShadow(g_main, a_weapon, dual);
			if (second) FillShadow(g_second, second, true);
			s = {};
			s.active = true;
			s.staff = a_weapon->IsStaff();
			s.dual = dual;
			s.left = a_left;
			s.original = a_weapon;
			s.second = second;
			s.entry = entry;
			s.wasEntry[0] = mid->leftHand;
			s.wasEntry[1] = mid->rightHand;
			for (int i = 0; i < 2; ++i) s.wasObject[i] = process->equippedObjects[i];
			if (a_left && !s.staff && entry->GetEnchantment()) MoveCharge(a_pc, true);
			g_main.Bind(a_weapon, a_left);
			if (second) {
				g_second.Bind(second, true);
				if (secondEntry && secondEntry != entry) secondEntry->object = g_second.weapon;
				process->equippedObjects[0] = g_second.weapon;
				if (Logs()) logger::info("Grip: paired staves right {} left {}, left entry {}", Name(a_weapon), Name(second),
					!secondEntry ? "absent" : secondEntry == entry ? "shared" : "separate");
			}
			entry->object = g_main.weapon;
			if (a_left && !dual) {
				mid->rightHand = entry;
				mid->leftHand = nullptr;
			}
			if (dual) process->equippedObjects[a_left ? 0 : 1] = g_main.weapon;
			else process->equippedObjects[0] = process->equippedObjects[1] = g_main.weapon;
			g_staff.store(s.staff);
			g_two.store(true);
			return true;
		}

		bool SwapOut(RE::PlayerCharacter* a_pc, const char* a_why)
		{
			std::lock_guard lk(g_lock);
			auto& s = g_swap;
			if (!s.active) return false;
			s.active = false;
			bool ours = false;
			auto* process = a_pc ? a_pc->GetActorRuntimeData().currentProcess : nullptr;
			auto* mid = process ? process->middleHigh : nullptr;
			if (mid) {
				auto* second = s.wasEntry[0];
				if (s.second && second && (mid->leftHand == second || mid->rightHand == second) && second->object == g_second.weapon) {
					ours = true;
					second->object = s.second;
				}
				if (mid->rightHand == s.entry && s.entry->object == g_main.weapon) {
					ours = true;
					s.entry->object = s.original;
					if (s.left && !s.dual) {
						mid->rightHand = s.wasEntry[1];
						if (!mid->leftHand) mid->leftHand = s.entry;
					}
				} else if (mid->leftHand == s.entry && s.entry->object == g_main.weapon) {
					ours = true;
					s.entry->object = s.original;
				}
			}
			if (process) {
				for (int i = 0; i < 2; ++i) {
					const auto* held = process->equippedObjects[i];
					if (held != g_main.weapon && !(s.second && held == g_second.weapon)) continue;
					ours = true;
					process->equippedObjects[i] = s.wasObject[i];
				}
			}
			if (a_pc && ours) MoveCharge(a_pc, false);
			s.charge = false;
			g_two.store(false);
			g_staff.store(false);
			g_main.active = nullptr;
			g_second.active = nullptr;
			if (Logs()) logger::info("Grip: back to one hand, {} ({}): right hand {}, left hand {}", Name(s.original), a_why, Name(a_pc ? a_pc->GetEquippedObject(false) : nullptr), Name(a_pc ? a_pc->GetEquippedObject(true) : nullptr));
			return true;
		}

		RE::NiPointer<RE::NiAVObject> LeftModel(RE::PlayerCharacter* a_pc, const RE::TESForm* a_item, bool a_firstPerson)
		{
			const auto& biped = a_pc->GetBiped(a_firstPerson);
			if (!biped || !a_item) return nullptr;
			for (unsigned slot = 0; slot < RE::BIPED_OBJECTS::kEditorTotal; ++slot) {
				auto& part = biped->objects[slot];
				if (part.item == a_item && part.partClone) return part.partClone;
			}
			return nullptr;
		}

		RE::NiPointer<RE::NiAVObject> Model(RE::PlayerCharacter* a_pc, const RE::TESForm* a_item, bool a_left, bool a_firstPerson)
		{
			if (a_left) return LeftModel(a_pc, a_item, a_firstPerson);
			const auto& biped = a_pc->GetBiped(a_firstPerson);
			if (!biped || !a_item) return nullptr;
			for (unsigned slot = RE::BIPED_OBJECTS::kEditorTotal; slot < RE::BIPED_OBJECTS::kTotal; ++slot) {
				auto& part = biped->objects[slot];
				if (part.item == a_item && part.partClone) return part.partClone;
			}
			return nullptr;
		}

		RE::NiNode* Node(RE::PlayerCharacter* a_pc, bool a_firstPerson, bool a_shield)
		{
			auto* names = RE::FixedStrings::GetSingleton();
			RE::NiAVObject* root = a_pc->Get3D1(a_firstPerson);
			const auto& biped = a_pc->GetBiped(a_firstPerson);
			if (!root && biped) root = biped->root;
			auto* node = names && root ? root->GetObjectByName(a_shield ? names->shield : names->weapon) : nullptr;
			return node ? node->AsNode() : nullptr;
		}

		void PlaceModel(RE::PlayerCharacter* a_pc, const RE::TESForm* a_item, bool a_toWeapon)
		{
			for (const bool first : { false, true }) {
				const auto model = LeftModel(a_pc, a_item, first);
				auto* weapon = Node(a_pc, first, false);
				auto* shield = Node(a_pc, first, true);
				if (!model || !weapon || !shield) continue;
				auto* from = a_toWeapon ? shield : weapon;
				auto* to = a_toWeapon ? weapon : shield;
				if (model->parent != from) continue;
				to->AttachChild(model.get(), true);
				RE::NiUpdateData ud{};
				from->Update(ud);
				to->Update(ud);
				if (Logs()) logger::info("Grip: the model went to the {} node ({} person)", a_toWeapon ? "right hand's" : "left hand's", first ? "first" : "third");
			}
			g_nodeMoved = a_toWeapon;
		}

		float StaffHold(RE::PlayerCharacter* a_pc, const RE::TESObjectWEAP* a_staff, bool a_left, bool a_firstPerson)
		{
			float low = 1e9f, high = -1e9f;
			const auto model = Model(a_pc, a_staff, a_left, a_firstPerson);
			const RE::NiAVObject* node = model ? model->parent : nullptr;
			if (node && node->world.scale > 0.01f) {
				const auto& w = node->world;
				RE::BSVisit::TraverseScenegraphGeometries(model.get(), [&](RE::BSGeometry* a_geometry) {
					const auto& b = a_geometry->worldBound;
					const float r = b.radius / w.scale;
					if (a_geometry->AsTriShape() && r > 0.5f && r < 130.0f) {
						const auto d = b.center - w.translate;
						const float y = (w.rotate.entry[0][1] * d.x + w.rotate.entry[1][1] * d.y + w.rotate.entry[2][1] * d.z) / w.scale;
						low = std::min(low, y - r);
						high = std::max(high, y + r);
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				});
			}
			float at = high > low && low < 0.0f && high > 0.0f ? GripCore::StaffPoint(low, high) : 0.0f;
			const bool mesh = at != 0.0f;
			if (!mesh) {
				low = static_cast<float>(a_staff->boundData.boundMin.y);
				high = static_cast<float>(a_staff->boundData.boundMax.y);
				at = GripCore::StaffPoint(low, high);
			}
			at = std::clamp(at, -60.0f, 20.0f);
			if (Logs()) logger::info("Grip: staff from {:.0f} to {:.0f} along its shaft ({}), held at {:.0f} ({} person)", low, high, mesh ? "mesh" : "record", at, a_firstPerson ? "first" : "third");
			return at;
		}

		struct Hand
		{
			RE::TESObjectWEAP* weapon{ nullptr };
			bool left{ false };
		};

		bool SingleWeapon(const RE::PlayerCharacter* a_pc, Hand& a_out)
		{
			auto* right = a_pc->GetEquippedObject(false);
			auto* left = a_pc->GetEquippedObject(true);
			const auto* lWeapon = left ? left->As<RE::TESObjectWEAP>() : nullptr;
			a_out.left = EmptyHand(right) || right->Is(RE::FormType::Spell) || (lWeapon && lWeapon->IsStaff() && CompanionWeapon(right));
			auto* item = a_out.left ? left : right;
			a_out.weapon = EmptyHand(item) ? nullptr : item->As<RE::TESObjectWEAP>();
			const auto* w = a_out.weapon;

			if (!w || w->IsBound() || !CanGripBeside(w, a_out.left ? right : left)) return false;
			const auto& cfg = GetConfig();
			return w->IsStaff() ? cfg.staffMelee : cfg.twoHandGrip && (w->IsOneHandedSword() || w->IsOneHandedAxe() || w->IsOneHandedMace());
		}

		bool Casting(const RE::PlayerCharacter* a_pc)
		{
			for (const auto source : { RE::MagicSystem::CastingSource::kLeftHand, RE::MagicSystem::CastingSource::kRightHand }) {
				if (const auto* mc = const_cast<RE::PlayerCharacter*>(a_pc)->GetMagicCaster(source); mc && mc->state != RE::MagicCaster::State::kNone) return true;
			}
			return false;
		}

		const char* Barred(const RE::PlayerCharacter* a_pc)
		{
			const auto& cfg = GetConfig();
			const auto* st = a_pc->AsActorState();
			if (!cfg.enabled) return "switched off";
			if (!a_pc->Is3DLoaded() || !st) return "no body";
			if (a_pc->IsDead()) return "dead";
			if (!HasHumanBody(a_pc)) return "another form";
			if (a_pc->IsOnMount()) return "mounted";
			if (st->IsSwimming()) return "swimming";
			return nullptr;
		}

		struct Refusal
		{
			const char* why{ nullptr };
			const char* say{ nullptr };
		};

		bool GripReady(RE::WEAPON_STATE state)
		{
			return state == RE::WEAPON_STATE::kDrawn || (g_settle.on &&
				(state == RE::WEAPON_STATE::kDrawing || state == RE::WEAPON_STATE::kWantToDraw));
		}

		Refusal HandsRefuse(const RE::PlayerCharacter* a_pc)
		{
			const auto& cfg = GetConfig();
			auto* right = a_pc->GetEquippedObject(false);
			auto* left = a_pc->GetEquippedObject(true);
			if (EmptyHand(right) && EmptyHand(left)) return { "both hands empty" };
			Hand valid{};
			if (SingleWeapon(a_pc, valid)) return {};
			Refusal out{ "no staff or one-handed weapon in the hands" };
			for (const auto* item : { right, left }) {
				const auto* w = EmptyHand(item) ? nullptr : item->As<RE::TESObjectWEAP>();
				if (!w) continue;
				const bool staff = w->IsStaff(), dagger = w->IsOneHandedDagger();
				if (!staff && !dagger && !w->IsOneHandedSword() && !w->IsOneHandedAxe() && !w->IsOneHandedMace()) continue;
				const bool on = staff ? cfg.staffMelee : cfg.twoHandGrip;
				if (CanGripBeside(w, item == right ? left : right)) {
					if (!on) return { staff ? "bStaffMelee is off" : "bTwoHandGrip is off", !cfg.staffMelee && !cfg.twoHandGrip ? nullptr : staff ? "staff melee is off" : "two-handed grip is off" };
					if (dagger) return { "a dagger", "daggers stay in one hand" };
					if (w->IsBound()) return { "a bound weapon", "bound weapons stay in one hand" };
					return {};
				}
				if (on) return { "the other hand is occupied", staff ? "leave the other hand empty or use a spell, staff or one-handed weapon" : "the other hand must be empty" };
				out.why = "the other hand is not empty, and the setting is off";
			}
			return out;
		}

		Refusal Refuse(const RE::PlayerCharacter* a_pc)
		{
			const auto* st = a_pc->AsActorState();
			if (!g_hooksOk) return { "the grip is not available, see the start of this log" };
			if (!GetConfig().enabled || !GetConfig().gripSwitch) return { "grip switching is off" };
			if (!st || !GripReady(st->GetWeaponState())) return { "the weapon is not out" };
			if (g_sheathe) return { "already sheathing" };
			if (!IsTwoHanded() && !g_fists && !SpellPair(a_pc)) {
				if (const auto hands = HandsRefuse(a_pc); hands.why) return hands;
			}
			if (const char* why = Barred(a_pc)) return { why, a_pc->IsOnMount() ? "not on a mount" : st->IsSwimming() ? "not while swimming" : nullptr };
			if (a_pc->IsInKillMove() || st->IsBleedingOut()) return { "kill move or bleeding out" };
			if (a_pc->IsBlocking()) return { "blocking", "not while blocking" };
			if (Casting(a_pc)) return { "casting", "not while casting" };
			return {};
		}

		std::array<RE::FormID, 2> HeldForms(const RE::PlayerCharacter* pc)
		{
			const auto id = [pc](bool left) {
				const auto* item = pc->GetEquippedObject(left);
				return item ? item->GetFormID() : RE::FormID{};
			};
			return { id(false), id(true) };
		}

		bool SwingActive(RE::PlayerCharacter* pc)
		{
			const auto* st = pc->AsActorState();
			return (st && st->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone) || pc->IsAttacking() ||
				DualMounted::IsHoldingAttack() || DualMounted::IsReleasingHold() || DualMounted::IsChargingMelee(pc) ||
				GraphBool(pc, "IsAttacking") || PoseEngine::HoldReleaseActive();
		}

		const char* NotNow(const RE::PlayerCharacter* a_pc, bool sheathing = false, bool duringSettle = false)
		{
			const auto* st = a_pc->AsActorState();
			if ((!duringSettle && g_settle.on) || GraphBool(a_pc, "IsEquipping") || GraphBool(a_pc, "IsUnequipping")) return "the last change still runs";
			if (!st || st->GetWeaponState() != RE::WEAPON_STATE::kDrawn) return "weapon not ready";
			if (st->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone || a_pc->IsAttacking() || a_pc->IsBlocking() || Casting(a_pc)) return "attack, block or spell";
			if ((!sheathing && st->IsSprinting()) || DualMounted::IsHoldingAttack() || DualMounted::IsReleasingHold()) return "sprint or held attack";
			if (Offsets::InMidair(a_pc)) return "in the air";
			if (Dodge::IsDodging(a_pc) || PlayerStep::PoseActive()) return "dodge";
			if (a_pc->IsInKillMove() || st->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal || st->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal) return "busy";
			if (GraphBool(a_pc, "bAnimationDriven") || GraphBool(a_pc, "IsStaggering")) return "stagger";
			return nullptr;
		}

		bool InSprint(const RE::PlayerCharacter* a_pc)
		{
			const auto* st = a_pc->AsActorState();
			return g_prevEquipped && st && !st->IsSneaking() && GraphBool(a_pc, "IsSprinting") && GraphInt(a_pc, "iSyncSprintState") != 0;
		}

		bool SprintGrip(const RE::PlayerCharacter* a_pc) { return InSprint(a_pc) && GraphInt(a_pc, "currentDefaultState") == 1; }

		bool SprintEquip(const RE::PlayerCharacter* a_pc)
		{
			const int state = GraphInt(a_pc, "currentDefaultState");
			return (state == 1 || state == 2) && InSprint(a_pc);
		}

		std::uint64_t Pack(const std::array<RE::FormID, 2>& a_hands) { return (static_cast<std::uint64_t>(a_hands[0]) << 32) | a_hands[1]; }

		void KeepStride(std::chrono::milliseconds a_for) { g_strideUntil.store((Clock::now() + a_for).time_since_epoch().count()); }
		constexpr std::chrono::milliseconds kWholeChange{ 2000 }, kNextClip{ 250 };

		void ShowHands(RE::PlayerCharacter* a_pc, bool a_sprint)
		{
			const auto& s = g_settle;
			if (a_sprint) {
				PoseEngine::RequestHoldLower(s.fade, true);
				KeepStride(kNextClip);
			}
			if (s.right >= 0) SetGraphInts(a_pc, "iRightHandEquipped", s.right);
			if (s.left >= 0) SetGraphInts(a_pc, "iLeftHandEquipped", s.left);
		}

		int TypeOf(const RE::TESForm* a_form)
		{
			if (EmptyHand(a_form)) return 0;
			if (HandSpell(a_form)) return 9;
			if (const auto* w = a_form->As<RE::TESObjectWEAP>()) return static_cast<int>(w->GetWeaponType());
			return -1;
		}

		void StartSettle(RE::PlayerCharacter* a_pc, bool a_two)
		{
			auto& s = g_settle;
			s.Stop();
			s = {};
			s.on = true;
			s.two = a_two;
			s.right = TypeOf(a_pc->GetEquippedObject(false));
			s.left = TypeOf(a_pc->GetEquippedObject(true));
			s.hands = HeldForms(a_pc);

			const bool melee = g_request.down && g_request.melee && g_request.two != a_two && !IsStaffMelee();
			if (melee) s.fade = kMeleeBlend;
			if (melee && SprintGrip(a_pc)) {
				s.sprint = true;
				g_quiet.store(Pack(s.hands));
				KeepStride(kWholeChange);
				a_pc->OnItemEquipped(false);
				return;
			}
			s.plain = g_request.down && !melee;
			s.run = s.plain && SprintEquip(a_pc);
			if (s.run) KeepStride(kWholeChange);
			PoseEngine::RequestHoldLower(s.fade, true);
			a_pc->OnItemEquipped(true);
		}

		void CountAsDrawn(RE::ActorState* a_st)
		{
			if (a_st->GetWeaponState() == RE::WEAPON_STATE::kDrawing || a_st->GetWeaponState() == RE::WEAPON_STATE::kWantToDraw) {
				a_st->actorState2.weaponState = RE::WEAPON_STATE::kDrawn;
			}
		}

		void EndSettle(RE::PlayerCharacter* a_pc, bool a_ok)
		{
			auto& s = g_settle;
			const bool sprint = s.sprint;
			s.Stop();
			auto* st = a_pc->AsActorState();
			if (a_ok) CountAsDrawn(st);
			if (a_ok && st->GetWeaponState() == RE::WEAPON_STATE::kDrawn) {
				s.SetOut();
				if (s.melee) s.SyncHandTypes(a_pc);
				if (s.run && !s.shown && (Offsets::InMidair(a_pc) || GraphBool(a_pc, "bInJumpState"))) s.owed = true;
				else ShowHands(a_pc, sprint && SprintGrip(a_pc));
			}
			if (Logs()) {
				logger::info("Grip: animations {} after {:.2f} s ({} frames): graph hand types right {} left {}, equip state {}, left it with {} events{}{}", a_ok ? "changed" : "did NOT change", s.t, s.frames,
					GraphInt(a_pc, "iRightHandType"), GraphInt(a_pc, "iLeftHandType"), s.sawEquip ? "seen" : "never seen", s.outs, s.forced ? ", sent there directly" : "",
					!sprint && !s.run ? "" : s.late ? ", in a sprint, after a jump" : GraphBool(a_pc, "IsSprinting") ? ", the sprint goes on" : ", in a sprint that is over");
			}
		}

		void CatchUp(RE::PlayerCharacter* a_pc)
		{
			auto& s = g_settle;
			if (s.two != g_two.load() || s.hands != HeldForms(a_pc) || Barred(a_pc)) {
				s.owed = false;
				return;
			}
			if (NotNow(a_pc, true) || GraphBool(a_pc, "bInJumpState") || (s.right >= 0 && GraphInt(a_pc, "iRightHandType") != s.right) ||
				(s.left >= 0 && GraphInt(a_pc, "iLeftHandType") != s.left)) return;
			s.owed = false;
			ShowHands(a_pc, SprintEquip(a_pc));
		}

		void UpdateSettle(RE::PlayerCharacter* a_pc, float a_dt)
		{
			auto& s = g_settle;
			if (!s.on) {
				if (s.owed) CatchUp(a_pc);
				return;
			}
			if (s.two != g_two.load() || s.hands != HeldForms(a_pc)) {
				s.Stop();
				return;
			}
			s.t += a_dt;
			++s.frames;
			if (s.sprint || s.run) KeepStride(kWholeChange);
			const bool types = (s.right < 0 || GraphInt(a_pc, "iRightHandType") == s.right) && (s.left < 0 || GraphInt(a_pc, "iLeftHandType") == s.left);
			const auto state = s.melee ? GraphInt(a_pc, "currentDefaultState") : -1;
			const bool equipping = GraphBool(a_pc, "IsEquipping") || state == 10;
			if (s.sprint) {
				const bool flying = Offsets::InMidair(a_pc);
				if (flying) s.t = 0.0f;
				const bool air = flying || Movement::SecondsSinceJumpAsked() < 0.25f || (s.t < kSettleMax && GraphBool(a_pc, "bInJumpState"));
				const bool over = !air && !SprintGrip(a_pc) && !Barred(a_pc) && !NotNow(a_pc, true, true);
				s.calm = over ? s.calm + 1 : 0;
				const auto weapon = a_pc->AsActorState()->GetWeaponState();
				const bool drawn = equipping || weapon == RE::WEAPON_STATE::kDrawing || weapon == RE::WEAPON_STATE::kWantToDraw;
				if (drawn || s.calm > 1) {
					s.sprint = s.late = false;
					s.calm = 0;
					g_quiet.store(0);
					if (!drawn) g_strideUntil.store(0);
					PoseEngine::RequestHoldLower(s.fade, true);
					if (types && !drawn) a_pc->OnItemEquipped(true);
				} else if (over) {
				} else if (types && air) {
					s.late = true;
					if (SwingActive(a_pc) || a_pc->IsBlocking()) s.SetOut();
				} else if (types || s.t > kLoadMax) {
					EndSettle(a_pc, types);
				}
				return;
			}
			if (types) s.SetOut();
			if (s.plain && types && !equipping && !s.sawEquip) {
				const bool flying = Offsets::InMidair(a_pc);
				if (flying) s.t = 0.0f;
				if (flying || (s.t < kSettleMax && GraphBool(a_pc, "bInJumpState"))) {
					s.lost = true;
					s.calm = 0;
					CountAsDrawn(a_pc->AsActorState());
					return;
				}
				if (s.lost) {
					const auto weapon = a_pc->AsActorState()->GetWeaponState();
					const int ready = s.right == 8 || s.right == 9 ? 2 : 1;
					if (GraphInt(a_pc, "currentDefaultState") == ready || Barred(a_pc) || weapon == RE::WEAPON_STATE::kWantToSheathe ||
						weapon == RE::WEAPON_STATE::kSheathing || weapon == RE::WEAPON_STATE::kSheathed) {
						s.Stop();
						s.owed = !s.shown;
						return;
					}
					if (NotNow(a_pc, true, true)) return;
					if (!GraphBool(a_pc, "bInJumpState")) s.t = 0.0f;
					s.lost = false;
					a_pc->OnItemEquipped(true);
				}
			}
			if (s.run && !s.shown && types && InSprint(a_pc) && !Offsets::InMidair(a_pc) && !GraphBool(a_pc, "bInJumpState")) {
				s.shown = true;
				ShowHands(a_pc, true);
				KeepStride(kWholeChange);
			}
			if (s.melee && !s.timingClosed && ((s.exitAt >= 0.0f && (!equipping || !types || s.t - s.exitAt >= 0.12f)) ||
				g_sheathe || a_pc->IsBlocking() || Barred(a_pc) || Offsets::InMidair(a_pc) || a_pc->AsActorState()->IsSprinting()))
				s.RestoreTiming();
			if (s.melee && (GraphBool(a_pc, "IsUnequipping") || GraphBool(a_pc, "IsStaggering") ||
				Dodge::IsDodging(a_pc) || PlayerStep::PoseActive() || a_pc->IsInKillMove())) {
				s.Stop();
				s.owed = !s.shown;
				return;
			}
			if (SwingActive(a_pc)) {
				s.Stop();
				s.owed = !s.shown;
				return;
			}
			if (equipping) {
				s.sawEquip = true;
				s.calm = 0;
				if (types && s.outs < 40) {
					if (s.melee) {
						s.SyncHandTypes(a_pc);
						s.QuickExit(a_pc);
					}

					const bool moving = !s.outs && GraphInt(a_pc, "iSyncIdleLocomotion") > 0 &&
						!a_pc->AsActorState()->IsSprinting() && !Offsets::InMidair(a_pc);
					++s.outs;
					a_pc->NotifyAnimationGraph(moving ? "WeapEquip_OutMoving" : "WeapEquip_Out");
					a_pc->NotifyAnimationGraph(moving ? "Magic_Equip_OutMoving" : "Magic_Equip_Out");
				}
			} else if (types) {
				if (s.melee && !s.calm) s.SyncHandTypes(a_pc);
				++s.calm;
				if (s.melee && s.sawEquip && state == 1 && !GraphBool(a_pc, "IsUnequipping")) {
					EndSettle(a_pc, true);
					return;
				}
				if (!s.sawEquip && !s.forced && s.calm >= (s.melee ? 2 : 4) && ((s.right > 0 && s.right < 9) || (s.left > 0 && s.left < 9))) {
					const auto weapon = a_pc->AsActorState()->GetWeaponState();
					if ((weapon == RE::WEAPON_STATE::kDrawing || weapon == RE::WEAPON_STATE::kWantToDraw) &&
						!Barred(a_pc) && !GraphBool(a_pc, "IsUnequipping")) {
						EndSettle(a_pc, true);
						return;
					}
					if (Barred(a_pc) || NotNow(a_pc, s.run, true)) {
						s.Stop();
						s.owed = !s.shown;
						return;
					}
					s.forced = true;
					s.calm = 0;
					const bool ok = s.right == 8 ? a_pc->NotifyAnimationGraph("MagicForceEquipRight") : s.right > 0 && s.right < 8 ? a_pc->NotifyAnimationGraph("WeapOutRightReplaceForceEquip") :
						s.left == 8 ? a_pc->NotifyAnimationGraph("MagicForceEquipLeft") : a_pc->NotifyAnimationGraph("WeapOutLeftReplaceForceEquip");
					if (Logs()) logger::info("Grip: no equip state after the change, event sent directly (accepted={})", ok);
				} else if (s.calm >= (s.sawEquip ? 2 : 8)) {
					EndSettle(a_pc, true);
					return;
				}
			}
			if (s.t > kSettleMax) EndSettle(a_pc, types);
		}

		bool Enter(RE::PlayerCharacter* a_pc, const char* a_why)
		{
			Hand hand;
			if (!SingleWeapon(a_pc, hand)) return false;
			const bool staff = hand.weapon->IsStaff();
			if (staff) {
				auto* second = CompanionStaff(a_pc->GetEquippedObject(!hand.left));
				for (const bool first : { false, true }) {
					g_staffAt[first ? 1 : 0].store(StaffHold(a_pc, hand.weapon, hand.left, first));
					if (second) g_secondAt[first ? 1 : 0].store(StaffHold(a_pc, second, true, first));
				}
			}
			if (!SwapIn(a_pc, hand.weapon, hand.left)) {
				if (Logs()) logger::info("Grip: {} stays in one hand, the game's own entry for the hand is not that weapon", Name(hand.weapon));
				return false;
			}
			const auto kind = g_swap.second ? GripCore::Kind::kStaffPair : g_swap.dual ?
				(hand.left ? GripCore::Kind::kStaffLeft : GripCore::Kind::kStaffRight) : KindOf(hand.weapon);
			g_kind.store(static_cast<int>(kind));
			g_remember = 0;
			g_showExit.store(false);
			if (Logs()) {
				logger::info("Grip: {} {} from the {} hand ({}): type {}, damage {} -> {}, speed {:.2f} -> {:.2f}, reach {:.2f}", g_swap.dual ? "dual wield" : "both hands on", Name(hand.weapon), hand.left ? "left" : "right", a_why,
					static_cast<int>(g_main.weapon->GetWeaponType()), hand.weapon->attackDamage, g_main.weapon->attackDamage, hand.weapon->weaponData.speed, g_main.weapon->weaponData.speed, g_main.weapon->weaponData.reach);
			}
			StartSettle(a_pc, true);
			return true;
		}

		void Leave(RE::PlayerCharacter* a_pc, const char* a_why, bool a_remember)
		{
			const RE::FormID id = g_swap.original ? g_swap.original->GetFormID() : 0;
			if (!SwapOut(a_pc, a_why)) return;
			g_remember = a_remember && GetConfig().rememberGrip ? id : 0;
			g_showExit.store(false);
			if (!Barred(a_pc)) {
				StartSettle(a_pc, false);
			} else if (g_settle.on) {
				g_settle.Stop();
			}
		}

		void LeaveQuietly(RE::PlayerCharacter* a_pc, const char* a_why, bool a_remember)
		{
			Leave(a_pc, a_why, a_remember);

			const auto* st = a_pc->AsActorState();
			const bool plain = !GetConfig().enabled && st && !st->IsSwimming() && !a_pc->IsOnMount() && st->GetWeaponState() == RE::WEAPON_STATE::kDrawn;
			if (!a_pc->IsDead() && HasHumanBody(a_pc)) a_pc->OnItemEquipped(plain);
		}

		void LeaveForSheathe(RE::PlayerCharacter* pc)
		{
			if (!SwapOut(pc, "already sheathing")) return;
			g_remember = 0;
			g_settle.Stop();
			g_settle = {};
			g_showExit = true;
			pc->OnItemEquipped(false);
		}

		bool g_mainKnown = false;
		std::uint32_t g_mainThread = 0;

		bool FillsHand(const RE::TESBoundObject* a_object)
		{
			if (!a_object) return false;
			if (ShadowOf(a_object)) return true;
			if (const auto* armour = a_object->As<RE::TESObjectARMO>()) return armour->IsShield();
			if (const auto* spell = a_object->As<RE::SpellItem>()) return spell->GetSpellType() == RE::MagicSystem::SpellType::kSpell;
			return a_object->Is(RE::FormType::Weapon) || a_object->Is(RE::FormType::Scroll) || a_object->Is(RE::FormType::Light);
		}

		RE::TESBoundObject* BeforeChange(RE::Actor* a_actor, RE::TESBoundObject* a_object, const char* a_why)
		{
			if ((!g_two && !g_fists && !g_sheathe) || !a_actor || !a_actor->IsPlayerRef() || !FillsHand(a_object)) return a_object;
			std::lock_guard lk(g_lock);
			g_sheathe = false;
			if (RestoreSpells(static_cast<RE::PlayerCharacter*>(a_actor), a_why)) {
				g_showExit = true;
				return a_object;
			}
			if (SwapOut(static_cast<RE::PlayerCharacter*>(a_actor), a_why)) {
				g_showExit.store(true);
			}
			if (const auto* shadow = ShadowOf(a_object)) {
				if (auto* real = shadow->real.load()) return real;
			}
			return a_object;
		}

		std::int32_t CountIn(RE::TESObjectREFR* a_ref, const RE::TESBoundObject* a_object)
		{
			std::int32_t n = 0;
			for (const auto& [object, data] : a_ref->GetInventory([a_object](RE::TESBoundObject& o) { return &o == a_object; })) n += data.first;
			return n;
		}

		const RE::BGSEquipSlot* HandSlot(bool a_left)
		{
			auto* dom = RE::BGSDefaultObjectManager::GetSingleton();
			return dom ? dom->GetObject<RE::BGSEquipSlot>(a_left ? RE::DEFAULT_OBJECT::kLeftHandEquip : RE::DEFAULT_OBJECT::kRightHandEquip) : nullptr;
		}

		std::mutex g_strayLock;
		std::vector<RE::FormID> g_strayIn;

		void NoteStray(RE::FormID a_ref)
		{
			std::lock_guard lk(g_strayLock);
			if (g_strayIn.size() < 64 && std::ranges::find(g_strayIn, a_ref) == g_strayIn.end()) g_strayIn.push_back(a_ref);
		}

		class ContainerSink final : public RE::BSTEventSink<RE::TESContainerChangedEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::TESContainerChangedEvent* a_event, RE::BSTEventSource<RE::TESContainerChangedEvent>*) override
			{
				if (a_event && a_event->baseObj && a_event->newContainer &&
					(a_event->baseObj == g_main.id.load(std::memory_order_relaxed) || a_event->baseObj == g_second.id.load(std::memory_order_relaxed))) NoteStray(a_event->newContainer);
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		using InnerFn = void (*)(RE::ActorEquipManager*, RE::Actor*, RE::TESBoundObject*, std::uint64_t);
		InnerFn g_prevEquip{ nullptr }, g_prevEquipSpell[3]{}, g_prevUnequip{ nullptr };

		void EquipReal(RE::ActorEquipManager* a_mgr, RE::Actor* a_actor, Shadow& shadow)
		{
			auto* real = shadow.real.load();
			if (!a_actor) return;
			NoteStray(a_actor->GetFormID());
			if (!real || !a_actor->IsPlayerRef()) {
				if (Logs()) logger::info("Grip: {} was to equip the grip's own weapon form, not done", Name(a_actor));
				return;
			}
			const std::int32_t extra = CountIn(a_actor, shadow.weapon);
			const char* done = "is in the hand";
			if (a_actor->GetEquippedObject(false) != real && a_actor->GetEquippedObject(true) != real && !g_two.load()) {
				if (CountIn(a_actor, real) <= 0) {
					if (extra <= 0) return;
					a_actor->AddObjectToContainer(real, nullptr, 1, nullptr);
					shadow.extra.fetch_add(1);
				}
				const auto* other = a_actor->GetEquippedObject(true);
				const bool left = shadow.left.load() && EmptyHand(other);
				a_mgr->EquipObject(a_actor, real, nullptr, 1, HandSlot(left), true, false, true, false);
				done = left ? "goes to the left hand" : "goes to the right hand";
			}
			if (Logs()) logger::info("Grip: the grip's own weapon form was equipped from outside, {} {}", Name(real), done);
		}

		void EquipThunk(RE::ActorEquipManager* a_mgr, RE::Actor* a_actor, RE::TESBoundObject* a_object, std::uint64_t a_params)
		{
			if (auto* shadow = ShadowOf(a_object)) {
				EquipReal(a_mgr, a_actor, *shadow);
				return;
			}
			g_prevEquip(a_mgr, a_actor, BeforeChange(a_actor, a_object, "something is equipped"), a_params);
		}

		template <int N>
		void EquipSpellThunk(RE::ActorEquipManager* a_mgr, RE::Actor* a_actor, RE::TESBoundObject* a_object, std::uint64_t a_params)
		{
			g_prevEquipSpell[N](a_mgr, a_actor, BeforeChange(a_actor, a_object, "a spell is equipped"), a_params);
		}

		constexpr std::uint64_t kSlotAt = 0x10;
		std::atomic_bool g_slotProven{ false }, g_slotWrong{ false };

		bool ReadSlot(std::uint64_t a_params, const void*& a_out) noexcept
		{
			__try {
				a_out = *reinterpret_cast<const void* const*>(a_params + kSlotAt);
				return true;
			} __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
		}

		void WriteSlot(std::uint64_t a_params, const void* a_slot) noexcept
		{
			__try {
				*reinterpret_cast<const void**>(a_params + kSlotAt) = a_slot;
			} __except (EXCEPTION_EXECUTE_HANDLER) {}
		}

		bool IsEquipSlot(const void* a_slot)
		{
			auto* data = RE::TESDataHandler::GetSingleton();
			if (!data) return false;
			for (const auto* slot : data->GetFormArray<RE::BGSEquipSlot>()) {
				if (slot == a_slot) return true;
			}
			return false;
		}

		void LearnSlot(std::uint64_t a_params)
		{
			const void* has = nullptr;
			if (g_slotWrong.load() || g_slotProven.load() || !ReadSlot(a_params, has) || !has) return;
			if (has == HandSlot(false) || has == HandSlot(true)) {
				g_slotProven.store(true);
				logger::info("Grip: the unequip call keeps the hand where expected");
			} else if (!IsEquipSlot(has)) {
				g_slotWrong.store(true);
				logger::warn("Grip: the unequip call does not keep the hand where expected, it is never written there");
			}
		}

		bool OnMainThread() { return g_mainKnown && ::GetCurrentThreadId() == g_mainThread; }

		void UnequipThunk(RE::ActorEquipManager* a_mgr, RE::Actor* a_actor, RE::TESBoundObject* a_object, std::uint64_t a_params)
		{
			if (!a_actor || !a_object || !a_actor->IsPlayerRef()) {
				LearnSlot(a_params);
				g_prevUnequip(a_mgr, a_actor, a_object, a_params);
				return;
			}
			const auto* shadow = ShadowOf(a_object);
			const bool form = shadow != nullptr;
			bool held = form, left = false;
			{
				std::lock_guard lk(g_lock);
				if (!g_two && (g_fists || g_sheathe)) a_object = BeforeChange(a_actor, a_object, "unequipped");
				if (g_two.load()) {
					held = form || a_object == g_swap.original || a_object == g_swap.second;

					left = shadow ? shadow->left.load() : g_swap.left || (a_object == g_swap.second && a_object != g_swap.original);
					a_object = BeforeChange(a_actor, a_object, "unequipped");
				} else if (form) {
					auto* real = shadow->real.load();
					left = real && a_actor->GetEquippedObject(true) == real && (shadow->left.load() || a_actor->GetEquippedObject(false) != real);
					if (!real || (!left && a_actor->GetEquippedObject(false) != real)) return;
					a_object = real;
				} else {
					LearnSlot(a_params);
				}
			}

			if (held && (left || form)) {
				const auto* want = HandSlot(left);
				const void* has = nullptr;
				const bool known = g_slotProven.load() && !g_slotWrong.load() && ReadSlot(a_params, has) && (!has || IsEquipSlot(has));
				if (known) {
					if (has != want) WriteSlot(a_params, want);
				} else {
					a_mgr->UnequipObject(a_actor, a_object, nullptr, 1, want, !OnMainThread(), false, true, false);
					if (Logs()) logger::info("Grip: {} unequipped again with its hand named ({})", Name(a_object), left ? "left" : "right");
					return;
				}
			}
			g_prevUnequip(a_mgr, a_actor, a_object, a_params);
		}

		using RemoveItemFn = RE::ObjectRefHandle* (*)(RE::PlayerCharacter*, RE::ObjectRefHandle*, RE::TESBoundObject*, std::int32_t, RE::ITEM_REMOVE_REASON, RE::ExtraDataList*, RE::TESObjectREFR*, const RE::NiPoint3*, const RE::NiPoint3*);
		RemoveItemFn g_prevRemoveItem{ nullptr };

		RE::ObjectRefHandle* RemoveItemThunk(RE::PlayerCharacter* a_pc, RE::ObjectRefHandle* a_out, RE::TESBoundObject* a_item, std::int32_t a_count, RE::ITEM_REMOVE_REASON a_reason, RE::ExtraDataList* a_extra, RE::TESObjectREFR* a_to,
			const RE::NiPoint3* a_at, const RE::NiPoint3* a_turn)
		{
			if (a_item && (ShadowOf(a_item) || a_item == g_main.active.load() || a_item == g_second.active.load())) {
				a_item = BeforeChange(a_pc, a_item, "taken out of the inventory");
				if (const auto* shadow = ShadowOf(a_item)) {
					if (auto* real = shadow->real.load()) a_item = real;
				}
			}
			return g_prevRemoveItem(a_pc, a_out, a_item, a_count, a_reason, a_extra, a_to, a_at, a_turn);
		}

		void ClearStrays()
		{
			std::vector<RE::FormID> refs;
			{
				std::lock_guard lk(g_strayLock);
				refs.swap(g_strayIn);
			}
			for (const auto id : refs) {
				auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(id);
				if (!ref) continue;
				for (auto* shadow : { &g_main, &g_second }) {
					if (!shadow->weapon) continue;
					const std::int32_t n = CountIn(ref, shadow->weapon);
					if (n <= 0) continue;
					const bool player = ref->IsPlayerRef();
					if (player) {
						RE::ObjectRefHandle out{};
						g_prevRemoveItem(static_cast<RE::PlayerCharacter*>(ref), &out, shadow->weapon, n, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr, nullptr, nullptr);
					} else {
						ref->RemoveItem(shadow->weapon, n, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
					}
					auto* real = shadow->real.load();
					const std::int32_t back = std::max(0, n - (player ? shadow->extra.load() : 0));
					if (real && back > 0) ref->AddObjectToContainer(real, nullptr, back, nullptr);
					if (Logs()) logger::info("Grip: {} of the grip's own weapon form taken out of {}, {} x {} put in", n, Name(ref), real ? back : 0, Name(real));
				}
			}
			if (!refs.empty()) for (auto* shadow : { &g_main, &g_second }) shadow->extra = 0;
		}

		using HandleFn = RE::VMHandle (*)(const RE::BSScript::IObjectHandlePolicy*, RE::VMTypeID, const void*);
		HandleFn g_prevHandle{ nullptr };

		RE::VMHandle HandleThunk(const RE::BSScript::IObjectHandlePolicy* a_policy, RE::VMTypeID a_type, const void* a_object)
		{
			if (const auto* shadow = ShadowOf(a_object)) {
				if (const auto* real = shadow->real.load()) a_object = real;
			}
			return g_prevHandle(a_policy, a_type, a_object);
		}

		void EquippedThunk(RE::PlayerCharacter* a_pc, bool a_playAnim)
		{
			if (const auto quiet = a_playAnim ? g_quiet.load() : 0; quiet && quiet == Pack(HeldForms(a_pc))) a_playAnim = false;
			g_prevEquipped(a_pc, a_playAnim);
		}

		using DrawFn = void (*)(RE::PlayerCharacter*, bool);
		DrawFn g_prevDraw{ nullptr };

		void DrawThunk(RE::PlayerCharacter* a_pc, bool a_draw)
		{
			if (!a_draw) {
				g_remember = 0;
				if (g_fists || g_two || g_sheathe) {
					g_sheathe = true;
					return;
				}
			} else g_sheathe = false;
			if (a_draw || !MountedLeftSwing::PutAway(a_pc)) g_prevDraw(a_pc, a_draw);
			MountedLeftSwing::AfterDraw(a_pc, a_draw);
		}

		const char* NoCall(std::uintptr_t a_site, std::uint64_t a_aeCallee, const REL::Offset2ID& a_ids)
		{
			const auto target = Offsets::CallTarget(a_site);
			if (!target) return "no CALL";
			if (!Offsets::ExecutablePage(target)) return "its target is no code";
			if (!Offsets::IsInsideGameImage(target)) return nullptr;
			if ((target > a_site ? target - a_site : a_site - target) > 0x10000) return "its target is too far away";
			const auto offset = static_cast<std::uint64_t>(target - REL::Module::get().base());
			bool start = false, expected = false;
			for (auto it = std::ranges::lower_bound(a_ids, offset, {}, [](const auto& m) { return m.offset; }); it != a_ids.end() && it->offset == offset; ++it) {
				start = true;
				expected |= it->id == a_aeCallee;
			}
			if (!start) return "its target is no function";
			return REL::Module::IsAE() && !expected ? "its target is another function" : nullptr;
		}

		InnerFn Chain(const char* a_name, std::uintptr_t a_site, InnerFn a_thunk)
		{
			const auto prev = SKSE::GetTrampoline().write_call<5>(a_site, a_thunk);
			logger::info("Grip: {} installed at {:X} (previous target {:X}, {})", a_name, a_site, prev, Offsets::IsInsideGameImage(prev) ? "game" : "another plugin");
			return reinterpret_cast<InnerFn>(prev);
		}

		float HoldTime() { return std::clamp(GetConfig().gripHoldTime, 0.15f, 1.5f); }
		float HeldFor(const Key& a_key) { return std::max(a_key.duration, std::chrono::duration<float>(a_key.last - a_key.at).count()); }

		void NoteGrip(const Key& k, std::string_view result)
		{
			if (!GetConfig().logDiagnostics) return;

			RecordInput(k.own ? "Grip key" : "Sheathe", result, k.own ? -1.0f : (k.held ? HeldFor(k) : k.duration) * 1000.0f);
		}

		int WeaponState(const RE::PlayerCharacter* a_pc)
		{
			const auto* st = a_pc->AsActorState();
			return st ? static_cast<int>(st->GetWeaponState()) : -1;
		}

		void LogPress(const RE::PlayerCharacter* a_pc, const Key& a_key, std::string_view a_result)
		{
			if (!GetConfig().logDiagnostics) return;
			const float t = HeldFor(a_key);
			logger::info("Grip: {} key ({} {:#x}) {} {:.2f} s ({} held events, {} frames), grip {}: {} | right hand {}, left hand {}, both hands on it {}, weapon state now {}",
				a_key.own ? "grip" : "sheathe", a_key.device == RE::INPUT_DEVICE::kGamepad ? "pad" : a_key.device == RE::INPUT_DEVICE::kMouse ? "mouse" : "keyboard", a_key.code, t < HoldTime() ? "tapped" : "held", t, a_key.held, a_key.frames,
				a_key.taken ? "offered" : "not offered", a_result, Name(Original(a_pc->GetEquippedObject(false))), Name(Original(a_pc->GetEquippedObject(true))), g_two.load(), WeaponState(a_pc));
		}

		void Tell(Key& a_key)
		{
			if (a_key.told || !a_key.say) return;
			a_key.told = true;
			const std::string_view say(a_key.say);
			if (say.ends_with(" is off") && std::exchange(g_toldOff, true)) return;
			if (!a_key.waits && !say.ends_with(" is off") && g_toldHands[say]++ >= 2) return;
			RE::SendHUDMessage::ShowHUDMessage(std::format("Grip: {}{}", a_key.waits ? "not now, " : "", say).c_str());
		}

		void SendTap(RE::PlayerCharacter* a_pc, const Key& a_key, const char* a_how)
		{
			NoteGrip(a_key, a_key.meleeTap ? "Tap during charge" : "Tap to sheathe");
			if (a_key.meleeTap) {
				if (!g_sheathe && a_key.hands == HeldForms(a_pc) && !Barred(a_pc)) DualMounted::CancelMeleeTap(a_pc);
				return;
			}
			if (g_two || g_fists || g_sheathe) {
				g_sheathe = true;
				LogPress(a_pc, a_key, "tap, sheathe after returning to normal stance");
				return;
			}
			const int was = WeaponState(a_pc);
			DualMounted::PressReadyWeapon(a_key.handler, a_key.device, a_key.code);
			LogPress(a_pc, a_key, std::format("{}, passed on to the game (weapon state was {})", a_how, was));
		}

		RE::FormID MeleeWeapon(RE::PlayerCharacter* pc)
		{
			if (IsTwoHanded()) {
				const auto* w = Original(pc->GetEquippedObject(false));
				return w && !IsStaffMelee() ? w->GetFormID() : 0;
			}
			Hand hand{};
			return !g_fists && SingleWeapon(pc, hand) && !hand.weapon->IsStaff() ? hand.weapon->GetFormID() : 0;
		}

		bool TryHold(RE::PlayerCharacter* a_pc, Key& a_key)
		{
			const char* why = Barred(a_pc);
			if (!why) why = NotNow(a_pc, a_key.melee ? SprintGrip(a_pc) : SprintEquip(a_pc));
			if (why) {
				if (!a_key.waits || a_key.why != why) NoteGrip(a_key, why);
				a_key.why = a_key.say = why;
				a_key.waits = true;
				return false;
			}
			a_key.waits = false;
			a_key.done = true;
			g_noSwap = nullptr;
			const bool two = IsTwoHanded();
			if (two) Leave(a_pc, "key held", false);
			else if (g_fists) {
				if (RestoreSpells(a_pc, "key held")) StartSettle(a_pc, false);
			} else if (ToFists(a_pc)) StartSettle(a_pc, false);
			else if (!Enter(a_pc, "key held")) {
				a_key.why = "turned down, see the line before";
				a_key.say = g_noSwap ? g_noSwap : "this weapon stays in one hand";
				return true;
			}
			if (a_key.melee && g_settle.on && two != IsTwoHanded() && g_settle.hands == HeldForms(a_pc) &&
				a_key.melee == MeleeWeapon(a_pc)) {
				g_settle.melee = true;
				static std::uint64_t sequence{};
				const auto& worn = two ? g_settle.hands : a_key.hands;
				g_settle.fist = worn[0] != a_key.melee && worn[1] == a_key.melee;
				if (worn[0] == a_key.melee || (g_settle.sprint && g_settle.fist)) (g_settle.sprint ? g_settle.next : g_settle.motion) = ++sequence;
				DualMounted::RebindGrip(a_key.hands, g_settle.hands, !IsTwoHanded() && g_settle.hands[1] == a_key.melee);
			}
			a_key.why = a_key.say = nullptr;
			return true;
		}

		void RememberStance(RE::PlayerCharacter* a_pc, Key& k)
		{
			k.hands = HeldForms(a_pc);
			k.two = g_two.load();
			k.fists = g_fists.load();
			k.afterSwing = k.meleeTap || SwingActive(a_pc);
		}

		bool SameStance(const RE::PlayerCharacter* a_pc, const Key& k)
		{
			return k.two == g_two.load() && k.fists == g_fists.load() && k.hands == HeldForms(a_pc);
		}

		void QueueGrip(RE::PlayerCharacter* a_pc, Key& k)
		{
			k.done = true;
			if (!SameStance(a_pc, k)) {
				NoteGrip(k, "Canceled after an equipment change");
				return;
			}

			if (g_request.down && SameStance(a_pc, g_request)) {
				NoteGrip(k, "Already queued");
				LogPress(a_pc, k, "already queued");
				return;
			}
			k.melee = MeleeWeapon(a_pc);
			NoteGrip(k, k.melee ? "Grip selected for next attack" : k.afterSwing ? "Queued until the attack ends" : g_settle.on ? "Queued until the weapon is ready" : "Queued");
			g_request = k;
			g_request.handler = nullptr;
		}

		void UpdateKey(RE::PlayerCharacter* a_pc, float a_dt)
		{
			auto& k = g_key;
			auto& pending = g_request;
			if (!k.down && !pending.down) return;
			if (!GetConfig().enabled || !GetConfig().gripSwitch || !CustomKeys::Gameplay()) {
				if (pending.down || !k.done) NoteGrip(pending.down ? pending : k, "Canceled outside gameplay");
				k = {};
				pending = {};
				return;
			}
			if (k.down) {
				++k.frames;
				if ((k.quiet += a_dt) > 0.4f) {
					const Key was = std::exchange(k, Key{});
					const auto* st = a_pc->AsActorState();
					if (!was.done && was.taken && SameStance(a_pc, was) && !Barred(a_pc) && st &&
						st->GetWeaponState() == RE::WEAPON_STATE::kDrawn && !pending.down) {
						SendTap(a_pc, was, "its release was not seen: a tap");
					} else if (!was.done) {
						NoteGrip(was, "Release not received");
					}
				} else if (!k.taken && HeldFor(k) >= HoldTime()) Tell(k);
			}

			if (!pending.down) return;
			const auto* st = a_pc->AsActorState();
			const char* result = nullptr;
			pending.age += a_dt;
			if (!st || !GripReady(st->GetWeaponState()) || g_sheathe || !SameStance(a_pc, pending) ||
				Barred(a_pc) || a_pc->IsInKillMove() || st->IsBleedingOut()) {
				pending.why = "stance or hands changed";
			} else if (pending.age > 30.0f) {
				pending.why = "grip request expired";
			} else if (g_settle.on) {
				return;
			} else if (float phase = 0.0f; SwingActive(a_pc) || (SprintEquip(a_pc) && PoseEngine::GetHoldSprintPhase(phase))) {
				pending.afterSwing = true;
				if (!DualMounted::IsHoldingAttack()) pending.swingTime += a_dt;
				if (pending.swingTime < 5.0f) return;
				pending.why = "attack did not end";
			} else if (TryHold(a_pc, pending)) {
				result = pending.say;
				if (pending.why) Tell(pending);
			} else {
				const bool stillHeld = k.down && k.done && !pending.own && k.at == pending.at;
				if ((stillHeld && !pending.melee) || (pending.recovery += a_dt) < 0.60f) return;
				result = "Canceled while waiting";
				if (!pending.afterSwing) Tell(pending);
			}
			const Key was = std::exchange(pending, Key{});
			NoteGrip(was, result ? result : was.why ? was.why : "Grip changed");
			LogPress(a_pc, was, was.why ? std::format("not changed: {}", was.why) : std::string("grip changed"));
		}
	}

	bool IsTwoHanded() { return g_two.load(); }
	HandMove MeleeChange(const RE::PlayerCharacter* pc, bool drawn)
	{
		auto& s = g_settle;
		if (s.motion && (!drawn || g_sheathe || s.two != g_two.load() || !GetConfig().gripSwitch || s.hands != HeldForms(pc)))
			s.motion = 0;
		return { s.motion, s.fist, ChangeWaits(), s.stride };
	}
	bool ChangeWaits() { return g_settle.on && g_settle.next; }
	bool BeforeNextAttack()
	{
		return !g_sheathe && ((g_request.down && g_request.melee) || (g_settle.on && g_settle.melee && !g_settle.late));
	}

	bool ChangesInSprint() { return Clock::now().time_since_epoch().count() < g_strideUntil.load(); }

	bool DrawingMelee(RE::WEAPON_STATE state)
	{
		return g_settle.on && g_settle.melee && !g_sheathe &&
			(state == RE::WEAPON_STATE::kDrawing || state == RE::WEAPON_STATE::kWantToDraw);
	}
	bool IsStaffMelee() { return g_two.load() && g_staff.load(); }
	bool IsTwoHandStaff() { return IsStaffMelee() && g_kind.load() == static_cast<int>(GripCore::Kind::kStaff); }

	RE::TESForm* Original(RE::TESForm* a_form)
	{
		if (const auto* shadow = ShadowOf(a_form)) {
			if (auto* real = shadow->real.load()) return real;
		}
		return a_form;
	}

	const RE::TESForm* Original(const RE::TESForm* a_form) { return Original(const_cast<RE::TESForm*>(a_form)); }

	bool KeyInput(RE::PlayerCharacter* a_pc, RE::PlayerInputHandler* a_handler, RE::ButtonEvent* a_ev, bool a_meleeTap)
	{
		auto& k = g_key;
		if (!a_pc || !a_ev || !GetConfig().enabled || !GetConfig().gripSwitch || CustomKeys::Set(CustomKeys::Action::kGrip, a_ev->GetDevice())) return false;
		const auto now = Clock::now();
		if (a_ev->IsDown()) {
			if (k.down && !k.done) LogPress(a_pc, k, "pressed again before its release was seen");
			k = {};
			const auto no = Refuse(a_pc);
			if (a_meleeTap && no.why) return false;
			k.meleeTap = a_meleeTap;
			k.down = true;
			k.taken = !no.why;
			if (k.taken) RememberStance(a_pc, k);
			k.why = no.why;
			k.say = no.say;
			k.handler = a_handler;
			k.device = a_ev->GetDevice();
			k.code = a_ev->GetIDCode();
			k.at = k.last = now;
			return k.taken;
		}
		if (!k.down || a_ev->GetDevice() != k.device || a_ev->GetIDCode() != k.code) return false;
		k.last = now;
		k.quiet = 0.0f;
		const bool up = Keys::LetGo(*a_ev);
		if (!up) ++k.held;
		k.duration = std::max(k.duration, a_ev->HeldDuration());
		const bool taken = k.taken;

		if (taken && !k.done && (k.duration >= HoldTime() || (k.held && HeldFor(k) >= HoldTime()))) QueueGrip(a_pc, k);
		if (!up) return taken;
		const Key was = std::exchange(k, Key{});
		if (!taken) {
			NoteGrip(was, was.why ? was.why : "Passed to the game");
			LogPress(a_pc, was, std::format("{}; the game had the key", was.why));
		} else if (!was.done && SameStance(a_pc, was) && !Barred(a_pc)) {
			if (g_request.down) NoteGrip(g_request, "Canceled by a tap");
			g_request = {};
			SendTap(a_pc, was, "a tap");
		} else if (!was.done) {
			NoteGrip(was, "Stance or hands changed");
		}
		return taken;
	}

	void PressKey(RE::PlayerCharacter* a_pc, RE::INPUT_DEVICE a_device, std::uint32_t a_code)
	{
		if (!a_pc || !GetConfig().enabled || !GetConfig().gripSwitch) return;
		Key k{};
		const auto no = Refuse(a_pc);
		const std::string_view why = no.why ? no.why : "";
		k.down = k.own = true;
		k.taken = why.empty() || why == "blocking" || why == "casting";
		k.why = no.why;
		k.say = no.say;
		k.device = a_device;
		k.code = a_code;
		k.at = k.last = Clock::now();
		k.duration = HoldTime();
		if (k.taken) {
			RememberStance(a_pc, k);
			QueueGrip(a_pc, k);
		} else {
			NoteGrip(k, no.why);
			Tell(k);
			LogPress(a_pc, k, no.why);
		}
	}

	void ResetKey()
	{
		g_settle.RestoreTiming();
		if (g_request.down) NoteGrip(g_request, "Canceled on pause or reset");
		if (g_key.down && !g_key.done) NoteGrip(g_key, "Canceled on pause or reset");
		g_key = {};
		g_request = {};
	}

	void Update(float a_dt)
	{
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (!g_hooksOk || !pc) {
			g_settle.Stop();
			return;
		}
		if (!g_mainKnown) {
			g_mainKnown = true;
			g_mainThread = ::GetCurrentThreadId();
		}
		ClearStrays();
		const auto& cfg = GetConfig();
		if (!cfg.gripSwitch || !cfg.enabled) {
			ResetKey();
			g_remember = 0;
		}
		const auto* st = pc->AsActorState();
		if (!st || !pc->Get3D()) {
			ResetKey();
			RestoreSpells(pc, "no body");
			SpellArt(nullptr);
			g_sheathe = false;
			SwapOut(pc, "no body");
			g_settle.Stop();
			return;
		}

		if (g_resume.owner) {
			const auto held = std::exchange(g_resume, SpellHands{});
			if (!cfg.gripSwitch || Barred(pc) || st->GetWeaponState() != RE::WEAPON_STATE::kDrawn || Casting(pc) || !ToFists(pc, &held)) g_showExit = true;
		}
		if (g_saved) {
			const RE::FormID saved = std::exchange(g_saved, 0u);
			Hand hand;
			if (cfg.gripSwitch && !g_two.load() && !Barred(pc) && st->GetWeaponState() == RE::WEAPON_STATE::kDrawn && SingleWeapon(pc, hand) && hand.weapon->GetFormID() == saved && SwapIn(pc, hand.weapon, hand.left)) {
				if (Logs()) logger::info("Grip: resumed stance with {} after the save", Name(hand.weapon));
			} else {
				g_showExit.store(true);
			}
		}

		if (g_fists) {
			const auto state = st->GetWeaponState();
			const auto* reason = Barred(pc);
			if (reason || state == RE::WEAPON_STATE::kSheathed || state == RE::WEAPON_STATE::kSheathing || state == RE::WEAPON_STATE::kWantToSheathe ||
				pc->GetEquippedObject(false) || pc->GetEquippedObject(true) || pc->GetActorRuntimeData().currentProcess != g_spells.owner) {
				RestoreSpells(pc, reason ? reason : "equipment changed");
				g_showExit = true;
				if (!reason) g_sheathe = false;
			} else if (!cfg.gripSwitch && !NotNow(pc, true) && RestoreSpells(pc, "grip switching off")) {
				StartSettle(pc, false);
			}
		}
		if (g_two.load()) {
			const auto* process = pc->GetActorRuntimeData().currentProcess;
			const auto ws = st->GetWeaponState();
			const int hand = g_swap.left ? 0 : 1;
			const auto* other = g_swap.second ? g_second.weapon : g_swap.dual ? g_swap.wasObject[1 - hand] : g_main.weapon;
			const bool ours = process && process->equippedObjects[hand] == g_main.weapon && process->equippedObjects[1 - hand] == other;
			if (!ours) {
				SwapOut(pc, "the hands were changed from outside");
				g_showExit.store(true);
			} else if (ws == RE::WEAPON_STATE::kSheathed || ws == RE::WEAPON_STATE::kSheathing || ws == RE::WEAPON_STATE::kWantToSheathe) {
				LeaveForSheathe(pc);
			} else if (const char* why = Barred(pc)) {
				const bool back = pc->IsOnMount() || st->IsSwimming();
				LeaveQuietly(pc, why, back && !g_sheathe && cfg.enabled && cfg.gripSwitch);
			} else if (!cfg.gripSwitch || (g_swap.staff ? !cfg.staffMelee : !cfg.twoHandGrip)) {
				if (!NotNow(pc, true)) Leave(pc, "setting off", false);
			}
		}

		UpdateKey(pc, a_dt);
		if (g_sheathe) {
			g_remember = 0;
			const auto ws = st->GetWeaponState();
			if (ws == RE::WEAPON_STATE::kSheathed || ws == RE::WEAPON_STATE::kWantToSheathe || ws == RE::WEAPON_STATE::kSheathing || pc->IsDead() || !HasHumanBody(pc)) {
				g_sheathe = false;
			} else if (Barred(pc) || (g_waitSheathe += a_dt) > 3.0f) {
				if (g_two) LeaveForSheathe(pc);
				else if (RestoreSpells(pc, "sheathe")) pc->OnItemEquipped(false);
				if (g_sheathe.exchange(false)) pc->DrawWeaponMagicHands(false);
			} else if (!NotNow(pc, true)) {
				if (g_two) Leave(pc, "sheathe", false);
				else if (g_fists && RestoreSpells(pc, "sheathe")) StartSettle(pc, false);
				else if (!g_nodeMoved && g_sheathe.exchange(false)) {
					if (Logs()) logger::info("Grip: sheathe in normal stance, graph hand types right {} left {}, sprint {}", GraphInt(pc, "iRightHandType"), GraphInt(pc, "iLeftHandType"), st->IsSprinting());
					pc->DrawWeaponMagicHands(false);
				}
			}
		} else g_waitSheathe = 0.0f;
		SpellArt(pc);

		if (g_showExit.load() && !g_two.load() && !SwingActive(pc) && !GraphBool(pc, "IsEquipping") && !GraphBool(pc, "IsUnequipping")) {
			g_showExit.store(false);
			const int right = TypeOf(pc->GetEquippedObject(false)), left = TypeOf(pc->GetEquippedObject(true));
			const bool wrong = (right >= 0 && GraphInt(pc, "iRightHandType") != right) || (left >= 0 && GraphInt(pc, "iLeftHandType") != left);
			if (wrong) {
				if (st->GetWeaponState() == RE::WEAPON_STATE::kDrawn && !Barred(pc)) StartSettle(pc, false);
				else if (!pc->IsDead() && HasHumanBody(pc)) pc->OnItemEquipped(false);
			}
		}
		UpdateSettle(pc, a_dt);
		static float s_wrong = 0.0f;
		const bool across = g_two.load() && GraphInt(pc, g_swap.dual && g_swap.left ? "iLeftHandType" : "iRightHandType") == TypeOf(g_main.weapon) &&
			(!g_swap.second || GraphInt(pc, "iLeftHandType") == TypeOf(g_second.weapon));
		s_wrong = g_two.load() && !g_settle.on && !across ? s_wrong + a_dt : 0.0f;
		if (s_wrong > 0.8f && !SwingActive(pc)) {
			s_wrong = 0.0f;
			Leave(pc, "the graph does not take the grip", false);
		}

		if (st->GetWeaponState() == RE::WEAPON_STATE::kSheathed) g_remember = 0;
		if (g_remember && !g_two.load() && !g_settle.on) {
			Hand hand;
			if (!GetConfig().rememberGrip || !HasHumanBody(pc) || !SingleWeapon(pc, hand) || hand.weapon->GetFormID() != g_remember) {
				g_remember = 0;
			} else if (st->GetWeaponState() == RE::WEAPON_STATE::kDrawn && !Barred(pc) && !NotNow(pc)) {
				Enter(pc, "held so before");
			}
		}

		const bool waits = ChangeWaits();
		const bool shown = waits ? !g_settle.two : g_two.load() && (!g_settle.on || across);
		const auto ramp = [a_dt](float& t, bool up) { t = std::clamp(t + (up ? a_dt : -a_dt) / g_settle.fade, 0.0f, 1.0f); };
		ramp(g_handsT, shown);
		g_hands.store(GripCore::Smooth01(g_handsT));
		const bool leftWorn = g_two.load() && g_swap.left && !g_swap.dual;
		if (g_nodeMoved && !leftWorn) {
			std::lock_guard lk(g_lock);
			PlaceModel(pc, g_swap.original, false);
		}
		ramp(g_toWeaponT, shown && (waits ? g_settle.fist : leftWorn));
		g_toWeapon.store(GripCore::Smooth01(g_toWeaponT));
		if (leftWorn && g_toWeaponT >= 1.0f && Clock::now() >= g_movesUntil) PlaceModel(pc, g_swap.original, true);
	}

	PoseWant WantedPose(bool a_firstPerson)
	{
		PoseWant p{};
		p.want.kind = static_cast<GripCore::Kind>(g_kind.load());
		p.want.hands = g_hands.load();
		p.want.toWeapon = g_toWeapon.load();
		p.want.staffAt = g_staffAt[a_firstPerson ? 1 : 0].load();
		if (p.want.kind == GripCore::Kind::kStaffPair) p.want.secondAt = g_secondAt[a_firstPerson ? 1 : 0].load();
		p.on = p.want.hands > 0.0f || p.want.toWeapon > 0.0f;
		return p;
	}

	void NotePose(const GripCore::Got& a_got, bool a_firstPerson)
	{
		static std::atomic<std::int64_t> s_at[2]{};
		const auto now = Clock::now().time_since_epoch().count();
		auto& at = s_at[a_firstPerson ? 1 : 0];
		if (now - at.load() < std::chrono::duration_cast<Clock::duration>(std::chrono::seconds(4)).count() || !Logs()) return;
		at.store(now);
		logger::info("Grip pose ({} person): fists {:.1f} apart in the clip, {:.1f} on the shaft, left fist {:.1f} off the axis, arm short by {:.1f}, weight {:.2f}, weapon node of the left hand {:.2f} over",
			a_firstPerson ? "first" : "third", a_got.apart, a_got.wanted, a_got.off, a_got.shortBy, a_got.weight, g_toWeapon.load());
	}

	void OnSaveGame()
	{
		g_settle.RestoreTiming();
		auto* pc = RE::PlayerCharacter::GetSingleton();
		{
			std::lock_guard lk(g_lock);
			if (g_fists && pc) {
				g_resume = g_spells;
				RestoreSpells(pc, "save");
			}
			const RE::FormID id = g_swap.original ? g_swap.original->GetFormID() : 0;
			if (g_two.load() && pc && SwapOut(pc, "for the save")) g_saved = id;
		}
		if (!g_hooksOk || !pc || !g_main.weapon) return;
		NoteStray(pc->GetFormID());
		ClearStrays();
	}

	void OnPreLoadGame()
	{
		std::lock_guard lk(g_lock);
		SwapOut(RE::PlayerCharacter::GetSingleton(), "loading");
		for (auto* shadow : { &g_main, &g_second }) {
			if (shadow->weapon && shadow->id) {
				shadow->weapon->SetFormID(0, false);
				shadow->id = 0;
			}
		}
		ResetState();
	}

	void ResetState()
	{
		std::lock_guard lk(g_lock);
		RestoreSpells(RE::PlayerCharacter::GetSingleton(), "reset");
		SpellArt(nullptr);
		g_resume = {};
		g_sheathe = false;
		g_waitSheathe = 0.0f;
		SwapOut(RE::PlayerCharacter::GetSingleton(), "reset");
		g_swap = {};
		g_settle.Stop();
		g_settle = {};
		g_showExit.store(false);
		g_nodeMoved = false;
		g_saved = 0;
		for (auto* shadow : { &g_main, &g_second }) {
			shadow->real = nullptr;
			shadow->left = false;
			shadow->extra = 0;
		}
		{
			std::lock_guard strays(g_strayLock);
			g_strayIn.clear();
		}
		g_remember = 0;
		ResetKey();
		g_toldOff = false;
		g_toldHands.clear();
		g_handsT = g_toWeaponT = 0.0f;
		g_hands.store(0.0f);
		g_toWeapon.store(0.0f);
	}

	void OnDataLoaded()
	{
		if (REL::Module::IsVR()) {
			logger::info("Grip: not in VR, the hands follow the controllers there");
			return;
		}

		struct Site
		{
			const char* name;
			std::uintptr_t at;
			std::uint64_t aeCallee;
			const char* bad{ nullptr };
		};
		Site equip{ "equip hook", RELOCATION_ID(37938, 38894).address() + REL::Relocate(0xE5, 0x170), 38929 };
		Site unequip{ "unequip hook", RELOCATION_ID(37945, 38901).address() + REL::Relocate(0x138, 0x1B9), 38934 };
		Site spells[]{ { "spell equip hook", RELOCATION_ID(37939, 38895).address() + REL::Relocate(0x47, 0x47), 38928 },
			{ "spell equip hook (menus)", RELOCATION_ID(37952, 38908).address() + REL::Relocate(0xD7, 0xD7), 38928 },
			{ "spell equip hook (hotkeys)", RELOCATION_ID(37950, 38906).address() + REL::Relocate(0xC5, 0xCA), 38928 } };
		{
			const REL::Offset2ID ids;
			for (auto* site : { &equip, &unequip, &spells[0], &spells[1], &spells[2] }) site->bad = NoCall(site->at, site->aeCallee, ids);
		}
		const auto spellCallee = Offsets::CallTarget(spells[0].at);
		for (auto* site : { &spells[1], &spells[2] }) {
			const auto callee = Offsets::CallTarget(site->at);
			if (!site->bad && callee != spellCallee && Offsets::IsInsideGameImage(callee) && Offsets::IsInsideGameImage(spellCallee)) site->bad = "its target is not that of the first one";
		}
		for (const auto* site : { &equip, &unequip, &spells[0] }) {
			if (!site->bad) continue;
			logger::warn("Grip: {} at {:X}: {}. The both-handed grip stays off", site->name, site->at, site->bad);
			return;
		}

		auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
		auto* policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
		const auto* known = RE::TESForm::LookupByID<RE::TESObjectWEAP>(kIronWarhammer);
		if (!policy || !known || static_cast<RE::FormID>(policy->GetHandleForObject(static_cast<RE::VMTypeID>(RE::FormType::Weapon), known)) != known->GetFormID()) {
			logger::warn("Grip: Papyrus makes its handles in another way. The both-handed grip stays off");
			return;
		}
		REL::Relocation<std::uintptr_t> scripts{ *reinterpret_cast<const std::uintptr_t*>(policy) };
		auto* events = RE::ScriptEventSourceHolder::GetSingleton();
		if (!events) {
			logger::warn("Grip: no script events. The both-handed grip stays off");
			return;
		}

		if (REL::Module::get().version() == REL::Version(1, 6, 1170, 0)) g_slotProven.store(true);
		g_prevEquip = Chain(equip.name, equip.at, &EquipThunk);
		g_prevUnequip = Chain(unequip.name, unequip.at, &UnequipThunk);
		const InnerFn spellThunks[]{ &EquipSpellThunk<0>, &EquipSpellThunk<1>, &EquipSpellThunk<2> };
		for (int i = 0; i < 3; ++i) {
			if (spells[i].bad) logger::warn("Grip: {} at {:X} left out: {}", spells[i].name, spells[i].at, spells[i].bad);
			else g_prevEquipSpell[i] = Chain(spells[i].name, spells[i].at, spellThunks[i]);
		}

		REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_PlayerCharacter[0] };

		const auto slot = [](const REL::Relocation<std::uintptr_t>& a_table, std::size_t a_index) { return reinterpret_cast<const std::uintptr_t*>(a_table.address())[a_index]; };
		g_prevRemoveItem = reinterpret_cast<RemoveItemFn>(slot(vtbl, 0x56));
		g_prevDraw = reinterpret_cast<DrawFn>(slot(vtbl, 0xA6));
		g_prevEquipped = reinterpret_cast<EquippedFn>(slot(vtbl, 0xB2));
		g_prevHandle = reinterpret_cast<HandleFn>(slot(scripts, 0x04));
		std::atomic_thread_fence(std::memory_order_seq_cst);
		vtbl.write_vfunc(0x56, &RemoveItemThunk);
		vtbl.write_vfunc(0xA6, &DrawThunk);
		vtbl.write_vfunc(0xB2, &EquippedThunk);
		scripts.write_vfunc(0x04, &HandleThunk);
		static auto& s_sink = *new ContainerSink();
		events->AddEventSink<RE::TESContainerChangedEvent>(&s_sink);
		g_hooksOk = g_prevEquip && g_prevEquipSpell[0] && g_prevUnequip && g_prevRemoveItem && g_prevDraw && g_prevHandle;
		logger::info("Grip: {} (staff melee {}, two-handed grip {}, hold {:.2f} s)", g_hooksOk ? "ready" : "NOT available", GetConfig().staffMelee, GetConfig().twoHandGrip, GetConfig().gripHoldTime);
	}
}
