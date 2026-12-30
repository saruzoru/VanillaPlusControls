// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "pch.h"

#include "attack_compat.h"
#include "config.h"
#include "offsets.h"
#include "havok_clip_replacer.h"
#include "havok_pose_engine.h"
#include "hold_gate.h"
#include "movement_sprint_jump.h"
#include "tdm_builtin.h"
#include "dodge_sneak.h"
#include "afterimage.h"
#include "blocking_combat.h"
#include "dual_mounted.h"
#include "water_swimming.h"
#include "bow_graph_patch.h"
#include "custom_keys.h"
#include "beast_first_person.h"
#include "beast_hands.h"
#include "beast_attack.h"
#include "beast_combat.h"
#include "beast_jump.h"
#include "mounted_block.h"
#include "mounted_casting.h"
#include "mounted_first_person.h"
#include "mounted_left_swing.h"
#include "equip_trace.h"
#include "frame_cost.h"
#include "grip.h"
#include "landing_trace.h"
#include "pack_order.h"
#include "plain_jumps.h"
#include "inject/behavior_inject.h"

#include <cstdlib>

#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")

namespace
{
	void InitLogging()
	{
		auto dir = logger::log_directory();
		if (!dir) return;
		try {
			std::error_code ec;
			std::filesystem::create_directories(*dir, ec);
			const auto logFile = *dir / "VanillaPlusControls.log";
			auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(logFile.string(), true);
			auto log = std::make_shared<spdlog::logger>("global log"s, std::move(sink));
			log->set_level(spdlog::level::info);
			log->flush_on(spdlog::level::warn);
			spdlog::set_default_logger(std::move(log));
			spdlog::set_pattern("[%H:%M:%S.%e] [%l] %v"s);
		} catch (const std::exception&) {}
	}

	void __cdecl PurecallHandler()
	{
		logger::error("PURECALL encountered in process (logged by VanillaPlusControls PurecallGuard)");
	}

	using FnMainUpdate = void (*)();
	inline FnMainUpdate g_origMainUpdate{ nullptr };

	void RunFrame()
	{
		static bool reported = false;
		if (!reported) {
			reported = true;
			logger::info("VPC frame running via {}", g_origMainUpdate ? "MainUpdate" : "player update / SKSE task");
		}
		static auto lastTick = std::chrono::steady_clock::now();
		const auto now = std::chrono::steady_clock::now();
		float dt = std::chrono::duration<float>(now - lastTick).count();
		lastTick = now;
		VPC::FrameCost::OnFrame(std::clamp(dt, 0.0001f, 1.0f));
		dt = std::clamp(dt, 0.0001f, 0.1f);
		VPC::FrameCost::Scope fc(VPC::FrameCost::kMainFrame);

		auto* ui = RE::UI::GetSingleton();
		if (ui && ui->GameIsPaused()) {
			VPC::TDMBuiltin::ResetInputState();
			VPC::DualMounted::ResetHold();
			VPC::Water::ResetDepthInput();
			VPC::Movement::OnGamePaused();
			VPC::Dodge::OnGamePaused();
			VPC::BeastJump::ResetState();
			VPC::BeastAttack::ResetState();
			VPC::Grip::ResetKey();
			VPC::MountedCasting::OnGamePaused();
			VPC::MountedBlock::OnGamePaused();
			VPC::CustomKeys::LetGo();
			return;
		}
		static bool frozen = false;
		if (auto* main = RE::Main::GetSingleton(); main && main->GetRuntimeData().freezeTime) {
			VPC::CustomKeys::LetGo();
			VPC::Grip::ResetKey();
			frozen = true;
			return;
		}
		if (std::exchange(frozen, false)) VPC::DualMounted::AfterFreeze(RE::PlayerCharacter::GetSingleton());

		VPC::BeastJump::FrameBegins();
		VPC::Afterimage::Update(dt);
		VPC::BeastFirstPerson::UpdateView(dt);
		const VPC::Offsets::AirFrame airFrame;
		VPC::PlainJumps::UpdateGlide();
		VPC::CustomKeys::Update(RE::PlayerCharacter::GetSingleton());
		VPC::DualMounted::UpdateHold(dt);
		VPC::Grip::Update(dt);
		VPC::Movement::UpdateRunOnDraw(RE::PlayerCharacter::GetSingleton());
		if (!VPC::GetConfig().enabled) {
			VPC::Water::ResetDepthInput();
			VPC::MountedCasting::Stop();
			VPC::MountedBlock::Stop();
			VPC::BeastAttack::ResetState();
			VPC::Dodge::ResetState();
			return;
		}
		VPC::BowGraphPatch::Update();
		VPC::TDMBuiltin::Update(dt);
		VPC::Movement::Update(dt);
		VPC::Dodge::Update(dt);
		VPC::Blocking::Update(dt);
		VPC::DualMounted::Update();
		VPC::BeastFirstPerson::Update(dt);
		VPC::BeastHands::Update(dt);
		VPC::BeastAttack::Update(dt);
		VPC::BeastCombat::Update(dt);
		VPC::BeastJump::Update(dt);
		VPC::MountedFirstPerson::Update(dt);
		VPC::MountedLeftSwing::Update();
		VPC::MountedCasting::Update(dt);
		VPC::MountedBlock::Update(dt);
		VPC::Water::Update(dt);
		VPC::PoseEngine::PublishMainThreadSnapshot(dt);
		VPC::LandingTrace::Update(dt);
	}

