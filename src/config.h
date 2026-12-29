// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once

#include "pch.h"

namespace VPC
{
	enum class BlockMode : std::int32_t
	{
		kOff = 0,
		kAlwaysBlock = 1,
		kBackwardsOnly = 2,
	};

	enum class DodgeStyle : std::int32_t
	{
		kRollAndStep = 0,
		kSidestep = 1,
		kRoll = 2,
		kMixed = 3,
	};

	enum class TDMMode : std::int32_t
	{
		kAuto = 0,
		kForceOff = 1,
	};

	struct Config
	{
		bool enabled{ true };
		bool logDiagnostics{ false };
		bool fastWerewolfTransform{ false };
		bool restoreHandsAfterBeastForm{ true };
		bool equipTrace{ false };

		std::int32_t tdmMode{ 0 };
		bool directionalMovement{ true };
		std::int32_t directionalSheathed{ 2 };
		std::int32_t directionalDrawn{ 2 };
		float meleeMagnetismAngle{ 60.0f };
		bool aimAssist{ true };
		bool faceCrosshairWhileBlocking{ true };
		bool faceCrosshairWhileAiming{ true };
		bool attackFollowCamera{ true };
		bool targetLockMarker{ true };
		float targetLockMarkerSize{ 0.8f };
		float targetLockMarkerOpacity{ 0.8f };
		bool targetLockAutoSwitch{ true };
		std::int32_t targetLockMarkerShape{ 0 };
		float runningRotationSpeedMult{ 1.30f };
		float sprintingRotationSpeedMult{ 1.50f };
		float attackStartRotationSpeedMult{ 3.0f };
		float attackMidRotationSpeedMult{ 3.0f };
		float attackEndRotationSpeedMult{ 3.0f };
		float attackTurnSmoothTime{ 0.12f };
		float attackBaseTurnDegPerSec{ 0.0f };
		float airRotationSpeedMult{ 0.25f };
		float swimmingRotationSpeedMult{ 0.70f };
		float dodgeUnlockedRotationSpeedMult{ 0.50f };
		bool overrideControllerDeadzone{ true };
		float controllerRadialDeadzone{ 0.24f };
		float controllerAxialDeadzone{ 0.12f };

		bool enableLeaning{ true };
		bool enableLeaningNPC{ true };
		float leanMultiplier1stPerson{ 0.25f };
		float leanMultiplier3rdPerson{ 0.25f };
		float cameraNoiseMult1stPerson{ 0.25f };
		float tdmMaxLeaningStrength{ 3.75f };

		bool targetLockEnabled{ true };
		std::int32_t targetLockKey{ 258 };
		bool targetLockUsePOVSwitchGamepad{ true };
		float targetLockPOVHoldDuration{ 0.25f };
		bool r3TapLocks{ true };

		bool chordPowerAttack{ true };
		bool dualWieldControls{ true };
		bool leftWeaponOnAttack{ true };
		bool attackSteering{ true };
		bool sneakAttackSteering{ true };
		bool landingFix{ true };
		bool fallLegs{ true };
		bool cameraMovement{ true };
		bool keepFirstPerson{ false };
		bool smoothTransitions{ true };
		bool smoothLightChains{ true };
		bool vampireLordFirstPerson{ true };
		bool werewolfFirstPerson{ true };
		bool beastHeadCamera{ false };
		bool beastFirstPersonDraw{ true };
		bool sosNPC{ true };

		bool customKeys{ false };
		std::int32_t keyDodge{ 0 };
		std::int32_t padDodge{ 0 };
		std::int32_t padLock{ 0 };
		std::int32_t keyTargetLeft{ 0 };
		std::int32_t keyTargetRight{ 0 };
		std::int32_t padTargetLeft{ 0 };
		std::int32_t padTargetRight{ 0 };
		std::int32_t keyZoomModifier{ 42 };
		std::int32_t keyBlock{ 0 }, padBlock{ 0 };
		std::int32_t keyPowerAttack{ 0 }, padPowerAttack{ 0 };
		std::int32_t keyBothAttack{ 0 }, padBothAttack{ 0 };
		std::int32_t keyGrip{ 0 }, padGrip{ 0 };
		std::int32_t keySlide{ 0 }, padSlide{ 0 };
		std::int32_t keySwimUp{ 0 }, padSwimUp{ 0 };
		std::int32_t keySwimDown{ 0 }, padSwimDown{ 0 };
		bool targetLockMouseSwitch{ true };
		std::int32_t targetLockMouseMode{ 1 };
		bool targetLockWheelReverse{ false };
		float targetLockMouseFlick{ 60.0f };
		bool targetLockUseRightThumbstick{ true };
		std::int32_t targetLockArrowAimType{ 1 };
		std::int32_t targetLockMissileAimType{ 1 };
		float targetLockDistance{ 2000.0f };

