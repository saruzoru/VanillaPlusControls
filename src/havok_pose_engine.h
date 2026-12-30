// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

namespace VPC::PoseEngine
{
	struct ActorPoseRequest
	{
		RE::FormID formID{ 0 };
		bool isPlayer{ false };
		bool isInAir{ false };
		bool isJumping{ false };
		bool isFalling{ false };
		bool isMoving{ false };
		bool isSprinting{ false };
		bool isBlocking{ false };
		bool isAttacking{ false };
		enum class MeleePhase : std::uint8_t { off, ready, draw, swing, hold };
		MeleePhase meleePhase{ MeleePhase::off };
		std::chrono::steady_clock::time_point poseTime{};
		std::uint64_t gripChange{};
		bool gripReady{}, gripRun{};
		bool gripInLeft{}, gripWait{}, gripSprint{};
		RE::FormID meleeWeapon{};
		std::uint64_t chainSwing{};
		float chainBlend{};
		bool chainStance{};
		bool firstView{}, trackFeet{};
		RE::NiPoint3 groundPosition{};
		float groundHeading{}, groundScale{ 1.0f };
		bool bowAim{ false };
		bool bowOver{ false };
		bool guardHeld{ false };
		bool isMounted{ false };
		bool isSwimming{ false };
		bool isWeaponDrawn{ false };
		bool weaponOut{ false };
		std::uint8_t weaponState{ 0 };
		bool hasRightWeapon{ false };
		std::int8_t rightHandType{ 0 };
		std::int8_t leftHandType{ 0 };
		float submergeLevel{ 0.0f };
		std::uint32_t stateEpoch{ 1 };

		bool dodgeActive{ false };
		bool dodgeUseRoll{ true };
		std::uint32_t dodgeGeneration{ 0 };
		const char* dodgePackClip{ nullptr };
		std::uint8_t dodgeDir8{ 0 };
		float dodgeElapsed{ 0.0f };
		float dodgeDuration{ 0.87f };
		float dodgeWindup{ 0.0f };
		bool dodgeIsSlide{ false };
		bool dodgeIsStep{ false };
		bool dodgeFromSneak{ false };
		bool dodgeToSneak{ false };
		float dodgeBlendOutStart{ -1.0f };
		float dodgeBlendOutDur{ 0.30f };
		float dodgeIFrameEnd{ 0.40f };

		bool airborneCombatActive{ false };

		float swimClock{ 0.0f };

		std::uint8_t castHands{ 0 };
		bool castDual{ false };
		float castArmWeight[2]{};
		float castAim{ 0.0f };
		float castAside{ 0.0f };
		bool castLook{ false };
		bool castHeadFree{ true };
		bool castShows{ false };
		bool castMoves{ false };
		bool castTurns{ false };
		bool castQuick{ false };
		float castGraphPitch{ 0.0f };
		float timeInAir{ 0.0f };
		float timeSinceLand{ 10.0f };
		float airPoseWeight{ 0.0f };
		float airPoseTime{ 0.0f };

		float calmArmWeight{ 0.0f };
		float shieldArmWeight{ 0.0f };
		float leftSpellGuardWeight{ 0.0f };
		float steadyAirWeight{ 0.0f };
		float jumpTorsoWeight{ 0.0f };
		float bowRunArmWeight{ 0.0f };
		bool poseBusy{ false };
		bool poseTaken{ false };
		bool rideFree{ false };
		bool jumpArmFists{ false };
		float airAttackLegWeight{ 0.0f };
		bool inJumpState{ false };
		float landReach{ 0.0f };
		float landImpact{ 1.0f };
		float landAge{ 10.0f };
		bool softLanding{ false };
		bool landStride{ false };
		bool landRunOn{ false };
		float landIn{ 0.0f };
		float landSink{ 0.0f };
		float landSlide{ 0.0f };
		bool landSlideRun{ false };
		bool landMoves{ false };
		bool landSprint{ false };
		bool landHold{ false };
		bool landWhole{ false };
		int landLosses{ 0 };
		float landSpeed{ 0.0f };
		std::uint32_t softLandToken{ 0 };
		float jumpUpperBlend{ 0.0f };
		float airAttackLegTime{ 0.0f };
		float jumpArmWeight{ 0.0f };
		float jumpArmTime{ 0.0f };
		const char* jumpTorsoClip{ nullptr };
		const char* jumpArmClipR{ nullptr };
		const char* jumpArmClipL{ nullptr };
		bool jumpArmTimedR{ false };
		bool jumpArmTimedL{ false };
		float swimLegWeight{ 0.0f };
		bool swimSwapWanted{ false };
		float swimGripWeight{ 0.0f };
		bool gripRight{ false };
		bool gripLeft{ false };
		bool gripBow{ false };
		bool swimWeaponVisible{ false };
		float swim1PWeight{ 0.0f };
		std::uint8_t swim1PSlot{ 0 };
		std::uint8_t swim1PPrevSlot{ 0 };
		float swim1PMix{ 1.0f };
		float swim1PClock{ 0.0f };
		float swimSprintTime{ -1.0f };
		bool drawnSprintOneSpell{ false };
		bool playableRace{ true };
		bool beastForm{ false };
		float hopPhase{ -1.0f };
		float hopWeight{ 0.0f };
		bool swimLook{ false };
		std::uint32_t swimFadeToken{ 0 };
		float swimFadeDuration{ 0.30f };
	};

