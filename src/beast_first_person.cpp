// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "beast_first_person.h"

#include "beast_arms.h"
#include "beast_arms_skin.h"
#include "beast_change.h"
#include "beast_combat.h"
#include "beast_view_link.h"
#include "config.h"
#include "havok_clip_replacer.h"
#include "mounted_first_person.h"
#include "offsets.h"
#include "tdm_builtin.h"

namespace VPC::BeastFirstPerson
{
	namespace
	{
		constexpr float kSettleTime = 0.15f;
		constexpr float kRetryTime = 0.25f;
		constexpr int kMaxTries = 6;

		const void* g_doneGraph{ nullptr };
		const void* g_pendingGraph{ nullptr };
		const void* g_race{ nullptr };
		float g_timer{ 0.0f };
		int g_tries{ 0 };

		bool ContainsNoCase(std::string_view a_hay, std::string_view a_needle)
		{
			if (a_needle.size() > a_hay.size()) return false;
			for (std::size_t i = 0; i + a_needle.size() <= a_hay.size(); ++i) {
				bool eq = true;
				for (std::size_t j = 0; j < a_needle.size() && eq; ++j) {
					eq = std::tolower(static_cast<unsigned char>(a_hay[i + j])) == std::tolower(static_cast<unsigned char>(a_needle[j]));
				}
				if (eq) return true;
			}
			return false;
		}

		const RE::BShkbAnimationGraph* ActiveFirstPersonGraph(RE::PlayerCharacter* a_pc)
		{
			RE::BSAnimationGraphManagerPtr manager;
			if (!a_pc->GetAnimationGraphManager(manager) || !manager) return nullptr;
			auto& rt = manager->GetRuntimeData();
			RE::BSSpinLockGuard lk(rt.updateLock);
			if (rt.activeGraph >= manager->graphs.size()) return nullptr;
			const auto* graph = manager->graphs[rt.activeGraph].get();
			if (!graph || !graph->projectName.c_str()) return nullptr;
			return ContainsNoCase(graph->projectName.c_str(), "firstperson") ? graph : nullptr;
		}

		bool SpellInHand(RE::PlayerCharacter* a_pc)
		{
			for (const bool left : { false, true }) {
				const auto* obj = a_pc->GetEquippedObject(left);
				if (obj && (obj->Is(RE::FormType::Spell) || obj->Is(RE::FormType::Scroll))) return true;
			}
			return false;
		}

		void LogGraphState(RE::PlayerCharacter* a_pc, const char* a_when)
		{
			std::int32_t itemState = -99, right = -99, left = -99;
			bool equipOk = false, attackReady = false, equipping = false;
			a_pc->GetGraphVariableInt("iEquippedItemState", itemState);
			a_pc->GetGraphVariableInt("iRightHandEquipped", right);
			a_pc->GetGraphVariableInt("iLeftHandEquipped", left);
			a_pc->GetGraphVariableBool("bEquipOK", equipOk);
			a_pc->GetGraphVariableBool("IsAttackReady", attackReady);
			a_pc->GetGraphVariableBool("IsEquipping", equipping);
			logger::info("Beast form first person: graph {} - iEquippedItemState={} iRightHandEquipped={} iLeftHandEquipped={} "
						 "bEquipOK={} IsAttackReady={} IsEquipping={}",
				a_when, itemState, right, left, equipOk, attackReady, equipping);
		}

		const void* g_checkGraph{ nullptr };
		float g_checkTimer{ -1.0f };

		using BeastArms::Attack;
		using BeastArms::Body;
		using BeastArms::Cast;
		using BeastArms::Form;

		constexpr int kWolf = 1, kLord = 2;
		constexpr int FormBit(Form form)
		{
			if (form == Form::kLord) return kLord;
			return form == Form::kWolf || form == Form::kBear ? kWolf : 0;
		}
		int EnabledForms()
		{
			const auto& cfg = GetConfig();
			if (!cfg.enabled) return 0;
			return (cfg.werewolfFirstPerson ? kWolf : 0) | (cfg.vampireLordFirstPerson ? kLord : 0);
		}

		using FnSwapGraph = void (*)(RE::PlayerCharacter*);
		FnSwapGraph g_swapGraph{ nullptr };
		bool g_installed{ false };

		using FnState = void (*)(RE::FirstPersonState*);
		using FnStateUpdate = void (*)(RE::FirstPersonState*, RE::BSTSmartPointer<RE::TESCameraState>&);
		using FnTranslation = void (*)(RE::FirstPersonState*, RE::NiPoint3&);
		FnState g_origBegin{ nullptr }, g_origEnd{ nullptr };
		FnStateUpdate g_origStateUpdate{ nullptr };
		FnTranslation g_origTranslation{ nullptr };

		const char* g_otherMod{ nullptr };
		bool g_headBlocked{};
		std::atomic_bool g_watchClips{ false };
		std::atomic_bool g_holdThirdPerson{ false };
		std::atomic_int g_heldThirdPerson{ 0 };
		std::atomic_uint32_t g_frame{ 0 };

		BeastArms::Change g_change;
		BeastArms::EyeGlide g_eyeGlide;
		std::atomic_int g_keepReady{ 0 };
		std::atomic_int g_changing{ 0 };
		bool g_hidAll = false;
		bool g_onlySeen = false;
		std::atomic_int g_askThere{ 0 };
		std::atomic_int g_askBack{ 0 };
		std::atomic_bool g_geometryHeld{ false };
		std::atomic_int g_letThrough{ 0 };
		std::atomic_int g_heldCamera{ 0 };
		std::atomic_uint32_t g_wolfClip{ 0 }, g_lordClip{ 0 };
		std::atomic_int g_landed{ 0 };
		std::atomic<float> g_now{ 1.0f };

		struct View
		{
			bool active{ false };
			bool foreign{ false };
			bool checked{ false };
			bool povOpened{ false };
			bool shown{ false };
			const void* rotation{ nullptr };
			bool wasHuman{ true };
			bool loaded{ true };
			float settle{ 0.0f };
			const void* manager{ nullptr };
			bool asked{ false };
			bool touched{ false };
			int wrongFor{ 0 };

			bool back{ false };
			float backWait{ 0.0f }, backTime{ 0.0f }, sinceFirst{ 9.0f };

			bool known{ false };
			RE::NiPoint3 last{};
			float speed{ 0.0f }, rise{ 0.0f }, fell{ 0.0f }, airTime{ 0.0f }, lifted{ 0.0f }, landed{ 9.0f }, hard{ 0.0f };
			bool air{ false }, seenDrawn{ false };
			float yaw{ 0.0f }, pitch{ 0.0f }, eye{ 0.0f };
			bool quick{ false };
			bool bodyGraph{ false };
			Form form{ Form::kWolf };
			RE::NiTransform view{};
			BeastArms::Pose pose[2]{};
			bool posed{ false };
			float release[2]{ 0.0f, 0.0f };
			int cast[2]{ 0, 0 };
			RE::FormID castingForm[2]{};
			bool stream[2]{ false, false };
			float charge[2]{};
			std::optional<BeastArms::V3> heldArm[2];
			float leaving[2]{ 0.0f, 0.0f };
			std::chrono::steady_clock::time_point at{};
			float eyesIn{ 0.0f };
			bool told{ false };
			bool enabled{ false };

			BeastView::Input seen{};
			BeastView::Attack blows{};
			int turns[2]{ 0, 0 };
			float sinceAttack{ 99.0f };
			float along{ 0.0f }, across{ 0.0f };
			std::uint32_t hitOf{ 0 };
			std::uint32_t shownOf{ 0 };
			bool claws{ false };
			float seam{ 9.0f };
			BeastArms::Arm arms[2]{};
			BeastView::Shown claw[2]{};
			BeastView::Lens lens{};
			float fov{ 0.0f };
		};
		View g_view;
		BeastArms::Animator& Anim()
		{
			static auto* a = new BeastArms::Animator();
			return *a;
		}
		BeastView::View& Claws()
		{
			static auto* v = new BeastView::View();
			return *v;
		}

		struct Notes
		{
			std::mutex lock;
			Attack attack{};
			BeastView::Running run{};
			BeastView::Running before{};
			float began{ 0.0f };
			std::uint32_t serial{ 0 };
			float length{ 0.0f };
			std::uint32_t seen{ 0 };
			float at{ 0.0f };
			bool late{ false };
			int clips{ 0 };
			bool foursAttack{ false };
			Body body{ Body::kNormal };
			std::uint32_t bodySeen{ 0 };
			float phase{ 0.0f };
			std::uint32_t foursSeen{ 0 };
			float stride[2]{};
			std::uint32_t strideSeen[2]{};
			std::uint32_t throwSeen[2]{};
			float throwTime[2]{};
			std::string file;
			std::string name;
			bool fresh{ false };
		};
		Notes& TheNotes()
		{
			static auto* n = new Notes();
			return *n;
		}

		bool Recent(std::uint32_t frame) { return frame != 0 && g_frame.load() - frame <= 2; }

		std::string FileName(const char* path)
		{
			std::string_view v{ path ? path : "" };
			if (const auto p = v.find_last_of("\\/"); p != std::string_view::npos) v.remove_prefix(p + 1);
			std::string s(v);
			for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			return s;
		}

		int Rank(Body b)
		{
			switch (b) {
			case Body::kPaired: return 5;
			case Body::kFeed: return 4;
			case Body::kHowl: return 3;
			case Body::kBatDash: return 2;
			case Body::kChange: return 2;
			case Body::kStagger: return 1;
			default: return 0;
			}
		}
		Body BodyOf(std::string_view n)
		{
			const auto has = [&](std::string_view p) { return n.find(p) != std::string_view::npos; };
			if (has("feeding")) return Body::kFeed;
			if (has("howl")) return Body::kHowl;
			if (has("batsprint")) return Body::kBatDash;
			if (has("stagger") || has("recoil")) return Body::kStagger;
			if (has("bleedout") || has("getup") || has("death") || has("wellescape")) return Body::kPaired;
			if (has("transform")) return Body::kChange;
			return Body::kNormal;
		}

		int HitTimes(const RE::hkbClipGenerator* clip, const RE::hkbContext& ctx, float length, float (&times)[12], const char* tag = "HitFrame")
		{
			int count = 0;
			const auto* data = ctx.behavior ? ctx.behavior->data.get() : nullptr;
			const auto* strings = data ? data->stringData.get() : nullptr;
			for (const auto* list : { clip->triggers.get(), clip->originalTriggers.get() }) {
				if (!list || !strings) continue;
				for (const auto& t : list->triggers) {
					const auto id = static_cast<std::int32_t>(t.event.id);
					if (id < 0 || id >= static_cast<std::int32_t>(strings->eventNames.size()) || count >= 12) continue;
					const char* event = strings->eventNames[id].c_str();
					if (!event || ::_stricmp(event, tag) != 0) continue;

					times[count++] = t.relativeToEndOfClip ? length - clip->cropEndAmountLocalTime + t.localTime : t.localTime + clip->cropStartAmountLocalTime;
				}
			}
			std::sort(times, times + count);
			return count;
		}
		bool HasHit(const RE::hkbClipGenerator* clip, const RE::hkbContext& ctx)
		{
			float times[12]{};
			return HitTimes(clip, ctx, 0.0f, times) > 0;
		}