		bool dodgeEnabled{ true };
		std::int32_t playerDodgeStyle{ 2 };
		float sneakHoldTime{ 0.25f };
		bool dodgeSheathed{ true };
		bool sneakHoldSheathed{ true };
		bool dodgeSheathedProcedural{ true };
		bool dodgeUseGraph{ true };
		bool sneakRoll{ true };
		bool shoulderRolls{ true };
		std::int32_t sneakStyle{ 1 };
		std::int32_t otherDodge{ 1 };
		bool dodgeOnSprint{ true };
		float sprintTapTime{ 0.20f };
		float rollIFrames{ 0.40f };

		bool crouchSlide{ true };
		int crouchSlideSneak{ 1 };
		float crouchSlideSpeed{ 524.0f };
		float crouchSlideDuration{ 1.05f };
		bool crouchSlideDust{ true };
		float stepIFrames{ 0.25f };
		float rollStaminaCost{ 20.0f };
		float stepStaminaCost{ 10.0f };
		bool stepFaceEnemy{ true };
		bool dodgeAfterimage{ true };
		float dodgeAfterimageStrength{ 0.15f };
		float dodgeAfterimageGlow{ 0.0f };
		float dodgeAfterimageTint{ 0.0f };
		float dodgeAfterimageHue{ 210.0f };
		float dodgeAfterimageBlur{ 0.20f };
		float dodgeRollFlowCarrySpeed{ 100.0f };

		float rollWindupSpeed{ 1.4f };

		float dodgeLandingBuffer{ 0.30f };
		bool npcDodgePacks{ false };
		bool npcDodgeEnabled{ true };
		std::int32_t npcDodgeStyle{ 1 };
		std::int32_t npcDodgeWho{ 1 };
		std::int32_t npcDodgeMinLevel{ 15 };
		float npcDodgeCooldown{ 2.50f };
		float npcDodgeChance{ 0.35f };

		bool jumpOverhaulEnabled{ true };
		bool allowSprintJump{ true };
		bool jumpAttacks{ true };
		bool beastJumpAttacks{ true };
		bool beastJumpAnytime{ true };
		bool beastAirPose{ true };
		float bowRunArmSwing{ 0.4f };
		bool calmFreeArm{ true };
		float calmArmSwingKeep{ 0.30f };
		bool shieldArmInAir{ true };
		bool steadyAirTorso{ true };
		float fallTorsoCurl{ 0.6f };
		bool sprintJumpArms{ true };
		bool jumpSlideFix{ false };
		bool customJumpLanding{ false };
		bool earlyLedgeFall{ true };
		bool jumpAnimations{ true };
		std::int32_t maxAirJumps{ 1 };
		float jumpHeightMult{ 1.00f };
		float jumpInputBuffer{ 0.25f };

		bool classicSprinting{ true };
		bool sprintEndsWalk{ true };
		bool runOnDraw{ true };
		float sprintStaminaFloor{ 0.0f };
		bool blockSprint{ true };
		bool bowDrawCancel{ true };
		float bowCancelGrace{ 0.45f };
		bool bowLandingTurn{ true };
		bool bowDrawnSprint{ true };
		float sprintCameraEase{ 0.30f };
		bool staffPunchArm{ true };
		bool steadyTorchArm{ true };
		bool castArmAim{ true };
		float castArmAimStrength{ 100.0f };
		bool bowSprintNeedsRanger{ true };
		char bowSprintPerks[256]{ "Skyrim.esm|0x058F63" };
		float holdSprintJumpAirSpeedMult{ 1.22f };
		float sprintJumpAirSpeedMult{ 1.10f };
		bool exitSneakOnSprint{ true };
		bool drawnSprintAsSheathed{ true };
		bool fastGetUp{ true };
		bool npcFastGetUp{ true };
		bool slowerUphill{ true };
		float uphillSlowdownOOC{ 0.22f };
		float uphillSlowdownCombat{ 0.09f };

		float bowSprintLegTurn{ 37.5f };
		bool blockCancelRecovery{ true };
		float blockCancelBlend{ 0.14f };
		bool attackCancelWithBlock{ true };
		bool sheatheCancelsHold{ true };

		bool gripSwitch{ false };
		bool hideStanceSpellGlow{ true };
		float oneHandAttackBonus{ 5.0f };
		float twoHandAttackBonus{ 15.0f };
		bool staffMelee{ true };
		bool twoHandGrip{ false };
		float gripHoldTime{ 0.30f };
		float twoHandGripDamage{ 25.0f };
		float twoHandGripSpeed{ 0.80f };
		float staffMeleeDamage{ 14.0f };
		float staffMeleeSpeed{ 0.70f };
		bool rememberGrip{ true };
		bool sneakAttackMove{ true };
		bool attackMoveSlowdown{ true };
		float attackMoveSpeedReduction{ 50.0f };
		bool dualAttackMove{ true };
		bool bashMotion{ true };
		bool noStaminaOutsideCombat{ true };
		bool shieldOfStamina{ true };
		bool sosGuardBreak{ true };
		bool noBlockStun{ false };

