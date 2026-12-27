// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "player_step.h"
#include "havok_clip_replacer.h"
#include "attack_compat.h"
#include "human_body.h"
#include "dodge_sneak.h"
#include "pack_order.h"
#include "sneak_roll.h"

#include "config.h"
#include "custom_keys.h"
#include "esp_forms.h"
#include "havok_clip_replacer.h"
#include "havok_pose_engine.h"
#include "offsets.h"
#include "dual_mounted.h"
#include "movement_sprint_jump.h"
#include <random>
#include "tdm_builtin.h"
#include "water_swimming.h"
#include "keys.h"

namespace VPC::Dodge
{
	namespace
	{
		using FnProcessButton = void (*)(RE::PlayerInputHandler*, RE::ButtonEvent*, RE::PlayerControlsData*);
		FnProcessButton g_origSneakProcessButton{ nullptr };

		using ButtonId = std::pair<RE::INPUT_DEVICE, std::uint32_t>;
		std::optional<ButtonId> g_dodgePress;

		std::optional<ButtonId> g_slideKey;
		std::atomic_bool g_slideKeyDown{ false };
		std::atomic_bool g_sneakKeyDown{ false };

		std::atomic<std::int64_t> g_sneakDownAt{ 0 };
		std::chrono::steady_clock::time_point g_sneakSeenAt{};

		std::optional<ButtonId> g_airDodgePress;
		float g_airDodgeClock{ 0.0f };

		std::atomic_bool g_customDodgeRequest{ false };
		std::optional<ButtonId> g_customDodgeButton;
		float g_customAirDodgeClock{ -1.0f };

		bool CustomKeysGameplay()
		{
			auto* ui = RE::UI::GetSingleton();
			if (ui && (ui->GameIsPaused() || ui->IsMenuOpen(RE::Console::MENU_NAME))) return false;
			auto* map = RE::ControlMap::GetSingleton();
			return !map || map->IsFightingControlsEnabled();
		}