		std::size_t BodyLength(std::uintptr_t a, std::size_t most) noexcept
		{
			__try {
				DWORD64 base = 0;
				const auto* f = ::RtlLookupFunctionEntry(a, &base, nullptr);
				if (f && base + f->BeginAddress == a) {
					auto end = f->EndAddress;
					for (int i = 0; i < 64; ++i) {
						const auto* next = ++f;
						if (next->BeginAddress != end) break;
						const bool chained = (next->UnwindData & 1) || ((*reinterpret_cast<const std::uint8_t*>(base + next->UnwindData) >> 3) & UNW_FLAG_CHAININFO);
						if (!chained) break;
						end = next->EndAddress;
					}
					return std::min<std::size_t>(most, static_cast<std::size_t>(base + end - a));
				}
				const auto* p = reinterpret_cast<const std::uint8_t*>(a);
				for (std::size_t i = 0; i + 3 < most; ++i) {
					if (p[i] == 0xCC && p[i + 1] == 0xCC && p[i + 2] == 0xCC) return i;
				}
				return most;
			} __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
		}
		bool SwapsGraphs(std::uintptr_t a) noexcept
		{
			const auto n = BodyLength(a, 0x400);
			__try {
				const auto* p = reinterpret_cast<const std::uint8_t*>(a);
				bool two = false, other = false;
				for (std::size_t i = 0; i + 8 < n; ++i) {
					if (p[i] == 0x83 && p[i + 1] >= 0x78 && p[i + 1] <= 0x7F && p[i + 2] == 0x50 && p[i + 3] == 0x02) two = true;
					if (p[i] == 0xFF && p[i + 1] >= 0xC8 && p[i + 1] <= 0xCF && p[i + 2] == 0x83 && p[i + 3] >= 0xE0 && p[i + 3] <= 0xE7 && p[i + 4] == 0x01) other = true;
				}
				return two && other;
			} __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
		}
		std::uintptr_t FirstCall(std::uintptr_t a, std::size_t n) noexcept
		{
			for (std::size_t i = 0; i < n; ++i) {
				const auto to = Offsets::CallTarget(a + i);
				if (to && (to & 15) == 0 && Offsets::IsInsideGameImage(to) && Offsets::ExecutablePage(to, true)) return to;
			}
			return 0;
		}

		std::uintptr_t FromGameFile(std::uintptr_t slot)
		{
			wchar_t path[1024]{};
			const auto length = ::GetModuleFileNameW(nullptr, path, 1024);
			if (!length || length >= 1024) return 0;
			std::ifstream file(std::filesystem::path(path), std::ios::binary);
			const auto read = [&](std::uint64_t at) {
				std::uint64_t value = 0;
				return file.seekg(at) && file.read(reinterpret_cast<char*>(&value), sizeof(value)) ? value : 0;
			};
			const auto base = REL::Module::get().base();
			const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
			const auto preferred = read(reinterpret_cast<std::uintptr_t>(&nt->OptionalHeader.ImageBase) - base);
			const auto rva = slot - base;
			const auto* section = IMAGE_FIRST_SECTION(nt);
			for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
				if (rva < section->VirtualAddress || rva - section->VirtualAddress >= section->SizeOfRawData) continue;
				const auto value = read(section->PointerToRawData + (rva - section->VirtualAddress));
				return preferred && value > preferred ? value - preferred + base : 0;
			}
			return 0;
		}

		std::uintptr_t FindSwap(std::uintptr_t begin)
		{
			if (!begin || !Offsets::IsInsideGameImage(begin) || !Offsets::ExecutablePage(begin, true)) return 0;
			const auto toggle = FirstCall(begin, 0x40);
			if (!toggle) return 0;
			std::uintptr_t match = 0;
			const auto n = BodyLength(toggle, 0x500);
			for (std::size_t i = 0; i < n; ++i) {
				const auto to = Offsets::CallTarget(toggle + i);
				if (!to || (to & 15) != 0 || to == match || !Offsets::IsInsideGameImage(to) || !Offsets::ExecutablePage(to, true) || !SwapsGraphs(to)) continue;
				if (match) return 0;
				match = to;
			}
			return match;
		}

		struct Graphs
		{
			const void* manager{ nullptr };
			int active{ -1 };
			bool pair{ false };
			std::optional<Form> form;
		};
		Graphs Look(RE::PlayerCharacter* pc)
		{
			Graphs g;
			RE::BSAnimationGraphManagerPtr manager;
			if (!pc || !pc->GetAnimationGraphManager(manager) || !manager) return g;
			g.manager = manager.get();
			auto& rt = manager->GetRuntimeData();
			RE::BSSpinLockGuard lk(rt.updateLock);
			g.active = static_cast<int>(rt.activeGraph);
			if (manager->graphs.size() != 2 || !manager->graphs[0] || !manager->graphs[1]) return g;
			const char *body = manager->graphs[0]->projectName.c_str(), *first = manager->graphs[1]->projectName.c_str();
			if (!body || !first) return g;
			g.pair = ContainsNoCase(first, "firstperson");
			if (ContainsNoCase(body, "vampirelord")) {
				g.form = Form::kLord;
			} else if (ContainsNoCase(body, "werewolf")) {
				const auto* race = pc->GetRace();
				const char* id = race ? race->GetFormEditorID() : nullptr;
				g.form = id && ContainsNoCase(id, "bear") ? Form::kBear : Form::kWolf;
			}
			return g;
		}

		const char* FormName(Form f) { return f == Form::kLord ? "vampire lord" : f == Form::kBear ? "werebear" : "werewolf"; }

		bool Log(int& count, int most) { return GetConfig().logDiagnostics && count++ < most; }

		void Swap(RE::PlayerCharacter* pc, const Graphs& g, int want, const char* why)
		{
			if (!g_swapGraph || !g.pair || g.active == want || g.active < 0 || g.active > 1) return;
			g_swapGraph(pc);
			g_view.touched = true;
			g_view.manager = g.manager;
			const auto after = Look(pc);
			const int now = after.active;
			if (after.manager == g.manager && now == g.active) {
				g_swapGraph = nullptr;
				g_view.touched = false;
				logger::warn("Beast first person: the function at the graph swap changes nothing in this game version, first person in beast forms is off now");
				return;
			}
			static int s_logs = 0;
			if (now != want ? s_logs++ < 60 : Log(s_logs, 60)) {
				logger::info("Beast first person: {} animations get the events now ({}){}", want == 0 ? "the beast's" : "the first-person", why, now == want ? "" : ", but the game did not change them");
			}
		}

		bool ArmReplacer(std::string_view name)
		{
			for (std::string_view known : { "Enable 1st Person For W&V.esp", "1st Person Beast Form - Growl Races.esp", "1st Person Beast Form - Merge Patch.esp" }) {
				if (name.size() == known.size() && ContainsNoCase(name, known)) return true;
			}
			return false;
		}

		int HeadForms()
		{
			return GetConfig().beastHeadCamera && HeadStyleAllowed() && MountedFirstPerson::HeadViewAvailable() ? EnabledForms() : 0;
		}

		int WantedForms()
		{
			return g_installed && g_swapGraph && !g_otherMod && !HeadForms() ? EnabledForms() : 0;
		}

		bool Ours(RE::PlayerCharacter* pc, const Graphs& g)
		{
			if (!pc || !g.pair || !g.form || !(WantedForms() & FormBit(*g.form)) || !pc->Is3DLoaded()) return false;
			if (!g_view.checked && pc->Get3D(true)) {
				g_view.checked = true;
				g_view.foreign = BeastArms::Model::OthersHaveArms(pc);
				if (g_view.foreign) logger::info("Beast first person: this {} already has first-person arms of another mod, VPC leaves it alone", FormName(*g.form));
			}
			return !g_view.foreign;
		}

		void EndRotation(RE::PlayerCharacter* pc)
		{
			const auto* manager = std::exchange(g_view.rotation, nullptr);
			bool turns = false;
			if (manager && pc && Look(pc).manager == manager && pc->GetGraphVariableBool("bAllowRotation", turns) && turns) pc->SetGraphVariableBool("bAllowRotation", false);
		}

		void OwnEye(RE::FirstPersonState* self);
		RE::FirstPersonState* FirstState()
		{
			auto* cam = RE::PlayerCamera::GetSingleton();
			return cam ? static_cast<RE::FirstPersonState*>(cam->GetRuntimeData().cameraStates[RE::CameraStates::kFirstPerson].get()) : nullptr;
		}

		void HandBack(RE::PlayerCharacter* pc)
		{
			if (!g_view.active) return;
			g_view.active = false;
			OwnEye(FirstState());
			if (!g_change.Busy()) {
				BeastArms::Model::Hide();
				BeastArms::Model::ShowHuman();
			}
			EndRotation(pc);
			g_view.eye = 0.0f;
			g_view.known = false;
			for (auto& hand : g_view.heldArm) hand.reset();
		}

		void HookedBegin(RE::FirstPersonState* self)
		{
			g_origBegin(self);
			auto* pc = RE::PlayerCharacter::GetSingleton();
			const auto g = Look(pc);
			if (!Ours(pc, g)) return;
			g_view.shown = true;
			Swap(pc, g, 0, "first person");
			if (!g_swapGraph) return;
			g_view.active = true;
			g_view.known = g_view.claws = g_view.posed = false;
			Anim().Reset();
			for (int h = 0; h < 2; ++h) {
				g_view.cast[h] = 0;
				g_view.castingForm[h] = 0;
				g_view.stream[h] = false;
				g_view.release[h] = g_view.leaving[h] = 0.0f;
			}
			static int s_logs = 0;
			if (Log(s_logs, 40)) logger::info("Beast first person: on, {}, size {:.2f}", FormName(*g.form), pc->GetScale());
		}

		void HookedEnd(RE::FirstPersonState* self)
		{
			auto* pc = RE::PlayerCharacter::GetSingleton();
			if (g_view.active) {
				HandBack(pc);
				Swap(pc, Look(pc), 1, "first person ends");
			} else if (g_view.bodyGraph) {
				Swap(pc, Look(pc), 1, "first person ends during the change");
			}
			OwnEye(self);
			g_view.bodyGraph = false;
			g_origEnd(self);
		}

		struct SharedEye
		{
			const RE::NiAVObject* node{ nullptr };
			RE::NiPoint3 original{}, written{};
			bool Ours(const RE::NiAVObject* n) const { return node && n == node && n->world.translate == written; }
		};
		SharedEye g_eye;

		void ShareEye(RE::FirstPersonState* self, const RE::NiPoint3& shown)
		{
			auto* n = self->firstPersonCameraObj;
			if (!n) return;
			if (!g_eye.Ours(n)) g_eye.original = n->world.translate;
			g_eye.node = n;
			n->world.translate = g_eye.written = shown;
		}
		void OwnEye(RE::FirstPersonState* self)
		{
			auto* n = self ? self->firstPersonCameraObj : nullptr;
			if (n && g_eye.Ours(n)) n->world.translate = g_eye.original;
			g_eye = {};
		}

		RE::NiPoint3 EyeOfModel(const RE::FirstPersonState* self, const RE::NiPoint3& fallback)
		{
			const auto* n = self ? self->firstPersonCameraObj : nullptr;
			return !n ? fallback : g_eye.Ours(n) ? g_eye.original : n->world.translate;
		}

		const RE::NiAVObject* CameraOf(RE::NiNode* root)
		{
			for (auto& c : root->GetChildren()) {
				if (c && netimmerse_cast<RE::NiCamera*>(c.get())) return c.get();
			}
			return root;
		}

		void HookedTranslation(RE::FirstPersonState* self, RE::NiPoint3& out)
		{
			g_origTranslation(self, out);
			if (g_eye.Ours(self->firstPersonCameraObj)) out += g_eye.original - g_eye.written;
			if (g_view.active) out.z += g_view.eye;
			const bool busy = g_change.Busy();
			auto* pc = busy || g_keepReady.load() || g_eyeGlide.Off() != 0.0f ? RE::PlayerCharacter::GetSingleton() : nullptr;
			if (pc) {
				const float feet = pc->GetPositionZ();
				out.z = feet + g_eyeGlide.At(out.z - feet, busy);
			} else {
				g_eyeGlide.Reset();
			}
		}