		bool blockImpactRecoil{ true };
		float blockImpactFullDamage{ 0.40f };
		float blockImpactMinimum{ 0.35f };
		float blockImpactShieldMult{ 0.6f };
		bool noBlockGrunt{ true };
		bool shieldBlockClang{ true };
		bool blockImpactTorso{ true };
		float blockImpactJolt{ 1.0f };
		float blockImpactTorsoAngle{ 20.0f };
		bool blockImpactFreeze{ true };
		float blockImpactFreezeTime{ 0.12f };
		bool blockImpactShake{ true };
		float blockImpactShakeStrength{ 1.0f };
		bool blockImpactRumble{ true };
		float blockPushback{ 8.0f };
		bool blockedStaggerVanilla{ true };
		bool sosSingleStaminaCost{ true };
		float blockedStaggerTime{ -1.0f };
		bool sosNoRegenOnBlock{ true };
		float sosPCStaminaMult{ 1.00f };
		float sosNPCStaminaMult{ 1.00f };

		bool holdAttack{ true };
		bool packPowerAttacks{ true };
		float chordWindow{ 0.15f };
		bool packBlockStamina{ true };
		float holdBlendTime{ 0.30f };
		float holdRaiseTime{ 0.40f };
		bool holdStride{ true };
		bool holdRun{ false };
		float holdSprintTorsoSteady{ 1.0f };
		float holdSprintTurnMult{ 1.30f };
		bool holdRunSprint{ true };
		float holdRunSpeedMult{ 0.85f };
		float holdSprintSpeedMult{ 0.85f };
		float holdRunStaminaPerSec{ 1.5f };
		float holdSprintStaminaMult{ 1.25f };
		float initialPowerAttackDelay{ 0.15f };
		float powerChargeSpeed{ 1.3f };
		bool clawControls{ true };
		bool clawsInTurn{ true };
		bool dualWieldAddon{ true };
		std::int32_t dualWieldBlockMode{ 1 };
		std::int32_t unarmedBlockMode{ 1 };
		bool spellBlock{ true };
		bool dualBlockParry{ true };
		bool leftAttackCombo{ true };
		std::int32_t dualWieldButtons{ 2 };

		float dualWieldBlockDelay{ 0.20f };
		std::int32_t dualWieldAlternation{ 2 };

		bool femaleRunReplacer{ true };
		std::int32_t animationPackOrder{ 0 };

		bool mountedCasting{ true };
		bool mountedLeftHand{ true };
		bool mountedBlock{ true };
		float mountedAttackSpeedMult{ 1.35f };
		float mountedOneHandSpeed{ 0.865f };
		bool mountedFirstPerson{ true };
		bool mountedStartFirstPerson{ true };
		float mountedViewBob{ 35.0f };
		float mountedEyeForward{ 5.0f };
		float mountedLookLimit{ 90.0f };

		bool underwaterCombat{ true };
		bool noBowUnderwater{ false };
		bool noFireUnderwater{ false };
		bool sinkOrSwim{ true };
		bool svimexCombatSwitch{ true };
		bool autoCleanRaceSwimFlag{ true };
		float svimexEnterDelay{ 0.30f };
		float svimexExitDelay{ 0.50f };
		bool svimexDiveAssist{ true };
		float svimexDiveWindow{ 1.50f };
		bool swimDepthKeys{ true };
		bool svimexDirectDive{ true };
		bool swimJumpOut{ false };
		bool swimHop{ true };
		float swimHopHeight{ 48.0f };
		float swimHopTime{ 0.80f };
		float swimTiltDegrees{ 10.0f };
		float swimSprintAnimSpeed{ 0.80f };
		bool waterAttackSlow{ false };
		float waterAttackSpeedReduction{ 30.0f };
		bool waterAttackDamage{ false };
		float swimSprintLegSpeed{ 0.50f };
		bool firstPersonSwimArms{ true };
		bool drawnSwimAsSheathed{ true };

		bool clipReplacer{ true };
		bool poseEngine{ true };
		bool extendBoneLists{ true };
		bool injectBehaviors{ true };
	};

	struct ExternalMods
	{
		bool hasTDM{ false };
		bool hasOAR{ false };
		bool hasDAR{ false };
		bool hasSinkOrSwim{ false };
		bool hasSvimex{ false };
		bool hasMenuFramework{ false };
		bool hasSkyParkour{ false };
		bool hasOtherDodge{ false };

		bool UseBuiltinTDM() const noexcept;
		bool UseBuiltinClipReplacer() const noexcept { return !hasOAR && !hasDAR; }
		bool UseBuiltinSinkOrSwim() const noexcept;
	};

	Config& GetConfig() noexcept;
	ExternalMods& GetExternalMods() noexcept;

	void DetectExternalMods();
	void LoadConfig();
	bool SaveConfig();
	void ApplyPowerAttackSettings();
	void ApplyLeaningSettings();

	void ApplyAutoAimSettings();
	void SyncESPGlobals();
	void InstallMenu();
	void RecordInput(std::string_view action, std::string_view outcome, float heldMs = -1.0f, std::uint64_t swing = 0);
}
