// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "pch.h"

#include "config.h"
#include "offsets.h"
#include "havok_clip_replacer.h"
#include "havok_pose_engine.h"
#include "movement_sprint_jump.h"
#include "tdm_builtin.h"
#include "dodge_sneak.h"
#include "afterimage.h"
#include "blocking_combat.h"
#include "dual_mounted.h"
#include "water_swimming.h"
#include "bow_graph_patch.h"
#include "beast_first_person.h"
#include "beast_hands.h"
#include "equip_trace.h"
#include "frame_cost.h"
#include "landing_trace.h"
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
		std::error_code ec;
		std::filesystem::create_directories(*dir, ec);
		const auto logFile = *dir / "VanillaPlusControls.log";
		auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(logFile.string(), true);
		auto log = std::make_shared<spdlog::logger>("global log"s, std::move(sink));
		log->set_level(spdlog::level::info);
		log->flush_on(spdlog::level::info);
		spdlog::set_default_logger(std::move(log));
		spdlog::set_pattern("[%H:%M:%S.%e] [%l] %v"s);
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
			return;
		}

		VPC::Afterimage::Update(dt);
		const VPC::Offsets::AirFrame airFrame;
		VPC::DualMounted::UpdateHold(dt);
		if (!VPC::GetConfig().enabled) {
			VPC::Water::ResetDepthInput();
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
			VPC::ClipReplacer::Install();
			VPC::PoseEngine::Install();
			VPC::Movement::Install();
			VPC::TDMBuiltin::Install();
			VPC::Dodge::Install();
			VPC::Blocking::Install();
			VPC::DualMounted::Install();
			VPC::Water::Install(InstallMainUpdateHook() ? nullptr : &QueueFallbackFrame);
			break;

		case SKSE::MessagingInterface::kPostPostLoad:
			VPC::TDMBuiltin::TryBindExternalTDM();
			VPC::InstallMenu();
			break;

		case SKSE::MessagingInterface::kInputLoaded:
			VPC::Inject::Install();
			VPC::TDMBuiltin::RegisterInput();
			VPC::Dodge::RegisterInput();
			VPC::DualMounted::RegisterInput();
			VPC::Water::RegisterInput();
			break;

		case SKSE::MessagingInterface::kDataLoaded:
			VPC::Inject::OnDataLoaded();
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
			VPC::BeastHands::OnDataLoaded();
			VPC::EquipTrace::OnDataLoaded();
			break;

		case SKSE::MessagingInterface::kPreLoadGame:
			VPC::Afterimage::Reset();
			VPC::Water::OnGameLoaded();
			break;

		case SKSE::MessagingInterface::kPostLoadGame:
		case SKSE::MessagingInterface::kNewGame:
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
			break;
		}
	}
}

SKSEPluginInfo(
    .Version = {1, 2, 12, 0},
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

	logger::info("VanillaPlusControls 1.2.12 loading (CommonLibSSE-NG)");
	VPC::LoadConfig();

	SKSE::AllocTrampoline(1024 + 64);

	if (auto* msg = SKSE::GetMessagingInterface()) {
		msg->RegisterListener(&OnSKSEMessage);
	}
	return true;
}