		void Frame(RE::FirstPersonState* self, RE::PlayerCharacter* pc, const Graphs& g, Form form);

		void HookedStateUpdate(RE::FirstPersonState* self, RE::BSTSmartPointer<RE::TESCameraState>& next)
		{
			g_origStateUpdate(self, next);
			auto* cam = RE::PlayerCamera::GetSingleton();
			if (!cam || !cam->IsInFirstPerson()) return;
			auto* pc = RE::PlayerCharacter::GetSingleton();
			const auto g = Look(pc);
			if (!Ours(pc, g)) {
				if (g_view.active) {
					HandBack(pc);
					Swap(pc, g, 1, "no longer a beast");
				}
				if (g_change.Busy() && (WantedForms() & FormBit(g_view.form)) &&
					(!g.form || FormBit(*g.form) == FormBit(g_view.form)) && BeastArms::Model::Ready()) {
					Frame(self, pc, g, BeastArms::Model::IsHuman() ? Form::kHuman : g_view.form);
				} else if (g_eye.node) {
					OwnEye(self);
				}
				return;
			}
			g_view.shown = true;
			if (g.active != 0) Swap(pc, g, 0, "the game had changed them");
			if (!g_swapGraph) {
				HandBack(pc);
				return;
			}
			g_view.active = true;
			Frame(self, pc, g, BeastArms::Model::IsHuman() ? Form::kHuman : *g.form);
		}

		std::atomic_bool g_locked{ false };
		std::atomic_bool g_lockedAside{ false };
		std::atomic<std::int64_t> g_lockedAt{ 0 };
		std::atomic_uint32_t g_mainThread{ 0 };

		std::int64_t Now() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

		using FnSave = void (*)(RE::PlayerCharacter*, RE::BGSSaveFormBuffer*);
		FnSave g_origSave{ nullptr };

		void HookedSave(RE::PlayerCharacter* self, RE::BGSSaveFormBuffer* buffer)
		{
			auto* cam = RE::PlayerCamera::GetSingleton();
			const bool ours = self == RE::PlayerCharacter::GetSingleton() && (((g_locked.load() || g_view.active || g_view.shown) && BeastCombat::IsBeast(self)) || g_change.There());
			if (!ours || !cam) {
				g_origSave(self, buffer);
				return;
			}
			using State = RE::CameraStates;
			auto& states = cam->GetRuntimeData().cameraStates;
			auto* first = states[State::kFirstPerson].get();
			auto* third = static_cast<RE::ThirdPersonState*>(states[State::kThirdPerson].get());
			auto& flags = self->GetPlayerFlags();
			if (!first || !third) {
				g_origSave(self, buffer);
				return;
			}
			const auto id = first->id;
			const float zoom = third->targetZoomOffset;
			const bool outside = flags.isInThirdPersonMode;
			first->id = third->id;
			flags.isInThirdPersonMode = true;
			if (!outside) third->targetZoomOffset = third->savedZoomOffset;
			g_origSave(self, buffer);
			first->id = id;
			flags.isInThirdPersonMode = outside;
			if (!outside) third->targetZoomOffset = zoom;
			static int s_logs = 0;
			if (Log(s_logs, 20)) logger::info("Beast first person: saved as third person ({}), view key lock {}, {}", outside ? "it was" : "first person on screen", g_locked.load() ? "on" : "as it was", ::GetCurrentThreadId() == g_mainThread.load() ? "main thread" : "ANOTHER THREAD");
		}

		bool InScene(RE::PlayerCharacter* pc)
		{
			bool synced = false;
			return pc->IsInKillMove() || (pc->GetGraphVariableBool("bIsSynced", synced) && synced);
		}

		struct HeadChoice
		{
			int form{}, entering{};
			bool want{}, wasFirst{}, redirected{};
			float wait{};

			void PrepShift(int to, bool first)
			{
				entering = first || wasFirst ? to : 0;
				wait = 0.0f;
			}

			bool Update(float dt, int allowed, int body, bool human, bool first, bool ready, bool keep, bool carry)
			{
				if (!allowed || (body && !(allowed & body)) || (form && !(allowed & form))) {
					*this = {};
					return false;
				}
				if (!keep) entering = 0;
				if (body) {
					if (form != body) want = entering == body;
					if (carry) want = true;
					form = body;
					wasFirst = false;
					entering = 0;
					wait = 0.0f;
					return false;
				}
				if (form) {
					const bool restore = keep && want && !first;
					if (restore && (wait += dt) < 5.0f) {
						if (!human || !ready) return false;
						*this = {};
						return true;
					}
					*this = {};
				}
				if (entering && (wait += dt) > 15.0f) entering = 0;
				wasFirst = human && first && keep;
				return false;
			}
		};
		HeadChoice g_head;
		std::atomic_int g_headReady{};
		std::atomic_bool g_headVisible{};

		void ResetHead()
		{
			g_headReady.store(0);
			g_headVisible.store(false);
			g_head = {};
		}

		bool FreeView(const RE::PlayerCamera* cam, const RE::PlayerControls* controls)
		{
			if (!cam || !cam->currentState || !cam->IsInThirdPerson() || !controls || controls->data.povScriptMode) return false;
			const auto* third = static_cast<const RE::ThirdPersonState*>(cam->currentState.get());
			const auto* map = RE::ControlMap::GetSingleton();
			if (third->toggleAnimCam && third->animatedBoneName.c_str() && *third->animatedBoneName.c_str()) return false;
			return map && map->IsPOVSwitchControlsEnabled() && map->IsLookingControlsEnabled() && map->IsMovementControlsEnabled();
		}

		void UpdateHead(float dt, RE::PlayerCharacter* pc, RE::PlayerCamera* cam, const RE::PlayerControls* controls,
			const Graphs& g, bool first, bool settled, bool scene, bool carry)
		{
			const int allowed = HeadForms();
			if (!allowed || pc->IsDead() || pc->IsOnMount() || (g_view.foreign && !g_otherMod)) {
				if (g_head.form || g_head.entering || g_head.wasFirst) ResetHead();
				return;
			}
			const auto* st = pc->AsActorState();
			const bool ready = g.active == 0 && !scene && !g_change.Busy() && st && !st->IsBleedingOut() &&
				st->GetKnockState() == RE::KNOCK_STATE_ENUM::kNormal && st->GetSitSleepState() == RE::SIT_SLEEP_STATE::kNormal &&
				FreeView(cam, controls);
			const bool race = BeastCombat::IsBeast(pc);
			const int body = g.form && race && pc->Is3DLoaded() && BeastCombat::IsWolf(pc) == (*g.form != Form::kLord) ? FormBit(*g.form) : 0;
			const bool human = g.pair && !g.form && !race && pc->Is3DLoaded();
			const bool back = g_head.Update(dt, allowed, body, human, first, ready && !controls->data.povBeastMode,
				GetConfig().keepFirstPerson, carry);

			if (!first) g_head.redirected = false;
			if (body && body == g_head.form && first && cam->IsInFirstPerson() && !scene && !controls->data.povScriptMode && !g_change.Busy()) {
				if (!g_head.redirected) g_head.want = carry || !g_headReady.load() || !g_head.want;
				g_head.redirected = true;
				cam->ForceThirdPerson();
			}
			const bool eligible = settled && ready && body && g_head.form == body;
			g_headReady.store(eligible ? body : 0);
			g_headVisible.store(eligible && g_head.want);
			if (back) cam->ForceFirstPerson();
		}

		std::optional<BeastArms::V3> CastingArm(RE::PlayerCharacter* pc, int hand)
		{
			auto* body = pc->Get3D(false);
			if (!body || body == pc->Get3D(true) || body->world.scale < 0.01f) return {};
			static const auto& bones = *new std::array<RE::BSFixedString, 4>{
				"NPC R UpperArm [RUar]", "NPC L UpperArm [LUar]", "NPC R Hand [RHnd]", "NPC L Hand [LHnd]" };
			const auto i = static_cast<std::size_t>(hand);
			auto* arm = body->GetObjectByName(bones[i]);
			auto* wrist = body->GetObjectByName(bones[i + 2]);
			if (!arm || !wrist) return {};
			const auto d = (body->world.rotate.Transpose() * (wrist->world.translate - arm->world.translate)) * (1.0f / body->world.scale);
			const auto reach = d.Length();
			if (!(reach > 3.0f && reach < 70.0f)) return {};
			return BeastArms::V3{ hand ? -d.x : d.x, d.y, d.z };
		}

		Cast Casting(RE::PlayerCharacter* pc, int hand, float dt)
		{
			const bool left = hand == 1;
			const auto* held = pc->GetEquippedObject(left);
			auto& was = g_view.cast[hand];
			auto& release = g_view.release[hand];
			auto& stream = g_view.stream[hand];
			const auto id = held ? held->GetFormID() : 0u;
			if (g_view.castingForm[hand] != id) {
				g_view.castingForm[hand] = id;
				was = 0;
				stream = false;
				g_view.heldArm[hand].reset();
				g_view.charge[hand] = 0.0f;
				release = g_view.leaving[hand] = 0.0f;
			}
			release = std::max(0.0f, release - dt);
			if (!held || !(held->Is(RE::FormType::Spell) || held->Is(RE::FormType::Scroll))) {
				was = 0;
				release = g_view.leaving[hand] = 0.0f;
				return Cast::kNone;
			}
			const auto* caster = pc->GetMagicCaster(left ? RE::MagicSystem::CastingSource::kLeftHand : RE::MagicSystem::CastingSource::kRightHand);
			const int now = caster ? static_cast<int>(caster->state.get()) : 0;
			if (now >= 1 && now <= 3) release = 0.0f;
			if (caster && caster->currentSpell) stream = caster->currentSpell->GetCastingType() == RE::MagicSystem::CastingType::kConcentration;
			if (now == 1 || now == 2) {
				const float length = caster && caster->currentSpell ? caster->currentSpell->GetChargeTime() : 0.5f;
				g_view.charge[hand] = std::min(1.0f, g_view.charge[hand] + dt / (length > 0.01f ? length : 0.5f));
			} else {
				g_view.charge[hand] = now == 0 ? 0.0f : 1.0f;
			}

			if (!stream && now == 0 && was >= 4 && was <= 7) release = 0.10f;
			g_view.leaving[hand] = !stream && now >= 4 && now <= 6 ? g_view.leaving[hand] + dt : 0.0f;
			was = now;
			if (release > 0.0f) return Cast::kRelease;
			if (now == 1 || now == 2) return Cast::kCharge;
			if (now >= 3 && now <= 6) return Cast::kHold;
			return Cast::kReady;
		}

		BeastView::Spell SpellOf(RE::PlayerCharacter* pc, int hand, Cast cast)
		{
			using BeastView::Spell;
			switch (cast) {
			case Cast::kReady: return Spell::kReady;
			case Cast::kCharge: return Spell::kCharge;
			case Cast::kRelease: return Spell::kRelease;
			case Cast::kHold: break;
			default: return Spell::kNone;
			}
			const auto* caster = pc->GetMagicCaster(hand ? RE::MagicSystem::CastingSource::kLeftHand : RE::MagicSystem::CastingSource::kRightHand);
			return caster && caster->currentSpell && caster->currentSpell->GetCastingType() == RE::MagicSystem::CastingType::kConcentration ? Spell::kStream : Spell::kHold;
		}