		class DodgeRelease final : public RE::BSTEventSink<RE::InputEvent*>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* head, RE::BSTEventSource<RE::InputEvent*>*) override
			{
				auto* us = RE::UserEvents::GetSingleton();
				for (auto* ev = head ? *head : nullptr; ev; ev = ev->next) {
					auto* button = ev->AsButtonEvent();
					if (!button) continue;
					const ButtonId id{ button->GetDevice(), button->GetIDCode() };
					const bool down = button->Value() > 0.0f;
					if (g_dodgePress && Keys::LetGo(*button) && *g_dodgePress == id) g_dodgePress.reset();
					if (g_slideKey && *g_slideKey == id) g_slideKeyDown.store(down);
					if (us && button->QUserEvent() == us->sneak) {
						g_sneakKeyDown.store(down);
						g_sneakSeenAt = std::chrono::steady_clock::now();
						if (button->IsDown()) g_sneakDownAt.store(std::chrono::steady_clock::now().time_since_epoch().count());
					}
					if (button->IsDown()) {
						const auto& kc = GetConfig();
						const int code = Keys::KeyCode(*button);
						if (kc.enabled && kc.customKeys && code != 0 &&
							((kc.keyDodge > 0 && code == kc.keyDodge) || (kc.padDodge > 0 && code == kc.padDodge)) && CustomKeysGameplay()) {
							g_customDodgeButton = id;
							g_customDodgeRequest.store(true);
						}
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		float g_slideSneakRetry{ 0.0f };
		float g_slideSneakNextTry{ 0.0f };
		int g_slideSneakTries{ 0 };

		struct PoseWatch
		{
			std::atomic<std::uint32_t> ticket{};
			std::uint32_t serial{};

			std::uint32_t Begin()
			{
				serial += 2;
				if (!serial) serial = 2;
				ticket.store(serial, std::memory_order_relaxed);
				return serial;
			}

			void Miss(std::uint32_t generation)
			{
				if (!generation) return;
				const auto missed = generation | 1u;
				ticket.compare_exchange_strong(generation, missed, std::memory_order_relaxed);
			}

			bool Failed(std::uint32_t generation, bool& previous)
			{
				if (ticket.load(std::memory_order_relaxed) != (generation | 1u)) {
					previous = false;
					return false;
				}
				ticket.store(generation, std::memory_order_relaxed);
				const auto* camera = RE::PlayerCamera::GetSingleton();
				const bool third = camera && camera->IsInThirdPerson();
				const bool twice = std::exchange(previous, third);
				return third && twice;
			}
		};
		PoseWatch g_poseWatch;

		struct ActiveDodge
		{
			bool useRoll{ true };
			const char* packClip{ nullptr };
			std::uint8_t dir8{ 0 };
			float elapsed{ 0.0f };
			float duration{ 0.87f };
			float iFrameEnd{ 0.40f };
			float worldDirX{ 0.0f };
			float worldDirY{ 0.0f };
			float cooldownEnd{ 0.0f };
			RE::NiPoint3 startPosition{};
			bool graphDriven{ false };
			bool rollStopSeen{ false };
			int airFrames{ 0 };
			float firstAir{ -1.0f };
			bool toSneak{ false };
			bool isSneakRoll{ false };
			bool isStep{ false };
			std::uint32_t generation{ 0 };
			bool missedPose{ false };
			bool cut{ false };
			bool isSlide{ false };
			float blendOutStart{ -1.0f };
			float windup{ 0.0f };
			bool fromLanding{ false };
			float dist030{ -1.0f };
		};

		std::shared_mutex g_dodgeMutex;
		struct AfterDodge
		{
			bool watching{ false };
			float t{ 0.0f };
			int airFrames{ 0 };
			float airFrom{ 0.0f };
			float airTo{ 0.0f };
			float endZ{ 0.0f };
			float minZ{ 0.0f };
			float maxZ{ 0.0f };
			bool jumpState{ false };
		};
		AfterDodge g_afterDodge;

		std::unordered_map<RE::FormID, ActiveDodge> g_dodges;
		struct DodgePhysicsEntry
		{
			const RE::bhkCharacterController* ctrl{ nullptr };
			float vx{ 0.0f };
			float vy{ 0.0f };
			float gameBlend{ -1.0f };
			float exitSpeed{ -1.0f };
		};
		std::atomic<float> g_blendGameSpeedFirst{ -1.0f }, g_blendGameSpeedLast{ -1.0f };
		std::shared_mutex g_physMutex;
		std::vector<DodgePhysicsEntry> g_physVelocities;
		float g_simClock{ 0.0f };

		float GetPlayerCameraYaw(RE::PlayerCharacter* pc)
		{
			if (!pc) return 0.0f;
			float yaw = pc->GetAngleZ();
			if (auto* cam = RE::PlayerCamera::GetSingleton(); cam && cam->currentState &&
				cam->IsCurrentState(RE::CameraState::kThirdPerson, RE::CameraState::kVRThirdPerson)) {
				yaw += static_cast<RE::ThirdPersonState*>(cam->currentState.get())->freeRotation.x;
			}
			return yaw;
		}

		std::uint8_t AngleToDir8(float ix, float iy)
		{
			if (std::abs(ix) < 0.1f && std::abs(iy) < 0.1f) return 0;
			float deg = std::atan2(ix, iy) * (180.0f / 3.14159265f);
			if (deg < 0.0f) deg += 360.0f;
			return static_cast<std::uint8_t>((static_cast<int>(std::round(deg / 45.0f))) % 8);
		}

		void Dir8ToLocalXY(std::uint8_t d, float& ox, float& oy)
		{
			constexpr float kS = 0.70710678f;
			static constexpr float kTable[8][2] = {
				{ 0.0f, 1.0f }, { kS, kS }, { 1.0f, 0.0f }, { kS, -kS },
				{ 0.0f, -1.0f }, { -kS, -kS }, { -1.0f, 0.0f }, { -kS, kS },
			};
			ox = kTable[d % 8][0];
			oy = kTable[d % 8][1];
		}

		float SampleRollAnimSpeed(float localTime)
		{
			static constexpr float kTimes[8] = { 0.15f, 0.20f, 0.28f, 0.44f, 0.54f, 0.72f, 0.88f, 0.98f };
			static constexpr float kSpeeds[8] = { 560.0f, 595.0f, 465.0f, 375.0f, 180.0f, 150.0f, 120.0f, 100.0f };
			if (localTime <= kTimes[0]) return kSpeeds[0];
			for (int i = 0; i < 7; ++i) {
				if (localTime <= kTimes[i + 1]) {
					const float u = (localTime - kTimes[i]) / (kTimes[i + 1] - kTimes[i]);
					const float s = u * u * (3.0f - 2.0f * u);
					return std::lerp(kSpeeds[i], kSpeeds[i + 1], s);
				}
			}
			return kSpeeds[7];
		}

		void PlayDodgeSound(RE::Actor* actor, float volume = 1.0f)
		{
			if (!actor) return;
			auto* dh = RE::TESDataHandler::GetSingleton();
			auto* am = RE::BSAudioManager::GetSingleton();
			if (!dh || !am) return;
			if (auto* sndr = dh->LookupForm<RE::BGSSoundDescriptorForm>(Forms::UD_UDRollDirtSD, Forms::kPluginName)) {
				RE::BSSoundHandle handle;
				am->GetSoundHandle(handle, sndr->soundDescriptor);
				handle.SetPosition(actor->GetPosition());
				if (volume < 1.0f) handle.SetVolume(volume);
				handle.Play();
			}
		}

		std::optional<ButtonId> g_sneakPending;

		bool g_pendingCrouched{ false };

		void SendSneakToggle(RE::INPUT_DEVICE dev, std::uint32_t idCode, RE::PlayerControlsData* data)
		{
			auto* us = RE::UserEvents::GetSingleton();
			auto* controls = RE::PlayerControls::GetSingleton();
			if (!us || !us->sneak.c_str() || !controls || !controls->sneakHandler || !g_origSneakProcessButton) return;
			RE::ButtonEvent* down = RE::ButtonEvent::Create(dev, us->sneak, idCode, 1.0f, 0.0f);
			if (!down) return;
			g_origSneakProcessButton(controls->sneakHandler, down, data ? data : &controls->data);
			down->AsIDEvent()->userEvent = RE::BSFixedString{};
			RE::free(down);
		}

		bool CanDodgeAtAll(RE::Actor* a)
		{
			if (!HasHumanBody(a)) return false;
			const auto race = a->GetRace()->GetFormID();
			return a->IsPlayerRef() || (race != 0x00067CD8 && race != 0x000A82BA);
		}

		bool BodyFreeForDodge(RE::Actor* a)
		{
			auto* st = a ? a->AsActorState() : nullptr;
			if (!st || a->IsDead() || a->IsInKillMove() || a->IsOnMount() || st->IsSwimming() || st->IsFlying()) return false;
			if (st->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal || st->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal ||
				st->GetLifeState() != RE::ACTOR_LIFE_STATE::kAlive) {
				return false;
			}
			if (!CanDodgeAtAll(a)) return false;
			for (const char* v : { "bAnimationDriven", "bIdlePlaying", "IsStaggering", "IsRecoiling", "SkyParkourOngoing" }) {
				bool b = false;
				if (a->GetGraphVariableBool(v, b) && b) return false;
			}
			return true;
		}

		bool ClipsThere(RE::Actor* a, int dir, bool roll)
		{
			if (PoseEngine::DodgeClipsThere(a, dir, roll)) return true;
			static bool warned = false;
			if (a && a->IsPlayerRef() && !std::exchange(warned, true))
				logger::warn("Dodge: waiting for playable animations. Check VPC/Dodge files and animation overrides.");
			return false;
		}

		bool ClipsFit(RE::Actor* a, int dir = -1, bool roll = true, bool selectStep = false)
		{
			const auto why = PoseEngine::DodgeBodyFault(a);
			if (why.empty()) return selectStep || ClipsThere(a, dir, roll);
			static std::unordered_set<RE::FormID> s_logged;
			if (s_logged.size() < 20 && s_logged.insert(a->GetFormID()).second) {
				logger::warn("Dodge: off for {} ({:08X}): {}", a->IsPlayerRef() ? "the player, Sneak only sneaks" : "an NPC", a->GetFormID(), why);
			}
			return false;
		}

		float g_otherDodgeSince{ -1.0f };
		const char* g_otherDodge{ nullptr };

		void WatchOtherDodge(RE::PlayerCharacter* pc)
		{
			if (!pc || !PackOrder::OthersFirst()) return;
			static const auto& s_flags = *new std::array<RE::BSFixedString, 2>{ "bIsDodging", "IsDodging" };
			g_otherDodge = nullptr;
			for (const auto& v : s_flags) {
				bool b = false;
				if (pc->GetGraphVariableBool(v, b) && b) g_otherDodge = v.c_str();
			}
			if (!g_otherDodge) g_otherDodgeSince = -1.0f;
			else if (g_otherDodgeSince < 0.0f || g_otherDodgeSince > g_simClock) g_otherDodgeSince = g_simClock;
		}

		bool OtherDodgeRuns(RE::PlayerCharacter* pc)
		{
			if (!PackOrder::OthersFirst()) return false;
			WatchOtherDodge(pc);
			if (!g_otherDodge) return false;
			const bool runs = g_simClock - g_otherDodgeSince < 1.5f;
			static int s_logs = 0;
			if (GetConfig().logDiagnostics && s_logs++ < 20) logger::info("Dodge: {} is on in the animation graph, {}", g_otherDodge, runs ? "another mod's dodge runs: none of VPC's" : "but for too long to be a dodge: ignored");
			return runs;
		}

		bool TryPlayerDodge(RE::PlayerCharacter* pc)
		{
			const auto& cfg = GetConfig();
			auto* st = pc->AsActorState();
			if (!st || IsDodging(pc) || OtherDodgeRuns(pc)) return false;
			auto* avo = pc->AsActorValueOwner();
			const float stam = avo ? avo->GetActorValue(RE::ActorValue::kStamina) : 0.0f;
			const bool free = cfg.noStaminaOutsideCombat && !pc->IsInCombat();
			if (!free && stam < 5.0f) {
				Offsets::FlashHUDMeter(RE::ActorValue::kStamina);
				return false;
			}
			float ix = 0.0f, iy = 0.0f;
			const bool hasInput = DualMounted::GetRawMoveInput(ix, iy);
			std::uint8_t dir8 = 4;
			RE::NiPoint2 way{ -std::sin(pc->GetAngleZ()), -std::cos(pc->GetAngleZ()) };
			if (hasInput) {
				const float mag = std::max(0.01f, std::hypot(ix, iy));
				const float camYaw = GetPlayerCameraYaw(pc);
				const float wx = (std::cos(camYaw) * ix + std::sin(camYaw) * iy) / mag;
				const float wy = (std::cos(camYaw) * iy - std::sin(camYaw) * ix) / mag;
				const float aYaw = pc->GetAngleZ();
				const float localX = wx * std::cos(aYaw) - wy * std::sin(aYaw);
				const float localY = wx * std::sin(aYaw) + wy * std::cos(aYaw);
				dir8 = AngleToDir8(localX, localY);
				way = { wx, wy };
			}
			const bool roll = PlayerStep::Rolls(pc, way.x, way.y);
			const bool ok = TriggerActorDodge(pc, roll, dir8, &way);
			if (cfg.logDiagnostics) {
				logger::info("Dodge tap: input=({:.2f},{:.2f}) hasInput={} dir8={} started={}", ix, iy, hasInput, dir8, ok);
			}
			return ok;
		}

		std::optional<ButtonId> g_slideSneakIfHeld;
		bool g_slideHeldLong{ false };

		bool StartPlayerSlide(RE::PlayerCharacter* pc)
		{
			const auto& cfg = GetConfig();
			auto* st = pc->AsActorState();

			const bool sprinting = st && (st->IsSprinting() || DualMounted::HoldGait() >= 2);
			if (!st || !sprinting || st->IsSneaking() || st->IsSwimming() || Offsets::InMidair(pc) || pc->IsOnMount() ||
				pc->IsDead() || !pc->GetCharController() || !BodyFreeForDodge(pc) || !ClipsFit(pc)) return false;
			{
				std::shared_lock lk(g_dodgeMutex);
				auto it = g_dodges.find(pc->GetFormID());
				if (it != g_dodges.end() && (it->second.elapsed < it->second.duration || g_simClock < it->second.cooldownEnd)) return false;
			}
			ActiveDodge ad{};
			ad.isSlide = true;
			ad.useRoll = true;
			ad.dir8 = 0;
			ad.startPosition = pc->GetPosition();
			ad.duration = std::clamp(cfg.crouchSlideDuration, 0.8f, 1.6f);
			ad.iFrameEnd = 0.0f;
			const float yaw = pc->GetAngleZ();
			ad.worldDirX = std::sin(yaw);
			ad.worldDirY = std::cos(yaw);
			ad.cooldownEnd = g_simClock + ad.duration + 0.30f;
			{
				std::unique_lock lk(g_dodgeMutex);
				g_dodges[pc->GetFormID()] = ad;
			}
			PlayerStep::Abort();
			PlayDodgeSound(pc);
			if (st->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone) DualMounted::StopDrawForMove();
			if (cfg.logDiagnostics) logger::info("Crouch slide started: {:.2f} s at {:.0f} u/s, sneak mode {}{}", ad.duration, cfg.crouchSlideSpeed,
				cfg.crouchSlideSneak, DualMounted::HoldGait() >= 2 ? ", from a held attack (hold cancelled)" : "");
			return true;
		}

		bool SneakOnlySneaks() { return GetConfig().otherDodge != 0 && AttackCompat::OtherDodge(); }

		bool GraphRollHasClip()
		{
			static const bool s_there = [] {
				RE::BSResourceNiBinaryStream clip("meshes\\actors\\character\\animations\\roll_forward.hkx");
				float speed = 0.0f;
				const auto* pc = RE::PlayerCharacter::GetSingleton();
				if (!clip.good() && pc && pc->GetGraphVariableFloat("DodgeSpeed", speed)) logger::info("Dodge: the graph has another mod's roll, but not its clip (Animations\\Roll_Forward.hkx): VPC's own roll");
				return clip.good();
			}();
			return s_there;
		}

		void RunCustomDodge(const Config& cfg, bool slideOnly = false)
		{
			auto* pc = RE::PlayerCharacter::GetSingleton();
			auto* st = pc ? pc->AsActorState() : nullptr;
			if (!pc || !st || !cfg.enabled || !g_customDodgeButton) return;
			const ButtonId button = *g_customDodgeButton;
			if (cfg.crouchSlide && (slideOnly || (!GetExternalMods().hasSkyParkour && !CustomKeys::Set(CustomKeys::Action::kSlide, button.first))) && StartPlayerSlide(pc)) {
				g_sneakPending.reset();
				g_slideSneakIfHeld.reset();
				g_slideKey = button;
				g_slideKeyDown.store(true);
				g_slideHeldLong = false;
				g_slideSneakRetry = 0.0f;
				if (cfg.crouchSlideSneak == 1) g_slideSneakIfHeld = button;
				if (cfg.crouchSlideSneak >= 2) {
					g_slideSneakRetry = 1.0f;
					g_slideSneakNextTry = 0.0f;
					g_slideSneakTries = 0;
				}
				return;
			}
			if (slideOnly || !cfg.dodgeEnabled) return;
			if (!st->IsWeaponDrawn() && !cfg.dodgeSheathed && !SneakRoll::Applies(pc)) return;
			if (Offsets::InMidair(pc) && !pc->IsOnMount() && !st->IsSwimming()) {
				if (cfg.dodgeLandingBuffer > 0.0f) g_customAirDodgeClock = g_simClock;
				return;
			}
			TryPlayerDodge(pc);
		}

		void UpdateCustomAirDodge(const Config& cfg)
		{
			if (g_customAirDodgeClock < 0.0f) return;
			auto* pc = RE::PlayerCharacter::GetSingleton();
			if (!pc || g_simClock - g_customAirDodgeClock > 5.0f) {
				g_customAirDodgeClock = -1.0f;
				return;
			}
			if (Offsets::InMidair(pc)) return;
			const bool inTime = g_simClock - g_customAirDodgeClock <= cfg.dodgeLandingBuffer;
			g_customAirDodgeClock = -1.0f;
			if (inTime) TryPlayerDodge(pc);
		}

		void HookedSneakProcessButton(RE::PlayerInputHandler* self, RE::ButtonEvent* ev, RE::PlayerControlsData* data)
		{
			if (Water::ShouldSwallowSneak()) return;
			g_sneakSeenAt = std::chrono::steady_clock::now();
			const auto& cfg = GetConfig();
			auto* pc = RE::PlayerCharacter::GetSingleton();

			const bool ownDodgeKey = cfg.customKeys && ev &&
				(ev->GetDevice() == RE::INPUT_DEVICE::kGamepad ? cfg.padDodge > 0 : cfg.keyDodge > 0);
			if (cfg.enabled && cfg.crouchSlide && !ownDodgeKey && !GetExternalMods().hasSkyParkour && pc && ev && ev->IsDown() && !CustomKeys::Set(CustomKeys::Action::kSlide, ev->GetDevice()) && StartPlayerSlide(pc)) {
				const ButtonId slideButton{ ev->GetDevice(), ev->GetIDCode() };
				g_sneakPending.reset();
				g_slideSneakIfHeld.reset();
				if (cfg.crouchSlideSneak >= 2) {
					g_origSneakProcessButton(self, ev, data);
				} else {
					g_dodgePress = slideButton;
					if (cfg.crouchSlideSneak == 1) g_slideSneakIfHeld = slideButton;
					g_slideKey = slideButton;
					g_slideKeyDown.store(true);
					g_slideHeldLong = false;
					g_slideSneakRetry = 0.0f;
				}
				return;
			}
			if (ev && ev->IsDown()) {
				const ButtonId fresh{ ev->GetDevice(), ev->GetIDCode() };
				if (g_sneakPending == fresh) g_sneakPending.reset();
				if (g_dodgePress == fresh) g_dodgePress.reset();
			}

			const auto pressOf = [ev](const std::optional<ButtonId>& b) { return b && *b == ButtonId{ ev->GetDevice(), ev->GetIDCode() }; };
			const bool crouched = pc && ev && (SneakRoll::Applies(pc) || (g_pendingCrouched && (pressOf(g_sneakPending) || pressOf(g_dodgePress))));

			if (!cfg.enabled || !cfg.dodgeEnabled || cfg.sneakStyle != 1 || !pc || !ev || !HasHumanBody(pc) || ((ownDodgeKey || SneakOnlySneaks()) && !crouched) || (cfg.dodgeOnSprint && !SneakOnlySneaks())) {
				g_sneakPending.reset();
				g_origSneakProcessButton(self, ev, data);
				return;
			}

			const ButtonId button{ ev->GetDevice(), ev->GetIDCode() };

			if (g_sneakPending && *g_sneakPending == button) {
				if (Keys::LetGo(*ev)) {
					g_sneakPending.reset();

					auto* stNow = pc->AsActorState();
					if (((stNow && stNow->IsWeaponDrawn()) || cfg.dodgeSheathed || g_pendingCrouched) && BodyFreeForDodge(pc) && !ClipsFit(pc)) {
						SendSneakToggle(ev->GetDevice(), ev->GetIDCode(), data);
					} else if (g_pendingCrouched) {
						if (stNow && stNow->IsSneaking()) TryPlayerDodge(pc);
					} else if ((stNow && stNow->IsWeaponDrawn()) || cfg.dodgeSheathed) TryPlayerDodge(pc);
				} else if (ev->IsHeld() && ev->HeldDuration() >= cfg.sneakHoldTime) {
					g_sneakPending.reset();
					g_dodgePress = button;
					if (g_pendingCrouched) {
						auto* stNow = pc->AsActorState();
						if (cfg.logDiagnostics) logger::info("Sneak held while sneaking: stands up (sneaking {})", stNow && stNow->IsSneaking());
						if (!stNow || !stNow->IsSneaking()) return;
					}
					SendSneakToggle(ev->GetDevice(), ev->GetIDCode(), data);
				}
				return;
			}
			if (g_dodgePress == button) return;
			if (!ev->IsDown()) {
				g_origSneakProcessButton(self, ev, data);
				return;
			}

			auto* st = pc->AsActorState();

			if (st && Offsets::InMidair(pc) && !pc->IsOnMount() && !st->IsSwimming() && !st->IsSneaking() && cfg.dodgeLandingBuffer > 0.0f &&
				(st->IsWeaponDrawn() || cfg.dodgeSheathed)) {
				g_dodgePress = button;
				g_airDodgePress = button;
				g_airDodgeClock = g_simClock;
				if (cfg.logDiagnostics) logger::info("Dodge key in the air: held for the touchdown (fDodgeLandingBuffer {:.2f} s)", cfg.dodgeLandingBuffer);
				return;
			}
			if (!st || pc->IsOnMount() || Offsets::InMidair(pc) || st->IsSwimming()) {
				g_origSneakProcessButton(self, ev, data);
				return;
			}

			const bool tapOrHold = st->IsWeaponDrawn() || cfg.dodgeSheathed || cfg.sneakHoldSheathed;
			if (tapOrHold && !st->IsSneaking()) {
				g_sneakPending = button;
				g_pendingCrouched = false;
				return;
			}
			if (crouched && st->IsSneaking()) {
				g_sneakPending = button;
				g_pendingCrouched = true;
				return;
			}
			g_origSneakProcessButton(self, ev, data);
		}
	}

	void Install()
	{
		REL::Relocation<std::uintptr_t> sneakVtbl{ RE::VTABLE_SneakHandler[0] };
		g_origSneakProcessButton = reinterpret_cast<FnProcessButton>(sneakVtbl.write_vfunc(InputSlot(0x04), &HookedSneakProcessButton));
		logger::info("Installed SneakHandler hook (TUDM CSVO Style 2 dodge/sneak + NPC Sidestep AI)");
	}

	void RegisterInput()
	{
		static DodgeRelease input;
		if (auto* manager = RE::BSInputDeviceManager::GetSingleton()) manager->AddEventSink(&input);
	}
	void OnDataLoaded()
	{
		if (AttackCompat::OtherDodge()) {
			logger::info("Dodge: another dodge mod is installed ({}), {}", GetExternalMods().hasOtherDodge ? "TK_Dodge_RE.dll" : "its clips are in the attack graph",
				SneakOnlySneaks() ? "Sneak only sneaks" : "Sneak dodges as well (iOtherDodge=0)");
		}
	}

	void ReportPoseFailure(std::uint32_t generation)
	{
		g_poseWatch.Miss(generation);
	}

	bool IsDodging(const RE::Actor* actor)
	{
		if (!actor) return false;
		std::shared_lock lk(g_dodgeMutex);
		auto it = g_dodges.find(actor->GetFormID());
		return it != g_dodges.end() && it->second.elapsed < it->second.duration;
	}

	static std::atomic<std::int64_t> g_endedForJumpAt{ 0 };

	bool EndForJump(RE::Actor* actor, float& outX, float& outY)
	{
		if (!actor) return false;
		std::unique_lock lk(g_dodgeMutex);
		auto it = g_dodges.find(actor->GetFormID());
		if (it == g_dodges.end() || it->second.elapsed >= it->second.duration) return false;
		auto& d = it->second;
		outX = d.worldDirX;
		outY = d.worldDirY;
		if (d.graphDriven) return false;
		bool open = false;
		if (d.isSneakRoll) open = d.elapsed >= SneakRoll::OpensAt();
		else if (d.isSlide) open = !d.toSneak && d.blendOutStart >= 0.0f && d.elapsed >= d.blendOutStart + 0.08f;
		else if (d.useRoll) open = d.elapsed - d.windup >= (d.duration - d.windup) * (0.56f / 0.87f);
		else open = d.elapsed >= (d.isStep ? PlayerStep::LandsAt() : 0.30f);
		if (open) {
			d.cut = true;
			d.duration = d.elapsed + 0.0001f;
			g_endedForJumpAt.store(std::chrono::steady_clock::now().time_since_epoch().count());
		}
		return open;
	}

	bool EndedForJump()
	{
		return std::chrono::steady_clock::now().time_since_epoch() - std::chrono::steady_clock::duration(g_endedForJumpAt.load()) < std::chrono::milliseconds(250);
	}

	bool HasActiveIFrames(const RE::Actor* actor)
	{
		if (!actor) return false;
		std::shared_lock lk(g_dodgeMutex);
		auto it = g_dodges.find(actor->GetFormID());
		return it != g_dodges.end() && it->second.elapsed < it->second.iFrameEnd;
	}

	bool TryGetPhysicsVelocity(const RE::hkpCharacterContext& ctx, float& outVx, float& outVy, float* outGameBlend, float* outExitSpeed)
	{
		std::shared_lock lk(g_physMutex);
		for (const auto& e : g_physVelocities) {
			if (e.ctrl && &e.ctrl->context == &ctx) {
				outVx = e.vx;
				outVy = e.vy;
				if (outGameBlend) *outGameBlend = e.gameBlend;
				if (outExitSpeed) *outExitSpeed = e.exitSpeed;
				return true;
			}
		}
		return false;
	}

	void NoteBlendGameSpeed(float havokSpeed)
	{
		float unset = -1.0f;
		g_blendGameSpeedFirst.compare_exchange_strong(unset, havokSpeed);
		g_blendGameSpeedLast.store(havokSpeed);
	}

	float BlendGameSpeed()
	{
		return g_blendGameSpeedLast.load() / std::max(1e-4f, RE::bhkWorld::GetWorldScale());
	}

	void ExitPlayerSneakCleanly(RE::ButtonEvent* triggerEv, RE::PlayerControlsData* data)
	{
		auto* pc = RE::PlayerCharacter::GetSingleton();
		auto* st = pc ? pc->AsActorState() : nullptr;
		if (!pc || !st || !st->IsSneaking()) return;

		auto* controls = RE::PlayerControls::GetSingleton();
		auto* us = RE::UserEvents::GetSingleton();
		auto* cm = RE::ControlMap::GetSingleton();
		const auto dev = triggerEv ? triggerEv->GetDevice() : RE::INPUT_DEVICE::kKeyboard;
		const std::uint32_t keyCode = (cm && us) ? cm->GetMappedKey(us->sneak, dev) : 0u;
		RE::ButtonEvent* sneakEv = (us && us->sneak.c_str())
			? RE::ButtonEvent::Create(dev, us->sneak, keyCode, 1.0f, 0.0f)
			: nullptr;

		if (g_origSneakProcessButton && controls && controls->sneakHandler && sneakEv) {
			g_origSneakProcessButton(controls->sneakHandler, sneakEv, data ? data : &controls->data);
		} else {
			pc->SetGraphVariableInt("iIsInSneak", 0);
			pc->NotifyAnimationGraph("SneakStop");
			st->actorState1.sneaking = 0;
		}
		if (sneakEv) {
			sneakEv->AsIDEvent()->userEvent = RE::BSFixedString{};
			RE::free(sneakEv);
		}
		PoseEngine::RequestGraphCrossFade(pc->GetFormID(), 0.25f);
	}

	bool SprintTapDodges(RE::PlayerCharacter* a_pc)
	{
		const auto& cfg = GetConfig();
		const auto* st = a_pc ? a_pc->AsActorState() : nullptr;
		if (!cfg.enabled || !cfg.dodgeOnSprint || !cfg.dodgeEnabled || !st || SneakOnlySneaks() || !HasHumanBody(a_pc)) return false;
		if (a_pc->IsOnMount() || st->IsSwimming() || Water::PlayerSwimming()) return false;
		if (!st->IsWeaponDrawn() && !cfg.dodgeSheathed && !SneakRoll::Applies(a_pc)) return false;
		if (st->GetAttackState() >= RE::ATTACK_STATE_ENUM::kBowDraw || DualMounted::IsHoldingAttack() || DualMounted::IsGuardHeld() || a_pc->IsBlocking()) return false;
		if (Offsets::InMidair(a_pc)) return cfg.dodgeLandingBuffer > 0.0f;
		return ClipsFit(a_pc);
	}

	void SprintTapped(RE::INPUT_DEVICE a_device, std::uint32_t a_code)
	{
		if (GetConfig().logDiagnostics) logger::info("Sprint tapped: dodge");
		g_customDodgeButton = ButtonId{ a_device, a_code };
		RunCustomDodge(GetConfig());
	}

	void PressSlideKey(RE::INPUT_DEVICE a_device, std::uint32_t a_code)
	{
		g_customDodgeButton = ButtonId{ a_device, a_code };
		RunCustomDodge(GetConfig(), true);
	}

	bool StepPending()
	{
		if (((!g_sneakPending || g_pendingCrouched) && !Movement::SprintTapWaits()) || !PlayerStep::Wanted() || !GetConfig().dodgeEnabled) return false;
		float x = 0.0f, y = 0.0f;
		return DualMounted::LastGroundVelocity(x, y) < 60.0f;
	}

	bool TriggerActorDodge(RE::Actor* actor, bool forceRoll, std::uint8_t dir8, const RE::NiPoint2* way)
	{
		const auto& cfg = GetConfig();
		if (!cfg.enabled || !cfg.dodgeEnabled || !actor || actor->IsDead() || Offsets::InMidair(actor)) return false;
		if (!actor->GetCharController() || !BodyFreeForDodge(actor)) return false;

		const bool sneakRoll = actor->IsPlayerRef() && SneakRoll::Applies(RE::PlayerCharacter::GetSingleton());
		if (sneakRoll) forceRoll = true;
		const bool step = actor->IsPlayerRef() && !forceRoll;
		if (!ClipsFit(actor, sneakRoll ? -1 : dir8, forceRoll, step)) return false;

		{
			std::shared_lock lk(g_dodgeMutex);
			auto it = g_dodges.find(actor->GetFormID());
			if (it != g_dodges.end() && (it->second.elapsed < it->second.duration || g_simClock < it->second.cooldownEnd)) {
				return false;
			}
		}

		bool graphDriven = false;

		auto* stG = actor->AsActorState();
		const bool sheathedNow = !stG || !stG->IsWeaponDrawn();
		const bool useGraph = !step && !sneakRoll && cfg.dodgeUseGraph && !(sheathedNow && cfg.dodgeSheathedProcedural);
		if (cfg.logDiagnostics && actor->IsPlayerRef() && !step && !sneakRoll && cfg.dodgeUseGraph && !useGraph) {
			logger::info("Dodge: weapons sheathed -> VPC's own roll (bDodgeSheathedProcedural)");
		}

		bool landingLayer = false;
		if (actor->IsPlayerRef()) {
			bool v = false;
			landingLayer = actor->GetGraphVariableBool("bIsLanding", v) && v;
			if (cfg.logDiagnostics) {
				auto* c = actor->GetCharController();
				RE::hkVector4 vel{};
				c->GetLinearVelocityImpl(vel);
				bool inJump = false;
				actor->GetGraphVariableBool("bInJumpState", inJump);
				logger::info("Dodge start: speed {:.0f} u/s, landing layer {}, jump state {}, controller state {}",
					std::hypot(vel.quad.m128_f32[0], vel.quad.m128_f32[1]) / RE::bhkWorld::GetWorldScale(), landingLayer, inJump,
					static_cast<int>(c->context.currentState));
			}
		}
		if (useGraph && actor->IsPlayerRef()) {
			const bool payStamina = !cfg.noStaminaOutsideCombat || actor->IsInCombat();
			auto* avo0 = actor->AsActorValueOwner();
			if (payStamina && avo0 && avo0->GetActorValue(RE::ActorValue::kStamina) < 5.0f) return false;

			bool layerEnded = true;
			std::int32_t tudmId = 0;
			if (landingLayer && actor->GetGraphVariableInt("DodgeID", tudmId)) {
				layerEnded = actor->NotifyAnimationGraph("JumpFastEnd");
				if (cfg.logDiagnostics) {
					logger::info("Dodge at landing: JumpFastEnd {}", layerEnded ? "accepted, landing layer ended" : "refused -> VPC's own roll");
				}
			}
			actor->SetGraphVariableInt("DodgeID", forceRoll ? 2 : 1);
			actor->SetGraphVariableFloat("DodgeSpeed", forceRoll ? 1.0f : 1.647f);
			graphDriven = layerEnded && GraphRollHasClip() && actor->NotifyAnimationGraph("RollStart");
			if (cfg.logDiagnostics) logger::info("Dodge: RollStart {} by the graph", graphDriven ? "accepted" : "refused (procedural fallback)");
		}

		const float cost = forceRoll ? cfg.rollStaminaCost : cfg.stepStaminaCost;
		auto* payer = !actor->IsPlayerRef() || !cfg.noStaminaOutsideCombat || actor->IsInCombat() ? actor->AsActorValueOwner() : nullptr;
		if (payer && payer->GetActorValue(RE::ActorValue::kStamina) < 5.0f) return false;
		if (payer && !step) payer->ModActorValue(RE::ACTOR_VALUE_MODIFIER::kDamage, RE::ActorValue::kStamina, -cost);

		float lx = 0.0f, ly = 1.0f;
		Dir8ToLocalXY(dir8, lx, ly);
		const float yaw = actor->GetAngleZ();
		const float fwdX = std::sin(yaw), fwdY = std::cos(yaw);
		const float rgtX = std::cos(yaw), rgtY = -std::sin(yaw);

		static constexpr float kRollLocalStart[8] = {
			0.150f, 0.175f, 0.150f, 0.175f, 0.140f, 0.175f, 0.150f, 0.175f
		};
		constexpr float kRollStopLocal = 0.866667f;
		constexpr float kRollPlaybackSpeed = 0.95f;
		constexpr float kDodgeEndTransition = 0.120f;
		const float rollDur = ((kRollStopLocal - kRollLocalStart[dir8 % 8]) / kRollPlaybackSpeed) + kDodgeEndTransition;

		ActiveDodge ad{};
		ad.useRoll = forceRoll;
		if (actor->IsPlayerRef() && !graphDriven && !sneakRoll) {
			const auto* camera = RE::PlayerCamera::GetSingleton();
			if (camera && camera->IsInThirdPerson()) ad.generation = g_poseWatch.Begin();
		}
		ad.dir8 = dir8 % 8;
		if (!actor->IsPlayerRef() && cfg.npcDodgePacks) {
			PoseEngine::ActorPoseRequest probe{};
			probe.dodgeDir8 = ad.dir8;
			probe.dodgeUseRoll = forceRoll;
			ad.packClip = ClipReplacer::NpcDodgeClip(actor, PoseEngine::DodgeClip(probe));
		}
		ad.startPosition = actor->GetPosition();
		ad.elapsed = 0.0f;

		ad.windup = (forceRoll && !graphDriven && actor->IsPlayerRef() && cfg.rollWindupSpeed > 0.05f)
			? kRollLocalStart[dir8 % 8] / cfg.rollWindupSpeed : 0.0f;
		ad.duration = forceRoll ? rollDur + ad.windup : 0.48f;

		const float estimate = ad.duration;
		if (graphDriven && actor->IsPlayerRef()) ad.duration = estimate + 0.4f;
		ad.iFrameEnd = forceRoll ? cfg.rollIFrames : cfg.stepIFrames;

		if (!actor->IsPlayerRef()) ad.iFrameEnd = std::max(ad.iFrameEnd, ad.duration);
		ad.worldDirX = fwdX * ly + rgtX * lx;
		ad.worldDirY = fwdY * ly + rgtY * lx;
		ad.cooldownEnd = g_simClock + (actor->IsPlayerRef() ? estimate : cfg.npcDodgeCooldown);
		ad.graphDriven = graphDriven;
		ad.fromLanding = landingLayer;
		if (forceRoll && !graphDriven && way && cfg.playerDodgeStyle == 3 && actor->IsPlayerRef() && std::hypot(way->x, way->y) > 0.5f) {
			ad.worldDirX = way->x;
			ad.worldDirY = way->y;
		}
		if (actor->IsPlayerRef() && !step) PlayerStep::Abort();
		if (step) {
			if (way && std::hypot(way->x, way->y) > 0.5f) {
				ad.worldDirX = way->x;
				ad.worldDirY = way->y;
			}
			if (!PlayerStep::Start(RE::PlayerCharacter::GetSingleton(), ad.worldDirX, ad.worldDirY, ad.generation)) return false;
			if (payer) payer->ModActorValue(RE::ACTOR_VALUE_MODIFIER::kDamage, RE::ActorValue::kStamina, -cost);
			g_blendGameSpeedFirst.store(-1.0f);
			g_blendGameSpeedLast.store(-1.0f);
			ad.isStep = true;
			ad.duration = PlayerStep::Duration();
		}
		if (sneakRoll) {
			if (way && std::hypot(way->x, way->y) > 0.5f) {
				ad.worldDirX = way->x;
				ad.worldDirY = way->y;
			}
			g_blendGameSpeedFirst.store(-1.0f);
			g_blendGameSpeedLast.store(-1.0f);
			SneakRoll::Start(RE::PlayerCharacter::GetSingleton(), ad.worldDirX, ad.worldDirY);
			ad.isSneakRoll = true;
			ad.windup = 0.0f;
			ad.duration = SneakRoll::Duration();
			ad.cooldownEnd = g_simClock + ad.duration;
		}

		{
			std::unique_lock lk(g_dodgeMutex);
			g_dodges[actor->GetFormID()] = ad;
		}

		if (!sneakRoll || !SneakRoll::SoundsLater()) PlayDodgeSound(actor, sneakRoll ? 0.5f : 1.0f);
		if (cfg.logDiagnostics && actor->IsPlayerRef()) {
			logger::info("Player dodge started: {} direction {}", sneakRoll ? "sneak roll" : forceRoll ? "roll" : "sidestep", ad.dir8);
		}

		if (graphDriven) return true;

		if (auto* st = actor->AsActorState(); st && st->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone) {
			if (actor->IsPlayerRef()) DualMounted::StopDrawForMove();
			else actor->NotifyAnimationGraph("attackStop");
		}
		if (!step && !sneakRoll) PoseEngine::RequestGraphCrossFade(actor->GetFormID(), actor->IsPlayerRef() ? 0.08f : 0.15f);
		return true;
	}

	void OnPlayerGraphEvent(std::string_view tag)
	{
		if (tag != "RollStop") return;
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (!pc) return;
		float speed = 0.0f;
		if (auto* ctrl = GetConfig().logDiagnostics ? pc->GetCharController() : nullptr) {
			RE::hkVector4 v{};
			ctrl->GetLinearVelocityImpl(v);
			speed = std::hypot(v.quad.m128_f32[0], v.quad.m128_f32[1]) / RE::bhkWorld::GetWorldScale();
		}
		bool ended = false;
		float at = 0.0f;
		{
			std::unique_lock lk(g_dodgeMutex);
			auto it = g_dodges.find(pc->GetFormID());
			if (it == g_dodges.end() || !it->second.graphDriven || it->second.rollStopSeen) return;
			auto& d = it->second;
			d.rollStopSeen = true;
			d.duration = std::min(d.duration, d.elapsed + 0.12f);
			at = d.elapsed;
			ended = true;
		}
		if (ended) {
			PoseEngine::RequestGraphCrossFade(pc->GetFormID(), 0.30f);
			if (GetConfig().logDiagnostics) logger::info("Dodge graph: RollStop at {:.3f}s, speed {:.0f} u/s", at, speed);
		}
	}

	namespace
	{
		bool IsBoss(RE::Actor* a)
		{
			const auto* x = a->extraList.GetByType<RE::ExtraLocationRefType>();
			return x && x->locRefType && x->locRefType->GetFormID() == 0x000130F7;
		}

		bool IsMeleeFighter(RE::Actor* a)
		{
			const auto* base = a->GetActorBase();
			const auto* job = base ? base->npcClass : nullptr;
			if (!job) return false;
			const auto& w = job->data.skillWeights;
			const auto melee = std::max(w.oneHanded, w.twoHanded);
			return melee >= 2 && melee >= std::max({ w.archery, w.smithing, w.pickpocket, w.lockpicking, w.alchemy, w.speech, w.alteration, w.conjuration,
								  w.destruction, w.illusion, w.restoration, w.enchanting });
		}
	}

	void NotifyAttackIncomingOn(RE::Actor* target, RE::Actor* attacker)
	{
		const auto& cfg = GetConfig();
		if (!cfg.enabled || !cfg.dodgeEnabled || !cfg.npcDodgeEnabled || !target || target->IsPlayerRef()) return;
		static int s_logLeft = 120;
		auto why = [&](const char* a_reason) {
			if (cfg.logDiagnostics && s_logLeft > 0) {
				--s_logLeft;
				logger::info("NPC dodge: {} ({:08X}) vs {}'s swing: {}", target->GetName(), target->GetFormID(),
					attacker ? attacker->GetName() : "?", a_reason);
			}
		};
		if (target->IsDead() || Offsets::InMidair(target) || target->IsOnMount()) return why("dead, in the air or mounted");
		if (!CanDodgeAtAll(target)) return why("not a person, or an old one");
		if (!target->IsInCombat()) return why("not in combat");

		if (cfg.npcDodgeWho > 0 && !IsBoss(target)) {
			if (cfg.npcDodgeWho >= 2) return why("not a boss");
			if (!IsMeleeFighter(target)) return why("not trained in melee");
			if (target->GetLevel() < cfg.npcDodgeMinLevel) return why(std::format("level {}, too low", target->GetLevel()).c_str());
		}

		if (auto* tst = target->AsActorState(); tst && tst->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone) {
			return why("busy with its own attack");
		}
		bool staggered = false, recoiling = false;
		if ((target->GetGraphVariableBool("IsStaggering", staggered) && staggered) ||
			(target->GetGraphVariableBool("IsRecoiling", recoiling) && recoiling)) {
			return why("staggered or recoiling");
		}
		if (!BodyFreeForDodge(target)) return why("kill move, knocked down, bleeding out, in furniture or driven by another animation");

		if (target->IsBlocking()) return why("blocking");
		for (auto src : { RE::MagicSystem::CastingSource::kLeftHand, RE::MagicSystem::CastingSource::kRightHand }) {
			if (auto* mc = target->GetMagicCaster(src); mc && mc->state != RE::MagicCaster::State::kNone) return why("casting");
		}
		if (auto* tst = target->AsActorState(); tst && tst->GetWeaponState() != RE::WEAPON_STATE::kDrawn &&
			tst->GetWeaponState() != RE::WEAPON_STATE::kSheathed) {
			return why("drawing or sheathing");
		}

		static std::mt19937 s_rng{ std::random_device{}() };
		std::uniform_real_distribution<float> unit(0.0f, 1.0f);
		if (unit(s_rng) > cfg.npcDodgeChance) return why("chance roll says no");
		const std::uint32_t hash = static_cast<std::uint32_t>(s_rng());

		const bool useRoll = (cfg.npcDodgeStyle == 2);
		std::uint8_t dir8 = 4;
		if (attacker) {
			const float rRoll = static_cast<float>((hash >> 16) & 3u);
			dir8 = (rRoll == 0) ? 2 : (rRoll == 1 ? 6 : 4);
		}
		const float stam = target->AsActorValueOwner() ? target->AsActorValueOwner()->GetActorValue(RE::ActorValue::kStamina) : -1.0f;
		const bool started = TriggerActorDodge(target, useRoll, dir8);
		why(started ? (useRoll ? "rolls" : (dir8 == 2 ? "sidesteps right" : (dir8 == 6 ? "sidesteps left" : "steps back")))
		            : (stam < 5.0f ? "no stamina" : "busy (dodging or cooldown)"));
	}

	namespace
	{
		void UpdateLandingDodge(const Config& cfg)
		{
			static bool s_wasAir = false;
			static float s_airStart = 0.0f;
			auto* pc = RE::PlayerCharacter::GetSingleton();
			if (!pc) return;
			if (Offsets::InMidair(pc)) {
				if (!s_wasAir) s_airStart = g_simClock;
				s_wasAir = true;
				return;
			}
			const bool touchdown = s_wasAir;
			s_wasAir = false;
			if (!g_airDodgePress) {
				const auto t = g_sneakDownAt.exchange(0);
				if (touchdown && t != 0 && cfg.logDiagnostics) {
					const std::chrono::steady_clock::time_point at{ std::chrono::steady_clock::duration{ t } };
					const float before = std::chrono::duration<float>(std::chrono::steady_clock::now() - at).count();
					if (before <= g_simClock - s_airStart + 0.05f) {
						bool spRoll = false;
						pc->GetGraphVariableBool("SkyParkourIsLandingRoll", spRoll);
						logger::info("Sneak key pressed in the air {:.2f} s before the touchdown never reached VPC's Sneak handler "
									 "(another plugin took it); SkyParkour landing roll {}", before, spRoll);
					}
				}
				return;
			}

			const ButtonId button = *g_airDodgePress;
			g_airDodgePress.reset();
			g_sneakDownAt.store(0);
			const float before = g_simClock - g_airDodgeClock;
			const float airTime = touchdown ? g_simClock - s_airStart : 0.0f;
			const bool stillHeld = g_dodgePress && *g_dodgePress == button;
			g_dodgePress.reset();
			auto* st = pc->AsActorState();
			bool spRoll = false;
			pc->GetGraphVariableBool("SkyParkourIsLandingRoll", spRoll);
			if (!cfg.enabled || !cfg.dodgeEnabled || cfg.sneakStyle != 1 || !st || st->IsSwimming() || pc->IsOnMount() || st->IsSneaking()) {
				if (cfg.logDiagnostics) logger::info("Dodge key held back in the air: dropped at the touchdown (swimming, mounted, sneaking or dodge off)");
				return;
			}
			if (stillHeld) {
				g_sneakPending = button;
				g_pendingCrouched = false;
				if (cfg.logDiagnostics) {
					logger::info("Dodge key {:.2f} s before the touchdown, still held: release rolls, hold sneaks (SkyParkour landing roll {})",
						before, spRoll);
				}
				return;
			}
			if (before > cfg.dodgeLandingBuffer || !(st->IsWeaponDrawn() || cfg.dodgeSheathed)) {
				if (cfg.logDiagnostics) {
					logger::info("Dodge key tapped in the air {:.2f} s before the touchdown (air {:.2f} s): too early for fDodgeLandingBuffer {:.2f}, no roll",
						before, airTime, cfg.dodgeLandingBuffer);
				}
				return;
			}
			const bool ok = TryPlayerDodge(pc);
			if (cfg.logDiagnostics) {
				logger::info("Dodge at touchdown: key {:.2f} s before landing (air {:.2f} s), roll started {} (SkyParkour landing roll {})",
					before, airTime, ok, spRoll);
			}
		}
	}

	namespace
	{
		std::vector<RE::FormID> g_drawing, g_drawingNow;
		float g_scanPreloadsAt{};

		RE::Actor* PlayerSwingTarget(RE::PlayerCharacter* pc)
		{
			auto* lists = RE::ProcessLists::GetSingleton();
			if (!lists) return nullptr;
			const auto from = pc->GetPosition();
			const float yaw = pc->GetAngleZ();
			const float fx = std::sin(yaw), fy = std::cos(yaw);
			RE::Actor* best = nullptr;
			float bestDist = 260.0f;
			for (auto& h : lists->highActorHandles) {
				auto ptr = h.get();
				auto* a = ptr.get();
				if (!a || a == pc) continue;
				const auto to = a->GetPosition();
				const float dx = to.x - from.x, dy = to.y - from.y;
				const float dist = std::hypot(dx, dy);
				if (dist >= bestDist || dist < 1.0f || std::abs(to.z - from.z) > 150.0f) continue;
				if ((dx * fx + dy * fy) / dist < 0.64f || a->IsDead() || !a->Is3DLoaded() || !a->IsHostileToActor(pc)) continue;
				best = a;
				bestDist = dist;
			}
			return best;
		}

		void ScanSwingStarts()
		{
			const auto& cfg = GetConfig();
			auto* pc = RE::PlayerCharacter::GetSingleton();
			auto* lists = RE::ProcessLists::GetSingleton();
			if (!cfg.enabled || !cfg.dodgeEnabled || !cfg.npcDodgeEnabled || !pc || !lists) {
				g_drawing.clear();
				g_scanPreloadsAt = 0.0f;
				return;
			}

			g_drawingNow.clear();
			const bool preload = cfg.poseEngine && g_simClock >= g_scanPreloadsAt;
			if (preload) g_scanPreloadsAt = g_simClock + 0.2f;
			auto visit = [&](RE::Actor* a) {
				auto* st = a ? a->AsActorState() : nullptr;
				if (!st) return;
				const bool draw = st->GetAttackState() == RE::ATTACK_STATE_ENUM::kDraw;
				if ((!draw && !preload) || a->IsDead() || (a != pc && !a->Is3DLoaded())) return;

				if (preload && a != pc && a->IsInCombat()) {
					RE::BSAnimationGraphManagerPtr manager;
					if (a->GetAnimationGraphManager(manager) && manager) {
						for (const auto& graph : manager->graphs) {
							if (graph) ClipReplacer::ScheduleCustomClipPreload(*graph);
						}
					}
				}
				if (!draw) return;
				g_drawingNow.push_back(a->GetFormID());
				if (std::ranges::find(g_drawing, a->GetFormID()) != g_drawing.end()) return;
				RE::Actor* target = nullptr;
				if (a->IsPlayerRef()) {
					target = PlayerSwingTarget(pc);
				} else {
					auto t = a->GetActorRuntimeData().currentCombatTarget.get();
					target = t.get();
					if (target && target->IsPlayerRef()) target = nullptr;

					if (target && a->GetPosition().GetDistance(target->GetPosition()) > 320.0f) target = nullptr;
				}
				if (cfg.logDiagnostics) {
					static int s_left = 60;
					if (s_left > 0) {
						--s_left;
						logger::info("Attack wind-up: {} ({:08X}) -> {}", a->GetName(), a->GetFormID(), target ? target->GetName() : "no target in reach");
					}
				}
				if (target && target != a) NotifyAttackIncomingOn(target, a);
			};
			visit(pc);
			for (auto& h : lists->highActorHandles) {
				auto ptr = h.get();
				if (auto* a = ptr.get(); a && a != pc) visit(a);
			}
			g_drawing.swap(g_drawingNow);
		}
	}

	void Update(float dt)
	{
		g_simClock += dt;
		const auto& cfg = GetConfig();
		if (cfg.enabled && PackOrder::OthersFirst()) WatchOtherDodge(RE::PlayerCharacter::GetSingleton());
		static std::chrono::steady_clock::time_point s_sneakSeen{};
		static int s_silent = 0;
		s_silent = s_sneakSeen == g_sneakSeenAt ? s_silent + 1 : 0;
		s_sneakSeen = g_sneakSeenAt;
		if ((g_sneakPending || g_dodgePress || g_sneakKeyDown.load()) && s_silent >= 3 && std::chrono::steady_clock::now() - s_sneakSeen > std::chrono::milliseconds(250)) {
			if (cfg.logDiagnostics) logger::info("Sneak key: let go unseen, the press is over (undecided {})", g_sneakPending.has_value());
			g_sneakPending.reset();
			g_dodgePress.reset();
			g_pendingCrouched = false;
			g_sneakKeyDown.store(false);
		}
		UpdateLandingDodge(cfg);
		if (g_customDodgeRequest.exchange(false)) RunCustomDodge(cfg);
		UpdateCustomAirDodge(cfg);
		ScanSwingStarts();

		if (g_slideSneakRetry > 0.0f) {
			g_slideSneakRetry -= dt;
			g_slideSneakNextTry -= dt;
			auto* pc = RE::PlayerCharacter::GetSingleton();
			auto* st = pc ? pc->AsActorState() : nullptr;
			if (!st) {
				g_slideSneakRetry = 0.0f;
			} else if (st->IsSneaking()) {
				if (cfg.logDiagnostics) logger::info("Crouch slide: sneaking after {} toggle(s)", g_slideSneakTries);
				g_slideSneakRetry = 0.0f;
			} else if (g_slideSneakNextTry <= 0.0f) {
				if (st->IsSprinting()) Movement::BlockSprintUntilRelease(pc);
				if (g_slideSneakTries < 6) {
					auto* us = RE::UserEvents::GetSingleton();
					auto* map = RE::ControlMap::GetSingleton();
					const auto key = map && us ? map->GetMappedKey(us->sneak, RE::INPUT_DEVICE::kKeyboard) : 0xFFu;
					SendSneakToggle(RE::INPUT_DEVICE::kKeyboard, key != 0xFFu ? key : 0x1Du, nullptr);
					++g_slideSneakTries;
				}
				g_slideSneakNextTry = 0.10f;
			}
			if (g_slideSneakRetry <= 0.0f && st && !st->IsSneaking() && cfg.logDiagnostics) {
				logger::warn("Crouch slide: still not sneaking after {} toggle(s) (sprinting={})", g_slideSneakTries, st->IsSprinting());
			}
		}

		if (g_afterDodge.watching) {
			auto& a = g_afterDodge;
			auto* pc = RE::PlayerCharacter::GetSingleton();
			const bool air = pc && Offsets::InMidair(pc);
			if (air) {
				if (a.airFrames++ == 0) a.airFrom = a.t;
				a.airTo = a.t + dt;
			}
			if (pc) {
				bool jump = false;
				if (pc->GetGraphVariableBool("bInJumpState", jump) && jump) a.jumpState = true;
				a.minZ = std::min(a.minZ, pc->GetPosition().z - a.endZ);
				a.maxZ = std::max(a.maxZ, pc->GetPosition().z - a.endZ);
			}
			a.t += dt;
			if (a.t >= 0.8f || !pc) {
				a.watching = false;
				if (cfg.logDiagnostics) {
					if (a.airFrames > 0) {
						logger::info("After the dodge: in the air {} frames, from +{:.2f} to +{:.2f} s; height {:+.1f} to {:+.1f}; jump state {}",
							a.airFrames, a.airFrom, a.airTo, a.minZ, a.maxZ, a.jumpState);
					} else {
						logger::info("After the dodge: on the ground for 0.8 s; height {:+.1f} to {:+.1f}; jump state {}", a.minZ, a.maxZ, a.jumpState);
					}
				}
			}
		}

		PlayerStep::Tick(RE::PlayerCharacter::GetSingleton(), dt);
		SneakRoll::Tick(RE::PlayerCharacter::GetSingleton(), dt);
		std::vector<std::pair<RE::FormID, ActiveDodge>> snapshot;
		{
			std::unique_lock lk(g_dodgeMutex);
			for (auto it = g_dodges.begin(); it != g_dodges.end();) {
				auto& d = it->second;
				if (d.isStep && !d.cut && d.elapsed < d.duration) d.duration = PlayerStep::Duration();
				if (d.isSneakRoll && !d.cut && d.elapsed < d.duration) d.duration = SneakRoll::Duration();
				const bool wasActive = d.elapsed < d.duration;
				if (wasActive && d.generation && !d.cut && g_poseWatch.Failed(d.generation, d.missedPose)) {
					if (d.isStep) PlayerStep::Reset();
					d.duration = d.elapsed;
					d.iFrameEnd = 0.0f;
				}
				if (wasActive) {
					if (auto* pc = RE::PlayerCharacter::GetSingleton(); pc && pc->GetFormID() == it->first && Offsets::InMidair(pc)) {
						if (d.airFrames++ == 0) d.firstAir = d.elapsed;
					}
				}
				d.elapsed += dt;
				if (d.isSneakRoll && !d.cut && d.elapsed < d.duration) d.iFrameEnd = cfg.rollIFrames + SneakRoll::Behind();
				if (d.isSneakRoll && !d.cut && SneakRoll::SoundNow()) PlayDodgeSound(RE::PlayerCharacter::GetSingleton(), 0.5f);
				if (wasActive && d.dist030 < 0.0f && d.elapsed >= 0.30f) {
					if (auto* pc = RE::PlayerCharacter::GetSingleton(); pc && pc->GetFormID() == it->first) {
						const auto moved = pc->GetPosition() - d.startPosition;
						d.dist030 = std::hypot(moved.x, moved.y);
					}
				}
				if (wasActive && d.elapsed >= d.duration) {
					if (auto* pc = RE::PlayerCharacter::GetSingleton(); pc && pc->GetFormID() == it->first) {
						g_afterDodge = AfterDodge{};
						g_afterDodge.watching = true;
						g_afterDodge.endZ = pc->GetPosition().z;
						if (cfg.logDiagnostics) {
							auto distance = pc->GetPosition() - d.startPosition;
							if (d.blendOutStart >= 0.0f) {
							const float toUnits = 1.0f / std::max(1e-4f, RE::bhkWorld::GetWorldScale());
							logger::info("Dodge blend-out: from {:.2f} s; the game's own speed went {:.0f} -> {:.0f} u/s in it",
								d.blendOutStart, g_blendGameSpeedFirst.load() * toUnits, g_blendGameSpeedLast.load() * toUnits);
						}
						logger::info("Player dodge ended: {:.1f} horizontal units, {:.2f}s{}; first 0.30 s {:.0f} units, {}; height {:+.1f}; in the air {} frames{}",
								std::hypot(distance.x, distance.y), d.elapsed,
								d.graphDriven ? (d.rollStopSeen ? ", RollStop seen" : ", RollStop missed (timeout)") : "",
								d.dist030, d.fromLanding ? "started at landing" : "started on the ground", distance.z,
								d.airFrames, d.airFrames > 0 ? fmt::format(" (first at {:.2f} s)", d.firstAir) : std::string{});
						}
					}
					if (d.isSlide && cfg.logDiagnostics) {
						if (auto* pcE = RE::PlayerCharacter::GetSingleton(); pcE && pcE->GetFormID() == it->first && pcE->AsActorState()) {
							logger::info("Crouch slide ended: sneaking={} sprinting={}", pcE->AsActorState()->IsSneaking(), pcE->AsActorState()->IsSprinting());
						}
					}
					if (d.isSneakRoll && cfg.logDiagnostics) {
						auto* pcE = RE::PlayerCharacter::GetSingleton();
						logger::info("Sneak roll ended: sneaking={}, the game's own speed {:.0f} u/s", pcE && pcE->AsActorState() && pcE->AsActorState()->IsSneaking(), BlendGameSpeed());
					}
					PoseEngine::ActorPoseRequest clearReq{};
					if (PoseEngine::TryGetSnapshot(it->first, clearReq)) {
						clearReq.dodgeActive = false;
						PoseEngine::UpdateActorSnapshot(clearReq);
					}
					if (d.isStep || d.isSneakRoll) {
					} else if (!d.useRoll) {
						PoseEngine::RequestGraphCrossFade(it->first, 0.18f);
					} else if (!d.graphDriven) {
						PoseEngine::RequestGraphCrossFade(it->first, 0.28f);
					}
				}
				if (d.elapsed >= d.duration && g_simClock >= d.cooldownEnd) {
					it = g_dodges.erase(it);
					continue;
				}
				if (d.elapsed < d.duration) {
					snapshot.emplace_back(it->first, d);
				}
				++it;
			}
		}

		std::vector<DodgePhysicsEntry> nextPhysics;
		for (auto& [fid, d] : snapshot) {
			if (d.graphDriven) continue;
			auto* form = RE::TESForm::LookupByID(fid);
			auto* actor = form ? form->As<RE::Actor>() : nullptr;
			if (!actor || !BodyFreeForDodge(actor)) {
				if (d.isStep) PlayerStep::Abort();
				if (d.isSneakRoll) SneakRoll::Abort();
				{
					std::unique_lock lk(g_dodgeMutex);
					if (auto e = g_dodges.find(fid); e != g_dodges.end()) e->second.elapsed = e->second.duration;
				}
				PoseEngine::ActorPoseRequest clr{};
				if (PoseEngine::TryGetSnapshot(fid, clr)) {
					clr.dodgeActive = false;
					PoseEngine::UpdateActorSnapshot(clr);
				}
				continue;
			}

			bool hasMoveInput = false;
			if (actor->IsPlayerRef() && !d.isStep && !d.isSneakRoll) {
				float ix = 0.0f, iy = 0.0f;
				DualMounted::GetRawMoveInput(ix, iy);
				if (std::hypot(ix, iy) > 0.22f) {
					hasMoveInput = true;
					const float yaw = GetPlayerCameraYaw(RE::PlayerCharacter::GetSingleton());
					const float wx = std::sin(yaw) * iy + std::cos(yaw) * ix;
					const float wy = std::cos(yaw) * iy - std::sin(yaw) * ix;
					const float wl = std::max(0.01f, std::sqrt(wx * wx + wy * wy));
					d.worldDirX = d.worldDirX * (1.0f - dt * 4.5f) + (wx / wl) * (dt * 4.5f);
					d.worldDirY = d.worldDirY * (1.0f - dt * 4.5f) + (wy / wl) * (dt * 4.5f);
					const float dl = std::max(0.01f, std::hypot(d.worldDirX, d.worldDirY));
					d.worldDirX /= dl;
					d.worldDirY /= dl;
					std::unique_lock lk(g_dodgeMutex);
					if (auto it = g_dodges.find(fid); it != g_dodges.end()) {
						it->second.worldDirX = d.worldDirX;
						it->second.worldDirY = d.worldDirY;
					}
				}
			}

			if (auto* ctrl = d.isStep ? actor->GetCharController() : nullptr) {
				float vx = 0.0f, vy = 0.0f, share = -1.0f;
				PlayerStep::Velocity(vx, vy, share);
				const float ws = RE::bhkWorld::GetWorldScale();
				nextPhysics.push_back({ ctrl, vx * ws, vy * ws, share, -1.0f });
			} else if (ctrl = actor->GetCharController(); ctrl && d.isSneakRoll) {
				float vx = 0.0f, vy = 0.0f, share = -1.0f, exitSpeed = -1.0f;
				SneakRoll::Velocity(vx, vy, share, exitSpeed);
				const float ws = RE::bhkWorld::GetWorldScale();
				nextPhysics.push_back({ ctrl, vx * ws, vy * ws, share, exitSpeed >= 0.0f ? exitSpeed * ws : -1.0f });
			} else if (ctrl) {
				float speed = 380.0f;
				float gameBlend = -1.0f;
				float exitSpeed = -1.0f;
				if (d.isSlide) {
					constexpr float kSlideOut = 0.30f;
					const float outStart = std::max(0.10f, d.duration - kSlideOut);
					speed = cfg.crouchSlideSpeed;

					if (const float decStart = std::max(0.10f, outStart - 0.35f); d.elapsed > decStart) {
						float u = std::clamp((d.elapsed - decStart) / std::max(0.05f, outStart - decStart), 0.0f, 1.0f);
						u = u * u * (3.0f - 2.0f * u);
						speed *= 1.0f - 0.45f * u;
					}

					const bool keyNow = g_slideKeyDown.load() || g_sneakKeyDown.load();
					if (d.elapsed >= 0.25f && keyNow && g_slideSneakIfHeld && !g_slideHeldLong) {
						g_slideHeldLong = true;
						if (auto* pcS = actor->As<RE::PlayerCharacter>()) Movement::BlockSprintUntilRelease(pcS);
						g_slideSneakRetry = 1.0f;
						g_slideSneakNextTry = 0.0f;
						g_slideSneakTries = 0;
						if (cfg.logDiagnostics) logger::info("Crouch slide: Sneak held at {:.2f} s -> sprint stopped, sneak asked for", d.elapsed);
					}
					if (d.elapsed >= outStart) {
						if (d.blendOutStart < 0.0f) {
							d.blendOutStart = d.elapsed;
							g_blendGameSpeedFirst.store(-1.0f);
							g_blendGameSpeedLast.store(-1.0f);
							{
								std::unique_lock lk(g_dodgeMutex);
								if (auto it = g_dodges.find(fid); it != g_dodges.end()) it->second.blendOutStart = d.elapsed;
							}

							const bool held = g_slideSneakIfHeld && (g_slideHeldLong || keyNow);
							d.toSneak = held || cfg.crouchSlideSneak >= 2 || (actor->AsActorState() && actor->AsActorState()->IsSneaking());
							{
								std::unique_lock lk(g_dodgeMutex);
								if (auto it = g_dodges.find(fid); it != g_dodges.end()) it->second.toSneak = d.toSneak;
							}
							if (held && g_slideSneakRetry <= 0.0f && !(actor->AsActorState() && actor->AsActorState()->IsSneaking())) {
								if (auto* pcS = actor->As<RE::PlayerCharacter>()) Movement::BlockSprintUntilRelease(pcS);
								g_slideSneakRetry = 0.6f;
								g_slideSneakNextTry = 0.0f;
								g_slideSneakTries = 0;
							}
							if (cfg.logDiagnostics && cfg.crouchSlideSneak == 1) {
								logger::info("Crouch slide: blend-out at {:.2f} s, Sneak {} (key down now {}, held past 0.25 s {}) -> {}", d.elapsed,
									held ? "held" : "released", keyNow, g_slideHeldLong, held ? "sneak" : "moving");
							}
							g_slideKey.reset();
							g_slideSneakIfHeld.reset();
						}
						const float u = std::clamp((d.elapsed - outStart) / kSlideOut, 0.0f, 1.0f);
						gameBlend = u * u * (3.0f - 2.0f * u);

						if (actor->IsPlayerRef()) {
							auto* avo = actor->AsActorValueOwner();
							const float sm = avo ? std::clamp(avo->GetActorValue(RE::ActorValue::kSpeedMult) / 100.0f, 0.3f, 3.0f) : 1.0f;
							const bool toSneak = g_slideSneakRetry > 0.0f || cfg.crouchSlideSneak >= 2 ||
								(actor->AsActorState() && actor->AsActorState()->IsSneaking());
							const float gaitSpeed = !hasMoveInput ? 0.0f : toSneak ? 160.0f : Movement::IsSprintHeld() ? 500.0f : 370.0f;
							exitSpeed = gaitSpeed * sm * RE::bhkWorld::GetWorldScale();
						}
					}

					if (cfg.crouchSlideDust && actor->IsPlayerRef() && d.airFrames == 0 && d.elapsed > 0.12f && d.elapsed < outStart + 0.05f) {
						static float s_dustAcc = 0.0f;
						static std::minstd_rand s_rng{ 12345u };
						s_dustAcc += dt;
						if (s_dustAcc >= 0.08f) {
							s_dustAcc = 0.0f;
							auto* cell = actor->GetParentCell();
							const bool swimming = actor->AsActorState() && actor->AsActorState()->IsSwimming();
							if (cell && cell->IsAttached() && !swimming) {
								std::uniform_real_distribution<float> jitter(-6.0f, 6.0f), scale(0.8f, 1.1f);
								RE::NiPoint3 at = actor->GetPosition();
								at.x += jitter(s_rng) - d.worldDirX * 10.0f;
								at.y += jitter(s_rng) - d.worldDirY * 10.0f;
								at.z += 2.0f;
								RE::BSTempEffectParticle::Spawn(cell, 3.0f, "Effects\\ImpactEffects\\ImpactArrowDust01.nif",
									RE::NiPoint3{ 0.0f, 0.0f, 1.0f }, at, scale(s_rng), 7, nullptr);
							}
						}
					}
					if (d.airFrames > 8) {
						std::unique_lock lk(g_dodgeMutex);
						if (auto it = g_dodges.find(fid); it != g_dodges.end() && it->second.elapsed < it->second.duration) {
							it->second.duration = it->second.elapsed + 0.001f;
						}
					}
				} else if (d.useRoll) {
					static constexpr float kRollLocalStart[8] = {
						0.150f, 0.175f, 0.150f, 0.175f, 0.140f, 0.175f, 0.150f, 0.175f
					};
					constexpr float kRollStopLocal = 0.866667f;
					constexpr float kExitBlendDur = 0.120f;

					const float rollEl = d.elapsed - d.windup;
					const float rollDurP = d.duration - d.windup;
					const float activeDur = std::max(0.10f, rollDurP - kExitBlendDur);
					const float launch = kRollLocalStart[d.dir8 % 8];
					const float playbackRate = (kRollStopLocal - launch) / activeDur;
					float animWorldSpeed = 0.0f;
					if (rollEl < 0.0f) {
						const float u = std::clamp(d.elapsed / std::max(0.01f, d.windup), 0.0f, 1.0f);
						animWorldSpeed = std::lerp(60.0f, SampleRollAnimSpeed(launch) * playbackRate, u * u);
					} else {
						animWorldSpeed = SampleRollAnimSpeed(launch + rollEl * playbackRate) * playbackRate;
					}

					const float moveExit = rollDurP * (0.56f / 0.87f);
					const float blendDur = rollDurP * (0.30f / 0.87f);
					if (d.blendOutStart < 0.0f && hasMoveInput && actor->IsPlayerRef() && !Offsets::InMidair(actor) &&
						rollEl >= moveExit && rollEl < activeDur) {
						d.blendOutStart = d.elapsed;
						g_blendGameSpeedFirst.store(-1.0f);
						g_blendGameSpeedLast.store(-1.0f);
						std::unique_lock lk(g_dodgeMutex);
						if (auto it = g_dodges.find(fid); it != g_dodges.end()) it->second.blendOutStart = d.elapsed;
					}
					if (d.blendOutStart >= 0.0f) {
						const float u = std::clamp((d.elapsed - d.blendOutStart) / blendDur, 0.0f, 1.0f);
						gameBlend = u * u * (3.0f - 2.0f * u);
						speed = animWorldSpeed;
					} else if (rollEl >= activeDur) {
						const bool sprinting = actor->AsActorState() && actor->AsActorState()->IsSprinting();
						const bool running = !actor->AsActorState() || actor->AsActorState()->actorState1.running != 0 || sprinting;
						const float targetExitSpeed = hasMoveInput
							? (sprinting ? 450.0f : (running ? 320.0f : 135.0f))
							: std::min(cfg.dodgeRollFlowCarrySpeed, 85.0f);
						const float u = std::clamp((rollEl - activeDur) / kExitBlendDur, 0.0f, 1.0f);
						const float s = u * u * (3.0f - 2.0f * u);
						speed = std::lerp(animWorldSpeed, targetExitSpeed, s);
					} else {
						speed = animWorldSpeed;
					}
				} else if (!actor->IsPlayerRef()) {
					auto smooth = [](float u) { u = std::clamp(u, 0.0f, 1.0f); return u * u * (3.0f - 2.0f * u); };
					const float in = smooth(d.elapsed / 0.15f);
					const float out = 1.0f - smooth((d.elapsed - 0.30f) / std::max(0.05f, d.duration - 0.30f));
					speed = 290.0f * in * out;
				}
				if (cfg.logDiagnostics && !actor->IsPlayerRef()) {
					static std::unordered_map<RE::FormID, RE::NiPoint3> s_last;
					static int s_left = 90;
					const auto pos = actor->GetPosition();
					auto [it, fresh] = s_last.try_emplace(fid, pos);
					const float moved = fresh || dt <= 0.0f ? 0.0f : std::hypot(pos.x - it->second.x, pos.y - it->second.y) / dt;
					it->second = pos;
					if (s_left > 0) {
						--s_left;
						logger::info("NPC dodge frame: {:08X} t={:.3f} dt={:.4f} cmd {:.0f} u/s moved {:.0f} u/s, {:.0f} units from start",
							fid, d.elapsed, dt, speed, moved, std::hypot(pos.x - d.startPosition.x, pos.y - d.startPosition.y));
					}
					if (d.elapsed + dt >= d.duration) s_last.erase(fid);
				}
				const float havokSpeed = speed * RE::bhkWorld::GetWorldScale();
				const float hvx = d.worldDirX * havokSpeed;
				const float hvy = d.worldDirY * havokSpeed;
				nextPhysics.push_back({ ctrl, hvx, hvy, gameBlend, exitSpeed });
			}

			PoseEngine::ActorPoseRequest req{};
			PoseEngine::TryGetSnapshot(fid, req);
			req.formID = fid;
			req.isPlayer = actor->IsPlayerRef();
			req.dodgeActive = true;
			req.dodgeGeneration = d.generation;
			req.dodgeUseRoll = d.useRoll;
			req.dodgePackClip = d.packClip;
			req.dodgeDir8 = d.dir8;
			req.dodgeElapsed = d.elapsed;
			req.dodgeDuration = d.duration;
			req.dodgeIsSlide = d.isSlide;
			req.dodgeIsStep = d.isStep;
			req.dodgeFromSneak = d.isSneakRoll;
			req.dodgeToSneak = d.isSlide && d.toSneak;
			req.dodgeBlendOutStart = d.blendOutStart;
			req.dodgeBlendOutDur = (d.duration - d.windup) * (0.30f / 0.87f);
			req.dodgeWindup = d.windup;
			req.dodgeIFrameEnd = d.iFrameEnd;
			PoseEngine::UpdateActorSnapshot(req);
		}
		{
			std::unique_lock lk(g_physMutex);
			g_physVelocities = std::move(nextPhysics);
		}
	}

	void ResetState()
	{
		g_poseWatch.ticket.store(0, std::memory_order_relaxed);
		PlayerStep::Reset();
		SneakRoll::Reset();
		{
			std::unique_lock lk(g_physMutex);
			g_physVelocities.clear();
		}
		std::unique_lock lk(g_dodgeMutex);
		for (const auto& entry : g_dodges) {
			PoseEngine::ActorPoseRequest req{};
			if (!PoseEngine::TryGetSnapshot(entry.first, req)) continue;
			req.dodgeActive = false;
			PoseEngine::UpdateActorSnapshot(req);
		}
		g_dodges.clear();
		g_dodgePress.reset();
		g_sneakPending.reset();
		g_pendingCrouched = false;
		g_airDodgePress.reset();
		g_customAirDodgeClock = -1.0f;
		g_customDodgeRequest.store(false);
		g_slideSneakRetry = 0.0f;
		g_slideSneakIfHeld.reset();
		g_slideKey.reset();
		g_slideKeyDown.store(false);
		g_slideHeldLong = false;
		g_afterDodge = {};
		g_simClock = 0.0f;
		g_drawing.clear();
		g_scanPreloadsAt = 0.0f;
		g_otherDodgeSince = -1.0f;
	}

	void OnGamePaused()
	{
		g_sneakPending.reset();
		g_pendingCrouched = false;
	}
}