	void Install();
	const char* DodgeClip(const ActorPoseRequest& request);
	void RequestGraphCrossFade(RE::FormID formID, float duration = 0.15f);

	bool WeaponBashIsOne();
	bool OwnBash();
	bool OtherDual();

	void RequestHoldRaise(RE::FormID formID, float duration);

	inline constexpr std::array<const char*, 8> kGuardBones{ "NPC R UpperArm [RUar]", "NPC R Forearm [RLar]", "NPC R Hand [RHnd]",
		"NPC L UpperArm [LUar]", "NPC L Forearm [LLar]", "NPC Spine [Spn0]", "NPC Spine1 [Spn1]", "NPC Spine2 [Spn2]" };

	std::int64_t SwingBackAt();
	float SwingTwist();
	bool GetRunCoverStride(float& phase, float& left, float& right);
	bool GetBashStride(float& phase, float& left, float& right);
	void NoteBashAsked();
	void NoteBashPressed();
	void NoteBashOver();
	bool BashAfterPress();
	std::uint32_t BashStrikes();
	float BashWindUpAge();
	bool BashRuns();
	bool BashWindsUp();
	bool ShieldChargeRuns();
	std::uint32_t BashStarts();
	bool GuardClipPose(std::array<std::array<float, 4>, 8>& out);

	void OnBlockedHit(RE::Actor* player, float strength, bool stagger, float side);

	struct BowLowerTimes
	{
		float string{ 0.0f };
		float arrow{ 0.0f };
		float length{ 0.0f };
		float drawnTo{ 0.0f };
	};
	BowLowerTimes StartBowLower(bool fullyDrawn, bool sneaking, bool mounted);

	float EndBowLower(bool redraw = false);

	void TrackBowString(const RE::BShkbAnimationGraph* third, const RE::BShkbAnimationGraph* first);
	void DropHoldRaise();
	void CancelHoldRaise(RE::FormID formID);

	void RequestHoldLower(float duration, bool upperOnly = false);
	bool HoldReleaseActive();
	void NoteMeleeSwing();
	void NoteMeleeStop();
	const void* HeavyReturnGraph(RE::FormID weapon);
	inline thread_local const void* heavyReturnGraph{};
	void ResetState();

	std::string DodgeBodyFault(RE::Actor* actor);

	bool DodgeClipsThere(RE::Actor* actor, int dir = -1, bool roll = true, std::string_view stepPath = {});
	void PublishMainThreadSnapshot(float dt);
	void UpdateActorSnapshot(const ActorPoseRequest& req);
	bool TryGetSnapshot(RE::FormID formID, ActorPoseRequest& out);

	float WaterAttackSpeed(float submergeLevel);
	float PlayerWaterAttackSpeed();

	bool PlayerSwimLook(bool a_engineSwimming);

	bool GetHoldSprintPhase(float& outPhase);

	bool GetLeftFistPowerClip(float& outTime, float& outSpeed, bool& outFirstPerson);

	bool GetLeftWeaponPowerClip(float& outTime, float& outSpeed, bool& outFirstPerson);

	bool RunCoverInStep();

	float SecondsSincePlayerLandClip();

	float PlayerLandDue();

	void RequestGroundPose();
	const float* LandPlan();

	bool LandClipTrackingActive();
}