		float WrapAngle(float a)
		{
			while (a > BeastArms::kPi) a -= 2.0f * BeastArms::kPi;
			while (a < -BeastArms::kPi) a += 2.0f * BeastArms::kPi;
			return a;
		}

		void PlaceFresh()
		{
			auto& v = g_view;
			if (!BeastArms::Model::Fresh() || !v.posed || !g_change.Busy()) return;
			const auto& rig = BeastArms::Model::Worn();
			const auto arm = [&](int s) { return v.claws ? BeastView::Solve(rig, s, v.claw[s], v.lens) : BeastArms::Solve(rig, s, v.pose[s]); };
			for (int s = 0; s < 2; ++s) v.arms[s] = arm(s);
			BeastArms::Model::Place(v.view, v.arms);
		}

		RE::NiTransform ViewOf(const RE::NiAVObject* eye)
		{
			if (!netimmerse_cast<const RE::NiCamera*>(eye)) return eye->world;
			const auto& e = eye->world.rotate.entry;
			RE::NiTransform view;
			for (int r = 0; r < 3; ++r) {
				view.rotate.entry[r][0] = e[r][2];
				view.rotate.entry[r][1] = e[r][0];
				view.rotate.entry[r][2] = e[r][1];
			}
			view.translate = eye->world.translate;
			return view;
		}

		void KickCamera(RE::NiNode* root, const RE::NiTransform& view, const BeastView::Kick& kick)
		{
			using namespace BeastArms;
			const Xf was = Model::From(view);
			const Xf move = BeastView::Kicked(was, kick) * Model::Back(was);
			const auto* parent = root->parent;
			const Xf to = move * Model::From(root->world);
			const Xf in = parent ? Model::Back(Model::From(parent->world)) * to : to;
			const float scale = parent && std::abs(parent->world.scale) > 1e-4f ? 1.0f / parent->world.scale : 1.0f;
			auto local = Model::To({ in.r, in.t * scale }, root->local.scale);
			root->local = local;
			RE::NiUpdateData ud{};
			root->Update(ud);
		}

		void LogShot(RE::PlayerCharacter* pc, const RE::NiTransform& view, const Cast (&cast)[2], float dt)
		{
			struct Shot
			{
				std::uint32_t id{ 0 };
				bool told{ false };
			};
			static Shot s_shots[4]{};
			static int s_next = 0, s_logs = 0;
			static float s_look = 0.0f;
			if (cast[0] == Cast::kRelease || cast[1] == Cast::kRelease) s_look = 0.7f;
			if (s_look <= 0.0f || !GetConfig().logDiagnostics || s_logs >= 60) return;
			s_look -= dt;
			auto* all = RE::Projectile::Manager::GetSingleton();
			if (!all) return;
			std::vector<RE::ProjectileHandle> handles;
			{
				RE::BSSpinLockGuard lk(all->projectileLock);
				for (auto* list : { &all->unlimited, &all->limited, &all->pending }) handles.insert(handles.end(), list->begin(), list->end());
			}
			const auto to = [&](const RE::NiPoint3& w) { return view.rotate.Transpose() * (w - view.translate); };
			for (const auto& h : handles) {
				const auto p = h.get();
				if (!p) continue;
				const auto& rt = p->GetProjectileRuntimeData();
				if (rt.shooter.get().get() != pc || rt.livingTime > 0.5f) continue;
				const auto id = p->GetFormID();
				const auto at = to(p->GetPosition());
				auto* shot = std::ranges::find(s_shots, id, &Shot::id);
				if (shot == std::end(s_shots)) {
					s_shots[s_next++ & 3] = { id, false };
					float best = 9999.0f;
					for (int s = 0; s < 2; ++s) {
						if (const auto* node = BeastArms::Model::SpellNode(pc, s)) best = std::min(best, (to(node->world.translate) - at).Length());
					}
					++s_logs;
					logger::info("Beast first person: projectile starts at x {:.0f} y {:.0f} z {:.0f}, {:.1f} from the hand's spell node (age {:.2f} s)", at.x, at.y, at.z, best, rt.livingTime);
				} else if (!shot->told && at.y > 250.0f) {
					shot->told = true;
					logger::info("Beast first person: projectile {:.0f} units ahead is {:+.1f} degrees to the right and {:+.1f} up of the middle of the picture", at.y, std::atan2(at.x, at.y) * 57.3f, std::atan2(at.z, at.y) * 57.3f);
				}
			}
		}