	void OnMainUpdate()
	{
		g_origMainUpdate();
		RunFrame();
	}

	void QueueFallbackFrame()
	{
		static std::atomic_bool pending{ false };
		auto* tasks = SKSE::GetTaskInterface();
		if (!tasks || pending.exchange(true)) return;
		tasks->AddTask([] {
			RunFrame();
			pending.store(false);
		});
	}

	bool InstallMainUpdateHook()
	{
		auto& tramp = SKSE::GetTrampoline();
		REL::Relocation<std::uintptr_t> target{ VPC::Offsets::MainUpdate };
		REL::Relocation<std::uintptr_t> draw{ VPC::Offsets::MainDraw };
		const auto site = VPC::Offsets::FindNullsubCall(target.address(), draw.address());
		if (!site) {
			logger::warn("MainUpdate call could not be verified. Scheduling VPC frames from PlayerCharacter::Update");
			return false;
		}
		g_origMainUpdate = reinterpret_cast<FnMainUpdate>(tramp.write_call<5>(site, &OnMainUpdate));
		logger::info("Installed MainUpdate hook at {:X} (previous {:X})", site, reinterpret_cast<std::uintptr_t>(g_origMainUpdate));
		return true;
	}

	void OnSKSEMessage(SKSE::MessagingInterface::Message* msg)
	{
		if (!msg) return;
		switch (msg->type) {
		case SKSE::MessagingInterface::kPostLoad:
			VPC::DetectExternalMods();
			VPC::AttackCompat::Detect();
			VPC::ClipReplacer::Install();
			VPC::PoseEngine::Install();
			VPC::HoldGate::Install();
			VPC::Movement::Install();
			VPC::TDMBuiltin::Install();
			VPC::Dodge::Install();
			VPC::BeastFirstPerson::Install();
			VPC::Blocking::Install();
			VPC::MountedBlock::Install();
			VPC::DualMounted::Install();
			VPC::MountedFirstPerson::Install();
			VPC::Water::Install(InstallMainUpdateHook() ? nullptr : &QueueFallbackFrame);
			break;

		case SKSE::MessagingInterface::kPostPostLoad:
			VPC::TDMBuiltin::TryBindExternalTDM();
			VPC::MountedFirstPerson::OnPostPostLoad();
			VPC::InstallMenu();
			break;

		case SKSE::MessagingInterface::kInputLoaded:
			VPC::Inject::Install();
			VPC::TDMBuiltin::RegisterInput();
			VPC::Dodge::RegisterInput();
			VPC::DualMounted::RegisterInput();
			VPC::Water::RegisterInput();
			VPC::CustomKeys::RegisterInput();
			break;

		case SKSE::MessagingInterface::kDataLoaded:
			VPC::Inject::OnDataLoaded();
			VPC::AttackCompat::OnDataLoaded();
			VPC::PackOrder::OnDataLoaded();
			VPC::PackOrder::CheckLightClips();
			VPC::PlainJumps::OnDataLoaded();
			VPC::ApplyPowerAttackSettings();
			VPC::ApplyLeaningSettings();
			VPC::ApplyAutoAimSettings();
			VPC::SyncESPGlobals();
			VPC::ClipReplacer::OnDataLoaded();
			VPC::Blocking::OnDataLoaded();
			VPC::DualMounted::OnDataLoaded();
			VPC::Water::OnDataLoaded();
			VPC::TDMBuiltin::OnDataLoaded();
			VPC::Dodge::OnDataLoaded();
			VPC::Movement::OnDataLoaded();
			VPC::BeastFirstPerson::OnDataLoaded();
			VPC::BeastHands::OnDataLoaded();
			VPC::Grip::OnDataLoaded();
			VPC::EquipTrace::OnDataLoaded();
			VPC::MountedFirstPerson::OnDataLoaded();
			VPC::MountedCasting::Install();
			break;

		case SKSE::MessagingInterface::kPreLoadGame:
			VPC::CustomKeys::LetGo();
			VPC::Afterimage::Reset();
			VPC::BeastFirstPerson::OnGameLoaded();
			VPC::Water::OnGameLoaded();
			VPC::MountedCasting::ResetState();
			VPC::MountedBlock::ResetState();
			VPC::MountedFirstPerson::ResetState();
			VPC::Grip::OnPreLoadGame();
			break;

		case SKSE::MessagingInterface::kSaveGame:
			VPC::Grip::OnSaveGame();
			VPC::MountedCasting::Release();
			VPC::MountedBlock::Release();
			VPC::BeastFirstPerson::OnSaveGame();
			break;

		case SKSE::MessagingInterface::kPostLoadGame:
		case SKSE::MessagingInterface::kNewGame:
			VPC::BeastFirstPerson::OnGameStarted(msg->type == SKSE::MessagingInterface::kNewGame);
			VPC::Water::OnGameLoaded();
			VPC::Water::ResetDepthInput();
			VPC::Water::ResetWeaponState();
			VPC::DualMounted::ResetHold();
			VPC::DualMounted::OnDataLoaded();
			VPC::ApplyPowerAttackSettings();
			VPC::ApplyLeaningSettings();
			VPC::SyncESPGlobals();
			VPC::ClipReplacer::ResetState();
			VPC::TDMBuiltin::ResetInputState();
			VPC::PoseEngine::ResetState();
			VPC::Movement::ResetState();
			VPC::Dodge::ResetState();
			VPC::Blocking::ResetState();
			VPC::BeastFirstPerson::ResetState();
			VPC::BeastHands::ResetState();
			VPC::Grip::ResetState();
			VPC::BeastCombat::ResetState();
			VPC::BeastJump::ResetState();
			VPC::MountedCasting::ResetState();
			VPC::MountedBlock::ResetState();
			VPC::BeastAttack::ResetState();
			VPC::MountedFirstPerson::ResetState();
			break;
		}
	}
}

SKSEPluginInfo(
    .Version = {2, 3, 13, 0},
    .Name = "VanillaPlusControls",
    .Author = "Saruzoru",
    .StructCompatibility = SKSE::StructCompatibility::Independent,
    .RuntimeCompatibility = SKSE::VersionIndependence::AddressLibrary
);

SKSEPluginLoad(const SKSE::LoadInterface* skse)
{
	SKSE::Init(skse, false);
	InitLogging();
	::_set_purecall_handler(&PurecallHandler);

	logger::info("VanillaPlusControls 2.3.13 loading (CommonLibSSE-NG)");
	VPC::LoadConfig();
	if (VPC::GetConfig().logDiagnostics) spdlog::default_logger()->flush_on(spdlog::level::info);
	VPC::PackOrder::Latch();
	VPC::PlainJumps::Latch();
	VPC::PackOrder::Apply();

	SKSE::AllocTrampoline(1024 + 256);
	VPC::BeastFirstPerson::ResolveEarly();

	if (auto* msg = SKSE::GetMessagingInterface()) {
		msg->RegisterListener(&OnSKSEMessage);
	}
	return true;
}