		void Frame(RE::FirstPersonState* self, RE::PlayerCharacter* pc, const Graphs& g, Form form)
		{
			auto& v = g_view;
			const bool human = form == Form::kHuman;
			auto* cam = RE::PlayerCamera::GetSingleton();
			auto* st = pc->AsActorState();
			auto* root = cam->cameraRoot.get();
			auto* ui = RE::UI::GetSingleton();
			if (!root || !st) return;
			const auto now = std::chrono::steady_clock::now();
			float dt = v.known ? std::chrono::duration<float>(now - v.at).count() : 0.0f;
			v.at = now;
			dt = ui && ui->GameIsPaused() ? 0.0f : std::clamp(dt, 0.0f, 0.1f) * std::clamp(RE::BSTimer::QGlobalTimeMultiplier(), 0.05f, 2.0f);
			const float size = std::max(0.1f, pc->GetScale());

			const auto* eye = CameraOf(root);
			RE::NiTransform view = ViewOf(eye);
			const RE::NiPoint3 look{ view.rotate.entry[0][1], view.rotate.entry[1][1], view.rotate.entry[2][1] };
			const float yaw = std::atan2(look.x, look.y), pitch = std::asin(std::clamp(look.z, -1.0f, 1.0f));

			BeastArms::Input in;
			in.form = form;

			auto& seen = v.seen;
			seen.accel = seen.yaw = seen.pitch = 0.0f;
			float throwTime[2]{ -1.0f, -1.0f };

			const auto here = pc->GetPosition();

			const bool lifted = Offsets::InMidair(pc);
			v.lifted = lifted ? v.lifted + dt : 0.0f;
			const bool air = lifted && (v.air || v.lifted > 0.14f || v.rise > 220.0f * size);
			bool hover = false;
			if (form == Form::kLord) pc->GetGraphVariableBool("isLevitating", hover);
			if (!v.known || (here - v.last).Length() > 600.0f) {
				v.known = true;
				v.last = here;
				v.yaw = yaw;
				v.pitch = pitch;
				v.along = v.across = v.speed = v.rise = 0.0f;
				v.air = air;
				v.airTime = v.fell = 0.0f;
				v.landed = 9.0f;
			}
			if (dt > 1e-4f) {
				const auto d = here - v.last;
				const float ease = 1.0f - std::exp(-dt * 14.0f);
				v.speed += (std::min(1500.0f, std::hypot(d.x, d.y) / dt) - v.speed) * ease;
				v.rise += (d.z / dt - v.rise) * ease;
				in.yawRate = WrapAngle(yaw - v.yaw) / dt;
				in.pitchRate = (pitch - v.pitch) / dt;
				seen.yaw = in.yawRate;
				seen.pitch = -in.pitchRate;
				const float across = std::hypot(look.x, look.y), along = across > 0.01f ? (d.x * look.x + d.y * look.y) / (across * dt * size) : 0.0f;
				const float beside = across > 0.01f ? (d.x * look.y - d.y * look.x) / (across * dt * size) : 0.0f;
				v.across += (std::clamp(beside, -1500.0f, 1500.0f) - v.across) * ease;
				const float was = v.along;
				v.along += (std::clamp(along, -1500.0f, 1500.0f) - v.along) * ease;
				seen.accel = (v.along - was) / dt;
				v.last = here;
				v.yaw = yaw;
				v.pitch = pitch;
			}
			if (air) {
				v.airTime = v.air ? v.airTime + dt : v.lifted;
				v.fell = std::max(v.air ? v.fell : 0.0f, -v.rise);
			} else if (v.air) {
				const bool real = v.airTime > 0.18f && !hover && !st->IsSwimming();
				v.landed = real ? 0.0f : 9.0f;
				v.hard = real ? std::clamp(0.35f + v.fell / 900.0f, 0.0f, 1.0f) : 0.0f;
			} else {
				v.landed = std::min(9.0f, v.landed + dt);
			}
			v.air = air;
			in.speed = v.speed / size;
			in.sprint = st->IsSprinting();
			in.air = air;
			in.airTime = v.airTime;
			in.rising = v.rise > 0.0f;
			in.landed = v.landed;
			in.landHard = v.hard;
			in.swim = st->IsSwimming();
			in.hover = hover;

			const auto weapon = st->GetWeaponState();
			if (weapon == RE::WEAPON_STATE::kDrawn) v.seenDrawn = true;
			in.drawn = !v.seenDrawn || weapon == RE::WEAPON_STATE::kDrawn || weapon == RE::WEAPON_STATE::kWantToDraw || weapon == RE::WEAPON_STATE::kDrawing;

			static auto& s_attack = *new Attack();
			static Body s_body = Body::kNormal;
			static float s_bodyTime = 0.0f;
			std::string started, file;
			bool foursAttack = false, late = false, carried = false;
			static int s_clips = 0;
			static float s_ran = 0.0f;
			{
				auto& n = TheNotes();
				std::lock_guard lk(n.lock);
				if (form == Form::kLord) {
					for (int h = 0; h < 2; ++h) {
						if (Recent(n.throwSeen[h])) throwTime[h] = n.throwTime[h];
					}
				}
				if (Recent(n.seen)) {
					if (n.fresh) {
						n.fresh = false;
						started = n.name;
						file = n.file;
						late = n.late;
						s_attack = n.attack;
					}
					if (!n.late) {
						in.attack = &s_attack;
						in.attackSerial = n.serial;
						in.attackTime = n.run.time;
					}
					carried = true;
					foursAttack = n.foursAttack;
					s_clips = n.clips;
					s_ran = n.run.time;
				}
				if (Recent(n.bodySeen)) in.body = n.body;
				if (Recent(n.foursSeen) && !in.attack) {
					in.fours = true;
					in.foursPhase = n.phase;
				}
				const int gait = v.speed > 130.0f * size ? 1 : 0;
				seen.stride = Recent(n.strideSeen[gait]) ? n.stride[gait] : Recent(n.strideSeen[1 - gait]) ? n.stride[1 - gait] : -1.0f;
			}
			const bool down = pc->IsDead() || st->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal || st->IsBleedingOut();
			if (down || InScene(pc)) in.body = Body::kPaired;
			if (in.body == s_body) {
				s_bodyTime += dt;
			} else {
				s_body = in.body;
				s_bodyTime = 0.0f;
			}
			in.bodyTime = s_bodyTime;

			if (g_change.Now() == BeastArms::Change::Step::kBeast && (in.body == Body::kChange || in.body == Body::kHowl)) {
				in.body = s_bodyTime < 1.8f ? Body::kChange : Body::kNormal;
			} else if (in.body == Body::kChange) {
				in.body = Body::kNormal;
			}
			in.change = g_change.Weight();
			in.changeTime = g_change.Time();
			BeastArms::Pose own[2];
			BeastArms::Arm stand[2];
			if (human) {
				in.attack = nullptr;
				in.fours = false;
				in.drawn = true;
				if (!down) in.body = Body::kNormal;
				RE::NiTransform at = view;
				at.translate = EyeOfModel(self, view.translate);
				if (BeastArms::Model::OwnPose(pc, at, st->IsWeaponDrawn(), own, stand)) in.own = own;
			}
			if (form == Form::kLord) {
				for (int h = 0; h < 2; ++h) in.cast[h] = Casting(pc, h, dt);
			}

			v.sinceAttack = in.attack ? 0.0f : std::min(99.0f, v.sinceAttack + dt);
			if (v.sinceAttack > 4.0f) v.turns[0] = v.turns[1] = 0;
			seen.body = in.body;
			seen.combat = pc->IsInCombat() || v.sinceAttack < 4.0f;
			if (auto* values = pc->AsActorValueOwner()) seen.tired = values->GetActorValue(RE::ActorValue::kStamina) < 0.15f * values->GetPermanentActorValue(RE::ActorValue::kStamina);
			seen.drawn = in.drawn;
			seen.speed = in.speed;
			seen.swim = in.swim;
			seen.hover = in.hover;
			seen.fours = in.fours;
			seen.phase = in.foursPhase;
			seen.air = air;
			seen.rise = v.rise / size;
			seen.across = v.across;
			seen.landed = v.landed;
			seen.hard = v.hard;
			{
				const auto counts = [](Cast c) { return c == Cast::kCharge || c == Cast::kHold; };
				const auto* held = pc->GetEquippedObject(false);
				const auto* caster = pc->GetMagicCaster(RE::MagicSystem::CastingSource::kRightHand);
				if (counts(in.cast[0]) && counts(in.cast[1])) {
					seen.dual = held == pc->GetEquippedObject(true) || (caster && caster->GetIsDualCasting());
				} else if (in.cast[0] != Cast::kRelease && in.cast[1] != Cast::kRelease) {
					seen.dual = false;
				}
				for (int h = 0; h < 2; ++h) {
					seen.spell[h] = SpellOf(pc, h, in.cast[h]);
					seen.leaving[h] = v.leaving[h];
					seen.charge[h] = v.charge[h];
					seen.travel[h] = {};
					if (seen.spell[h] == BeastView::Spell::kHold || seen.spell[h] == BeastView::Spell::kCharge) {
						const auto arm = CastingArm(pc, h);
						if (seen.leaving[h] <= 0.0f) {
							v.heldArm[h] = arm;
						} else {
							if (throwTime[h] >= 0.0f) seen.leaving[h] = throwTime[h];
							if (arm && v.heldArm[h]) seen.travel[h] = *arm - *v.heldArm[h];
						}
					} else {
						if (in.cast[h] == Cast::kRelease && v.release[h] >= 0.0999f && dt > 0.0f) {
							static int s_throws = 0;
							if (Log(s_throws, 40)) logger::info("Beast first person: {} release clip {:.3f} at SpellFire, body wrist {}",
								h ? "left" : "right", throwTime[h], v.heldArm[h].has_value());
						}
						v.heldArm[h].reset();
					}
				}
			}
			if (!started.empty()) v.blows = BeastView::Choose(file, s_attack, form, air, v.turns);
			seen.attack = in.attack ? &v.blows : nullptr;
			seen.serial = in.attack ? in.attackSerial : seen.serial;
			seen.time = in.attack ? in.attackTime : seen.time;
			int contact = 0;
			if (const int landed = g_landed.exchange(0); landed && in.attack) {
				int nearest = -1;
				const auto off = [&](int i) { return std::abs(in.attackTime - v.blows.blow[i].t); };
				for (int i = 0; i < v.blows.count; ++i) {
					if (off(i) < 0.25f && (nearest < 0 || off(i) < off(nearest))) nearest = i;
				}
				const auto which = in.attackSerial * 8u + static_cast<std::uint32_t>(nearest + 1);
				if (nearest >= 0 && v.hitOf != which) {
					v.hitOf = which;
					contact = landed == 2 || v.blows.blow[nearest].power ? 2 : 1;
					static int s_logs = 0;
					if (Log(s_logs, 80)) logger::info("Beast first person: landed ({}), stop {} ms, clip {:.2f} of {:.2f}", v.blows.blow[nearest].move, contact == 2 ? 75 : 45, in.attackTime, v.blows.blow[nearest].t);
				}
			}

			bool driven = false, turns = false;
			if (((carried && in.body == Body::kNormal) || g_change.Busy()) && pc->GetGraphVariableBool("bAnimationDriven", driven) && driven) {
				if (pc->GetGraphVariableBool("bAllowRotation", turns) && !turns && pc->SetGraphVariableBool("bAllowRotation", true)) v.rotation = g.manager;
			} else {
				EndRotation(pc);
			}

			float want = 0.0f;
			if (in.body == Body::kFeed) {
				want = -70.0f;
			} else if (in.body == Body::kNormal || in.body == Body::kStagger) {
				want = in.fours ? -35.0f : foursAttack ? -15.0f : hover ? 25.0f : 0.0f;
			}
			v.eye += (want * size - v.eye) * (1.0f - std::exp(-dt * (in.body == Body::kFeed ? 3.5f : 7.0f)));

			bool shown = false, mist = false;
			float pulled = 0.0f;
			BeastArms::Arm arms[2];
			if (BeastArms::Model::Ready()) {
				const auto& rig = BeastArms::Model::Worn();
				const bool claws = !human && !g_change.Back();
				if (claws) {
					float aspect = 16.0f / 9.0f;
					if (const auto* lens = netimmerse_cast<const RE::NiCamera*>(eye)) {
						const auto& f = lens->GetRuntimeData2().viewFrustum;
						if (f.fTop > 1e-4f) aspect = f.fRight / f.fTop;
					}
					const float fov = cam->GetRuntimeData2().firstPersonFOV;
					v.fov = v.claws ? v.fov + (fov - v.fov) * (1.0f - std::exp(-dt * 8.0f)) : fov;
					v.lens = BeastView::LensOf(v.fov, aspect, Claws().Size());
					if (!v.claws || Claws().Of() != form) {
						Claws().Reset(form);
						if (v.posed) Claws().From({ BeastView::Read(v.arms[0], 0, v.lens), BeastView::Read(v.arms[1], 1, v.lens) });
					}
					const auto gloss = Claws().Skin(form);
					BeastArms::Model::Shine(gloss.shine, gloss.mirror, gloss.soft);
					if (contact) Claws().Contact(contact == 2);
					BeastView::Kick kick;
					Claws().Step(dt, seen, v.claw, kick);
					const auto ride = Claws().Ride(dt, seen);
					kick = { kick.forward + ride.forward, kick.side + ride.side, kick.up + ride.up, kick.pitch + ride.pitch, kick.yaw + ride.yaw, kick.roll + ride.roll };

					if (GetConfig().cameraMovement && (kick.forward != 0.0f || kick.side != 0.0f || kick.up != 0.0f || kick.pitch != 0.0f || kick.yaw != 0.0f || kick.roll != 0.0f)) {
						KickCamera(root, view, kick);
						view = ViewOf(eye);
					}
					for (int s = 0; s < 2; ++s) arms[s] = BeastView::Solve(rig, s, v.claw[s], v.lens);
				} else {
					if (v.claws) {
						Anim().Reset();
						v.seam = 0.0f;
					}
					in.attack = nullptr;
					Anim().Step(dt, in, v.pose);
					for (int s = 0; s < 2; ++s) arms[s] = BeastArms::Solve(rig, s, v.pose[s]);
					if (in.own) {
						for (int s = 0; s < 2; ++s) arms[s] = BeastArms::Blend(stand[s], arms[s], BeastArms::Smooth(0.0f, 0.7f, in.change));
					}
					if (v.seam < 0.35f) {
						v.seam += dt;
						for (int s = 0; s < 2; ++s) arms[s] = BeastArms::Blend(v.arms[s], arms[s], BeastArms::Smooth(0.0f, 0.35f, v.seam));
					}
					pulled = std::max(arms[0].pulled, arms[1].pulled);
				}
				v.claws = claws;
				v.view = view;
				v.arms[0] = arms[0];
				v.arms[1] = arms[1];
				v.posed = true;

				mist = form == Form::kLord && pc->AsMagicTarget() && pc->AsMagicTarget()->HasEffectWithArchetype(RE::EffectSetting::Archetype::kEtherealize);
				shown = !mist && !((in.body == Body::kPaired || in.body == Body::kBatDash) && s_bodyTime > 0.6f);
				if (shown) {
					BeastArms::Model::Place(view, arms);
				} else {
					BeastArms::Model::Hide();
				}
			}
			const float apart = (EyeOfModel(self, view.translate) - view.translate).Length();
			ShareEye(self, view.translate);
			if (form == Form::kLord && v.active) {
				if (shown && (in.cast[0] != Cast::kNone || in.cast[1] != Cast::kNone)) BeastArms::Model::PlaceSpellNodes(pc, view, arms);
				LogShot(pc, view, in.cast, dt);
			}

			static int s_attacks = 0, s_lines = 0;
			static std::string s_before;
			if (!started.empty()) {
				if (Log(s_attacks, 200)) {
					std::string hits;
					for (int i = 0; i < v.blows.count; ++i) {
						const auto& b = v.blows.blow[i];
						hits += std::format("{}{} {}, hit in {:.2f} s", i ? "; " : "", b.move, b.sides == 3 ? "both" : b.sides == 2 ? "left" : "right", b.t - s_ran);
					}
					logger::info("Beast first person: {} -> {}{}; in the air {}, driven {}, turning allowed by VPC {}{}", started, hits.empty() ? "no hit" : hits, late ? std::format(" (first seen at {:.2f} s, after the hit: not shown)", s_ran) : "", air, driven,
						v.rotation != nullptr, s_before);
				}
			}
			if (s_ran > 0.0f) s_before = std::format("; the one before was seen up to {:.2f} s, in {} clip(s)", s_ran, s_clips);
			if (shown && in.attack) {
				static float s_out = 99.0f;
				if (!started.empty()) s_out = 99.0f;
				for (const auto& a : arms) s_out = std::min(s_out, BeastView::ElbowOut(a, BeastArms::Model::Worn().fore, v.lens));
				for (int i = 0; i < v.blows.count; ++i) {
					const auto& b = v.blows.blow[i];
					const auto which = in.attackSerial * 8u + static_cast<std::uint32_t>(i + 1);
					if (in.attackTime < b.t || in.attackTime > b.t + 0.1f || v.shownOf == which) continue;
					v.shownOf = which;
					static int s_logs = 0;
					const auto& w = arms[b.sides == 2 ? 1 : 0].hand.t;
					if (Log(s_logs, 200)) logger::info("Beast first person: hit shown at x {:.0f} y {:.0f} z {:.0f}, clip {:.2f} of {:.2f}, elbow margin {:.1f} so far{}", w.x, w.y, w.z, in.attackTime, b.t, s_out, s_out < -0.15f * BeastArms::Model::Worn().fore ? " (seen)" : "");
				}
			}
			const int what = static_cast<int>(in.body) | (in.fours ? 16 : 0) | (hover ? 32 : 0) | (air ? 64 : 0) | (in.swim ? 128 : 0) | (shown ? 256 : 0) | (static_cast<int>(in.cast[0]) << 9) | (static_cast<int>(in.cast[1]) << 12) | (in.drawn ? 1 << 15 : 0) | (in.sprint ? 1 << 16 : 0);
			static int s_what = -1;
			if (what != s_what) {
				s_what = what;
				if (Log(s_lines, 200)) {
					logger::info("Beast first person: {}, arms {}{}, body {}, all fours {}, hovering {}, air {}, swimming {}, sprint {}, claws out {} (state {}), spells right {} left {}, speed {:.0f}, eye {:+.0f}, reach over {:.1f}", FormName(form), shown ? "shown" : "hidden",
						mist ? " (mist)" : "", static_cast<int>(in.body), in.fours, hover, air, in.swim, in.sprint, in.drawn, static_cast<int>(weapon), static_cast<int>(in.cast[0]), static_cast<int>(in.cast[1]), in.speed, v.eye, pulled);
				}
				v.eyesIn = 0.7f;
			}
			if (v.eyesIn > 0.0f && (v.eyesIn -= dt) <= 0.0f) {
				static int s_eyes = 0;
				const auto* n = self->firstPersonCameraObj;
				const auto* lens = netimmerse_cast<const RE::NiCamera*>(eye);
				const auto f = lens ? lens->GetRuntimeData2().viewFrustum : RE::NiFrustum{};
				if (Log(s_eyes, 80)) {
					logger::info("Beast first person: eyes {:.1f} apart ({:.1f} without VPC's shared eye), eye {:+.0f}, field of view {:.0f} (world {:.0f}, half width {:.3f}, half height {:.3f})", n ? (n->world.translate - view.translate).Length() : -1.0f, apart, v.eye,
						cam->GetRuntimeData2().firstPersonFOV, cam->GetRuntimeData2().worldFOV, f.fRight, f.fTop);
				}
			}
		}

		using FnDispatch = bool (*)(RE::BSScript::NF_util::NativeFunctionBase*, RE::BSScript::Variable&, RE::BSScript::Internal::VirtualMachine&, RE::VMStackID, RE::BSScript::Variable&, const RE::BSScript::StackFrame&);
		enum Watched : std::size_t
		{
			kForceThird,
			kGeometry,
			kInCharGen,
			kWatched
		};
		constexpr const char* kWatchedNames[kWatched]{ "ForceThirdPerson", "ShowFirstPersonGeometry", "SetInCharGen" };
		FnDispatch g_origDispatch[kWatched]{};
		bool g_watched[kWatched]{};
		constexpr std::size_t kDispatchSlot = 0x16;
		constexpr const char *kWolfScript = "PlayerWerewolfChangeScript", *kLordScript = "DLC1PlayerVampireChangeScript";

		bool SameNoCase(const char* a, const char* b) { return a && b && ::_stricmp(a, b) == 0; }

		bool HoldCall(const RE::BSScript::NF_util::NativeFunctionBase* self, const RE::BSScript::StackFrame& frame)
		{
			const char* name = self->GetName().c_str();
			const bool third = SameNoCase(name, kWatchedNames[kForceThird]), geometry = !third && SameNoCase(name, kWatchedNames[kGeometry]);
			if (!third && !geometry && !SameNoCase(name, kWatchedNames[kInCharGen])) return false;
			const auto* from = frame.previousFrame;
			const auto* function = from ? from->owningFunction.get() : nullptr;
			if (!function) return false;
			const char *script = function->GetObjectTypeName().c_str(), *caller = function->GetName().c_str();
			const bool lord = SameNoCase(script, kLordScript);
			if (!lord && !SameNoCase(script, kWolfScript)) return false;
			const int form = lord ? kLord : kWolf;
			if (!third && !geometry) {
				if ((g_keepReady.load() & form) && SameNoCase(caller, "ActuallyShiftBackIfNecessary")) g_askBack.store(form);
				return false;
			}
			const bool prep = SameNoCase(caller, "PrepShift");
			if (geometry) {
				if (!prep || (g_askThere.load() != form && g_changing.load() != form)) return false;
				g_geometryHeld.store(true);
				return true;
			}
			if (lord && SameNoCase(caller, "OnUpdate") && g_holdThirdPerson.load()) {
				g_heldThirdPerson.fetch_add(1);
				return true;
			}
			if (!prep) return false;
			if (!(g_keepReady.load() & form)) {
				g_letThrough.store(form);
				return false;
			}
			g_askThere.store(form);
			return true;
		}

		template <std::size_t I>
		bool HookedDispatch(RE::BSScript::NF_util::NativeFunctionBase* self, RE::BSScript::Variable& base, RE::BSScript::Internal::VirtualMachine& vm, RE::VMStackID stack, RE::BSScript::Variable& result, const RE::BSScript::StackFrame& frame)
		{
			if (HoldCall(self, frame)) return true;
			return g_origDispatch[I](self, base, vm, stack, result, frame);
		}

		void HookScriptCalls()
		{
			if (g_watched[kForceThird] || !g_installed) return;
			auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			RE::BSTSmartPointer<RE::BSScript::ObjectTypeInfo> type;
			if (!vm || !vm->GetScriptObjectType1("Game", type) || !type || !type->IsLinked()) {
				static int s_logs = 0;
				if (s_logs++ < 3) logger::info("Beast first person: the script type Game is not loaded yet");
				return;
			}
			constexpr FnDispatch hooks[kWatched]{ &HookedDispatch<0>, &HookedDispatch<1>, &HookedDispatch<2> };
			const auto* list = type->GetGlobalFuncIter();
			for (std::uint32_t i = 0; list && i < type->GetNumGlobalFuncs(); ++i) {
				auto* f = list[i].func.get();
				if (!f || !f->GetIsNative()) continue;
				for (std::size_t k = 0; k < kWatched; ++k) {
					if (g_watched[k] || !SameNoCase(f->GetName().c_str(), kWatchedNames[k])) continue;
					const auto table = *reinterpret_cast<const std::uintptr_t*>(f);
					if (!Offsets::IsInsideGameImage(table)) continue;
					const auto now = reinterpret_cast<const std::uintptr_t*>(table)[kDispatchSlot];
					const bool shared = std::any_of(std::begin(hooks), std::end(hooks), [&](FnDispatch h) { return reinterpret_cast<std::uintptr_t>(h) == now; });
					if (!shared) {
						g_origDispatch[k] = reinterpret_cast<FnDispatch>(now);
						REL::Relocation<std::uintptr_t>{ table }.write_vfunc(kDispatchSlot, hooks[k]);
					}
					g_watched[k] = true;
				}
			}
			logger::info("Beast first person: script calls watched: ForceThirdPerson {}, ShowFirstPersonGeometry {}, SetInCharGen {}", g_watched[kForceThird], g_watched[kGeometry], g_watched[kInCharGen]);
			if (!g_watched[kForceThird]) logger::warn("Beast first person: Game.ForceThirdPerson not found, the vampire lord's script will end first person every few seconds");
		}

		using FnCameraEvent = bool (*)(void*, RE::Actor&, const RE::BSFixedString&);
		FnCameraEvent g_origCameraEvent{ nullptr };

		bool HookedCameraEvent(void* self, RE::Actor& actor, const RE::BSFixedString& tag)
		{
			if (g_changing.load() && actor.IsPlayerRef()) {
				g_heldCamera.fetch_add(1);
				return true;
			}
			return g_origCameraEvent(self, actor, tag);
		}

		void ReplayGeometry()
		{
			if (!g_geometryHeld.exchange(false)) return;
			auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> none;
			const bool sent = vm && vm->DispatchStaticCall("Game", kWatchedNames[kGeometry], RE::MakeFunctionArguments(false), none);
			static int s_logs = 0;
			if (!sent || Log(s_logs, 10)) logger::info("Beast first person: the script's ShowFirstPersonGeometry(false) {}", sent ? "goes on now" : "could NOT be sent on");
		}

		void EndChange(RE::PlayerCharacter* pc)
		{
			g_changing.store(0);
			g_hidAll = false;
			g_view.bodyGraph = false;
			if (!g_view.active) EndRotation(pc);
			if (BeastArms::Model::IsHuman() || !g_view.active) {
				BeastArms::Model::Remove();
				BeastArms::Model::ShowHuman();
			}
			ReplayGeometry();
		}

		void UpdateChange(float dt, RE::PlayerCharacter* pc, RE::PlayerCamera* cam, const RE::PlayerControls* controls, const Graphs& g, bool first, bool beast, bool ours)
		{
			using Step = BeastArms::Change::Step;
			auto& v = g_view;
			auto& c = g_change;
			auto* st = pc->AsActorState();
			const auto* map = RE::ControlMap::GetSingleton();
			const int allowed = GetConfig().keepFirstPerson && g_watched[kForceThird] && g_origCameraEvent ? WantedForms() : 0;
			const int current = g.form ? FormBit(*g.form) : 0;
			const bool dead = pc->IsDead() || (st && (st->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal || st->IsBleedingOut()));
			const bool human = g.manager && g.pair && !g.form && pc->Is3DLoaded() && !BeastCombat::IsBeast(pc);

			const bool ready = allowed && first && human && !c.There() && !dead && g.active == 1 && st && !pc->IsOnMount() && !InScene(pc) && map && map->IsMovementControlsEnabled() && map->IsLookingControlsEnabled() &&
			                   !controls->data.povScriptMode && pc->Get3D(true) && pc->Get3D(true) != pc->Get3D(false);

			if (const int passed = g_letThrough.exchange(0)) {
				if (GetConfig().keepFirstPerson && (HeadForms() & passed)) {
					g_head.PrepShift(passed, first);
				} else if (GetConfig().keepFirstPerson && first) {
					logger::info("Beast first person: {} change is shown in third person: possible {}, human {}, active animations {}, down {}, controls {} {}, view held by a script {}, mounted {}", passed == kLord ? "vampire lord" : "werewolf", (allowed & passed) != 0, human, g.active, dead,
						map && map->IsMovementControlsEnabled(), map && map->IsLookingControlsEnabled(), controls->data.povScriptMode, pc->IsOnMount());
				}
			}
			const int clips = (Recent(g_wolfClip.load()) ? kWolf : 0) | (Recent(g_lordClip.load()) ? kLord : 0);
			const int ask = g_askThere.load();
			const int destination = ask ? ask : ready ? (clips & allowed) : 0;
			if (destination == kWolf || destination == kLord) {
				if (ask) g_onlySeen = false;
				if ((allowed & destination) && human && first && !c.There()) {
					g_onlySeen = !ask;
					c.Begin();
					Anim().Reset();
					v.known = v.posed = v.claws = false;
					v.form = destination == kLord ? Form::kLord : Form::kWolf;
					static int s_logs = 0;
					if (Log(s_logs, 20)) logger::info("Beast first person: he turns into a beast, first person is kept ({}{})", FormName(v.form), ask ? "" : ", seen by his animation");
				} else if (ask && !(ours && first) && !c.There() && first) {
					cam->ForceThirdPerson();
				}
				g_changing.store(c.Busy() ? FormBit(v.form) : 0);
				if (ask) g_askThere.store(0);
			}
			if ((g_askBack.exchange(0) & allowed & current) && first && ours && v.active && !dead && c.Now() != Step::kRise && !c.Back()) {
				c.BeginBack();
				v.form = *g.form;
				g_changing.store(current);
				static int s_logs = 0;
				if (Log(s_logs, 20)) logger::info("Beast first person: he changes back, first person is kept");
			}
			g_eyeGlide.Tick(dt);
			if (!c.Busy()) {
				c.Advance(dt, {});
				ReplayGeometry();
				g_keepReady.store(ready ? allowed : first && ours ? (allowed & current) : 0);
				return;
			}

			const auto was = c.Now();
			const int changing = FormBit(v.form);
			const bool keep = (allowed & changing) && (!current || current == changing) && !(beast && v.foreign);
			if (keep && first) BeastArms::Model::Follow(pc);
			if (keep && first && was == Step::kRise && human) {
				if (g.active == 1) {
					Swap(pc, g, 0, "the change begins");
					v.bodyGraph = g_swapGraph != nullptr;
				}
				BeastArms::Model::EnsureHuman(pc, true);
			} else if (keep && first && human && (was == Step::kBackWait || was == Step::kBackSink)) {
				BeastArms::Model::EnsureHuman(pc, false);
			}
			if (keep) PlaceFresh();

			if (keep && first && v.posed && (BeastArms::Model::IsHuman() || (human && was == Step::kBackWait))) g_hidAll = BeastArms::Model::HideHuman(pc, true);
			if (BeastArms::Model::IsHuman() || c.InStep() > 0.4f) ReplayGeometry();

			BeastArms::Change::Facts f;
			f.first = first;
			f.allowed = keep;
			f.dead = dead;
			f.beast = beast;
			f.human = human;
			f.clip = (clips & changing) != 0;
			f.beastArms = beast && BeastArms::Model::Ready() && !BeastArms::Model::IsHuman();
			f.humanArms = BeastArms::Model::IsHuman();
			if (keep && g_hidAll && f.beastArms) {
				g_hidAll = false;
				BeastArms::Model::ShowHuman();
				BeastArms::Model::HideHuman(pc);
			}
			f.drawn = st && st->IsWeaponDrawn();
			const auto what = c.Advance(dt, f);
			static int s_logs = 0;
			if (c.Now() != was && Log(s_logs, 60)) {
				logger::info("Beast first person: change step {} -> {} after {:.2f} s{}{}, camera events left out {}, eye glides {:+.0f}", static_cast<int>(was), static_cast<int>(c.Now()), c.Time(), c.Busy() ? "" : ": ", c.Busy() ? "" : c.Why(),
					g_heldCamera.load(), g_eyeGlide.Off());
			}
			if (c.Now() == Step::kBeast) v.quick = true;
			switch (what) {
			case BeastArms::Change::Do::kSendIdle:
				logger::info("Beast first person: no transformation animation yet, asked for it: {}", pc->NotifyAnimationGraph(v.form == Form::kLord ? "IdleVampireLordTransformation" : "IdleWerewolfTransformation") ? "taken" : "not taken");
				break;
			case BeastArms::Change::Do::kThirdPerson:
				if (g_onlySeen && human) {
					logger::info("Beast first person: the transformation animation led to no beast, back to normal ({})", c.Why());
				} else {
					logger::warn("Beast first person: the change goes on in third person, {}", c.Why());
					cam->ForceThirdPerson();
				}
				EndChange(pc);
				break;
			case BeastArms::Change::Do::kDone:
				EndChange(pc);
				break;
			default:
				break;
			}
			g_keepReady.store(first && (ours || c.There()) ? (allowed & changing) : 0);
		}
	}

	bool Active() { return g_view.active; }
	bool Changing() { return g_changing.load() != 0; }
	const char* LeftTo() { return g_otherMod; }
	bool HeadStyleAllowed() { return !g_headBlocked && !REL::Module::IsVR(); }

	bool HeadViewReady()
	{
		const int form = g_headReady.load();
		return form && (HeadForms() & form) && FreeView(RE::PlayerCamera::GetSingleton(), RE::PlayerControls::GetSingleton());
	}

	bool HeadViewWanted() { return g_headVisible.load() && HeadViewReady(); }

	void ToggleHeadView()
	{
		if (!HeadViewReady()) return;
		g_head.want = !g_head.want;
		g_headVisible.store(g_head.want);
	}

	void ResolveEarly()
	{
		if (REL::Module::IsVR()) return;
		REL::Relocation<std::uintptr_t> vt{ RE::VTABLE_FirstPersonState[0] };
		auto begin = *reinterpret_cast<const std::uintptr_t*>(vt.address() + 8);
		const bool theirs = !Offsets::IsInsideGameImage(begin);
		if (theirs) begin = FromGameFile(vt.address() + 8);
		g_swapGraph = reinterpret_cast<FnSwapGraph>(FindSwap(begin));
		if (g_swapGraph) {
			logger::info("Beast first person: graph swap found at RVA {:X}{}", reinterpret_cast<std::uintptr_t>(g_swapGraph) - REL::Module::get().base(), theirs ? " (another plugin is in the camera's table, the game's file was read)" : "");
		} else {
			logger::warn("Beast first person: the game's graph swap was not found in this version, first person in beast forms stays off");
		}
	}

	void Install()
	{
		if (REL::Module::IsVR()) return;
		for (const wchar_t* dll : { L"ImprovedCameraSE.dll", L"ImprovedCameraSE-NG.dll", L"ImprovedCameraAE.dll", L"ImprovedCamera.dll" }) {
			if (::GetModuleHandleW(dll)) {
				g_otherMod = "Improved Camera";
				g_headBlocked = true;
			}
		}
		if (!g_swapGraph) return;

		REL::Relocation<std::uintptr_t> vt{ RE::VTABLE_FirstPersonState[0] };
		g_origBegin = reinterpret_cast<FnState>(vt.write_vfunc(0x01, &HookedBegin));
		g_origEnd = reinterpret_cast<FnState>(vt.write_vfunc(0x02, &HookedEnd));
		g_origStateUpdate = reinterpret_cast<FnStateUpdate>(vt.write_vfunc(0x03, &HookedStateUpdate));
		g_origTranslation = reinterpret_cast<FnTranslation>(vt.write_vfunc(0x05, &HookedTranslation));
		REL::Relocation<std::uintptr_t> player{ RE::VTABLE_PlayerCharacter[0] };
		g_origSave = reinterpret_cast<FnSave>(player.write_vfunc(0x0E, &HookedSave));
		REL::Relocation<std::uintptr_t> camera{ RE::VTABLE_AnimatedCameraStartHandler[0] };
		g_origCameraEvent = reinterpret_cast<FnCameraEvent>(camera.write_vfunc(0x01, &HookedCameraEvent));
		g_installed = true;
		logger::info("Beast first person: installed");
	}

	void OnDataLoaded()
	{
		if (REL::Module::IsVR()) return;
		if (auto* data = RE::TESDataHandler::GetSingleton()) {
			for (const auto* file : data->files) {
				if (!file || file->GetCompileIndex() == 0xFF) continue;
				const auto name = file->GetFilename();
				const bool first = ContainsNoCase(name, "1st person") || ContainsNoCase(name, "first person") || ContainsNoCase(name, "firstperson");
				const bool beast = ContainsNoCase(name, "w&v") || ContainsNoCase(name, "beast") || ContainsNoCase(name, "werewolf") || ContainsNoCase(name, "vampire");
				if (!first || !beast) continue;
				if (!ArmReplacer(name)) g_headBlocked = true;
				if (!g_otherMod) {
					static const std::string s_name(name);
					g_otherMod = s_name.c_str();
				}
			}
		}
		if (!g_installed) return;
		if (g_otherMod) {
			logger::info("Beast first person: {} does this already, VPC leaves the view to it", g_otherMod);
		} else {
			HookScriptCalls();
		}
	}

	void OnGameLoaded()
	{
		ResetHead();
		if (g_view.active) {
			auto* pc = RE::PlayerCharacter::GetSingleton();
			HandBack(pc);
			Swap(pc, Look(pc), 1, "a save is loaded");
		} else if (g_view.bodyGraph) {
			auto* pc = RE::PlayerCharacter::GetSingleton();
			Swap(pc, Look(pc), 1, "a save is loaded");
		}
		if (g_change.Busy()) BeastArms::Model::ShowHuman();
		OwnEye(FirstState());
		g_change.Reset();
		g_eyeGlide.Reset();
		g_keepReady.store(0);
		g_changing.store(0);
		g_hidAll = g_onlySeen = false;
		g_askThere.store(0);
		g_askBack.store(0);
		g_geometryHeld.store(false);
		g_letThrough.store(0);
		g_wolfClip.store(0);
		g_lordClip.store(0);
		g_watchClips.store(false);
		BeastArms::Model::Remove();
		Anim().Reset();
		g_view = View{};
		g_holdThirdPerson.store(false);
		g_locked.store(false);
	}

	void OnGameStarted(bool newGame)
	{
		if (newGame) OnGameLoaded();
		g_view.loaded = true;
		g_view.settle = 0.0f;
	}

	void OnSaveGame()
	{
		auto* controls = RE::PlayerControls::GetSingleton();
		if (!controls || !g_view.povOpened || controls->data.povBeastMode || !BeastCombat::IsBeast(RE::PlayerCharacter::GetSingleton())) return;
		g_lockedAside.store(true);
		g_lockedAt.store(Now());
		g_locked.store(true);
		controls->data.povBeastMode = true;
	}

	void NoteHit(bool power)
	{
		if (g_view.active) g_landed.store(power ? 2 : 1);
	}

	void UpdateView(float dt)
	{
		g_frame.fetch_add(1);
		g_now.store(g_now.load() + dt * std::clamp(RE::BSTimer::QGlobalTimeMultiplier(), 0.0f, 4.0f));
		BeastArms::Model::Tick();
		if (REL::Module::IsVR()) return;
		g_mainThread.store(::GetCurrentThreadId());
		auto& v = g_view;
		auto* pc = RE::PlayerCharacter::GetSingleton();
		auto* cam = RE::PlayerCamera::GetSingleton();
		auto* controls = RE::PlayerControls::GetSingleton();
		if (!pc || !cam || !controls) {
			ResetHead();
			return;
		}
		if (g_locked.load() && (!g_lockedAside.load() || Now() - g_lockedAt.load() > 1000)) {
			g_locked.store(false);
			controls->data.povBeastMode = false;
		}
		const auto g = Look(pc);
		if (g.manager != v.manager) {
			v.manager = g.manager;
			v.touched = v.bodyGraph = false;
			v.checked = v.foreign = false;
			v.seenDrawn = v.told = false;
			v.wrongFor = 0;
		}
		const bool first = cam->IsInFirstPerson();
		const bool beast = g.form.has_value() && pc->Is3DLoaded();
		const bool enabled = beast && (EnabledForms() & FormBit(*g.form));
		if (std::exchange(v.enabled, enabled) != enabled) v.told = false;
		const bool ours = first ? Ours(pc, g) : beast && (WantedForms() & FormBit(*g.form)) && !v.foreign;
		g_watchClips.store(ours);
		UpdateChange(dt, pc, cam, controls, g, first, beast, ours);

		if (!beast) {
			if (g.manager && !g.form) {
				v.wasHuman = true;
				v.povOpened = false;
				if (v.shown && g.pair && !BeastCombat::IsBeast(pc)) v.shown = false;
				v.back = v.quick = false;
				if (!g_change.Busy()) BeastArms::Model::Remove();
			}
			v.settle = 0.0f;
		} else {
			v.settle += dt;
		}

		const bool settled = beast && v.settle > (v.wasHuman && !v.loaded && !v.quick ? 2.5f : 0.5f);
		if (settled && !g_otherMod && (HeadForms() & FormBit(*g.form)) && !v.checked && pc->Get3D(true)) {
			v.checked = true;
			v.foreign = BeastArms::Model::OthersHaveArms(pc);
		}
		const bool carryHead = first && v.shown && v.povOpened;
		if (settled && enabled && v.loaded && first && !ours && !g_otherMod && controls->data.povBeastMode && !BeastArms::Model::OthersHaveArms(pc)) {
			cam->ForceThirdPerson();
			logger::info("Beast first person: loaded in first person with the view key locked, third person now");
		}
		if (settled) v.wasHuman = v.loaded = false;
		if (settled && !v.told) {
			v.told = true;
			const auto& cfg = GetConfig();
			static int s_logs = 0;
			if (Log(s_logs, 40)) {
				logger::info("Beast first person: who shows it for this {}: {}", FormName(*g.form),
					(HeadForms() & FormBit(*g.form)) && (!v.foreign || g_otherMod) ? "VPC, third-person animations at eye level" :
					g_otherMod ? std::format("{}, VPC stays out of it", g_otherMod) : !enabled ? "nobody, first person switched off for this form" : !g_installed || !g_swapGraph ? "nobody, not possible in this game version" :
					v.foreign || BeastArms::Model::OthersHaveArms(pc) ? "the first-person arms of another mod on this body, VPC stays out of it" : std::format("VPC, camera movement {}", cfg.cameraMovement ? "on" : "off"));
			}
		}
		if (settled && ours && !g_watched[kForceThird] && *g.form == Form::kLord && !v.asked) {
			v.asked = true;
			HookScriptCalls();
		}
		if (!beast && g.manager && pc->Is3DLoaded()) v.loaded = false;

		if (g_locked.load()) {
		} else if (ours && settled && !pc->IsDead()) {
			if (controls->data.povBeastMode) {
				controls->data.povBeastMode = false;
				v.povOpened = true;
				static int s_logs = 0;
				if (Log(s_logs, 20)) logger::info("Beast first person: view key opened ({}; the scripts' own lock is {})", FormName(*g.form), controls->data.povScriptMode ? "on" : "off");
			}
		} else if (beast && !ours && (v.povOpened || (first && v.shown && !v.foreign))) {
			if (v.povOpened && BeastCombat::IsBeast(pc)) controls->data.povBeastMode = true;
			v.povOpened = v.shown = v.told = false;
			if (first) cam->ForceThirdPerson();
			logger::info("Beast first person: off, third person again");
		}
		g_holdThirdPerson.store(ours && first && g.form == Form::kLord && (settled || g_change.Busy()));
		if (const int held = g_heldThirdPerson.exchange(0)) {
			static int s_logs = 0;
			if (Log(s_logs, 20)) logger::info("Beast first person: {} call(s) of the vampire lord's script for third person left out", held);
		}

		const bool scene = beast && InScene(pc);
		v.sinceFirst = ours && first ? 0.0f : v.sinceFirst + dt;
		if (ours && scene && !v.back && v.sinceFirst < 0.3f) {
			v.back = true;
			v.backWait = v.backTime = 0.0f;
			if (first) cam->ForceThirdPerson();
			static int s_logs = 0;
			if (Log(s_logs, 20)) logger::info("Beast first person: a scene with somebody else, third person until it is over");
		} else if (v.back) {
			v.backTime += dt;
			v.backWait = scene ? 0.0f : v.backWait + dt;
			if (!ours || pc->IsDead() || v.backTime > 40.0f || (first && v.backTime > 0.3f)) {
				v.back = false;
			} else if (v.backWait > 0.25f && cam->IsInThirdPerson() && !controls->data.povScriptMode) {
				v.back = false;
				cam->ForceFirstPerson();
			}
		}

		if (ours && first && BeastArms::Model::Ensure(pc, *g.form) && !BeastArms::Model::HideHuman(pc)) {
			v.foreign = true;
			v.shown = false;
			logger::info("Beast first person: another mod's first-person arms turned up, VPC leaves this {} alone", FormName(*g.form));
		}
		PlaceFresh();

		if (!first && v.active) HandBack(pc);
		if (!first) BeastArms::Model::Hide();
		if (cam->IsInThirdPerson()) v.shown = false;

		const int right = first && !ours && !v.bodyGraph ? 1 : 0;
		if (v.touched && g.pair && g.active != right && (cam->IsInThirdPerson() || first)) {
			if (++v.wrongFor > 3) {
				v.wrongFor = 0;
				Swap(pc, g, right, "left over");
			}
		} else {
			v.wrongFor = 0;
		}
		UpdateHead(dt, pc, cam, controls, g, first, settled, scene, carryHead);
	}

	void NoteClip(const RE::hkbClipGenerator* clip, const RE::hkbContext& ctx)
	{
		const int change = g_keepReady.load(std::memory_order_relaxed) | g_changing.load(std::memory_order_relaxed);
		if (!clip || !(change || g_watchClips.load(std::memory_order_relaxed)) || ClipReplacer::IsFirstPersonProject(ctx)) return;
		const char* path = clip->animationName.c_str();
		if (!path || !*path) return;
		if ((change & kWolf) && ContainsNoCase(path, "ww_stage")) g_wolfClip.store(g_frame.load());
		if ((change & kLord) && ContainsNoCase(path, "mt_vampirelord_transform")) g_lordClip.store(g_frame.load());
		if (!g_watchClips.load(std::memory_order_relaxed)) return;
		const std::string name = FileName(path);
		const auto has = [&](std::string_view p) { return name.find(p) != std::string::npos; };
		if (name.starts_with("magic_fireforget") && has("_release_fire")) {
			const int h = has("left") ? 1 : 0;
			const auto* bound = clip->binding ? clip->binding : (clip->animationControl ? clip->animationControl->binding : nullptr);
			const float length = bound && bound->animation ? bound->animation->duration : 0.0f;
			float times[12]{};
			const float begin = clip->cropStartAmountLocalTime;
			const int count = HitTimes(clip, ctx, length, times, h ? "MLh_SpellFire_Event" : "MRh_SpellFire_Event");
			const float fire = count && times[0] - begin > 0.03f ? times[0] - begin : 0.40f;
			const float t = (clip->localTime - begin) * (0.40f / fire);
			if (t >= 0.0f && t < 0.75f) {
				auto& n = TheNotes();
				std::lock_guard lk(n.lock);
				n.throwTime[h] = t;
				n.throwSeen[h] = g_frame.load();
			}
			return;
		}
		const bool attack = (has("attack") && !has("combatstate") && !has("handblend") && !has("recoil")) || (has("howlexplode") && HasHit(clip, ctx));
		const bool fours = !attack && has("sprintallfours") && !has("jump");
		const Body body = attack ? Body::kNormal : BodyOf(name);
		const int gait = attack || fours || body != Body::kNormal || has("jump") || has("levitate") || has("swim") ? 0 : has("run") || has("sprint") ? 2 : has("walk") ? 1 : 0;
		if (!attack && !fours && !gait && body == Body::kNormal) return;

		const std::uint32_t frame = g_frame.load();
		auto& n = TheNotes();
		std::lock_guard lk(n.lock);
		if (fours) {
			n.foursSeen = frame;
			n.phase = std::fmod(std::max(0.0f, clip->localTime) / 0.6f, 1.0f);
			return;
		}
		const auto* bound = clip->binding ? clip->binding : (clip->animationControl ? clip->animationControl->binding : nullptr);
		const float length = bound && bound->animation ? bound->animation->duration : 0.0f;
		if (gait) {
			if (length < 0.2f) return;
			const float front = name.starts_with("mt_") ? (gait == 2 ? 0.29f : 0.125f) : (gait == 2 ? 0.35f : 0.15f);
			n.stride[gait - 1] = std::fmod(std::max(0.0f, clip->localTime) / length + front, 1.0f);
			n.strideSeen[gait - 1] = frame;
			return;
		}
		if (body != Body::kNormal) {
			if (!Recent(n.bodySeen) || Rank(body) >= Rank(n.body)) {
				n.body = body;
				n.bodySeen = frame;
			}
			return;
		}

		const float now = g_now.load();
		const auto family = BeastView::Family(name);
		const float begin = clip->startTime + clip->cropStartAmountLocalTime;
		if (BeastView::Fades(n.before, n.run, family, clip->localTime - begin, now - n.began)) return;
		switch (BeastView::Compare(n.run, clip, family, clip->localTime, begin, now - n.at, frame - n.seen <= 1)) {
		case BeastView::Same::kBeside: return;
		case BeastView::Same::kGoesOn:
			if (clip != n.run.clip) ++n.clips;
			n.run.clip = clip;
			n.run.time = clip->localTime;
			n.at = now;
			n.seen = frame;
			return;
		default: break;
		}

		float times[12]{};
		const int count = HitTimes(clip, ctx, length, times);
		n.attack = BeastArms::Describe(name, times, count, length, static_cast<int>(n.serial));
		++n.serial;
		n.before = n.run.any && family != n.run.family ? n.run : BeastView::Running{};
		n.began = now;
		n.run = { clip, family, clip->localTime, n.attack.count ? n.attack.hit[0].t : 0.0f, true };
		n.late = n.attack.count > 0 && clip->localTime > n.attack.hit[n.attack.count - 1].t + 0.05f;
		n.clips = 1;
		n.length = length;
		n.at = now;
		n.seen = frame;
		n.foursAttack = has("sprintallfours");
		n.file = name;
		n.name = name + (count ? "" : " (hit times from the table)");
		n.fresh = true;
	}

	void ResetState()
	{
		g_doneGraph = nullptr;
		g_pendingGraph = nullptr;
		g_race = nullptr;
		g_timer = 0.0f;
		g_tries = 0;
		g_checkGraph = nullptr;
		g_checkTimer = -1.0f;
	}

	void Update(float dt)
	{
		auto* pc = RE::PlayerCharacter::GetSingleton();
		auto* controls = RE::MenuControls::GetSingleton();
		auto* cam = RE::PlayerCamera::GetSingleton();
		auto* st = pc ? pc->AsActorState() : nullptr;
		const auto& cfg = GetConfig();
		const int enabled = EnabledForms();
		if (!enabled || !cfg.beastFirstPersonDraw ||
			!pc || !controls || !cam || !st || !controls->InBeastForm() || !cam->IsInFirstPerson() || pc->IsDead() || Active()) {
			ResetState();
			return;
		}
		if (!BeastCombat::IsBeast(pc) || !((enabled & ~HeadForms()) & (BeastCombat::IsWolf(pc) ? kWolf : kLord))) {
			ResetState();
			return;
		}
		const auto* graph = ActiveFirstPersonGraph(pc);
		if (!graph) return;
		const void* race = pc->GetRace();
		if (g_checkTimer > 0.0f) {
			g_checkTimer -= dt;
			if (g_checkTimer <= 0.0f && graph == g_checkGraph) LogGraphState(pc, "0.6 s after the draw event");
		}
		if (graph == g_doneGraph && race == g_race) return;
		if (graph != g_pendingGraph || race != g_race) {
			g_pendingGraph = graph;
			g_race = race;
			g_doneGraph = nullptr;
			g_timer = kSettleTime;
			g_tries = 0;
			return;
		}
		g_timer -= dt;
		if (g_timer > 0.0f) return;

		const auto state = st->GetWeaponState();
		if (state == RE::WEAPON_STATE::kSheathed) {
			g_doneGraph = graph;
			logger::info("Beast form first person: weapon sheathed, first-person graph left as it is");
			return;
		}
		if (state != RE::WEAPON_STATE::kDrawn) {
			g_timer = kRetryTime;
			return;
		}
		if (SpellInHand(pc)) {
			g_doneGraph = graph;
			LogGraphState(pc, "before Magic_Equip");
			const bool taken = pc->NotifyAnimationGraph("Magic_Equip");
			logger::info("Beast form first person: spell in hand, Magic_Equip sent to the first-person graph, {}", taken ? "taken" : "not taken");
			g_checkGraph = graph;
			g_checkTimer = 0.6f;
			return;
		}
		if (g_tries == 0) LogGraphState(pc, "before WeapEquip");
		++g_tries;
		const bool taken = pc->NotifyAnimationGraph("WeapEquip");
		if (taken || g_tries >= kMaxTries) {
			g_doneGraph = graph;
			g_checkGraph = graph;
			g_checkTimer = 0.6f;
			logger::info("Beast form first person: WeapEquip sent to the first-person graph (try {}), {}", g_tries,
				taken ? "taken" : "not taken, giving up");
		} else {
			g_timer = kRetryTime;
		}
	}
}
