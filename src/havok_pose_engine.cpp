// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "player_step.h"
#include "sneak_roll.h"
#include "staff_clear.h"
#include "human_body.h"
#include "havok_pose_engine.h"
#include "hold_clip.h"
#include "hold_gate.h"
#include "light_chain.h"
#include "dodge_sneak.h"

#include "air_jump.h"
#include "attack_compat.h"
#include "beast_first_person.h"
#include "blocking_combat.h"
#include "cast_aim_core.h"
#include "beast_attack.h"
#include "beast_combat.h"
#include "beast_jump.h"
#include "config.h"
#include "dual_mounted.h"
#include "havok_clip_replacer.h"
#include "havok_ctx_call.h"
#include "mounted_block.h"
#include "mounted_casting.h"
#include "mounted_guard_core.h"
#include "mounted_left_swing.h"
#include "mounted_left_swing_core.h"
#include "mounted_view_core.h"
#include "movement_sprint_jump.h"
#include "offsets.h"
#include "dodge_check.h"
#include "pack_order.h"
#include "plain_jumps.h"
#include "tdm_builtin.h"
#include "water_swimming.h"
#include "frame_cost.h"
#include "grip.h"
#include "elbow_core.h"

#include <cctype>
#include <cstring>

namespace VPC::PoseEngine
{
	namespace
	{
		std::shared_mutex g_snapMutex;

		std::shared_mutex g_mountedFastMutex;
		std::unordered_set<const RE::hkbClipGenerator*> g_mountedFastClips;
		std::unordered_map<const RE::hkbClipGenerator*, float> g_chargeElapsed;
		std::unordered_set<const RE::hkbClipGenerator*> g_chargeClips;
		struct ActiveAttack
		{
			bool swing{};
			int heavySlot{ -1 };
			const void* lightGraph{};
			bool forward{}, left{};
			std::chrono::steady_clock::time_point lightAt{};
			std::chrono::steady_clock::time_point releaseUntil{};
		};
		std::unordered_map<const RE::hkbClipGenerator*, ActiveAttack> g_attackClips;
		std::unordered_set<const RE::hkbClipGenerator*> g_swimSprintClips;

		struct SwimSwapState
		{
			ClipReplacer::SwimSlot slot{ ClipReplacer::SwimSlot::kNone };
			bool swapped{ false };
			std::uint16_t home{ 0xFFFF };
		};
		std::unordered_map<const RE::hkbClipGenerator*, SwimSwapState> g_swimSwap;

		std::mutex g_leftComboMutex;
		std::unordered_map<const RE::hkbClipGenerator*, std::string> g_leftComboClips;
		std::unordered_set<const RE::hkbClipGenerator*> g_leftFamilyActive;

		bool IsMountedAttackClip(const std::string& lower)
		{
			return lower.find("chargepre") != std::string::npos || lower.find("chargerelease") != std::string::npos ||
				lower.find("attack_followup") != std::string::npos;
		}
		std::unordered_map<RE::FormID, ActorPoseRequest> g_snapshots;

		struct ArmRig
		{
			std::int16_t lClav{ -1 };
			std::int16_t rClav{ -1 };
			std::int16_t lUpperArm{ -1 };
			std::int16_t lUpperTwist[2]{ -1, -1 };
			std::int16_t lForearm{ -1 };
			std::int16_t lForeTwist[2]{ -1, -1 };
			std::int16_t lHand{ -1 };
			std::int16_t lPauldron{ -1 }, rPauldron{ -1 };
			std::int16_t lFoot{ -1 };
			std::int16_t twist[2][4]{ { -1, -1, -1, -1 }, { -1, -1, -1, -1 } };
		};

		struct BoneMaskCache
		{
			bool initialized{ false };
			const void* tagNode{ nullptr };
			bool isFirstPerson{ false };
			ArmRig arm;
			std::vector<std::uint8_t> leftFingers;
			std::vector<std::uint8_t> upperBody;
			std::vector<std::uint8_t> lowerBody;
			std::vector<std::uint8_t> leftArm;
			std::vector<std::uint8_t> rightHandGrip;
			std::vector<std::uint8_t> leftHandGrip;
			std::vector<std::uint8_t> legsOnly;
			std::vector<std::uint8_t> cameraMask;
			std::vector<std::uint8_t> nonCamera1P;
			std::vector<std::uint8_t> validBoneMask;
			std::vector<std::uint8_t> bodyBones;
			std::vector<std::uint8_t> bodyNoArms;
			std::vector<std::uint8_t> armsOnly;
			std::vector<std::uint8_t> armBones;
			std::vector<std::uint8_t> jumpUpper;

			std::vector<std::uint8_t> armBonesR;
			std::vector<std::uint8_t> armBonesL;
			std::vector<std::uint8_t> jumpTorso;
			std::int16_t spineIdx[3]{ -1, -1, -1 };
			std::int16_t headIdx{ -1 };
			std::int16_t eyeIdx{ -1 }, lookIdx{ -1 };
			std::int16_t comIdx{ -1 };
			std::int16_t pelvisIdx{ -1 };
			std::int16_t lThighIdx{ -1 };
			std::int16_t rThighIdx{ -1 };
			std::int16_t lCalfIdx{ -1 };
			std::int16_t rCalfIdx{ -1 };
			std::int16_t rFootIdx{ -1 };
			std::int16_t lToeIdx{ -1 };
			std::int16_t rToeIdx{ -1 };
			std::array<std::int16_t, 8> guardIdx{ -1, -1, -1, -1, -1, -1, -1, -1 };
			std::int16_t neckIdx{ -1 }, rUpperArmIdx{ -1 }, rForearmIdx{ -1 }, rHandIdx{ -1 };
			std::int16_t heldIdx[2]{ -1, -1 };
			bool namesRead{ false };
			std::int16_t camera3rdIdx{ -1 };
			std::int16_t camControlIdx{ -1 };
		};

		struct CrossFadeRequest
		{
			std::uint32_t token{ 0 };
			float duration{ 0.15f };
		};
		std::mutex g_fadeReqMutex;
		std::unordered_map<RE::FormID, CrossFadeRequest> g_fadeRequests;

		struct GraphTransitionState
		{
			using Clock = std::chrono::steady_clock;
			std::vector<RE::hkQsTransform> lastPose;
			std::vector<RE::hkQsTransform> sourcePose;
			Clock::time_point lastSeen{};
			Clock::time_point startTime{};
			float duration{ 0.15f };
			std::uint32_t appliedToken{ 0 };
		};
		std::mutex g_graphTransMutex;
		std::unordered_map<const RE::hkbBehaviorGraph*, GraphTransitionState> g_graphTransitions;

		std::atomic_bool g_otherSprint{ false }, g_otherSneakAttack{ false };
		std::shared_mutex g_otherMutex;
		std::unordered_set<const RE::hkbClipGenerator*> g_otherClips;

		std::atomic_bool g_otherBash[2]{ false, false }, g_otherDual{ false };
		bool OwnBashIn(bool firstPerson)
		{
			return GetConfig().bashMotion && !g_otherBash[firstPerson ? 1 : 0].load(std::memory_order_relaxed);
		}

		bool IsBashClip(const std::string& lower)
		{
			return lower.find("blockbash") != std::string::npos || (lower.find("bash") != std::string::npos && lower.find("staff_") == std::string::npos && lower.find("paired") == std::string::npos);
		}
		bool OtherClip(const RE::hkbClipGenerator* clip)
		{
			if (!PackOrder::OthersFirst()) return false;
			std::shared_lock lk(g_otherMutex);
			return g_otherClips.contains(clip);
		}

		std::shared_mutex g_maskMutex;
		std::unordered_map<const RE::BShkbAnimationGraph*, std::shared_ptr<const BoneMaskCache>> g_masks;

		std::string LowerStr(std::string_view sv)
		{
			std::string s(sv);
			for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
			return s;
		}

		RE::BShkbAnimationGraph* GetAnimGraph(const RE::hkbContext& ctx)
		{
			if (!ctx.character) return nullptr;
			auto* graph = reinterpret_cast<RE::BShkbAnimationGraph*>(
				reinterpret_cast<std::uintptr_t>(ctx.character) - offsetof(RE::BShkbAnimationGraph, characterInstance));
			static const auto graphVtable = RE::VTABLE_BShkbAnimationGraph[0].address();
			std::uintptr_t vtable{};
			std::memcpy(&vtable, graph, sizeof(vtable));
			return vtable == graphVtable ? graph : nullptr;
		}

		RE::Actor* HolderActor(const RE::BShkbAnimationGraph* ag)
		{
			auto* h = ag ? ag->holder : nullptr;
			return h && h->Is(RE::FormType::ActorCharacter) ? h : nullptr;
		}

		bool IsDescendantOf(RE::NiAVObject* node, const RE::NiNode* targetAncestor)
		{
			for (RE::NiNode* cur = node ? node->parent : nullptr; cur; cur = cur->parent) {
				if (cur == targetAncestor) return true;
			}
			return node == targetAncestor;
		}

		bool SkeletonBoneNames(const RE::BShkbAnimationGraph* ag, std::vector<std::string_view>& out);
		void FillFromSkeleton(const RE::BShkbAnimationGraph* ag, std::size_t n, BoneMaskCache& c)
		{
			std::vector<std::string_view> names;
			if (!SkeletonBoneNames(ag, names)) return;
			c.namesRead = true;
			if (c.isFirstPerson) return;
			c.bodyBones = c.validBoneMask;
			for (std::size_t i = 1; i < names.size() && i < n; ++i) {
				if ((!names[i].starts_with("NPC ") && !names[i].starts_with("Skirt")) || names[i] == "NPC Root [Root]") continue;
				c.bodyBones[i] = names[i].starts_with("NPC L Finger") ? 2 : names[i].starts_with("NPC R Finger") ? 3 : 1;
			}
			static constexpr std::string_view kTwists[2][4] = {
				{ "NPC L UpperarmTwist1 [LUt1]", "NPC L UpperarmTwist2 [LUt2]", "NPC L ForearmTwist1 [LLt1]", "NPC L ForearmTwist2 [LLt2]" },
				{ "NPC R UpperarmTwist1 [RUt1]", "NPC R UpperarmTwist2 [RUt2]", "NPC R ForearmTwist1 [RLt1]", "NPC R ForearmTwist2 [RLt2]" }
			};
			for (int side = 0; side < 2; ++side) {
				for (int k = 0; k < 4; ++k) {
					const auto at = std::find(names.begin(), names.end(), kTwists[side][k]);
					if (at != names.end() && at - names.begin() < static_cast<std::ptrdiff_t>(n)) c.arm.twist[side][k] = static_cast<std::int16_t>(at - names.begin());
				}
			}
			const std::pair<std::string_view, std::int16_t*> want[] = {
				{ "NPC COM [COM ]", &c.comIdx }, { "NPC Pelvis [Pelv]", &c.pelvisIdx }, { "NPC L Thigh [LThg]", &c.lThighIdx }, { "NPC R Thigh [RThg]", &c.rThighIdx },
				{ "NPC L Calf [LClf]", &c.lCalfIdx }, { "NPC R Calf [RClf]", &c.rCalfIdx }, { "NPC L Foot [Lft ]", &c.arm.lFoot }, { "NPC R Foot [Rft ]", &c.rFootIdx },
				{ "NPC L Toe0 [LToe]", &c.lToeIdx }, { "NPC R Toe0 [RToe]", &c.rToeIdx }, { "Camera3rd [Cam3]", &c.camera3rdIdx }
			};
			std::string filled, missing;
			for (const auto& [name, idx] : want) {
				if (*idx > 0) continue;
				for (std::size_t i = 1; i < names.size() && i < n; ++i) {
					if (names[i] != name) continue;
					*idx = static_cast<std::int16_t>(i);
					break;
				}
				auto& list = *idx > 0 ? filled : missing;
				list += list.empty() ? "" : ", ";
				list += name;
			}
			static std::atomic_int s_logs{ 0 };
			if ((!filled.empty() || !missing.empty()) && names.size() > 60 && GetConfig().logDiagnostics && s_logs.fetch_add(1) < 12) {
				logger::info("Skeleton: {} bone nodes, {} bones; by name from the skeleton: {}; not found: {}", n, names.size(), filled.empty() ? "none" : filled, missing.empty() ? "none" : missing);
			}
		}

		std::shared_ptr<const BoneMaskCache> GetOrBuildMasks(RE::BShkbAnimationGraph* ag)
		{
			if (!ag) return nullptr;
			const auto n = ag->boneNodes.size();
			if (n == 0) return nullptr;
			{
				std::shared_lock lk(g_maskMutex);
				auto it = g_masks.find(ag);
				if (it != g_masks.end() && it->second->upperBody.size() == n && it->second->tagNode == ag->boneNodes[0].node &&
					(it->second->namesRead || !ag->characterInstance.setup || !ag->characterInstance.setup->animationSkeleton.get())) return it->second;
			}

			BoneMaskCache cache;
			cache.upperBody.assign(n, 0);
			cache.lowerBody.assign(n, 0);
			cache.leftArm.assign(n, 0);
			cache.rightHandGrip.assign(n, 0);
			cache.leftHandGrip.assign(n, 0);
			cache.legsOnly.assign(n, 0);
			cache.cameraMask.assign(n, 0);
			cache.nonCamera1P.assign(n, 0);
			cache.validBoneMask.assign(n, 0);
			cache.bodyNoArms.assign(n, 0);
			cache.armsOnly.assign(n, 0);
			cache.armBones.assign(n, 0);
			cache.jumpUpper.assign(n, 0);
			cache.armBonesR.assign(n, 0);
			cache.armBonesL.assign(n, 0);
			cache.jumpTorso.assign(n, 0);
			cache.leftFingers.assign(n, 0);

			if (ag->projectName.c_str() && LowerStr(ag->projectName.c_str()).find("firstperson") != std::string::npos) {
				cache.isFirstPerson = true;
			}
			if (!cache.isFirstPerson && ag->characterInstance.setup && ag->characterInstance.setup->data &&
				ag->characterInstance.setup->data->stringData &&
				ag->characterInstance.setup->data->stringData->name.c_str() &&
				LowerStr(ag->characterInstance.setup->data->stringData->name.c_str()).find("firstperson") != std::string::npos) {
				cache.isFirstPerson = true;
			}

			RE::NiNode* spine1Node = nullptr;
			RE::NiNode* lClavicleNode = nullptr;
			RE::NiNode* rClavicleNode = nullptr;
			for (std::uint32_t i = 0; i < n; ++i) {
				auto* node = ag->boneNodes[i].node;
				if (!node || !node->name.c_str()) continue;
				std::string_view nm = node->name.c_str();
				for (std::size_t k = 0; k < kGuardBones.size(); ++k) {
					if (nm == kGuardBones[k]) cache.guardIdx[k] = static_cast<std::int16_t>(i);
				}
				if (nm == "NPC LookNode [Look]") cache.lookIdx = static_cast<std::int16_t>(i);
				if (nm == "NPC Spine [Spn0]") cache.spineIdx[0] = static_cast<std::int16_t>(i);
				else if (nm == "NPC Spine1 [Spn1]") { cache.spineIdx[1] = static_cast<std::int16_t>(i); spine1Node = node; }
				else if (nm == "NPC Spine2 [Spn2]") cache.spineIdx[2] = static_cast<std::int16_t>(i);
				else if (nm == "NPC Head [Head]") cache.headIdx = static_cast<std::int16_t>(i);
				else if (nm == "NPC COM [COM ]") cache.comIdx = static_cast<std::int16_t>(i);
				else if (nm == "NPC Pelvis [Pelv]") cache.pelvisIdx = static_cast<std::int16_t>(i);
				else if (nm == "NPC L Thigh [LThg]") cache.lThighIdx = static_cast<std::int16_t>(i);
				else if (nm == "NPC R Thigh [RThg]") cache.rThighIdx = static_cast<std::int16_t>(i);
				else if (nm == "NPC L Calf [LClf]") cache.lCalfIdx = static_cast<std::int16_t>(i);
				else if (nm == "NPC R Calf [RClf]") cache.rCalfIdx = static_cast<std::int16_t>(i);
				else if (nm == "NPC Neck [Neck]") cache.neckIdx = static_cast<std::int16_t>(i);
				else if (nm == "NPC R UpperArm [RUar]") cache.rUpperArmIdx = static_cast<std::int16_t>(i);
				else if (nm == "NPC R Forearm [RLar]") cache.rForearmIdx = static_cast<std::int16_t>(i);
				else if (nm == "NPC R Hand [RHnd]") cache.rHandIdx = static_cast<std::int16_t>(i);
				else if (nm == "Camera Control") cache.camControlIdx = static_cast<std::int16_t>(i);
				else if (nm == "NPC R Foot [Rft ]") cache.rFootIdx = static_cast<std::int16_t>(i);
				else if (nm == "NPC L Clavicle [LClv]") { lClavicleNode = node; cache.arm.lClav = static_cast<std::int16_t>(i); }
				else if (nm == "NPC R Clavicle [RClv]") { rClavicleNode = node; cache.arm.rClav = static_cast<std::int16_t>(i); }
				else if (nm == "NPC L UpperArm [LUar]") cache.arm.lUpperArm = static_cast<std::int16_t>(i);
				else if (nm == "NPC L UpperarmTwist1 [LUt1]") cache.arm.lUpperTwist[0] = static_cast<std::int16_t>(i);
				else if (nm == "NPC L UpperarmTwist2 [LUt2]") cache.arm.lUpperTwist[1] = static_cast<std::int16_t>(i);
				else if (nm == "NPC L Forearm [LLar]") cache.arm.lForearm = static_cast<std::int16_t>(i);
				else if (nm == "NPC L ForearmTwist1 [LLt1]") cache.arm.lForeTwist[0] = static_cast<std::int16_t>(i);
				else if (nm == "NPC L ForearmTwist2 [LLt2]") cache.arm.lForeTwist[1] = static_cast<std::int16_t>(i);
				else if (nm == "NPC L Hand [LHnd]") cache.arm.lHand = static_cast<std::int16_t>(i);
				else if (nm == "NPC L Pauldron") cache.arm.lPauldron = static_cast<std::int16_t>(i);
				else if (nm == "NPC R Pauldron") cache.arm.rPauldron = static_cast<std::int16_t>(i);
				else if (nm == "NPC L Foot [Lft ]") cache.arm.lFoot = static_cast<std::int16_t>(i);
				else if (nm == "NPC L Toe0 [LToe]") cache.lToeIdx = static_cast<std::int16_t>(i);
				else if (nm == "NPC R Toe0 [RToe]") cache.rToeIdx = static_cast<std::int16_t>(i);
				else if (nm.starts_with("NPC L Finger")) cache.leftFingers[i] = 1;
				else if (nm == "Camera3rd [Cam3]") {
					cache.cameraMask[i] = 1;
					cache.camera3rdIdx = static_cast<std::int16_t>(i);
				} else if (nm == "Camera1st [Cam1]") {
					cache.cameraMask[i] = 1;
					cache.eyeIdx = static_cast<std::int16_t>(i);
					cache.isFirstPerson = true;
				} else if (nm.find("Camera") != std::string_view::npos || nm == "NPC Root [Root]") {
					cache.cameraMask[i] = 1;
				}
			}
			cache.cameraMask[0] = 1;

			for (std::uint32_t i = 0; i < n; ++i) {
				auto* node = ag->boneNodes[i].node;
				if (!node || !node->name.c_str()) continue;
				std::string_view nm = node->name.c_str();
				const std::string loNm = LowerStr(nm);
				if ((spine1Node && IsDescendantOf(node, spine1Node)) ||
					loNm == "weapon" || loNm == "shield" || loNm == "quiver") {
					cache.upperBody[i] = 1;
				}
				if (loNm == "shield") cache.heldIdx[0] = static_cast<std::int16_t>(i);
				else if (loNm == "weapon") cache.heldIdx[1] = static_cast<std::int16_t>(i);
				if (nm.starts_with("NPC R Finger") || loNm == "weapon") {
					cache.rightHandGrip[i] = 1;
				}
				if (nm.starts_with("NPC L Finger") || loNm == "shield") {
					cache.leftHandGrip[i] = 1;
				}
				if (nm.starts_with("NPC ") && (nm.find("Thigh") != std::string_view::npos || nm.find("Calf") != std::string_view::npos ||
					nm.find("Foot") != std::string_view::npos || nm.find("Toe") != std::string_view::npos)) {
					cache.legsOnly[i] = 1;
				}
				if (lClavicleNode && IsDescendantOf(node, lClavicleNode)) {
					cache.leftArm[i] = 1;
				}
				if (nm.find("Thigh") != std::string_view::npos ||
					nm.find("Calf") != std::string_view::npos ||
					nm.find("Foot") != std::string_view::npos ||
					nm.find("Toe") != std::string_view::npos ||
					nm == "NPC Pelvis [Pelv]" ||
					nm == "NPC Skirt" || nm == "NPC SkirtFB" || nm == "NPC SkirtRL") {
					cache.lowerBody[i] = 1;
				}
				if (i > 0 && !cache.cameraMask[i]) {
					cache.nonCamera1P[i] = 1;
					cache.validBoneMask[i] = 1;
					const bool arm = (lClavicleNode && IsDescendantOf(node, lClavicleNode)) ||
						(rClavicleNode && IsDescendantOf(node, rClavicleNode)) || loNm == "weapon" || loNm == "shield" || loNm == "quiver";
					cache.bodyNoArms[i] = arm ? 0 : 1;
					cache.armsOnly[i] = arm ? 1 : 0;
					if (nm.starts_with("NPC ") && ((lClavicleNode && IsDescendantOf(node, lClavicleNode)) ||
						(rClavicleNode && IsDescendantOf(node, rClavicleNode)))) {
						cache.armBones[i] = 1;
						cache.jumpUpper[i] = 1;
					}
					if (nm.starts_with("NPC ") && (nm.find("Spine") != std::string_view::npos || nm.find("Neck") != std::string_view::npos ||
						nm.find("Head [Head]") != std::string_view::npos)) {
						cache.jumpUpper[i] = 1;
					}
					if (cache.armBones[i]) {
						if (lClavicleNode && IsDescendantOf(node, lClavicleNode)) cache.armBonesL[i] = 1;
						else cache.armBonesR[i] = 1;
					}
					cache.jumpTorso[i] = cache.jumpUpper[i] && !cache.armBones[i];
				}
			}
			FillFromSkeleton(ag, n, cache);
			cache.initialized = true;
			cache.tagNode = ag->boneNodes[0].node;

			std::unique_lock lk(g_maskMutex);
			auto& slot = g_masks[ag];
			if (!slot || slot->upperBody.size() != n || slot->tagNode != cache.tagNode || slot->namesRead != cache.namesRead) {
				slot = std::make_shared<const BoneMaskCache>(std::move(cache));
			}
			return slot;
		}

		bool IsValidPoseTransform(const RE::hkQsTransform& tr) noexcept
		{
			const auto& t = tr.translation.quad.m128_f32;
			const auto& r = tr.rotation.vec.quad.m128_f32;
			const auto& s = tr.scale.quad.m128_f32;
			if (!std::isfinite(t[0]) || !std::isfinite(t[1]) || !std::isfinite(t[2])) return false;
			if (std::abs(t[0]) > 50000.0f || std::abs(t[1]) > 50000.0f || std::abs(t[2]) > 50000.0f) return false;
			const float qLenSq = r[0] * r[0] + r[1] * r[1] + r[2] * r[2] + r[3] * r[3];
			if (!(qLenSq > 0.20f && qLenSq < 2.50f)) return false;
			if (!(s[0] > 0.05f && s[0] < 50.0f && s[1] > 0.05f && s[1] < 50.0f && s[2] > 0.05f && s[2] < 50.0f)) return false;
			return true;
		}

		RE::hkQuaternion SlerpQuat(const RE::hkQuaternion& a, const RE::hkQuaternion& b, float t)
		{
			float dot = a.vec.quad.m128_f32[0] * b.vec.quad.m128_f32[0] +
				a.vec.quad.m128_f32[1] * b.vec.quad.m128_f32[1] +
				a.vec.quad.m128_f32[2] * b.vec.quad.m128_f32[2] +
				a.vec.quad.m128_f32[3] * b.vec.quad.m128_f32[3];
			if (!std::isfinite(dot)) {
				RE::hkQuaternion id{};
				id.vec.quad.m128_f32[3] = 1.0f;
				return id;
			}
			float sign = (dot < 0.0f) ? -1.0f : 1.0f;
			float bx = b.vec.quad.m128_f32[0] * sign;
			float by = b.vec.quad.m128_f32[1] * sign;
			float bz = b.vec.quad.m128_f32[2] * sign;
			float bw = b.vec.quad.m128_f32[3] * sign;
			float rx = a.vec.quad.m128_f32[0] + (bx - a.vec.quad.m128_f32[0]) * t;
			float ry = a.vec.quad.m128_f32[1] + (by - a.vec.quad.m128_f32[1]) * t;
			float rz = a.vec.quad.m128_f32[2] + (bz - a.vec.quad.m128_f32[2]) * t;
			float rw = a.vec.quad.m128_f32[3] + (bw - a.vec.quad.m128_f32[3]) * t;
			const float lenSq = rx * rx + ry * ry + rz * rz + rw * rw;
			if (!(lenSq > 1e-6f)) {
				const float bLenSq = bx * bx + by * by + bz * bz + bw * bw;
				if (bLenSq > 0.20f) return b;
				RE::hkQuaternion id{};
				id.vec.quad.m128_f32[3] = 1.0f;
				return id;
			}
			float inv = 1.0f / std::sqrt(lenSq);
			RE::hkQuaternion q{};
			q.vec.quad.m128_f32[0] = rx * inv;
			q.vec.quad.m128_f32[1] = ry * inv;
			q.vec.quad.m128_f32[2] = rz * inv;
			q.vec.quad.m128_f32[3] = rw * inv;
			return q;
		}

		void ApplyRootCrossFade(const RE::hkbBehaviorGraph* graph, RE::FormID formID, const BoneMaskCache& masks,
			RE::hkQsTransform* pose, int count)
		{
			CrossFadeRequest fadeReq{};
			{
				std::lock_guard lk(g_fadeReqMutex);
				if (auto it = g_fadeRequests.find(formID); it != g_fadeRequests.end()) {
					fadeReq = it->second;
				}
			}

			const auto now = GraphTransitionState::Clock::now();
			std::lock_guard lock(g_graphTransMutex);
			auto& state = g_graphTransitions[graph];
			const bool sameCount = (count == std::ssize(state.lastPose));
			const bool freshLast = sameCount && (now - state.lastSeen <= 250ms);

			if (!freshLast) {
				state.sourcePose.clear();
				state.appliedToken = fadeReq.token;
			} else if (fadeReq.token != state.appliedToken && fadeReq.token != 0) {
				const float rem = !state.sourcePose.empty()
					? std::max(0.0f, state.duration - std::chrono::duration<float>(now - state.startTime).count())
					: 0.0f;
				state.sourcePose = state.lastPose;
				state.startTime = now;
				state.duration = std::clamp(std::max(fadeReq.duration, rem), 0.04f, 0.45f);
				state.appliedToken = fadeReq.token;
			}
			state.lastSeen = now;

			if (!state.sourcePose.empty() && std::ssize(state.sourcePose) == count) {
				const float t = std::clamp(
					std::chrono::duration<float>(now - state.startTime).count() / std::max(0.04f, state.duration),
					0.0f, 1.0f);
				if (t >= 1.0f) {
					state.sourcePose.clear();
				} else {
					const float w = t * t * (3.0f - 2.0f * t);
					for (int i = 1; i < count; ++i) {
						if (i >= std::ssize(masks.validBoneMask) || !masks.validBoneMask[i]) continue;
						const auto& from = state.sourcePose[i];
						if (!IsValidPoseTransform(from) || !IsValidPoseTransform(pose[i])) continue;
						pose[i].rotation = SlerpQuat(from.rotation, pose[i].rotation, w);
						for (int axis = 0; axis < 3; ++axis) {
							auto& position = pose[i].translation.quad.m128_f32[axis];
							position = std::lerp(from.translation.quad.m128_f32[axis], position, w);
						}
					}
				}
			}
			state.lastPose.assign(pose, pose + count);
		}

		RE::hkQuaternion MulQuat(const RE::hkQuaternion& a, const RE::hkQuaternion& b)
		{
			const float ax = a.vec.quad.m128_f32[0], ay = a.vec.quad.m128_f32[1], az = a.vec.quad.m128_f32[2], aw = a.vec.quad.m128_f32[3];
			const float bx = b.vec.quad.m128_f32[0], by = b.vec.quad.m128_f32[1], bz = b.vec.quad.m128_f32[2], bw = b.vec.quad.m128_f32[3];
			RE::hkQuaternion q{};
			q.vec.quad.m128_f32[0] = aw * bx + ax * bw + ay * bz - az * by;
			q.vec.quad.m128_f32[1] = aw * by - ax * bz + ay * bw + az * bx;
			q.vec.quad.m128_f32[2] = aw * bz + ax * by - ay * bx + az * bw;
			q.vec.quad.m128_f32[3] = aw * bw - ax * bx - ay * by - az * bz;
			return q;
		}

		RE::hkQuaternion QuatFromEulerXZY(float rx, float ry, float rz)
		{
			const float cx = std::cos(rx * 0.5f), sx = std::sin(rx * 0.5f);
			const float cy = std::cos(ry * 0.5f), sy = std::sin(ry * 0.5f);
			const float cz = std::cos(rz * 0.5f), sz = std::sin(rz * 0.5f);
			RE::hkQuaternion q{};
			q.vec.quad.m128_f32[0] = sx * cy * cz - cx * sy * sz;
			q.vec.quad.m128_f32[1] = cx * sy * cz + sx * cy * sz;
			q.vec.quad.m128_f32[2] = cx * cy * sz - sx * sy * cz;
			q.vec.quad.m128_f32[3] = cx * cy * cz + sx * sy * sz;
			return q;
		}

		bool GetTrack2Pose(HavokLayout::hkbGeneratorOutput& output, RE::hkQsTransform*& outPose, std::int32_t& outCount)
		{
			const auto* tracks = output.tracks;
			constexpr auto poseHeaderEnd = static_cast<std::int32_t>(sizeof(HavokLayout::GeneratorOutputTracks));
			if (!tracks || tracks->numTracks <= 2 || tracks->numBytes < poseHeaderEnd) return false;
			const auto& pose = tracks->tracks[2];
			constexpr auto transformSize = static_cast<std::int32_t>(sizeof(RE::hkQsTransform));
			constexpr std::uint8_t indexedTrackFlags = 0x02 | 0x04;
			if (!(pose.weight > 0.0f) || pose.numData <= 0 || pose.numData > pose.capacity ||
				pose.type != 1 || pose.elementSize != transformSize ||
				(pose.flags & indexedTrackFlags) != 0 || pose.dataOffset < poseHeaderEnd ||
				pose.dataOffset + pose.numData * transformSize > tracks->numBytes) return false;
			const auto address = reinterpret_cast<std::uintptr_t>(tracks) + pose.dataOffset;
			if (address % alignof(RE::hkQsTransform) != 0) return false;
			outPose = reinterpret_cast<RE::hkQsTransform*>(address);
			outCount = pose.numData;
			return true;
		}

		bool IsAdditivePose(const HavokLayout::hkbGeneratorOutput& output)
		{
			return output.tracks && output.tracks->numTracks > 2 && (output.tracks->tracks[2].flags & 0x01) != 0;
		}

		void ShowWeaponFloatSlots(HavokLayout::hkbGeneratorOutput& output)
		{
			auto* t = output.tracks;
			if (!t || t->numTracks <= 3) return;
			constexpr auto hdrOff = static_cast<std::int32_t>(offsetof(HavokLayout::GeneratorOutputTracks, tracks) + 3 * sizeof(HavokLayout::TrackHeader));
			if (t->numBytes < hdrOff + static_cast<std::int32_t>(sizeof(HavokLayout::TrackHeader))) return;
			auto* h = reinterpret_cast<HavokLayout::TrackHeader*>(reinterpret_cast<std::uint8_t*>(t) + hdrOff);
			if ((h->flags & 0x06) != 0 || h->elementSize != 4 || h->numData < 8 || h->numData > h->capacity ||
				h->dataOffset < hdrOff || h->dataOffset + h->numData * 4 > t->numBytes) return;
			auto* f = reinterpret_cast<float*>(reinterpret_cast<std::uint8_t*>(t) + h->dataOffset);
			for (int i = 4; i <= 7; ++i) f[i] = 1.0f;
		}

		bool SampleBindingIntoPose(const RE::hkaAnimationBinding* binding, float sampleTime, float blendWeight,
			const std::vector<std::uint8_t>* mask, RE::hkQsTransform* dstPose, std::int32_t numDst, float normalizedProgress = -1.0f);

		bool SampleClipIntoPose(
			const RE::hkbContext& ctx,
			std::string_view relHkx,
			float sampleTime,
			float blendWeight,
			const std::vector<std::uint8_t>* mask,
			RE::hkQsTransform* dstPose,
			std::int32_t numDst,
			float normalizedProgress = -1.0f)
		{
			if (blendWeight <= 0.001f || !dstPose || numDst <= 0) return false;
			return SampleBindingIntoPose(ClipReplacer::FindLoadedAnimation(ctx, relHkx), sampleTime, blendWeight, mask, dstPose,
				numDst, normalizedProgress);
		}

		float SwimLegCycle(const RE::hkbContext& ctx, std::string_view relHkx, float fallback)
		{
			const auto* b = ClipReplacer::FindLoadedAnimation(ctx, relHkx);
			return b && b->animation && b->animation->duration > 0.05f ? b->animation->duration : fallback;
		}

		bool SampleBindingIntoPose(
			const RE::hkaAnimationBinding* binding,
			float sampleTime,
			float blendWeight,
			const std::vector<std::uint8_t>* mask,
			RE::hkQsTransform* dstPose,
			std::int32_t numDst,
			float normalizedProgress)
		{
			if (blendWeight <= 0.001f || !dstPose || numDst <= 0) return false;
			if (!binding || !binding->animation) return false;

			auto* anim = binding->animation.get();
			const std::int32_t nTrans = anim->numberOfTransformTracks;
			const std::int32_t nFloat = anim->numberOfFloatTracks;
			RE::hkQsTransform tmpTracks[512];
			float tmpFloats[64]{};
			if (nTrans <= 0 || nTrans > std::ssize(tmpTracks) || nFloat < 0 || nFloat > std::ssize(tmpFloats)) return false;

			const float rawTime = (normalizedProgress >= 0.0f)
				? normalizedProgress * std::max(0.0f, anim->duration)
				: sampleTime;
			const float t = std::clamp(rawTime, 0.0f, std::max(0.0f, anim->duration));
			anim->SampleTracks(t, tmpTracks, nFloat > 0 ? tmpFloats : nullptr, nullptr);

			const auto nMap = binding->transformTrackToBoneIndices.size();

			const std::int32_t limit = nMap > 0 ? std::min<std::int32_t>(nTrans, nMap) : nTrans;
			for (std::int32_t tr = 0; tr < limit; ++tr) {
				const auto boneIdx = nMap > 0 ? binding->transformTrackToBoneIndices[tr] : tr;
				if (boneIdx <= 0 || boneIdx >= numDst) continue;
				if (mask && (boneIdx >= std::ssize(*mask) || (*mask)[boneIdx] == 0)) continue;

				if (blendWeight >= 0.999f) {
					dstPose[boneIdx] = tmpTracks[tr];
				} else {
					for (int k = 0; k < 4; ++k) {
						dstPose[boneIdx].translation.quad.m128_f32[k] +=
							(tmpTracks[tr].translation.quad.m128_f32[k] - dstPose[boneIdx].translation.quad.m128_f32[k]) * blendWeight;
						dstPose[boneIdx].scale.quad.m128_f32[k] +=
							(tmpTracks[tr].scale.quad.m128_f32[k] - dstPose[boneIdx].scale.quad.m128_f32[k]) * blendWeight;
					}
					dstPose[boneIdx].rotation = SlerpQuat(dstPose[boneIdx].rotation, tmpTracks[tr].rotation, blendWeight);
				}
			}
			return true;
		}

		struct RawHkArray
		{
			const void* data;
			std::int32_t size;
			std::int32_t capacityAndFlags;
		};
		static_assert(sizeof(RawHkArray) == 0x10);

		struct HkaSkeletonView
		{
			std::uint8_t header[0x18];
			RawHkArray parentIndices;
			RawHkArray bones;
			RawHkArray referencePose;
		};
		static_assert(offsetof(HkaSkeletonView, parentIndices) == 0x18);
		static_assert(offsetof(HkaSkeletonView, referencePose) == 0x38);

		bool SkeletonBoneNames(const RE::BShkbAnimationGraph* ag, std::vector<std::string_view>& out)
		{
			if (!ag || !ag->characterInstance.setup) return false;
			const auto* skel = reinterpret_cast<const HkaSkeletonView*>(ag->characterInstance.setup->animationSkeleton.get());
			if (!skel || !skel->bones.data || skel->bones.size <= 0 || skel->bones.size > 4096) return false;
			const auto* base = static_cast<const std::uint8_t*>(skel->bones.data);
			for (std::int32_t i = 0; i < skel->bones.size; ++i) {
				const char* nm = *reinterpret_cast<const char* const*>(base + 0x10 * i);
				out.emplace_back(nm ? nm : "");
			}
			return true;
		}

		float BoneLength(const RE::hkQsTransform& t)
		{
			const auto* v = t.translation.quad.m128_f32;
			return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
		}

		struct SkeletonInfo
		{
			const std::int16_t* parents{ nullptr };
			std::int32_t numParents{ 0 };
			const RE::hkQsTransform* refPose{ nullptr };
			std::int32_t numRef{ 0 };
		};

		bool GetSkeletonInfo(const RE::hkbContext& ctx, std::int32_t numBones, SkeletonInfo& out)
		{
			if (!ctx.character || !ctx.character->setup || numBones <= 0) return false;
			const auto* skel = reinterpret_cast<const HkaSkeletonView*>(ctx.character->setup->animationSkeleton.get());
			if (!skel) return false;
			const auto& parents = skel->parentIndices;
			if (!parents.data || parents.size < numBones || parents.size > 4096) return false;
			out.parents = static_cast<const std::int16_t*>(parents.data);
			out.numParents = parents.size;
			const auto& ref = skel->referencePose;
			if (ref.data && ref.size >= numBones && ref.size <= 4096) {
				out.refPose = static_cast<const RE::hkQsTransform*>(ref.data);
				out.numRef = ref.size;
			}
			return true;
		}

		namespace ArmMath
		{
			constexpr float kPi = 3.14159265358979f;

			struct V3
			{
				float x{ 0.0f }, y{ 0.0f }, z{ 0.0f };
			};
			struct Q4
			{
				float x{ 0.0f }, y{ 0.0f }, z{ 0.0f }, w{ 1.0f };
			};
			struct Xf
			{
				Q4 q{};
				V3 t{};
			};

			inline V3 Add(const V3& a, const V3& b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
			inline V3 Sub(const V3& a, const V3& b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
			inline V3 Scale(const V3& a, float s) { return { a.x * s, a.y * s, a.z * s }; }
			inline float Dot(const V3& a, const V3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
			inline V3 Cross(const V3& a, const V3& b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
			inline float Len(const V3& a) { return std::sqrt(Dot(a, a)); }
			inline V3 Unit(const V3& a)
			{
				const float l = Len(a);
				return l > 1e-8f ? Scale(a, 1.0f / l) : V3{};
			}

			inline Q4 Mul(const Q4& a, const Q4& b)
			{
				return { a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
					a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
					a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
					a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z };
			}
			inline Q4 Conj(const Q4& q) { return { -q.x, -q.y, -q.z, q.w }; }
			inline float QDot(const Q4& a, const Q4& b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }
			inline Q4 Norm(const Q4& q)
			{
				const float l2 = QDot(q, q);
				if (!(l2 > 1e-12f) || !std::isfinite(l2)) return {};
				const float inv = 1.0f / std::sqrt(l2);
				return { q.x * inv, q.y * inv, q.z * inv, q.w * inv };
			}
			inline V3 Rot(const Q4& q, const V3& v)
			{
				const V3 u{ q.x, q.y, q.z };
				const V3 t = Scale(Cross(u, v), 2.0f);
				return Add(Add(v, Scale(t, q.w)), Cross(u, t));
			}
			inline Q4 AxisAngle(const V3& unitAxis, float angle)
			{
				const float s = std::sin(angle * 0.5f);
				return { unitAxis.x * s, unitAxis.y * s, unitAxis.z * s, std::cos(angle * 0.5f) };
			}
			inline Q4 Yaw(float angle) { return AxisAngle({ 0.0f, 0.0f, 1.0f }, angle); }
			inline Q4 Slerp(const Q4& a, Q4 b, float t)
			{
				float d = QDot(a, b);
				if (d < 0.0f) {
					b = { -b.x, -b.y, -b.z, -b.w };
					d = -d;
				}
				if (!std::isfinite(d)) return a;
				if (d > 0.9995f) {
					return Norm({ a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t });
				}
				const float th = std::acos(std::min(d, 1.0f));
				const float s = std::sin(th);
				const float wa = std::sin((1.0f - t) * th) / s;
				const float wb = std::sin(t * th) / s;
				return { wa * a.x + wb * b.x, wa * a.y + wb * b.y, wa * a.z + wb * b.z, wa * a.w + wb * b.w };
			}
			inline float WrapPi(float a)
			{
				if (!std::isfinite(a)) return 0.0f;
				while (a > kPi) a -= 2.0f * kPi;
				while (a < -kPi) a += 2.0f * kPi;
				return a;
			}

			inline Q4 LoadQ(const RE::hkQuaternion& q)
			{
				const auto& f = q.vec.quad.m128_f32;
				return { f[0], f[1], f[2], f[3] };
			}
			inline void StoreQ(RE::hkQuaternion& dst, const Q4& q)
			{
				auto& f = dst.vec.quad.m128_f32;
				f[0] = q.x;
				f[1] = q.y;
				f[2] = q.z;
				f[3] = q.w;
			}
			inline V3 LoadV(const RE::hkVector4& v)
			{
				const auto& f = v.quad.m128_f32;
				return { f[0], f[1], f[2] };
			}
		}

		bool ModelTransform(const RE::hkQsTransform* pose, std::int32_t numBones, const std::int16_t* parents,
			std::int32_t bone, ArmMath::Xf& out)
		{
			using namespace ArmMath;
			std::int32_t chain[48];
			std::int32_t depth = 0;
			for (std::int32_t b = bone; b >= 0; b = parents[b]) {
				if (b >= numBones || depth >= static_cast<std::int32_t>(std::size(chain))) return false;
				chain[depth++] = b;
			}
			if (depth == 0) return false;
			Xf x{};
			for (std::int32_t i = depth - 1; i >= 0; --i) {
				const auto& local = pose[chain[i]];
				x.t = Add(x.t, Rot(x.q, LoadV(local.translation)));
				x.q = Norm(Mul(x.q, LoadQ(local.rotation)));
			}
			out = x;
			return true;
		}

		bool SampleSprintKick(const RE::hkaAnimationBinding* binding, float clock, float kickSpeed,
			const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t count)
		{
			using namespace ArmMath;
			auto* anim = binding->animation.get();
			const float length = anim->duration;
			const int n = anim->numberOfTransformTracks, nf = anim->numberOfFloatTracks;
			if (n <= 0 || n > 512 || nf < 0 || nf > 64 || !(length > 0.05f && length < 60.0f)) return false;
			const auto& map = binding->transformTrackToBoneIndices;
			const int end = map.size() ? std::min<int>(n, map.size()) : n;
			const int keys = std::max(8, static_cast<int>(std::round(length * (8.0f + 20.0f * std::clamp(kickSpeed, 0.3f, 1.0f)))));
			const float pos = std::fmod(clock, length) * keys / length;
			const int frame = static_cast<int>(pos);
			const float u = pos - frame, v = 1.0f - u;
			const float weights[] = { v*v*v, 4.0f-6.0f*u*u+3.0f*u*u*u, 4.0f-6.0f*v*v+3.0f*v*v*v, u*u*u };
			RE::hkQsTransform tracks[512];
			float floats[64]{};
			Q4 sum[512];
			for (int k = 0; k < 4; ++k) {
				const int key = (frame + keys + k - 1) % keys;
				anim->SampleTracks(length * key / keys, tracks, nf ? floats : nullptr, nullptr);
				for (int tr = 0; tr < end; ++tr) {
					const int i = map.size() ? map[tr] : tr;
					if (i <= 0 || i >= count || i >= std::ssize(masks.legsOnly) || !masks.legsOnly[i]) continue;
					if (!IsValidPoseTransform(tracks[tr])) return false;
					const Q4 q = LoadQ(tracks[tr].rotation);
					auto& a = sum[tr];
					if (!k) a = {0,0,0,0};
					const float f = QDot(a, q) < 0.0f ? -weights[k] : weights[k];
					a.x += f*q.x; a.y += f*q.y; a.z += f*q.z; a.w += f*q.w;
				}
			}
			for (int tr = 0; tr < end; ++tr) {
				const int i = map.size() ? map[tr] : tr;
				if (i <= 0 || i >= count || i >= std::ssize(masks.legsOnly) || !masks.legsOnly[i]) continue;
				StoreQ(pose[i].rotation, Norm(sum[tr]));
			}
			return true;
		}

		ArmMath::V3 TurnOf(ArmMath::Q4 q);
		ArmMath::Q4 TurnBy(const ArmMath::V3& r);

		struct SwingTail
		{
			static constexpr int tracks = 99, stride = (tracks + 3) & ~3, first = 13, last = 60;
			std::vector<RE::hkQsTransform> frames;
			std::array<int, tracks> bone{};
			const void* graph{};
			RE::FormID weapon{};
			std::chrono::steady_clock::time_point seen{};
			float speed{};
			bool left{};

			const RE::hkQsTransform& key(int frame, int track) const
			{
				return frames[(frame - first) * stride + track];
			}
		};

		struct SwingPath
		{
			inline static std::atomic<std::int64_t> swungAt{}, stoppedAt{};
			static bool Stopped(std::chrono::steady_clock::time_point when)
			{
				using namespace std::chrono;
				const auto swing = steady_clock::duration(swungAt.load(std::memory_order_relaxed));
				const auto stop = steady_clock::duration(stoppedAt.load(std::memory_order_relaxed));
				const auto age = when.time_since_epoch() - stop;
				return swing.count() && stop >= swing && stop - swing <= milliseconds(320) &&
					age >= -milliseconds(95) && age <= milliseconds(175);
			}
			static bool Released(std::chrono::steady_clock::time_point when)
			{
				const auto stamp = swungAt.load(std::memory_order_relaxed);
				if (!stamp) return false;
				const auto gap = when.time_since_epoch() - std::chrono::steady_clock::duration(stamp);
				return gap >= -std::chrono::milliseconds(95) && gap <= std::chrono::milliseconds(265);
			}
			struct Strike
			{
				const void* graph{};
				RE::FormID weapon{};
				std::chrono::steady_clock::time_point seen{};
				bool left{};
				float local{};

				bool ReturnLeft(const void* owner, RE::FormID item, std::chrono::steady_clock::time_point now) const
				{
					return graph && graph == owner && item && weapon == item && !left && local >= 0.48f && local <= 1.43f &&
						now >= seen && now - seen <= std::chrono::milliseconds(540);
				}
			} strike;
			SwingTail clips[18];

			static bool Moving(int slot) { return slot >= 0 && slot != 0 && slot != 3; }
			static bool Pair(int slot) { return slot >= 6 ? (slot & 1) == 0 : slot % 3 != 2; }
			bool RecentMotion(const void* graph, const ActorPoseRequest& req) const
			{
				for (int i = 0; i < std::ssize(clips); ++i) {
					const auto& clip = clips[i];
					if (Moving(i) && clip.graph == graph && clip.weapon == req.meleeWeapon && !clip.frames.empty() &&
						req.poseTime >= clip.seen && req.poseTime - clip.seen <= std::chrono::milliseconds(185)) return true;
				}
				return false;
			}
			struct MovingStrike
			{
				std::chrono::steady_clock::time_point time{};
				std::int64_t release{};
				int slot{ -1 }, partner{ -1 };
				float frame{}, mix{}, error{}, rate{};
			} movingStrike;
			int selected{ -1 }, partner{ -1 };
			float frame{}, time{}, moving{}, error{}, mix{};
			bool settled{};
		};

		int SwingSlot(std::string_view name, bool& left)
		{
			if (const auto slash = name.find_last_of("\\/"); slash != std::string_view::npos) name.remove_prefix(slash + 1);
			if (!name.starts_with("2hm_") && !name.starts_with("2hw_")) return -1;
			name.remove_prefix(4);
			if (name == "runrightattackrt.hkx") {
				left = false;
				return 15;
			}
			left = name.ends_with("attackleft.hkx");
			if (!left && !name.ends_with("attackright.hkx")) return -1;
			name.remove_suffix(left ? std::string_view("attackleft.hkx").size() : std::string_view("attackright.hkx").size());
			if (name.empty() || name == "walkfwd" || name == "runfwd")
				return (left ? 3 : 0) + (name.empty() ? 0 : name == "walkfwd" ? 1 : 2);
			if (name == "walkbwd" || name == "runbwd") return (left ? 8 : 6) + (name == "runbwd");
			if (name == "walkleft" || name == "runleft") return (left ? 12 : 10) + (name == "runleft");
			if ((name == "walkrt" && !left) || (name == "walkright" && left)) return left ? 16 : 14;
			if (name == "runright" && left) return 17;
			return -1;
		}

		void CaptureSwing(SwingTail& tail, const RE::hkaAnimationBinding* binding, const void* graph, const ActorPoseRequest& req,
			bool left, float speed)
		{
			const auto* anim = binding ? binding->animation.get() : nullptr;
			if (!graph || !anim || anim->numberOfTransformTracks != SwingTail::tracks ||
				!(std::abs(anim->duration - 2.0f) < 0.002f) || anim->numberOfFloatTracks < 0 || anim->numberOfFloatTracks > 64) return;
			const auto n = binding->transformTrackToBoneIndices.size();
			if (n && n != SwingTail::tracks) return;
			const auto dt = req.poseTime - tail.seen;
			const bool reuse = graph == tail.graph && tail.weapon == req.meleeWeapon && tail.left == left &&
				dt >= std::chrono::steady_clock::duration::zero() && dt < std::chrono::milliseconds(160);
			tail.seen = req.poseTime;
			tail.speed = std::isfinite(speed) && speed > 0.0f ? std::clamp(speed, 0.5f, 2.0f) : 1.0f;
			if (reuse) return;
			tail.graph = graph;
			tail.weapon = req.meleeWeapon;
			tail.left = left;
			for (int i = 0; i < SwingTail::tracks; ++i) tail.bone[i] = n ? binding->transformTrackToBoneIndices[i] : i;
			tail.frames.resize((SwingTail::last - SwingTail::first + 1) * SwingTail::stride);
			alignas(16) float floats[64]{};
			for (int j = SwingTail::first; j <= SwingTail::last; ++j) {
				auto* dst = tail.frames.data() + (j - SwingTail::first) * SwingTail::stride;
				anim->SampleTracks(anim->duration * (j / 60.0f), dst, anim->numberOfFloatTracks ? floats : nullptr, nullptr);
			}
		}

		bool MatchSwing(SwingPath& path, const BoneMaskCache& masks, const RE::hkQsTransform* last,
			int count, const void* graph, const ActorPoseRequest& req, bool outgoing = false, bool moving = false)
		{
			using namespace ArmMath;
			path.selected = path.partner = -1;
			path.mix = 0.0f;
			const bool released = outgoing || SwingPath::Released(req.poseTime);
			float best = 4.0f;
			for (int slot = 0; slot < std::ssize(path.clips); ++slot) {
				const auto& clip = path.clips[slot];
				if (clip.graph != graph || clip.weapon != req.meleeWeapon || clip.frames.empty() ||
					req.poseTime < clip.seen || req.poseTime - clip.seen > std::chrono::milliseconds(185)) continue;
				int bones[]{ masks.comIdx, masks.spineIdx[0], masks.rUpperArmIdx, masks.rForearmIdx,
					masks.rHandIdx, masks.arm.lUpperArm, masks.arm.lHand };
				int tracks[std::size(bones)]{};
				bool mapped = true;
				for (int i = 0; i < std::ssize(bones); ++i) {
					int b = bones[i];
					if (b <= 0 || b >= count || !IsValidPoseTransform(last[b])) { mapped = false; break; }
					const auto it = std::find(clip.bone.begin(), clip.bone.end(), b);
					if (it == clip.bone.end()) { mapped = false; break; }
					tracks[i] = static_cast<int>(it - clip.bone.begin());
				}
				if (!mapped) continue;

				int partners[std::extent_v<decltype(SwingPath::clips)>]{};
				int total = 0;
				for (int k = slot + 1; k < std::ssize(path.clips); ++k) {
					if (!moving && (k != slot + 1 || !SwingPath::Pair(slot))) break;
					const auto& other = path.clips[k];
					if (other.graph != graph || other.weapon != req.meleeWeapon || other.left != clip.left ||
						other.frames.empty() || other.bone != clip.bone) continue;
					if (other.seen == clip.seen || (moving && req.poseTime >= other.seen &&
						req.poseTime - other.seen <= std::chrono::milliseconds(150) &&
						std::chrono::abs(clip.seen - other.seen) <= std::chrono::milliseconds(85))) partners[total++] = k;
				}

				for (int f = released ? SwingTail::first : 21; f < SwingTail::last; ++f) {
					int partner = -1;
					auto fit = [&](bool between, float offset) {
						float phase = 0.0f, span = 0.0f, residual = 0.0f;
						for (int j = 0; j < std::ssize(bones); ++j) {
							const auto& a = clip.key(f, tracks[j]);
							const auto& b = clip.key(f + 1, tracks[j]);
							if (!IsValidPoseTransform(a) || !IsValidPoseTransform(b)) { residual = 100.0f; break; }
							auto x = Norm(LoadQ(a.rotation)), y = Norm(LoadQ(b.rotation)), q = Norm(LoadQ(last[bones[j]].rotation));
							if (partner >= 0 && (between || offset > 0.0f)) {
								const auto* next = &path.clips[partner];
								const auto& c = next->key(f, tracks[j]);
								const auto& d = next->key(f + 1, tracks[j]);
								if (!IsValidPoseTransform(c) || !IsValidPoseTransform(d)) { residual = 100.0f; break; }
								const auto z = Norm(LoadQ(c.rotation)), w = Norm(LoadQ(d.rotation));
								x = Slerp(x, between ? y : z, offset);
								y = Slerp(between ? z : y, w, offset);
							}
							const float xy = QDot(x, y), xq = QDot(x, q);
							const float yq = QDot(y, q) * ((xy < 0.0f) == (xq < 0.0f) ? 1.0f : -1.0f);

							const float w = moving && j < 2 ? 0.04f : 1.0f;
							phase += w * (1.0f - std::abs(xy) - std::abs(xq) + yq);
							span += w * 2.0f * (1.0f - std::abs(xy));
							residual += w * 2.0f * (1.0f - std::abs(xq));
						}
						const float u = std::clamp(phase / std::max(span, 1e-6f), 0.0f, 1.0f);
						const float score = residual + u * (u * span - 2.0f * phase);
						if (!between && score < best) {
							best = score;
							path.selected = slot;
							path.partner = partner;
							path.frame = f + u;
							path.mix = offset;
						}
						return std::pair{ u, score };
					};
					fit(false, 0.0f);
					for (int k = 0; k < total && best > 0.0001f; ++k) {
						partner = partners[k];
						const auto [mix, cost] = fit(true, 0.5f);
						if (mix < 0.01f || mix > 0.99f || cost > std::min(0.44f, best + 0.22f)) continue;
						const auto [at, first] = fit(false, mix);
						if (first < best + 0.04f) fit(false, fit(true, at).first);
					}
				}
			}
			path.settled = path.selected >= 0 && path.frame > 43.0f;
			if (best > (moving && outgoing ? 0.11f : 0.18f) || path.settled || path.frame < (released ? 15.0f : 24.0f)) path.selected = -1;
			path.time = path.moving = 0.0f;
			path.error = best;
			return path.selected >= 0;
		}

		float Smooth01(float u);

		void ShowSwing(SwingPath& path, const BoneMaskCache& masks, const RE::hkQsTransform* last, RE::hkQsTransform* pose,
			int count, const ActorPoseRequest& req, float dt)
		{
			using namespace ArmMath;
			const auto& clip = path.clips[path.selected];
			const auto* next = path.mix > 0.0f && path.partner >= 0 ? &path.clips[path.partner] : nullptr;
			const float frame = std::min(59.999f, path.frame + path.time * 30.0f * clip.speed);
			const int f = static_cast<int>(frame);
			const float into = path.error < 0.002f ? 1.0f : Smooth01(path.time / 0.09f);
			const float out = Smooth01((frame - 47.0f) / 13.0f);
			if (req.isMoving || next || SwingPath::Moving(path.selected)) path.moving = std::min(1.0f, path.moving + dt / 0.16f);
			const auto& body = masks.bodyBones.empty() ? masks.validBoneMask : masks.bodyBones;
			for (int track = 0; track < SwingTail::tracks; ++track) {
				const int i = clip.bone[track];
				if (i <= 0 || i >= count || i >= std::ssize(body) || !body[i] || i == masks.camControlIdx) continue;
				const auto& a = clip.key(f, track);
				const auto& b = clip.key(f + 1, track);
				if (!IsValidPoseTransform(a) || !IsValidPoseTransform(b) || !IsValidPoseTransform(last[i]) || !IsValidPoseTransform(pose[i])) continue;
				const bool step = i < std::ssize(masks.lowerBody) && masks.lowerBody[i];
				const float fade = step ? std::max(out, Smooth01(path.moving)) : out;
				if (fade >= 1.0f) continue;
				const float t = frame - f;
				auto q = Slerp(Norm(LoadQ(a.rotation)), Norm(LoadQ(b.rotation)), t);
				const auto* c = next ? &next->key(f, track) : nullptr;
				const auto* d = next ? &next->key(f + 1, track) : nullptr;
				if (c && d) {
					if (!IsValidPoseTransform(*c) || !IsValidPoseTransform(*d)) continue;
					q = Slerp(q, Slerp(Norm(LoadQ(c->rotation)), Norm(LoadQ(d->rotation)), t), path.mix);
				}
				if (into < 1.0f) q = Slerp(Norm(LoadQ(last[i].rotation)), q, into);
				StoreQ(pose[i].rotation, Norm(Slerp(q, Norm(LoadQ(pose[i].rotation)), fade)));
				for (int j = 0; j < 3; ++j) {
					auto& p = pose[i].translation.quad.m128_f32[j];
					float v = std::lerp(a.translation.quad.m128_f32[j], b.translation.quad.m128_f32[j], t);
					if (c && d) v = std::lerp(v, std::lerp(c->translation.quad.m128_f32[j], d->translation.quad.m128_f32[j], t), path.mix);
					p = std::lerp(std::lerp(last[i].translation.quad.m128_f32[j], v, into), p, fade);
				}
			}
		}

		struct HoldRaiseState
		{
			struct Impact
			{
				const void* graph{};
				std::chrono::steady_clock::time_point clip{}, swing{}, start{};
				bool recoil{};
				float duration{}, weight{};
				SwingPath path;
			} impact;
			std::uint32_t token{ 0 }, applied{ 0 };
			float duration{ 0.6f };
			float legDuration{ 0.25f };
			bool cancel{ false };
			bool lower{ false };
			std::chrono::steady_clock::time_point start{}, lastSeen{};
			std::vector<RE::hkQsTransform> source, last, previous;
			std::vector<ArmMath::V3> carry;
			struct Gap { ArmMath::V3 turn, place; };
			std::vector<Gap> hips;
			const void* graph{};
			float sampleTime{};
			bool automatic{}, firstView{}, raising{}, grip{}, fromSwing{};
			bool chainStance{}, chainMoving{};
			RE::NiPoint3 chainPosition{};
			std::uint64_t handledChain{};
			RE::FormID weapon{};
			ActorPoseRequest::MeleePhase phase{ ActorPoseRequest::MeleePhase::off };
		};
		std::mutex g_holdRaiseMutex;
		HoldRaiseState g_holdRaise;
		HoldRaiseState g_holdLower1P;

		struct PrecisionRecoil
		{
			struct Entry
			{
				const void* graph{};
				std::chrono::steady_clock::time_point seen{};
			};
			std::unordered_map<const void*, Entry> clips;
			std::atomic_bool active{};

			static bool Matches(const char* node, const char* file)
			{
				if (node && _strnicmp(node, "Precision_Recoil_", 17) == 0) return true;
				if (!file) return false;
				std::string_view path{ file };
				const auto slash = path.find_last_of("\\/");
				if (slash == std::string_view::npos) return false;
				const auto leaf = path.substr(slash + 1);
				if (leaf.size() < 10 || _stricmp(leaf.data() + leaf.size() - 10, "recoil.hkx") != 0) return false;
				const auto dir = path.substr(0, slash);
				const auto parent = dir.substr(dir.find_last_of("\\/") + 1);
				return parent.size() == 9 && _strnicmp(parent.data(), "Precision", 9) == 0;
			}

			static void Reset(const void* graph)
			{
				for (auto* state : { &g_holdRaise, &g_holdLower1P }) {
					if (state->graph == graph || state->impact.graph == graph) *state = {};
				}
				SwingPath::swungAt.store(0, std::memory_order_relaxed);
			}

			void Begin(const void* clip, const void* graph)
			{
				if (!clip || !graph) return;
				std::lock_guard lock(g_holdRaiseMutex);
				Reset(graph);
				clips[clip] = { graph, std::chrono::steady_clock::now() };
				active.store(true, std::memory_order_release);
			}

			bool End(const void* clip)
			{
				if (!active.load(std::memory_order_acquire)) return false;
				std::lock_guard lock(g_holdRaiseMutex);
				const auto found = clips.find(clip);
				if (found == clips.end()) return false;
				Reset(found->second.graph);
				clips.erase(found);
				active.store(!clips.empty(), std::memory_order_release);
				return true;
			}

			template <class Clip>
			bool Playing(const Clip* clip)
			{
				if (!active.load(std::memory_order_acquire) || !clip ||
					!Matches(clip->name.c_str(), clip->animationName.c_str())) return false;
				std::lock_guard lock(g_holdRaiseMutex);
				const auto it = clips.find(clip);
				if (it == clips.end()) return false;
				it->second.seen = std::chrono::steady_clock::now();
				return true;
			}

			bool Owns(const void* graph)
			{
				if (!active.load(std::memory_order_acquire)) return false;
				std::lock_guard lock(g_holdRaiseMutex);
				const auto now = std::chrono::steady_clock::now();
				for (const auto& pair : clips)
					if (pair.second.graph == graph && now - pair.second.seen < std::chrono::seconds(2)) return true;
				return false;
			}
		};
		PrecisionRecoil g_precisionRecoil;

		int CameraControlBone(const RE::hkbContext& ctx, std::int32_t numBones)
		{
			static const void* s_skel = nullptr;
			static int s_idx = -1;
			if (!ctx.character || !ctx.character->setup) return -1;
			const auto* skel = reinterpret_cast<const HkaSkeletonView*>(ctx.character->setup->animationSkeleton.get());
			if (!skel) return -1;
			if (skel == s_skel) return s_idx;
			s_skel = skel;
			s_idx = -1;
			const auto& bones = skel->bones;
			if (bones.data && bones.size > 0 && bones.size <= 4096) {
				const auto* base = static_cast<const std::uint8_t*>(bones.data);
				for (int i = 0; i < bones.size && i < numBones; ++i) {
					const char* nm = *reinterpret_cast<const char* const*>(base + 0x10 * i);
					if (nm && std::strcmp(nm, "Camera Control") == 0) {
						s_idx = i;
						break;
					}
				}
			}
			if (GetConfig().logDiagnostics) {
				logger::info("Sprint camera ease: Camera Control is bone {} of {}", s_idx, bones.size);
			}
			return s_idx;
		}

		void ApplyCameraBoneEase(const RE::hkbContext& ctx, RE::Actor* actor, const BoneMaskCache& masks, RE::hkQsTransform* pose,
			std::int32_t numBones)
		{
			static bool s_have = false;
			static RE::hkQsTransform s_eased{};
			static std::chrono::steady_clock::time_point s_last{};
			static std::atomic_bool s_logged{ false };
			const auto now = std::chrono::steady_clock::now();
			const float dt = s_have ? std::chrono::duration<float>(now - s_last).count() : 0.0f;
			s_last = now;
			const auto& cfg = GetConfig();
			const int idx = masks.camControlIdx > 0 ? masks.camControlIdx : CameraControlBone(ctx, numBones);
			if (cfg.sprintCameraEase <= 0.001f || idx <= 0 || idx >= numBones || actor->IsInKillMove() || dt > 0.25f) {
				s_have = false;
				return;
			}
			auto& cur = pose[idx];
			const auto& t = cur.translation.quad.m128_f32;
			auto& e = s_eased.translation.quad.m128_f32;
			const float jump = std::sqrt((t[0] - e[0]) * (t[0] - e[0]) + (t[1] - e[1]) * (t[1] - e[1]) + (t[2] - e[2]) * (t[2] - e[2]));
			if (!s_have || jump > 30.0f) {
				s_eased = cur;
				s_have = true;
				return;
			}
			const float a = 1.0f - std::exp(-dt / cfg.sprintCameraEase);
			for (int k = 0; k < 3; ++k) e[k] += (t[k] - e[k]) * a;
			s_eased.rotation = SlerpQuat(s_eased.rotation, cur.rotation, a);
			if (cfg.logDiagnostics && jump > 1.0f && !s_logged.exchange(true)) {
				logger::info("Sprint camera ease: Camera Control eased over {:.2f} s (gap {:.1f} units when first seen)", cfg.sprintCameraEase, jump);
			}
			cur.translation = s_eased.translation;
			cur.rotation = s_eased.rotation;
		}

		float g_sprintLegsShare = 0.0f;
		float g_bashLegs = 0.0f;

		ArmMath::V3 ArmVelocity(ArmMath::Q4 older, ArmMath::Q4 from, ArmMath::Q4 goal, float dt, float limit)
		{
			using namespace ArmMath;
			if (!(dt >= 0.002f && dt <= 0.08f)) return {};
			const auto d = TurnOf(Norm(Mul(from, Conj(older))));
			const auto gap = TurnOf(Norm(Mul(goal, Conj(from))));
			const float n = Len(d);
			if (!(n > 0.0001f && n < 0.75f) || !(Dot(d, gap) > 0.0f)) return {};
			return Scale(d, std::min({ 1.0f / dt, limit / n, Len(gap) * 20.0f / n }));
		}

		bool LightClipPair(const void* graph, std::chrono::steady_clock::time_point now, bool moving)
		{
			unsigned incoming{}, outgoing{};
			std::shared_lock lock(g_mountedFastMutex);
			for (const auto& [clip, active] : g_attackClips) {
				if (!graph || active.lightGraph != graph || active.forward != moving) continue;
				const float age = std::chrono::duration<float>(now - active.lightAt).count();
				const auto side = active.left ? 1u : 2u;
				if (age >= -0.045f && age <= 0.095f) incoming |= side;
				if (age > 0.15f && age <= 3.0f) outgoing |= side;
			}
			return (incoming == 1 && outgoing == 2) || (incoming == 2 && outgoing == 1);
		}

		bool ContinuousArms(const BoneMaskCache& masks, const HoldRaiseState& st, const RE::hkQsTransform* pose, int count,
			float dt, float& peak, float& error)
		{
			using namespace ArmMath;
			if (std::ssize(st.previous) != count || std::ssize(st.last) != count ||
				!LightChain::Continuous(dt, st.sampleTime, 0.0f, 0.0f)) return false;
			for (const auto i : { masks.arm.lClav, masks.arm.lUpperArm, masks.arm.lForearm, masks.arm.lHand,
					masks.arm.rClav, masks.rUpperArmIdx, masks.rForearmIdx, masks.rHandIdx }) {
				if (i <= 0 || i >= count || !IsValidPoseTransform(st.previous[i]) || !IsValidPoseTransform(st.last[i]) || !IsValidPoseTransform(pose[i])) return false;
				const auto last = LoadQ(st.last[i].rotation);
				const auto was = TurnOf(Norm(Mul(last, Conj(LoadQ(st.previous[i].rotation)))));
				const auto step = TurnOf(Norm(Mul(LoadQ(pose[i].rotation), Conj(last))));
				peak = std::max(peak, Len(step));
				error = std::max(error, Len(Sub(step, Scale(was, dt / st.sampleTime))));
			}
			return LightChain::Continuous(dt, st.sampleTime, peak, error);
		}

		void NoteImpactClip(HoldRaiseState::Impact& hit, const void* graph, std::string_view file, std::string_view node,
			std::chrono::steady_clock::time_point now)
		{
			const bool idle = (node == "2HM_Idle" && file.ends_with("2hm_idle.hkx")) ||
				(node == "2HW_Idle" && file.ends_with("2hw_idle.hkx"));
			const bool recoil =
				file.find("2hm_recoil") != std::string_view::npos || file.find("2hw_recoil") != std::string_view::npos;
			if (!graph || (!idle && !recoil)) return;

			if (idle && hit.recoil && (hit.duration > 0.0f ||
				(hit.graph == graph && now - hit.clip < std::chrono::milliseconds(100)))) return;
			if (recoil) {
				hit.path.strike = {};
				if (!hit.recoil && hit.duration > 0.0f) {
					hit.duration = 0.0f;
					hit.swing = now;
				}
			}
			hit.graph = graph;
			hit.clip = now;
			hit.recoil = recoil;
		}

		ArmMath::V3 KneePole(const ArmMath::V3&, const ArmMath::V3&, const ArmMath::V3&);
		float SolveTwoBone(RE::hkQsTransform*, std::int32_t, const SkeletonInfo&, std::int16_t, std::int16_t, std::int16_t,
			const ArmMath::V3&, ArmMath::V3, const ArmMath::Q4&, float, float, float);

		bool ImpactReturn(const RE::hkbContext& ctx, HoldRaiseState& st, const BoneMaskCache& masks, RE::hkQsTransform* pose, int count,
			const ActorPoseRequest& req, const void* graph, bool allowed, float dt)
		{
			using namespace ArmMath;
			using Phase = ActorPoseRequest::MeleePhase;
			auto& hit = st.impact;
			const auto now = req.poseTime;
			auto& path = hit.path;

			if (hit.recoil && !hit.graph && !hit.duration && (req.meleePhase == Phase::draw || req.meleePhase == Phase::swing))
				hit.recoil = false;
			const bool released = SwingPath::Released(now);
			const bool inMotion = (released || SwingPath::Stopped(now)) && (req.isMoving || st.chainMoving || path.RecentMotion(graph, req));
			const bool stopped = inMotion && SwingPath::Stopped(now) &&
				!(req.meleePhase == Phase::draw && (st.phase == Phase::ready || st.phase == Phase::swing));
			const bool contact = hit.recoil && hit.graph == graph &&
				(st.phase == Phase::draw || st.phase == Phase::swing || (st.phase == Phase::ready && released));
			const bool recoiling = contact || (hit.recoil && hit.duration > 0.0f);
			const bool lastFrame = st.phase == Phase::ready && req.meleePhase == Phase::ready;
			const bool early = !recoiling && !hit.duration && (st.phase == Phase::draw || st.phase == Phase::swing || lastFrame) &&
				(hit.graph == graph || (!hit.graph && (req.meleePhase == Phase::ready || stopped))) && (released || stopped);
			const bool finishingDraw = st.phase == Phase::draw && (early || (path.selected >= 0 && hit.duration > 0.0f));
			auto& sample = path.movingStrike;
			if (!inMotion || hit.recoil || sample.release != SwingPath::swungAt.load(std::memory_order_relaxed) ||
				now < sample.time || now - sample.time > std::chrono::milliseconds(215)) sample.slot = -1;
			if (!allowed || req.firstView || !req.meleeWeapon || (req.rightHandType != 5 && req.rightHandType != 6) ||
				(req.meleePhase != Phase::swing && req.meleePhase != Phase::ready && !((recoiling || finishingDraw) && req.meleePhase == Phase::draw)) || dt > 0.135f ||
				(!recoiling && st.phase == Phase::ready && req.meleePhase == Phase::swing)) {
				hit.graph = nullptr;
				hit.swing = {};
				hit.duration = 0.0f;
				path.selected = sample.slot = -1;
				return false;
			}
			if (st.phase == Phase::swing || contact || early) hit.swing = st.lastSeen;
			if (hit.graph == graph && hit.recoil && path.selected >= 0) {
				path.selected = -1;
				hit.duration = 0.0f;
				hit.swing = st.lastSeen;
			}

			const bool movingExit = early && !hit.graph && !hit.recoil;
			if ((hit.graph || movingExit) && !hit.duration) {
				const float age = movingExit ? 0.0f : std::chrono::duration<float>(now - hit.clip).count();
				if ((!movingExit && graph != hit.graph) || age < -0.135f || age > 0.10f || hit.swing == std::chrono::steady_clock::time_point{} ||
					now - hit.swing > std::chrono::milliseconds(200)) {
					hit.graph = nullptr;
				} else {
					auto step = [&](int i) {
						if (i <= 0 || i >= count || !IsValidPoseTransform(st.last[i]) || !IsValidPoseTransform(pose[i])) return 0.0f;
						return Len(TurnOf(Norm(Mul(LoadQ(pose[i].rotation), Conj(LoadQ(st.last[i].rotation))))));
					};
					const auto body = std::max(step(masks.comIdx), step(masks.spineIdx[0]));
					const auto arm = std::max({ step(masks.rUpperArmIdx), step(masks.rForearmIdx), step(masks.rHandIdx) });
					const bool cut = body > 0.80f || (body > 0.35f && arm > 0.95f) || arm > 1.35f;
					const bool abrupt = cut || arm > 0.40f || body > 0.55f;
					const bool leaving = movingExit && inMotion && (stopped || req.meleePhase == Phase::ready);

					bool follow = false;
					bool previousFrame = false;
					if (!hit.recoil && (!movingExit || abrupt || leaving)) {
						if (leaving && sample.slot < 0 && MatchSwing(path, masks, st.last.data(), count, graph, req, false, true)) {
							sample = { st.lastSeen, SwingPath::swungAt.load(std::memory_order_relaxed), path.selected,
								path.partner, path.frame, path.mix, path.error, path.clips[path.selected].speed };
						}
						const bool anchored = sample.slot >= 0 && path.clips[sample.slot].graph == graph &&
							path.clips[sample.slot].weapon == req.meleeWeapon && sample.time <= st.lastSeen;
						const auto projected = anchored ? sample.frame + std::chrono::duration<float>(st.lastSeen - sample.time).count() * 30.0f * sample.rate : 0.0f;
						const bool live = movingExit && MatchSwing(path, masks, pose, count, graph, req, true, leaving);

						const auto drift = std::abs(path.frame - projected - dt * 30.0f * sample.rate);
						const auto sameClip = [&](int slot) { return slot >= 0 && (slot == sample.slot || slot == sample.partner); };
						const bool inStep = drift <= 1.0f && sample.partner >= 0 && sameClip(path.selected) &&
							(path.partner < 0 || sameClip(path.partner));
						const bool continuing = live && (!anchored || inStep || (drift <= 2.0f &&
							path.error < std::max(0.012f, sample.error + 0.009f)));
						if (continuing) {
							path.selected = -1;
						} else if (anchored && projected <= 43.0f) {
							path.selected = sample.slot;
							path.partner = sample.partner;
							path.mix = sample.mix;
							path.error = sample.error;
							path.frame = projected;
							path.time = path.moving = 0.0f;
							follow = true;
							previousFrame = sample.time != st.lastSeen;
						} else {
							follow = MatchSwing(path, masks, st.last.data(), count, graph, req, false, inMotion);

							if (!follow && early && (abrupt || leaving) && (!path.settled || path.error > 0.18f || leaving) &&
								st.sampleTime > 0.0f && st.sampleTime <= 0.10f && std::ssize(st.previous) == count &&
								MatchSwing(path, masks, st.previous.data(), count, graph, req, false, inMotion)) {
								path.frame += st.sampleTime * 30.0f * path.clips[path.selected].speed;
								follow = previousFrame = path.frame <= 43.0f;
								if (follow) path.error = std::max(0.003f, path.error);
								else path.selected = -1;
							}
						}
					}
					const bool easeIdle = !movingExit && cut && (st.phase != Phase::draw || early) &&
						age <= 0.065f && now - hit.swing <= std::chrono::milliseconds(130);
					if (follow || hit.recoil || easeIdle) {
						sample.slot = -1;
						st.source.clear();
						hit.weight = 0.0f;
						if (!follow) path.selected = -1;
						else {
							if (inMotion && (req.isMoving || st.chainMoving)) path.moving = 1.0f;
							path.strike = { graph, req.meleeWeapon, now, path.clips[path.selected].left, path.frame / 30.0f };
						}
						hit.duration = follow ? (60.0f - path.frame) / (30.0f * path.clips[path.selected].speed) :
							hit.recoil ? std::clamp(dt * 4.0f, 0.165f, 0.26f) : path.settled ? 0.205f : std::clamp(0.24f + 0.12f * body, 0.32f, 0.56f);
						hit.start = now - std::chrono::duration_cast<std::chrono::steady_clock::duration>(
							std::chrono::duration<float>(0.5f * std::min(dt, 0.04f)));
						hit.graph = nullptr;
						if (GetConfig().logDiagnostics) {
							static std::atomic_uint logged{};
							if (logged.fetch_add(1) < 420) logger::info("Two-handed recovery: {} type={} body={:.2f} arm={:.2f} dt={:.3f} duration={:.3f} slot={} frame={:.1f} movingExit={} previous={} motion={} stop={} mix={:.2f}",
								follow ? "follow-through" : hit.recoil ? "recoil" : "idle cut",
								req.rightHandType, body, arm, dt, hit.duration, path.selected, follow ? path.frame : 0.0f, movingExit, previousFrame, inMotion, stopped, follow ? path.mix : 0.0f);
						}
					}
				}
			}
			if (!hit.duration) return false;
			hit.graph = nullptr;
			if (path.selected >= 0) {
				path.time += std::min(dt, 0.085f);
				if (path.time >= hit.duration) {
					hit.duration = 0.0f;
					path.selected = -1;
					return false;
				}
				const auto& previous = dt == 0.0f && path.time > 0.0f && std::ssize(st.previous) == count ? st.previous : st.last;
				ShowSwing(path, masks, previous.data(), pose, count, req, dt);
				return true;
			}
			const float t = std::chrono::duration<float>(now - hit.start).count() / hit.duration;
			if (t >= 1.0f || t < 0.0f || hit.weight >= 1.0f) {
				hit.duration = 0.0f;
				return false;
			}

			constexpr float ramp = 0.16f;
			const float u = std::min(t, 1.0f - t);
			const float share = (u < ramp ? 0.5f * u * u / ramp : u - 0.5f * ramp) / (1.0f - ramp);
			const float next = t < 0.5f ? share : 1.0f - share;
			const float w = std::clamp((next - hit.weight) / (1.0f - hit.weight), 0.0f, 1.0f);
			hit.weight = next;
			SkeletonInfo sk{};
			const auto& l = masks.arm;
			auto model = [&](const RE::hkQsTransform* p, int i, Xf& x) {
				return i > 0 && i < count && IsValidPoseTransform(p[i]) && ModelTransform(p, count, sk.parents, i, x);
			};
			auto grip = [&](const RE::hkQsTransform* p, V3& at) {
				Xf r{}, h{};
				if (!model(p, masks.rHandIdx, r) || !model(p, l.lHand, h)) return false;
				at = Rot(Conj(r.q), Sub(h.t, r.t));
				return Len(at) < 32.0f;
			};
			V3 was{}, to{};
			const bool together = w > 0.0f && GetSkeletonInfo(ctx, count, sk) && grip(st.last.data(), was) && grip(pose, to);
			const auto& body = masks.bodyBones.empty() ? masks.validBoneMask : masks.bodyBones;
			for (int i = 1; i < count && i < std::ssize(body); ++i) {
				if (!body[i] || i == masks.camControlIdx || !IsValidPoseTransform(st.last[i]) || !IsValidPoseTransform(pose[i])) continue;
				StoreQ(pose[i].rotation, Norm(Slerp(Norm(LoadQ(st.last[i].rotation)), Norm(LoadQ(pose[i].rotation)), w)));
				auto& p = pose[i].translation.quad.m128_f32;
				for (int a = 0; a < 3; ++a) p[a] = std::lerp(st.last[i].translation.quad.m128_f32[a], p[a], w);
			}

			Xf r{}, h{}, elbow{}, upper{};
			if (together && model(pose, masks.rHandIdx, r) && model(pose, l.lHand, h) &&
				model(pose, l.lForearm, elbow) && model(pose, l.lUpperArm, upper)) {
				const auto goal = Add(r.t, Rot(r.q, Add(Scale(was, 1.0f - w), Scale(to, w))));
				const float d = Len(Sub(h.t, goal));
				if (d > 0.1f && d < 30.0f)
					SolveTwoBone(pose, count, sk, l.lUpperArm, l.lForearm, l.lHand, goal, KneePole(upper.t, elbow.t, h.t), h.q, 0.02f, -1000.0f, -1.0f);
			}
			return true;
		}

		void ApplyHoldRaise(const RE::hkbContext& ctx, const BoneMaskCache& masks, RE::hkQsTransform* pose, int count, const ActorPoseRequest& req, const void* graph)
		{
			using namespace ArmMath;
			using Phase = ActorPoseRequest::MeleePhase;
			const bool linked = req.chainSwing && !masks.isFirstPerson && req.meleePhase == Phase::draw;
			const bool freshClip = linked && LightClipPair(graph, req.poseTime, req.isMoving);
			std::lock_guard lk(g_holdRaiseMutex);
			auto& st = masks.isFirstPerson ? g_holdLower1P : g_holdRaise;
			const auto now = req.poseTime;
			const float dt = std::chrono::duration<float>(now - st.lastSeen).count();
			const bool freshLast = st.graph == graph && std::ssize(st.last) == count && dt >= 0.0f && dt < 0.15f;
			const bool continuous = freshLast && st.weapon == req.meleeWeapon && st.firstView == req.firstView;
			const bool smooth = GetConfig().smoothTransitions && continuous && req.meleePhase != Phase::off && st.phase != Phase::off;
			if (!smooth || req.firstView || req.meleePhase == Phase::hold) st.impact.path.strike = {};
			const bool entering = (st.phase == Phase::ready && req.meleePhase != Phase::ready) ||
				(st.phase == Phase::swing && req.meleePhase == Phase::draw);
			const bool edge = smooth && (entering || (st.phase != Phase::ready && req.meleePhase == Phase::ready));
			if (!freshLast || (st.automatic && !smooth)) st.source.clear();
			if (st.grip && req.isAttacking && (st.applied != st.token || !st.source.empty())) {
				st.applied = st.token;
				st.grip = false;
				st.source.clear();
			}
			const bool requested = st.cancel || st.applied != st.token;

			const bool afterSwing = !masks.isFirstPerson && st.impact.duration > 0.0f && !st.impact.recoil;
			const bool recovering = !masks.isFirstPerson && ImpactReturn(ctx, st, masks, pose, count, req, graph,
				smooth && !requested && (st.source.empty() || st.automatic), dt);
			bool quick = !recovering && !requested && edge && (st.source.empty() || st.automatic || (entering && st.lower));

			if (quick && !entering && !masks.isFirstPerson && !req.firstView &&
				(st.phase == Phase::swing || st.phase == Phase::draw) &&
				(req.rightHandType == 5 || req.rightHandType == 6) && MatchSwing(st.impact.path, masks, pose, count, graph, req, true, req.isMoving || st.chainMoving || st.impact.path.RecentMotion(graph, req))) {
				st.impact.path.selected = -1;
				quick = false;
			}

			if (quick && entering && linked && !req.firstView) {
				float peak = 0.0f, error = 0.0f;
				const bool between = st.phase == Phase::swing && req.meleePhase == Phase::draw;
				const float dx = req.groundPosition.x - st.chainPosition.x;
				const float dy = req.groundPosition.y - st.chainPosition.y;
				const bool aligned = req.isMoving == st.chainMoving && (!req.isMoving ||
					(req.trackFeet && LightChain::Forward(dx, dy, req.groundHeading, dt)));
				const bool allowed = aligned && between && st.source.empty() && LightChain::Admit(req.chainSwing, st.handledChain,
					req.chainBlend, req.chainStance, st.chainStance, freshClip);
				const bool clear = allowed && ContinuousArms(masks, st, pose, count, dt, peak, error);
				st.handledChain = req.chainSwing;
				if (clear && GetConfig().smoothLightChains) quick = false;
				if (GetConfig().logDiagnostics) {
					static std::atomic_uint logged{};
					if (logged.fetch_add(1) < 48) logger::info("Light chain: id={} moving={} aligned={} clip={} blend={:.3f} dt={:.4f} step={:.3f} error={:.3f} pass={} fade={}",
						req.chainSwing, req.isMoving, aligned, freshClip, req.chainBlend, dt, peak, error, clear, quick);
				}
			}
			if (quick && entering && !st.source.empty() && st.automatic && st.fromSwing &&
				st.phase == Phase::swing && req.meleePhase == Phase::draw) quick = false;
			if (requested || quick) {
				const bool start = !st.cancel;
				const bool wasActive = !st.source.empty();
				st.automatic = quick;
				st.fromSwing = quick && afterSwing && entering && req.meleePhase != Phase::hold;
				if (quick || !start) st.raising = false;
				if (quick) {
					st.duration = st.fromSwing ? 0.31f : entering ? 0.060f : 0.085f;
					st.legDuration = st.fromSwing ? st.duration : 0.0f;
					st.lower = false;
					st.grip = false;
				}
				st.applied = st.token;
				st.cancel = false;
				st.source.clear();
				st.carry.clear();
				st.hips.clear();
				if (freshLast && (start || wasActive)) {
					st.source = st.last;
					st.start = now;
					if (st.grip && st.duration <= 0.10f) {
						st.start -= std::chrono::duration_cast<std::chrono::steady_clock::duration>(
							std::chrono::duration<float>(std::min(dt, 0.025f)));
					}
					if (!start) {
						st.duration = smooth ? 0.085f : 0.18f;
						st.legDuration = req.isMoving ? 0.0f : st.duration;
					}
					if (smooth && std::ssize(st.previous) == count) {
						st.carry.resize(count);
						for (int i = 1; i < std::min<int>(count, static_cast<int>(masks.armsOnly.size())); ++i) {
							if (!masks.armsOnly[i] || !IsValidPoseTransform(st.previous[i]) || !IsValidPoseTransform(st.last[i]) || !IsValidPoseTransform(pose[i])) continue;
							st.carry[i] = ArmVelocity(LoadQ(st.previous[i].rotation), LoadQ(st.last[i].rotation), LoadQ(pose[i].rotation), st.sampleTime, masks.isFirstPerson ? 2.0f : 4.0f);
						}
					}
					if (start && st.grip && req.isSprinting && !masks.isFirstPerson) {
						const float on = std::ssize(st.previous) == count && st.sampleTime > 0.0f ? std::min(dt / st.sampleTime, 2.0f) : 0.0f;
						st.hips.resize(count);
						for (int i = 1; i < count; ++i) {
							if (!IsValidPoseTransform(st.last[i]) || !IsValidPoseTransform(pose[i])) continue;
							auto was = LoadQ(st.last[i].rotation);
							if (on > 0.0f && IsValidPoseTransform(st.previous[i]))
								was = Mul(was, TurnBy(Scale(TurnOf(Norm(Mul(Conj(LoadQ(st.previous[i].rotation)), was))), on)));
							st.hips[i].turn = TurnOf(Norm(Mul(was, Conj(LoadQ(pose[i].rotation)))));
							const auto &a = st.last[i].translation.quad.m128_f32, &b = pose[i].translation.quad.m128_f32;
							st.hips[i].place = { a[0] - b[0], a[1] - b[1], a[2] - b[2] };
						}
					}
				}
				static std::atomic_int s_logged{ 0 };
				if (!quick && GetConfig().logDiagnostics && s_logged.fetch_add(1) < 120) {
					logger::info("Hold transition: {} ({:.2f} s, source pose {}{})", !start ? "released during the raise" : st.lower ? "lowered" : "started", st.duration,
						st.source.empty() ? "missing" : "taken", masks.isFirstPerson ? ", first person" : "");
				}
			}
			if (!st.source.empty() && std::ssize(st.source) == count) {
				const float el = std::chrono::duration<float>(now - st.start).count();
				const float tu = el / std::max(0.05f, st.duration);
				if (!masks.isFirstPerson && !st.fromSwing && req.isMoving && req.rightHandType >= 0 && req.rightHandType <= 6) st.legDuration = 0.0f;
				const float tl = st.legDuration > 0.0f ? el / st.legDuration : 1.0f;
				if (tu >= 1.0f && tl >= 1.0f) {
					st.source.clear();
				} else {
					auto ease = [](float t) { t = std::clamp(t, 0.0f, 1.0f); return t * t * t * (t * (6.0f * t - 15.0f) + 10.0f); };
					auto through = [&](float t) {
						if (!st.fromSwing) return ease(t);
						t = std::clamp(t, 0.0f, 1.0f);
						constexpr float ramp = 0.17f;
						const float u = std::min(t, 1.0f - t);
						const float p = (u < ramp ? 0.5f * u * u / ramp : u - 0.5f * ramp) / (1.0f - ramp);
						return t < 0.5f ? p : 1.0f - p;
					};
					const float wu = through(tu), wl = through(tl);
					const float tail = std::max(0.0f, 1.0f - el / std::min(0.11f, st.duration));
					const float drift = smooth ? el * tail * tail : 0.0f;
					for (int i = 1; i < count; ++i) {
						if (i >= std::ssize(masks.validBoneMask) || !masks.validBoneMask[i]) continue;
						if (masks.isFirstPerson && i == masks.camControlIdx) continue;
						const float w = (i < std::ssize(masks.upperBody) && masks.upperBody[i]) ? wu : wl;
						if (std::ssize(st.hips) == count && !(i < std::ssize(masks.upperBody) && masks.upperBody[i])) {
							if (!IsValidPoseTransform(pose[i])) continue;
							const auto turn = TurnBy(Scale(st.hips[i].turn, 1.0f - wu));
							const auto place = Scale(st.hips[i].place, 1.0f - wu);
							StoreQ(pose[i].rotation, Norm(Mul(turn, LoadQ(pose[i].rotation))));
							auto& at = pose[i].translation.quad.m128_f32;
							at[0] += place.x;
							at[1] += place.y;
							at[2] += place.z;
							continue;
						}
						if (w >= 0.999f) continue;
						const auto& from = st.source[i];
						if (!IsValidPoseTransform(from) || !IsValidPoseTransform(pose[i])) continue;
						if (st.fromSwing && req.isMoving && i < std::ssize(masks.lowerBody) && masks.lowerBody[i]) continue;
						if (st.automatic && !st.fromSwing && (i >= std::ssize(masks.armsOnly) || !masks.armsOnly[i])) continue;
						auto rotation = from.rotation;
						if (drift > 0.0f && i < std::ssize(st.carry) && Dot(st.carry[i], st.carry[i]) > 0.0f)
							StoreQ(rotation, Norm(Mul(TurnBy(Scale(st.carry[i], drift)), LoadQ(rotation))));
						pose[i].rotation = SlerpQuat(rotation, pose[i].rotation, w);
						if (st.automatic && !st.fromSwing) continue;
						for (int axis = 0; axis < 3; ++axis) {
							auto& position = pose[i].translation.quad.m128_f32[axis];
							position = std::lerp(from.translation.quad.m128_f32[axis], position, w);
						}
					}
				}
			}
			if (!continuous) {
				st.previous.clear();
				st.sampleTime = 0.0f;
				st.carry.clear();
			} else if (dt > 0.0f) {
				st.previous.swap(st.last);
				st.sampleTime = dt;
			}
			st.last.assign(pose, pose + count);
			st.lastSeen = now;
			st.graph = graph;
			st.weapon = req.meleeWeapon;
			st.chainStance = req.chainStance && (!req.isMoving || req.trackFeet);
			st.chainMoving = req.isMoving;
			st.chainPosition = req.groundPosition;
			st.firstView = req.firstView;
			st.phase = req.meleePhase;
		}

		void ApplyDodgeExitFade(const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			static std::vector<RE::hkQsTransform> s_last;
			static std::chrono::steady_clock::time_point s_lastDodge{}, s_fadeStart{};
			static bool s_wasDodging = false, s_fading = false, s_shortened = false;
			static float s_dur = 0.30f;
			const auto now = std::chrono::steady_clock::now();
			if (PlayerStep::PoseActive() || req.dodgeFromSneak) {
				s_wasDodging = s_fading = false;
				return;
			}
			if (req.dodgeActive) {
				s_last.assign(pose, pose + numBones);
				s_lastDodge = now;
				s_wasDodging = true;
				s_fading = false;
				return;
			}
			if (s_wasDodging) {
				s_wasDodging = false;

				const bool cutByJump = Dodge::EndedForJump();
				s_fading = now - s_lastDodge < std::chrono::milliseconds(200) && std::ssize(s_last) == numBones &&
					(cutByJump || (!(req.dodgeUseRoll && req.dodgeBlendOutStart >= 0.0f) && !req.dodgeIsSlide));
				s_fadeStart = now;
				s_shortened = false;
				s_dur = cutByJump ? 0.20f : req.dodgeUseRoll ? 0.30f : 0.10f;
				static std::atomic_int s_logged{ 0 };
				if (GetConfig().logDiagnostics && s_logged.fetch_add(1) < 40) {
					logger::info("Dodge exit: last dodge pose {} into the graph pose over {:.2f} s (final pose, in air={})",
						s_fading ? "fades" : "NOT kept, no fade", s_dur, req.isInAir);
				}
			}
			if (!s_fading) return;
			const float elapsed = std::chrono::duration<float>(now - s_fadeStart).count();
			if (req.isAttacking && !s_shortened) {
				s_shortened = true;
				s_dur = std::min(s_dur, elapsed + 0.10f);
			}
			const float t = elapsed / std::max(0.04f, s_dur);
			if (t >= 1.0f) {
				s_fading = false;
				return;
			}
			const float w = t * t * (3.0f - 2.0f * t);
			for (std::int32_t i = 1; i < numBones; ++i) {
				if (i >= std::ssize(masks.validBoneMask) || !masks.validBoneMask[i]) continue;
				const auto& from = s_last[i];
				if (!IsValidPoseTransform(from) || !IsValidPoseTransform(pose[i])) continue;
				pose[i].rotation = SlerpQuat(from.rotation, pose[i].rotation, w);
				for (int axis = 0; axis < 3; ++axis) {
					auto& position = pose[i].translation.quad.m128_f32[axis];
					position = std::lerp(from.translation.quad.m128_f32[axis], position, w);
				}
			}
		}

		void ApplyTorchArmSteady(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose,
			std::int32_t numBones)
		{
			static float s_w = 0.0f;
			static std::chrono::steady_clock::time_point s_last{};
			const auto now = std::chrono::steady_clock::now();
			const float dt = std::clamp(std::chrono::duration<float>(now - s_last).count(), 0.0f, 0.1f);
			s_last = now;
			const bool sprint = req.isSprinting || DualMounted::HoldGait() >= 2;
			const bool want = GetConfig().steadyTorchArm && req.leftHandType == 11 && (req.isInAir ? PlainJumps::Shown() : sprint && !g_otherSprint.load(std::memory_order_relaxed)) && !req.isSwimming &&
				!req.isMounted && !req.dodgeActive && !req.poseBusy && req.playableRace;
			const float target = want ? (req.isInAir ? 1.0f : 0.75f) : 0.0f;
			const float step = dt / 0.20f;
			s_w = s_w < target ? std::min(target, s_w + step) : std::max(target, s_w - step);
			if (s_w <= 0.001f) return;
			thread_local std::vector<std::uint8_t> tl_mask;
			thread_local std::vector<RE::hkQsTransform> tl_pose;
			tl_mask = masks.armBonesL;
			if (masks.arm.lClav > 0 && masks.arm.lClav < std::ssize(tl_mask)) tl_mask[masks.arm.lClav] = 1;
			tl_pose.assign(pose, pose + numBones);
			constexpr const char* kClip = "Animations\\Torch_SprintForward.hkx";
			const bool a = SampleClipIntoPose(ctx, kClip, 0.10f, 1.0f, &tl_mask, tl_pose.data(), numBones);
			const bool b = a && SampleClipIntoPose(ctx, kClip, 0.40f, 0.5f, &tl_mask, tl_pose.data(), numBones);
			static std::atomic_bool s_logged{ false };
			if (GetConfig().logDiagnostics && !s_logged.exchange(true)) {
				logger::info("Torch arm: steady pose from {} (sampled {})", kClip, a && b);
			}
			if (!(a && b)) return;
			const float w = s_w * s_w * (3.0f - 2.0f * s_w);
			for (std::int32_t i = 1; i < numBones && i < std::ssize(tl_mask); ++i) {
				if (!tl_mask[i] || !IsValidPoseTransform(tl_pose[i]) || !IsValidPoseTransform(pose[i])) continue;
				pose[i].rotation = SlerpQuat(pose[i].rotation, tl_pose[i].rotation, w);
				for (int k = 0; k < 3; ++k) {
					auto& t = pose[i].translation.quad.m128_f32[k];
					t = std::lerp(t, tl_pose[i].translation.quad.m128_f32[k], w);
				}
			}
		}

		CastAim::Bones CastBones(const BoneMaskCache& masks, const SkeletonInfo& sk, std::int32_t numBones, const ActorPoseRequest& req)
		{
			CastAim::Bones bones{};
			bones.rig.n = numBones;
			bones.rig.parent = sk.parents;
			for (int i = 0; i < 3; ++i) bones.spine[i] = masks.spineIdx[i];
			bones.neck = masks.neckIdx;
			bones.head = masks.headIdx;
			bones.arm[0] = { masks.arm.lClav, masks.arm.lUpperArm, masks.arm.lForearm, masks.arm.lHand, masks.arm.lPauldron };
			bones.arm[1] = { masks.arm.rClav, masks.rUpperArmIdx, masks.rForearmIdx, masks.rHandIdx, masks.arm.rPauldron };
			for (auto& arm : bones.arm) {
				if (arm.pauldron >= numBones) arm.pauldron = -1;
			}
			if (req.leftHandType == 8) bones.staff[0] = masks.heldIdx[0];
			if (req.rightHandType == 8) bones.staff[1] = masks.heldIdx[1];
			return bones;
		}

		void ReadBones(const RE::hkQsTransform* pose, std::int32_t numBones, std::vector<StepCore::Bone>& out)
		{
			out.resize(static_cast<std::size_t>(numBones));
			for (std::int32_t i = 0; i < numBones; ++i) {
				const auto& q = pose[i].rotation.vec.quad.m128_f32;
				const auto& t = pose[i].translation.quad.m128_f32;
				out[i] = { { q[0], q[1], q[2], q[3] }, { t[0], t[1], t[2] } };
			}
		}

		bool RestBones(const SkeletonInfo& sk, std::int32_t numBones, std::vector<StepCore::Bone>& out)
		{
			if (!sk.refPose || sk.numRef < numBones) return false;
			ReadBones(sk.refPose, numBones, out);
			return true;
		}

		void ApplyCastAhead(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			struct Seen
			{
				float chest[2]{}, lean[2]{}, head[2]{}, side[2][2]{}, sideFrames[2]{}, step[2]{}, last[2]{}, time{ 0.0f }, frames{ 0.0f }, most{ 0.0f };
				bool any{ false };
			};
			static CastAim::AheadState s_state;
			static Seen s_seen;
			static std::chrono::steady_clock::time_point s_last{};
			const auto now = std::chrono::steady_clock::now();
			const float dt = std::clamp(std::chrono::duration<float>(now - s_last).count(), 0.0f, 0.1f);
			const bool gap = now - s_last > std::chrono::milliseconds(500);
			s_last = now;
			const auto& cfg = GetConfig();
			if (req.poseTaken || !req.playableRace || gap) {
				s_state = {};
				s_seen = {};
				if (!gap) return;
			}
			static bool s_ran = false;
			if (!req.isInAir) s_ran = req.castMoves;
			if (!req.castShows && s_state.cast <= 0.0f) return;
			if (s_state.cast <= 0.0f) s_state.move = s_ran ? 1.0f : 0.0f;
			const bool aims[2]{ (req.castHands & 1) != 0, (req.castHands & 2) != 0 };
			s_state.strength = std::clamp(cfg.castArmAimStrength * 0.01f, 0.0f, 1.0f);
			s_state.Step(req.castShows, aims, req.castMoves, req.isInAir, req.castTurns && !req.poseBusy && !req.isMounted, req.castQuick || req.poseBusy || req.isMounted, dt, req.castHeadFree);
			if (s_state.cast <= 0.0f) {
				static int s_logs = 0;
				if (cfg.logDiagnostics && s_seen.any && s_logs++ < 150) {
					const float n = std::max(1.0f, s_seen.frames);
					const auto arm = [&](int s, int k) { return s_seen.side[s][k] / std::max(1.0f, s_seen.sideFrames[s]); };
					logger::info("Cast on the move: {:.2f} s, weight {:.2f}, + is left: chest {:.0f} -> {:.0f} deg, leaning right {:.0f} -> {:.0f}, head {:.0f} -> {:.0f}, left arm {} {:.0f} -> {:.0f}, right arm {} {:.0f} -> {:.0f}; chest at most {:.1f} deg in a frame (graph {:.1f})",
						s_seen.time, s_seen.most, s_seen.chest[0] / n, s_seen.chest[1] / n, s_seen.lean[0] / n, s_seen.lean[1] / n, s_seen.head[0] / n, s_seen.head[1] / n,
						s_seen.sideFrames[0] > 0.0f ? "casting" : "free", arm(0, 0), arm(0, 1), s_seen.sideFrames[1] > 0.0f ? "casting" : "free", arm(1, 0), arm(1, 1),
						s_seen.step[1], s_seen.step[0]);
				}
				s_seen = {};
				return;
			}
			if (s_state.Weight() <= 0.0f) return;
			SkeletonInfo sk{};
			if (masks.isFirstPerson || !GetSkeletonInfo(ctx, numBones, sk) || !sk.parents) return;
			const CastAim::Bones bones = CastBones(masks, sk, numBones, req);
			thread_local std::vector<StepCore::Bone> tl_bones, tl_rest;
			if (!bones.Valid() || !RestBones(sk, numBones, tl_rest)) return;
			const int turned[]{ bones.spine[0], bones.spine[1], bones.spine[2], bones.neck, bones.head, bones.arm[0].upper, bones.arm[0].pauldron, bones.arm[1].upper, bones.arm[1].pauldron };
			for (const int i : turned) {
				if (i > 0 && !IsValidPoseTransform(pose[i])) return;
			}
			ReadBones(pose, numBones, tl_bones);
			CastAim::AheadResult r{};
			if (!CastAim::CastAhead(tl_bones.data(), tl_rest.data(), bones, s_state, r)) return;
			for (const int i : turned) {
				if (i <= 0) continue;
				const auto& q = tl_bones[i].q;
				if (!std::isfinite(q.x + q.y + q.z + q.w)) return;
			}
			for (const int i : turned) {
				if (i <= 0) continue;
				const auto& q = tl_bones[i].q;
				auto& out = pose[i].rotation.vec.quad.m128_f32;
				out[0] = q.x;
				out[1] = q.y;
				out[2] = q.z;
				out[3] = q.w;
			}
			if (!cfg.logDiagnostics) return;
			for (int k = 0; k < 2; ++k) {
				if (s_seen.any) s_seen.step[k] = std::max(s_seen.step[k], std::abs(StepCore::WrapPi((r.chest[k] - s_seen.last[k]) * CastAim::kDeg)) / CastAim::kDeg);
				s_seen.last[k] = r.chest[k];
			}
			s_seen.any = true;
			s_seen.time += dt;
			s_seen.most = std::max(s_seen.most, s_state.Weight());
			if (s_state.Weight() < 0.95f * s_state.strength) return;
			s_seen.frames += 1.0f;
			for (int k = 0; k < 2; ++k) {
				s_seen.chest[k] += r.chest[k];
				s_seen.lean[k] += r.lean[k];
				s_seen.head[k] += r.head[k];
			}
			for (int s = 0; s < 2; ++s) {
				if (!aims[s] || r.out[s] < 0.9f) continue;
				s_seen.sideFrames[s] += 1.0f;
				for (int k = 0; k < 2; ++k) s_seen.side[s][k] += r.side[s][k];
			}
		}

		void ApplyCastArmAim(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose,
			std::int32_t numBones)
		{
			struct Seen
			{
				float furthest[2]{}, before[2]{}, after[2]{}, aim[2]{}, turn[2]{}, last[2]{}, high[2]{}, side[2]{};
				bool staff[2]{};
				float step{ 0.0f }, back{ 0.0f }, lean{ 0.0f }, time{ 0.0f };
				float lookAim{ 0.0f }, eyes[2]{}, aside[2]{}, bend{ 0.0f }, lookStep{ 0.0f }, lookFor{ -1.0f };
				StepCore::Q4 head{};
				bool headKnown{ false };
				int hands{ 0 }, frames{ 0 };
			};
			static CastAim::State s_state;
			static Seen s_seen;
			static std::chrono::steady_clock::time_point s_last{};
			const auto now = std::chrono::steady_clock::now();
			const float dt = std::clamp(std::chrono::duration<float>(now - s_last).count(), 0.0f, 0.1f);
			const bool gap = now - s_last > std::chrono::milliseconds(500);
			s_last = now;
			const auto& cfg = GetConfig();
			if (gap) {
				s_state = {};
				s_seen = {};
			}
			const bool was = s_state.Active();
			const bool want[2]{ !req.poseBusy && (req.castHands & 1) != 0, !req.poseBusy && (req.castHands & 2) != 0 };
			if (!was && !want[0] && !want[1]) return;

			if (req.poseTaken || !req.playableRace) {
				s_state = {};
				s_seen = {};
				return;
			}
			const float target[2]{ req.castAim, req.castAim };
			s_state.Step(want, req.castDual, !req.isAttacking, target, dt, req.castLook, req.castAside, req.castQuick || req.poseBusy, req.poseBusy);
			if (!s_state.Active()) {
				static std::atomic_int s_logs{ 0 };
				if (was && cfg.logDiagnostics && s_seen.frames > 0 && s_logs.fetch_add(1) < 150) {
					for (int s = 0; s < 2; ++s) {
						if (!(s_seen.hands & (1 << s))) continue;
						logger::info("Cast arm {}: {:.2f} s, furthest out {:.2f} at aim {:.0f}: arm {:.0f} -> {:.0f} deg, turned {:.0f}; back {:.0f}, lean {:.0f}; largest change in a frame {:.1f} deg",
							s == 0 ? "left" : "right", s_seen.time, s_seen.furthest[s], s_seen.aim[s], s_seen.before[s], s_seen.after[s], s_seen.turn[s], s_seen.back, s_seen.lean, s_seen.step);
					}
					for (int s = 0; s < 2; ++s) {
						if (s_seen.staff[s]) logger::info("Cast staff {}: at most {:.0f} deg above or below the aim and {:.0f} to the side", s == 0 ? "left" : "right", s_seen.high[s], s_seen.side[s]);
					}
					if (s_seen.lookFor >= 0.0f) {
						logger::info("Cast head: at aim {:.0f} deg up the eyes {:.0f} -> {:.0f} up, {:.0f} -> {:.0f} to the left, bent {:.0f} back against the chest; at most {:.1f} deg in a frame",
							s_seen.lookAim, s_seen.eyes[0], s_seen.eyes[1], s_seen.aside[0], s_seen.aside[1], s_seen.bend, s_seen.lookStep);
					}
				}
				s_seen = {};
				return;
			}

			SkeletonInfo sk{};
			if (masks.isFirstPerson || !GetSkeletonInfo(ctx, numBones, sk) || !sk.parents) return;
			const CastAim::Bones bones = CastBones(masks, sk, numBones, req);
			static std::atomic_bool s_missing{ false };
			if (!bones.Valid()) {
				if (!s_missing.exchange(true)) logger::info("Cast arm: this skeleton has no such arm or spine bones, left as it is");
				return;
			}
			thread_local std::vector<StepCore::Bone> tl_bones, tl_rest;
			ReadBones(pose, numBones, tl_bones);
			const int turned[]{ bones.spine[0], bones.spine[1], bones.spine[2], bones.neck, bones.head, bones.arm[0].clavicle, bones.arm[0].upper, bones.arm[0].hand, bones.arm[0].pauldron,
				bones.arm[1].clavicle, bones.arm[1].upper, bones.arm[1].hand, bones.arm[1].pauldron };
			for (const int i : turned) {
				if (i > 0 && !IsValidPoseTransform(pose[i])) return;
			}
			CastAim::Input in{};
			in.strength = std::clamp(cfg.castArmAimStrength * 0.01f, 0.0f, 1.0f);
			in.inPose = req.isMounted ? 0.0f : req.castGraphPitch;
			if (RestBones(sk, numBones, tl_rest)) in.rest = tl_rest.data();
			CastAim::Result r{};
			if (!CastAim::Apply(tl_bones.data(), bones, s_state, in, r)) return;
			for (const int i : turned) {
				if (i <= 0) continue;
				const auto& q = tl_bones[i].q;
				if (!std::isfinite(q.x) || !std::isfinite(q.y) || !std::isfinite(q.z) || !std::isfinite(q.w)) return;
			}
			for (const int i : turned) {
				if (i <= 0) continue;
				const auto& q = tl_bones[i].q;
				auto& out = pose[i].rotation.vec.quad.m128_f32;
				out[0] = q.x;
				out[1] = q.y;
				out[2] = q.z;
				out[3] = q.w;
			}
			if (!cfg.logDiagnostics) return;
			s_seen.time += dt;
			if (s_state.eyes > 0.0f) {
				const StepCore::Q4 head = s_state.headShown;
				if (s_seen.headKnown) s_seen.lookStep = std::max(s_seen.lookStep, 2.0f * std::acos(std::min(1.0f, std::abs(StepCore::QDot(head, s_seen.head)))) / CastAim::kDeg);
				s_seen.head = head;
				s_seen.headKnown = true;
				if (s_state.eyes >= 1.0f && std::abs(s_state.look[0]) >= s_seen.lookFor) {
					s_seen.lookFor = std::abs(s_state.look[0]);
					s_seen.lookAim = s_state.look[0];
					s_seen.bend = r.bend[1];
					for (int k = 0; k < 2; ++k) {
						s_seen.eyes[k] = r.eyes[k];
						s_seen.aside[k] = r.eyesAside[k];
					}
				}
			}
			for (int s = 0; s < 2; ++s) {
				const float turn = r.turn[s] * s_state.Weight(s);
				if (s_seen.frames > 0) s_seen.step = std::max(s_seen.step, std::abs(turn - s_seen.last[s]));
				s_seen.last[s] = turn;
				if (!want[s]) continue;
				s_seen.hands |= 1 << s;
				if (bones.staff[s] > 0 && s_state.ramp[s] >= 1.0f) {
					s_seen.staff[s] = true;
					s_seen.high[s] = std::max(s_seen.high[s], std::abs(r.points[s][0] - s_state.aim[s]));
					s_seen.side[s] = std::max(s_seen.side[s], std::abs(r.points[s][1]));
				}
				if (r.out[s] < s_seen.furthest[s]) continue;
				s_seen.furthest[s] = r.out[s];
				s_seen.before[s] = r.before[s];
				s_seen.after[s] = r.after[s];
				s_seen.aim[s] = s_state.aim[s];
				s_seen.turn[s] = turn;
				s_seen.back = r.back;
				s_seen.lean = r.lean;
			}
			++s_seen.frames;
		}

		const std::vector<std::int16_t>* RiderPartners(const RE::hkbContext& ctx, const SkeletonInfo& sk, const BoneMaskCache& masks, std::int32_t numBones)
		{
			struct Partners
			{
				const void* skeleton{ nullptr };
				const void* node{ nullptr };
				std::vector<std::int16_t> of;
			};
			thread_local Partners tl_partners;
			if (tl_partners.skeleton != sk.refPose || tl_partners.node != masks.tagNode || std::ssize(tl_partners.of) != numBones) {
				std::vector<std::string_view> names;
				if (!SkeletonBoneNames(GetAnimGraph(ctx), names) || std::ssize(names) < numBones) return nullptr;
				std::unordered_map<std::string_view, std::int16_t> at;
				for (std::int32_t i = 0; i < numBones; ++i) at.emplace(names[i], static_cast<std::int16_t>(i));
				tl_partners = { sk.refPose, masks.tagNode, {} };
				for (std::int32_t i = 0; i < numBones; ++i) {
					const auto it = at.find(MountedLeftSwing::Partner(names[i]));
					tl_partners.of.push_back(it != at.end() ? it->second : static_cast<std::int16_t>(i));
				}
			}
			return &tl_partners.of;
		}

		void ApplyMountedLeftSwing(const RE::hkbContext& ctx, std::string_view clip, float time, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			if (clip.find("mc_1hm_charge") == std::string_view::npos || !(clip.ends_with("_l.hkx") || clip.ends_with("_r.hkx"))) return;
			thread_local std::vector<RE::hkQsTransform> tl_clip;
			thread_local std::vector<StepCore::Bone> tl_bones, tl_other, tl_rest;
			thread_local std::vector<StepCore::Q4> tl_work;
			thread_local std::vector<std::uint8_t> tl_upper;
			SkeletonInfo sk{};
			const int shield = masks.heldIdx[0], weapon = masks.heldIdx[1], spine = masks.spineIdx[0];
			if (!GetSkeletonInfo(ctx, numBones, sk) || !sk.parents || sk.numParents < numBones || !RestBones(sk, numBones, tl_rest) || shield <= 0 || weapon <= 0 || std::ssize(masks.upperBody) < numBones) return;
			const auto* partners = RiderPartners(ctx, sk, masks, numBones);
			if (!partners) return;
			const bool left = clip.ends_with("_l.hkx");
			std::string other(clip);
			other[other.size() - 5] = left ? 'r' : 'l';
			tl_clip.assign(pose, pose + numBones);
			const bool release = clip.find("release") != std::string_view::npos;
			const float at = release ? MountedLeftSwing::OtherTime(left, time) : time;
			const bool sampled = SampleClipIntoPose(ctx, other, at, 1.0f, nullptr, tl_clip.data(), numBones);
			static std::atomic_int s_logs{ 0 };
			if (GetConfig().logDiagnostics && time < 0.02f && s_logs.fetch_add(1) < 40) logger::info("Mounted left weapon: the left arm swings in {} ({} {})", clip, other, sampled ? "mirrored" : "not loaded yet, the right arm does");
			if (!sampled) return;
			ReadBones(tl_clip.data(), numBones, tl_other);
			ReadBones(pose, numBones, tl_bones);
			tl_upper = masks.upperBody;
			if (spine > 0 && spine < numBones) tl_upper[spine] = 1;
			if (!MountedLeftSwing::Swing(tl_bones.data(), tl_other.data(), tl_rest.data(), sk.parents, partners->data(), tl_upper.data(), numBones, shield, weapon, tl_work)) return;
			for (std::int32_t i = 1; i < numBones; ++i) {
				const auto& q = tl_bones[i].q;
				if (tl_upper[i] && (!IsValidPoseTransform(pose[i]) || !std::isfinite(q.x + q.y + q.z + q.w))) return;
			}
			for (std::int32_t i = 1; i < numBones; ++i) {
				const auto& q = tl_bones[i].q;
				if (tl_upper[i] && i != weapon) pose[i].rotation.vec.quad = _mm_setr_ps(q.x, q.y, q.z, q.w);
			}
		}

		void ApplyMountedCast(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			using Phase = MountedCasting::Phase;
			struct Arm
			{
				float weight{ 0.0f }, raise{ 0.0f }, thrust{ 0.0f }, clock{ 0.0f };
				std::string_view path{};
				const void* skeleton{ nullptr };
				std::vector<RE::hkQsTransform> clip;
			};
			static Arm s_arm[2];
			static float s_close = 0.0f, s_yaw = 0.0f, s_pitch = 0.0f;
			static int s_logs = 0;
			MountedCasting::Arms now{};
			if (masks.isFirstPerson) return;
			const bool have = req.rideFree && req.playableRace && MountedCasting::GetArms(now);
			if (!req.rideFree && s_arm[0].weight <= 0.0f && s_arm[1].weight <= 0.0f) return;
			static std::chrono::steady_clock::time_point s_last{};
			const auto sample = std::chrono::steady_clock::now();
			const float dt = std::clamp(std::chrono::duration<float>(sample - s_last).count(), 0.0f, 0.1f);
			s_last = sample;
			if (!have && s_arm[0].weight <= 0.0f && s_arm[1].weight <= 0.0f) return;
			SkeletonInfo sk{};
			if (!req.rideFree || !GetSkeletonInfo(ctx, numBones, sk) || !sk.parents) {
				s_arm[0] = s_arm[1] = {};
				return;
			}
			const CastAim::Bones bones = CastBones(masks, sk, numBones, req);
			if (!bones.Valid()) return;
			const auto toward = [&](float& v, bool on, float inTime, float outTime) { v = std::clamp(v + (on ? dt / inTime : -dt / outTime), 0.0f, 1.0f); };
			const auto ease = [&](float& v, float to, float time) { v += (to - v) * (1.0f - std::exp(-dt / time)); };
			if (have) {
				const float yaw = now.yaw, pitch = now.pitch;
				if (s_arm[0].weight <= 0.0f && s_arm[1].weight <= 0.0f) {
					s_yaw = yaw;
					s_pitch = pitch;
				} else {
					s_yaw = StepCore::WrapPi(s_yaw + StepCore::WrapPi(yaw - s_yaw) * (1.0f - std::exp(-dt / 0.06f)));
					ease(s_pitch, pitch, 0.06f);
				}
			}
			ease(s_close, have && now.both ? 1.0f : 0.0f, 0.08f);
			thread_local std::vector<RE::hkQsTransform> tl_clip;
			thread_local std::vector<StepCore::Bone> tl_bones, tl_from;
			ReadBones(pose, numBones, tl_bones);
			MountedView::SwingInput in{};
			in.yaw = s_yaw;
			in.pitch = s_pitch;

			const auto* body = std::ssize(masks.bodyBones) >= numBones ? &masks.bodyBones : &masks.validBoneMask;
			const auto belongs = [&](int side, std::int32_t i) {
				const auto& mask = side == 0 ? masks.armBonesL : masks.armBonesR;
				return (i < std::ssize(mask) && mask[i]) || i == bones.staff[side] ||
					(i < std::ssize(masks.bodyBones) && masks.bodyBones[i] == 2 + side);
			};
			bool any = false, shown[2]{};
			int fingers[2]{};
			for (int side = 0; side < 2; ++side) {
				auto& a = s_arm[side];
				if (a.skeleton != sk.refPose) {
					a = {};
					a.skeleton = sk.refPose;
				}
				const Phase phase = have ? now.phase[side] : Phase::kRest;
				const bool staff = have && now.staff[side], out = phase == Phase::kRelease || phase == Phase::kFlow;
				const bool on = have && now.spell[side] && phase != Phase::kRest;
				const bool fresh = a.weight <= 0.0f;
				toward(a.weight, on, phase == Phase::kRest ? 0.30f : 0.16f, 0.30f);
				if (a.weight <= 0.0f) {
					a.clip.clear();
					a.path = {};
					continue;
				}
				if (on) {
					const char* path = nullptr;
					if (staff) {
						path = side == 0 ? (out ? "Animations\\StfMagic_AimConLoop.hkx" : "Animations\\StfMagic_ChargeLoop.hkx")
						                 : "Animations\\StfMagicRight_AimConLoop.hkx";
					} else if (phase == Phase::kRelease && !now.self[side]) {
						path = side == 0 ? "Animations\\MLh_Release.hkx" : "Animations\\MRh_Release.hkx";
					} else if (out && now.self[side]) {
						path = side == 0 ? "Animations\\MLh_SelfConcentration.hkx" : "Animations\\MRh_SelfConcentration.hkx";
					} else if (out) {
						path = side == 0 ? "Animations\\MLh_AimedConcentration.hkx" : "Animations\\MRh_AimedConcentration.hkx";
					} else {
						path = side == 0 ? "Animations\\MLh_ChargeLoop.hkx" : "Animations\\MRh_ChargeLoop.hkx";
					}
					a.clock = a.path == path ? a.clock + dt : 0.0f;
					a.path = path;
					const auto* binding = ClipReplacer::FindLoadedAnimation(ctx, path);
					if (!binding && out && !staff) {
						binding = ClipReplacer::FindLoadedAnimation(ctx, side == 0 ? "Animations\\MLh_AimedConcentration.hkx" : "Animations\\MRh_AimedConcentration.hkx");
					}
					tl_clip.assign(pose, pose + numBones);
					const float duration = binding && binding->animation ? binding->animation->duration : 0.0f;
					const bool once = phase == Phase::kRelease && !now.self[side] && !staff;
					if (duration > 0.0f && SampleBindingIntoPose(binding, once ? std::min(a.clock, duration) : std::fmod(a.clock, duration), 1.0f, body, tl_clip.data(), numBones)) {
						if (std::ssize(a.clip) != numBones) {
							a.clip = tl_clip;
						} else {
							const float k = 1.0f - std::exp(-dt / 0.05f);
							for (std::int32_t i = 1; i < numBones; ++i) {
								if (!IsValidPoseTransform(tl_clip[i])) continue;
								a.clip[i].rotation = SlerpQuat(a.clip[i].rotation, tl_clip[i].rotation, k);
								for (int t = 0; t < 3; ++t) {
									auto& x = a.clip[i].translation.quad.m128_f32[t];
									x = std::lerp(x, tl_clip[i].translation.quad.m128_f32[t], k);
								}
							}
						}
					}
					const float raise = phase == Phase::kRest ? 0.0f : 1.0f, thrust = out ? (now.self[side] ? 0.25f : 1.0f) : 0.0f;
					if (fresh) a.raise = raise;
					ease(a.raise, raise, 0.07f);
					ease(a.thrust, thrust, thrust > a.thrust ? 0.035f : 0.10f);
				}
				if (std::ssize(a.clip) != numBones) {
					a.weight = 0.0f;
					continue;
				}
				ReadBones(a.clip.data(), numBones, tl_from);
				tl_from[0] = {};
				const float w = StepCore::Smooth01(a.weight);
				const auto& arm = bones.arm[side];
				for (std::int32_t i = 1; i < numBones; ++i) {
					const bool held = i == bones.staff[side];
					if (!belongs(side, i) || i == arm.clavicle || i == arm.upper || i == arm.forearm || i == arm.hand || i == arm.pauldron) continue;
					tl_bones[i].q = StepCore::Norm(StepCore::Slerp(tl_bones[i].q, tl_from[i].q, w));
					if (held) tl_bones[i].t = StepCore::Lerp(tl_bones[i].t, tl_from[i].t, w);
				}
				MountedView::CastPose casting{ a.weight, a.raise, a.thrust, s_close * (1.0f - 0.6f * a.thrust) };
				MountedView::CastArm(tl_bones.data(), tl_from.data(), bones, side, casting, in);
				any = shown[side] = true;
			}
			if (!any) return;
			for (int side = 0; side < 2; ++side) {
				if (!shown[side]) continue;
				const auto usable = [&](std::int32_t i) { return belongs(side, i) && IsValidPoseTransform(pose[i]); };
				bool finite = true;
				for (std::int32_t i = 1; i < numBones; ++i) {
					if (usable(i)) finite = finite && std::isfinite(tl_bones[i].q.x + tl_bones[i].q.y + tl_bones[i].q.z + tl_bones[i].q.w);
				}
				if (!finite) continue;
				for (std::int32_t i = 1; i < numBones; ++i) {
					if (!usable(i)) continue;
					if (i < std::ssize(masks.bodyBones) && masks.bodyBones[i] == 2 + side) ++fingers[side];
					const auto& q = tl_bones[i].q;
					auto& to = pose[i].rotation.vec.quad.m128_f32;
					to[0] = q.x;
					to[1] = q.y;
					to[2] = q.z;
					to[3] = q.w;
					if (i != bones.staff[side]) continue;
					auto& at = pose[i].translation.quad.m128_f32;
					at[0] = tl_bones[i].t.x;
					at[1] = tl_bones[i].t.y;
					at[2] = tl_bones[i].t.z;
				}
			}
			static Phase s_was[2]{};
			for (int side = 0; side < 2; ++side) {
				const Phase phase = have ? now.phase[side] : Phase::kRest;
				if (phase != s_was[side] && phase != Phase::kRest && GetConfig().logDiagnostics && s_logs++ < 120) {
					logger::info("Mounted casting: {} arm {}, {:.0f} deg aside, {:.0f} up, weight {:.2f}, {} finger joints", side == 0 ? "left" : "right",
						phase == Phase::kCharge ? "charges" : phase == Phase::kRelease ? "lets go" : "holds the stream", s_yaw / StepCore::kDeg, s_pitch / StepCore::kDeg,
						s_arm[side].weight, fingers[side]);
				}
				s_was[side] = phase;
			}
		}

		struct LungeRecovery
		{
			bool pending{ false }, active{ false }, legs{ false };
			bool calm{ false };
			float size{ 0.0f }, dur{ 0.40f };
			int first{ 0 };
			float from[2]{}, to[2]{};
			ArmMath::Xf foot[2]{};
			ArmMath::V3 pole[2]{};
			float behind[2]{};
			ArmMath::Q4 footTo[2]{};
			bool footToSet[2]{};
			ArmMath::V3 head{};
			RE::NiPoint3 pos{};
			float yaw{ 0.0f }, scale{ 1.0f };
			float slip{ 0.0f }, headTop{ 0.0f }, over{ 0.0f }, seen{ 0.0f };
			RE::NiPoint3 lastFoot[2]{}, lastHead{};
			bool have{ false };
		};

		struct GuardCapture
		{
			LungeRecovery rec;
			std::vector<RE::hkQsTransform> pose;
			std::chrono::steady_clock::time_point at{};
			float weight{ 0.0f };
			std::chrono::steady_clock::time_point last{};

			std::vector<RE::hkQsTransform> shown, source;
			std::chrono::steady_clock::time_point shownAt{}, start{};
			float lastSince{ -1.0f };
			float torso{ 1.0f };
		};
		GuardCapture g_guard[2];

		struct BashCapture
		{
			std::vector<RE::hkQsTransform> pose;
			std::chrono::steady_clock::time_point at{}, start{};
			int hold{ 360 };
			bool theirs{ false };
		};
		BashCapture g_bashShown[2];
		BashCapture g_blockIdle[2];
		float g_airGuardW = 0.0f;

		void CaptureGuardPose(bool firstPerson, const std::string& clipLower, const RE::hkQsTransform* pose, std::int32_t numBones)
		{
			if (!firstPerson && IsBashClip(clipLower) && clipLower.find("bow") == std::string::npos) {
				auto& b = g_bashShown[clipLower.find("intro") != std::string::npos ? 0 : 1];
				const auto now = std::chrono::steady_clock::now();
				if (now - b.at > std::chrono::milliseconds(100)) b.start = now;
				const bool power = clipLower.find("blockbashpower") != std::string::npos;
				b.hold = clipLower.find("dw1hm1hm") != std::string::npos ? (power ? 620 : 200) : power ? 600 : 360;
				b.theirs = g_otherBash[0].load(std::memory_order_relaxed);
				if (b.theirs) b.hold = 10000;
				b.pose.assign(pose, pose + numBones);
				b.at = now;
				return;
			}
			if (clipLower.find("blockidle") == std::string::npos || clipLower.find("bow") != std::string::npos) return;
			auto& g = g_guard[firstPerson ? 1 : 0];
			g.pose.assign(pose, pose + numBones);
			g.at = std::chrono::steady_clock::now();
			if (!firstPerson) {
				auto& c = g_blockIdle[clipLower.find("movingblockidle") != std::string::npos ? 1 : 0];
				c.pose = g.pose;
				c.at = g.at;
			}
		}

		std::mutex g_guardClipMutex;
		std::array<std::array<float, 4>, 8> g_guardClip{};
		std::chrono::steady_clock::time_point g_guardClipAt{};

		struct RecoveryLegs
		{
			std::int16_t thigh, calf, foot, toe;
		};

		bool GetRecoveryLegs(const BoneMaskCache& masks, std::int32_t numBones, RecoveryLegs (&out)[2])
		{
			out[0] = { masks.lThighIdx, masks.lCalfIdx, masks.arm.lFoot, masks.lToeIdx };
			out[1] = { masks.rThighIdx, masks.rCalfIdx, masks.rFootIdx, masks.rToeIdx };
			for (const auto& l : out) {
				for (const std::int16_t b : { l.thigh, l.calf, l.foot, l.toe }) {
					if (b <= 0 || b >= numBones) return false;
				}
			}
			return masks.comIdx > 0 && masks.comIdx < numBones && masks.headIdx > 0 && masks.headIdx < numBones;
		}

		float Smooth01(float u)
		{
			u = std::clamp(u, 0.0f, 1.0f);
			return u * u * (3.0f - 2.0f * u);
		}

		ArmMath::V3 KneePole(const ArmMath::V3& hip, const ArmMath::V3& knee, const ArmMath::V3& ankle)
		{
			using namespace ArmMath;
			const V3 axis = Unit(Sub(ankle, hip)), k = Sub(knee, hip);
			return Sub(k, Scale(axis, Dot(k, axis)));
		}

		void BeginLungeRecovery(const SkeletonInfo& sk, const BoneMaskCache& masks, GuardCapture& g, std::int32_t numBones)
		{
			using namespace ArmMath;
			g.rec = {};
			auto* pc = RE::PlayerCharacter::GetSingleton();
			RecoveryLegs legs[2];
			if (!pc || !GetRecoveryLegs(masks, numBones, legs)) return;
			Xf head{};
			for (int q = 0; q < 2; ++q) {
				Xf hip{}, knee{};
				if (!ModelTransform(g.source.data(), numBones, sk.parents, legs[q].thigh, hip) || !ModelTransform(g.source.data(), numBones, sk.parents, legs[q].calf, knee) ||
					!ModelTransform(g.source.data(), numBones, sk.parents, legs[q].foot, g.rec.foot[q])) {
					return;
				}
				g.rec.pole[q] = KneePole(hip.t, knee.t, g.rec.foot[q].t);
				g.rec.behind[q] = hip.t.y - g.rec.foot[q].t.y;
			}
			if (!ModelTransform(g.source.data(), numBones, sk.parents, masks.headIdx, head)) return;
			g.rec.head = head.t;
			g.rec.pos = pc->GetPosition();
			g.rec.yaw = pc->GetAngleZ();
			auto* root = pc->Get3D(false);
			g.rec.scale = root ? std::clamp(root->world.scale, 0.2f, 5.0f) : 1.0f;
			g.rec.pending = true;
		}

		void PlanLungeRecovery(const SkeletonInfo& sk, const BoneMaskCache& masks, GuardCapture& g, bool walking, std::int32_t numBones)
		{
			using namespace ArmMath;
			auto& r = g.rec;
			r.pending = false;
			RecoveryLegs legs[2];
			Xf head{}, foot[2]{};
			if (!GetRecoveryLegs(masks, numBones, legs) || !ModelTransform(g.pose.data(), numBones, sk.parents, masks.headIdx, head) ||
				!ModelTransform(g.pose.data(), numBones, sk.parents, legs[0].foot, foot[0]) || !ModelTransform(g.pose.data(), numBones, sk.parents, legs[1].foot, foot[1])) {
				return;
			}
			float feet = 0.0f;
			for (int q = 0; q < 2; ++q) feet = std::max(feet, std::hypot(r.foot[q].t.x - foot[q].t.x, r.foot[q].t.y - foot[q].t.y));
			r.size = std::max(Len(Sub(r.head, head.t)), 0.8f * feet);
			if (r.size < 20.0f) return;
			r.dur = std::clamp(0.16f + 0.0045f * r.size, 0.20f, 0.46f);

			float vx = 0.0f, vy = 0.0f;
			const float speed = DualMounted::LastGroundVelocity(vx, vy);
			const float way = 0.5f * std::clamp(speed / 1400.0f, 0.18f, 0.32f) / r.scale;
			const float s = std::sin(r.yaw), c = std::cos(r.yaw);
			const float dx = (vx * c - vy * s) * way, dy = (vx * s + vy * c) * way + (walking ? 20.0f : 0.0f);
			float err[2]{};
			bool air[2]{};
			for (int q = 0; q < 2; ++q) {
				air[q] = r.foot[q].t.z > 17.0f;
				err[q] = std::hypot(r.foot[q].t.x - dx - foot[q].t.x, r.foot[q].t.y - dy - foot[q].t.y) + (air[q] ? 200.0f : 0.0f);
			}
			r.first = err[1] > err[0] ? 1 : 0;
			const int second = 1 - r.first;
			r.from[r.first] = air[r.first] ? 0.0f : 0.02f;
			r.to[r.first] = 0.56f * r.dur + 0.02f;
			r.from[second] = air[second] ? 0.0f : 0.40f * r.dur;
			r.to[second] = r.dur + 0.02f;
			r.legs = !DualMounted::IsBlockSprinting();
			r.active = true;
		}

		bool ApplyLungeRecovery(const SkeletonInfo& sk, const BoneMaskCache& masks, GuardCapture& g, float el, float armTime, bool ground,
			RE::hkQsTransform* pose, std::int32_t numBones)
		{
			using namespace ArmMath;
			auto& r = g.rec;
			if (el >= r.dur + 0.02f) return false;
			RecoveryLegs legs[2];
			auto* pc = RE::PlayerCharacter::GetSingleton();
			if (!pc || !GetRecoveryLegs(masks, numBones, legs)) return false;
			Xf footNow[2]{}, comParent{};
			V3 poleNow[2]{};
			Q4 toeNow[2]{};
			for (int q = 0; q < 2; ++q) {
				Xf hip{}, knee{};
				if (!ModelTransform(pose, numBones, sk.parents, legs[q].thigh, hip) || !ModelTransform(pose, numBones, sk.parents, legs[q].calf, knee) ||
					!ModelTransform(pose, numBones, sk.parents, legs[q].foot, footNow[q])) {
					return false;
				}
				poleNow[q] = KneePole(hip.t, knee.t, footNow[q].t);
				toeNow[q] = LoadQ(pose[legs[q].toe].rotation);
			}
			const float wBody = Smooth01(el / r.dur), wChest = Smooth01(el / (0.68f * r.dur)), wArm = Smooth01(el / std::max(0.02f, armTime));
			const auto in = [](const std::vector<std::uint8_t>& m, std::int32_t i) { return i < std::ssize(m) && m[i] != 0; };
			const V3 comFrom = LoadV(g.source[masks.comIdx].translation), comTo = LoadV(pose[masks.comIdx].translation);
			for (std::int32_t i = 1; i < numBones; ++i) {
				if (i == masks.camControlIdx || !in(masks.validBoneMask, i)) continue;
				if (!IsValidPoseTransform(g.source[i]) || !IsValidPoseTransform(pose[i])) continue;
				const float keep = 1.0f - (in(masks.armsOnly, i) ? wArm : in(masks.jumpTorso, i) || in(masks.upperBody, i) ? wChest : wBody);
				pose[i].rotation = SlerpQuat(pose[i].rotation, g.source[i].rotation, keep);
				for (int k = 0; k < 3; ++k) {
					auto& v = pose[i].translation.quad.m128_f32[k];
					v = std::lerp(v, g.source[i].translation.quad.m128_f32[k], keep);
				}
			}

			{
				Q4 parentQ{};
				if (const std::int32_t p = sk.parents[masks.comIdx]; p >= 0 && ModelTransform(pose, numBones, sk.parents, p, comParent)) parentQ = comParent.q;
				V3 off = Rot(parentQ, Sub(comFrom, comTo));
				const float arc = std::sin(kPi * std::clamp(el / r.dur, 0.0f, 1.0f));
				off.x *= 1.0f - wBody;
				off.y *= 1.0f - wBody;
				off.z = off.z * (1.0f - (off.z < 0.0f ? Smooth01(el / (0.45f * r.dur)) : wChest)) - std::min(3.5f, r.size * 0.05f) * arc * arc;
				const V3 t = Add(comTo, Rot(Conj(parentQ), off));
				auto& v = pose[masks.comIdx].translation.quad.m128_f32;
				v[0] = t.x;
				v[1] = t.y;
				v[2] = t.z;
			}
			const RE::NiPoint3 at = pc->GetPosition();
			const float yaw = pc->GetAngleZ(), s = std::sin(yaw), c = std::cos(yaw), s0 = std::sin(r.yaw), c0 = std::cos(r.yaw);
			if (r.legs && ground) {
				const auto setModel = [&](std::int16_t bone, const Q4& q) {
					Xf parentNow{};
					if (ModelTransform(pose, numBones, sk.parents, sk.parents[bone], parentNow)) StoreQ(pose[bone].rotation, Norm(Mul(Conj(parentNow.q), q)));
				};
				const auto fromTo = [](const V3& a, const V3& b) {
					const V3 ua = Unit(a), ub = Unit(b), n = Cross(ua, ub);
					const float l = Len(n);
					return l < 1e-5f ? Q4{} : AxisAngle(Scale(n, 1.0f / l), std::atan2(l, Dot(ua, ub)));
				};
				const Q4 turned = Yaw(WrapPi(yaw - r.yaw));
				for (int q = 0; q < 2; ++q) {
					Xf hip{}, knee{}, ankle{};
					if (!ModelTransform(pose, numBones, sk.parents, legs[q].thigh, hip) || !ModelTransform(pose, numBones, sk.parents, legs[q].calf, knee) ||
						!ModelTransform(pose, numBones, sk.parents, legs[q].foot, ankle)) {
						continue;
					}
					const float raw = std::clamp((el - r.from[q]) / std::max(0.05f, r.to[q] - r.from[q]), 0.0f, 1.0f), u = Smooth01(raw);

					const V3 f = r.foot[q].t;
					const float wx = r.pos.x + (f.x * c0 + f.y * s0) * r.scale - at.x, wy = r.pos.y + (-f.x * s0 + f.y * c0) * r.scale - at.y;
					const V3 lock{ (wx * c - wy * s) / r.scale, (wx * s + wy * c) / r.scale, f.z };
					const float dist = std::hypot(lock.x - footNow[q].t.x, lock.y - footNow[q].t.y);
					V3 goal = Add(Scale(lock, 1.0f - u), Scale(footNow[q].t, u));
					if (u > 0.0f && u < 1.0f) goal.z += std::min(9.0f, 0.12f * dist + 1.0f) * std::sin(kPi * u);

					const Q4 footFrom = Norm(Mul(turned, r.foot[q].q));
					Q4 footTo = footNow[q].q;
					if (QDot(r.footToSet[q] ? r.footTo[q] : footFrom, footTo) < 0.0f) footTo = { -footTo.x, -footTo.y, -footTo.z, -footTo.w };
					r.footTo[q] = footTo;
					r.footToSet[q] = true;
					Q4 footQ = footTo;
					if (const float d = QDot(footFrom, footTo); d > 0.9995f || d < -0.9f) {
						footQ = Slerp(footFrom, footTo, u);
					} else {
						const float th = std::acos(d), sn = std::sin(th), wa = std::sin((1.0f - u) * th) / sn, wb = std::sin(u * th) / sn;
						footQ = Norm({ wa * footFrom.x + wb * footTo.x, wa * footFrom.y + wb * footTo.y, wa * footFrom.z + wb * footTo.z, wa * footFrom.w + wb * footTo.w });
					}

					const float heel = std::clamp((hip.t.y - goal.y - std::max(10.0f, r.behind[q])) * 0.30f, 0.0f, 11.0f) * (1.0f - u);
					goal.z += heel;
					footQ = Norm(Mul(AxisAngle({ 1.0f, 0.0f, 0.0f }, -std::asin(heel / 14.0f)), footQ));
					const float l1 = Len(Sub(knee.t, hip.t)), l2 = Len(Sub(ankle.t, knee.t));
					const V3 way = Sub(goal, hip.t);
					const float full = Len(way);
					if (l1 < 1.0f || l2 < 1.0f || full < 1.0f) continue;
					const V3 dir = Scale(way, 1.0f / full);

					const float soft = (l1 + l2) * 0.05f, bent = (l1 + l2) - soft;
					const float reach = std::max(std::abs(l1 - l2) + 1.0f, full > bent ? bent + soft * 0.95f * (1.0f - std::exp((bent - full) / soft)) : full);
					r.over = std::max(r.over, full - reach);
					V3 pole = Add(Scale(Rot(turned, r.pole[q]), 1.0f - wBody), Scale(poleNow[q], wBody));
					pole = Sub(pole, Scale(dir, Dot(pole, dir)));
					if (Len(pole) < 0.01f) pole = Sub({ 0.0f, 1.0f, 0.0f }, Scale(dir, dir.y));
					pole = Unit(pole);
					const float along = (l1 * l1 - l2 * l2 + reach * reach) / (2.0f * reach), out = std::sqrt(std::max(0.0f, l1 * l1 - along * along));
					const V3 kneeAt = Add(hip.t, Add(Scale(dir, along), Scale(pole, out))), ankleAt = Add(hip.t, Scale(dir, reach));
					setModel(legs[q].thigh, Norm(Mul(fromTo(Sub(knee.t, hip.t), Sub(kneeAt, hip.t)), hip.q)));
					Xf knee2{}, ankle2{};
					if (!ModelTransform(pose, numBones, sk.parents, legs[q].calf, knee2) || !ModelTransform(pose, numBones, sk.parents, legs[q].foot, ankle2)) continue;
					setModel(legs[q].calf, Norm(Mul(fromTo(Sub(ankle2.t, knee2.t), Sub(ankleAt, knee2.t)), knee2.q)));
					setModel(legs[q].foot, footQ);
					StoreQ(pose[legs[q].toe].rotation, Slerp(LoadQ(g.source[legs[q].toe].rotation), toeNow[q], u));
				}
			}

			Xf head{}, feet[2]{};
			if (GetConfig().logDiagnostics && ModelTransform(pose, numBones, sk.parents, masks.headIdx, head) &&
				ModelTransform(pose, numBones, sk.parents, legs[0].foot, feet[0]) && ModelTransform(pose, numBones, sk.parents, legs[1].foot, feet[1])) {
				const auto world = [&](const V3& m) {
					return RE::NiPoint3{ at.x + (m.x * c + m.y * s) * r.scale, at.y + (-m.x * s + m.y * c) * r.scale, m.z * r.scale };
				};
				const RE::NiPoint3 headAt = world(head.t), footAt[2]{ world(feet[0].t), world(feet[1].t) };
				if (r.have && el - r.seen > 0.004f) {
					r.headTop = std::max(r.headTop, (headAt - r.lastHead).Length() / (el - r.seen));
					for (int q = 0; q < 2; ++q) {
						if (std::max(feet[q].t.z, r.lastFoot[q].z / r.scale) < 9.5f) r.slip += std::hypot(footAt[q].x - r.lastFoot[q].x, footAt[q].y - r.lastFoot[q].y);
					}
				}
				if (!r.have || el - r.seen > 0.004f) {
					r.have = true;
					r.seen = el;
					r.lastHead = headAt;
					r.lastFoot[0] = footAt[0];
					r.lastFoot[1] = footAt[1];
				}
			}
			return true;
		}

		const char* LungeRecoveryEnds(LungeRecovery& r, bool ground, float since)
		{
			if (!ground) return "off the ground";
			if (DualMounted::IsBlockSprinting()) return "block sprint";
			auto* pc = RE::PlayerCharacter::GetSingleton();
			if (const auto* st = pc ? pc->AsActorState() : nullptr) {
				if (st->GetAttackState() == RE::ATTACK_STATE_ENUM::kNone) r.calm = true;
				else if (r.calm) return "a new attack";
			}
			float vx = 0.0f, vy = 0.0f;
			if (since < 0.0f && DualMounted::LastGroundVelocity(vx, vy) > 150.0f) return "running off";
			return nullptr;
		}

		constexpr float kBowClipLen = 1.6667f, kBowClipPull = 0.80f, kBowClipOut = 0.50f, kBowClipQuiver = 0.31f;

		struct BowLowerCurve
		{
			float x[5]{}, y[5]{}, m[5]{};
			int n{ 0 };

			void Plan(float from)
			{
				from = std::clamp(from, 0.0f, kBowClipLen);
				n = 0;
				const auto add = [&](float dx, float v) {
					x[n] = n > 0 ? x[n - 1] + dx : 0.0f;
					y[n++] = v;
				};
				const auto leg = [&](float hi, float lo, float base, float full) {
					const float top = n > 0 ? y[n - 1] : from;
					if (top > lo + 0.02f) add(base + full * std::min(1.0f, (top - lo) / (hi - lo)), lo);
				};
				add(0.0f, from);
				leg(kBowClipLen, kBowClipPull, 0.14f, 0.28f);
				leg(kBowClipPull, kBowClipOut, 0.10f, 0.14f);
				leg(kBowClipOut, kBowClipQuiver, 0.08f, 0.12f);
				if (y[n - 1] > 0.0f) add(0.16f + 0.26f * std::min(1.0f, y[n - 1] / kBowClipQuiver), 0.0f);
				else add(0.14f, 0.0f);

				for (int i = 1; i + 1 < n; ++i) {
					const float a = (y[i] - y[i - 1]) / (x[i] - x[i - 1]), b = (y[i + 1] - y[i]) / (x[i + 1] - x[i]);
					m[i] = 2.0f * a * b / (a + b);
				}
				m[0] = m[n - 1] = 0.0f;
			}

			float At(float t) const
			{
				if (t <= 0.0f) return y[0];
				for (int i = 0; i + 1 < n; ++i) {
					if (t >= x[i + 1]) continue;
					const float h = x[i + 1] - x[i], u = (t - x[i]) / h, u2 = u * u, u3 = u2 * u;
					return (2.0f * u3 - 3.0f * u2 + 1.0f) * y[i] + (u3 - 2.0f * u2 + u) * h * m[i] + (3.0f * u2 - 2.0f * u3) * y[i + 1] + (u3 - u2) * h * m[i + 1];
				}
				return y[n - 1];
			}

			float TimeOf(float v) const
			{
				for (int i = 0; i < n; ++i) {
					if (y[i] <= v + 0.021f) return x[i];
				}
				return Length();
			}

			float Length() const { return x[n - 1]; }
		};

		struct BowLowerRequest
		{
			enum class Leave : std::uint8_t { kNo, kFade, kRedraw };
			std::uint32_t serial{ 0 };
			std::chrono::steady_clock::time_point at{};
			BowLowerCurve curve{};
			int clip{ 0 };
			Leave leave{ Leave::kNo };
			std::chrono::steady_clock::time_point leaveAt{};
		};
		std::mutex g_bowLowerMutex;
		BowLowerRequest g_bowLower;
		std::atomic<std::uint32_t> g_bowLowerSerial{ 0 };

		std::atomic<const RE::hkbClipGenerator*> g_bowDrawClip{ nullptr };
		std::atomic<float> g_bowDrawTime{ 0.0f };
		std::atomic<std::int64_t> g_bowDrawAt{ 0 };
		std::atomic<std::int64_t> g_bowDrawStartedAt{ 0 };

		std::atomic<float> g_bowRedrawFrom{ 0.0f };
		std::atomic<std::int64_t> g_bowRedrawAt{ 0 };

		std::chrono::steady_clock::duration SinceStamp(const std::atomic<std::int64_t>& stamp)
		{
			return std::chrono::steady_clock::now().time_since_epoch() - std::chrono::steady_clock::duration(stamp.load());
		}

		void BlendBowLower(const RE::hkQsTransform* clip, const RE::hkQsTransform* source, const BoneMaskCache& masks, float keep, float legs, float w,
			RE::hkQsTransform* pose, std::int32_t numBones)
		{
			if (w <= 0.0f) return;
			for (std::int32_t i = 1; i < numBones && i < std::ssize(masks.upperBody); ++i) {
				if (i == masks.camControlIdx || i >= std::ssize(masks.validBoneMask) || !masks.validBoneMask[i]) continue;
				const float wb = masks.upperBody[i] ? w : w * legs;
				if (wb <= 0.0f || !IsValidPoseTransform(clip[i]) || !IsValidPoseTransform(pose[i])) continue;
				RE::hkQsTransform q = clip[i];
				if (source && keep > 0.0f && IsValidPoseTransform(source[i])) {
					q.rotation = SlerpQuat(q.rotation, source[i].rotation, keep);
					for (int k = 0; k < 3; ++k) q.translation.quad.m128_f32[k] = std::lerp(q.translation.quad.m128_f32[k], source[i].translation.quad.m128_f32[k], keep);
				}
				pose[i].rotation = SlerpQuat(pose[i].rotation, q.rotation, wb);
				for (int k = 0; k < 3; ++k) pose[i].translation.quad.m128_f32[k] = std::lerp(pose[i].translation.quad.m128_f32[k], q.translation.quad.m128_f32[k], wb);
			}
		}

		float VerticalTwist(const ArmMath::Q4& to, const ArmMath::Q4& from);
		void TurnSpine0(RE::hkQsTransform* pose, std::int32_t numBones, const SkeletonInfo& sk, std::int16_t spine, float angle);
		void SetModelTurn(RE::hkQsTransform* pose, std::int32_t numBones, const SkeletonInfo& sk, std::int16_t bone, const ArmMath::Q4& q);

		void TurnBowLowerChest(const RE::hkQsTransform* whole, const BoneMaskCache& masks, const SkeletonInfo& sk, float w, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			using namespace ArmMath;
			constexpr float kChest = 0.85f, kMax = 60.0f * kPi / 180.0f;
			const auto sp2 = masks.spineIdx[2];
			Xf want{}, have{};
			if (w <= 0.0f || sp2 <= 0 || sp2 >= numBones || !ModelTransform(whole, numBones, sk.parents, sp2, want) || !ModelTransform(pose, numBones, sk.parents, sp2, have)) return;
			const float turn = std::clamp(VerticalTwist(want.q, have.q) * kChest, -kMax, kMax) * w;
			for (const auto b : masks.spineIdx) TurnSpine0(pose, numBones, sk, b, turn / 3.0f);
		}

		struct BowLowerChest
		{
			float at{ 0.0f }, speed{ 0.0f };
			bool on{ false };
		};

		void GuideBowLowerChest(BowLowerChest& c, const RE::hkQsTransform* clip, const RE::hkQsTransform* source, bool redraw, const BoneMaskCache& masks, const SkeletonInfo& sk, float dt, float w,
			RE::hkQsTransform* pose, std::int32_t numBones)
		{
			using namespace ArmMath;
			constexpr float kLowered = -47.0f * kPi / 180.0f, kRate = 9.0f, kMost = 75.0f * kPi / 180.0f;
			const auto sp2 = masks.spineIdx[2];
			Xf have{}, rest{}, x{};
			if (sp2 <= 0 || sp2 >= numBones || !sk.refPose || sk.numRef < numBones || !ModelTransform(pose, numBones, sk.parents, sp2, have) || !ModelTransform(sk.refPose, numBones, sk.parents, sp2, rest)) return;
			const float goal = redraw && ModelTransform(clip, numBones, sk.parents, sp2, x) ? VerticalTwist(x.q, rest.q) : kLowered;
			if (!c.on) {
				c.on = true;
				c.speed = 0.0f;
				c.at = source && ModelTransform(source, numBones, sk.parents, sp2, x) ? VerticalTwist(x.q, rest.q) : goal;
			}
			const float off = WrapPi(c.at - goal), j = (c.speed + kRate * off) * dt, e = std::exp(-kRate * dt);
			c.at = goal + (off + j) * e;
			c.speed = (c.speed - kRate * j) * e;
			const float turn = std::clamp(WrapPi(c.at - VerticalTwist(have.q, rest.q)), -kMost, kMost) * w;
			for (const auto b : masks.spineIdx) TurnSpine0(pose, numBones, sk, b, turn / 3.0f);
		}

		void GuideBowLowerHead(const RE::hkQsTransform* clip, const RE::hkQsTransform* source, const ArmMath::Q4 (&base)[2], const BoneMaskCache& masks, const SkeletonInfo& sk, float keep, float w, float by,
			RE::hkQsTransform* pose, std::int32_t numBones)
		{
			using namespace ArmMath;
			const std::int16_t bone[2]{ masks.neckIdx, masks.headIdx }, sp2 = masks.spineIdx[2];
			Xf chest{}, is[2]{}, own{}, look{};
			if (by <= 0.0f || sp2 <= 0 || sp2 >= numBones || !ModelTransform(pose, numBones, sk.parents, sp2, chest)) return;
			Q4 want[2]{};
			const auto take = [&](const RE::hkQsTransform* from, float share) {
				if (!ModelTransform(from, numBones, sk.parents, sp2, own)) return false;
				const float half = VerticalTwist(chest.q, own.q) * 0.5f;
				for (int i = 0; i < 2; ++i) {
					if (!ModelTransform(from, numBones, sk.parents, bone[i], look)) return false;
					const Q4 q = i == 0 ? Norm(Mul(Yaw(half), look.q)) : look.q;
					want[i] = share >= 1.0f ? q : Slerp(want[i], q, share);
				}
				return true;
			};
			if (!take(clip, 1.0f) || (source && keep > 0.0f && !take(source, keep))) return;
			for (int i = 0; i < 2; ++i) {
				if (!ModelTransform(pose, numBones, sk.parents, bone[i], is[i])) return;
			}
			for (int i = 0; i < 2; ++i) SetModelTurn(pose, numBones, sk, bone[i], Slerp(is[i].q, Slerp(base[i], want[i], w), by));
		}

		void ApplyBowLower(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			struct State
			{
				std::uint32_t serial{ 0 };
				bool done{ true };
				bool sampled{ false };
				bool redraw{ false };
				float out{ 1.0f };
				float legs{ 0.0f };
				float swim{ 0.0f };
				float time{ 0.0f };
				float sourceAge{ 0.0f };
				float drawFor{ -1.0f };
				BowLowerChest chest;
				std::vector<RE::hkQsTransform> source;
				std::chrono::steady_clock::time_point last{};
			};
			static State s_state[2];
			const int view = masks.isFirstPerson ? 1 : 0;
			const auto serial = g_bowLowerSerial.load(std::memory_order_relaxed);
			auto& s = s_state[view];
			if (serial == 0 || (serial == s.serial && s.done)) return;
			BowLowerRequest b;
			{
				std::lock_guard lk(g_bowLowerMutex);
				b = g_bowLower;
			}
			const auto now = std::chrono::steady_clock::now();
			const float el = std::chrono::duration<float>(now - b.at).count();
			const bool still = !masks.isFirstPerson && b.clip != 2 && !req.isMoving && !req.isSprinting && !req.isInAir && !req.isMounted && !req.isSwimming;
			const bool swims = !masks.isFirstPerson && b.clip != 2 && !req.isMounted && (req.isSwimming || req.swimLook);
			const auto takeSource = [&] {
				const auto& g = g_guard[view];
				s.source.clear();
				s.sourceAge = 0.0f;
				if (std::ssize(g.shown) == numBones && now - g.shownAt < std::chrono::milliseconds(200)) s.source = g.shown;
			};
			if (s.serial != b.serial) {
				s = {};
				s.serial = b.serial;
				s.done = false;
				s.legs = still ? 1.0f : 0.0f;
				s.swim = swims ? 1.0f : 0.0f;
				s.last = now;
				takeSource();
			}
			const float dt = std::clamp(std::chrono::duration<float>(now - s.last).count(), 0.0f, 0.05f);
			s.last = now;
			s.sourceAge += dt;
			s.legs = std::clamp(s.legs + (still ? dt : -dt) / 0.18f, 0.0f, 1.0f);
			s.swim = std::clamp(s.swim + (swims ? dt : -dt) / 0.18f, 0.0f, 1.0f);
			float w = 1.0f, upright = 1.0f;
			if (b.leave == BowLowerRequest::Leave::kRedraw) {
				if (!s.redraw) {
					s.redraw = true;
					takeSource();
				}
				if (SinceStamp(g_bowDrawAt) < std::chrono::milliseconds(100) && std::chrono::steady_clock::duration(g_bowDrawStartedAt.load()) >= b.leaveAt.time_since_epoch()) {
					if (s.drawFor < 0.0f) takeSource();
					s.drawFor = std::max(0.0f, s.drawFor) + dt;
					s.time = g_bowDrawTime.load();
				}
				const float waited = std::chrono::duration<float>(now - b.leaveAt).count();
				if (s.drawFor > 0.22f || (s.drawFor < 0.0f && waited > 0.35f)) s.out -= dt / 0.18f;
			} else {
				s.time = b.curve.At(el);
				const float length = b.curve.Length(), end = std::min(0.30f, length);
				w = 1.0f - Smooth01((el - (length - end)) / end);
				const float lie = std::min(0.45f, length);
				upright = 1.0f - Smooth01((el - (length - lie)) / lie);
				if (b.leave == BowLowerRequest::Leave::kFade) s.out -= dt / 0.20f;
				if (el >= length) s.out = 0.0f;
			}
			if (req.dodgeActive || req.poseBusy || !req.isWeaponDrawn) s.out -= dt / 0.12f;
			if (s.out <= 0.0f) {
				s.done = true;
				s.source.clear();
				static std::atomic_int s_logged{ 0 };
				if (GetConfig().logDiagnostics && s_logged.fetch_add(1) < 60) {
					logger::info("Bow lowered: {} person, {:.2f} s{}{}", masks.isFirstPerson ? "first" : "third", el,
						s.redraw ? (s.drawFor >= 0.0f ? ", into the next draw" : ", no next draw came") : el < b.curve.Length() ? ", ended early" : "",
						s.sampled ? "" : " (the draw clip was not found, plain blend)");
				}
				return;
			}
			static constexpr const char* kClips[3] = { "Animations\\Bow_DrawLight.hkx", "Animations\\SneakBow_DrawLight.hkx",
				"Animations\\horse_rider\\Patch\\MC_Bow_DrawLight.hkx" };
			thread_local std::vector<RE::hkQsTransform> tl_clip;
			tl_clip.assign(pose, pose + numBones);
			if (SampleClipIntoPose(ctx, kClips[std::clamp(b.clip, 0, 2)], s.time, 1.0f, masks.isFirstPerson ? &masks.upperBody : nullptr, tl_clip.data(), numBones)) s.sampled = true;
			const float keep = std::ssize(s.source) == numBones ? 1.0f - Smooth01(s.sourceAge / 0.25f) : 0.0f;
			const float legs = Smooth01(s.legs);
			w *= Smooth01(s.out);
			SkeletonInfo sk{};
			const bool guide = s.sampled && !masks.isFirstPerson && b.clip != 2 && legs < 1.0f && GetSkeletonInfo(ctx, numBones, sk) && sk.parents;
			ArmMath::Q4 base[2]{};
			bool looks = guide && GetConfig().bowLandingTurn && !REL::Module::IsVR();
			for (int i = 0; looks && i < 2; ++i) {
				const std::int16_t bone = i ? masks.headIdx : masks.neckIdx;
				ArmMath::Xf x{};
				looks = bone > 0 && bone < numBones && ModelTransform(pose, numBones, sk.parents, bone, x);
				base[i] = x.q;
			}
			BlendBowLower(tl_clip.data(), keep > 0.0f ? s.source.data() : nullptr, masks, keep, legs, w, pose, numBones);

			const float swim = Smooth01(s.swim);
			if (const float hold = s.sampled ? swim * upright * Smooth01(s.out) : 0.0f; hold > 0.0f) {
				const bool src = std::ssize(s.source) == numBones;
				for (const auto i : { masks.comIdx, masks.spineIdx[0] }) {
					if (i <= 0 || i >= numBones || !IsValidPoseTransform(tl_clip[i]) || !IsValidPoseTransform(pose[i])) continue;
					const bool from = src && IsValidPoseTransform(s.source[i]);
					pose[i].rotation = SlerpQuat(pose[i].rotation, from ? SlerpQuat(tl_clip[i].rotation, s.source[i].rotation, keep) : tl_clip[i].rotation, hold);
					if (i != masks.comIdx || !from) continue;
					for (int k = 0; k < 3; ++k) pose[i].translation.quad.m128_f32[k] = std::lerp(pose[i].translation.quad.m128_f32[k], s.source[i].translation.quad.m128_f32[k], hold);
				}
			}
			if (guide) {
				if (GetConfig().bowLandingTurn && !REL::Module::IsVR()) {
					GuideBowLowerChest(s.chest, tl_clip.data(), std::ssize(s.source) == numBones ? s.source.data() : nullptr, s.redraw, masks, sk, dt, upright * Smooth01(s.out) * (1.0f - legs) * (1.0f - swim), pose, numBones);
					if (looks) GuideBowLowerHead(tl_clip.data(), std::ssize(s.source) == numBones ? s.source.data() : nullptr, base, masks, sk, keep, w, (1.0f - legs) * (1.0f - swim), pose, numBones);
				} else {
					TurnBowLowerChest(tl_clip.data(), masks, sk, w * (1.0f - legs) * (1.0f - swim) * (1.0f - keep), pose, numBones);
				}
			}
		}

		bool BowLowerPlaying()
		{
			if (g_bowLowerSerial.load(std::memory_order_relaxed) == 0) return false;
			std::lock_guard lk(g_bowLowerMutex);
			const auto& b = g_bowLower;
			return b.leave == BowLowerRequest::Leave::kNo && b.curve.n > 0 &&
				std::chrono::duration<float>(std::chrono::steady_clock::now() - b.at).count() < b.curve.Length() - 0.30f;
		}

		bool BowLowerShown()
		{
			if (g_bowLowerSerial.load(std::memory_order_relaxed) == 0) return false;
			std::lock_guard lk(g_bowLowerMutex);
			const auto& b = g_bowLower;
			return b.curve.n > 0 && std::chrono::duration<float>(std::chrono::steady_clock::now() - b.at).count() < b.curve.Length();
		}

		struct BowString
		{
			const RE::BShkbAnimationGraph* graph{ nullptr };
			std::vector<std::pair<float, std::vector<RE::hkQsTransform>>> poses;
			std::uint32_t logged{ 0 };
		};
		std::atomic_bool g_bowStringOn{ false };
		std::mutex g_bowStringMutex;
		BowString g_bowString[2];

		void ApplyBowString(const RE::BShkbAnimationGraph* ag, HavokLayout::hkbGeneratorOutput& output)
		{
			std::lock_guard lk(g_bowStringMutex);
			auto* s = !ag ? nullptr : g_bowString[0].graph == ag ? &g_bowString[0] : g_bowString[1].graph == ag ? &g_bowString[1] : nullptr;
			RE::hkQsTransform* pose = nullptr;
			std::int32_t n = 0;
			if (!s || !GetTrack2Pose(output, pose, n)) return;
			BowLowerRequest b;
			{
				std::lock_guard lk2(g_bowLowerMutex);
				b = g_bowLower;
			}
			auto& p = s->poses;
			const float el = std::chrono::duration<float>(std::chrono::steady_clock::now() - b.at).count();
			if (g_bowLowerSerial.load() != 0 && b.leave == BowLowerRequest::Leave::kNo && el < b.curve.Length()) {
				const float at = b.curve.At(el);
				if (at <= kBowClipPull || p.size() < 2 || std::ssize(p.front().second) != n) return;
				std::size_t hi = 1;
				while (hi + 1 < p.size() && p[hi].first < at) ++hi;
				const auto& [t0, a] = p[hi - 1];
				const auto& [t1, c] = p[hi];
				const float u = std::clamp((at - t0) / std::max(0.001f, t1 - t0), 0.0f, 1.0f);
				for (std::int32_t i = 0; i < n; ++i) {
					if (!IsValidPoseTransform(a[i]) || !IsValidPoseTransform(c[i])) continue;
					pose[i].rotation = SlerpQuat(a[i].rotation, c[i].rotation, u);
					for (int k = 0; k < 3; ++k) pose[i].translation.quad.m128_f32[k] = std::lerp(a[i].translation.quad.m128_f32[k], c[i].translation.quad.m128_f32[k], u);
				}
				if (s->logged != b.serial) {
					s->logged = b.serial;
					static std::atomic_int s_logs{ 0 };
					if (GetConfig().logDiagnostics && s_logs.fetch_add(1) < 20) logger::info("Bow string: goes back with the hand from {:.2f} s of the draw ({} poses, {} bones)", at, p.size(), n);
				}
				return;
			}
			const float t = SinceStamp(g_bowDrawAt) < std::chrono::milliseconds(100) ? g_bowDrawTime.load() : kBowClipLen;
			if (!p.empty() && (t < p.back().first - 0.1f || std::ssize(p.front().second) != n)) p.clear();
			if (t < kBowClipPull - 0.1f || p.size() >= 48 || (!p.empty() && t < p.back().first + 0.02f)) return;
			p.emplace_back(t, std::vector<RE::hkQsTransform>(pose, pose + n));
		}

		void ApplyFastGuard(const RE::hkbContext& ctx, const BoneMaskCache& masks, bool walking, bool ground, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			auto& g = g_guard[masks.isFirstPerson ? 1 : 0];
			const auto now = std::chrono::steady_clock::now();
			const float dt = std::clamp(std::chrono::duration<float>(now - g.last).count(), 0.0f, 0.05f);
			g.last = now;
			const float blend = GetConfig().blockCancelBlend;
			const float since = Blocking::SecondsSinceAttackCancel();
			const bool cancelled = since >= 0.0f && (g.lastSince < 0.0f || since < g.lastSince);
			g.lastSince = since;
			if (cancelled) {
				g.source.clear();
				if (blend > 0.001f && std::ssize(g.shown) == numBones && now - g.shownAt < std::chrono::milliseconds(200)) g.source = g.shown;
				g.start = now;
				g.torso = walking ? 0.0f : 1.0f;
				g.rec = {};
				SkeletonInfo sk{};
				if (ground && GetConfig().blockCancelRecovery && !g.source.empty() && GetSkeletonInfo(ctx, numBones, sk) && sk.parents) BeginLungeRecovery(sk, masks, g, numBones);
			}
			g.torso = std::clamp(g.torso + (walking ? -dt : dt) / 0.2f, 0.0f, 1.0f);
			const bool have = std::ssize(g.pose) == numBones && now - g.at < std::chrono::milliseconds(60);
			if (have && !masks.isFirstPerson && GetConfig().logDiagnostics) {
				std::lock_guard lk(g_guardClipMutex);
				for (std::size_t k = 0; k < g_guardClip.size(); ++k) {
					const auto i = masks.guardIdx[k];
					if (i <= 0 || i >= numBones) continue;
					for (int c = 0; c < 4; ++c) g_guardClip[k][c] = g.pose[i].rotation.vec.quad.m128_f32[c];
				}
				g_guardClipAt = now;
			}
			const bool rising = blend > 0.001f && since >= 0.0f && since < 0.26f && have;
			const bool fromSource = std::ssize(g.source) == numBones;

			if (rising && fromSource) g.weight = 1.0f;
			else g.weight = std::clamp(g.weight + (rising ? dt / std::max(0.02f, blend) : -dt / 0.14f), 0.0f, 1.0f);
			if (g.weight > 0.0f && std::ssize(g.pose) == numBones) {
				const float w = 1.0f - (1.0f - g.weight) * (1.0f - g.weight);
				for (std::int32_t i = 1; i < numBones && i < std::ssize(masks.upperBody); ++i) {
					if (!masks.upperBody[i] || !IsValidPoseTransform(g.pose[i]) || !IsValidPoseTransform(pose[i])) continue;
					const float wb = i < std::ssize(masks.armsOnly) && masks.armsOnly[i] ? w : w * g.torso;
					pose[i].rotation = SlerpQuat(pose[i].rotation, g.pose[i].rotation, wb);
					for (int k = 0; k < 3; ++k) {
						auto& t = pose[i].translation.quad.m128_f32[k];
						t = std::lerp(t, g.pose[i].translation.quad.m128_f32[k], wb);
					}
				}
			}
			float sinceStart = std::chrono::duration<float>(now - g.start).count();
			SkeletonInfo skRec{};
			if (fromSource && (g.rec.pending || g.rec.active) && (!GetSkeletonInfo(ctx, numBones, skRec) || !skRec.parents)) g.rec = {};
			if (fromSource && (g.rec.pending || g.rec.active)) {
				const char* ends = LungeRecoveryEnds(g.rec, ground, since);
				const bool running = g.rec.active;
				if (!ends && g.rec.pending) {
					if (have) PlanLungeRecovery(skRec, masks, g, walking, numBones);
					else if (sinceStart > 0.10f) g.rec.pending = false;
					if (!g.rec.pending && !g.rec.active) ends = have ? "close to the guard" : "no guard clip";
				}
				if (ends) {
					if (std::ssize(g.shown) == numBones) {
						g.source = g.shown;
						g.start = now - std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<float>(dt));
					}
					static std::atomic_int s_endLogs{ 0 };
					if (running && GetConfig().logDiagnostics && s_endLogs.fetch_add(1) < 40) logger::info("Block cancel: the step back ended early at {:.2f} s ({})", sinceStart, ends);
					sinceStart = dt;
					g.rec = {};
				}
			}
			if (fromSource && (g.rec.pending || g.rec.active)) {
				if (!ApplyLungeRecovery(skRec, masks, g, sinceStart, blend, ground, pose, numBones)) {
					g.source.clear();
					static std::atomic_int s_recLogs{ 0 };
					if (GetConfig().logDiagnostics && s_recLogs.fetch_add(1) < 80) {
						logger::info("Block cancel: stepped back into the guard in {:.2f} s ({:.0f} units off it, {} foot first, legs solved {}); standing feet slid {:.0f}, head at most {:.0f} u/s, reach short by {:.0f}",
							g.rec.dur, g.rec.size, g.rec.first == 0 ? "left" : "right", g.rec.legs, g.rec.slip, g.rec.headTop, g.rec.over);
					}
					g.rec = {};
				}
			} else if (fromSource) {
				const float t = sinceStart / std::max(0.02f, blend);
				if (t >= 1.0f) {
					g.source.clear();
					static std::atomic_int s_logged{ 0 };
					if (GetConfig().logDiagnostics && s_logged.fetch_add(1) < 40) {
						logger::info("Block cancel: pose blended into the guard in {:.2f} s ({} person, guard clip={})", t * blend,
							masks.isFirstPerson ? "first" : "third", have);
					}
				} else {
					const float keep = 1.0f - t * t * (3.0f - 2.0f * t);
					for (std::int32_t i = 1; i < numBones; ++i) {
						if (i == masks.camControlIdx || i >= std::ssize(masks.validBoneMask) || !masks.validBoneMask[i]) continue;
						if (!IsValidPoseTransform(g.source[i]) || !IsValidPoseTransform(pose[i])) continue;
						pose[i].rotation = SlerpQuat(pose[i].rotation, g.source[i].rotation, keep);
						for (int k = 0; k < 3; ++k) {
							auto& v = pose[i].translation.quad.m128_f32[k];
							v = std::lerp(v, g.source[i].translation.quad.m128_f32[k], keep);
						}
					}
				}
			}
			g.shown.assign(pose, pose + numBones);
			g.shownAt = now;
		}

		bool BowTurnTakesDraw();

		void ApplyBowSprintCrossFade(const RE::hkbContext& ctx, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			static std::vector<RE::hkQsTransform> s_shown, s_before, s_off;
			static bool s_prevBow = false, s_prevCarry = false, s_fading = false;
			static float s_dur = 0.25f;
			static std::chrono::steady_clock::time_point s_start{}, s_lastFrame{}, s_beforeFrame{};
			const auto now = std::chrono::steady_clock::now();
			const bool bow = DualMounted::IsBowSprinting();
			const bool carry = DualMounted::IsBowSprintCarry();
			const bool fresh = std::ssize(s_shown) == numBones && now - s_lastFrame < std::chrono::milliseconds(200);
			const char* why = nullptr;
			const bool turns = GetConfig().bowLandingTurn && !REL::Module::IsVR() && (carry || DualMounted::IsBowShotOver());
			const bool draws = GetConfig().bowLandingTurn && !REL::Module::IsVR() && BowTurnTakesDraw();
			if (bow && !s_prevBow) why = turns || draws ? nullptr : "draw while sprinting";
			else if (carry && !s_prevCarry) why = turns ? nullptr : "shot ended";
			else if (!carry && s_prevCarry) why = "game sprint took over";
			else if (!bow && s_prevBow && !s_prevCarry) why = "bow sprint ended";
			s_prevBow = bow;
			s_prevCarry = carry;
			if (why && fresh && GetConfig().enabled) {
				s_off.assign(pose, pose + numBones);

				const float step = std::chrono::duration<float>(s_lastFrame - s_beforeFrame).count(), since = std::chrono::duration<float>(now - s_lastFrame).count();
				const float ahead = GetConfig().bowLandingTurn && !REL::Module::IsVR() && std::ssize(s_before) == numBones && step > 0.004f && step < 0.1f ? std::min(since / step, 1.0f) : 0.0f;
				for (std::int32_t i = 0; i < numBones; ++i) {
					auto a = s_shown[i];
					const auto& b = pose[i];
					if (ahead > 0.0f) {
						RE::hkQuaternion back = s_before[i].rotation, none{};
						none.vec.quad.m128_f32[3] = 1.0f;
						for (int k = 0; k < 3; ++k) back.vec.quad.m128_f32[k] = -back.vec.quad.m128_f32[k];
						const auto turn = MulQuat(a.rotation, back);
						const bool leg = i < std::ssize(masks.lowerBody) && masks.lowerBody[i];
						if (std::abs(turn.vec.quad.m128_f32[3]) > (leg ? 0.966f : 0.9954f)) a.rotation = MulQuat(SlerpQuat(none, turn, ahead), a.rotation);
						for (int k = 0; k < 3; ++k) {
							const float d = a.translation.quad.m128_f32[k] - s_before[i].translation.quad.m128_f32[k];
							if (std::abs(d) < 4.0f) a.translation.quad.m128_f32[k] += d * ahead;
						}
					}
					RE::hkQuaternion inv = b.rotation;
					for (int k = 0; k < 3; ++k) inv.vec.quad.m128_f32[k] = -inv.vec.quad.m128_f32[k];
					auto q = MulQuat(a.rotation, inv);
					if (q.vec.quad.m128_f32[3] < 0.0f) {
						for (int k = 0; k < 4; ++k) q.vec.quad.m128_f32[k] = -q.vec.quad.m128_f32[k];
					}
					s_off[i].rotation = q;
					for (int k = 0; k < 3; ++k) {
						s_off[i].translation.quad.m128_f32[k] = a.translation.quad.m128_f32[k] - b.translation.quad.m128_f32[k];
					}
				}
				s_start = now;
				s_dur = std::strcmp(why, "draw while sprinting") == 0 ? 0.20f : 0.25f;
				s_fading = true;
				static std::atomic_int s_logged{ 0 };
				if (GetConfig().logDiagnostics && s_logged.fetch_add(1) < 60) {
					logger::info("Bow sprint cross-fade: {} ({:.2f} s from the last shown pose)", why, s_dur);
				}
			}
			if (s_fading && std::ssize(s_off) == numBones) {
				const float t = std::chrono::duration<float>(now - s_start).count() / s_dur;
				if (t >= 1.0f) {
					s_fading = false;
				} else {
					const float keep = 1.0f - t * t * (3.0f - 2.0f * t);
					RE::hkQuaternion ident{};
					ident.vec.quad.m128_f32[3] = 1.0f;
					const int cam = CameraControlBone(ctx, numBones);
					for (std::int32_t i = 1; i < numBones; ++i) {
						if (i == cam || i == masks.camControlIdx) continue;
						if (i >= std::ssize(masks.validBoneMask) || !masks.validBoneMask[i]) continue;
						if (!IsValidPoseTransform(pose[i])) continue;
						pose[i].rotation = MulQuat(SlerpQuat(ident, s_off[i].rotation, keep), pose[i].rotation);
						for (int axis = 0; axis < 3; ++axis) {
							pose[i].translation.quad.m128_f32[axis] += s_off[i].translation.quad.m128_f32[axis] * keep;
						}
					}
				}
			}
			s_before.swap(s_shown);
			s_beforeFrame = s_lastFrame;
			s_shown.assign(pose, pose + numBones);
			s_lastFrame = now;
		}

		void ApplyRollFootGround(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks,
			RE::hkQsTransform* pose, std::int32_t numBones)
		{
			using namespace ArmMath;
			static std::chrono::steady_clock::time_point s_lastActive{};
			static float s_lastLift = 0.0f;
			const auto now = std::chrono::steady_clock::now();
			float w = 0.0f;
			if (req.dodgeActive && req.dodgeUseRoll && !req.dodgeIsSlide && !req.dodgeFromSneak && !req.isInAir) {
				const float rollEl = req.dodgeElapsed - std::max(0.0f, req.dodgeWindup);
				const float rollDur = std::max(0.1f, req.dodgeDuration - std::max(0.0f, req.dodgeWindup));
				w = std::clamp((rollEl - 0.45f * rollDur) / (0.10f * rollDur), 0.0f, 1.0f);
				if (w > 0.0f) s_lastActive = now;
			} else {
				const float since = std::chrono::duration<float>(now - s_lastActive).count();
				w = since < 0.25f && !req.isInAir ? 1.0f - since / 0.25f : 0.0f;
			}
			const std::int16_t com = masks.comIdx, lf = masks.arm.lFoot, rf = masks.rFootIdx;
			if (w <= 0.0f || com <= 0 || lf <= 0 || rf <= 0 || com >= numBones || lf >= numBones || rf >= numBones) return;
			SkeletonInfo sk{};
			if (!GetSkeletonInfo(ctx, numBones, sk) || !sk.parents || !sk.refPose || sk.numRef < numBones) return;
			Xf refL{}, refR{}, curL{}, curR{}, comParent{};
			if (!ModelTransform(sk.refPose, numBones, sk.parents, lf, refL) || !ModelTransform(sk.refPose, numBones, sk.parents, rf, refR) ||
				!ModelTransform(pose, numBones, sk.parents, lf, curL) || !ModelTransform(pose, numBones, sk.parents, rf, curR)) return;
			const float standZ = std::min(refL.t.z, refR.t.z);
			const float lowZ = std::min(curL.t.z, curR.t.z);
			const float lift = std::clamp(standZ - lowZ, 0.0f, 20.0f) * w;
			if (lift < 0.05f) return;
			Q4 parentQ{};
			if (const std::int32_t p = sk.parents[com]; p >= 0) {
				if (!ModelTransform(pose, numBones, sk.parents, p, comParent)) return;
				parentQ = comParent.q;
			}
			const V3 local = Rot(Conj(parentQ), V3{ 0.0f, 0.0f, lift });
			auto& t = pose[com].translation.quad.m128_f32;
			t[0] += local.x;
			t[1] += local.y;
			t[2] += local.z;
			if (GetConfig().logDiagnostics && lift > s_lastLift + 2.0f) {
				static int s_logged = 0;
				if (s_logged++ < 40) logger::info("Roll end feet: lower foot {:.1f} under its standing height, hips lifted {:.1f}", standZ - lowZ, lift);
			}
			s_lastLift = req.dodgeActive ? std::max(s_lastLift, lift) : 0.0f;
		}

		std::atomic<int> g_playerSwimLook{ -1 };

		struct SwimLookFade
		{
			std::vector<RE::hkQsTransform> last;
			std::vector<RE::hkQsTransform> source;
			std::chrono::steady_clock::time_point lastSeen{};
			std::chrono::steady_clock::time_point start{};
			float duration{ 0.30f };
			std::uint32_t applied{ 0 };
		};
		SwimLookFade g_swimLookFade;

		void ApplySwimLookFade(const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			auto& st = g_swimLookFade;
			const auto now = std::chrono::steady_clock::now();
			if (req.swimFadeToken != st.applied) {
				st.applied = req.swimFadeToken;
				const bool fresh = std::ssize(st.last) == numBones && now - st.lastSeen <= 250ms;
				if (fresh && !req.dodgeActive) {
					st.source = st.last;
					st.start = now;
					st.duration = std::clamp(req.swimFadeDuration, 0.05f, 0.80f);
				}
				static std::atomic_int s_logged{ 0 };
				if (GetConfig().logDiagnostics && s_logged.fetch_add(1) < 60) {
					logger::info("Swim look fade: {} over {:.2f} s (final pose)", fresh && !req.dodgeActive ? "from the last pose" : "NOT started (no fresh pose / dodge)",
						st.duration);
				}
			}
			if (!st.source.empty()) {
				const float t = std::chrono::duration<float>(now - st.start).count() / std::max(0.05f, st.duration);
				if (t >= 1.0f || req.dodgeActive || std::ssize(st.source) != numBones) {
					st.source.clear();
				} else {
					const float w = t * t * (3.0f - 2.0f * t);
					for (std::int32_t i = 1; i < numBones; ++i) {
						if (i >= std::ssize(masks.validBoneMask) || !masks.validBoneMask[i]) continue;
						const auto& from = st.source[i];
						if (!IsValidPoseTransform(from) || !IsValidPoseTransform(pose[i])) continue;
						pose[i].rotation = SlerpQuat(from.rotation, pose[i].rotation, w);
						for (int axis = 0; axis < 3; ++axis) {
							auto& position = pose[i].translation.quad.m128_f32[axis];
							position = std::lerp(from.translation.quad.m128_f32[axis], position, w);
						}
					}
				}
			}
			st.last.assign(pose, pose + numBones);
			st.lastSeen = now;
		}

		std::atomic<std::int64_t> g_playerLandClipAt{ 0 };
		std::atomic<float> g_holdSprintPhase{ 0.0f };
		std::atomic<std::int64_t> g_holdSprintPhaseAt{ 0 };

		std::atomic<const RE::hkbClipGenerator*> g_gameSprintClip{ nullptr };

		std::atomic<const RE::hkbClipGenerator*> g_runClip{ nullptr };
		std::atomic<float> g_runPhase{ 0.0f }, g_runLength{ 0.633f };
		std::atomic<std::int64_t> g_runPhaseAt{ 0 };
		std::mutex g_runPathMutex;
		std::string g_runPath;

		int RunHands(const std::string& lower) { return lower.find("crossbow") != std::string::npos ? 2 : lower.find("bow_") != std::string::npos ? 1 : 0; }
		std::atomic_int g_handsNow{ 0 };
		int g_runHands = -1;
		std::atomic<float> g_gameSprintOffset{ 0.0f }, g_gameSprintPhase{ 0.0f };
		std::atomic<std::int64_t> g_gameSprintPhaseAt{ 0 };

		bool BowStraight();
		float BowLayerTwist(const ActorPoseRequest& req);

		void ApplySteadyAirTorso(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks,
			RE::hkQsTransform* pose, std::int32_t numBones)
		{
			static bool s_held = false;
			static RE::hkQuaternion s_twist{};
			static bool s_straight = false;
			if (const bool straight = BowStraight(); std::exchange(s_straight, straight) != straight && straight) s_held = false;
			const float w = std::clamp(req.steadyAirWeight, 0.0f, 1.0f);
			if (w <= 0.001f || masks.isFirstPerson || numBones <= 0) {
				s_held = false;
				return;
			}
			constexpr const char* kFall = "Animations\\mt_jumpfall.hkx";
			constexpr const char* kIdle = "Animations\\mt_idle.hkx";
			thread_local std::vector<RE::hkQsTransform> tl_f, tl_i;
			tl_f.assign(pose, pose + numBones);
			const bool sampled = SampleClipIntoPose(ctx, kFall, 0.0f, 1.0f, nullptr, tl_f.data(), numBones);
			static std::atomic_int s_logged{ 0 };
			static std::atomic_int s_lastSampled{ -1 };
			if (GetConfig().logDiagnostics && s_lastSampled.exchange(sampled ? 1 : 0) != (sampled ? 1 : 0) && s_logged.fetch_add(1) < 40) {
				logger::info("Steady upper body in the air: {}", sampled ? "falling pose held (MT_JumpFall first frame)" :
					"MT_JumpFall not loaded yet");
			}
			if (!sampled) return;

			const float curl = std::clamp(GetConfig().fallTorsoCurl, 0.0f, 1.0f);
			bool haveIdle = false;
			if (curl < 0.999f) {
				tl_i.assign(pose, pose + numBones);
				haveIdle = SampleClipIntoPose(ctx, kIdle, 0.0f, 1.0f, nullptr, tl_i.data(), numBones);
			}
			auto conj = [](RE::hkQuaternion q) {
				for (int k = 0; k < 3; ++k) q.vec.quad.m128_f32[k] = -q.vec.quad.m128_f32[k];
				return q;
			};
			const RE::hkQuaternion root = pose[0].rotation;

			const float lw = w * (1.0f - Smooth01((req.landReach - 0.3f) / 0.5f));
			const std::int16_t com = masks.comIdx, sp0 = masks.spineIdx[0];
			const bool comOk = com > 0 && com < numBones;
			RE::hkQuaternion comTarget{};
			if (comOk) {
				const RE::hkQuaternion t0 = MulQuat(root, tl_f[com].rotation);
				comTarget = haveIdle ? SlerpQuat(MulQuat(root, tl_i[com].rotation), t0, curl) : t0;
				if (!s_held) {
					const RE::hkQuaternion d = MulQuat(MulQuat(root, pose[com].rotation), conj(comTarget));
					const float tz = d.vec.quad.m128_f32[2], tw = d.vec.quad.m128_f32[3];
					const float len = std::sqrt(tz * tz + tw * tw);
					s_twist = RE::hkQuaternion{};
					s_twist.vec.quad.m128_f32[2] = len > 1e-6f ? tz / len : 0.0f;
					s_twist.vec.quad.m128_f32[3] = len > 1e-6f ? tw / len : 1.0f;
					if (GetConfig().bowLandingTurn && !REL::Module::IsVR() && req.rightHandType == 7 && !s_straight) {
						const float a = BowLayerTwist(req) * 0.5f, z = s_twist.vec.quad.m128_f32[2], c = s_twist.vec.quad.m128_f32[3];
						s_twist.vec.quad.m128_f32[2] = z * std::cos(a) + c * std::sin(a);
						s_twist.vec.quad.m128_f32[3] = c * std::cos(a) - z * std::sin(a);
					}
					s_held = true;
				}
				const RE::hkQuaternion heldLocal = MulQuat(conj(root), MulQuat(s_twist, comTarget));
				pose[com].rotation = SlerpQuat(pose[com].rotation, heldLocal, lw);
				for (int k = 0; k < 3; ++k) {
					auto& p = pose[com].translation.quad.m128_f32[k];
					p = std::lerp(p, tl_f[com].translation.quad.m128_f32[k], 0.6f * lw);
				}
			}

			SampleClipIntoPose(ctx, kFall, 0.0f, 0.6f * lw, &masks.lowerBody, pose, numBones);

			const RE::hkQuaternion comNow = comOk ? MulQuat(root, pose[com].rotation) : RE::hkQuaternion{};
			const std::int32_t n = std::min<std::int32_t>(numBones, static_cast<std::int32_t>(masks.jumpTorso.size()));
			for (std::int32_t b = 1; b < n; ++b) {
				if (!masks.jumpTorso[b]) continue;
				RE::hkQuaternion target = haveIdle ? SlerpQuat(tl_i[b].rotation, tl_f[b].rotation, curl) : tl_f[b].rotation;
				if (b == sp0 && comOk) {
					target = MulQuat(conj(comNow), MulQuat(s_twist, MulQuat(comTarget, target)));
				}
				pose[b].rotation = SlerpQuat(pose[b].rotation, target, w);
				for (int k = 0; k < 3; ++k) {
					auto& p = pose[b].translation.quad.m128_f32[k];
					p = std::lerp(p, tl_f[b].translation.quad.m128_f32[k], w);
				}
			}
		}

		float VerticalTwist(const ArmMath::Q4& to, const ArmMath::Q4& from)
		{
			using namespace ArmMath;
			Q4 d = Norm(Mul(to, Conj(from)));
			if (d.w < 0.0f) d = { -d.x, -d.y, -d.z, -d.w };
			return 2.0f * std::atan2(d.z, d.w);
		}

		void TurnSpine0(RE::hkQsTransform* pose, std::int32_t numBones, const SkeletonInfo& sk, std::int16_t spine, float angle)
		{
			using namespace ArmMath;
			Xf parent{};
			if (spine <= 0 || spine >= numBones || !sk.parents || sk.parents[spine] < 0 ||
				!ModelTransform(pose, numBones, sk.parents, sk.parents[spine], parent)) {
				return;
			}
			const Q4 local = LoadQ(pose[spine].rotation);
			StoreQ(pose[spine].rotation, Norm(Mul(Mul(Mul(Conj(parent.q), Yaw(angle)), parent.q), local)));
		}

		bool ShareSpineTurn(RE::hkQsTransform* pose, std::int32_t numBones, const SkeletonInfo& sk, const BoneMaskCache& masks,
			const ArmMath::Q4& a_s0, const ArmMath::Q4& a_s1, const ArmMath::Q4& a_chest, float legYaw, float w, const char* what, float hipShare = 0.42f, float hipMax = 42.0f * ArmMath::kPi / 180.0f)
		{
			using namespace ArmMath;
			const std::int16_t com = masks.comIdx, pel = masks.pelvisIdx, lt = masks.lThighIdx, rt = masks.rThighIdx;
			const std::int16_t sp0 = masks.spineIdx[0], sp1 = masks.spineIdx[1], sp2 = masks.spineIdx[2];
			for (const std::int16_t b : { com, pel, lt, rt, sp0, sp1, sp2 }) {
				if (b <= 0 || b >= numBones) return false;
			}
			if (!sk.parents || !sk.refPose || sk.numRef < numBones) return false;
			Xf restPel{}, rest0{}, rest1{}, rest2{}, thighL{}, thighR{}, pelNow{};
			if (!ModelTransform(sk.refPose, numBones, sk.parents, pel, restPel) || !ModelTransform(sk.refPose, numBones, sk.parents, sp0, rest0) ||
				!ModelTransform(sk.refPose, numBones, sk.parents, sp1, rest1) || !ModelTransform(sk.refPose, numBones, sk.parents, sp2, rest2) ||
				!ModelTransform(pose, numBones, sk.parents, lt, thighL) || !ModelTransform(pose, numBones, sk.parents, rt, thighR)) {
				return false;
			}
			const float total = WrapPi(VerticalTwist(a_chest, rest2.q) - legYaw);
			const float hips = std::clamp(total * hipShare, -hipMax, hipMax) * w;
			TurnSpine0(pose, numBones, sk, com, hips);
			const auto setModel = [&](std::int16_t bone, const Q4& q) {
				Xf parentNow{};
				if (ModelTransform(pose, numBones, sk.parents, sk.parents[bone], parentNow)) StoreQ(pose[bone].rotation, Norm(Mul(Conj(parentNow.q), q)));
			};
			setModel(lt, thighL.q);
			setModel(rt, thighR.q);
			if (!ModelTransform(pose, numBones, sk.parents, pel, pelNow)) return false;
			const Q4 fromHips = Norm(Mul(pelNow.q, Conj(restPel.q))), toChest = Norm(Mul(a_chest, Conj(rest2.q)));
			setModel(sp0, Slerp(a_s0, Mul(Slerp(fromHips, toChest, 1.0f / 3.0f), rest0.q), w));
			setModel(sp1, Slerp(a_s1, Mul(Slerp(fromHips, toChest, 2.0f / 3.0f), rest1.q), w));
			setModel(sp2, a_chest);
			static std::atomic_int s_logs{ 0 };
			static std::atomic<std::int64_t> s_at{ 0 };
			const auto now = std::chrono::steady_clock::now();
			if (w >= 1.0f && GetConfig().logDiagnostics && now - std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(s_at.load())) > std::chrono::seconds(1) &&
				s_logs.fetch_add(1) < 60) {
				s_at.store(now.time_since_epoch().count());
				const auto between = [](const Q4& p, const Q4& q) { return 2.0f * std::acos(std::min(1.0f, std::abs(QDot(p, q)))) * 57.3f; };
				Xf chestNow{};
				ModelTransform(pose, numBones, sk.parents, sp2, chestNow);
				logger::info("{}: chest {:.0f} degrees off the legs, hips take {:.0f}, each spine joint {:.0f}; chest moved off its own clip by {:.1f}", what, std::abs(total) * 57.3f,
					std::abs(hips) * 57.3f, between(fromHips, toChest) / 3.0f, between(chestNow.q, a_chest));
			}
			return true;
		}

		ArmMath::Q4 LeanOf(const ArmMath::Q4& a_turn, float& a_yaw)
		{
			using namespace ArmMath;
			a_yaw = WrapPi(VerticalTwist(a_turn, Q4{}));
			return Norm(Mul(a_turn, Yaw(-a_yaw)));
		}

		ArmMath::Q4 CapLean(const ArmMath::Q4& a_lean, float a_max)
		{
			using namespace ArmMath;
			const float arc = 2.0f * std::acos(std::min(1.0f, std::abs(a_lean.w))), knee = 0.6f * a_max;
			if (arc <= knee) return a_lean;
			const float to = knee + (a_max - knee) * std::tanh((arc - knee) / (a_max - knee));
			return Slerp(Q4{}, a_lean, to / arc);
		}

		bool CurveToChest(RE::hkQsTransform* pose, std::int32_t numBones, const SkeletonInfo& sk, const BoneMaskCache& masks,
			const ArmMath::Q4& a_chest, float w, const char* what, float hipShare = 0.42f, float hipMax = 42.0f * ArmMath::kPi / 180.0f)
		{
			using namespace ArmMath;
			const std::int16_t pel = masks.pelvisIdx;
			Xf pelNow{}, pelRest{};
			if (w <= 0.0f || pel <= 0 || pel >= numBones || !sk.parents || !sk.refPose || sk.numRef < numBones ||
				!ModelTransform(pose, numBones, sk.parents, pel, pelNow) || !ModelTransform(sk.refPose, numBones, sk.parents, pel, pelRest)) {
				return false;
			}
			thread_local std::vector<RE::hkQsTransform> tl_to;
			tl_to.assign(pose, pose + numBones);
			if (!ShareSpineTurn(tl_to.data(), numBones, sk, masks, a_chest, a_chest, a_chest, VerticalTwist(pelNow.q, pelRest.q), 1.0f, what, hipShare, hipMax)) return false;
			for (const std::int16_t b : { masks.comIdx, masks.lThighIdx, masks.rThighIdx, masks.spineIdx[0], masks.spineIdx[1], masks.spineIdx[2] }) {
				if (!IsValidPoseTransform(tl_to[b])) return false;
			}
			for (const std::int16_t b : { masks.comIdx, masks.lThighIdx, masks.rThighIdx, masks.spineIdx[0], masks.spineIdx[1], masks.spineIdx[2] }) {
				pose[b].rotation = SlerpQuat(pose[b].rotation, tl_to[b].rotation, std::min(w, 1.0f));
			}
			return true;
		}

		struct RootHips
		{
			ArmMath::Q4 com{};
			std::vector<RE::hkQsTransform> pose;
			std::chrono::steady_clock::time_point at{};
		};
		std::mutex g_rootHipsMutex;
		RootHips g_rootHips;

		std::array<std::atomic<float>, 10> g_turnTrace{};

		void TraceTurns(const SkeletonInfo& sk, const BoneMaskCache& masks, const RE::hkQsTransform* pose, std::int32_t numBones, int at)
		{
			using namespace ArmMath;
			const std::int16_t bone[3]{ masks.comIdx, masks.spineIdx[2], masks.headIdx };
			for (int i = 0; i < 3; ++i) {
				Xf x{}, rest{};
				if (sk.refPose && sk.numRef >= numBones && bone[i] > 0 && bone[i] < numBones && ModelTransform(pose, numBones, sk.parents, bone[i], x) && ModelTransform(sk.refPose, numBones, sk.parents, bone[i], rest)) {
					g_turnTrace[at + i].store(-WrapPi(VerticalTwist(x.q, rest.q)) * 57.3f);
				}
			}
		}

		void CaptureRootHips(const RE::hkbContext& ctx, const BoneMaskCache& masks, const RE::hkQsTransform* pose, std::int32_t numBones)
		{
			if (masks.isFirstPerson || masks.comIdx <= 0 || masks.comIdx >= numBones) return;
			SkeletonInfo sk{};
			ArmMath::Xf com{};
			if (!GetSkeletonInfo(ctx, numBones, sk) || !sk.parents || !ModelTransform(pose, numBones, sk.parents, masks.comIdx, com)) return;
			if (GetConfig().logDiagnostics) TraceTurns(sk, masks, pose, numBones, 0);
			std::lock_guard lk(g_rootHipsMutex);
			g_rootHips.com = com.q;
			g_rootHips.pose.assign(pose, pose + numBones);
			g_rootHips.at = std::chrono::steady_clock::now();
		}

		bool GetRootPose(std::vector<RE::hkQsTransform>& out, std::int32_t numBones)
		{
			std::lock_guard lk(g_rootHipsMutex);
			if (std::ssize(g_rootHips.pose) != numBones || std::chrono::steady_clock::now() - g_rootHips.at > std::chrono::milliseconds(80)) return false;
			out = g_rootHips.pose;
			return true;
		}

		bool IsGuardOrBash(const ActorPoseRequest& req)
		{
			const auto* pc = RE::PlayerCharacter::GetSingleton();
			const auto* st = pc ? pc->AsActorState() : nullptr;
			if (req.isBlocking || (st && st->GetAttackState() == RE::ATTACK_STATE_ENUM::kBash)) return true;

			const auto since = std::chrono::steady_clock::now() - std::max(g_bashShown[0].at, g_bashShown[1].at);
			return (req.isInAir || req.inJumpState) && since < std::chrono::milliseconds(req.guardHeld ? 350 : 60);
		}

		bool BowAimShown(const ActorPoseRequest& req, const BoneMaskCache& masks)
		{
			return req.bowAim && !masks.isFirstPerson;
		}

		void ApplyLayerTurn(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			using namespace ArmMath;
			static float s_free = 1.0f;
			static std::chrono::steady_clock::time_point s_last{}, s_layerAt{};
			const auto now = std::chrono::steady_clock::now();
			const float dt = std::clamp(std::chrono::duration<float>(now - s_last).count(), 0.0f, 0.1f);
			s_last = now;
			if (req.inJumpState) s_layerAt = now;
			const bool guard = IsGuardOrBash(req);
			s_free = std::clamp(s_free + (req.isAttacking && !guard && !req.bowOver ? -dt / 0.15f : dt / 0.15f), 0.0f, 1.0f);

			if (now - s_layerAt > std::chrono::milliseconds(900) || req.poseBusy || !req.playableRace || req.isSwimming || req.isMounted || masks.isFirstPerson) return;
			Q4 rootCom{};
			{
				std::lock_guard lk(g_rootHipsMutex);
				if (now - g_rootHips.at > std::chrono::milliseconds(80)) return;
				rootCom = g_rootHips.com;
			}
			const std::int16_t com = masks.comIdx, chest = masks.spineIdx[2];
			SkeletonInfo sk{};
			Xf comNow{}, chestNow{};
			if (com <= 0 || chest <= 0 || com >= numBones || chest >= numBones ||
				!GetSkeletonInfo(ctx, numBones, sk) || !sk.parents || !ModelTransform(pose, numBones, sk.parents, com, comNow) ||
				!ModelTransform(pose, numBones, sk.parents, chest, chestNow)) return;
			const float share = std::clamp(req.jumpUpperBlend, 0.0f, 1.0f) * Smooth01(s_free);
			if (share <= 0.001f) return;
			constexpr float kMax = 90.0f * kPi / 180.0f;
			const Q4 toRoot = Norm(Mul(rootCom, Conj(comNow.q)));
			const float turn = std::clamp(WrapPi(VerticalTwist(Norm(Mul(toRoot, chestNow.q)), chestNow.q)), -kMax, kMax) * share;
			if (std::abs(turn) < 0.0005f) return;
			for (const auto b : masks.spineIdx) TurnSpine0(pose, numBones, sk, b, turn / 3.0f);
			static float s_peak = 0.0f;
			static bool s_wasJump = false;
			if (req.inJumpState) s_peak = std::max(s_peak, std::abs(turn));
			if (s_wasJump && !req.inJumpState) {
				static int s_logs = 0;
				if (GetConfig().logDiagnostics && s_logs++ < 40) logger::info("Jump layer hips: head and chest kept from turning {:.0f} degrees", s_peak * 57.3f);
				s_peak = 0.0f;
			}
			s_wasJump = req.inJumpState;
		}

		void ApplyJumpHeadAhead(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			using namespace ArmMath;
			static float s_w = 0.0f, s_ref = 0.0f;
			static std::chrono::steady_clock::time_point s_last{}, s_airAt{};
			const auto t = std::chrono::steady_clock::now();
			const float dt = std::clamp(std::chrono::duration<float>(t - s_last).count(), 0.0f, 0.1f);
			if (t - s_last > std::chrono::milliseconds(300)) s_w = 0.0f;
			s_last = t;
			if (masks.isFirstPerson || req.poseBusy || req.isSwimming || req.isMounted || !req.playableRace || !PlainJumps::Shown()) {
				s_w = 0.0f;
				return;
			}
			if (req.inJumpState || (req.isInAir && req.airPoseWeight > 0.3f)) s_airAt = t;
			const bool swing = req.isAttacking && !req.bowOver && !IsGuardOrBash(req);
			const bool want = t - s_airAt < std::chrono::milliseconds(300) && !swing && !req.dodgeActive;
			s_w = std::clamp(s_w + (want ? dt / 0.10f : -dt / (swing || req.dodgeActive ? 0.15f : 0.40f)), 0.0f, 1.0f);
			const std::int16_t neck = masks.neckIdx, head = masks.headIdx;
			SkeletonInfo sk{};
			Xf now{}, rest{};
			if (neck <= 0 || head <= 0 || head >= numBones || neck >= numBones || !GetSkeletonInfo(ctx, numBones, sk) || !sk.parents || !sk.refPose || sk.numRef < numBones ||
				!ModelTransform(pose, numBones, sk.parents, head, now) || !ModelTransform(sk.refPose, numBones, sk.parents, head, rest)) return;
			constexpr float kSide = 6.0f * kPi / 180.0f, kStart = 15.0f * kPi / 180.0f;
			const float yaw = WrapPi(VerticalTwist(now.q, rest.q));
			if (s_w <= 0.0f) {
				s_ref = std::clamp(yaw, -kStart, kStart);
				return;
			}
			s_ref *= std::exp(-dt / 0.25f);
			const float back = (s_ref + kSide * std::tanh((yaw - s_ref) / kSide) - yaw) * Smooth01(s_w);
			TurnSpine0(pose, numBones, sk, neck, back * 0.5f);
			TurnSpine0(pose, numBones, sk, head, back * 0.5f);
		}

		void MixPose(const BoneMaskCache& masks, RE::hkQsTransform* pose, const std::vector<RE::hkQsTransform>& to, std::int32_t numBones, float w, bool legsOnly = false)
		{
			for (std::int32_t i = 1; i < numBones && i < std::ssize(masks.validBoneMask) && i < std::ssize(to); ++i) {
				if (legsOnly && i != masks.comIdx && (i >= std::ssize(masks.lowerBody) || !masks.lowerBody[i])) continue;
				if (!masks.validBoneMask[i] || i == masks.camControlIdx || !IsValidPoseTransform(to[i]) || !IsValidPoseTransform(pose[i])) continue;
				pose[i].rotation = SlerpQuat(pose[i].rotation, to[i].rotation, w);
				for (int k = 0; k < 3; ++k) {
					auto& v = pose[i].translation.quad.m128_f32[k];
					v = std::lerp(v, to[i].translation.quad.m128_f32[k], w);
				}
			}
		}

		float SoftCap(float v, float max)
		{
			const float knee = 0.5f * max, size = std::abs(v);
			return size <= knee ? v : std::copysign(knee + (max - knee) * std::tanh((size - knee) / (max - knee)), v);
		}

		ArmMath::Q4 SwingChest(const ArmMath::Q4& chest, const ArmMath::Q4& rest, float& yaw)
		{
			using namespace ArmMath;
			const Q4 lean = LeanOf(Norm(Mul(chest, Conj(rest))), yaw);
			yaw = SoftCap(yaw, 40.0f * kPi / 180.0f);
			return Norm(Mul(Mul(CapLean(lean, 24.0f * kPi / 180.0f), Yaw(yaw)), rest));
		}

		struct StrideFeet
		{
			std::string path;
			float left{ 0.0f }, right{ 0.5f }, length{ 0.0f };
			static constexpr int kPhases = 48;
			float ahead[2][kPhases]{}, high[2][kPhases]{};
		};

		bool FindStride(const RE::hkbContext& ctx, const std::string& path, const BoneMaskCache& masks, const SkeletonInfo& sk, std::int32_t numBones, StrideFeet& out)
		{
			using namespace ArmMath;
			static std::vector<StrideFeet> s_known;
			for (const auto& k : s_known) {
				if (k.path == path) {
					out = k;
					return k.length > 0.0f;
				}
			}
			const auto* b = ClipReplacer::FindLoadedAnimation(ctx, path);
			const std::int16_t foot[2]{ masks.arm.lFoot, masks.rFootIdx };
			if (!b || !b->animation || !sk.parents || !sk.refPose || sk.numRef < numBones || foot[0] <= 0 || foot[1] <= 0 || foot[0] >= numBones || foot[1] >= numBones) return false;
			StrideFeet found{ path };
			const float length = b->animation->duration;
			constexpr int kPhases = StrideFeet::kPhases;
			auto& ahead = found.ahead;
			auto& high = found.high;
			float low[2]{ 1.0e6f, 1.0e6f };
			std::vector<std::uint8_t> mask = masks.lowerBody;
			if (masks.comIdx > 0 && masks.comIdx < std::ssize(mask)) mask[masks.comIdx] = 1;
			std::vector<RE::hkQsTransform> pose;
			bool ok = length > 0.4f && length < 1.1f;
			for (int i = 0; ok && i < kPhases; ++i) {
				pose.assign(sk.refPose, sk.refPose + numBones);
				ok = SampleClipIntoPose(ctx, path, length * static_cast<float>(i) / kPhases, 1.0f, &mask, pose.data(), numBones);
				for (int q = 0; ok && q < 2; ++q) {
					Xf at{};
					ok = ModelTransform(pose.data(), numBones, sk.parents, foot[q], at);
					ahead[q][i] = at.t.y;
					high[q][i] = at.t.z;
					low[q] = std::min(low[q], at.t.z);
				}
			}
			if (ok) {
				float phase[2]{};
				for (int q = 0; q < 2; ++q) {
					float best = -1.0e6f;
					for (int i = 0; i < kPhases; ++i) {
						if (high[q][i] <= low[q] + 2.5f && ahead[q][i] > best) {
							best = ahead[q][i];
							phase[q] = static_cast<float>(i) / kPhases;
						}
					}
				}
				const float apart = std::abs(phase[0] - phase[1]);
				if (apart > 0.3f && apart < 0.7f) {
					found.left = phase[0];
					found.right = phase[1];
					found.length = length;
				}
			}
			s_known.push_back(found);
			if (GetConfig().logDiagnostics) logger::info("Landing stride: {} ({:.2f} s), left foot down at {:.2f}, right at {:.2f}{}", path, length, found.left, found.right, found.length > 0.0f ? "" : " (not a run, not used)");
			out = found;
			return found.length > 0.0f;
		}

		constexpr const char* kSprintClips[]{ "Animations\\MT_SprintForwardSword.hkx", "Animations\\2HM_SprintForwardSword.hkx", "Animations\\male\\MT_SprintForward.hkx", "Animations\\MT_SprintForward.hkx" };

		bool SprintChest(const RE::hkbContext& ctx, const BoneMaskCache& masks, const SkeletonInfo& sk, std::int32_t numBones, ArmMath::Q4& out)
		{
			using namespace ArmMath;
			static bool s_known = false;
			static Q4 s_chest{};
			const std::int16_t chest = masks.spineIdx[2];
			if (!s_known && chest > 0 && chest < numBones && sk.parents && sk.refPose && sk.numRef >= numBones) {
				for (const char* src : kSprintClips) {
					const auto* b = ClipReplacer::FindLoadedAnimation(ctx, src);
					if (!b || !b->animation || b->animation->duration < 0.1f) continue;
					Xf side[2]{};
					std::vector<RE::hkQsTransform> pose;
					for (int i = 0; i < 2; ++i) {
						pose.assign(sk.refPose, sk.refPose + numBones);
						if (!SampleClipIntoPose(ctx, src, 0.5f * static_cast<float>(i) * b->animation->duration, 1.0f, &masks.nonCamera1P, pose.data(), numBones) ||
							!ModelTransform(pose.data(), numBones, sk.parents, chest, side[i])) return false;
					}
					s_chest = Slerp(side[0].q, side[1].q, 0.5f);
					s_known = true;
					break;
				}
			}
			out = s_chest;
			return s_known;
		}

		std::atomic<std::int64_t> g_swingBackAt{ 0 };
		std::atomic<float> g_swingTwist{ 180.0f };
		std::atomic<std::int64_t> g_swingTwistAt{ 0 };

		void WatchSwingBack(const ArmMath::V3 (&foot)[2], const ArmMath::Q4& chest, const ArmMath::Q4& sprint, float dt)
		{
			using namespace ArmMath;
			static std::int64_t s_hit = 0;
			static float s_peak = 0.0f, s_gap = 0.0f, s_speed = 0.0f, s_still = 0.0f;
			static bool s_back = false;
			const std::int64_t hit = DualMounted::GroundReleaseHit();
			const float gap = foot[0].y - foot[1].y;
			if (hit != s_hit) {
				s_hit = hit;
				s_peak = s_still = 0.0f;
				s_speed = 1000.0f;
				s_gap = gap;
				s_back = false;
			}
			if (hit == 0) return;
			const auto now = std::chrono::steady_clock::now();
			g_swingTwist.store(std::abs(VerticalTwist(chest, sprint)) * 180.0f / kPi);
			g_swingTwistAt.store(now.time_since_epoch().count());
			if (s_back) return;
			const float since = std::chrono::duration<float>(now - std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(hit))).count();
			const float off = 2.0f * std::acos(std::min(1.0f, std::abs(Norm(Mul(sprint, Conj(chest))).w))) * 180.0f / kPi;
			s_peak = std::max(s_peak, off);
			if (dt > 0.001f) {
				s_speed += ((gap - s_gap) / dt - s_speed) * (1.0f - std::exp(-dt / 0.03f));
				s_still = std::abs(s_speed) < 60.0f ? s_still + dt : 0.0f;
				s_gap = gap;
			}
			if (since < 0.30f || off > 0.85f * s_peak || (std::abs(gap) > 35.0f && s_still < 0.12f)) return;
			s_back = true;
			g_swingBackAt.store(now.time_since_epoch().count());
			static std::atomic_int s_logs{ 0 };
			if (GetConfig().logDiagnostics && s_logs.fetch_add(1) < 60) {
				logger::info("After a power attack: his legs are back {:.2f} s after the hit (feet {:.0f} apart, moving {:.0f} u/s, chest {:.0f} deg off the sprint's, {:.0f} at most)", since, gap, s_speed, off, s_peak);
			}
		}

		float MatchStride(const StrideFeet& s, const ArmMath::V3 (&at)[2], const ArmMath::V3 (&speed)[2])
		{
			constexpr int n = StrideFeet::kPhases;
			const float step = 2.0f * s.length / static_cast<float>(n);
			float best = 1.0e9f;
			int phase = 0;
			for (int i = 0; i < n; ++i) {
				const int a = (i + n - 1) % n, b = (i + 1) % n;
				float cost = 0.0f;
				for (int q = 0; q < 2; ++q) {
					const float dy = s.ahead[q][i] - at[q].y, dz = s.high[q][i] - at[q].z;
					const float vy = (s.ahead[q][b] - s.ahead[q][a]) / step - speed[q].y, vz = (s.high[q][b] - s.high[q][a]) / step - speed[q].z;
					cost += dy * dy + dz * dz + (vy * vy + vz * vz) * 0.0025f;
				}
				if (cost < best) {
					best = cost;
					phase = i;
				}
			}
			return static_cast<float>(phase) / static_cast<float>(n);
		}

		struct LandStride
		{
			bool on{ false }, sprint{ false }, leaving{ false };
			bool fast{ false };
			float phase{ 0.0f }, length{ 0.6f }, weight{ 0.0f }, age{ 0.0f };
			float joined{ -1.0f };
			std::string path;
		};
		std::vector<RE::hkQsTransform> g_airShown;

		struct LandClip
		{
			static constexpr const char* kPath = "Animations\\mt_jumpland.hkx";
			float hold{ 0.05f }, over{ 0.25f };
			bool on{ false };
			float age{ 0.0f }, most{ 1.0f }, out{ 1.0f };
		};
		LandClip g_landClip;
		LandStride g_landStride;

		float Phase01(float p) { return p - std::floor(p); }
		float PhaseGap(float p) { return Phase01(p + 0.5f) - 0.5f; }

		bool GameRunPhase(float& phase, float* seen = nullptr)
		{
			const auto at = std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(g_runPhaseAt.load()));
			const float since = std::chrono::duration<float>(std::chrono::steady_clock::now() - at).count();
			if (seen) *seen = since;
			if (g_runPhaseAt.load() == 0 || since > 2.0f) return false;
			phase = Phase01(g_runPhase.load() + since / std::max(0.3f, g_runLength.load()));
			return true;
		}

		bool GameSprintPhase(float& phase)
		{
			const auto at = std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(g_gameSprintPhaseAt.load()));
			const float since = std::chrono::duration<float>(std::chrono::steady_clock::now() - at).count();
			if (g_gameSprintPhaseAt.load() == 0 || since > 0.06f) return false;
			phase = Phase01(g_gameSprintPhase.load() + since / 0.6f);
			return true;
		}

		constexpr const char* kSprintLegClips[] = { "Animations\\MT_SprintForwardSword.hkx", "Animations\\2HM_SprintForwardSword.hkx", "Animations\\male\\MT_SprintForward.hkx", "Animations\\MT_SprintForward.hkx" };

		void StartLandStride(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, const RE::hkQsTransform* pose, std::int32_t numBones)
		{
			using namespace ArmMath;
			auto& s = g_landStride;
			SkeletonInfo sk{};
			if (!GetSkeletonInfo(ctx, numBones, sk)) return;
			StrideFeet feet{};
			bool have = false;
			float game = 0.0f;
			bool known = false;
			const bool fast = !req.landRunOn && req.landSprint;
			if (fast) known = GameSprintPhase(game);
			if (req.landRunOn || fast) {
				for (const char* src : kSprintLegClips) {
					const auto* b = ClipReplacer::FindLoadedAnimation(ctx, src);
					if (!b || !b->animation || b->animation->duration < 0.1f) continue;
					have = FindStride(ctx, src, masks, sk, numBones, feet);
					break;
				}
			} else {
				known = GameRunPhase(game);
				std::string path;
				{
					std::lock_guard lk(g_runPathMutex);

					const int hands = g_handsNow.load();
					if (g_runHands == hands) path = g_runPath;
					else {
						known = false;
						if (hands > 0) path = hands == 1 ? "Animations\\Bow_RunForward.hkx" : "Animations\\CrossBow_RunForward.hkx";
					}
				}
				have = !path.empty() && FindStride(ctx, path, masks, sk, numBones, feet);
			}
			if (!have) return;
			Xf l{}, r{};
			if (!ModelTransform(pose, numBones, sk.parents, masks.arm.lFoot, l) || !ModelTransform(pose, numBones, sk.parents, masks.rFootIdx, r)) return;
			bool left = l.t.y >= r.t.y;
			float at = left ? feet.left : feet.right;
			if (!req.landRunOn && g_landClip.on) {
				constexpr int n = StrideFeet::kPhases;
				float from[2]{}, off[2]{};
				for (int q = 0; q < 2; ++q) {
					float best = 1.0e9f;
					for (int i = 0; i < n; ++i) {
						const float apart = std::abs(feet.ahead[0][i] - feet.ahead[1][i]);
						if (feet.high[q][i] < feet.high[1 - q][i] && apart < best) {
							best = apart;
							from[q] = Phase01(static_cast<float>(i) / n - (g_landClip.hold + 0.5f * g_landClip.over) / feet.length);
						}
					}
					off[q] = known ? std::abs(PhaseGap(game - from[q])) : 0.0f;
				}
				left = off[0] <= off[1] + 0.15f;
				at = from[left ? 0 : 1];
			} else if (!req.landRunOn) {
				constexpr int n = StrideFeet::kPhases;
				const float shown[2]{ l.t.y, r.t.y };
				float best = 1.0e9f;
				for (int q = 0; q < 2; ++q) {
					const float low = *std::min_element(std::begin(feet.high[q]), std::end(feet.high[q])), to = std::clamp(shown[q] + 8.0f, 8.0f, 24.0f), behind = std::max(0.0f, shown[1 - q] - shown[q]) * 1.5f;
					for (int i = 0; i < n; ++i) {
						const float ahead = feet.ahead[q][i];
						if (feet.high[q][i] > low + 4.0f || ahead < 0.0f || ahead > 28.0f || feet.ahead[q][(i + 1) % n] >= ahead) continue;
						const float phase = static_cast<float>(i) / n, gap = known ? PhaseGap(game - phase) * 12.0f : 0.0f;
						const float cost = gap * gap + (ahead - to) * (ahead - to) + behind * behind;
						if (cost < best) {
							best = cost;
							at = phase;
							left = q == 0;
						}
					}
				}
			}
			s.on = true;
			s.sprint = req.landRunOn;
			s.fast = fast;
			s.leaving = false;
			s.phase = at;
			s.length = feet.length;
			s.weight = 1.0f;
			s.age = 0.0f;
			s.joined = -1.0f;
			s.path = feet.path;
			static int s_logs = 0;
			if (GetConfig().logDiagnostics && s_logs++ < 60) {
				const int k = static_cast<int>(s.phase * StrideFeet::kPhases) % StrideFeet::kPhases;
				logger::info("Landing stride: on the {} foot at {:.2f} ({}, the game's run at {:.2f}), feet L {:.0f}/{:.0f} R {:.0f}/{:.0f}, there L {:.0f}/{:.0f} R {:.0f}/{:.0f}", left ? "left" : "right", s.phase,
					s.sprint ? "sprint" : fast ? "sprint, no attack" : "run", known ? game : -1.0f, l.t.y, l.t.z, r.t.y, r.t.z, feet.ahead[0][k], feet.high[0][k], feet.ahead[1][k], feet.high[1][k]);
			}
		}

		void ApplyLandingReach(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			using namespace ArmMath;
			static bool s_tried = false;
			static std::chrono::steady_clock::time_point s_last{};
			if (masks.isFirstPerson) return;
			const auto now = std::chrono::steady_clock::now();
			const float dt = std::clamp(std::chrono::duration<float>(now - s_last).count(), 0.0f, 0.1f);
			s_last = now;
			if (!req.isInAir || req.landHold) {
				s_tried = false;
				return;
			}

			struct KeepTurn
			{
				RE::hkQsTransform* pose;
				std::int32_t n;
				std::int16_t com;
				SkeletonInfo sk{};
				Q4 was{};
				bool on{ false };
				~KeepTurn()
				{
					Xf is{};
					if (on && ModelTransform(pose, n, sk.parents, com, is)) TurnSpine0(pose, n, sk, com, WrapPi(VerticalTwist(was, is.q)));
				}
			} keep{ pose, numBones, masks.comIdx };
			if (Xf x{}; BowAimShown(req, masks) && keep.com > 0 && keep.com < numBones && GetSkeletonInfo(ctx, numBones, keep.sk) && keep.sk.parents &&
				ModelTransform(pose, numBones, keep.sk.parents, keep.com, x)) {
				keep.was = x.q;
				keep.on = true;
			}
			thread_local std::vector<std::uint8_t> tl_mask;
			tl_mask = masks.lowerBody;
			if (masks.comIdx > 0 && masks.comIdx < std::ssize(tl_mask)) tl_mask[masks.comIdx] = 1;
			const bool run = req.landSlideRun && req.landReach > 0.001f && req.landSlide > 0.001f;
			if ((req.landSlide >= 0.999f && !run) || req.landReach <= 0.001f) {
				if (g_landStride.age <= 0.0f || g_landStride.sprint) g_landStride.on = false;
				if (req.landReach <= 0.001f && !g_landStride.on) s_tried = false;
				if (req.landSlide > 0.001f) SampleClipIntoPose(ctx, "Animations\\mt_jump.hkx", 0.82f, req.landSlide, &tl_mask, pose, numBones);
				return;
			}
			auto& s = g_landStride;
			if (!s_tried) {
				s_tried = true;
				s.on = false;
				if (req.landStride && req.landRunOn) StartLandStride(ctx, req, masks, pose, numBones);
			}
			if (!s.on || !s.sprint) {
				SampleClipIntoPose(ctx, "Animations\\mt_jump.hkx", 0.82f, std::max(req.landReach, req.landSlide), &tl_mask, pose, numBones);
				if (!run) s.on = false;
				else if (!s.on && req.landStride && std::ssize(g_airShown) == numBones) StartLandStride(ctx, req, masks, g_airShown.data(), numBones);
				if (!s.on) return;
				s.phase = Phase01(s.phase + dt * std::max(req.landSlide, 0.5f) / s.length);
				SampleClipIntoPose(ctx, s.path, s.phase * s.length, req.landSlide * req.landReach, &tl_mask, pose, numBones);
				return;
			}
			if (run) s.phase = Phase01(s.phase + dt * req.landSlide / s.length);
			const std::int16_t s0 = masks.spineIdx[0], s1 = masks.spineIdx[1], s2 = masks.spineIdx[2];
			SkeletonInfo sk{};
			Xf spine[3]{}, rest{};
			if (s.sprint && req.isAttacking && !IsGuardOrBash(req) && s0 > 0 && s1 > 0 && s2 > 0 && s0 < numBones && s1 < numBones && s2 < numBones &&
				GetSkeletonInfo(ctx, numBones, sk) && sk.parents && sk.refPose && sk.numRef >= numBones && ModelTransform(pose, numBones, sk.parents, s0, spine[0]) &&
				ModelTransform(pose, numBones, sk.parents, s1, spine[1]) && ModelTransform(pose, numBones, sk.parents, s2, spine[2]) && ModelTransform(sk.refPose, numBones, sk.parents, s2, rest)) {
				thread_local std::vector<RE::hkQsTransform> tl_to;
				tl_to.assign(pose, pose + numBones);
				float yaw = 0.0f;
				const Q4 chest = SwingChest(spine[2].q, rest.q, yaw);
				if (SampleClipIntoPose(ctx, s.path, s.phase * s.length, 1.0f, &tl_mask, tl_to.data(), numBones) &&
					ShareSpineTurn(tl_to.data(), numBones, sk, masks, spine[0].q, spine[1].q, chest, 0.0f, 1.0f, "Air swing spine")) {
					MixPose(masks, pose, tl_to, numBones, req.landReach);
				}
				return;
			}
			SampleClipIntoPose(ctx, s.path, s.phase * s.length, req.landReach, &tl_mask, pose, numBones);
			if (req.landSlide > 0.001f && !run) SampleClipIntoPose(ctx, "Animations\\mt_jump.hkx", 0.82f, req.landSlide, &tl_mask, pose, numBones);
		}

		void ApplyLandStride(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, float dt, std::vector<RE::hkQsTransform>& root, std::int32_t numBones)
		{
			auto& s = g_landStride;
			if (!s.on || s.sprint || (req.isInAir && s.age <= 0.0f)) return;
			float game = 0.0f, seen = 0.0f;
			const bool known = s.fast ? GameSprintPhase(game) : GameRunPhase(game, &seen);
			const float gap = known ? PhaseGap(game - s.phase) : 0.0f;
			s.phase = Phase01(s.phase + dt / s.length * std::clamp(1.0f + gap / 0.30f, 0.85f, 1.2f));
			s.age += std::max(dt, 0.001f);
			const bool joined = (known || !s.fast) && s.age > 0.25f && std::abs(gap) < 0.03f;
			if (joined && s.joined < 0.0f) s.joined = s.age;
			const bool sprint = !s.fast && std::chrono::steady_clock::now() - std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(g_gameSprintPhaseAt.load())) < std::chrono::milliseconds(60);
			if ((!known && s.age > 0.4f) || !req.landMoves || req.isAttacking || req.isBlocking || req.dodgeActive || sprint || s.age > 2.0f || (s.age > 0.3f && seen > 0.2f && !req.inJumpState) || joined) s.leaving = true;
			if (s.leaving) s.weight = std::max(0.0f, s.weight - dt / 0.15f);
			if (s.weight <= 0.0f) {
				s.on = false;
				return;
			}
			thread_local std::vector<std::uint8_t> tl_mask;
			tl_mask = masks.lowerBody;
			if (masks.comIdx > 0 && masks.comIdx < std::ssize(tl_mask)) tl_mask[masks.comIdx] = 1;
			const float share = s.weight * s.weight * (3.0f - 2.0f * s.weight);
			SampleClipIntoPose(ctx, s.path, s.phase * s.length, share, &tl_mask, root.data(), numBones);
		}

		void ApplyLandClip(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, float dt, std::vector<RE::hkQsTransform>& root, std::int32_t numBones)
		{
			auto& c = g_landClip;
			if (!c.on) return;
			const float along = Smooth01((c.age - c.hold) / c.over);
			c.age += dt;
			if (req.isInAir || (req.isAttacking && !req.bowOver) || req.isBlocking || req.dodgeActive) c.out = std::max(0.0f, c.out - dt / 0.10f);
			if (along >= 1.0f || c.out <= 0.0f) {
				c.on = false;
				return;
			}
			thread_local std::vector<std::uint8_t> tl_mask;
			tl_mask = masks.lowerBody;
			for (const std::int16_t b : { masks.comIdx, masks.spineIdx[0], masks.spineIdx[1], masks.spineIdx[2], masks.neckIdx, masks.headIdx }) {
				if (b > 0 && b < std::ssize(tl_mask)) tl_mask[b] = 1;
			}
			SampleClipIntoPose(ctx, LandClip::kPath, c.age, c.most * c.out * (1.0f - along), &tl_mask, root.data(), numBones);
		}

		float LandHard(float impact)
		{
			return Smooth01((impact - 0.9f) / 0.1f);
		}

		bool g_landFading{ false }, g_landRebase{ false };

		bool WholeLanding(const ActorPoseRequest& req)
		{
			return req.landWhole && !(g_airGuardW > 0.5f) && !(g_sprintLegsShare > 0.5f) && !(g_bashLegs > 0.5f);
		}

		bool g_wholeCut{ false };
		std::uint32_t g_wholeToken{ 0 };

		void ApplySoftLanding(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			static float s_share = 0.0f;
			static std::chrono::steady_clock::time_point s_last{};
			static std::uint32_t s_token = 0;
			static bool s_cut = false;
			const auto now = std::chrono::steady_clock::now();
			const float dt = std::clamp(std::chrono::duration<float>(now - s_last).count(), 0.0f, 0.1f);
			if (now - s_last > std::chrono::milliseconds(200)) s_share = 0.0f;
			s_last = now;
			const bool ground = !req.isInAir || req.landHold;
			const bool first = ground && req.softLandToken != s_token;
			if (first) {
				s_cut = g_wholeCut = WholeLanding(req);
				g_wholeToken = req.softLandToken;
				g_landClip = {};
				const bool shotDone = req.bowOver && !DualMounted::IsBowSprinting();
				g_landClip.on = s_cut && req.landMoves && !req.landRunOn && !req.isInAir && (!req.bowAim || shotDone) && ClipReplacer::FindLoadedAnimation(ctx, LandClip::kPath);
				if (req.landSprint) {
					g_landClip.hold = 0.02f;
					g_landClip.over = 0.20f;
				}
				g_landClip.most = std::clamp(-req.landSink / 300.0f, 0.35f, 1.0f);
				if (!(g_landStride.on && g_landStride.sprint)) {
					g_landStride.on = false;

					if (req.softLanding && req.landStride && !req.landSprint && req.landMoves && !req.isInAir && !req.isAttacking && !req.isBlocking && std::ssize(g_airShown) == numBones) StartLandStride(ctx, req, masks, g_airShown.data(), numBones);
				}
			}
			else if (!ground || !req.landWhole) s_cut = false;
			s_token = req.softLandToken;
			float want = 0.0f;
			if (req.softLanding && ground && !req.dodgeActive && !req.poseBusy) {
				const float hard = LandHard(req.landImpact);
				want = 1.0f - hard * (1.0f - Smooth01(req.landAge / 0.45f) * (1.0f - hard));
			}
			if (s_share <= 0.0f && want <= 0.0f) {
				if (g_landStride.age > 0.0f) g_landStride.on = false;
				return;
			}
			thread_local std::vector<RE::hkQsTransform> tl_root;
			if (!GetRootPose(tl_root, numBones)) {
				s_share = 0.0f;
				return;
			}
			ApplyLandStride(ctx, req, masks, dt, tl_root, numBones);
			ApplyLandClip(ctx, req, masks, dt, tl_root, numBones);
			s_share = std::clamp(s_share + std::clamp(want - s_share, -dt / (ground ? 0.25f : 0.10f), dt / 0.08f), 0.0f, 1.0f);

			if (s_cut && want >= 0.999f && (first || g_landFading)) {
				if (!first && s_share < 0.999f) g_landRebase = true;
				s_share = 1.0f;
				s_cut = false;
			}
			MixPose(masks, pose, tl_root, numBones, s_share);
		}

		void SetModelTurn(RE::hkQsTransform* pose, std::int32_t numBones, const SkeletonInfo& sk, std::int16_t bone, const ArmMath::Q4& q);
		bool BowTurnRuns();

		void ApplyLandingFade(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			using namespace ArmMath;
			struct Off
			{
				Q4 q{};
				V3 t{};
				bool on{ false };
			};
			static std::vector<RE::hkQsTransform> s_air, s_from;
			static std::vector<RE::hkQsTransform> s_airBefore;
			static std::vector<Off> s_off;
			static std::chrono::steady_clock::time_point s_airAt{}, s_airBeforeAt{}, s_start{};
			static std::uint32_t s_token = 0;
			static bool s_fading = false;
			static float s_legs = 0.0f, s_time = 0.24f;

			static bool s_whole = false;
			static std::vector<RE::hkQsTransform> s_shown;

			static bool s_bash = false;
			static Q4 s_turn[3]{};
			const std::int16_t upper[3]{ masks.spineIdx[2], masks.neckIdx, masks.headIdx };
			SkeletonInfo sk{};
			const auto turns = [&](const RE::hkQsTransform* from, Q4 (&to)[3]) {
				for (int i = 0; i < 3; ++i) {
					Xf x{};
					if (upper[i] <= 0 || upper[i] >= numBones || !ModelTransform(from, numBones, sk.parents, upper[i], x)) return false;
					to[i] = x.q;
				}
				return true;
			};
			const auto now = std::chrono::steady_clock::now();
			const auto keepAir = [&] {
				std::swap(s_airBefore, s_air);
				s_airBeforeAt = s_airAt;
				s_air.assign(pose, pose + numBones);
				g_airShown = s_air;
				s_airAt = now;
			};
			if (req.isInAir) {
				s_token = req.softLandToken;

				if (!s_fading || req.dodgeActive || now - s_start >= std::chrono::milliseconds(240)) {
					s_fading = g_landFading = false;
					keepAir();
					return;
				}
			}
			const auto lower = [&](std::int32_t i) { return i == masks.comIdx || (i < std::ssize(masks.lowerBody) && masks.lowerBody[i]); };
			const bool rebase = std::exchange(g_landRebase, false) && s_fading && s_whole && std::ssize(s_shown) == numBones;
			if (rebase) {
				s_air = s_shown;
				s_airAt = now;
				s_airBefore.clear();
			}
			if (req.softLandToken != s_token || rebase) {
				s_token = req.softLandToken;
				s_fading = now - s_airAt < std::chrono::milliseconds(150) && std::ssize(s_air) == numBones && !req.dodgeActive && !req.poseBusy;
				s_start = now;
				if (s_fading) s_from = s_air;
				s_whole = s_fading && (g_wholeToken == req.softLandToken ? g_wholeCut : WholeLanding(req));
				g_landFading = s_fading;
				const bool stride = g_landStride.on;
				const float hips = s_fading && masks.comIdx > 0 && masks.comIdx < numBones ? s_air[masks.comIdx].translation.quad.m128_f32[2] : 0.0f;
				s_legs = stride || g_sprintLegsShare > 0.5f || g_bashLegs > 0.5f ? 1.0f : std::max(1.0f - LandHard(req.landImpact), std::clamp((hips - 55.0f) / 12.0f, 0.0f, 1.0f));
				s_time = g_landClip.on ? (req.landSprint ? 0.12f : 0.14f) : stride ? 0.20f : 0.24f;
				if (Xf l{}, r{}; s_fading && !(g_airGuardW > 0.5f) && masks.arm.lFoot > 0 && masks.rFootIdx > 0 && GetSkeletonInfo(ctx, numBones, sk) && sk.parents &&
					ModelTransform(s_air.data(), numBones, sk.parents, masks.arm.lFoot, l) && ModelTransform(s_air.data(), numBones, sk.parents, masks.rFootIdx, r)) {
					const float foot = std::min(l.t.z, r.t.z);
					const bool tucked = foot > 18.0f && s_legs >= 1.0f;
					if (tucked) s_time = 0.18f;
					static int s_logs = 0;
					if (GetConfig().logDiagnostics && !rebase && s_logs++ < 100) {
						logger::info("Landing legs: lower foot {:.0f}, hips {:.0f} high at the touchdown, down in {:.2f} s{}{}", foot, hips, s_time, tucked ? " (still tucked)" : "", s_whole ? ", one fade" : "");
					}
				}
				s_off.assign(numBones, Off{});
				s_bash = false;
				if (s_fading && g_airGuardW > 0.5f && now - std::max(g_bashShown[0].at, g_bashShown[1].at) < std::chrono::milliseconds(400) && GetSkeletonInfo(ctx, numBones, sk) && sk.parents) {
					Q4 air[3]{}, ground[3]{};
					s_bash = turns(s_air.data(), air) && turns(pose, ground);
					for (int i = 0; s_bash && i < 3; ++i) s_turn[i] = Norm(Mul(air[i], Conj(ground[i])));
					static int s_logs = 0;
					if (s_bash && GetConfig().logDiagnostics && s_logs++ < 40) {
						const auto deg = [](const Q4& q) { return 2.0f * std::acos(std::min(1.0f, std::abs(q.w))) * 57.3f; };
						logger::info("Landing in a bash: chest and head go on from the air ({:.0f} and {:.0f} deg off in that frame)", deg(s_turn[0]), deg(s_turn[2]));
					}
				}
				const bool swing = req.isAttacking && !req.bowAim && !IsGuardOrBash(req);

				const float step = std::chrono::duration<float>(s_airAt - s_airBeforeAt).count(), since = std::chrono::duration<float>(now - s_airAt).count();
				const float ahead = BowTurnRuns() && std::ssize(s_airBefore) == numBones && step > 0.004f && step < 0.1f ? std::min(since / step, 1.0f) : 0.0f;
				for (std::int32_t i = 1; s_fading && i < numBones && i < std::ssize(masks.validBoneMask); ++i) {
					if ((lower(i) && !s_whole) || !masks.validBoneMask[i] || i == masks.camControlIdx || !IsValidPoseTransform(s_air[i]) || !IsValidPoseTransform(pose[i])) continue;
					if (swing && i != masks.spineIdx[0] && i != masks.spineIdx[1] && i != masks.spineIdx[2] && i != masks.neckIdx && i != masks.headIdx) continue;
					const auto &a = s_air[i].translation.quad.m128_f32, &g = pose[i].translation.quad.m128_f32;
					Q4 air = LoadQ(s_air[i].rotation);
					if (ahead > 0.0f && (i == masks.comIdx || !lower(i)) && IsValidPoseTransform(s_airBefore[i])) air = Norm(Mul(Slerp(Q4{}, Norm(Mul(air, Conj(LoadQ(s_airBefore[i].rotation)))), ahead), air));
					s_off[i] = { Norm(Mul(air, Conj(LoadQ(pose[i].rotation)))), { a[0] - g[0], a[1] - g[1], a[2] - g[2] }, true };
				}
			}
			if (!s_fading) {
				if (req.inJumpState) keepAir();
				return;
			}
			const float t = std::chrono::duration<float>(now - s_start).count(), u = t / s_time, v = t / (s_whole && s_time < 0.19f ? s_time : 0.24f);
			if ((u >= 1.0f && v >= 1.0f) || req.dodgeActive || std::ssize(s_from) != numBones || std::ssize(s_off) != numBones) {
				s_fading = g_landFading = false;
				return;
			}
			Q4 keep[3]{};
			const bool bash = s_bash && GetSkeletonInfo(ctx, numBones, sk) && sk.parents && turns(pose, keep);
			if (u < 1.0f && s_legs > 0.0f && !s_whole) {
				const std::int16_t com = masks.comIdx;
				const bool turning = BowTurnRuns() && com > 0 && com < numBones;
				const auto hips = pose[turning ? com : 0].rotation;
				MixPose(masks, pose, s_from, numBones, (1.0f - u) * (1.0f - u) * s_legs, true);
				if (turning) pose[com].rotation = hips;
			}
			const float w = v < 1.0f ? (1.0f - v) * (1.0f - v) * (1.0f + 2.0f * v) : 0.0f;
			for (std::int32_t i = 1; w > 0.0f && i < numBones; ++i) {
				if (!s_off[i].on || !IsValidPoseTransform(pose[i])) continue;
				StoreQ(pose[i].rotation, Norm(Mul(Slerp(Q4{}, s_off[i].q, w), LoadQ(pose[i].rotation))));
				auto& p = pose[i].translation.quad.m128_f32;
				p[0] += s_off[i].t.x * w;
				p[1] += s_off[i].t.y * w;
				p[2] += s_off[i].t.z * w;
			}
			if (s_whole) s_shown.assign(pose, pose + numBones);
			if (req.isInAir) keepAir();
			Q4 is[3]{};
			if (!bash || !turns(pose, is)) return;
			for (int i = 0; i < 3; ++i) keep[i] = Norm(Mul(Slerp(Q4{}, s_turn[i], w), keep[i]));
			const Q4 off = Norm(Mul(keep[0], Conj(is[0])));
			Xf low[2]{};
			for (int i = 0; i < 2; ++i) {
				const std::int16_t b = masks.spineIdx[i];
				if (b <= 0 || b >= numBones || !ModelTransform(pose, numBones, sk.parents, b, low[i])) return;
			}
			for (int i = 0; i < 2; ++i) SetModelTurn(pose, numBones, sk, masks.spineIdx[i], Norm(Mul(Slerp(Q4{}, off, (i + 1) / 3.0f), low[i].q)));
			for (int i = 0; i < 3; ++i) SetModelTurn(pose, numBones, sk, upper[i], keep[i]);
		}

		void TracePose(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, const RE::hkQsTransform* pose, std::int32_t numBones)
		{
			using namespace ArmMath;
			static int s_lines = 0;
			static bool s_on = false, s_jump = false, s_wasAir = false, s_wasSwing = false;
			static std::chrono::steady_clock::time_point s_start{}, s_next{}, s_landed{};
			static std::string s_text;
			if (!GetConfig().logDiagnostics || s_lines >= 120) return;
			const auto now = std::chrono::steady_clock::now();
			const bool swing = DualMounted::IsReleaseSwing() || DualMounted::IsSprintCover();
			const auto finish = [&] {
				logger::info("Pose trace ({}): t hips/foot/lean/chest/head{}", s_jump ? "jump" : "attack into the sprint", s_text);
				++s_lines;
				s_on = false;
				s_text.clear();
			};
			if ((req.isInAir && !s_wasAir) || (swing && !s_wasSwing && !(s_on && s_jump))) {
				if (s_on) finish();
				s_on = true;
				s_jump = req.isInAir;
				s_start = s_next = now;
				s_landed = {};
			}
			if (s_wasAir && !req.isInAir && s_on) {
				s_landed = s_next = now;
				s_text += fmt::format(" | down, impact {:.2f}{}", req.landImpact, req.softLanding ? " soft" : "");
			}
			s_wasAir = req.isInAir;
			s_wasSwing = swing;
			if (!s_on || now < s_next) return;
			s_next = now + std::chrono::milliseconds(50);
			SkeletonInfo sk{};
			Xf com{}, chest{}, head{}, chestRest{}, headRest{}, footL{}, footR{};
			if (!GetSkeletonInfo(ctx, numBones, sk) || !sk.parents || !sk.refPose || sk.numRef < numBones || !ModelTransform(pose, numBones, sk.parents, masks.comIdx, com) ||
				!ModelTransform(pose, numBones, sk.parents, masks.spineIdx[2], chest) || !ModelTransform(pose, numBones, sk.parents, masks.headIdx, head) ||
				!ModelTransform(sk.refPose, numBones, sk.parents, masks.spineIdx[2], chestRest) || !ModelTransform(sk.refPose, numBones, sk.parents, masks.headIdx, headRest) ||
				!ModelTransform(pose, numBones, sk.parents, masks.arm.lFoot, footL) || !ModelTransform(pose, numBones, sk.parents, masks.rFootIdx, footR)) return;
			float yaw = 0.0f;
			const Q4 lean = LeanOf(Norm(Mul(chest.q, Conj(chestRest.q))), yaw);
			s_text += fmt::format(" {:.2f} {:.0f}/{:.0f}/{:.0f}/{:.0f}/{:.0f}", std::chrono::duration<float>(now - s_start).count(), com.t.z, std::min(footL.t.z, footR.t.z),
				2.0f * std::acos(std::min(1.0f, std::abs(lean.w))) * 57.3f, yaw * 57.3f, WrapPi(VerticalTwist(head.q, headRest.q)) * 57.3f);
			const float since = std::chrono::duration<float>(now - (s_jump && !req.isInAir ? s_landed : s_start)).count();
			if ((!req.isInAir && since > (s_jump ? 0.8f : 1.3f)) || s_text.size() > 1800) finish();
		}

		bool BowTurnLately();

		void ApplyJumpSteady(const RE::hkbContext& ctx, RE::Actor* actor, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			using namespace ArmMath;
			struct Bone
			{
				Q4 q{};
				V3 turn{}, off{}, offSpeed{};
				bool on{ false };
				int snaps{ 0 };
			};
			static std::vector<Bone> s_bones;
			static V3 s_hips{}, s_hipsMove{}, s_hipsOff{}, s_hipsOffSpeed{};
			static bool s_hipsSnapped = false;
			static std::chrono::steady_clock::time_point s_last{};
			static float s_since = 10.0f, s_down = 10.0f;
			const auto now = std::chrono::steady_clock::now();
			const float gap = std::chrono::duration<float>(now - s_last).count();
			if (gap < 0.002f) return;
			s_last = now;
			const std::int16_t com = masks.comIdx;
			const auto& cfg = GetConfig();
			if (!cfg.enabled || !cfg.jumpOverhaulEnabled || !cfg.landingFix || !PlainJumps::Shown() || !req.playableRace || req.isMounted || req.isSwimming || gap > 0.12f ||
				com <= 0 || com >= numBones || !IsValidPoseTransform(pose[com])) {
				s_bones.clear();
				s_since = 10.0f;
				return;
			}
			const bool jump = req.isInAir || req.inJumpState || Movement::SecondsSinceJumpAsked() < 0.35f;
			s_since = jump ? 0.0f : s_since + gap;

			static float s_airFor = 0.0f;
			s_airFor = req.isInAir ? s_airFor + gap : 0.0f;
			const bool dropped = req.isInAir && s_down < 1.2f && s_down > 0.0f && s_airFor < 0.12f && Movement::SecondsSinceJumpAsked() > s_airFor + 0.30f;
			s_down = req.isInAir && !dropped ? 0.0f : s_down + gap;
			const bool fresh = std::ssize(s_bones) != numBones;
			if (fresh) s_bones.assign(numBones, Bone{});
			const float frames = std::clamp(gap * 60.0f, 0.25f, 6.0f);
			const auto vec = [](Q4 q) {
				if (q.w < 0.0f) q = { -q.x, -q.y, -q.z, -q.w };
				const float s = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z);
				return s < 1e-6f ? V3{} : Scale(V3{ q.x / s, q.y / s, q.z / s }, 2.0f * std::atan2(s, q.w));
			};
			const auto turnOf = [](const V3& v) {
				const float l = Len(v);
				return l < 1e-6f ? Q4{} : AxisAngle(Scale(v, 1.0f / l), l);
			};
			const auto most = [](const V3& v, float limit) {
				const float l = Len(v);
				return l > limit ? Scale(v, limit / l) : v;
			};

			constexpr float kDamp = 22.0f, kDeg = 3.14159265f / 180.0f;
			const float decay = std::exp(-kDamp * gap);
			const auto runOut = [&](V3& off, V3& speed) {
				const V3 j = Add(speed, Scale(off, kDamp));
				off = Scale(Add(off, Scale(j, gap)), decay);
				speed = Scale(Sub(speed, Scale(j, kDamp * gap)), decay);
			};

			const bool around = req.isInAir || req.inJumpState || s_down < 0.3f || Movement::SecondsSinceJumpAsked() < 0.35f;

			const bool aims = req.bowAim && !req.bowOver && Movement::SecondsSinceJumpAsked() < 0.35f;
			const bool watch = !fresh && around && s_since < 0.8f && (!(req.isAttacking && !req.isBlocking) || aims) && !req.dodgeActive && !req.poseBusy;
			const float room = std::max(1.0f, frames), ahead = std::min(frames, 2.0f);

			const bool swings = cfg.bowLandingTurn && req.rightHandType == 7 && (BowTurnRuns() || (s_down > 0.3f && BowTurnLately()));

			const bool landingStride = watch && req.inJumpState && !req.isInAir && s_down > 0.3f && s_down < 1.2f && req.landMoves &&
				req.rightHandType != 7 && !req.isBlocking && !req.guardHeld && !req.castShows && Movement::SecondsSinceJumpAsked() >= 0.35f;

			const bool draws = cfg.bowLandingTurn && !REL::Module::IsVR() && req.rightHandType == 7 && (aims || BowLowerShown());
			float worst = 0.0f, hop = 0.0f;
			std::int32_t which = -1;

			SkeletonInfo sk{};
			Xf look[2]{};
			const std::int16_t lookers[2]{ masks.neckIdx, masks.headIdx };
			const bool looks = lookers[0] > 0 && lookers[0] < numBones && lookers[1] > lookers[0] && lookers[1] < numBones && GetSkeletonInfo(ctx, numBones, sk) && sk.parents &&
				ModelTransform(pose, numBones, sk.parents, lookers[0], look[0]) && ModelTransform(pose, numBones, sk.parents, lookers[1], look[1]);
			bool moved = false;
			int snaps = 0;
			for (std::int32_t i = 1; i < numBones; ++i) {
				Bone& b = s_bones[i];
				if (i >= std::ssize(masks.validBoneMask) || !masks.validBoneMask[i] || i == masks.camControlIdx || !IsValidPoseTransform(pose[i])) {
					b = {};
					continue;
				}
				const int looker = i == lookers[0] ? 0 : i == lookers[1] ? 1 : -1;
				if (looker >= 0 && !looks) {
					b = {};
					continue;
				}
				const Q4 q = looker >= 0 ? look[looker].q : LoadQ(pose[i].rotation);
				const bool had = b.on;
				if (had) runOut(b.off, b.offSpeed);
				const V3 step = had ? vec(Norm(Mul(q, Conj(b.q)))) : V3{};
				bool snapped = false;
				if (had && watch && !(draws && i < std::ssize(masks.armsOnly) && masks.armsOnly[i])) {
					const bool chain = looker >= 0 || i == masks.spineIdx[0] || i == masks.spineIdx[1] || i == masks.spineIdx[2];

					const bool leg = i != com && i != masks.pelvisIdx && i < std::ssize(masks.lowerBody) && masks.lowerBody[i];
					const float limit = (chain ? 2.5f : leg ? 26.0f : 5.0f) * kDeg * room;

					const V3 stays = Scale(step, -1.0f);
					const V3 goesOn = vec(Norm(Mul(Norm(Mul(turnOf(Scale(b.turn, ahead)), b.q)), Conj(q))));

					const bool moves = chain && !swings && !landingStride ? Len(step) < 1.6f * limit : b.snaps != 1 || Len(step) < limit;
					const V3 jumpOff = b.snaps ? stays : goesOn;
					if (std::min(Len(stays), moves ? Len(goesOn) : 1000.0f) > limit) {
						snapped = true;
						++snaps;
						b.off = most(vec(Norm(Mul(turnOf(b.off), turnOf(jumpOff)))), 100.0f * kDeg);
						b.offSpeed = most(b.offSpeed, 8.0f);
						if (Len(jumpOff) > worst) {
							worst = Len(jumpOff);
							which = i;
						}
					}
				}
				b.turn = Scale(step, 1.0f / frames);
				b.snaps = snapped ? b.snaps + 1 : 0;
				b.q = q;
				b.on = true;
				if (looker >= 0) {
					if (moved || Len(b.off) > 0.0005f) {
						SetModelTurn(pose, numBones, sk, static_cast<std::int16_t>(i), Norm(Mul(turnOf(b.off), q)));
						moved = true;
					}
				} else if (Len(b.off) > 0.0005f) {
					StoreQ(pose[i].rotation, Norm(Mul(turnOf(b.off), q)));
					moved = moved || i < lookers[0];
				}
			}
			{
				auto& p = pose[com].translation.quad.m128_f32;
				const V3 at{ p[0], p[1], p[2] };
				bool snapped = false;
				if (fresh) {
					s_hipsMove = s_hipsOff = s_hipsOffSpeed = {};
				} else {
					runOut(s_hipsOff, s_hipsOffSpeed);
					const V3 stays = Sub(s_hips, at), goesOn = Add(stays, Scale(s_hipsMove, ahead));
					const V3 off = s_hipsSnapped ? stays : goesOn;
					if (watch && std::min(Len(stays), Len(goesOn)) > 1.6f * room) {
						snapped = true;
						s_hipsOff = most(Add(s_hipsOff, off), 16.0f);
						hop = Len(off);
					}
					s_hipsMove = Scale(stays, -1.0f / frames);
				}
				s_hipsSnapped = snapped;
				s_hips = at;
				p[0] += s_hipsOff.x;
				p[1] += s_hipsOff.y;
				p[2] += s_hipsOff.z;
			}
			static int s_logs = 0;
			if ((worst > 12.0f * kDeg || hop > 3.0f) && cfg.logDiagnostics && s_logs++ < 200) {
				logger::info("Jump snap taken out: {} bones, {:.0f} deg at bone {} at most, hips {:.1f} units, {}, {:.2f} s after the touchdown, frame {:.0f} ms", snaps, worst / kDeg, which, hop,
					req.isInAir ? "in the air" : "on the ground", s_down, gap * 1000.0f);
			}
		}

		void SetModelTurn(RE::hkQsTransform* pose, std::int32_t numBones, const SkeletonInfo& sk, std::int16_t bone, const ArmMath::Q4& q)
		{
			using namespace ArmMath;
			Xf parentNow{};
			if (ModelTransform(pose, numBones, sk.parents, sk.parents[bone], parentNow)) StoreQ(pose[bone].rotation, Norm(Mul(Conj(parentNow.q), q)));
		}

		ArmMath::Q4 TurnFromTo(const ArmMath::V3& a, const ArmMath::V3& b)
		{
			using namespace ArmMath;
			const V3 ua = Unit(a), ub = Unit(b), n = Cross(ua, ub);
			const float l = Len(n);
			return l < 1e-5f ? Q4{} : AxisAngle(Scale(n, 1.0f / l), std::atan2(l, Dot(ua, ub)));
		}

		float SolveTwoBone(RE::hkQsTransform* pose, std::int32_t numBones, const SkeletonInfo& sk, std::int16_t a, std::int16_t b, std::int16_t c,
			const ArmMath::V3& goal, ArmMath::V3 pole, const ArmMath::Q4& endQ, float softShare, float floorZ = -1000.0f, float sideX = 1.0f)
		{
			using namespace ArmMath;
			Xf xa{}, xb{}, xc{};
			if (!ModelTransform(pose, numBones, sk.parents, a, xa) || !ModelTransform(pose, numBones, sk.parents, b, xb) ||
				!ModelTransform(pose, numBones, sk.parents, c, xc)) {
				return 0.0f;
			}
			const float l1 = Len(Sub(xb.t, xa.t)), l2 = Len(Sub(xc.t, xb.t));
			const V3 way = Sub(goal, xa.t);
			const float full = Len(way);
			if (l1 < 1.0f || l2 < 1.0f || full < 0.5f) return 0.0f;
			const V3 dir = Scale(way, 1.0f / full);
			const float soft = (l1 + l2) * std::max(0.002f, softShare), bent = (l1 + l2) - soft;
			const float reach = std::max(std::abs(l1 - l2) + 1.0f, full > bent ? bent + soft * 0.95f * (1.0f - std::exp((bent - full) / soft)) : full);
			pole = Sub(pole, Scale(dir, Dot(pole, dir)));
			if (Len(pole) < 0.01f) pole = Sub({ 0.0f, 1.0f, 0.0f }, Scale(dir, dir.y));
			pole = Unit(pole);
			const float along = (l1 * l1 - l2 * l2 + reach * reach) / (2.0f * reach), out = std::sqrt(std::max(0.0f, l1 * l1 - along * along));
			if (const float want = out > 0.5f ? (floorZ - xa.t.z - dir.z * along) / out : -2.0f; pole.z < want) {
				const V3 n = Cross(dir, pole);
				const float top = std::hypot(pole.z, n.z), phase = std::atan2(n.z, pole.z);
				const float open = top > 1e-4f ? std::acos(std::clamp(want / top, -1.0f, 1.0f)) : 0.0f;
				const float side = n.x * sideX >= 0.0f ? 1.0f : -1.0f;
				float turn = WrapPi(phase - open), other = WrapPi(phase + open);
				if (std::abs(turn) > std::abs(other) + 0.02f || (std::abs(std::abs(turn) - std::abs(other)) <= 0.02f && other * side > turn * side)) turn = other;
				pole = Unit(Add(Scale(pole, std::cos(turn)), Scale(n, std::sin(turn))));
			}
			const V3 mid = Add(xa.t, Add(Scale(dir, along), Scale(pole, out))), end = Add(xa.t, Scale(dir, reach));
			SetModelTurn(pose, numBones, sk, a, Norm(Mul(TurnFromTo(Sub(xb.t, xa.t), Sub(mid, xa.t)), xa.q)));
			Xf b2{}, c2{};
			if (!ModelTransform(pose, numBones, sk.parents, b, b2) || !ModelTransform(pose, numBones, sk.parents, c, c2)) return 0.0f;
			SetModelTurn(pose, numBones, sk, b, Norm(Mul(TurnFromTo(Sub(c2.t, b2.t), Sub(end, b2.t)), b2.q)));
			SetModelTurn(pose, numBones, sk, c, endQ);
			return full - reach;
		}

#include "bow_turn_core.h"

		struct StepContact
		{
			ArmMath::V3 last{}, anchor{}, correction{};
			float age{};
			bool sampled{}, down{};
		};

		ArmMath::V3 ContactOffset(StepContact& f, ArmMath::V3 foot, bool low, float dt, float travel)
		{
			using namespace ArmMath;
			const V3 moved = Sub(foot, f.last);
			const bool close = f.sampled && low && dt > 0.0f && dt < 0.08f && std::abs(moved.z) < 32.0f * dt &&
				std::hypot(moved.x, moved.y) < std::min(85.0f * dt, travel * 0.75f);
			if (close && !f.down) {
				f.anchor = f.last;
				f.age = 0.0f;
			}
			f.last = foot;
			f.down = close;
			f.sampled = true;
			f.age += dt;
			const V3 to = Sub(f.anchor, foot);
			const float slip = std::hypot(to.x, to.y);
			if (!close || !(slip < 7.0f) || f.age >= 0.15f) {
				f.correction = Scale(f.correction, std::max(0.0f, 1.0f - dt / 0.024f));
			} else {
				const float share = Smooth01(f.age / 0.036f) * Smooth01((0.15f - f.age) / 0.055f) * Smooth01((7.0f - slip) / 3.0f);
				f.correction = Scale({ to.x, to.y, 0.0f }, share * std::min(0.80f, 2.25f / std::max(0.001f, slip)));
			}
			return f.correction;
		}

		struct GroundStride
		{
			StepContact feet[2]{};
			ArmMath::V3 pos{};
			float yaw{}, scale{ 1.0f };
			std::chrono::steady_clock::time_point stamp{};
			const void* graph{};
			RE::FormID weapon{};
		};
		GroundStride g_groundStride;

		void StabilizeAttackFeet(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks,
			RE::hkQsTransform* pose, std::int32_t count)
		{
			using namespace ArmMath;

			std::lock_guard lock(g_holdRaiseMutex);
			auto& stride = g_groundStride;
			if (!req.trackFeet || req.softLanding || req.landSlide > 0.0f) {
				if (stride.graph) stride = {};
				return;
			}
			RecoveryLegs legs[2]{};
			SkeletonInfo sk{};
			if (!GetRecoveryLegs(masks, count, legs) || !GetSkeletonInfo(ctx, count, sk) || !sk.parents) {
				stride = {};
				return;
			}
			Xf feet[2]{}, toes[2]{};
			for (int i = 0; i < 2; ++i) {
				if (!ModelTransform(pose, count, sk.parents, legs[i].foot, feet[i]) || !ModelTransform(pose, count, sk.parents, legs[i].toe, toes[i])) {
					stride = {};
					return;
				}
			}
			const V3 pos{ req.groundPosition.x, req.groundPosition.y, req.groundPosition.z };
			const auto moved = Sub(pos, stride.pos);
			const float travel = std::hypot(moved.x, moved.y);
			const float dt = std::chrono::duration<float>(req.poseTime - stride.stamp).count();
			const bool same = stride.graph == sk.parents && req.meleeWeapon == stride.weapon && std::abs(stride.scale - req.groundScale) < 0.001f;
			if (!same || dt < 0.0f || dt > 0.08f || (dt > 0.0f && (!(travel > 10.0f * dt && travel < 490.0f * dt) ||
				std::abs(moved.z) > 80.0f * dt || std::abs(WrapPi(req.groundHeading - stride.yaw)) > 2.2f * dt))) stride = {};
			const auto turn = Yaw(-req.groundHeading);
			for (int i = 0; i < 2; ++i) {
				auto& f = stride.feet[i];
				const auto foot = feet[i].t;
				if (stride.stamp != req.poseTime) {
					const bool low = foot.z < feet[1 - i].t.z + 1.0f && toes[i].t.z < toes[1 - i].t.z + 1.5f;
					ContactOffset(f, Add(pos, Rot(turn, Scale(foot, req.groundScale))), low, std::clamp(dt, 0.0f, 0.08f), travel);
				}
				if (!(Dot(f.correction, f.correction) > 0.0025f)) continue;
				Xf hip{}, knee{};
				const auto& l = legs[i];
				if (!ModelTransform(pose, count, sk.parents, l.thigh, hip) || !ModelTransform(pose, count, sk.parents, l.calf, knee)) continue;
				const V3 goal = Add(foot, Rot(Conj(turn), Scale(f.correction, 1.0f / req.groundScale)));
				if (Len(Sub(goal, hip.t)) > Len(Sub(knee.t, hip.t)) + Len(Sub(foot, knee.t)) - 0.25f) continue;
				SolveTwoBone(pose, count, sk, l.thigh, l.calf, l.foot, goal, KneePole(hip.t, knee.t, foot), feet[i].q, 0.002f);
			}
			stride.graph = sk.parents;
			stride.weapon = req.meleeWeapon;
			stride.pos = pos;
			stride.scale = req.groundScale;
			stride.yaw = req.groundHeading;
			stride.stamp = req.poseTime;
		}

		bool ApplyBowSprintPose(RE::hkQsTransform* pose, const RE::hkQsTransform* aim, std::int32_t numBones, const SkeletonInfo& sk,
			const BoneMaskCache& masks, float legYaw, float w)
		{
			using namespace ArmMath;
			RecoveryLegs legs[2];
			if (!GetRecoveryLegs(masks, numBones, legs) || !sk.parents || !sk.refPose || sk.numRef < numBones) return false;
			const std::int16_t com = masks.comIdx, pel = masks.pelvisIdx, sp0 = masks.spineIdx[0], sp1 = masks.spineIdx[1], sp2 = masks.spineIdx[2];
			const std::int16_t neck = masks.neckIdx, head = masks.headIdx;
			const std::int16_t clav[2]{ masks.arm.lClav, masks.arm.rClav }, upper[2]{ masks.arm.lUpperArm, masks.rUpperArmIdx };
			const std::int16_t fore[2]{ masks.arm.lForearm, masks.rForearmIdx }, hand[2]{ masks.arm.lHand, masks.rHandIdx };
			for (const std::int16_t b : { pel, sp0, sp1, sp2, neck, clav[0], clav[1], upper[0], upper[1], fore[0], fore[1], hand[0], hand[1] }) {
				if (b <= 0 || b >= numBones) return false;
			}
			Xf restPel{}, rest0{}, rest1{}, rest2{}, restNeck{}, aim0{}, aim1{}, aim2{}, aimNeck{}, aimHead{}, aimClav[2]{}, aimUp[2]{}, aimFore[2]{}, aimHand[2]{};
			const auto model = [&](const RE::hkQsTransform* from, std::int16_t bone, Xf& out) { return ModelTransform(from, numBones, sk.parents, bone, out); };
			if (!model(sk.refPose, pel, restPel) || !model(sk.refPose, sp0, rest0) || !model(sk.refPose, sp1, rest1) || !model(sk.refPose, sp2, rest2) ||
				!model(sk.refPose, neck, restNeck) || !model(aim, sp0, aim0) || !model(aim, sp1, aim1) || !model(aim, sp2, aim2) || !model(aim, neck, aimNeck) ||
				!model(aim, head, aimHead)) {
				return false;
			}
			for (int q = 0; q < 2; ++q) {
				if (!model(aim, clav[q], aimClav[q]) || !model(aim, upper[q], aimUp[q]) || !model(aim, fore[q], aimFore[q]) || !model(aim, hand[q], aimHand[q])) return false;
			}
			constexpr float kDeg = kPi / 180.0f;
			const float left = std::clamp(-legYaw / (37.5f * kDeg), -1.6f, 1.6f);
			const float run = -legYaw * w, faces = run * (left > 0.0f ? 0.45f : 1.0f);

			TurnSpine0(pose, numBones, sk, com, faces);
			V3 footGoal[2]{}, kneeSide[2]{};
			Q4 footQ[2]{};
			for (int q = 0; q < 2; ++q) {
				Xf hip{}, knee{}, ankle{};
				if (!model(pose, legs[q].thigh, hip) || !model(pose, legs[q].calf, knee) || !model(pose, legs[q].foot, ankle)) return false;
				footGoal[q] = Add(hip.t, Rot(Yaw(run - faces), Sub(ankle.t, hip.t)));
				kneeSide[q] = Rot(Yaw((run - faces) * 0.35f), KneePole(hip.t, knee.t, ankle.t));
				footQ[q] = ankle.q;
			}

			const float chestOff = std::max(0.0f, -WrapPi(VerticalTwist(aim2.q, rest2.q) - run));
			const float open = std::min((18.0f + 13.5f * left + 3.5f * left * left) * kDeg, chestOff * 0.45f) * w;
			Q4 chest = Norm(Mul(Yaw(open), aim2.q));
			const float total = WrapPi(VerticalTwist(chest, rest2.q) - faces);
			const float hips = std::clamp(total * 0.42f, -42.0f * kDeg, 42.0f * kDeg) * w;
			TurnSpine0(pose, numBones, sk, com, hips);
			Xf pelNow{};
			if (!model(pose, pel, pelNow)) return false;
			const Q4 fromHips = Norm(Mul(pelNow.q, Conj(restPel.q)));
			Q4 toChest = Norm(Mul(chest, Conj(rest2.q)));
			{
				const V3 up = Rot(toChest, { 0.0f, 0.0f, 1.0f }), hipUp = Rot(fromHips, { 0.0f, 0.0f, 1.0f });
				const float lean = 0.35f * w;
				const Q4 tilt = TurnFromTo(up, Add(Scale(up, 1.0f - lean), Scale(hipUp, lean)));
				chest = Norm(Mul(tilt, chest));
				toChest = Norm(Mul(tilt, toChest));
			}
			SetModelTurn(pose, numBones, sk, sp0, Slerp(aim0.q, Mul(Slerp(fromHips, toChest, 1.0f / 3.0f), rest0.q), w));
			SetModelTurn(pose, numBones, sk, sp1, Slerp(aim1.q, Mul(Slerp(fromHips, toChest, 2.0f / 3.0f), rest1.q), w));
			SetModelTurn(pose, numBones, sk, sp2, chest);
			for (int q = 0; q < 2; ++q) SolveTwoBone(pose, numBones, sk, legs[q].thigh, legs[q].calf, legs[q].foot, footGoal[q], kneeSide[q], footQ[q], 0.03f * w);

			const Q4 neckAim = Norm(Mul(aimNeck.q, Conj(restNeck.q)));
			const Q4 neckChest = Norm(Mul(toChest, Mul(Conj(Norm(Mul(aim2.q, Conj(rest2.q)))), neckAim)));
			SetModelTurn(pose, numBones, sk, neck, Mul(Slerp(neckChest, neckAim, 0.5f), restNeck.q));
			SetModelTurn(pose, numBones, sk, head, aimHead.q);
			Xf headNow{};
			if (!model(pose, head, headNow)) return false;
			const V3 moved = Sub(headNow.t, aimHead.t);
			float shortBy = 0.0f;
			for (int q = 0; q < 2; ++q) {
				SetModelTurn(pose, numBones, sk, clav[q], Mul(Yaw(open * 0.65f), aimClav[q].q));
				const V3 elbow = Rot(Yaw(open * (q == 0 ? 0.3f : 0.5f)), KneePole(aimUp[q].t, aimFore[q].t, aimHand[q].t));
				shortBy = std::max(shortBy, SolveTwoBone(pose, numBones, sk, upper[q], fore[q], hand[q], Add(aimHand[q].t, moved), elbow, aimHand[q].q, 0.02f * w));
			}
			static std::atomic_int s_logs{ 0 };
			static std::atomic<std::int64_t> s_at{ 0 };
			const auto now = std::chrono::steady_clock::now();
			if (w >= 1.0f && GetConfig().logDiagnostics && now - std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(s_at.load())) > std::chrono::seconds(1) &&
				s_logs.fetch_add(1) < 60) {
				s_at.store(now.time_since_epoch().count());
				Xf handL{}, handR{};
				model(pose, hand[0], handL);
				model(pose, hand[1], handR);
				const float line = std::acos(std::clamp(Dot(Unit(Sub(handL.t, handR.t)), Unit(Sub(aimHand[0].t, aimHand[1].t))), -1.0f, 1.0f)) * 57.3f;
				logger::info("Bow sprint body: running {:.0f} degrees {} of the aim, chest opened {:.0f}, {:.0f} degrees between hips and chest, each spine joint {:.0f}; hands short by {:.1f}, arrow line off by {:.1f}",
					std::abs(legYaw) * 57.3f, legYaw < 0.0f ? "left" : "right", open * 57.3f, std::abs(total) * 57.3f - std::abs(hips) * 57.3f,
					2.0f * std::acos(std::min(1.0f, std::abs(QDot(fromHips, toChest)))) * 57.3f / 3.0f, shortBy, line);
			}
			return true;
		}

		struct SteadyRun
		{
			ArmMath::Q4 chest{ 0.0f, 0.0f, 0.0f, 0.0f }, neck{ 0.0f, 0.0f, 0.0f, 0.0f }, head{ 0.0f, 0.0f, 0.0f, 0.0f };
			ArmMath::V3 headAt{};
			float n{ 0.0f };
		};

		bool AddSteadyRun(SteadyRun& run, const RE::hkQsTransform* pose, std::int32_t numBones, const SkeletonInfo& sk, const BoneMaskCache& masks)
		{
			using namespace ArmMath;
			Xf chest{}, neck{}, head{};
			if (!ModelTransform(pose, numBones, sk.parents, masks.spineIdx[2], chest) || !ModelTransform(pose, numBones, sk.parents, masks.neckIdx, neck) ||
				!ModelTransform(pose, numBones, sk.parents, masks.headIdx, head)) {
				return false;
			}
			const auto add = [](Q4& sum, const Q4& q) {
				const float s = QDot(sum, q) < 0.0f ? -1.0f : 1.0f;
				sum = { sum.x + s * q.x, sum.y + s * q.y, sum.z + s * q.z, sum.w + s * q.w };
			};
			add(run.chest, chest.q);
			add(run.neck, neck.q);
			add(run.head, head.q);
			run.headAt = Add(run.headAt, head.t);
			run.n += 1.0f;
			return true;
		}

		bool ApplySteadyGuard(RE::hkQsTransform* pose, const RE::hkQsTransform* guard, std::int32_t numBones, const SkeletonInfo& sk,
			const BoneMaskCache& masks, const SteadyRun& run, bool shield, float w)
		{
			using namespace ArmMath;
			const std::int16_t pel = masks.pelvisIdx, sp0 = masks.spineIdx[0], sp1 = masks.spineIdx[1], sp2 = masks.spineIdx[2], neck = masks.neckIdx, head = masks.headIdx;
			const std::int16_t upper = masks.arm.lUpperArm, fore = masks.arm.lForearm, hand = masks.arm.lHand;
			for (const std::int16_t b : { pel, sp0, sp1, sp2, neck, head, upper, fore, hand }) {
				if (b <= 0 || b >= numBones) return false;
			}
			if (run.n < 1.0f || !sk.parents || !sk.refPose || sk.numRef < numBones) return false;
			Xf restPel{}, rest0{}, rest1{}, rest2{}, was2{}, wasHead{}, wasUp{}, wasFore{}, wasHand{}, pelNow{}, now0{}, now1{}, now2{}, nowNeck{}, nowHead{};
			const auto model = [&](const RE::hkQsTransform* from, std::int16_t bone, Xf& out) { return ModelTransform(from, numBones, sk.parents, bone, out); };
			if (!model(sk.refPose, pel, restPel) || !model(sk.refPose, sp0, rest0) || !model(sk.refPose, sp1, rest1) || !model(sk.refPose, sp2, rest2) ||
				!model(guard, sp2, was2) || !model(guard, head, wasHead) || !model(guard, upper, wasUp) || !model(guard, fore, wasFore) || !model(guard, hand, wasHand) ||
				!model(pose, pel, pelNow) || !model(pose, sp0, now0) || !model(pose, sp1, now1) || !model(pose, sp2, now2) || !model(pose, neck, nowNeck) ||
				!model(pose, head, nowHead)) {
				return false;
			}
			constexpr float kSwing = 0.25f;
			constexpr float kTurn = 24.0f * kPi / 180.0f;
			const float turn = shield ? kTurn : 0.0f;
			const Q4 chest = Slerp(was2.q, Mul(Yaw(-turn), Slerp(Norm(run.chest), now2.q, kSwing)), w);
			const Q4 fromHips = Norm(Mul(pelNow.q, Conj(restPel.q))), toChest = Norm(Mul(chest, Conj(rest2.q)));
			SetModelTurn(pose, numBones, sk, sp0, Slerp(now0.q, Mul(Slerp(fromHips, toChest, 1.0f / 3.0f), rest0.q), w));
			SetModelTurn(pose, numBones, sk, sp1, Slerp(now1.q, Mul(Slerp(fromHips, toChest, 2.0f / 3.0f), rest1.q), w));
			SetModelTurn(pose, numBones, sk, sp2, chest);
			SetModelTurn(pose, numBones, sk, neck, Slerp(nowNeck.q, Mul(Yaw(-turn * 0.4f), Slerp(Norm(run.neck), nowNeck.q, kSwing)), w));
			SetModelTurn(pose, numBones, sk, head, Slerp(nowHead.q, Slerp(Norm(run.head), nowHead.q, kSwing), w));
			if (!shield) return true;
			Xf headNow{};
			if (!model(pose, head, headNow)) return false;
			const V3 mid = Scale(run.headAt, 1.0f / run.n);
			const V3 at = Add(Add(mid, Scale(Sub(headNow.t, mid), 0.35f)), Sub(wasHand.t, wasHead.t));
			const V3 goal = Add(Scale(wasHand.t, 1.0f - w), Scale(at, w));
			const float chestTurn = WrapPi(VerticalTwist(chest, was2.q));
			const V3 elbow = Rot(Yaw(chestTurn * 0.6f), KneePole(wasUp.t, wasFore.t, wasHand.t));
			const float shortBy = SolveTwoBone(pose, numBones, sk, upper, fore, hand, goal, elbow, wasHand.q, 0.02f * w);
			static std::atomic_int s_logs{ 0 };
			static std::atomic<std::int64_t> s_at{ 0 };
			const auto now = std::chrono::steady_clock::now();
			if (w >= 1.0f && GetConfig().logDiagnostics && now - std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(s_at.load())) > std::chrono::seconds(1) &&
				s_logs.fetch_add(1) < 40) {
				s_at.store(now.time_since_epoch().count());
				logger::info("Block sprint shield: held at {:.0f} {:.0f} {:.0f} (standing guard {:.0f} {:.0f} {:.0f}), hand short by {:.1f}, each spine joint {:.0f} degrees",
					goal.x, goal.y, goal.z, wasHand.t.x, wasHand.t.y, wasHand.t.z, shortBy, 2.0f * std::acos(std::min(1.0f, std::abs(QDot(fromHips, toChest)))) * 57.3f / 3.0f);
			}
			return true;
		}

		void ShiftBody(RE::hkQsTransform* pose, std::int32_t numBones, const SkeletonInfo& sk, const BoneMaskCache& masks, const ArmMath::V3& d, bool bowStride = false)
		{
			using namespace ArmMath;
			RecoveryLegs legs[2];
			if (Len(d) < 0.01f || !GetRecoveryLegs(masks, numBones, legs) || !IsValidPoseTransform(pose[masks.comIdx])) return;
			Xf hip[2]{}, knee[2]{}, foot[2]{}, parent{};
			for (int q = 0; q < 2; ++q) {
				if (!ModelTransform(pose, numBones, sk.parents, legs[q].thigh, hip[q]) || !ModelTransform(pose, numBones, sk.parents, legs[q].calf, knee[q]) ||
					!ModelTransform(pose, numBones, sk.parents, legs[q].foot, foot[q])) return;
			}
			if (const std::int32_t p = sk.parents[masks.comIdx]; p >= 0 && !ModelTransform(pose, numBones, sk.parents, p, parent)) return;
			const V3 local = Rot(Conj(parent.q), d);
			auto& v = pose[masks.comIdx].translation.quad.m128_f32;
			v[0] += local.x;
			v[1] += local.y;
			v[2] += local.z;
			for (int q = 0; q < 2; ++q) {
				V3 goal = foot[q].t;
				if (bowStride) {
					const float length = Len(Sub(knee[q].t, hip[q].t)) + Len(Sub(goal, knee[q].t));
					const float room = goal.z - std::max(foot[1 - q].t.z, length * 0.16f);
					if (length > 2.0f && room > 0.0f) {
						const V3 gap = Sub(Add(hip[q].t, d), goal);
						const float fold = 0.5f * length - gap.z - (gap.x * gap.x + gap.y * gap.y) / (1.5f * length);
						const float soft = 0.15f * length;
						if (fold > -soft) {
							const float drop = fold >= soft ? fold : (fold + soft) * (fold + soft) / (4.0f * soft);
							goal.z -= std::min(room, drop) * Smooth01(room / soft) * Smooth01(-2.0f * d.z / soft);
						}
					}
				}
				SolveTwoBone(pose, numBones, sk, legs[q].thigh, legs[q].calf, legs[q].foot, goal, KneePole(hip[q].t, knee[q].t, foot[q].t), foot[q].q, 0.01f);
			}
		}

		void ApplyLandingDip(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			using namespace ArmMath;
			constexpr float kRate = 11.0f;
			static std::uint32_t s_token = 0;
			static float s_speed = 0.0f, s_out = 0.0f, s_hips = 0.0f, s_fall = 0.0f;
			static std::chrono::steady_clock::time_point s_start{}, s_hipsAt{}, s_last{}, s_landed{};
			static bool s_on = false, s_wait = false, s_bowStride = false;
			const auto now = std::chrono::steady_clock::now();
			const float dt = std::clamp(std::chrono::duration<float>(now - s_last).count(), 0.0f, 0.1f);
			s_last = now;
			if (masks.comIdx <= 0 || masks.comIdx >= numBones) return;
			const bool air = req.isInAir && !req.landHold;
			if (air) {
				const float z = pose[masks.comIdx].translation.quad.m128_f32[2], since = std::chrono::duration<float>(now - s_hipsAt).count();
				if (since >= 0.03f) {
					s_fall = since < 0.1f ? (z - s_hips) / since : 0.0f;
					s_hips = z;
					s_hipsAt = now;
				}
				s_token = req.softLandToken;
				s_wait = false;
			} else if (req.softLandToken != s_token || s_wait) {
				if (!s_wait) s_landed = now;
				s_token = req.softLandToken;
				const float share = req.softLanding ? 1.0f - LandHard(req.landImpact) : g_sprintLegsShare > 0.5f ? 1.0f : 0.0f;
				s_wait = share <= 0.0f && req.landRunOn && now - s_landed < std::chrono::milliseconds(60);

				const bool goesOn = g_landStride.on && !g_landStride.sprint;
				s_speed = -std::clamp(-(req.landSink + (goesOn ? 0.0f : std::clamp(s_fall, -160.0f, 0.0f))), goesOn ? 60.0f : 90.0f, 430.0f) * share;
				s_on = share > 0.01f && !req.dodgeActive && !req.poseBusy && !g_landClip.on;
				s_bowStride = req.rightHandType == 7 && req.bowAim && g_sprintLegsShare > 0.5f;
				s_out = 1.0f;
				s_start = now;
				static int s_logs = 0;
				if (s_on && GetConfig().logDiagnostics && s_logs++ < 60) {
					logger::info("Landing weight: hips fall on at {:.0f} u/s, {:.0f} units down (stride {}, sprint legs {:.2f})", -s_speed, -s_speed / (kRate * 2.71828f), g_landStride.on, g_sprintLegsShare);
				}
			}
			if (!s_on) return;
			if (air || req.dodgeActive || req.poseBusy) s_out = std::max(0.0f, s_out - dt / 0.08f);
			const float u = std::chrono::duration<float>(now - s_start).count();
			SkeletonInfo sk{};
			if (u > 0.6f || s_out <= 0.0f || !GetSkeletonInfo(ctx, numBones, sk) || !sk.parents) {
				s_on = false;
				return;
			}
			const float down = s_speed * u * std::exp(-kRate * u) * s_out;
			ShiftBody(pose, numBones, sk, masks, { 0.0f, 0.0f, down }, s_bowStride && !air && req.rightHandType == 7);
			const float lean = -down * 0.5f * kPi / 180.0f;
			const auto tip = [&](std::int16_t bone, float angle) {
				Xf at{};
				if (bone > 0 && bone < numBones && ModelTransform(pose, numBones, sk.parents, bone, at)) SetModelTurn(pose, numBones, sk, bone, Norm(Mul(AxisAngle({ 1.0f, 0.0f, 0.0f }, -angle), at.q)));
			};
			for (const auto b : masks.spineIdx) tip(b, lean / 3.0f);
			tip(masks.neckIdx, -lean * 0.35f);
			tip(masks.headIdx, -lean * 0.35f);
		}

		void TraceLanding(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, const RE::hkQsTransform* pose, std::int32_t numBones)
		{
			using namespace ArmMath;
			static int s_lines = 0;
			static bool s_on = false;
			static std::uint32_t s_token = 0;
			static std::chrono::steady_clock::time_point s_start{}, s_last{};
			static float s_airZ = 0.0f, s_low = 0.0f, s_ext = 0.0f, s_z = 0.0f, s_step = 0.0f, s_frame = 0.0f, s_foot[2]{}, s_lean = 0.0f, s_leanMost = 0.0f, s_leanStep = 0.0f;
			static float s_atSpeed = -1.0f, s_slide = 0.0f, s_downFor = 0.0f, s_speed = 0.0f;
			static int s_way = 0, s_turns = 0, s_frames = 0, s_match = 0;
			if (!GetConfig().logDiagnostics || s_lines >= 120) return;
			const auto now = std::chrono::steady_clock::now();
			const float dt = std::chrono::duration<float>(now - s_last).count();
			s_last = now;
			const float t = std::chrono::duration<float>(now - s_start).count();
			const bool left = req.isInAir && !req.landHold;
			if (s_on && (left || req.dodgeActive || t > 0.8f)) {
				s_on = false;
				if (t > 0.12f) {
					++s_lines;
					logger::info("Landing result: ground lost {} times, hips {:.0f} -> {:.0f} lowest, {} turns up or down, {:.1f} units in a frame at most, chest leans {:.0f} at the touchdown, {:.0f} at most, {:.0f} deg in a frame; feet at his speed after {:.2f} s, slid {:.0f} u/s on average (he goes {:.0f}), in step with the game's run after {:.2f} s; longest frame {:.0f} ms of {}, watched {:.2f} s{}",
						req.landLosses, s_airZ, s_low, s_turns, s_step, s_lean, s_leanMost, s_leanStep, s_atSpeed, s_downFor > 0.0f ? s_slide / s_downFor : 0.0f, s_speed, g_landStride.joined,
						s_frame * 1000.0f, s_frames, t, s_frame > 0.05f ? " (the game stood still)" : "");
				}
			}
			const bool start = !req.isInAir && req.softLandToken != s_token;
			if (!s_on && !start && !left) return;
			SkeletonInfo sk{};
			Xf com{}, chest{}, rest{}, foot[2]{};
			if (!GetSkeletonInfo(ctx, numBones, sk) || !sk.parents || !sk.refPose || sk.numRef < numBones || !ModelTransform(pose, numBones, sk.parents, masks.comIdx, com) ||
				!ModelTransform(pose, numBones, sk.parents, masks.spineIdx[2], chest) || !ModelTransform(sk.refPose, numBones, sk.parents, masks.spineIdx[2], rest) ||
				!ModelTransform(pose, numBones, sk.parents, masks.arm.lFoot, foot[0]) || !ModelTransform(pose, numBones, sk.parents, masks.rFootIdx, foot[1])) return;
			float yaw = 0.0f;
			const float lean = 2.0f * std::acos(std::min(1.0f, std::abs(LeanOf(Norm(Mul(chest.q, Conj(rest.q))), yaw).w))) * 57.3f;
			if (left) {
				s_token = req.softLandToken;
				s_airZ = s_z = com.t.z;
				s_lean = lean;
			} else {
				if (start) {
					s_token = req.softLandToken;
					s_on = true;
					s_start = now;
					s_low = s_ext = s_airZ;
					s_leanMost = s_lean;
					s_step = s_frame = s_leanStep = s_slide = s_downFor = 0.0f;
					s_atSpeed = -1.0f;
					s_way = s_turns = s_frames = s_match = 0;
				}
				static float s_leanLast = 0.0f;
				s_leanStep = std::max(s_leanStep, std::abs(lean - (start ? s_lean : s_leanLast)));
				s_leanLast = lean;
				s_leanMost = std::max(s_leanMost, lean);
				s_step = std::max(s_step, std::abs(com.t.z - s_z));
				s_z = com.t.z;
				s_low = std::min(s_low, com.t.z);

				if (s_way >= 0 ? com.t.z < s_ext - 1.5f : com.t.z > s_ext + 1.5f) {
					if (s_way != 0) ++s_turns;
					s_way = s_way >= 0 ? -1 : 1;
					s_ext = com.t.z;
				} else {
					s_ext = s_way >= 0 ? std::max(s_ext, com.t.z) : std::min(s_ext, com.t.z);
				}
				++s_frames;
				if (!start) s_frame = std::max(s_frame, dt);
				s_speed = req.landSpeed;
				const int low = foot[0].t.z <= foot[1].t.z ? 0 : 1;
				if (!start && dt > 0.001f && foot[low].t.z < 10.0f && req.landSpeed > 100.0f) {
					const float slide = std::abs((foot[low].t.y - s_foot[low]) / dt + req.landSpeed);
					s_slide += slide * dt;
					s_downFor += dt;
					s_match = slide < 0.35f * req.landSpeed ? s_match + 1 : 0;
					if (s_match >= 2 && s_atSpeed < 0.0f) s_atSpeed = t;
				}
			}
			for (int i = 0; i < 2; ++i) s_foot[i] = foot[i].t.y;
		}

		void TraceBash(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, const RE::hkQsTransform* pose, std::int32_t numBones)
		{
			using namespace ArmMath;
			static int s_logs = 0;
			static bool s_on = false;
			static V3 s_best{}, s_tip{};
			static float s_chest = 0.0f;
			static const char* s_where = "";
			static bool s_state = false;
			static std::chrono::steady_clock::time_point s_start{}, s_seen{};
			if (!GetConfig().logDiagnostics || s_logs >= 60) return;
			const auto now = std::chrono::steady_clock::now();
			const bool strike = now - g_bashShown[1].at < std::chrono::milliseconds(40);
			if (strike && now - s_seen > std::chrono::milliseconds(60)) {
				s_on = true;
				s_start = now;
				s_best = { 0.0f, -1000.0f, 0.0f };
				s_tip = s_best;
				s_state = req.inJumpState;
				s_where = req.isInAir ? "in the air" : DualMounted::HoldGait() >= 2 ? "in the sprint" : "on the ground";
			}
			if (strike) s_seen = now;
			if (!s_on) return;
			SkeletonInfo sk{};
			Xf hand{}, chest{}, rest{};
			const auto weapon = [](std::int32_t type) { return type >= 1 && type <= 4; };
			const bool two = weapon(req.leftHandType) && weapon(req.rightHandType);
			const std::int16_t bone = req.leftHandType == 10 || two ? masks.arm.lHand : masks.rHandIdx;
			if (GetSkeletonInfo(ctx, numBones, sk) && sk.parents && sk.refPose && sk.numRef >= numBones && ModelTransform(pose, numBones, sk.parents, bone, hand) && hand.t.y > s_best.y &&
				ModelTransform(pose, numBones, sk.parents, masks.spineIdx[2], chest) && ModelTransform(sk.refPose, numBones, sk.parents, masks.spineIdx[2], rest)) {
				s_best = hand.t;
				s_chest = WrapPi(VerticalTwist(chest.q, rest.q)) * 57.3f;
			}
			Xf held{};
			if (two && sk.parents && masks.heldIdx[0] > 0 && ModelTransform(pose, numBones, sk.parents, masks.heldIdx[0], held)) {
				if (const V3 tip = Add(held.t, Rot(held.q, V3{ 0.0f, 45.0f, 0.0f })); tip.y > s_tip.y) s_tip = tip;
			}
			if (now - s_start > std::chrono::milliseconds(200)) {
				s_on = false;
				++s_logs;
				logger::info("Bash {}: {} hand {:.0f} ahead, {:.0f} to the {}, {:.0f} high, chest turned {:.0f}{}{}", s_where, bone == masks.arm.lHand ? "left" : "right", s_best.y, std::abs(s_best.x),
					s_best.x < 0.0f ? "left" : "right", s_best.z, s_chest, two ? std::format(", the weapon's tip {:.0f} ahead, {:.0f} to the {}", s_tip.y, std::abs(s_tip.x), s_tip.x < 0.0f ? "left" : "right") : "",
					s_state ? ", in the jump state" : "");
			}
		}

		struct ShieldBashClips
		{
			std::atomic<std::int64_t> intro{ 0 }, strike{ 0 }, off{ 0 };
			std::atomic<const RE::hkbClipGenerator*> playing{ nullptr };
		};
		ShieldBashClips g_bashClips;

		struct BashTrack
		{
			float from{ 0.0f }, speed{ 0.0f }, to{ 0.0f }, dur{ 0.1f }, spring{ 0.0f };

			std::pair<float, float> At(float t) const
			{
				if (spring > 0.0f) {
					const float k = speed + spring * from, e = std::exp(-spring * t);
					return { (from + k * t) * e, (k - spring * (from + k * t)) * e };
				}
				const float u = std::clamp(t / dur, 0.0f, 1.0f), u2 = u * u, u3 = u2 * u;
				return { (2.0f * u3 - 3.0f * u2 + 1.0f) * from + (u3 - 2.0f * u2 + u) * dur * speed + (3.0f * u2 - 2.0f * u3) * to,
					u >= 1.0f ? 0.0f : 6.0f * u * (1.0f - u) * (to - from) / dur + (3.0f * u2 - 4.0f * u + 1.0f) * speed };
			}
		};

		struct ShieldBash
		{
			float arm{ 0.0f }, chest{ 0.0f }, hips{ 0.0f };
			float w{ 0.0f };
			float run{ 0.0f };
			float step{ 0.0f };
		};
		ShieldBash g_bash;
		std::vector<RE::hkQsTransform> g_guardHeld[2];
		float g_stand = 1.0f;

		struct WeaponBash
		{
			struct Offset
			{
				ArmMath::V3 t{}, tv{}, r{}, rv{};
			};
			struct Ease
			{
				std::vector<Offset> off;
				Offset foot[2];
			};
			Ease ease;
			std::vector<RE::hkQsTransform> shown, before;
			ArmMath::Xf footShown[2];
			std::chrono::steady_clock::time_point last{}, strikeAt{}, homeAt{}, handedAt{};
			int part{ 0 };
			int pick{ 0 }, wasOn{ 0 };
			std::uint32_t starts[2]{};
			const void* target{ nullptr };
			bool wasAir{ false }, power{ false }, inAir{ false }, legsHome{ false };
			float settled{ 0.0f }, other{ 0.0f }, none{ 0.0f }, arms{ 13.0f }, body{ 10.0f };
			std::vector<RE::hkQsTransform> guard[4];
			float guardFor{ 0.0f };
			int guardKind{ -1 };
			std::int8_t left{ -2 }, right{ -2 };

			std::string trace;
			float nextTrace{ 0.0f }, handWay{ 0.0f }, handTop{ 0.0f }, chestWay{ 0.0f }, chestLast{ 0.0f }, shortBy{ 0.0f };
			ArmMath::V3 handLast{}, legLast[4]{};
			ArmMath::Xf legTo[2][2]{};
			float legTop[2]{};
		};
		WeaponBash g_weaponBash;
		std::atomic_bool g_weaponBashReset{ false };
		std::atomic<std::uint32_t> g_bashStarts[2]{};
		std::atomic<std::int64_t> g_bashStruck{ 0 };

		void ApplyAirGuard(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			using namespace ArmMath;
			static float s_w = 0.0f, s_fall = 0.0f;
			static std::chrono::steady_clock::time_point s_last{};
			const auto now = std::chrono::steady_clock::now();
			const float dt = std::clamp(std::chrono::duration<float>(now - s_last).count(), 0.0f, 0.1f);
			if (now - s_last > std::chrono::milliseconds(200) || req.poseBusy) s_w = s_fall = 0.0f;
			s_last = now;

			const bool running = !req.isInAir && DualMounted::HoldGait() >= 2;
			const bool want = IsGuardOrBash(req) && req.leftSpellGuardWeight <= 0.0f && (req.isInAir || req.inJumpState) && !running && req.playableRace && !req.dodgeActive && !req.isMounted && !req.isSwimming && !req.poseBusy;
			const bool was = s_w > 0.0f;

			static std::chrono::steady_clock::time_point s_groundGuard{};
			static bool s_quick = false;
			static float s_ease = 0.0f;
			if (!want && !req.isInAir && IsGuardOrBash(req)) s_groundGuard = now;
			if (want && !was) {
				s_quick = now - s_groundGuard < std::chrono::milliseconds(80);
				s_ease = s_quick ? 1.0f : 0.0f;
			}
			s_ease = std::max(0.0f, s_ease - dt / 0.20f);
			s_w = std::clamp(s_w + (want ? dt / (s_quick ? 0.05f : 0.15f) : -dt / 0.20f), 0.0f, 1.0f);
			s_fall = std::clamp(s_fall + (want && req.isInAir && !req.inJumpState ? dt / 0.12f : -dt / 0.15f), 0.0f, 1.0f);
			const float w = Smooth01(s_w);
			g_airGuardW = w;
			if (w <= 0.0f) return;
			const std::int16_t com = masks.comIdx, chest = masks.spineIdx[2], neck = masks.neckIdx, head = masks.headIdx;
			SkeletonInfo sk{};
			thread_local std::vector<RE::hkQsTransform> tl_guard, tl_to;
			for (const std::int16_t b : { com, chest, neck, head }) {
				if (b <= 0 || b >= numBones) return;
			}

			static int s_pick = 0, s_next = 0;
			static float s_nextFor = 0.0f, s_mix = 1.0f;
			static Q4 s_from[3]{}, s_shown[3]{};
			const auto alive = [&](int i, int ms) { return std::ssize(g_blockIdle[i].pose) == numBones && now - g_blockIdle[i].at < std::chrono::milliseconds(ms); };
			if (!was) s_pick = g_blockIdle[1].at > g_blockIdle[0].at ? 1 : 0;

			const bool bashHome = g_weaponBash.part == 2 && std::ssize(g_weaponBash.guard[g_weaponBash.pick]) == numBones;
			const int next = bashHome ? g_weaponBash.pick : alive(1, 50) ? 1 : alive(0, 50) ? 0 : s_pick;
			s_nextFor = next == s_next ? s_nextFor + dt : 0.0f;
			s_next = next;
			if (!was) {
				s_pick = next;
				s_mix = 1.0f;
			} else if (next != s_pick && (bashHome || s_nextFor >= 0.12f)) {
				s_pick = next;
				s_mix = 0.0f;
				for (int i = 0; i < 3; ++i) s_from[i] = s_shown[i];
			}
			const auto& clip = g_blockIdle[s_pick];
			const bool own = alive(s_pick, 3000);
			if (own) tl_guard = clip.pose;

			for (const int i : { s_pick, 1 - s_pick }) {
				if (std::ssize(g_weaponBash.guard[i]) != numBones) continue;
				tl_guard = g_weaponBash.guard[i];
				break;
			}
			if ((!own && !GetRootPose(tl_guard, numBones)) || !GetSkeletonInfo(ctx, numBones, sk) || !sk.parents || !sk.refPose || sk.numRef < numBones) return;
			Xf chestG{}, headG{}, chestRest{}, headRest{}, neckRest{};
			if (!ModelTransform(tl_guard.data(), numBones, sk.parents, chest, chestG) || !ModelTransform(tl_guard.data(), numBones, sk.parents, head, headG) ||
				!ModelTransform(sk.refPose, numBones, sk.parents, chest, chestRest) || !ModelTransform(sk.refPose, numBones, sk.parents, head, headRest) ||
				!ModelTransform(sk.refPose, numBones, sk.parents, neck, neckRest)) return;
			Q4 neckLocal = LoadQ(tl_guard[neck].rotation);
			if (s_mix < 1.0f) {
				s_mix = std::min(1.0f, s_mix + dt / 0.28f);
				const float k = Smooth01(s_mix);
				chestG.q = Slerp(s_from[0], chestG.q, k);
				headG.q = Slerp(s_from[1], headG.q, k);
				neckLocal = Slerp(s_from[2], neckLocal, k);
			}
			s_shown[0] = chestG.q;
			s_shown[1] = headG.q;
			s_shown[2] = neckLocal;
			const auto& held = g_guardHeld[0];
			if (const float bash = Smooth01(g_bash.w); bash > 0.0f && std::ssize(held) == numBones) {
				Xf chestH{}, headH{};
				if (ModelTransform(held.data(), numBones, sk.parents, chest, chestH) && ModelTransform(held.data(), numBones, sk.parents, head, headH)) {
					chestG.q = Slerp(chestG.q, chestH.q, bash);
					headG.q = Slerp(headG.q, headH.q, bash);
					neckLocal = Slerp(neckLocal, LoadQ(held[neck].rotation), bash);
				}
			}

			static float s_bash[2]{};
			float theirs = 0.0f;
			if (!was) s_bash[0] = s_bash[1] = 0.0f;
			for (int i = 0; i < 2; ++i) {
				const auto& b = g_bashShown[i];

				const bool on = std::ssize(b.pose) == numBones && now - b.at < std::chrono::milliseconds(40) && (i == 0 || now - b.start < std::chrono::milliseconds(b.hold));

				s_bash[i] = std::clamp(s_bash[i] + (on ? dt / (i == 0 ? 0.16f : 0.08f) : -dt / 0.35f), 0.0f, 1.0f);

				if (i == 1 && on && s_bash[1] >= 1.0f) s_bash[0] = 0.0f;
				static Q4 s_hit[2][3]{};
				const float share = Smooth01(s_bash[i]) * (1.0f - Smooth01(g_bash.w));
				if (on) {
					Xf chestB{}, headB{};
					if (!ModelTransform(b.pose.data(), numBones, sk.parents, chest, chestB) || !ModelTransform(b.pose.data(), numBones, sk.parents, head, headB)) continue;
					s_hit[i][0] = chestB.q;
					s_hit[i][1] = headB.q;
					s_hit[i][2] = LoadQ(b.pose[neck].rotation);
				}
				if (share <= 0.0f) continue;
				chestG.q = Slerp(chestG.q, s_hit[i][0], share);

				const float look = share * (b.theirs ? 1.0f : 0.4f) * (i == 0 ? 1.0f - Smooth01(s_bash[1]) : 1.0f);
				if (b.theirs) theirs = std::max(theirs, share);
				headG.q = Slerp(headG.q, s_hit[i][1], look);
				neckLocal = Slerp(neckLocal, s_hit[i][2], look);
			}
			const float strike = Smooth01(s_bash[1]) * (1.0f - Smooth01(g_bash.w));
			const auto level = [](const Q4& q, const Q4& rest, float max) {
				float yaw = 0.0f;
				const Q4 lean = LeanOf(Norm(Mul(q, Conj(rest))), yaw);
				return Norm(Mul(Mul(CapLean(lean, max * kPi / 180.0f), Yaw(yaw)), rest));
			};
			const float extra = 26.0f * Smooth01(s_ease);
			const Q4 toChest = level(chestG.q, chestRest.q, 14.0f + std::max({ extra, 10.0f * strike, 40.0f * theirs })), toHead = level(headG.q, headRest.q, 12.0f + std::max(extra, 40.0f * theirs));
			if (s_fall > 0.0f) {
				thread_local std::vector<std::uint8_t> tl_mask;
				tl_mask = masks.lowerBody;
				if (com < std::ssize(tl_mask)) tl_mask[com] = 1;
				SampleClipIntoPose(ctx, "Animations\\mt_jumpfall.hkx", req.airAttackLegTime, Smooth01(s_fall), &tl_mask, pose, numBones);
			}
			const bool ok = CurveToChest(pose, numBones, sk, masks, toChest, w, "Guard in the air");
			tl_to.assign(pose, pose + numBones);
			StoreQ(tl_to[neck].rotation, neckLocal);
			Xf neckNow{};
			if (ModelTransform(tl_to.data(), numBones, sk.parents, neck, neckNow)) {
				SetModelTurn(tl_to.data(), numBones, sk, neck, Slerp(neckNow.q, Norm(Mul(Mul(toHead, Conj(headRest.q)), neckRest.q)), 0.5f));
				SetModelTurn(tl_to.data(), numBones, sk, head, toHead);
				for (const std::int16_t b : { neck, head }) {
					if (IsValidPoseTransform(tl_to[b])) pose[b].rotation = SlerpQuat(pose[b].rotation, tl_to[b].rotation, w);
				}
			}
			if (!was && GetConfig().logDiagnostics) {
				static int s_logs = 0;
				float yaw = 0.0f;
				const Q4 lean = LeanOf(Norm(Mul(chestG.q, Conj(chestRest.q))), yaw);
				if (s_logs++ < 40) logger::info("Guard in the air: chest turned {:.0f} degrees as on the ground ({}), its lean {:.0f} held to 14 at most, set={} (jump state {}, layer upper body {:.2f})",
					yaw * 57.3f, own ? "guard clip" : "root graph", 2.0f * std::acos(std::min(1.0f, std::abs(lean.w))) * 57.3f, ok, req.inJumpState, req.jumpUpperBlend);
			}
		}

		ArmMath::V3 TurnOf(ArmMath::Q4 q)
		{
			using namespace ArmMath;
			if (q.w < 0.0f) q = { -q.x, -q.y, -q.z, -q.w };
			const V3 v{ q.x, q.y, q.z };
			const float s = Len(v);
			return s < 1e-6f ? Scale(v, 2.0f) : Scale(v, 2.0f * std::atan2(s, q.w) / s);
		}

		ArmMath::Q4 TurnBy(const ArmMath::V3& r)
		{
			using namespace ArmMath;
			const float a = Len(r);
			return a < 1e-6f ? Q4{} : AxisAngle(Scale(r, 1.0f / a), a);
		}

		void SpringHome(ArmMath::V3& x, ArmMath::V3& v, float w, float dt)
		{
			using namespace ArmMath;
			const float e = std::exp(-w * dt);
			const V3 k = Add(v, Scale(x, w));
			x = Scale(Add(x, Scale(k, dt)), e);
			v = Scale(Sub(v, Scale(k, w * dt)), e);
		}

		float EasePose(WeaponBash::Ease& e, const SkeletonInfo& sk, const BoneMaskCache& masks, const RecoveryLegs (&legs)[2], const std::vector<RE::hkQsTransform>& to,
			const std::vector<RE::hkQsTransform>& shown, const std::vector<RE::hkQsTransform>* before, const ArmMath::Xf (&footShown)[2], bool jump, bool jumpLegs, bool step,
			float arms, float body, float dt, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			using namespace ArmMath;
			constexpr float kLegs = 14.0f;
			Xf footTo[2]{};
			for (int q = 0; q < 2; ++q) {
				if (!ModelTransform(to.data(), numBones, sk.parents, legs[q].foot, footTo[q])) return 0.0f;
			}
			for (std::int32_t i = 1; i < numBones; ++i) {
				if (i == masks.camControlIdx || i >= std::ssize(masks.validBoneMask) || !masks.validBoneMask[i] || !IsValidPoseTransform(to[i]) || !IsValidPoseTransform(shown[i])) continue;
				auto& o = e.off[i];
				const bool leg = i < std::ssize(masks.legsOnly) && masks.legsOnly[i];
				const float w = leg ? kLegs : i < std::ssize(masks.armsOnly) && masks.armsOnly[i] ? arms : body;
				SpringHome(o.t, o.tv, w, dt);
				SpringHome(o.r, o.rv, w, dt);
				const Q4 at = LoadQ(to[i].rotation);
				const V3 atT = LoadV(to[i].translation);
				if (jump || (leg && jumpLegs)) {
					const Q4 was = LoadQ(shown[i].rotation);
					o.r = TurnOf(Norm(Mul(was, Conj(at))));
					o.t = Sub(LoadV(shown[i].translation), atT);
					if (before && !leg && dt > 0.002f && IsValidPoseTransform((*before)[i])) {
						o.rv = Scale(TurnOf(Norm(Mul(was, Conj(LoadQ((*before)[i].rotation))))), 1.0f / dt);
						o.tv = Scale(Sub(LoadV(shown[i].translation), LoadV((*before)[i].translation)), 1.0f / dt);
						if (const float v = Len(o.rv); v > 12.0f) o.rv = Scale(o.rv, 12.0f / v);
						if (const float v = Len(o.tv); v > 150.0f) o.tv = Scale(o.tv, 150.0f / v);
					}
				}
				StoreQ(pose[i].rotation, Norm(Mul(TurnBy(o.r), at)));
				const V3 t = Add(atT, o.t);
				pose[i].translation.quad.m128_f32[0] = t.x;
				pose[i].translation.quad.m128_f32[1] = t.y;
				pose[i].translation.quad.m128_f32[2] = t.z;
			}
			float shortBy = 0.0f;
			for (int q = 0; q < 2; ++q) {
				auto& f = e.foot[q];
				SpringHome(f.t, f.tv, kLegs, dt);
				SpringHome(f.r, f.rv, kLegs, dt);
				if (jump || jumpLegs) {
					f.t = Sub(footShown[q].t, footTo[q].t);
					f.r = TurnOf(Norm(Mul(footShown[q].q, Conj(footTo[q].q))));
				}
				Xf hip{}, knee{}, foot{};
				if (!ModelTransform(pose, numBones, sk.parents, legs[q].thigh, hip) || !ModelTransform(pose, numBones, sk.parents, legs[q].calf, knee) ||
					!ModelTransform(pose, numBones, sk.parents, legs[q].foot, foot)) continue;
				V3 goal = Add(footTo[q].t, f.t);
				if (step) goal.z += std::min(4.0f, 0.06f * std::hypot(f.tv.x, f.tv.y));
				shortBy = std::max(shortBy, SolveTwoBone(pose, numBones, sk, legs[q].thigh, legs[q].calf, legs[q].foot, goal, KneePole(hip.t, knee.t, foot.t), Norm(Mul(TurnBy(f.r), footTo[q].q)), 0.02f));
			}
			return shortBy;
		}

		void ApplyWeaponBash(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			using namespace ArmMath;
			auto& b = g_weaponBash;
			if (g_weaponBashReset.exchange(false)) {
				b = {};
				for (int i = 0; i < 2; ++i) b.starts[i] = g_bashStarts[i].load();
			}
			const auto now = std::chrono::steady_clock::now();
			const auto lastTime = b.last;
			const float dt = std::clamp(std::chrono::duration<float>(now - lastTime).count(), 0.0f, 0.1f);
			b.last = now;
			if (now - lastTime > std::chrono::seconds(1)) {
				b.part = 0;
				b.shown.clear();
				b.before.clear();
			}
			const auto oneHander = [](std::int8_t type) { return type >= 1 && type <= 4; };
			if (b.left != req.leftHandType || b.right != req.rightHandType) {
				for (auto& g : b.guard) g.clear();
				b.left = req.leftHandType;
				b.right = req.rightHandType;
			}
			auto* pc = RE::PlayerCharacter::GetSingleton();
			const auto* st = pc ? pc->AsActorState() : nullptr;
			RecoveryLegs legs[2];
			SkeletonInfo sk{};
			if (!GetConfig().smoothTransitions || !st || !oneHander(req.leftHandType) || !oneHander(req.rightHandType) || !req.playableRace || req.poseBusy || req.isMounted || req.isSwimming ||
				!GetRecoveryLegs(masks, numBones, legs) || !GetSkeletonInfo(ctx, numBones, sk) || !sk.parents) {
				b.part = 0;
				b.shown.clear();
				b.before.clear();
				b.guardFor = 0.0f;
				return;
			}

			const auto onScreen = [&](const BashCapture& c) { return c.at > lastTime && std::ssize(c.pose) == numBones; };
			const bool intro = onScreen(g_bashShown[0]), strike = onScreen(g_bashShown[1]);
			const bool stands = onScreen(g_blockIdle[0]), walks = onScreen(g_blockIdle[1]);
			const int on = (intro ? 1 : 0) | (strike ? 2 : 0) | (stands ? 4 : 0) | (walks ? 8 : 0);

			const bool introNew = intro && b.starts[0] != g_bashStarts[0].load(), strikeNew = strike && b.starts[1] != g_bashStarts[1].load();
			const bool air = req.isInAir || req.inJumpState, sprint = DualMounted::HoldGait() >= 2, sneak = st->IsSneaking();
			const auto* controls = RE::PlayerControls::GetSingleton();
			const bool moving = controls && (controls->data.autoMove || std::hypot(controls->data.moveInputVec.x, controls->data.moveInputVec.y) > 0.1f);
			const auto remember = [&] {
				std::swap(b.before, b.shown);
				b.shown.assign(pose, pose + numBones);
				for (int q = 0; q < 2; ++q) (void)ModelTransform(pose, numBones, sk.parents, legs[q].foot, b.footShown[q]);
				b.wasOn = on;
				b.wasAir = air;
			};
			const auto moved = [&](std::int32_t i) {
				return i != masks.camControlIdx && i < std::ssize(masks.validBoneMask) && masks.validBoneMask[i];
			};
			const bool own = OwnBashIn(false);

			if (b.part == 0) {
				const bool bash = own && (introNew || strikeNew) && !sprint && !req.dodgeActive && std::ssize(b.shown) == numBones;
				if (!bash) {
					for (int i = 0; i < 2; ++i) b.starts[i] = g_bashStarts[i].load();

					const int kind = stands == walks ? (stands && moving ? 1 : stands ? 0 : -1) : walks ? 1 : 0;
					b.guardFor = kind >= 0 && kind == b.guardKind && !intro && !strike && !air && !sprint && !req.dodgeActive && req.isBlocking && g_airGuardW <= 0.0f ? b.guardFor + dt : 0.0f;
					b.guardKind = kind;
					if (b.guardFor > 0.35f) {
						auto& g = b.guard[kind + (sneak ? 2 : 0)];
						if (std::ssize(g) != numBones) {
							g.assign(pose, pose + numBones);
						} else {
							const float a = 1.0f - std::exp(-dt / 0.25f);
							for (std::int32_t i = 1; i < numBones; ++i) {
								if (!IsValidPoseTransform(pose[i])) continue;
								g[i].rotation = SlerpQuat(g[i].rotation, pose[i].rotation, a);
								for (int c = 0; c < 3; ++c) g[i].translation.quad.m128_f32[c] = std::lerp(g[i].translation.quad.m128_f32[c], pose[i].translation.quad.m128_f32[c], a);
							}
						}
					}
					remember();
					return;
				}
				b.part = 1;
				b.ease = {};
				b.ease.off.assign(numBones, {});
				b.strikeAt = {};
				b.wasOn = 0;
			}

			const int was = b.part;
			bool jump = on != b.wasOn || air != b.wasAir;
			const auto since = [&](std::chrono::steady_clock::time_point at) { return std::chrono::duration<float>(now - at).count(); };
			if (own && (introNew || strikeNew)) {
				for (int i = 0; i < 2; ++i) b.starts[i] = g_bashStarts[i].load();
				jump = true;
				b.part = 1;
				b.inAir = air;
				b.power = strikeNew && g_bashShown[1].hold >= 600;
				b.arms = b.power ? 20.0f : strikeNew ? 45.0f : 30.0f;
				b.body = b.power ? 16.0f : strikeNew ? 22.0f : 18.0f;
				b.strikeAt = {};
				if (strikeNew) {
					b.strikeAt = now;
					b.trace.clear();
					b.nextTrace = b.handWay = b.handTop = b.chestWay = b.shortBy = b.legTop[0] = b.legTop[1] = 0.0f;
				}
			}
			const auto guardFor = [&](int walk) -> const std::vector<RE::hkQsTransform>* {
				const int base = sneak ? 2 : 0;
				for (const auto* g : { &b.guard[base + walk], &b.guard[base + 1 - walk] }) {
					if (std::ssize(*g) == numBones) return g;
				}
				const auto& raw = g_blockIdle[g_blockIdle[1].at > g_blockIdle[0].at ? 1 : 0];
				return !sneak && std::ssize(raw.pose) == numBones && now - raw.at < std::chrono::seconds(10) ? &raw.pose : nullptr;
			};
			const auto handOver = [&](float arms, float body) {
				b.part = 3;
				b.handedAt = now;
				b.arms = arms;
				b.body = body;
			};
			if (!own && b.part != 3) handOver(22.0f, 18.0f);
			if (b.part == 1 && strike && b.strikeAt.time_since_epoch().count() != 0 && !sprint && !req.dodgeActive && since(b.strikeAt) >= (b.power ? 0.62f : 0.20f) && guardFor(moving ? 1 : 0)) {
				b.part = 2;
				b.homeAt = now;
				b.pick = moving ? 1 : 0;
				b.settled = b.other = b.none = 0.0f;
				b.arms = 13.0f;
				b.body = 10.0f;
			}
			if (b.part == 1 && !intro && !strike) {
				b.none += dt;
				if (b.none > 0.03f) handOver(22.0f, 18.0f);
			} else if (b.part == 1) {
				b.none = 0.0f;
			}
			if (b.part == 2) {
				b.other = (moving ? 1 : 0) != b.pick ? b.other + dt : 0.0f;
				if (b.other > 0.12f && !stands && !walks) {
					b.pick = moving ? 1 : 0;
					b.other = 0.0f;
					jump = true;
				}
				const bool one = !strike && !intro && stands != walks;
				b.settled = one ? b.settled + dt : 0.0f;
				b.none = on == 0 ? b.none + dt : 0.0f;
				if (sprint || req.dodgeActive || b.none > 0.03f) handOver(22.0f, 18.0f);
				else if (b.settled >= ((walks ? 1 : 0) == b.pick ? 0.04f : 0.25f) || since(b.homeAt) > 1.4f) handOver(13.0f, 10.0f);
			}
			const auto* guard = b.part == 2 ? guardFor(b.pick) : nullptr;

			const bool legsHome = guard && !air && !moving && b.pick == 0 && (guard == &b.guard[sneak ? 2 : 0] || guard == &g_blockIdle[0].pose);
			jump = jump || b.part != was || guard != b.target || legsHome != b.legsHome;
			b.target = guard;
			b.legsHome = legsHome;

			thread_local std::vector<RE::hkQsTransform> tl_to;
			tl_to.assign(pose, pose + numBones);
			if (const auto* g = guard) {
				for (std::int32_t i = 1; i < numBones; ++i) {
					const bool arm = i < std::ssize(masks.armsOnly) && masks.armsOnly[i];
					const bool leg = i < std::ssize(masks.legsOnly) && masks.legsOnly[i];
					if (!moved(i) || (air && !arm) || (leg && !legsHome) || !IsValidPoseTransform((*g)[i])) continue;
					tl_to[i] = (*g)[i];
				}

				for (int q = 0; q < 2 && !legsHome && !air; ++q) {
					Xf hip{}, knee{}, foot{};
					if (!ModelTransform(pose, numBones, sk.parents, legs[q].thigh, hip) || !ModelTransform(pose, numBones, sk.parents, legs[q].calf, knee) ||
						!ModelTransform(pose, numBones, sk.parents, legs[q].foot, foot)) continue;
					SolveTwoBone(tl_to.data(), numBones, sk, legs[q].thigh, legs[q].calf, legs[q].foot, foot.t, KneePole(hip.t, knee.t, foot.t), foot.q, 0.02f);
				}
			}

			const bool changing = (stands && walks) || (strike && (stands || walks));
			bool legJump = false;
			for (int q = 0; q < 2; ++q) {
				Xf thigh{}, foot{};
				if (!ModelTransform(tl_to.data(), numBones, sk.parents, legs[q].thigh, thigh) || !ModelTransform(tl_to.data(), numBones, sk.parents, legs[q].foot, foot)) continue;
				const float turned = 2.0f * std::acos(std::min(1.0f, std::abs(QDot(thigh.q, b.legTo[q][0].q)))) * 57.3f;
				legJump = legJump || (changing && b.part >= 2 && was >= 2 && !air && !b.wasAir && dt > 0.001f && (Len(Sub(foot.t, b.legTo[q][1].t)) > 170.0f * dt || turned > 220.0f * dt));
				b.legTo[q][0] = thigh;
				b.legTo[q][1] = foot;
			}

			if (std::ssize(b.shown) == numBones && std::ssize(b.ease.off) == numBones) {
				const bool still = was == 1 && b.part == 2 && std::ssize(b.before) == numBones;
				const float shortBy = EasePose(b.ease, sk, masks, legs, tl_to, b.shown, still ? &b.before : nullptr, b.footShown, jump, legJump, legsHome, b.arms, b.body, dt, pose, numBones);
				if (b.part >= 2) b.shortBy = std::max(b.shortBy, shortBy);
			}
			remember();

			static int s_logs = 0;
			const float t = since(b.strikeAt);
			if (GetConfig().logDiagnostics && s_logs < 60 && b.strikeAt.time_since_epoch().count() != 0 && sk.refPose && sk.numRef >= numBones) {
				Xf hand{}, chest{}, rest{}, com{};
				if (ModelTransform(pose, numBones, sk.parents, masks.rHandIdx, hand) && ModelTransform(pose, numBones, sk.parents, masks.spineIdx[2], chest) &&
					ModelTransform(sk.refPose, numBones, sk.parents, masks.spineIdx[2], rest) && ModelTransform(pose, numBones, sk.parents, masks.comIdx, com)) {
					const float yaw = WrapPi(VerticalTwist(chest.q, rest.q)) * 57.3f;
					if (b.part >= 2 && was >= 2 && dt > 0.001f) {
						const float way = Len(Sub(hand.t, b.handLast));
						b.handWay += way;
						b.handTop = std::max(b.handTop, way / dt);
						b.chestWay += std::abs(yaw - b.chestLast);
					}
					for (int k = 0; k < 4; ++k) {
						Xf x{};
						if (!ModelTransform(pose, numBones, sk.parents, k < 2 ? legs[k].foot : legs[k - 2].calf, x)) continue;
						if (b.part >= 2 && was >= 2 && dt > 0.001f && !air) b.legTop[k / 2] = std::max(b.legTop[k / 2], Len(Sub(x.t, b.legLast[k])) / dt);
						b.legLast[k] = x.t;
					}
					b.handLast = hand.t;
					b.chestLast = yaw;
					if (t >= b.nextTrace && b.trace.size() < 900) {
						b.nextTrace += 0.1f;
						b.trace += std::format(" {:.1f}{}{}:{:.0f}/{:.0f}/{:.0f},{:.0f},{:.0f}", t, "?bhg"[std::clamp(b.part, 0, 3)], air ? "a" : "", yaw, com.t.z, hand.t.x, hand.t.y, hand.t.z);
					}
				}
			}
			if (b.part == 3 && since(b.handedAt) > (b.arms > 15.0f ? 0.45f : 0.8f)) {
				b.part = 0;
				if (GetConfig().logDiagnostics && b.strikeAt.time_since_epoch().count() != 0 && s_logs++ < 60) {
					const std::chrono::duration<float> home = b.homeAt - b.strikeAt, handed = b.handedAt - b.strikeAt;
					logger::info("Weapon bash {}{}: home to the {} guard from {:.2f} s, the graph's again from {:.2f} s; on the way back hand {:.0f} units (top {:.0f} u/s), chest turned {:.0f} deg in all, feet short by {:.1f}, on the ground feet at most {:.0f}, knees {:.0f} u/s | s part:chest/hips/right hand{}",
						b.power ? "(power) " : "", b.inAir ? "in the air" : "on the ground", home.count() < 0.0f ? "(no)" : b.pick ? "walking" : "standing", home.count(), handed.count(),
						b.handWay, b.handTop, b.chestWay, b.shortBy, b.legTop[0], b.legTop[1], b.trace);
				}
				b.strikeAt = {};
			}
		}

		void StepShieldBash(const ActorPoseRequest& req)
		{
			enum class Part { kNone, kIn, kOut, kReturn };
			static Part s_part = Part::kNone;
			static BashTrack s_track[3]{};
			static std::chrono::steady_clock::time_point s_at{}, s_last{}, s_wanted{};
			static std::int64_t s_seen[3]{};
			static bool s_quick = false;
			const auto now = std::chrono::steady_clock::now();
			const float dt = std::clamp(std::chrono::duration<float>(now - s_last).count(), 0.0f, 0.05f);
			s_last = now;
			const auto since = [&] { return std::chrono::duration<float>(now - s_at).count(); };
			float* const value[3]{ &g_bash.arm, &g_bash.chest, &g_bash.hips };
			const auto go = [&](Part part, float to, float dur, bool home = false) {
				static constexpr float kHome[3]{ 13.0f, 10.5f, 9.0f };
				for (int i = 0; i < 3; ++i) {
					const float speed = s_part == Part::kNone ? 0.0f : s_track[i].At(since()).second;
					s_track[i] = { *value[i], speed, to, dur, home ? kHome[i] : 0.0f };
				}
				s_at = now;
				s_part = part;
			};
			const auto started = [&](const std::atomic<std::int64_t>& clip, int i) {
				const std::int64_t at = clip.load();
				if (at == s_seen[i]) return false;
				s_seen[i] = at;
				return now - std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(at)) < std::chrono::milliseconds(200);
			};
			const bool in = started(g_bashClips.intro, 0), out = started(g_bashClips.strike, 1), off = started(g_bashClips.off, 2);
			auto* pc = RE::PlayerCharacter::GetSingleton();
			const auto* st = pc ? pc->AsActorState() : nullptr;
			const bool busy = !OwnBashIn(false) || req.dodgeActive || req.poseBusy || req.isMounted || req.isSwimming || req.leftHandType != 10 || !st || st->IsSneaking();
			if (busy || off) {
				if (s_part != Part::kNone && s_part != Part::kReturn) go(Part::kReturn, 0.0f, 0.15f);
				s_quick = true;
			} else if (out) {
				go(Part::kOut, 1.0f, 0.10f);
				s_quick = false;
			} else if (in) {
				go(Part::kIn, -1.0f, 0.16f);
				s_quick = false;
			}
			if (s_part == Part::kOut && since() >= s_track[0].dur) {
				for (float* v : value) *v = 1.0f;
				go(Part::kReturn, 0.0f, 0.0f, true);
			} else if (s_part == Part::kIn && since() > 0.9f) {
				go(Part::kReturn, 0.0f, 0.25f);
			} else if (s_part == Part::kReturn && since() >= (s_track[0].spring > 0.0f ? 0.75f : s_track[0].dur)) {
				s_part = Part::kNone;
				for (float* v : value) *v = 0.0f;
			}
			if (s_part != Part::kNone) {
				for (int i = 0; i < 3; ++i) *value[i] = s_track[i].At(since()).first;
			}

			if (req.isBlocking || g_bashClips.playing.load() || s_part == Part::kIn || s_part == Part::kOut) s_wanted = now;
			const bool show = s_part != Part::kNone && !s_quick && now - s_wanted < std::chrono::milliseconds(150);
			g_bash.w = std::clamp(g_bash.w + (show ? dt / 0.08f : -dt / (s_quick ? 0.12f : 0.20f)), 0.0f, 1.0f);
		}

		void PoseShieldBash(RE::hkQsTransform* pose, std::int32_t numBones, const SkeletonInfo& sk, const BoneMaskCache& masks, const ShieldBash& bash, float size, float stand)
		{
			using namespace ArmMath;
			constexpr float kDeg = kPi / 180.0f;
			const std::int16_t head = masks.headIdx, upper = masks.arm.lUpperArm, fore = masks.arm.lForearm, hand = masks.arm.lHand;
			for (const std::int16_t b : { head, upper, fore, hand, masks.spineIdx[0], masks.spineIdx[1], masks.spineIdx[2] }) {
				if (b <= 0 || b >= numBones) return;
			}
			if (size <= 0.0f || std::abs(bash.arm) + std::abs(bash.chest) + std::abs(bash.hips) < 1e-3f) return;
			float x = bash.hips;
			const float run = bash.run, step = bash.step;

			const auto way = [&](float in, float out) { return ((out + in) * 0.5f * x * x + (out - in) * 0.5f * x) * size; };
			const auto of = [&](float inStand, float outStand, float inRun, float outRun) { return std::lerp(way(inStand, outStand), way(inRun, outRun), run); };
			Xf handWas{}, headWas{}, upWas{}, foreWas{};
			if (!ModelTransform(pose, numBones, sk.parents, hand, handWas) || !ModelTransform(pose, numBones, sk.parents, head, headWas) ||
				!ModelTransform(pose, numBones, sk.parents, upper, upWas) || !ModelTransform(pose, numBones, sk.parents, fore, foreWas)) return;
			ShiftBody(pose, numBones, sk, masks, Scale(V3{ way(-0.5f, 1.5f), way(-4.5f, 12.0f), way(-2.0f, -1.0f) }, step));
			x = bash.chest;
			const float turn = of(-10.0f, 13.0f, -9.0f, 24.0f) * kDeg, lean = of(-3.0f, 10.0f, -2.0f, 13.0f) * (1.0f - 0.6f * g_airGuardW) * kDeg;
			for (int i = 0; i < 3; ++i) {
				Xf s{};
				const std::int16_t b = masks.spineIdx[i];
				if (!ModelTransform(pose, numBones, sk.parents, b, s)) return;
				SetModelTurn(pose, numBones, sk, b, Mul(Yaw(-turn / 3.0f), Mul(AxisAngle({ 1.0f, 0.0f, 0.0f }, -lean / 3.0f), s.q)));
			}
			SetModelTurn(pose, numBones, sk, head, headWas.q);
			x = bash.arm;
			const V3 goal = Add(handWas.t, { of(1.0f, 6.0f, 1.0f, 7.0f), of(-9.0f, std::lerp(20.0f, 30.0f, step), -8.0f, 17.0f), of(-3.0f, 0.0f, -2.0f, -2.0f) });
			const Q4 face = Norm(Mul(AxisAngle({ 1.0f, 0.0f, 0.0f }, of(5.0f, -7.0f, 4.0f, -6.0f) * kDeg), handWas.q));
			const float shortBy = SolveTwoBone(pose, numBones, sk, upper, fore, hand, goal, KneePole(upWas.t, foreWas.t, handWas.t), face, 0.08f);
			static std::atomic_int s_logs{ 0 };
			static std::atomic_bool s_past{ false };
			if (const bool past = x > 0.95f; s_past.exchange(past) != past && past && GetConfig().logDiagnostics && s_logs.fetch_add(1) < 40) {
				logger::info("Shield bash ({}): hand {:.0f} {:.0f} {:.0f} -> {:.0f} {:.0f} {:.0f}, short by {:.1f}, head at {:.0f} {:.0f} {:.0f}, shown {:.2f}",
					run > 0.5f ? "sprinting" : stand > 0.5f ? "standing" : "walking", handWas.t.x, handWas.t.y, handWas.t.z, goal.x, goal.y, goal.z, shortBy, headWas.t.x, headWas.t.y, headWas.t.z, size);
			}
		}

		void ApplyShieldBash(const RE::hkbContext& ctx, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			SkeletonInfo sk{};
			if (g_bash.w <= 0.0f || !GetSkeletonInfo(ctx, numBones, sk) || !sk.parents) return;
			static std::chrono::steady_clock::time_point s_last{};
			const auto now = std::chrono::steady_clock::now();
			const float dt = std::clamp(std::chrono::duration<float>(now - s_last).count(), 0.0f, 0.05f), to = Smooth01(g_stand) * (1.0f - g_bash.run);
			s_last = now;

			g_bash.step = std::abs(g_bash.hips) < 0.03f ? to : g_bash.step + std::clamp(to - g_bash.step, -dt / 0.35f, dt / 0.35f);
			ShieldBash bash = g_bash;
			bash.step *= 1.0f - g_bashLegs;
			PoseShieldBash(pose, numBones, sk, masks, bash, Smooth01(g_bash.w), g_stand * (1.0f - g_bashLegs));
		}

		struct SlideRiseShape
		{
			float dur{ 0.56f };
			float turn{ 0.62f }, chest{ 0.58f }, armL{ 0.55f }, armRFrom{ 0.12f }, armR{ 0.60f };
			float upFrom{ 0.02f }, upTo{ 0.62f };
			float step[2]{ 0.16f, 0.58f }, stepEnd[2]{ 0.65f, 1.04f };
			float dig[2]{ 0.0f, 1.0f };
			float lean{ 16.0f }, lift{ 11.0f }, wide{ 4.0f }, kneeFloor{ 6.0f };
		};
		constexpr SlideRiseShape kSlideRise{};

		struct SlideRise
		{
			std::vector<RE::hkQsTransform> shown, from;
			std::chrono::steady_clock::time_point shownAt{}, last{};
			bool begun{ false }, active{ false };
			float t{ 0.0f }, air{ 0.0f }, fade{ -1.0f };
			ArmMath::Q4 footTo[2]{};
			bool footToSet[2]{};
			RE::NiPoint3 pos{};
			float yaw{ 0.0f }, scale{ 1.0f };
			float slip{ 0.0f }, headTop{ 0.0f }, over{ 0.0f }, step{ 0.0f };
			RE::NiPoint3 lastFoot{}, lastHead{};
			bool have{ false };
		};
		SlideRise g_slideRise;
		std::atomic<std::int64_t> g_slideRiseReadyAt{ 0 };

		bool SlideRiseReady()
		{
			const auto at = std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(g_slideRiseReadyAt.load()));
			return std::chrono::steady_clock::now() - at < std::chrono::milliseconds(250);
		}

		bool SlideRisePose(const SkeletonInfo& sk, const BoneMaskCache& masks, SlideRise& r, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			using namespace ArmMath;
			const auto& k = kSlideRise;
			RecoveryLegs legs[2];
			auto* pc = RE::PlayerCharacter::GetSingleton();
			const std::int16_t com = masks.comIdx, sp0 = masks.spineIdx[0], sp1 = masks.spineIdx[1];
			if (!pc || !GetRecoveryLegs(masks, numBones, legs) || sp0 <= 0 || sp1 <= 0 || sp0 >= numBones || sp1 >= numBones || !sk.refPose || sk.numRef < numBones) return false;
			const auto model = [&](const RE::hkQsTransform* at, std::int16_t bone, Xf& out) { return ModelTransform(at, numBones, sk.parents, bone, out); };
			const RE::hkQsTransform* low = r.from.data();
			Xf comLow{}, comNow{}, footLow[2]{}, footNow[2]{}, footRest[2]{};
			V3 poleLow[2]{}, poleNow[2]{};
			Q4 toeNow[2]{};
			if (!model(low, com, comLow) || !model(pose, com, comNow)) return false;
			for (int q = 0; q < 2; ++q) {
				Xf hip{}, knee{};
				if (!model(low, legs[q].thigh, hip) || !model(low, legs[q].calf, knee) || !model(low, legs[q].foot, footLow[q])) return false;
				poleLow[q] = KneePole(hip.t, knee.t, footLow[q].t);
				if (!model(pose, legs[q].thigh, hip) || !model(pose, legs[q].calf, knee) || !model(pose, legs[q].foot, footNow[q])) return false;
				poleNow[q] = KneePole(hip.t, knee.t, footNow[q].t);
				if (!model(sk.refPose, legs[q].foot, footRest[q])) return false;
				toeNow[q] = LoadQ(pose[legs[q].toe].rotation);
			}
			const float p = r.t / k.dur;
			const float wBody = Smooth01(p), wTurn = Smooth01(p / k.turn), wChest = Smooth01(p / k.chest), wArmL = Smooth01(p / k.armL), wArmR = Smooth01((p - k.armRFrom) / k.armR);
			const float wUp = Smooth01((p - k.upFrom) / (k.upTo - k.upFrom));
			const auto in = [](const std::vector<std::uint8_t>& m, std::int32_t i) { return i < std::ssize(m) && m[i] != 0; };
			for (std::int32_t i = 1; i < numBones; ++i) {
				if (i == masks.camControlIdx || !in(masks.validBoneMask, i)) continue;
				if (!IsValidPoseTransform(low[i]) || !IsValidPoseTransform(pose[i])) continue;
				const float to = in(masks.armBonesR, i) || in(masks.rightHandGrip, i) ? wArmR : in(masks.armsOnly, i) ? wArmL :
					in(masks.jumpTorso, i) || in(masks.upperBody, i) ? wChest : i == com ? wTurn : wBody;
				pose[i].rotation = SlerpQuat(low[i].rotation, pose[i].rotation, to);
				for (int c = 0; c < 3; ++c) {
					auto& v = pose[i].translation.quad.m128_f32[c];
					v = std::lerp(low[i].translation.quad.m128_f32[c], v, to);
				}
			}
			{
				Xf parent{};
				if (const std::int32_t up = sk.parents[com]; up >= 0 && !model(pose, static_cast<std::int16_t>(up), parent)) return false;
				const V3 want{ std::lerp(comLow.t.x, comNow.t.x, wBody), std::lerp(comLow.t.y, comNow.t.y, wBody), std::lerp(comLow.t.z, comNow.t.z, wUp) };
				const V3 local = Rot(Conj(parent.q), Sub(want, parent.t));
				auto& v = pose[com].translation.quad.m128_f32;
				v[0] = local.x;
				v[1] = local.y;
				v[2] = local.z;
			}

			if (const float s = std::sin(kPi * std::min(1.0f, p / 0.9f)), lean = k.lean * kPi / 180.0f * s * s; lean > 0.001f) {
				for (const std::int16_t bone : { sp0, sp1 }) {
					Xf x{};
					if (model(pose, bone, x)) SetModelTurn(pose, numBones, sk, bone, Mul(AxisAngle({ 1.0f, 0.0f, 0.0f }, -0.5f * lean), x.q));
				}
				Xf x{};
				if (model(pose, masks.headIdx, x)) SetModelTurn(pose, numBones, sk, masks.headIdx, Mul(AxisAngle({ 1.0f, 0.0f, 0.0f }, 0.8f * lean), x.q));
			}
			const RE::NiPoint3 at = pc->GetPosition();
			const float yaw = pc->GetAngleZ(), s = std::sin(yaw), c = std::cos(yaw), s0 = std::sin(r.yaw), c0 = std::cos(r.yaw);
			const Q4 turned = Yaw(WrapPi(yaw - r.yaw));
			for (int q = 0; q < 2; ++q) {
				Xf hip{};
				if (!model(pose, legs[q].thigh, hip)) return false;
				const float raw = std::clamp((p - k.step[q]) / (k.stepEnd[q] - k.step[q]), 0.0f, 1.0f), u = Smooth01(raw);
				const V3 f = footLow[q].t;
				const float wx = r.pos.x + (f.x * c0 + f.y * s0) * r.scale - at.x, wy = r.pos.y + (-f.x * s0 + f.y * c0) * r.scale - at.y;
				V3 lock{ std::lerp(f.x, (wx * c - wy * s) / r.scale, k.dig[q]), std::lerp(f.y, (wx * s + wy * c) / r.scale, k.dig[q]), f.z };
				if (lock.z < 9.0f) lock.z += (9.0f - lock.z) * Smooth01(r.t / 0.10f);
				const float dist = std::hypot(lock.x - footNow[q].t.x, lock.y - footNow[q].t.y);
				V3 goal = Add(Scale(lock, 1.0f - u), Scale(footNow[q].t, u));
				const float arc = std::sin(kPi * u);
				goal.z += std::min(k.lift, 0.12f * dist + 2.0f) * arc;
				goal.x += (q == 0 ? -k.wide : k.wide) * arc;
				const Q4 flat = Slerp(footLow[q].q, footRest[q].q, Smooth01(r.t / 0.12f));
				const Q4 footFrom = Norm(Mul(turned, flat));
				Q4 footTo = footNow[q].q;
				if (QDot(r.footToSet[q] ? r.footTo[q] : footFrom, footTo) < 0.0f) footTo = { -footTo.x, -footTo.y, -footTo.z, -footTo.w };
				r.footTo[q] = footTo;
				r.footToSet[q] = true;
				Q4 footQ = Slerp(footFrom, footTo, u);
				if (const float d = QDot(footFrom, footTo); d <= 0.9995f && d >= -0.9f) {
					const float th = std::acos(d), sn = std::sin(th), wa = std::sin((1.0f - u) * th) / sn, wb = std::sin(u * th) / sn;
					footQ = Norm({ wa * footFrom.x + wb * footTo.x, wa * footFrom.y + wb * footTo.y, wa * footFrom.z + wb * footTo.z, wa * footFrom.w + wb * footTo.w });
				}

				const float heel = std::clamp((hip.t.y - goal.y - 8.0f) * 0.32f, 0.0f, 13.0f) * (1.0f - u);
				goal.z += heel;
				footQ = Norm(Mul(AxisAngle({ 1.0f, 0.0f, 0.0f }, -std::asin(heel / 14.0f)), footQ));
				const V3 pole = Add(Scale(Rot(turned, poleLow[q]), 1.0f - wBody), Scale(poleNow[q], wBody));
				const float floorZ = std::min(k.kneeFloor, -20.0f + 26.0f * Smooth01(r.t / 0.10f));
				r.over = std::max(r.over, SolveTwoBone(pose, numBones, sk, legs[q].thigh, legs[q].calf, legs[q].foot, goal, pole, footQ, 0.05f, floorZ, q == 0 ? -1.0f : 1.0f));
				const Q4 toeFlat = Slerp(LoadQ(low[legs[q].toe].rotation), LoadQ(sk.refPose[legs[q].toe].rotation), Smooth01(r.t / 0.12f));
				StoreQ(pose[legs[q].toe].rotation, Slerp(toeFlat, toeNow[q], u));
			}

			Xf head{}, foot{};
			if (model(pose, masks.headIdx, head) && model(pose, legs[1].foot, foot)) {
				const auto world = [&](const V3& m) {
					return RE::NiPoint3{ at.x + (m.x * c + m.y * s) * r.scale, at.y + (-m.x * s + m.y * c) * r.scale, m.z * r.scale };
				};
				const RE::NiPoint3 headAt = world(head.t), footAt = world(foot.t);
				if (r.have && r.t - r.step > 0.004f) {
					r.headTop = std::max(r.headTop, (headAt - r.lastHead).Length() / (r.t - r.step));
					if (p < k.step[1]) r.slip += std::hypot(footAt.x - r.lastFoot.x, footAt.y - r.lastFoot.y);
				}
				r.have = true;
				r.step = r.t;
				r.lastHead = headAt;
				r.lastFoot = footAt;
			}
			return true;
		}

		void ApplySlideRise(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			auto& r = g_slideRise;
			const auto now = std::chrono::steady_clock::now();
			const float dt = std::clamp(std::chrono::duration<float>(now - r.last).count(), 0.0f, 0.1f);
			r.last = now;
			const bool slide = req.dodgeActive && req.dodgeIsSlide;
			if (slide) g_slideRiseReadyAt.store(now.time_since_epoch().count());
			if (slide && !req.dodgeToSneak) {
				r.begun = r.active = false;
				r.fade = -1.0f;
				r.shown.assign(pose, pose + numBones);
				r.shownAt = now;
				return;
			}
			SkeletonInfo sk{};
			if (slide && !r.begun) {
				r.begun = true;
				r.active = std::ssize(r.shown) == numBones && now - r.shownAt < std::chrono::milliseconds(200) && GetSkeletonInfo(ctx, numBones, sk) && sk.parents && !req.isInAir;
				if (r.active) {
					auto* pc = RE::PlayerCharacter::GetSingleton();
					auto* root = pc->Get3D(false);
					r.from = r.shown;
					r.t = r.air = 0.0f;
					r.footToSet[0] = r.footToSet[1] = false;
					r.pos = pc->GetPosition();
					r.yaw = pc->GetAngleZ();
					r.scale = root ? std::clamp(root->world.scale, 0.2f, 5.0f) : 1.0f;
					r.slip = r.headTop = r.over = r.step = 0.0f;
					r.have = false;
				} else {
					r.from = r.shown;
					r.fade = std::ssize(r.shown) == numBones ? 0.0f : -1.0f;
				}
			}
			if (r.active) {
				r.t += dt;
				r.air = req.isInAir ? r.air + dt : 0.0f;
				const char* ends = r.air > 0.08f ? "off the ground" : req.isAttacking ? "an attack" : req.dodgeActive && !slide ? "a dodge" :
					req.isSwimming || req.isMounted || req.poseBusy ? "another movement" : nullptr;
				if (!ends && r.t < kSlideRise.dur * 1.04f && (!GetSkeletonInfo(ctx, numBones, sk) || !sk.parents || !SlideRisePose(sk, masks, r, pose, numBones))) ends = "no skeleton";
				if (ends || r.t >= kSlideRise.dur * 1.04f) {
					r.active = false;
					static std::atomic_int s_logs{ 0 };
					if (GetConfig().logDiagnostics && s_logs.fetch_add(1) < 60) {
						logger::info("Crouch slide: {} the sneak in {:.2f} s{}{}; front foot slid {:.0f} while it stood, head at most {:.0f} u/s, reach short by {:.0f}", ends ? "on the way up into" : "rose into",
							r.t, ends ? ", ended early by " : "", ends ? ends : "", r.slip, r.headTop, r.over);
					}
					if (ends) {
						r.from = r.shown;
						r.fade = 0.0f;
					}
				} else {
					r.shown.assign(pose, pose + numBones);
				}
			}
			if (r.fade >= 0.0f) {
				constexpr float kFade = 0.14f;
				r.fade += dt;
				if (r.fade >= kFade || std::ssize(r.from) != numBones) {
					r.fade = -1.0f;
					return;
				}
				const float keep = 1.0f - Smooth01(r.fade / kFade);
				for (std::int32_t i = 1; i < numBones; ++i) {
					if (i == masks.camControlIdx || i >= std::ssize(masks.validBoneMask) || !masks.validBoneMask[i]) continue;
					if (!IsValidPoseTransform(r.from[i]) || !IsValidPoseTransform(pose[i])) continue;
					pose[i].rotation = SlerpQuat(pose[i].rotation, r.from[i].rotation, keep);
					for (int c = 0; c < 3; ++c) {
						auto& v = pose[i].translation.quad.m128_f32[c];
						v = std::lerp(v, r.from[i].translation.quad.m128_f32[c], keep);
					}
				}
			}
		}

		void ApplyFistJumpGuard(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks,
			RE::hkQsTransform* pose, std::int32_t numBones)
		{
			const float w = std::clamp(req.jumpArmWeight, 0.0f, 1.0f);
			if (!req.jumpArmFists || w <= 0.001f || masks.isFirstPerson || req.poseBusy) return;
			const std::int16_t sp0 = masks.spineIdx[0], sp2 = masks.spineIdx[2];
			SkeletonInfo sk{};
			if (sp0 <= 0 || sp2 <= 0 || sp2 >= numBones || !GetSkeletonInfo(ctx, numBones, sk) || !sk.parents) return;
			thread_local std::vector<RE::hkQsTransform> tl_g;
			tl_g.assign(pose, pose + numBones);
			if (!SampleClipIntoPose(ctx, "Animations\\H2H_LocoMotionPose.HKX", 0.0f, 1.0f, nullptr, tl_g.data(), numBones)) return;
			ArmMath::Xf guard{}, now{};
			if (!ModelTransform(tl_g.data(), numBones, sk.parents, sp2, guard) || !ModelTransform(pose, numBones, sk.parents, sp2, now)) return;
			constexpr float kMax = 60.0f * ArmMath::kPi / 180.0f;
			TurnSpine0(pose, numBones, sk, sp0, std::clamp(VerticalTwist(guard.q, now.q), -kMax, kMax) * w);
		}

		struct SprintBody
		{
			std::string path;
			float ahead{ 0.0f };
			int right{ -100 }, left{ -100 };
			bool weapon{ false };
			std::chrono::steady_clock::time_point at{};
		};
		std::mutex g_sprintBodyMutex;
		SprintBody g_sprintBody;

		void NoteSprintBody(const RE::hkbClipGenerator* clip, const RE::hkbContext& ctx, const ActorPoseRequest& req, const std::string& lower)
		{
			const bool weapon = lower.ends_with("sprintforwardsword.hkx") || lower.ends_with("torch_sprintforward.hkx") || lower.ends_with("staffrightleft_sprint.hkx");
			if (!weapon && !lower.ends_with("mt_sprintforward.hkx")) return;
			const auto now = std::chrono::steady_clock::now();
			std::string path = ClipReplacer::GetBoundAnimationName(ctx, clip->animationBindingIndex);
			if (path.empty()) path = clip->animationName.c_str();
			std::lock_guard lk(g_sprintBodyMutex);

			if (!weapon && g_sprintBody.weapon && now - g_sprintBody.at < std::chrono::milliseconds(100)) return;
			g_sprintBody = { std::move(path), lower.ends_with("dw_sprintforwardsword.hkx") ? 0.2f : 0.0f, req.rightHandType, req.leftHandType, weapon, now };
		}

		bool TwoWeapons(const ActorPoseRequest& req)
		{
			return req.rightHandType >= 1 && req.rightHandType <= 4 && req.leftHandType >= 1 && req.leftHandType <= 4;
		}

		bool GetSprintBody(const ActorPoseRequest& req, std::string& path, float& ahead)
		{
			std::lock_guard lk(g_sprintBodyMutex);
			if ((req.rightHandType == 5 || req.rightHandType == 6) && (!g_sprintBody.weapon ||
				g_sprintBody.right != req.rightHandType || g_sprintBody.left != req.leftHandType)) {
				path = req.rightHandType == 6 ? "Animations\\2hw_sprintforwardsword.hkx" : "Animations\\2hm_sprintforwardsword.hkx";
				ahead = 0.0f;
				return true;
			}
			if (g_sprintBody.path.empty() || g_sprintBody.right != req.rightHandType || g_sprintBody.left != req.leftHandType) {
				if (!TwoWeapons(req)) return false;
				path = "Animations\\dw_sprintforwardsword.hkx";
				ahead = 0.2f;
				return true;
			}
			path = g_sprintBody.path;
			ahead = g_sprintBody.ahead;
			return true;
		}

		void BeginSprintFromHit(const RE::hkbContext& ctx, const std::string& path, const BoneMaskCache& masks, std::int32_t numBones, const ArmMath::V3 (&at)[2], float& phase);
		bool ApplySprintFromHit(const RE::hkbContext& ctx, const BoneMaskCache& masks, const RE::hkQsTransform* from, RE::hkQsTransform* pose, std::int32_t numBones, float phase, bool want, float weight, float dt);

		void ApplyHoldSprintLegs(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks,
			RE::hkQsTransform* pose, std::int32_t numBones)
		{
			static float s_weight = 0.0f, s_clock = 0.0f;
			static std::chrono::steady_clock::time_point s_last{};
			g_bash.run = 0.0f;
			const auto now = std::chrono::steady_clock::now();
			const float dt = std::clamp(std::chrono::duration<float>(now - s_last).count(), 0.0f, 0.1f);
			const bool fresh = now - s_last < std::chrono::milliseconds(200);
			s_last = now;

			const bool cover = DualMounted::IsSprintCover(), swing = DualMounted::IsReleaseSwing();
			const bool able = !req.isInAir && !req.poseBusy && !req.isSwimming && !req.isMounted && !req.dodgeActive && req.playableRace;
			const bool want = (DualMounted::HoldGait() >= 2 || cover || swing) && able;
			static std::uint32_t s_landToken = 0;
			static std::chrono::steady_clock::time_point s_landAt{};
			if (std::exchange(s_landToken, req.softLandToken) != req.softLandToken) s_landAt = now;
			const bool landed = want && now - s_landAt < std::chrono::milliseconds(60);
			if (landed) s_landAt = {};

			static bool s_afterCarry = false;
			const bool carryNow = DualMounted::IsBowSprintCarry();
			if (carryNow) s_afterCarry = true;
			else if (want) s_afterCarry = false;

			static bool s_release = false;
			static float s_full = 0.0f;
			if (swing || cover) s_release = true;
			else if (want && !DualMounted::IsReleaseRun()) s_release = false;

			static bool s_wasCover = false, s_afterHit = false, s_match = false;
			static ArmMath::V3 s_footAt[2]{}, s_footSpeed[2]{};
			static bool s_feetKnown = false;
			SkeletonInfo skM{};
			if (req.isAttacking && able && s_weight < 0.3f && GetSkeletonInfo(ctx, numBones, skM) && skM.parents && masks.arm.lFoot > 0 && masks.rFootIdx > 0) {
				const std::int16_t foot[2]{ masks.arm.lFoot, masks.rFootIdx };
				ArmMath::Xf x[2]{};
				if (foot[0] < numBones && foot[1] < numBones && ModelTransform(pose, numBones, skM.parents, foot[0], x[0]) && ModelTransform(pose, numBones, skM.parents, foot[1], x[1])) {
					for (int q = 0; q < 2; ++q) {
						if (s_feetKnown && fresh && dt > 0.001f) {
							const float k = 1.0f - std::exp(-dt / 0.03f);
							const auto v = ArmMath::Scale(ArmMath::Sub(x[q].t, s_footAt[q]), 1.0f / dt);
							s_footSpeed[q] = ArmMath::Add(s_footSpeed[q], ArmMath::Scale(ArmMath::Sub(v, s_footSpeed[q]), k));
						} else {
							s_footSpeed[q] = {};
						}
						s_footAt[q] = x[q].t;
					}
					s_feetKnown = true;
					ArmMath::Xf chestNow{};
					ArmMath::Q4 chestSprint{};
					if (!cover && ModelTransform(pose, numBones, skM.parents, masks.spineIdx[2], chestNow) && SprintChest(ctx, masks, skM, numBones, chestSprint)) {
						WatchSwingBack(s_footAt, chestNow.q, chestSprint, dt);
					}
				}
			} else if (!cover) {
				s_feetKnown = false;
			}
			if (cover && !s_wasCover && !swing && (!fresh || s_weight < 0.3f)) s_afterHit = s_match = true;
			if (!cover) s_afterHit = s_match = false;
			s_wasCover = cover;

			static bool s_under = false;
			if (!fresh) s_under = false;
			if (s_match && want && s_feetKnown && DualMounted::IsSprintUnderSwing()) s_under = true;

			if (!fresh) s_full = 0.0f;
			if (cover && want) s_full = std::min(1.0f, s_full + dt / (s_afterHit ? 0.40f : 0.45f));
			else if (req.isAttacking || want) s_full = std::max(0.0f, s_full - dt / 0.12f);
			const float fadeOut = req.isInAir ? 0.10f : (s_release && s_full > 0.0f ? (req.isAttacking ? 0.12f : 0.22f) : s_afterCarry || s_release ? 0.35f : 0.22f);
			s_weight = std::clamp((fresh ? s_weight : 0.0f) + (want ? dt / (s_afterHit ? 0.32f : 0.22f) : -dt / fadeOut), 0.0f, 1.0f);

			if (landed && fresh) s_weight = 1.0f;
			if (s_match && s_under) s_weight = s_full = 1.0f;
			g_sprintLegsShare = Smooth01(s_weight);

			static std::atomic_int s_logged{ 0 };
			static std::atomic_bool s_lastWant{ false };
			if (GetConfig().logDiagnostics && s_lastWant.exchange(want) != want && s_logged.fetch_add(1) < 60) {
				logger::info("Hold sprint legs: {}", want ? "on" : "off");
			}
			static bool s_running = false;
			static SteadyRun s_run{};
			bool starting = false;
			if (s_weight <= 0.0f) {
				s_clock = 0.0f;
				s_full = 0.0f;
				s_running = false;
				s_run = SteadyRun{};
				s_under = false;
				return;
			}
			thread_local std::vector<RE::hkQsTransform> tl_from;
			if (s_under) tl_from.assign(pose, pose + numBones);
			if (!s_running) {
				s_running = starting = true;
				const auto at = std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(g_gameSprintPhaseAt.load()));
				if (!s_match && now - at < std::chrono::milliseconds(300)) {
					s_clock = std::fmod(g_gameSprintPhase.load() * 0.6f + std::chrono::duration<float>(now - at).count(), 0.6f);
					static std::atomic_int s_stepLogs{ 0 };
					if (GetConfig().logDiagnostics && s_stepLogs.fetch_add(1) < 40) logger::info("Hold sprint legs: start at {:.2f} of the stride, in step with the game's sprint", s_clock / 0.6f);
				}
			}
			if (starting && !s_match && !landed) {
				float phase = 0.0f, left = 0.0f, right = 0.0f;
				if (GetBashStride(phase, left, right)) s_clock = Phase01(phase - left + 0.0556f) * 0.6f;
			}
			if (landed && g_landStride.on && g_landStride.sprint) s_clock = g_landStride.phase * g_landStride.length;

			static bool s_bowFade = false;
			if (want) s_bowFade = DualMounted::IsBowSprinting();
			const bool bow = s_bowFade && !s_afterCarry;

			static float s_armW = 0.0f;
			s_armW = std::clamp(s_armW + (s_afterCarry && s_bowFade ? dt / 0.12f : -dt / 0.12f), 0.0f, 1.0f);
			if (landed && fresh && s_afterCarry && s_bowFade && GetConfig().bowLandingTurn && !REL::Module::IsVR()) s_armW = 1.0f;
			const std::int16_t spine = masks.spineIdx[0];
			SkeletonInfo sk{};
			ArmMath::Xf spineBefore{}, spine1Before{}, spine2Before{};
			const bool keepAim = bow && spine > 0 && spine < numBones && GetSkeletonInfo(ctx, numBones, sk) && sk.parents &&
				sk.parents[spine] >= 0 && ModelTransform(pose, numBones, sk.parents, spine, spineBefore);

			const std::int16_t sp1 = masks.spineIdx[1], sp2 = masks.spineIdx[2];
			const bool legTurn = keepAim && masks.comIdx > 0 && sp1 > 0 && sp2 > 0 && sp1 < numBones && sp2 < numBones &&
				ModelTransform(pose, numBones, sk.parents, sp1, spine1Before) && ModelTransform(pose, numBones, sk.parents, sp2, spine2Before);

			const std::int16_t chest = masks.spineIdx[2];
			SkeletonInfo skF{};
			ArmMath::Xf chestBefore{};

			constexpr bool kLeftFistChestKeep = false;
			const bool keepFist = kLeftFistChestKeep && !keepAim && DualMounted::IsLeftFistHold() && spine > 0 && chest > 0 && chest < numBones &&
				GetSkeletonInfo(ctx, numBones, skF) && skF.parents && ModelTransform(pose, numBones, skF.parents, chest, chestBefore);

			static float s_bashW = 0.0f;
			const bool bashNow = want && (DualMounted::IsBlockSprintBash() || swing);
			s_bashW = std::clamp((fresh ? s_bashW : 0.0f) + (bashNow ? dt / (s_release ? 0.16f : 0.10f) : -dt / (s_release ? 0.45f : 0.25f)), 0.0f, 1.0f);
			if (landed && bashNow) s_bashW = 1.0f;
			static float s_shieldClipW = 0.0f;
			s_shieldClipW = std::clamp((fresh ? s_shieldClipW : 0.0f) + (bashNow && !OwnBashIn(false) ? dt / 0.10f : -dt / 0.25f), 0.0f, 1.0f);

			static float s_guardW = 0.0f;
			static bool s_guardShield = false;
			const int guardKind = want ? DualMounted::BlockSprintGuard() : 0;
			if (guardKind > 0) s_guardShield = guardKind == 2;
			if (!fresh) s_guardW = 0.0f;
			if (want) s_guardW = landed && guardKind > 0 ? 1.0f : std::clamp(s_guardW + (guardKind > 0 ? dt / 0.15f : -dt / 0.20f), 0.0f, 1.0f);
			thread_local std::vector<RE::hkQsTransform> tl_guard;
			SkeletonInfo skG{};
			const bool guardPose = !keepAim && s_guardW > 0.0f && GetSkeletonInfo(ctx, numBones, skG) && skG.parents;
			if (guardPose) tl_guard.assign(pose, pose + numBones);

			const auto& held = g_guardHeld[0];
			const bool shieldBash = guardPose && s_guardShield && g_bash.w > 0.0f && std::ssize(held) == numBones;
			if (shieldBash) {
				const float bashIn = Smooth01(g_bash.w);
				for (std::int32_t i = 1; i < numBones; ++i) {
					if (!IsValidPoseTransform(tl_guard[i]) || !IsValidPoseTransform(held[i])) continue;
					tl_guard[i].rotation = SlerpQuat(tl_guard[i].rotation, held[i].rotation, bashIn);
					for (int k = 0; k < 3; ++k) {
						auto& v = tl_guard[i].translation.quad.m128_f32[k];
						v = std::lerp(v, held[i].translation.quad.m128_f32[k], bashIn);
					}
				}
			}
			thread_local std::vector<RE::hkQsTransform> tl_bash;
			SkeletonInfo skB{};
			ArmMath::Xf bash0{}, bash1{}, bash2{};
			const float bashShown = !s_guardShield || s_release ? s_bashW : std::min(s_bashW, s_shieldClipW);
			const bool bashPose = !keepAim && bashShown > 0.0f && spine > 0 && sp1 > 0 && sp2 > 0 && spine < numBones && sp1 < numBones && sp2 < numBones &&
				GetSkeletonInfo(ctx, numBones, skB) && skB.parents && ModelTransform(pose, numBones, skB.parents, spine, bash0) &&
				ModelTransform(pose, numBones, skB.parents, sp1, bash1) && ModelTransform(pose, numBones, skB.parents, sp2, bash2);
			if (bashPose) tl_bash.assign(pose, pose + numBones);
			bool releaseHead = false;
			float releaseYaw = 0.0f;
			if (bashPose && s_release && skB.refPose && skB.numRef >= numBones) {
				using namespace ArmMath;
				Xf rest{};
				if (ModelTransform(skB.refPose, numBones, skB.parents, sp2, rest)) {
					bash2.q = SwingChest(bash2.q, rest.q, releaseYaw);
					releaseYaw = SoftCap(releaseYaw * 0.35f, 14.0f * kPi / 180.0f);
					releaseHead = true;
				}
			}
			thread_local std::vector<RE::hkQsTransform> tl_aim;
			if (legTurn) tl_aim.assign(pose, pose + numBones);
			thread_local std::vector<std::uint8_t> tl_bowMask;
			const std::vector<std::uint8_t>* mask = &masks.bodyNoArms;
			if (keepAim) {
				tl_bowMask = masks.lowerBody;
				if (masks.comIdx > 0 && masks.comIdx < std::ssize(tl_bowMask)) tl_bowMask[masks.comIdx] = 1;
				mask = &tl_bowMask;
			}
			bool sampled = false;
			const char* used = "";
			for (const char* src : kSprintClips) {
				used = src;
				auto* b = ClipReplacer::FindLoadedAnimation(ctx, src);
				if (!b || !b->animation || b->animation->duration < 0.1f) continue;
				const float dur = b->animation->duration;

				float rate = (bow || s_afterCarry) ? 1.0f : std::clamp(DualMounted::HoldMoveSpeed() / 500.0f, 0.6f, 1.3f);
				if (s_under) {
					float vx = 0.0f, vy = 0.0f;
					rate = std::clamp(DualMounted::LastGroundVelocity(vx, vy) / 500.0f, 0.1f, 1.3f);
				}
				if (std::exchange(s_match, false)) {
					StrideFeet stride{};
					if (s_feetKnown && GetSkeletonInfo(ctx, numBones, skM) && FindStride(ctx, src, masks, skM, numBones, stride)) {
						const float phase = MatchStride(stride, s_footAt, s_footSpeed);
						s_clock = phase * dur;
						static std::atomic_int s_matchLogs{ 0 };
						if (GetConfig().logDiagnostics && s_matchLogs.fetch_add(1) < 40) {
							logger::info("Sprint after a power attack: comes in at {:.2f} of the stride (left foot {:.0f} ahead {:.0f} up, right {:.0f} / {:.0f})", phase,
								s_footAt[0].y, s_footAt[0].z, s_footAt[1].y, s_footAt[1].z);
						}
					}
					if (s_under) {
						float phase = s_clock / dur;
						BeginSprintFromHit(ctx, src, masks, numBones, s_footAt, phase);
						s_clock = phase * dur;
					}
				}
				s_clock = std::fmod(s_clock + dt * rate, dur);
				if (s_full > 0.0f) {
					const auto at = std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(g_gameSprintPhaseAt.load()));
					if (now - at < std::chrono::milliseconds(60)) {
						float off = std::fmod(g_gameSprintPhase.load() + std::chrono::duration<float>(now - at).count() / 0.6f - s_clock / dur + 1.5f, 1.0f) - 0.5f;
						s_clock = std::fmod(s_clock + off * dur * std::min(1.0f, dt / 0.08f) + dur, dur);
					}
				}
				g_holdSprintPhase.store(s_clock / dur);
				g_holdSprintPhaseAt.store(now.time_since_epoch().count());
				sampled = SampleClipIntoPose(ctx, src, s_clock, s_weight * s_weight * (3.0f - 2.0f * s_weight), mask, pose, numBones);
				used = src;
				if (sampled) break;
			}
			if (sampled && guardPose) {
				if (s_run.n < 1.0f) {
					thread_local std::vector<RE::hkQsTransform> tl_phase;
					const float dur = ClipReplacer::FindLoadedAnimation(ctx, used)->animation->duration;
					SteadyRun run{};
					for (int i = 0; i < 8; ++i) {
						tl_phase = tl_guard;
						if (SampleClipIntoPose(ctx, used, dur * static_cast<float>(i) / 8.0f, 1.0f, &masks.bodyNoArms, tl_phase.data(), numBones)) AddSteadyRun(run, tl_phase.data(), numBones, skG, masks);
					}
					s_run = run;
				}
				const float g = s_weight * s_guardW;
				ApplySteadyGuard(pose, tl_guard.data(), numBones, skG, masks, s_run, s_guardShield, g * g * (3.0f - 2.0f * g));
				if (s_guardShield) g_bash.run = g * g * (3.0f - 2.0f * g);
			}
			if (sampled && bashPose) {
				thread_local std::vector<std::uint8_t> tl_bashMask;
				tl_bashMask = masks.lowerBody;
				if (masks.comIdx > 0 && masks.comIdx < std::ssize(tl_bashMask)) tl_bashMask[masks.comIdx] = 1;
				const float w = s_weight * s_weight * (3.0f - 2.0f * s_weight), b = bashShown * bashShown * (3.0f - 2.0f * bashShown);
				if (SampleClipIntoPose(ctx, used, s_clock, w, &tl_bashMask, tl_bash.data(), numBones) &&
					ShareSpineTurn(tl_bash.data(), numBones, skB, masks, bash0.q, bash1.q, bash2.q, 0.0f, w, s_release ? "Sprint swing spine" : "Sprint bash spine")) {
					if (releaseHead && masks.neckIdx > 0 && masks.headIdx > 0) {
						using namespace ArmMath;
						Xf run{}, neckNow{}, neckRest{}, headRest{};
						if (ModelTransform(pose, numBones, skB.parents, masks.headIdx, run) && ModelTransform(tl_bash.data(), numBones, skB.parents, masks.neckIdx, neckNow) &&
							ModelTransform(skB.refPose, numBones, skB.parents, masks.neckIdx, neckRest) && ModelTransform(skB.refPose, numBones, skB.parents, masks.headIdx, headRest)) {
							const Q4 look = Norm(Mul(Yaw(releaseYaw), run.q));
							SetModelTurn(tl_bash.data(), numBones, skB, masks.neckIdx, Slerp(neckNow.q, Norm(Mul(Mul(look, Conj(headRest.q)), neckRest.q)), 0.5f));
							SetModelTurn(tl_bash.data(), numBones, skB, masks.headIdx, look);
						}
					}
					for (std::int32_t i = 1; i < numBones; ++i) {
						if (!IsValidPoseTransform(tl_bash[i]) || !IsValidPoseTransform(pose[i])) continue;
						pose[i].rotation = SlerpQuat(pose[i].rotation, tl_bash[i].rotation, b);
						for (int k = 0; k < 3; ++k) {
							auto& v = pose[i].translation.quad.m128_f32[k];
							v = std::lerp(v, tl_bash[i].translation.quad.m128_f32[k], b);
						}
					}
				}
			}
			if (sampled && s_full > 0.0f) {
				std::string body;
				float ahead = 0.0f;
				if (!GetSprintBody(req, body, ahead)) body = used;
				const float w = Smooth01(s_weight) * Smooth01(s_full), len = ClipReplacer::FindLoadedAnimation(ctx, used)->animation->duration;
				bool own = false;
				if (TwoWeapons(req) || req.rightHandType == 5 || req.rightHandType == 6) {
					struct Body
					{
						std::string path;
						float ahead{ 0.0f };
					};
					static Body s_shown{}, s_before{};
					static float s_new = 1.0f;
					static std::chrono::steady_clock::time_point s_shownAt{};
					own = ClipReplacer::FindLoadedAnimation(ctx, body) != nullptr;
					const std::string next = own ? body : std::string(used);
					if (now - s_shownAt > std::chrono::milliseconds(200)) {
						s_shown = { next, own ? ahead : 0.0f };
						s_new = 1.0f;
					} else if (next != s_shown.path) {
						s_before = std::exchange(s_shown, Body{ next, own ? ahead : 0.0f });
						s_new = 0.0f;
						static std::atomic_int s_swapLogs{ 0 };
						if (GetConfig().logDiagnostics && s_swapLogs.fetch_add(1) < 20) logger::info("Sprint through a power attack: the sprint pose goes from {} to {} over 0.2 s", s_before.path, s_shown.path);
					} else {
						s_new = std::min(1.0f, s_new + dt / 0.2f);
					}
					s_shownAt = now;
					const float part = w * Smooth01(s_new);
					if (s_new < 1.0f && part < 0.999f) SampleClipIntoPose(ctx, s_before.path, std::fmod(s_clock + s_before.ahead * len, len), 1.0f - (1.0f - w) / (1.0f - part), &masks.nonCamera1P, pose, numBones);
					SampleClipIntoPose(ctx, s_shown.path, std::fmod(s_clock + s_shown.ahead * len, len), part, &masks.nonCamera1P, pose, numBones);
				} else {
					own = SampleClipIntoPose(ctx, body, std::fmod(s_clock + ahead * len, len), w, &masks.nonCamera1P, pose, numBones);
					if (!own) SampleClipIntoPose(ctx, used, s_clock, w, &masks.nonCamera1P, pose, numBones);
				}
				static std::string s_loggedBody;
				if (GetConfig().logDiagnostics && s_loggedBody != body) {
					s_loggedBody = body;
					logger::info("Sprint through a power attack: whole sprint pose from {} ({})", body, own ? "sampled" : "not loaded yet, plain sprint clip used");
				}
			}
			if (sampled && keepFist) {
				ArmMath::Xf chestNow{};
				if (ModelTransform(pose, numBones, skF.parents, chest, chestNow)) {
					constexpr float kMax = 60.0f * ArmMath::kPi / 180.0f;
					TurnSpine0(pose, numBones, skF, spine, std::clamp(VerticalTwist(chestBefore.q, chestNow.q), -kMax, kMax));
				}
			}
			if (sampled && s_armW > 0.0f) {
				const float w = s_weight * s_weight * (3.0f - 2.0f * s_weight) * s_armW * s_armW * (3.0f - 2.0f * s_armW);
				const bool armsSampled = SampleClipIntoPose(ctx, "Animations\\Bow_Sprint.hkx", s_clock, w, &masks.upperBody, pose, numBones);
				static std::atomic_bool s_armLogged{ false };
				if (GetConfig().logDiagnostics && !s_armLogged.exchange(true)) {
					logger::info("Bow sprint carry: Bow_Sprint upper body over the carry, sampled={}", armsSampled);
				}
			}
			if (sampled && keepAim) {
				using namespace ArmMath;
				const float yaw = legTurn ? -DualMounted::BowSprintLegYaw() * s_weight * s_weight * (3.0f - 2.0f * s_weight) : 0.0f;
				const bool turned = std::abs(yaw) > 0.002f;
				const float w = s_weight * s_weight * (3.0f - 2.0f * s_weight);
				const bool curved = legTurn && ApplyBowSprintPose(pose, tl_aim.data(), numBones, sk, masks, DualMounted::BowSprintLegYaw(), w);
				if (turned && !curved) TurnSpine0(pose, numBones, sk, masks.comIdx, yaw);
				const auto keepAt = [&](std::int16_t bone, const Xf& before, float legShare) {
					Xf parentNow{};
					if (!ModelTransform(pose, numBones, sk.parents, sk.parents[bone], parentNow)) return;
					StoreQ(pose[bone].rotation, Norm(Mul(Conj(parentNow.q), Mul(Yaw(yaw * legShare), before.q))));
				};
				if (!curved) keepAt(spine, spineBefore, turned ? 0.60f : 0.0f);
				if (turned) {
					if (!curved) {
						keepAt(sp1, spine1Before, 0.27f);
						keepAt(sp2, spine2Before, 0.0f);
					}
					static std::atomic_int s_turnLogged{ 0 };
					static std::atomic<int> s_lastSide{ 0 };
					const int side = std::abs(yaw) < 0.35f ? 0 : yaw < 0.0f ? 1 : -1;
					if (GetConfig().logDiagnostics && s_lastSide.exchange(side) != side && s_turnLogged.fetch_add(1) < 40) {
						logger::info("Bow sprint legs: {:.0f} degrees {} of the aim", std::abs(yaw) * 57.3f, yaw < 0.0f ? "right" : "left");
					}
				}
			}
			if (sampled && s_under) s_under = ApplySprintFromHit(ctx, masks, tl_from.data(), pose, numBones, s_clock / ClipReplacer::FindLoadedAnimation(ctx, used)->animation->duration, want, Smooth01(s_weight), dt);
			if (!sampled && GetConfig().logDiagnostics) {
				static std::atomic_bool s_missLogged{ false };
				if (!s_missLogged.exchange(true)) logger::info("Hold sprint legs: no sprint clip loaded yet (last tried {})", used);
			}
		}

		bool ApplyCrouchedSwing(RE::hkQsTransform* pose, const RE::hkQsTransform* crouch, std::int32_t numBones, const SkeletonInfo& sk, const BoneMaskCache& masks,
			const ArmMath::Q4& swingChest, const ArmMath::Xf& swingRight, const ArmMath::Xf& swingLeft, const ArmMath::Q4* eyes, bool twoHanded, bool begins, float dt, float w, float& leanDeg)
		{
			using namespace ArmMath;
			constexpr float kDeg = kPi / 180.0f;
			RecoveryLegs legs[2];
			const std::int16_t com = masks.comIdx, pel = masks.pelvisIdx, neck = masks.neckIdx, head = masks.headIdx;
			const std::int16_t sp[3]{ masks.spineIdx[0], masks.spineIdx[1], masks.spineIdx[2] };
			const std::int16_t clav[2]{ masks.arm.lClav, masks.arm.rClav }, upper[2]{ masks.arm.lUpperArm, masks.rUpperArmIdx };
			const std::int16_t fore[2]{ masks.arm.lForearm, masks.rForearmIdx }, hand[2]{ masks.arm.lHand, masks.rHandIdx };
			for (const std::int16_t b : { com, pel, neck, head, sp[0], sp[1], sp[2], clav[0], clav[1], upper[0], upper[1], fore[0], fore[1], hand[0], hand[1] }) {
				if (b <= 0 || b >= numBones) return false;
			}
			if (w <= 0.0f || !GetRecoveryLegs(masks, numBones, legs) || !sk.parents || !sk.refPose || sk.numRef < numBones) return false;
			thread_local std::vector<RE::hkQsTransform> tl_to;
			tl_to.assign(pose, pose + numBones);
			auto* to = tl_to.data();
			for (std::int32_t i = 1; i < numBones; ++i) {
				if (i == com || i == neck || i == head || (i < std::ssize(masks.lowerBody) && masks.lowerBody[i])) to[i] = crouch[i];
			}
			const auto model = [&](const RE::hkQsTransform* from, std::int16_t bone, Xf& out) { return ModelTransform(from, numBones, sk.parents, bone, out); };
			Xf restPel{}, restSp[3]{}, restNeck{}, restHead{}, comNow{}, pelNow{}, chestCrouch{}, hip[2]{}, knee[2]{}, foot[2]{};
			if (!model(sk.refPose, pel, restPel) || !model(sk.refPose, neck, restNeck) || !model(sk.refPose, head, restHead) || !model(to, com, comNow) || !model(to, pel, pelNow) ||
				!model(crouch, sp[2], chestCrouch)) return false;
			for (int j = 0; j < 3; ++j) {
				if (!model(sk.refPose, sp[j], restSp[j])) return false;
			}
			for (int q = 0; q < 2; ++q) {
				if (!model(to, legs[q].thigh, hip[q]) || !model(to, legs[q].calf, knee[q]) || !model(to, legs[q].foot, foot[q])) return false;
			}
			const auto soft = [](float v, float most) {
				const float a = std::abs(v), k = 0.5f * most;
				return a <= k ? v : std::copysign(k + (most - k) * std::tanh((a - k) / (most - k)), v);
			};
			const auto leanTurned = [](const Q4& lean, float a) { return Norm(Mul(Mul(Yaw(a), lean), Yaw(-a))); };
			float crouchYaw = 0.0f, hipYaw = 0.0f, swingYaw = 0.0f;
			const Q4 swingTurn = Norm(Mul(swingChest, Conj(restSp[2].q)));
			const Q4 crouchLean = LeanOf(Norm(Mul(chestCrouch.q, Conj(restSp[2].q))), crouchYaw);
			const Q4 hipLean = LeanOf(Norm(Mul(pelNow.q, Conj(restPel.q))), hipYaw);
			const Q4 swingLean = LeanOf(swingTurn, swingYaw);
			static float s_turn = 0.0f;
			if (begins) s_turn = crouchYaw;
			s_turn += (soft(swingYaw, (swingYaw > 0.0f ? 32.0f : 55.0f) * kDeg) - s_turn) * (1.0f - std::exp(-dt / 0.05f));
			const float hips = std::clamp(0.75f * WrapPi(s_turn - crouchYaw), -75.0f * kDeg, 75.0f * kDeg);
			Q4 lean = Slerp(leanTurned(crouchLean, 0.5f * hips), swingLean, 0.3f);
			const float arc = 2.0f * std::acos(std::min(1.0f, std::abs(lean.w))), most = 50.0f * kDeg;
			if (arc > most) lean = Slerp(Q4{}, lean, most / arc);
			leanDeg = std::min(arc, most) / kDeg;

			const Q4 pelTo = Norm(Mul(Mul(leanTurned(hipLean, 0.5f * hips), Yaw(hipYaw + hips)), restPel.q));
			SetModelTurn(to, numBones, sk, com, Norm(Mul(Mul(pelTo, Conj(pelNow.q)), comNow.q)));
			float shortBy = 0.0f;
			for (int q = 0; q < 2; ++q) {
				const Q4 knees = Yaw(0.8f * hips);
				SetModelTurn(to, numBones, sk, legs[q].thigh, Norm(Mul(knees, hip[q].q)));
				shortBy = std::max(shortBy, SolveTwoBone(to, numBones, sk, legs[q].thigh, legs[q].calf, legs[q].foot, foot[q].t, Rot(knees, KneePole(hip[q].t, knee[q].t, foot[q].t)),
					Norm(Mul(Yaw(0.55f * hips), foot[q].q)), 0.01f));
			}
			Xf pelAfter{};
			if (!model(to, pel, pelAfter)) return false;
			const Q4 fromHips = Norm(Mul(pelAfter.q, Conj(restPel.q))), chest = Norm(Mul(lean, Yaw(s_turn)));
			for (int j = 0; j < 3; ++j) SetModelTurn(to, numBones, sk, sp[j], Norm(Mul(Slerp(fromHips, chest, static_cast<float>(j + 1) / 3.0f), restSp[j].q)));
			if (eyes) {
				Xf neckNow{};
				if (!model(to, neck, neckNow)) return false;
				const Q4 look = Norm(Mul(Yaw(soft(0.3f * s_turn, 12.0f * kDeg)), *eyes));
				SetModelTurn(to, numBones, sk, neck, Slerp(neckNow.q, Norm(Mul(Mul(look, Conj(restHead.q)), restNeck.q)), 0.5f));
				SetModelTurn(to, numBones, sk, head, look);
			}

			const Q4 missing = Norm(Mul(swingTurn, Conj(chest)));
			const float gap = 2.0f * std::acos(std::min(1.0f, std::abs(missing.w)));
			const Q4 arms = Slerp(Q4{}, missing, 0.45f * std::min(1.0f, 40.0f * kDeg / std::max(1.0e-4f, 0.45f * gap)));
			for (int q = 0; q < 2; ++q) {
				Xf c{}, u{};
				if (!model(to, clav[q], c) || !model(to, upper[q], u)) return false;
				SetModelTurn(to, numBones, sk, clav[q], Norm(Mul(Slerp(Q4{}, arms, 0.25f), c.q)));
				SetModelTurn(to, numBones, sk, upper[q], Norm(Mul(arms, u.q)));
			}
			if (twoHanded) {
				Xf r{}, u{}, f{}, h{};
				if (!model(to, hand[1], r) || !model(to, upper[0], u) || !model(to, fore[0], f) || !model(to, hand[0], h)) return false;
				const V3 at = Add(r.t, Rot(r.q, Rot(Conj(swingRight.q), Sub(swingLeft.t, swingRight.t))));
				SolveTwoBone(to, numBones, sk, upper[0], fore[0], hand[0], at, KneePole(u.t, f.t, h.t), Norm(Mul(r.q, Mul(Conj(swingRight.q), swingLeft.q))), 0.02f);
			}

			const std::int16_t changed[]{ com, legs[0].thigh, legs[0].calf, legs[0].foot, legs[1].thigh, legs[1].calf, legs[1].foot, sp[0], sp[1], sp[2], neck, head,
				clav[0], clav[1], upper[0], upper[1], fore[0], hand[0] };
			for (const std::int16_t b : changed) {
				if (!IsValidPoseTransform(to[b])) return false;
			}
			for (const std::int16_t b : changed) pose[b].rotation = SlerpQuat(pose[b].rotation, to[b].rotation, std::min(w, 1.0f));

			static float s_widest = 0.0f;
			static std::atomic_int s_logs{ 0 };
			if (begins) s_widest = 0.0f;
			if (GetConfig().logDiagnostics && w >= 1.0f && std::abs(swingYaw) > s_widest + 0.35f && s_logs.fetch_add(1) < 80) {
				s_widest = std::abs(swingYaw);
				logger::info("Crouched swing: the clip turns the chest {:.0f} deg, shown {:.0f} (crouch {:.0f}), hips {:.0f}, lean {:.0f}, arms {:.0f} of {:.0f}, foot off by {:.1f}{}", swingYaw / kDeg, s_turn / kDeg,
					crouchYaw / kDeg, (hipYaw + hips) / kDeg, leanDeg, 0.45f * gap / kDeg, gap / kDeg, shortBy, twoHanded ? ", two hands" : "");
			}
			return true;
		}

		struct SneakAttackCamera
		{
			const void* graph{};
			std::chrono::steady_clock::time_point last{};
			float height{};

			void Apply(const void* owner, std::chrono::steady_clock::time_point now, bool allowed,
				float sampled, float& z)
			{
				if (!allowed || !owner || !std::isfinite(z)) {
					graph = nullptr;
					return;
				}
				const bool active = sampled > 0.0f && std::isfinite(sampled);
				if (active) {
					graph = owner;
					last = now;
					height = sampled;
				}
				if (graph != owner || now < last || now - last > std::chrono::milliseconds(380) || (!active && z <= height)) {
					graph = nullptr;
					return;
				}
				z = std::min(z, height);
			}
		};

		void ApplySneakAttackLegs(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks,
			RE::hkQsTransform* pose, std::int32_t numBones, float& cameraHeight)
		{
			static constexpr const char* kSneakRun8[8] = {
				"Animations\\SneakRun_Forward.hkx",
				"Animations\\SneakRun_FrwrdRight.hkx",
				"Animations\\SneakRun_Right.hkx",
				"Animations\\SneakRun_BckwrdRight.hkx",
				"Animations\\SneakRun_Backward.hkx",
				"Animations\\SneakRun_BckwrdLeft.hkx",
				"Animations\\SneakRun_Left.hkx",
				"Animations\\SneakRun_FrwrdLeft.hkx",
			};
			static constexpr const char* kSneakWalk8[8] = {
				"Animations\\SneakWalk_Forward.hkx",
				"Animations\\SneakWalk_FrwrdRight.hkx",
				"Animations\\SneakWalk_Right.hkx",
				"Animations\\SneakWalk_BckwrdRight.hkx",
				"Animations\\SneakWalk_Backward.hkx",
				"Animations\\SneakWalk_BckwrdLeft.hkx",
				"Animations\\SneakWalk_Left.hkx",
				"Animations\\SneakWalk_FrwrdLeft.hkx",
			};
			static float s_weight = 0.0f, s_clock = 0.0f, s_idleClock = 0.0f, s_moveBlend = 0.0f;
			static std::uint8_t s_dir8 = 0;
			static float s_speed = 160.0f;
			static bool s_wasWant = false;
			static std::chrono::steady_clock::time_point s_last{};
			const auto now = std::chrono::steady_clock::now();
			const float dt = std::clamp(std::chrono::duration<float>(now - s_last).count(), 0.0f, 0.1f);
			const bool fresh = now - s_last < std::chrono::milliseconds(200);
			s_last = now;

			std::uint8_t dir8 = 0;
			float speed = 160.0f;
			bool moving = false;
			const bool want = req.playableRace && !req.dodgeActive && !req.isInAir && !req.isSwimming && !req.isMounted && !req.poseBusy &&
				DualMounted::GetSneakAttackMove(dir8, speed, moving) && (moving || !g_otherSneakAttack.load(std::memory_order_relaxed));
			if (req.poseBusy) s_weight = 0.0f;
			if (want && moving) {
				s_dir8 = dir8 % 8;
				s_speed = speed;
			}
			const bool rising = want && !s_wasWant;
			if (rising && s_weight <= 0.01f) {
				s_moveBlend = moving ? 1.0f : 0.0f;
			}
			s_wasWant = want;
			s_weight = std::clamp((fresh ? s_weight : 0.0f) + (want ? dt / 0.06f : -dt / 0.12f), 0.0f, 1.0f);
			if (s_weight <= 0.001f) {
				s_clock = 0.0f;
				s_idleClock = 0.0f;
				s_moveBlend = 0.0f;
				return;
			}
			if (want) {
				s_moveBlend = std::clamp(s_moveBlend + (moving ? dt : -dt) / 0.10f, 0.0f, 1.0f);
			}
			const float mw = s_moveBlend * s_moveBlend * (3.0f - 2.0f * s_moveBlend);
			const float w = s_weight * s_weight * (3.0f - 2.0f * s_weight);

			const bool useWalk = s_speed < 110.0f;
			const char* movePath = useWalk ? kSneakWalk8[s_dir8] : kSneakRun8[s_dir8];
			const auto* moveBinding = ClipReplacer::FindLoadedAnimation(ctx, movePath);
			if (!moveBinding || !moveBinding->animation || moveBinding->animation->duration < 0.05f) {
				movePath = kSneakRun8[s_dir8];
				moveBinding = ClipReplacer::FindLoadedAnimation(ctx, movePath);
			}
			if (!moveBinding || !moveBinding->animation || moveBinding->animation->duration < 0.05f) {
				movePath = kSneakRun8[0];
				moveBinding = ClipReplacer::FindLoadedAnimation(ctx, movePath);
			}
			const char* idlePath = "Animations\\Sneak1HM_Idle.hkx";
			const auto* idleBinding = ClipReplacer::FindLoadedAnimation(ctx, idlePath);
			if (!idleBinding || !idleBinding->animation || idleBinding->animation->duration < 0.05f) {
				idlePath = "Animations\\SneakMTIdle.hkx";
				idleBinding = ClipReplacer::FindLoadedAnimation(ctx, idlePath);
			}

			const bool sampleMove = mw > 0.001f && moveBinding && moveBinding->animation && moveBinding->animation->duration >= 0.05f;
			const bool sampleIdle = (mw < 0.999f || !sampleMove) && idleBinding && idleBinding->animation && idleBinding->animation->duration >= 0.05f;
			if (!sampleMove && !sampleIdle) return;

			const std::int16_t com = masks.comIdx;
			const bool hasCom = com > 0 && com < numBones && IsValidPoseTransform(pose[com]);
			const float comZBefore = hasCom ? pose[com].translation.quad.m128_f32[2] : 0.0f;
			SkeletonInfo sk{};
			const bool hasSkel = GetSkeletonInfo(ctx, numBones, sk) && sk.parents;
			const std::int16_t chestIdx = masks.spineIdx[2];
			ArmMath::Xf swingChest{};
			const bool hasChest = hasSkel && chestIdx > 0 && chestIdx < numBones && ModelTransform(pose, numBones, sk.parents, chestIdx, swingChest);
			ArmMath::Xf swingRight{}, swingLeft{};
			const bool twoHanded = (req.rightHandType == 5 || req.rightHandType == 6) && hasSkel && masks.rHandIdx > 0 && masks.rHandIdx < numBones && masks.arm.lHand > 0 &&
				masks.arm.lHand < numBones && ModelTransform(pose, numBones, sk.parents, masks.rHandIdx, swingRight) && ModelTransform(pose, numBones, sk.parents, masks.arm.lHand, swingLeft);
			auto blendBindingLower = [&](const RE::hkaAnimationBinding* b, float tSample, float bw) {
				auto* anim = b->animation.get();
				const std::int32_t nTrans = anim->numberOfTransformTracks;
				const std::int32_t nFloat = anim->numberOfFloatTracks;
				RE::hkQsTransform tmpTracks[512];
				float tmpFloats[64]{};
				if (nTrans <= 0 || nTrans > std::ssize(tmpTracks) || nFloat < 0 || nFloat > std::ssize(tmpFloats)) return;
				anim->SampleTracks(std::clamp(tSample, 0.0f, anim->duration), tmpTracks, nFloat > 0 ? tmpFloats : nullptr, nullptr);
				const auto nMap = b->transformTrackToBoneIndices.size();
				const std::int32_t limit = nMap > 0 ? std::min<std::int32_t>(nTrans, nMap) : nTrans;
				for (std::int32_t tr = 0; tr < limit; ++tr) {
					const auto boneIdx = nMap > 0 ? b->transformTrackToBoneIndices[tr] : tr;
					if (boneIdx <= 0 || boneIdx >= numBones) continue;
					if (boneIdx == masks.camera3rdIdx) {
						if (want && IsValidPoseTransform(tmpTracks[tr])) {
							const float z = tmpTracks[tr].translation.quad.m128_f32[2];
							if (z > 0.0f) cameraHeight = cameraHeight > 0.0f ? std::lerp(cameraHeight, z, mw) : z;
						}
						continue;
					}
					const bool isCom = hasCom && boneIdx == com;
					const bool isLower = boneIdx < std::ssize(masks.lowerBody) && masks.lowerBody[boneIdx] != 0;
					if (!isCom && !isLower) {
						continue;
					}
					if (!IsValidPoseTransform(tmpTracks[tr])) continue;
					for (int k = 0; k < 4; ++k) {
						pose[boneIdx].translation.quad.m128_f32[k] +=
							(tmpTracks[tr].translation.quad.m128_f32[k] - pose[boneIdx].translation.quad.m128_f32[k]) * bw;
						pose[boneIdx].scale.quad.m128_f32[k] +=
							(tmpTracks[tr].scale.quad.m128_f32[k] - pose[boneIdx].scale.quad.m128_f32[k]) * bw;
					}
					pose[boneIdx].rotation = SlerpQuat(pose[boneIdx].rotation, tmpTracks[tr].rotation, bw);
				}
			};

			if (sampleIdle && sampleMove) {
				s_idleClock = std::fmod(s_idleClock + dt, idleBinding->animation->duration);
				const float refSpeed = useWalk ? 80.0f : 210.0f;
				s_clock = std::fmod(s_clock + dt * std::clamp(s_speed / refSpeed, 0.45f, 1.4f), moveBinding->animation->duration);
				blendBindingLower(idleBinding, s_idleClock, w);
				blendBindingLower(moveBinding, s_clock, w * mw);
			} else if (sampleMove) {
				const float refSpeed = useWalk ? 80.0f : 210.0f;
				s_clock = std::fmod(s_clock + dt * std::clamp(s_speed / refSpeed, 0.45f, 1.4f), moveBinding->animation->duration);
				blendBindingLower(moveBinding, s_clock, w);
			} else {
				s_idleClock = std::fmod(s_idleClock + dt, idleBinding->animation->duration);
				blendBindingLower(idleBinding, s_idleClock, w);
			}

			float crouchLean = 0.0f;
			if (hasChest && sk.refPose && sk.numRef >= numBones && !masks.isFirstPerson) {
				static ArmMath::Q4 s_look{};
				static bool s_haveLook = false;
				thread_local std::vector<RE::hkQsTransform> tl_crouch;
				if (rising || !s_haveLook) {
					tl_crouch.assign(pose, pose + numBones);
					ArmMath::Xf idleHead{};
					s_haveLook = SampleClipIntoPose(ctx, idlePath, 0.0f, 1.0f, &masks.nonCamera1P, tl_crouch.data(), numBones) && masks.headIdx > 0 &&
						ModelTransform(tl_crouch.data(), numBones, sk.parents, masks.headIdx, idleHead);
					if (s_haveLook) s_look = idleHead.q;
				}

				tl_crouch.assign(pose, pose + numBones);
				bool have = !sampleIdle || SampleClipIntoPose(ctx, idlePath, s_idleClock, 1.0f, &masks.nonCamera1P, tl_crouch.data(), numBones);
				if (have && sampleMove) have = SampleClipIntoPose(ctx, movePath, s_clock, sampleIdle ? mw : 1.0f, &masks.nonCamera1P, tl_crouch.data(), numBones);
				if (have) {
					ApplyCrouchedSwing(pose, tl_crouch.data(), numBones, sk, masks, swingChest.q, swingRight, swingLeft, s_haveLook ? &s_look : nullptr, twoHanded, rising, dt, w, crouchLean);
				}
			}

			float clearance = 0.0f;
			float shiftZ = 0.0f;
			const std::int16_t lf = masks.arm.lFoot, rf = masks.rFootIdx;
			const std::int16_t lt = masks.lToeIdx, rt = masks.rToeIdx;
			if (hasCom && hasSkel && sk.refPose && sk.numRef >= numBones &&
				lf > 0 && lf < numBones && rf > 0 && rf < numBones) {
				using namespace ArmMath;
				Xf refL{}, refR{}, curL{}, curR{}, comParent{};
				if (ModelTransform(sk.refPose, numBones, sk.parents, lf, refL) &&
					ModelTransform(sk.refPose, numBones, sk.parents, rf, refR) &&
					ModelTransform(pose, numBones, sk.parents, lf, curL) &&
					ModelTransform(pose, numBones, sk.parents, rf, curR)) {
					clearance = std::min(curL.t.z - refL.t.z, curR.t.z - refR.t.z);
					if (lt > 0 && lt < numBones && rt > 0 && rt < numBones) {
						Xf refLT{}, refRT{}, curLT{}, curRT{};
						if (ModelTransform(sk.refPose, numBones, sk.parents, lt, refLT) &&
							ModelTransform(sk.refPose, numBones, sk.parents, rt, refRT) &&
							ModelTransform(pose, numBones, sk.parents, lt, curLT) &&
							ModelTransform(pose, numBones, sk.parents, rt, curRT)) {
							clearance = std::min(clearance, std::min(curLT.t.z - refLT.t.z, curRT.t.z - refRT.t.z));
						}
					}
					const float groundW = std::clamp(w * 1.5f, 0.0f, 1.0f);
					shiftZ = -std::clamp(clearance, -18.0f, 18.0f) * groundW;
					if (std::abs(shiftZ) > 0.02f) {
						Q4 parentQ{};
						bool parentOk = true;
						if (const std::int32_t p = sk.parents[com]; p >= 0) {
							parentOk = ModelTransform(pose, numBones, sk.parents, p, comParent);
							parentQ = comParent.q;
						}
						if (parentOk) {
							const V3 local = Rot(Conj(parentQ), V3{ 0.0f, 0.0f, shiftZ });
							auto& t = pose[com].translation.quad.m128_f32;
							t[0] += local.x;
							t[1] += local.y;
							t[2] += local.z;
						}
					}
				}
			}
			static std::atomic_int s_diagCount{ 0 };
			if (GetConfig().logDiagnostics && rising && s_diagCount.fetch_add(1) < 30) {
				const float rootZ = numBones > 0 ? pose[0].translation.quad.m128_f32[2] : 0.0f;
				const float comZAfter = hasCom ? pose[com].translation.quad.m128_f32[2] : 0.0f;
				logger::info("Sneak attack move legs: {} (moving={}, speed {:.0f}, lean {:.0f} deg, rootZ={:.1f}, comZ {:.1f}->{:.1f}, clr={:+.1f}, shift={:+.1f})",
					sampleMove ? movePath : idlePath, moving, s_speed, crouchLean, rootZ, comZBefore, comZAfter, clearance, shiftZ);
			}
		}

		void ApplySwimTilt(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			using namespace ArmMath;
			static float s_pitch = 0.0f;
			static std::chrono::steady_clock::time_point s_last{};
			const auto now = std::chrono::steady_clock::now();
			const float dt = std::clamp(std::chrono::duration<float>(now - s_last).count(), 0.0f, 0.1f);
			s_last = now;
			const auto& cfg = GetConfig();
			const bool own = req.swimLook && !GetExternalMods().hasSvimex && cfg.swimTiltDegrees > 0.1f;
			const float target = own ? static_cast<float>(Water::SwimVerticalInput()) * cfg.swimTiltDegrees * (3.14159265f / 180.0f) : 0.0f;
			s_pitch += (target - s_pitch) * (1.0f - std::exp(-dt / 0.12f));
			if (std::abs(s_pitch) < 0.001f) return;
			const std::int16_t spine = masks.spineIdx[0];
			SkeletonInfo sk{};
			if (spine <= 0 || spine >= numBones || !GetSkeletonInfo(ctx, numBones, sk) || !sk.parents) return;
			const std::int32_t com = sk.parents[spine];
			if (com < 0 || com >= numBones || !IsValidPoseTransform(pose[com])) return;
			Q4 parentQ{ 0.0f, 0.0f, 0.0f, 1.0f };
			if (const std::int32_t root = sk.parents[com]; root >= 0) {
				Xf rx{};
				if (!ModelTransform(pose, numBones, sk.parents, root, rx)) return;
				parentQ = rx.q;
			}

			const Q4 tilt = AxisAngle({ 1.0f, 0.0f, 0.0f }, s_pitch);
			const Q4 local = LoadQ(pose[com].rotation);
			StoreQ(pose[com].rotation, Norm(Mul(Mul(Conj(parentQ), Mul(tilt, parentQ)), local)));
			static int s_lastDir = 0;
			const int dir = target > 0.0f ? 1 : target < 0.0f ? -1 : 0;
			if (dir != s_lastDir && cfg.logDiagnostics) {
				static int s_logged = 0;
				if (s_logged++ < 20) logger::info("Swim tilt: {} ({:.0f} deg)", dir > 0 ? "up" : dir < 0 ? "down" : "level", target * (180.0f / 3.14159265f));
			}
			s_lastDir = dir;
		}

		void SteadyHoldSprintTorso(const RE::hkbContext& ctx, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones, float amount)
		{
			using namespace ArmMath;
			static Q4 s_mean{ 0.0f, 0.0f, 0.0f, 1.0f };
			static float s_weight = 0.0f;
			static std::chrono::steady_clock::time_point s_last{};
			const auto now = std::chrono::steady_clock::now();
			const float dt = std::clamp(std::chrono::duration<float>(now - s_last).count(), 0.0f, 0.1f);
			const bool fresh = now - s_last < std::chrono::milliseconds(200);
			s_last = now;
			const bool want = amount > 0.001f && DualMounted::HoldGait() >= 2;
			const float before = fresh ? s_weight : 0.0f;

			s_weight = std::clamp(before + (want ? dt : -dt) / 0.25f, 0.0f, 1.0f);
			const std::int16_t spine = masks.spineIdx[0];
			SkeletonInfo sk{};
			if (s_weight <= 0.0f || spine <= 0 || spine >= numBones || !GetSkeletonInfo(ctx, numBones, sk) || !sk.parents) return;
			const std::int32_t hips = sk.parents[spine];
			Xf hx{};
			if (hips < 0 || !IsValidPoseTransform(pose[spine]) || !ModelTransform(pose, numBones, sk.parents, hips, hx)) return;
			if (before <= 0.0f) {
				s_mean = hx.q;
			} else {
				s_mean = Slerp(s_mean, hx.q, std::clamp(dt / 1.5f, 0.0f, 1.0f));
			}

			const Q4 local = LoadQ(pose[spine].rotation);
			const Q4 steady = Norm(Mul(Mul(Conj(hx.q), s_mean), local));
			StoreQ(pose[spine].rotation, Slerp(local, steady, std::clamp(amount, 0.0f, 1.0f) * s_weight));
		}

		bool ArmRigValid(const ArmRig& rig, const SkeletonInfo& sk, std::int32_t numBones)
		{
			auto ok = [&](std::int16_t b) { return b >= 0 && b < numBones; };
			if (!ok(rig.lClav) || !ok(rig.rClav) || !ok(rig.lUpperArm) || !ok(rig.lForearm) || !ok(rig.lHand)) return false;

			return sk.parents[rig.lUpperArm] == rig.lClav && sk.parents[rig.lForearm] == rig.lUpperArm &&
				sk.parents[rig.lHand] == rig.lForearm;
		}

		bool SampleBindingToBonePose(const RE::hkaAnimationBinding& binding, float time, const SkeletonInfo& sk,
			std::int32_t numBones, std::vector<RE::hkQsTransform>& out)
		{
			auto* anim = binding.animation.get();
			if (!anim || numBones <= 0) return false;
			const std::int32_t nTrans = anim->numberOfTransformTracks;
			const std::int32_t nFloat = anim->numberOfFloatTracks;
			if (nTrans <= 0 || nTrans > 512 || nFloat < 0 || nFloat > 64) return false;

			thread_local std::vector<RE::hkQsTransform> tl_tracks(512);
			thread_local std::array<float, 64> tl_floats{};
			const float t = std::clamp(time, 0.0f, std::max(0.0f, anim->duration));
			anim->SampleTracks(t, tl_tracks.data(), nFloat > 0 ? tl_floats.data() : nullptr, nullptr);

			out.resize(static_cast<std::size_t>(numBones));
			for (std::int32_t i = 0; i < numBones; ++i) {
				if (sk.refPose && i < sk.numRef) {
					out[i] = sk.refPose[i];
				} else {
					out[i].translation = RE::hkVector4(0.0f, 0.0f, 0.0f, 0.0f);
					out[i].rotation.vec = RE::hkVector4(0.0f, 0.0f, 0.0f, 1.0f);
					out[i].scale = RE::hkVector4(1.0f, 1.0f, 1.0f, 1.0f);
				}
			}
			const auto nMap = binding.transformTrackToBoneIndices.size();
			const std::int32_t limit = nMap > 0 ? std::min<std::int32_t>(nTrans, nMap) : nTrans;
			for (std::int32_t tr = 0; tr < limit; ++tr) {
				const std::int32_t bone = nMap > 0 ? binding.transformTrackToBoneIndices[tr] : tr;
				if (bone >= 0 && bone < numBones) out[bone] = tl_tracks[tr];
			}
			return true;
		}

		bool ShoulderFrame(const RE::hkQsTransform* pose, std::int32_t numBones, const std::int16_t* parents,
			const ArmRig& rig, float& yaw, ArmMath::Q4* upperArmYawFree)
		{
			using namespace ArmMath;
			Xf l{}, r{};
			if (!ModelTransform(pose, numBones, parents, rig.lClav, l) || !ModelTransform(pose, numBones, parents, rig.rClav, r)) return false;
			yaw = std::atan2(r.t.y - l.t.y, r.t.x - l.t.x);
			if (!std::isfinite(yaw)) return false;
			if (upperArmYawFree) {
				Xf ua{};
				if (!ModelTransform(pose, numBones, parents, rig.lUpperArm, ua)) return false;
				*upperArmYawFree = Norm(Mul(Yaw(-yaw), ua.q));
			}
			return true;
		}

		float SolvePalmTwist(const ArmMath::Q4& forearmModel, const ArmMath::V3& axisLocal, const ArmMath::Q4& handLocal)
		{
			using namespace ArmMath;
			constexpr float kAzWeight = 0.4f;
			constexpr float kDeg = 180.0f / kPi;
			const V3 m = Rot(handLocal, { 0.0f, -1.0f, 0.0f });
			const V3 par = Scale(axisLocal, Dot(axisLocal, m));
			const V3 perp = Sub(m, par);
			const V3 crs = Cross(axisLocal, perp);
			const V3 cM = Rot(forearmModel, par);
			const V3 cP = Rot(forearmModel, perp);
			const V3 cC = Rot(forearmModel, crs);
			auto cost = [&](float th) {
				const float c = std::cos(th), s = std::sin(th);
				const V3 n = Add(cM, Add(Scale(cP, c), Scale(cC, s)));
				const float el = std::asin(std::clamp(n.z, -1.0f, 1.0f)) * kDeg;
				const float h = std::sqrt(n.x * n.x + n.y * n.y);
				const float az = h > 1e-6f ? std::acos(std::clamp(n.x / h, -1.0f, 1.0f)) * kDeg : 90.0f;
				return std::abs(el) + kAzWeight * az;
			};
			float bestTh = 0.0f;
			float best = cost(0.0f);
			for (int k = -180; k < 180; k += 4) {
				const float th = static_cast<float>(k) / kDeg;
				const float c = cost(th);
				if (c < best) {
					best = c;
					bestTh = th;
				}
			}
			for (const float step : { 2.0f, 1.0f, 0.5f, 0.25f, 0.1f }) {
				for (const float d : { -step, step }) {
					const float th = bestTh + d / kDeg;
					const float c = cost(th);
					if (c < best) {
						best = c;
						bestTh = th;
					}
				}
			}
			return bestTh;
		}

		constexpr std::int32_t kArmSamples = 48;
		constexpr float kPalmFollow = 0.5f;
		constexpr float kPalmSmoothSeconds = 2.0f / 30.0f;

		struct ArmClipAnalysis
		{
			float duration{ 0.0f };
			std::int32_t numTracks{ 0 };
			float footOnset{ 0.0f };
			ArmMath::Q4 clavMean{};
			bool hasPalm{ false };
			std::array<float, kArmSamples> palmTwist{};
		};

		std::shared_mutex g_armAnalysisMutex;
		std::unordered_map<const RE::hkaAnimation*, std::shared_ptr<const ArmClipAnalysis>> g_armAnalysis;

		std::shared_ptr<const ArmClipAnalysis> GetArmAnalysis(const RE::hkaAnimationBinding& binding, const SkeletonInfo& sk,
			const ArmRig& rig, std::int32_t numBones, bool wantPalm)
		{
			using namespace ArmMath;
			const auto* anim = binding.animation.get();
			if (!anim || !(anim->duration > 0.05f) || !std::isfinite(anim->duration)) return nullptr;
			{
				std::shared_lock lk(g_armAnalysisMutex);
				if (auto it = g_armAnalysis.find(anim); it != g_armAnalysis.end() && it->second->duration == anim->duration &&
					it->second->numTracks == anim->numberOfTransformTracks && (it->second->hasPalm || !wantPalm)) {
					return it->second;
				}
			}

			auto res = std::make_shared<ArmClipAnalysis>();
			res->duration = anim->duration;
			res->numTracks = anim->numberOfTransformTracks;
			res->hasPalm = wantPalm;

			thread_local std::vector<RE::hkQsTransform> tl_pose;
			std::array<float, kArmSamples> footZ{};
			std::array<float, kArmSamples> twist{};
			bool footOk = rig.lFoot >= 0 && rig.lFoot < numBones;
			Q4 clavAcc{ 0.0f, 0.0f, 0.0f, 0.0f };
			Q4 clavFirst{};
			const float T = anim->duration;
			for (std::int32_t k = 0; k < kArmSamples; ++k) {
				if (!SampleBindingToBonePose(binding, T * static_cast<float>(k) / kArmSamples, sk, numBones, tl_pose)) return nullptr;
				const auto* p = tl_pose.data();
				if (footOk) {
					Xf foot{};
					footOk = ModelTransform(p, numBones, sk.parents, rig.lFoot, foot);
					footZ[k] = foot.t.z;
				}
				Q4 c = LoadQ(p[rig.lClav].rotation);
				if (k == 0) clavFirst = c;
				if (QDot(c, clavFirst) < 0.0f) c = { -c.x, -c.y, -c.z, -c.w };
				clavAcc = { clavAcc.x + c.x, clavAcc.y + c.y, clavAcc.z + c.z, clavAcc.w + c.w };
				if (wantPalm) {
					float yaw = 0.0f;
					Q4 uaFree{};
					if (!ShoulderFrame(p, numBones, sk.parents, rig, yaw, &uaFree)) return nullptr;
					const Q4 forearm = Norm(Mul(uaFree, LoadQ(p[rig.lForearm].rotation)));
					twist[k] = SolvePalmTwist(forearm, Unit(LoadV(p[rig.lHand].translation)), LoadQ(p[rig.lHand].rotation));
				}
			}
			res->clavMean = Norm(clavAcc);

			if (footOk) {
				const auto [lo, hi] = std::minmax_element(footZ.begin(), footZ.end());
				const float thr = *lo + 0.15f * (*hi - *lo);
				if (*hi - *lo > 1e-3f) {
					for (std::int32_t k = 0; k < kArmSamples; ++k) {
						const float prev = footZ[(k + kArmSamples - 1) % kArmSamples];
						const float cur = footZ[k];
						if (cur <= thr && thr < prev) {
							const float u = (prev - thr) / (prev - cur);
							const float idx = std::fmod(static_cast<float>(k - 1) + u + kArmSamples, static_cast<float>(kArmSamples));
							res->footOnset = idx * T / kArmSamples;
							break;
						}
					}
				}
			}

			if (wantPalm) {
				std::array<float, kArmSamples> unwrapped{};
				unwrapped[0] = twist[0];
				for (std::int32_t k = 1; k < kArmSamples; ++k) {
					unwrapped[k] = unwrapped[k - 1] + WrapPi(twist[k] - unwrapped[k - 1]);
				}
				const std::int32_t radius = std::clamp(
					static_cast<std::int32_t>(std::lround(kPalmSmoothSeconds / (T / kArmSamples))), 1, 8);
				std::array<float, kArmSamples> smoothed{};
				float mean = 0.0f;
				for (std::int32_t k = 0; k < kArmSamples; ++k) {
					float acc = 0.0f;
					for (std::int32_t d = -radius; d <= radius; ++d) {
						const float v = unwrapped[(k + d + kArmSamples * 2) % kArmSamples];
						acc += unwrapped[k] + WrapPi(v - unwrapped[k]);
					}
					smoothed[k] = acc / static_cast<float>(2 * radius + 1);
					mean += smoothed[k];
				}
				mean /= static_cast<float>(kArmSamples);
				for (std::int32_t k = 0; k < kArmSamples; ++k) {
					res->palmTwist[k] = mean + kPalmFollow * (smoothed[k] - mean);
				}
			}

			std::unique_lock lk(g_armAnalysisMutex);
			if (g_armAnalysis.size() > 256) g_armAnalysis.clear();
			g_armAnalysis[anim] = res;
			return res;
		}

		float SamplePalmTwist(const ArmClipAnalysis& a, float time)
		{
			const float u = std::clamp(time / a.duration, 0.0f, 1.0f) * static_cast<float>(kArmSamples);
			std::int32_t i = static_cast<std::int32_t>(u);
			const float f = u - static_cast<float>(i);
			i %= kArmSamples;
			const std::int32_t j = (i + 1) % kArmSamples;
			return a.palmTwist[i] + ArmMath::WrapPi(a.palmTwist[j] - a.palmTwist[i]) * f;
		}

		struct MoveClip
		{
			std::string name, path;
			int right{ -100 }, left{ -100 };
			std::chrono::steady_clock::time_point at{};
		};
		std::mutex g_moveClipMutex;
		std::array<std::array<MoveClip, 8>, 2> g_moveClips;
		std::array<std::atomic<const RE::hkbClipGenerator*>, 2> g_moveClipPlaying{};
		std::array<std::atomic<float>, 2> g_moveClipPhase{};
		std::array<std::atomic<std::int64_t>, 2> g_moveClipPhaseAt{};
		std::atomic<float> g_runCoverPhase{ 0.0f }, g_runCoverDown[2]{};
		std::atomic<std::int64_t> g_runCoverAt{ 0 };
		std::atomic_bool g_runCoverInStep{ true };

		int MoveClipWay(std::string_view lower, int& gait)
		{
			const auto slash = lower.find_last_of("\\/");
			std::string_view base = slash == std::string_view::npos ? lower : lower.substr(slash + 1);
			if (!base.ends_with(".hkx")) return -1;
			base.remove_suffix(4);
			const auto cut = base.find('_');
			if (cut == std::string_view::npos || base.starts_with("bow") || base.starts_with("sneak") || base.starts_with("crossbow")) return -1;
			std::string_view way = base.substr(cut + 1);
			if (way.starts_with("run")) gait = 1;
			else if (way.starts_with("walk")) gait = 0;
			else return -1;
			way.remove_prefix(gait == 1 ? 3 : 4);
			static constexpr std::pair<std::string_view, int> kWays[]{ { "forward", 0 }, { "forwardright", 1 }, { "right", 2 }, { "straferight", 2 },
				{ "backwardright", 3 }, { "backward", 4 }, { "backwardleft", 5 }, { "left", 6 }, { "strafeleft", 6 }, { "forwardleft", 7 } };
			for (const auto& [key, dir] : kWays) {
				if (way == key) return dir;
			}
			return -1;
		}

		void NoteMoveClip(const RE::hkbClipGenerator* clip, const RE::hkbContext& ctx, const std::string& lower, RE::FormID id)
		{
			int gait = 0;
			const int way = MoveClipWay(lower, gait);
			if (way < 0 || ClipReplacer::IsFirstPersonProject(ctx)) return;
			g_moveClipPlaying[gait].store(clip);

			ActorPoseRequest now{};
			if (DualMounted::IsHoldingAttack() || !TryGetSnapshot(id, now) || !now.isWeaponDrawn || now.isSwimming || now.isMounted) return;
			std::string path = ClipReplacer::GetBoundAnimationName(ctx, clip->animationBindingIndex);
			if (path.empty()) path = clip->animationName.c_str();
			std::string low = path;
			std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			int boundGait = 0;
			if (MoveClipWay(low, boundGait) < 0 || boundGait != gait) return;
			const auto at = std::chrono::steady_clock::now();
			std::lock_guard lk(g_moveClipMutex);
			auto& known = g_moveClips[gait][way];

			if (lower.find("mt_") != std::string::npos && !known.name.empty() && known.name.find("mt_") == std::string::npos && at - known.at < std::chrono::milliseconds(100)) return;
			known = { lower, std::move(path), now.rightHandType, now.leftHandType, at };
		}

		bool GetMoveClip(const RE::hkbContext& ctx, const ActorPoseRequest& req, int gait, int way, MoveClip& out)
		{
			{
				std::lock_guard lk(g_moveClipMutex);
				const auto& known = g_moveClips[gait][way];
				if (!known.path.empty() && known.right == req.rightHandType && known.left == req.leftHandType) out = known;
			}
			const auto usable = [&](const std::string& path) {
				const auto* b = path.empty() ? nullptr : ClipReplacer::FindLoadedAnimation(ctx, path);
				return b && b->animation && b->animation->duration > 0.3f && b->animation->duration < 3.0f;
			};
			if (usable(out.path)) return true;

			static constexpr const char* kWayNames[8]{ "forward", "forwardright", "right", "backwardright", "backward", "backwardleft", "left", "forwardleft" };
			const bool two = req.rightHandType == 5 || req.rightHandType == 6, one = req.rightHandType >= 1 || (req.leftHandType >= 1 && req.leftHandType <= 4);
			for (const char* set : { two ? "2hm_" : one ? "1hm_" : "h2h_", "mt_", "male\\mt_", "1hm_" }) {
				out = {};
				out.name = std::string("animations\\") + set + (gait == 1 ? "run" : "walk") + kWayNames[way] + ".hkx";
				out.path = out.name;
				if (usable(out.path)) return true;
			}
			return false;
		}

		struct MoveStride
		{
			static constexpr int kPhases = 32;
			std::string path;
			float length{ 0.0f }, speed{ 0.0f }, down[2]{ 0.05f, 0.58f };
			ArmMath::V3 foot[2][kPhases]{};
		};

		bool FindMoveStride(const RE::hkbContext& ctx, const std::string& path, const BoneMaskCache& masks, const SkeletonInfo& sk, std::int32_t numBones, MoveStride& out)
		{
			using namespace ArmMath;
			static std::vector<MoveStride> s_known;
			for (const auto& k : s_known) {
				if (k.path == path) {
					out = k;
					return true;
				}
			}
			const auto* b = ClipReplacer::FindLoadedAnimation(ctx, path);
			const std::int16_t foot[2]{ masks.arm.lFoot, masks.rFootIdx };
			if (!b || !b->animation || b->animation->duration < 0.3f || foot[0] <= 0 || foot[1] <= 0 || foot[0] >= numBones || foot[1] >= numBones) return false;
			constexpr int n = MoveStride::kPhases;
			MoveStride s{};
			s.path = path;
			s.length = b->animation->duration;
			std::vector<RE::hkQsTransform> pose;
			for (int i = 0; i < n; ++i) {
				pose.assign(sk.refPose, sk.refPose + numBones);
				if (!SampleClipIntoPose(ctx, path, s.length * static_cast<float>(i) / n, 1.0f, &masks.nonCamera1P, pose.data(), numBones)) return false;
				for (int q = 0; q < 2; ++q) {
					Xf x{};
					if (!ModelTransform(pose.data(), numBones, sk.parents, foot[q], x)) return false;
					s.foot[q][i] = x.t;
				}
			}
			std::vector<float> speeds;
			for (int q = 0; q < 2; ++q) {
				float low = 1.0e6f;
				for (const auto& p : s.foot[q]) low = std::min(low, p.z);
				const auto down = [&](int i) { return s.foot[q][(i + n) % n].z <= low + 2.5f; };
				int longest = 0;
				for (int i = 0; i < n; ++i) {
					if (down(i)) {
						const auto &a = s.foot[q][(i + n - 1) % n], &c = s.foot[q][(i + 1) % n];
						speeds.push_back(std::hypot(c.x - a.x, c.y - a.y) * n / (2.0f * s.length));
					}
					if (!down(i) || down(i - 1)) continue;
					int len = 0;
					while (len < n && down(i + len)) ++len;
					if (len > longest) {
						longest = len;
						s.down[q] = static_cast<float>(i) / n;
					}
				}
			}
			if (speeds.empty()) return false;
			std::nth_element(speeds.begin(), speeds.begin() + speeds.size() / 2, speeds.end());
			s.speed = std::max(20.0f, speeds[speeds.size() / 2]);
			if (GetConfig().logDiagnostics) logger::info("Run after a power attack: {} ({:.2f} s, {:.0f} u/s of its own, left foot down at {:.2f}, right at {:.2f})", path, s.length, s.speed, s.down[0], s.down[1]);
			if (s_known.size() > 40) s_known.clear();
			s_known.push_back(s);
			out = s;
			return true;
		}

		float MatchMoveStride(const MoveStride& s, const ArmMath::V3 (&at)[2], const ArmMath::V3 (&speed)[2], float& off)
		{
			using namespace ArmMath;
			constexpr int n = MoveStride::kPhases;
			const float step = 2.0f * s.length / static_cast<float>(n);
			float best = 1.0e9f;
			int phase = 0;
			for (int i = 0; i < n; ++i) {
				float cost = 0.0f;
				for (int q = 0; q < 2; ++q) {
					const V3 d = Sub(s.foot[q][i], at[q]);
					const V3 v = Sub(Scale(Sub(s.foot[q][(i + 1) % n], s.foot[q][(i + n - 1) % n]), 1.0f / step), speed[q]);
					cost += d.x * d.x + d.y * d.y + d.z * d.z + (v.x * v.x + v.y * v.y + v.z * v.z) * 0.0025f;
				}
				if (cost < best) {
					best = cost;
					phase = i;
				}
			}
			off = std::sqrt(best);
			return static_cast<float>(phase) / static_cast<float>(n);
		}

		struct FirstSteps
		{
			bool on{ false }, first{ false }, up[2]{};
			ArmMath::V3 held[2]{}, off[2]{}, last[2]{};
			float flown[2]{}, flight[2]{};
			float phase{ 0.0f }, k{ 1.0f }, age{ 0.0f }, slid{ 0.0f }, shortBy{ 0.0f };
			float leaveK{ 0.0f }, leaveW{ 0.0f };
		};

		bool StrideFootDown(const MoveStride& s, int q, int i)
		{
			float low = 1.0e6f;
			for (const auto& p : s.foot[q]) low = std::min(low, p.z);
			return s.foot[q][i % MoveStride::kPhases].z <= low + 2.5f;
		}

		int StridePhase(float phase) { return std::clamp(static_cast<int>(phase * MoveStride::kPhases), 0, MoveStride::kPhases - 1); }

		float BeginFirstSteps(FirstSteps& s, const MoveStride& stride, const ArmMath::V3 (&at)[2], float angle)
		{
			using namespace ArmMath;
			const V3 way{ std::sin(angle), std::cos(angle), 0.0f };
			int best[2]{ -1, -1 };
			float gap[2]{ 1.0e6f, 1.0e6f };
			for (int q = 0; q < 2; ++q) {
				for (int i = 0; i < MoveStride::kPhases; ++i) {
					if (!StrideFootDown(stride, q, i)) continue;
					const float g = std::abs(Dot(Sub(stride.foot[q][i], at[q]), way));
					if (g < gap[q]) {
						gap[q] = g;
						best[q] = i;
					}
				}
			}
			int stand = Dot(at[0], way) > Dot(at[1], way) ? 0 : 1;
			if (gap[stand] > 15.0f && gap[1 - stand] < gap[stand]) stand = 1 - stand;
			s = {};
			s.on = s.first = true;
			for (int q = 0; q < 2; ++q) s.held[q] = at[q];
			static std::atomic_int s_logs{ 0 };
			if (GetConfig().logDiagnostics && s_logs.fetch_add(1) < 40) logger::info("First steps after both weapons: the {} foot stands, {:.0f} units off the stride's; the other goes first", stand == 0 ? "left" : "right", gap[stand]);
			return static_cast<float>(std::max(0, best[stand])) / MoveStride::kPhases;
		}

		void ApplyFirstSteps(FirstSteps& s, const MoveStride& stride, float phase, float speed, float angle, float dt, float w, bool want, const RE::hkQsTransform* run, RE::hkQsTransform* pose,
			std::int32_t numBones, const SkeletonInfo& sk, const BoneMaskCache& masks)
		{
			using namespace ArmMath;
			if (!s.on) return;
			RecoveryLegs legs[2];
			Xf to[2]{};
			if (!GetRecoveryLegs(masks, numBones, legs) || !ModelTransform(run, numBones, sk.parents, legs[0].foot, to[0]) || !ModelTransform(run, numBones, sk.parents, legs[1].foot, to[1])) {
				s.on = false;
				return;
			}
			const V3 way{ std::sin(angle), std::cos(angle), 0.0f };
			float step = s.first ? 0.0f : std::fmod(phase - s.phase + 1.0f, 1.0f);
			if (step > 0.5f) step = 0.0f;
			s.phase = phase;
			if (want) {
				s.k = std::min(1.0f, s.k + dt / 0.10f);
				s.leaveW = 0.0f;
			} else {
				if (s.leaveW <= 0.0f) {
					s.leaveK = s.k;
					s.leaveW = std::max(w, 0.001f);
				}
				s.k = std::max(0.0f, std::min(s.k - dt / 0.20f, s.leaveK * std::min(1.0f, w / s.leaveW)));
			}
			bool done = w >= 1.0f;
			V3 shown[2]{};
			for (int q = 0; q < 2; ++q) {
				if (s.first) s.off[q] = Sub(s.held[q], to[q].t);
				if (!s.up[q]) {
					if (const int now = StridePhase(phase); StrideFootDown(stride, q, now)) {
						if (!s.first) {
							s.held[q] = Sub(s.held[q], Scale(way, speed * dt));
							s.off[q].x = s.held[q].x - to[q].t.x;
							s.off[q].y = s.held[q].y - to[q].t.y;
						}
						done = false;
					} else {
						int n = 0;
						while (n < MoveStride::kPhases && !StrideFootDown(stride, q, now + n)) ++n;
						s.up[q] = true;
						s.flight[q] = std::max(0.1f, static_cast<float>(n) / MoveStride::kPhases);
					}
				}
				float left = 1.0f;
				if (s.up[q]) {
					s.flown[q] += step;
					left = 1.0f - Smooth01(s.flown[q] / (0.95f * s.flight[q]));
					if (left > 0.0f) done = false;
				}
				Xf hip{}, knee{}, foot{};
				if (!ModelTransform(pose, numBones, sk.parents, legs[q].thigh, hip) || !ModelTransform(pose, numBones, sk.parents, legs[q].calf, knee) || !ModelTransform(pose, numBones, sk.parents, legs[q].foot, foot)) {
					s.on = false;
					return;
				}
				const float k = Smooth01(s.k);
				V3 goal = Add(to[q].t, { s.off[q].x * left, s.off[q].y * left, s.off[q].z * std::min(left, 1.0f - w) });
				goal = Add(foot.t, Scale(Sub(goal, foot.t), k));
				s.shortBy = std::max(s.shortBy, SolveTwoBone(pose, numBones, sk, legs[q].thigh, legs[q].calf, legs[q].foot, goal, KneePole(hip.t, knee.t, foot.t), Slerp(foot.q, to[q].q, w * k), 0.01f));
				if (Xf x{}; ModelTransform(pose, numBones, sk.parents, legs[q].foot, x)) shown[q] = x.t;
			}
			if (!s.first) {
				const int q = shown[0].z < shown[1].z ? 0 : 1;
				const V3 moved = Add(Sub(shown[q], s.last[q]), Scale(way, speed * dt));
				s.slid += std::hypot(moved.x, moved.y);
			}
			for (int q = 0; q < 2; ++q) s.last[q] = shown[q];
			s.first = false;
			s.age += dt;
			if (!done && (want || s.k > 0.0f)) return;
			s.on = false;
			static std::atomic_int s_logs{ 0 };
			if (GetConfig().logDiagnostics && s_logs.fetch_add(1) < 40) {
				logger::info("First steps after both weapons: {} after {:.2f} s at {:.0f} u/s, the lower foot slid {:.0f} units in all, a leg was {:.1f} short at most", done ? "in the stride" : "given up", s.age, speed, s.slid, s.shortBy);
			}
		}

		struct SprintFromHit
		{
			MoveStride stride;
			FirstSteps steps;
			float legs{ 0.0f }, torso{ 0.0f }, age{ 0.0f };
		};
		SprintFromHit g_sprintFromHit;

		void BeginSprintFromHit(const RE::hkbContext& ctx, const std::string& path, const BoneMaskCache& masks, std::int32_t numBones, const ArmMath::V3 (&at)[2], float& phase)
		{
			auto& s = g_sprintFromHit;
			s = {};
			SkeletonInfo sk{};
			if (GetSkeletonInfo(ctx, numBones, sk) && sk.parents && sk.refPose && sk.numRef >= numBones && FindMoveStride(ctx, path, masks, sk, numBones, s.stride)) phase = BeginFirstSteps(s.steps, s.stride, at, 0.0f);
		}

		bool ApplySprintFromHit(const RE::hkbContext& ctx, const BoneMaskCache& masks, const RE::hkQsTransform* from, RE::hkQsTransform* pose, std::int32_t numBones, float phase, bool want, float weight, float dt)
		{
			auto& s = g_sprintFromHit;
			if (want) {
				s.legs = std::min(1.0f, s.legs + dt / 0.32f);
				s.age += dt;
				if (s.age > 0.12f) s.torso = std::min(1.0f, s.torso + dt / 0.40f);
			}
			const float body = Smooth01(s.legs), torso = body * Smooth01(s.torso), arms = torso * Smooth01(s.torso);
			thread_local std::vector<RE::hkQsTransform> tl_run;
			tl_run.assign(pose, pose + numBones);
			for (std::int32_t i = 1; i < numBones && i < std::ssize(masks.nonCamera1P); ++i) {
				if (!masks.nonCamera1P[i] || !IsValidPoseTransform(from[i]) || !IsValidPoseTransform(tl_run[i])) continue;
				const bool legs = i == masks.comIdx || (i < std::ssize(masks.lowerBody) && masks.lowerBody[i]);
				const float w = legs ? body : i < std::ssize(masks.bodyNoArms) && masks.bodyNoArms[i] ? torso : arms;
				pose[i].rotation = SlerpQuat(from[i].rotation, tl_run[i].rotation, w);
				for (int k = 0; k < 3; ++k) pose[i].translation.quad.m128_f32[k] = std::lerp(from[i].translation.quad.m128_f32[k], tl_run[i].translation.quad.m128_f32[k], w);
			}
			SkeletonInfo sk{};
			float vx = 0.0f, vy = 0.0f;
			if (s.steps.on && GetSkeletonInfo(ctx, numBones, sk) && sk.parents) {
				ApplyFirstSteps(s.steps, s.stride, phase, DualMounted::LastGroundVelocity(vx, vy), 0.0f, dt, want ? body : body * weight, want, tl_run.data(), pose, numBones, sk, masks);
			}
			return !want || s.steps.on || s.legs < 1.0f || s.torso < 1.0f;
		}

		void ApplyCalmArm(const RE::hkbContext& ctx, const RE::hkaAnimationBinding* tgtBinding, float localTime, std::string_view clipLower,
			const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones);

		void ApplyRunAfterSwing(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			using namespace ArmMath;
			struct Shown
			{
				MoveClip clip;
				MoveStride stride;
				int gait{ 0 }, way{ 0 };
			};
			static Shown s_run{}, s_old{};
			static float s_w = 0.0f, s_arms = 0.0f, s_phase = 0.0f, s_rate = 1.0f, s_swap = 1.0f, s_in = 0.32f;
			static bool s_wanted = false, s_known = false;

			static bool s_under = false;
			static float s_age = 0.0f, s_torso = 0.0f;
			static FirstSteps s_steps{};
			static V3 s_at[2]{}, s_speed[2]{};
			static std::chrono::steady_clock::time_point s_last{};
			static std::string s_trace;
			static float s_traceT = 0.0f, s_traceNext = 0.0f;
			static int s_traces = 0;
			if (masks.isFirstPerson) return;
			const auto now = std::chrono::steady_clock::now();
			const float dt = std::clamp(std::chrono::duration<float>(now - s_last).count(), 0.0f, 0.1f);
			const auto endTrace = [&] {
				if (s_trace.empty()) return;
				logger::info("Run after a power attack: stride shown/the game's, every 0.05 s from the pose-in (hands {} / {}):{}", req.rightHandType, req.leftHandType, s_trace);
				s_trace.clear();
			};
			if (now - s_last > std::chrono::milliseconds(200)) {
				s_w = 0.0f;
				s_wanted = s_known = false;
				g_runCoverInStep.store(true);
				endTrace();
			}
			s_last = now;
			int gait = 0, way = 0;
			const bool able = !req.isInAir && !req.poseBusy && !req.isSwimming && !req.isMounted && !req.dodgeActive && req.playableRace;
			bool want = DualMounted::RunAfterSwing(gait, way) && able;
			if (!want && s_w <= 0.0f) {
				g_runCoverInStep.store(true);
				endTrace();
			}
			if (!want && s_w <= 0.0f && !(req.isAttacking && able)) {
				s_wanted = s_known = false;
				return;
			}
			SkeletonInfo sk{};
			const std::int16_t foot[2]{ masks.arm.lFoot, masks.rFootIdx };
			if (!GetSkeletonInfo(ctx, numBones, sk) || !sk.parents || !sk.refPose || sk.numRef < numBones || foot[0] <= 0 || foot[1] <= 0 || foot[0] >= numBones || foot[1] >= numBones) return;
			if (s_w < 0.3f) {
				Xf x[2]{};
				if (ModelTransform(pose, numBones, sk.parents, foot[0], x[0]) && ModelTransform(pose, numBones, sk.parents, foot[1], x[1])) {
					for (int q = 0; q < 2; ++q) {
						if (s_known && dt > 0.001f) s_speed[q] = Add(s_speed[q], Scale(Sub(Scale(Sub(x[q].t, s_at[q]), 1.0f / dt), s_speed[q]), 1.0f - std::exp(-dt / 0.03f)));
						else if (!s_known) s_speed[q] = {};
						s_at[q] = x[q].t;
					}
					s_known = true;
				}
			}
			if (want && (!s_wanted || gait != s_run.gait || way != s_run.way)) {
				Shown next{};
				next.gait = gait;
				next.way = way;
				if (GetMoveClip(ctx, req, gait, way, next.clip) && FindMoveStride(ctx, next.clip.path, masks, sk, numBones, next.stride)) {
					const bool fresh = !s_wanted && s_w < (s_under ? 0.01f : 0.3f);
					if (fresh) {
						s_under = DualMounted::IsRunUnderSwing();
						s_age = s_torso = 0.0f;
						float off = 60.0f;
						s_phase = s_known ? MatchMoveStride(next.stride, s_at, s_speed, off) : 0.0f;
						s_in = std::lerp(0.32f, 0.44f, std::clamp((off - 25.0f) / 25.0f, 0.0f, 1.0f));
						s_steps.on = false;
						if (s_under && s_known) {
							s_phase = BeginFirstSteps(s_steps, next.stride, s_at, static_cast<float>(way) * kPi / 4.0f);
							s_in = 0.32f;
						}
						s_w = s_arms = 0.0f;
						s_swap = 1.0f;
						s_rate = 1.0f;
						endTrace();
						s_traceT = s_traceNext = 0.0f;
						++s_traces;
					} else {
						s_old = s_run;
						s_swap = 0.0f;
					}
					s_run = std::move(next);
					s_wanted = true;
					static std::atomic_int s_logs{ 0 };
					if (GetConfig().logDiagnostics && s_logs.fetch_add(1) < 60) {
						logger::info("Run after a power attack: {} {}{} at {:.2f} of the stride over {:.2f} s (left foot {:.0f} {:.0f} {:.0f}, right {:.0f} {:.0f} {:.0f})", s_run.clip.path, fresh ? "comes in" : "takes over", s_under ? " legs first" : "", s_phase, fresh ? s_in : 0.18f,
							s_at[0].x, s_at[0].y, s_at[0].z, s_at[1].x, s_at[1].y, s_at[1].z);
					}
				} else if (!s_wanted) {
					want = false;
					static std::atomic_int s_logs{ 0 };
					if (GetConfig().logDiagnostics && s_logs.fetch_add(1) < 20) logger::info("Run after a power attack: no clip for gait {} way {} (hands {} / {}): {} not loaded", gait, way, req.rightHandType, req.leftHandType, next.clip.path);
				}
			}
			if (!want) s_wanted = false;

			s_w = std::clamp(s_w + (want ? dt / s_in : -dt / (req.isInAir ? 0.10f : req.isAttacking && !DualMounted::IsRunUnderSwing() ? 0.12f : 0.25f)), 0.0f, 1.0f);
			if (want) {
				s_arms = std::min(1.0f, s_arms + dt / 0.40f);
				s_age += dt;
				if (s_age > 0.12f) s_torso = std::min(1.0f, s_torso + dt / 0.40f);
			}
			if (s_w <= 0.0f || s_run.stride.length <= 0.0f) return;
			float vx = 0.0f, vy = 0.0f;
			const float speed = DualMounted::LastGroundVelocity(vx, vy), rate = std::clamp(speed / s_run.stride.speed, 0.6f, 1.8f);
			s_rate += (rate - s_rate) * (1.0f - std::exp(-dt / 0.08f));
			if (s_steps.on) s_rate = std::clamp(speed / s_run.stride.speed, 0.1f, 1.8f);
			const float own = dt * s_rate / s_run.stride.length;
			const bool twoWeapons = TwoWeapons(req);
			bool inStep = true;
			float gamePhase = -1.0f;
			s_phase = std::fmod(s_phase + own, 1.0f);
			if (!req.isAttacking) {
				for (const int g : { s_run.gait, 1 - s_run.gait }) {
					if (g != s_run.gait && twoWeapons) break;
					const auto at = std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(g_moveClipPhaseAt[g].load()));
					if (now - at > std::chrono::milliseconds(60)) continue;
					gamePhase = g_moveClipPhase[g].load();
					const float off = std::fmod(gamePhase - s_phase + 1.5f, 1.0f) - 0.5f;
					float pull = off * std::min(1.0f, dt / 0.12f);
					if (twoWeapons) {
						pull = std::clamp(pull, -0.35f * own, 0.35f * own);
						inStep = std::abs(off) < 0.12f;
					}
					s_phase = std::fmod(s_phase + pull + 1.0f, 1.0f);
					break;
				}
			}
			g_runCoverInStep.store(inStep);
			if (GetConfig().logDiagnostics && s_traces <= 40) {
				s_traceT += dt;
				if (s_traceT >= s_traceNext) {
					s_traceNext += 0.05f;
					s_trace += gamePhase >= 0.0f ? std::format(" {:.2f}/{:.2f}", s_phase, gamePhase) : std::format(" {:.2f}/-", s_phase);
				}
			}
			g_runCoverPhase.store(s_phase);
			for (int q = 0; q < 2; ++q) g_runCoverDown[q].store(s_run.stride.down[q]);
			g_runCoverAt.store(now.time_since_epoch().count());
			thread_local std::vector<RE::hkQsTransform> tl_run, tl_old;
			const auto sample = [&](const Shown& shown, std::vector<RE::hkQsTransform>& to) {
				to.assign(pose, pose + numBones);
				const float t = s_phase * shown.stride.length;
				if (!SampleClipIntoPose(ctx, shown.clip.path, t, 1.0f, &masks.nonCamera1P, to.data(), numBones)) return false;
				if (req.calmArmWeight > 0.001f && !PackOrder::Foreign(shown.clip.path)) ApplyCalmArm(ctx, ClipReplacer::FindLoadedAnimation(ctx, shown.clip.path), t, shown.clip.name, req, masks, to.data(), numBones);
				return true;
			};
			if (!sample(s_run, tl_run)) return;
			s_swap = std::min(1.0f, s_swap + dt / 0.18f);
			const bool two = s_swap < 1.0f && sample(s_old, tl_old);
			const float body = Smooth01(s_w), torso = s_under ? body * Smooth01(s_torso) : body, arms = s_under ? torso * Smooth01(s_torso) : body * Smooth01(s_arms), swap = Smooth01(s_swap);
			const auto mix = [](RE::hkQsTransform& to, const RE::hkQsTransform& from, float w) {
				to.rotation = SlerpQuat(to.rotation, from.rotation, w);
				for (int k = 0; k < 3; ++k) {
					auto& v = to.translation.quad.m128_f32[k];
					v = std::lerp(v, from.translation.quad.m128_f32[k], w);
				}
			};
			for (std::int32_t i = 1; i < numBones && i < std::ssize(masks.nonCamera1P); ++i) {
				if (!masks.nonCamera1P[i] || !IsValidPoseTransform(tl_run[i]) || !IsValidPoseTransform(pose[i])) continue;
				if (two && IsValidPoseTransform(tl_old[i])) mix(tl_run[i], tl_old[i], 1.0f - swap);
				const bool legs = i == masks.comIdx || (i < std::ssize(masks.lowerBody) && masks.lowerBody[i]);
				mix(pose[i], tl_run[i], legs ? body : i < std::ssize(masks.bodyNoArms) && masks.bodyNoArms[i] ? torso : arms);
			}
			ApplyFirstSteps(s_steps, s_run.stride, s_phase, speed, static_cast<float>(s_run.way) * kPi / 4.0f, dt, body, want, tl_run.data(), pose, numBones, sk, masks);
		}

		struct BashClipNow
		{
			std::atomic<const RE::hkbClipGenerator*> clip{ nullptr };
			std::atomic<float> time{ 0.0f }, length{ 0.0f };
			std::atomic<std::int64_t> at{ 0 };
			std::atomic_bool power{ false };
			std::atomic_bool charge{ false };
			std::atomic_bool windUp{ false };
		};
		BashClipNow g_bashNow[2];
		std::atomic<std::int64_t> g_bashBegan[2]{};
		std::atomic<std::int64_t> g_bashAsked{ 0 };
		std::atomic<std::int64_t> g_bashPressed{ 0 };
		std::atomic<std::int64_t> g_bashOver{ 0 };
		std::atomic<std::uint32_t> g_bashNowStarts{ 0 };
		struct BowMoveClips
		{
			std::mutex lock;
			std::string path[2][2][8];
			std::atomic<const RE::hkbClipGenerator*> playing[2]{};
			std::atomic<float> phase[2]{};
			std::atomic<std::int64_t> phaseAt[2]{};
		};
		BowMoveClips g_bowMove;
		std::atomic<float> g_bashStridePhase{ 0.0f };
		std::atomic<float> g_bashStrideDown[2][2]{};
		std::atomic<std::int64_t> g_bashStrideAt{ 0 };

		int BowMoveClipWay(std::string_view lower, int& kind, int& gait)
		{
			const auto slash = lower.find_last_of("\\/");
			const std::string_view base = slash == std::string_view::npos ? lower : lower.substr(slash + 1);
			if (base.starts_with("bow_")) kind = 0;
			else if (base.starts_with("crossbow_")) kind = 1;
			else return -1;
			return MoveClipWay(std::string("1hm") + std::string(base.substr(base.find('_'))), gait);
		}

		void NoteBashAndBowClips(const RE::hkbClipGenerator* clip, const RE::hkbContext& ctx, const std::string& lower)
		{
			const bool first = ClipReplacer::IsFirstPersonProject(ctx);
			if (IsBashClip(lower)) {
				auto& b = g_bashNow[first ? 1 : 0];
				b.clip.store(clip);
				b.time.store(0.0f);
				b.length.store(0.0f);
				b.power.store(lower.find("power") != std::string::npos);
				b.charge.store(lower.find("blockbashsprint") != std::string::npos);
				b.windUp.store(lower.find("intro") != std::string::npos);
				b.at.store(std::chrono::steady_clock::now().time_since_epoch().count());
				g_bashBegan[first ? 1 : 0].store(b.at.load());
				if (!first) g_bashNowStarts.fetch_add(1);
				return;
			}
			int kind = 0, gait = 0;
			const int way = first ? -1 : BowMoveClipWay(lower, kind, gait);
			if (way < 0) return;
			g_bowMove.playing[gait].store(clip);
			std::string path = ClipReplacer::GetBoundAnimationName(ctx, clip->animationBindingIndex);
			if (path.empty()) path = clip->animationName.c_str();
			ClipReplacer::KeepLoaded(ctx, path);
			std::lock_guard lk(g_bowMove.lock);
			g_bowMove.path[kind][gait][way] = std::move(path);
		}

		void KeepBashTime(RE::hkbClipGenerator* clip)
		{
			if (!clip) return;
			for (auto& b : g_bashNow) {
				if (clip != b.clip.load(std::memory_order_relaxed)) continue;
				const float was = b.time.load(), now = clip->localTime;
				if (b.length.load() <= 0.0f || was - now < 0.05f || !GetConfig().enabled) return;
				const auto view = &b - g_bashNow;

				const auto began = g_bashBegan[view].load();
				if (g_bashAsked.load() > began || (g_bashPressed.load() > began && g_bashOver.load() > began)) {
					g_bashBegan[view].store(std::chrono::steady_clock::now().time_since_epoch().count());
					b.time.store(now);
					if (view == 0) g_bashNowStarts.fetch_add(1);
					return;
				}
				clip->localTime = was;
				static std::atomic_int s_logs{ 0 };
				if (GetConfig().logDiagnostics && s_logs.fetch_add(1) < 60) logger::info("Parry: the bash clip was put back from {:.2f} to {:.2f} s by a blend, goes on where it was ({})", was, now, &b == &g_bashNow[0] ? "third person" : "first person");
				return;
			}
		}

		void TrackBashAndBowClips(const RE::hkbClipGenerator* clip)
		{
			if (!clip) return;
			const auto length = [&] {
				const auto* bound = clip->binding ? clip->binding : (clip->animationControl ? clip->animationControl->binding : nullptr);
				return bound && bound->animation ? bound->animation->duration : 0.0f;
			};
			const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
			for (auto& b : g_bashNow) {
				if (clip != b.clip.load(std::memory_order_relaxed)) continue;
				b.time.store(clip->localTime);
				b.length.store(length() - clip->cropEndAmountLocalTime);
				b.at.store(now);
			}
			for (int gait = 0; gait < 2; ++gait) {
				if (clip != g_bowMove.playing[gait].load(std::memory_order_relaxed)) continue;
				const float len = length();
				if (len < 0.3f) continue;
				const float phase = std::fmod(std::max(0.0f, clip->localTime) / len, 1.0f);
				if (g_bowMove.phase[gait].exchange(phase) == phase) continue;
				g_bowMove.phaseAt[gait].store(now);
			}
		}

		void ForgetBashAndBowClips(const RE::hkbClipGenerator* clip)
		{
			for (auto& b : g_bashNow) {
				if (clip == b.clip.load(std::memory_order_relaxed)) b.clip.store(nullptr);
			}
			for (auto& p : g_bowMove.playing) {
				if (clip == p.load(std::memory_order_relaxed)) p.store(nullptr);
			}
		}

		bool GameMovePhase(int gait, bool ranged, int ms, float& phase)
		{
			const auto& at = ranged ? g_bowMove.phaseAt[gait] : g_moveClipPhaseAt[gait];
			if (at.load() == 0 || SinceStamp(at) > std::chrono::milliseconds(ms)) return false;
			phase = ranged ? g_bowMove.phase[gait].load() : g_moveClipPhase[gait].load();
			return true;
		}

		bool GetBashMoveClip(const RE::hkbContext& ctx, const ActorPoseRequest& req, int gait, int way, MoveClip& out)
		{
			const int kind = req.rightHandType == 7 ? 0 : req.rightHandType == 9 ? 1 : -1;
			if (kind < 0) return GetMoveClip(ctx, req, gait, way, out);
			const auto usable = [&](const std::string& path) {
				const auto* b = path.empty() ? nullptr : ClipReplacer::FindLoadedAnimation(ctx, path);
				return b && b->animation && b->animation->duration > 0.3f && b->animation->duration < 3.0f;
			};
			static constexpr const char* kWays[8]{ "Forward", "ForwardRight", "Right", "BackwardRight", "Backward", "BackwardLeft", "Left", "ForwardLeft" };
			out = {};
			{
				std::lock_guard lk(g_bowMove.lock);
				out.path = g_bowMove.path[kind][gait][way];
			}
			if (!usable(out.path)) out.path = std::string(kind == 1 ? "Animations\\DLC01\\CrossBow_" : "Animations\\Bow_") + (gait == 1 ? "Run" : "Walk") + kWays[way] + ".hkx";
			out.name = out.path;
			std::transform(out.name.begin(), out.name.end(), out.name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return usable(out.path);
		}

		void ApplyBashStride(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			using namespace ArmMath;
			struct Way
			{
				MoveClip clip[2];
				MoveStride stride[2];
				bool has[2]{};
				int way{ -1 };
			};
			static Way s_now{}, s_old{};
			static float s_w = 0.0f, s_in = 0.16f, s_torso = 0.0f, s_arms = 0.0f, s_phase = 0.0f, s_run = 0.0f, s_swap = 1.0f, s_rate = 0.0f;
			static bool s_wanted = false;
			static std::uint32_t s_token = 0;
			static std::chrono::steady_clock::time_point s_last{}, s_landAt{};
			if (masks.isFirstPerson) return;
			const auto now = std::chrono::steady_clock::now();
			const float dt = std::clamp(std::chrono::duration<float>(now - s_last).count(), 0.0f, 0.1f);
			if (now - s_last > std::chrono::milliseconds(200)) {
				s_w = 0.0f;
				s_wanted = false;
			}
			s_last = now;
			if (std::exchange(s_token, req.softLandToken) != req.softLandToken) s_landAt = now;
			int way = 0;
			bool whole = false;
			const bool able = !req.isInAir && !req.isSwimming && !req.isMounted && !req.dodgeActive && req.playableRace;
			bool want = DualMounted::MoveAfterBash(way, whole) && able;
			g_bashLegs = 0.0f;
			if (!want && s_w <= 0.0f) {
				s_wanted = false;
				return;
			}
			const bool ranged = req.rightHandType == 7 || req.rightHandType == 9;
			SkeletonInfo sk{};
			const std::int16_t foot[2]{ masks.arm.lFoot, masks.rFootIdx }, chest = masks.spineIdx[2];
			if (!GetSkeletonInfo(ctx, numBones, sk) || !sk.parents || !sk.refPose || sk.numRef < numBones || foot[0] <= 0 || foot[1] <= 0 || foot[0] >= numBones || foot[1] >= numBones ||
				chest <= 0 || chest >= numBones || masks.comIdx <= 0) return;
			float vx = 0.0f, vy = 0.0f;
			const float speed = DualMounted::LastGroundVelocity(vx, vy);

			const auto walkSpeed = [](const Way& w) { return w.way == 0 || w.way == 1 || w.way == 7 ? 85.0f : w.way == 2 || w.way == 6 ? 80.0f : 70.0f; };
			const auto runShare = [&](const Way& w) {
				if (!w.has[0] || !w.has[1]) return w.has[1] ? 1.0f : 0.0f;
				const float walk = walkSpeed(w) * 1.15f, run = std::max(walk + 30.0f, w.stride[1].speed * 0.62f);
				return Smooth01((speed - walk) / (run - walk));
			};
			if (want && (!s_wanted || way != s_now.way)) {
				Way next{};
				next.way = way;
				for (int g = 0; g < 2; ++g) next.has[g] = GetBashMoveClip(ctx, req, g, way, next.clip[g]) && FindMoveStride(ctx, next.clip[g].path, masks, sk, numBones, next.stride[g]);
				if (next.has[0] || next.has[1]) {
					const bool fresh = !s_wanted && s_w < 0.3f;
					const bool landed = now - s_landAt < std::chrono::milliseconds(80);
					const char* from = "";
					if (fresh) {
						s_run = runShare(next);
						const int g = s_run > 0.5f ? 1 : 0;
						float at = 0.0f, off = 0.0f;
						if (GameMovePhase(g, ranged, 150, at)) {
							s_phase = Phase01(at - next.stride[g].down[0]);
							s_in = 0.12f;
							from = "on the game's stride";
						} else if (GameMovePhase(1 - g, ranged, 150, at) && next.has[1 - g]) {
							s_phase = Phase01(at - next.stride[1 - g].down[0]);
							s_in = 0.14f;
							from = "on the stride of the other gait";
						} else {
							Xf x[2]{};
							if (!ModelTransform(pose, numBones, sk.parents, foot[0], x[0]) || !ModelTransform(pose, numBones, sk.parents, foot[1], x[1])) return;
							const V3 where[2]{ x[0].t, x[1].t }, still[2]{};
							s_phase = Phase01(MatchMoveStride(next.stride[g], where, still, off) - next.stride[g].down[0]);
							s_in = std::lerp(0.18f, 0.30f, std::clamp((off - 25.0f) / 25.0f, 0.0f, 1.0f));
							from = "where his feet are";
						}
						s_w = landed ? 1.0f : 0.0f;
						s_torso = s_arms = 0.0f;
						s_swap = 1.0f;
						s_rate = 0.0f;
					} else {
						s_old = s_now;
						s_swap = 0.0f;
					}
					s_now = std::move(next);
					s_wanted = true;
					static int s_logs = 0;
					if (GetConfig().logDiagnostics && s_logs++ < 80) {
						logger::info("Bash on the move: legs {} way {} at {:.2f} of the stride{} ({}{}; run share {:.2f}, {:.0f} u/s; {} / {})", fresh ? "come in," : "turn,", way, s_phase, landed && fresh ? ", landed" : "", from,
							fresh ? std::format(", over {:.2f} s", s_in) : "", s_run, speed, s_now.has[0] ? s_now.clip[0].path : "no walk", s_now.has[1] ? s_now.clip[1].path : "no run");
					}
				} else if (!s_wanted) {
					want = false;
					static int s_logs = 0;
					if (GetConfig().logDiagnostics && s_logs++ < 20) logger::info("Bash on the move: no walk or run for way {} (hands {} / {})", way, req.rightHandType, req.leftHandType);
				}
			}
			if (!want) s_wanted = false;
			const bool sprint = DualMounted::HoldGait() >= 2, bashing = BashRuns();
			const float out = req.isInAir || req.dodgeActive ? 0.10f : req.isAttacking && !bashing && !sprint ? 0.12f : 0.25f;
			s_w = std::clamp(s_w + (want ? dt / s_in : -dt / out), 0.0f, 1.0f);
			if (s_w <= 0.0f || (!s_now.has[0] && !s_now.has[1])) return;
			if (want) {
				s_torso = std::clamp(s_torso + (whole ? dt / 0.30f : -dt / 0.15f), 0.0f, 1.0f);
				s_arms = std::clamp(s_arms + (whole ? dt / 0.38f : -dt / 0.15f), 0.0f, 1.0f);
			}

			s_run += (runShare(s_now) - s_run) * (1.0f - std::exp(-dt / 0.06f));
			const auto length = [&](int g) { return (g == 0 ? std::max(walkSpeed(s_now), s_now.stride[0].speed) : s_now.stride[1].speed) * s_now.stride[g].length; };
			const float stride = !s_now.has[1] ? length(0) : !s_now.has[0] ? length(1) : std::lerp(length(0), length(1), s_run);
			s_rate = std::clamp(speed / std::max(20.0f, stride), 0.0f, 2.6f);
			s_phase = Phase01(s_phase + dt * s_rate);
			const auto pull = [&](float to, float time) { s_phase = Phase01(s_phase + PhaseGap(to - s_phase) * std::min(1.0f, dt / time)); };
			float at = 0.0f;
			if (sprint && SinceStamp(g_holdSprintPhaseAt) < std::chrono::milliseconds(60)) {
				pull(g_holdSprintPhase.load() - 0.0556f, 0.06f);
			} else if (!bashing) {
				for (const int g : { s_run > 0.5f ? 1 : 0, s_run > 0.5f ? 0 : 1 }) {
					if (!s_now.has[g] || !GameMovePhase(g, ranged, 60, at)) continue;
					pull(at - s_now.stride[g].down[0], 0.12f);
					break;
				}
			}
			g_bashStridePhase.store(s_phase);
			for (int g = 0; g < 2; ++g) {
				const auto& from = s_now.stride[s_now.has[g] ? g : 1 - g];
				for (int q = 0; q < 2; ++q) g_bashStrideDown[g][q].store(from.down[q]);
			}
			if (want) g_bashStrideAt.store(now.time_since_epoch().count());

			thread_local std::vector<std::uint8_t> tl_mask;
			tl_mask = masks.lowerBody;
			if (masks.comIdx < std::ssize(tl_mask)) tl_mask[masks.comIdx] = 1;
			const auto lay = [&](const Way& w, float run, const std::vector<std::uint8_t>& mask, std::vector<RE::hkQsTransform>& to) {
				bool ok = false;
				for (int g = 0; g < 2; ++g) {
					const float part = !ok ? 1.0f : run;
					if (!w.has[g] || (g == 0 && w.has[1] && run >= 0.999f) || part <= 0.001f) continue;
					const float t = Phase01(s_phase + w.stride[g].down[0]) * w.stride[g].length;
					ok = SampleClipIntoPose(ctx, w.clip[g].path, t, part, &mask, to.data(), numBones) || ok;
				}
				return ok;
			};
			const auto mix = [](RE::hkQsTransform& to, const RE::hkQsTransform& from, float w) {
				to.rotation = SlerpQuat(to.rotation, from.rotation, w);
				for (int k = 0; k < 3; ++k) {
					auto& v = to.translation.quad.m128_f32[k];
					v = std::lerp(v, from.translation.quad.m128_f32[k], w);
				}
			};
			Xf chestWas{};
			if (!ModelTransform(pose, numBones, sk.parents, chest, chestWas)) return;
			s_swap = std::min(1.0f, s_swap + dt / 0.18f);
			const float swap = Smooth01(s_swap);
			thread_local std::vector<RE::hkQsTransform> tl_to, tl_old, tl_all;
			tl_to.assign(pose, pose + numBones);
			if (!lay(s_now, s_run, tl_mask, tl_to)) return;
			const bool turning = s_swap < 1.0f && s_old.way >= 0;
			if (turning) {
				tl_old.assign(pose, pose + numBones);
				if (lay(s_old, runShare(s_old), tl_mask, tl_old)) {
					for (std::int32_t i = 1; i < numBones && i < std::ssize(tl_mask); ++i) {
						if (tl_mask[i] && IsValidPoseTransform(tl_to[i]) && IsValidPoseTransform(tl_old[i])) mix(tl_to[i], tl_old[i], 1.0f - swap);
					}
				}
			}
			if (!CurveToChest(tl_to.data(), numBones, sk, masks, chestWas.q, 1.0f, "Bash stride spine")) return;
			if (s_arms > 0.0f || s_torso > 0.0f) {
				tl_all.assign(pose, pose + numBones);
				if (lay(s_now, s_run, masks.nonCamera1P, tl_all)) {
					const int g = s_run > 0.5f && s_now.has[1] ? 1 : s_now.has[0] ? 0 : 1;
					if (req.calmArmWeight > 0.001f && !PackOrder::Foreign(s_now.clip[g].path)) ApplyCalmArm(ctx, ClipReplacer::FindLoadedAnimation(ctx, s_now.clip[g].path), Phase01(s_phase + s_now.stride[g].down[0]) * s_now.stride[g].length, s_now.clip[g].name, req, masks, tl_all.data(), numBones);
					const float torso = Smooth01(s_torso), arms = Smooth01(s_arms);
					for (std::int32_t i = 1; i < numBones && i < std::ssize(masks.nonCamera1P); ++i) {
						if (!masks.nonCamera1P[i] || !IsValidPoseTransform(tl_all[i]) || !IsValidPoseTransform(tl_to[i])) continue;
						mix(tl_to[i], tl_all[i], i < std::ssize(masks.bodyNoArms) && masks.bodyNoArms[i] ? torso : arms);
					}
				}
			}
			const float w = Smooth01(s_w);
			g_bashLegs = w;
			for (std::int32_t i = 1; i < numBones && i < std::ssize(masks.nonCamera1P); ++i) {
				if (masks.nonCamera1P[i] && IsValidPoseTransform(pose[i]) && IsValidPoseTransform(tl_to[i])) mix(pose[i], tl_to[i], w);
			}

			struct Trace
			{
				std::string text;
				float t{ 0.0f }, next{ 0.0f }, slip{ 0.0f }, slipFor{ 0.0f };
				V3 at[2]{};
				bool have{ false };
			};
			static Trace s_trace{};
			static int s_traces = 0;
			if (!GetConfig().logDiagnostics || s_traces >= 60) return;
			Xf x[2]{};
			if (!ModelTransform(pose, numBones, sk.parents, foot[0], x[0]) || !ModelTransform(pose, numBones, sk.parents, foot[1], x[1])) return;
			if (s_trace.have && dt > 0.001f && w > 0.9f) {
				const int q = x[0].t.z < x[1].t.z ? 0 : 1;
				const float ground = std::hypot(x[q].t.x - s_trace.at[q].x, x[q].t.y - s_trace.at[q].y) / dt;
				s_trace.slip += std::abs(ground - speed) * dt;
				s_trace.slipFor += dt;
			}
			s_trace.at[0] = x[0].t;
			s_trace.at[1] = x[1].t;
			s_trace.have = true;
			s_trace.t += dt;
			if (s_trace.t >= s_trace.next && s_trace.text.size() < 900) {
				s_trace.next += 0.1f;
				s_trace.text += std::format(" {:.1f}:{:.2f}/{:.2f},{:.0f},{:.0f}/{:.0f},{:.0f}/{:.0f}", s_trace.t, s_w, s_phase, speed, x[0].t.y, x[0].t.z, x[1].t.y, x[1].t.z);
			}
			if (!want && s_w - dt / out <= 0.0f) {
				++s_traces;
				logger::info("Bash on the move: the legs are the game's again after {:.2f} s, the lower foot slid at {:.0f} u/s on average | s:share/stride,speed,left ahead/up,right ahead/up{}", s_trace.t,
					s_trace.slip / std::max(0.01f, s_trace.slipFor), s_trace.text);
				s_trace = {};
			}
		}

		std::atomic<float> g_dualLegsPhase{ 0.0f };
		std::atomic<std::int64_t> g_dualLegsRunAt{ 0 };
		std::atomic_bool g_dualLegsInStep{ true };

		bool GetDualClip(const RE::hkbContext& ctx, const ActorPoseRequest& req, int gait, int way, bool sideStep, MoveClip& out)
		{
			if (sideStep) {
				for (const char* set : { "1hm_", "mt_", "male\\mt_" }) {
					const std::string path = std::string("animations\\") + set + (way == 2 ? "runstraferight.hkx" : "runstrafeleft.hkx");
					const auto* b = ClipReplacer::FindLoadedAnimation(ctx, path);
					if (!b || !b->animation || b->animation->duration < 0.3f || b->animation->duration > 3.0f) continue;
					out = {};
					out.name = out.path = path;
					return true;
				}
			}
			return GetMoveClip(ctx, req, gait, way, out);
		}

		void ApplyDualAttackLegs(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			using namespace ArmMath;
			constexpr float kDeg = kPi / 180.0f;
			struct Shown
			{
				MoveClip clip;
				MoveStride stride;
				V3 mean[2]{};
				float low[2]{};
				int gait{ 0 }, way{ 0 };
				bool side{ false };
			};
			struct Foot
			{
				V3 at{}, pole{};
				Q4 turn{};
			};
			struct Legs
			{
				std::vector<RE::hkQsTransform> body;
				Foot foot[2]{};
				float rate{ 1.0f };
			};

			static Shown s_now{}, s_old{};
			static std::vector<RE::hkQsTransform> s_last, s_from;
			static bool s_on = false, s_frozen = false;
			static float s_w = 0.0f, s_in = 0.26f, s_spine = 0.0f, s_run = 0.0f, s_phase = 0.0f, s_swap = 1.0f, s_swapLen = 0.18f, s_hips = 0.0f, s_worst = 0.0f;
			static int s_first = 0, s_warm = 0, s_hands = 0;
			static std::chrono::steady_clock::time_point s_time{};
			static std::atomic_int s_logs{ 0 };
			if (masks.isFirstPerson) return;
			const auto now = std::chrono::steady_clock::now();
			const float dt = std::clamp(std::chrono::duration<float>(now - s_time).count(), 0.0f, 0.1f);
			if (now - s_time > std::chrono::milliseconds(200)) {
				s_on = false;
				s_w = 0.0f;
				s_last.clear();
			}
			s_time = now;
			const bool armed = TwoWeapons(req) && req.isWeaponDrawn;
			if (!GetConfig().dualAttackMove || !req.playableRace || (!armed && !(s_on && s_w > 0.0f))) {
				g_dualLegsInStep.store(true);
				s_on = false;
				s_w = 0.0f;
				s_last.clear();
				s_warm = 0;
				return;
			}

			if (const int hands = req.rightHandType * 16 + req.leftHandType; std::exchange(s_hands, hands) != hands) s_warm = 0;
			if (armed && s_warm < 36) {
				MoveClip unused{};
				const int i = s_warm++ % 18;
				GetDualClip(ctx, req, i < 16 ? i / 8 : 1, i < 16 ? i % 8 : i == 16 ? 2 : 6, i >= 16, unused);
			}
			struct KeepLast
			{
				const RE::hkQsTransform* pose;
				std::int32_t n;
				~KeepLast() { s_last.assign(pose, pose + n); }
			} keepLast{ pose, numBones };

			DualMounted::DualStep step{};
			const bool able = !req.isInAir && !req.poseBusy && !req.isSwimming && !req.isMounted && !req.dodgeActive;
			const bool want = DualMounted::DualAttackStep(step) && able && armed;
			if (!want && !s_on) {
				g_dualLegsInStep.store(true);
				return;
			}
			SkeletonInfo sk{};
			RecoveryLegs legs[2];
			const std::int16_t com = masks.comIdx, pel = masks.pelvisIdx;
			const std::int16_t sp[3]{ masks.spineIdx[0], masks.spineIdx[1], masks.spineIdx[2] };
			if (!GetSkeletonInfo(ctx, numBones, sk) || !sk.parents || !sk.refPose || sk.numRef < numBones || !GetRecoveryLegs(masks, numBones, legs) || std::ssize(masks.lowerBody) < numBones ||
				std::ssize(masks.nonCamera1P) < numBones) return;
			for (const std::int16_t b : { com, pel, sp[0], sp[1], sp[2] }) {
				if (b <= 0 || b >= numBones || sk.parents[b] < 0) return;
			}
			const auto model = [&](const RE::hkQsTransform* from, std::int16_t bone, Xf& out) { return ModelTransform(from, numBones, sk.parents, bone, out); };
			const auto isLower = [&](std::int32_t i) { return i == com || masks.lowerBody[i] != 0; };
			const auto mix = [](RE::hkQsTransform& to, const RE::hkQsTransform& from, float w) {
				to.rotation = SlerpQuat(to.rotation, from.rotation, w);
				for (int k = 0; k < 3; ++k) {
					auto& v = to.translation.quad.m128_f32[k];
					v = std::lerp(v, from.translation.quad.m128_f32[k], w);
				}
			};
			const auto lerp3 = [](const V3& a, const V3& b, float w) { return Add(a, Scale(Sub(b, a), w)); };
			const auto rest = [&](std::int16_t bone) {
				Xf x{};
				model(sk.refPose, bone, x);
				return x.q;
			};
			const Q4 restPel = rest(pel), restSp[3]{ rest(sp[0]), rest(sp[1]), rest(sp[2]) };
			const auto wayOf = [](float angle) { return (static_cast<int>(std::lround(angle / (kPi / 4.0f))) % 8 + 8) % 8; };
			const auto restOf = [](const Shown& s, float angle) { return std::clamp(WrapPi(angle - static_cast<float>(s.way) * kPi / 4.0f), -kPi / 4.0f, kPi / 4.0f); };
			const auto load = [&](int gait, int way, bool side, Shown& out) {
				out = {};
				out.gait = gait;
				out.way = way;
				out.side = side;
				if (!GetDualClip(ctx, req, gait, way, side, out.clip) || !FindMoveStride(ctx, out.clip.path, masks, sk, numBones, out.stride)) return false;
				for (int q = 0; q < 2; ++q) {
					out.low[q] = 1.0e6f;
					for (const auto& p : out.stride.foot[q]) {
						out.mean[q] = Add(out.mean[q], Scale(p, 1.0f / MoveStride::kPhases));
						out.low[q] = std::min(out.low[q], p.z);
					}
				}
				return true;
			};

			const auto sideAt = [&](int gait, int way, float speed) { return gait == 1 && (way == 2 || way == 6) && speed < (s_on && s_now.side ? 245.0f : 205.0f); };
			const float pace = step.swing ? std::min(step.speed, step.full) : step.speed;

			if (want && !s_on) {
				Shown next{};
				const int way = wayOf(step.angle);
				if (!load(step.gait, way, sideAt(step.gait, way, pace), next)) {
					if (GetConfig().logDiagnostics && s_logs.fetch_add(1) < 120) logger::info("Dual attack legs: no clip for gait {} way {} yet ({})", step.gait, way, next.clip.path);
					return;
				}
				s_now = std::move(next);

				const auto playedAt = std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(g_moveClipPhaseAt[step.gait].load()));
				float off = 0.0f;
				Shown game{};
				const bool before = std::ssize(s_last) == numBones;
				bool inStep = before && step.speed > 60.0f && now - playedAt < std::chrono::milliseconds(120) && load(step.gait, way, false, game);
				if (inStep) {
					const float phase = g_moveClipPhase[step.gait].load();
					for (int q = 0; q < 2; ++q) {
						Xf x{};
						const V3 at = game.stride.foot[q][static_cast<int>(phase * MoveStride::kPhases) % MoveStride::kPhases];
						if (!model(s_last.data(), legs[q].foot, x)) return;
						off = std::max(off, Len(Sub(Rot(Yaw(restOf(game, step.angle)), x.t), at)));
					}
					inStep = off < 12.0f + 500.0f * std::min(dt, 0.04f);
					s_phase = std::fmod(phase - game.stride.down[0] + 1.0f, 1.0f);
				}
				s_frozen = !inStep && before && step.speed > 60.0f;
				if (!inStep) {
					V3 at[2]{}, still[2]{};
					for (int q = 0; q < 2; ++q) {
						Xf x{};
						if (!model(s_frozen ? s_last.data() : pose, legs[q].foot, x)) return;
						at[q] = Rot(Yaw(restOf(s_now, step.angle)), x.t);
					}
					s_phase = std::fmod(MatchMoveStride(s_now.stride, at, still, off) - s_now.stride.down[0] + 1.0f, 1.0f);
				}
				if (s_frozen) s_from = s_last;
				s_on = true;
				s_spine = s_run = s_worst = 0.0f;
				s_w = inStep ? 1.0f : 0.0f;
				s_swap = 1.0f;
				if (inStep && game.clip.path != s_now.clip.path) {
					s_old = std::move(game);
					s_swap = 0.0f;
					s_swapLen = 0.30f;
				}
				s_in = -1.0f;
				if (GetConfig().logDiagnostics && s_logs.fetch_add(1) < 120) {
					logger::info("Dual attack legs: {} at {:.2f} of the stride, {} ({:.0f} u/s, {:.0f} deg off his facing, the clip's own {:.0f} u/s)", s_now.clip.path, s_phase,
						std::format("{}, feet {:.0f} off", inStep ? "in step with his run" : s_frozen ? "out of the last pose" : "out of the swing", off), step.speed, step.angle / kDeg, s_now.stride.speed);
				}
			} else if (want) {
				int way = s_now.way;
				if (std::abs(WrapPi(step.angle - static_cast<float>(way) * kPi / 4.0f)) > 28.0f * kDeg) way = wayOf(step.angle);
				const bool side = sideAt(step.gait, way, pace);
				if ((way != s_now.way || step.gait != s_now.gait || side != s_now.side) && s_swap >= 1.0f) {
					Shown next{};
					if (load(step.gait, way, side, next)) {
						if (next.clip.path != s_now.clip.path) {
							s_swapLen = side != s_now.side ? 0.30f : 0.18f;
							s_old = std::move(s_now);
							s_swap = 0.0f;
							if (GetConfig().logDiagnostics && s_logs.fetch_add(1) < 120) logger::info("Dual attack legs: {} takes over at {:.0f} u/s, {:.0f} deg off his facing", next.clip.path, step.speed, step.angle / kDeg);
						}
						s_now = std::move(next);
					}
				}
			}

			s_swap = std::min(1.0f, s_swap + dt / s_swapLen);
			const auto stride = [&](const Shown& s, Legs& to) {
				to.body.assign(pose, pose + numBones);
				if (!SampleClipIntoPose(ctx, s.clip.path, std::fmod(s_phase + s.stride.down[0], 1.0f) * s.stride.length, 1.0f, &masks.nonCamera1P, to.body.data(), numBones)) return false;
				const Q4 turn = Yaw(-restOf(s, step.angle));
				const float ratio = std::clamp(step.speed / s.stride.speed, 0.0f, 3.0f), pacing = std::sqrt(ratio);
				const float size = std::min(1.15f, pacing);
				to.rate = size > 0.01f ? ratio / size : 0.0f;
				for (int q = 0; q < 2; ++q) {
					Xf hip{}, knee{}, foot{};
					if (!model(to.body.data(), legs[q].thigh, hip) || !model(to.body.data(), legs[q].calf, knee) || !model(to.body.data(), legs[q].foot, foot)) return false;
					V3 at = foot.t;
					at.x = s.mean[q].x + (at.x - s.mean[q].x) * size;
					at.y = s.mean[q].y + (at.y - s.mean[q].y) * size;
					at.z = s.low[q] + (at.z - s.low[q]) * (0.4f + 0.6f * std::min(1.0f, size));
					to.foot[q] = { Rot(turn, at), Rot(turn, KneePole(hip.t, knee.t, foot.t)), Norm(Mul(turn, foot.q)) };
				}
				Xf hips{}, parent{};
				if (!model(to.body.data(), com, hips) || !model(to.body.data(), sk.parents[com], parent)) return false;
				const V3 at = Rot(Conj(parent.q), Sub(Rot(turn, hips.t), parent.t));
				auto& t = to.body[com].translation.quad.m128_f32;
				t[0] = at.x;
				t[1] = at.y;
				t[2] = at.z;
				StoreQ(to.body[com].rotation, Norm(Mul(Conj(parent.q), Mul(turn, hips.q))));
				return true;
			};
			thread_local Legs tl_now, tl_old;
			if (!stride(s_now, tl_now)) return;
			auto& to = tl_now;
			float length = s_now.stride.length;
			if (s_swap < 1.0f && stride(s_old, tl_old)) {
				const float back = 1.0f - Smooth01(s_swap);
				for (std::int32_t i = 1; i < numBones; ++i) {
					if (masks.nonCamera1P[i] && IsValidPoseTransform(to.body[i]) && IsValidPoseTransform(tl_old.body[i])) mix(to.body[i], tl_old.body[i], back);
				}
				for (int q = 0; q < 2; ++q) {
					to.foot[q] = { lerp3(to.foot[q].at, tl_old.foot[q].at, back), lerp3(to.foot[q].pole, tl_old.foot[q].pole, back), Slerp(to.foot[q].turn, tl_old.foot[q].turn, back) };
				}
				to.rate = std::lerp(to.rate, tl_old.rate, back);
				length = std::lerp(length, s_old.stride.length, back);
			}

			Xf chestNow{}, pelNow{}, pelRun{}, chestRun{}, spNow[2]{}, spRun[2]{};
			if (!model(pose, sp[2], chestNow) || !model(pose, pel, pelNow) || !model(to.body.data(), pel, pelRun) || !model(to.body.data(), sp[2], chestRun)) return;
			for (int j = 0; j < 2; ++j) {
				if (!model(pose, sp[j], spNow[j]) || !model(to.body.data(), sp[j], spRun[j])) return;
			}
			const bool begins = s_in < 0.0f;
			if (begins) {
				s_in = 0.26f;
				if (s_frozen) {
					Xf was{};
					const float turnBy = model(s_from.data(), pel, was) ? std::abs(VerticalTwist(was.q, pelRun.q)) : 0.0f;
					s_in = 0.16f + 0.16f * std::clamp((turnBy - 30.0f * kDeg) / (60.0f * kDeg), 0.0f, 1.0f);
				}
				s_first = to.foot[0].at.z > to.foot[1].at.z ? 0 : 1;
			}
			if (!want && s_w >= 1.0f) s_first = to.foot[0].at.z > to.foot[1].at.z ? 0 : 1;
			s_w = std::clamp(s_w + (want ? dt / s_in : -dt / (req.isInAir ? 0.10f : req.isAttacking && !step.swing ? 0.14f : 0.28f)), 0.0f, 1.0f);
			if (s_w >= 1.0f || !want) s_frozen = false;
			if (s_w <= 0.0f && !want) {
				s_on = false;
				return;
			}
			s_spine = std::min(1.0f, s_spine + dt / 0.16f);
			s_run = std::clamp(s_run + ((want ? step.back : !req.isAttacking) ? dt / 0.34f : -dt / 0.12f), 0.0f, 1.0f);
			const float w = Smooth01(s_w), run = Smooth01(s_run), over = run * w;
			const float own = dt * to.rate / length;
			bool inStep = true;
			s_phase = std::fmod(s_phase + own, 1.0f);
			if (!req.isAttacking) {
				const auto at = std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(g_moveClipPhaseAt[s_now.gait].load()));
				if (now - at < std::chrono::milliseconds(60)) {
					const float gap = std::fmod(g_moveClipPhase[s_now.gait].load() - s_now.stride.down[0] - s_phase + 2.5f, 1.0f) - 0.5f;

					s_phase = std::fmod(s_phase + std::clamp(gap * std::min(1.0f, dt / 0.12f), -0.35f * own, 0.35f * own) + 1.0f, 1.0f);
					inStep = std::abs(gap) < 0.12f;
				}
			}
			g_dualLegsInStep.store(inStep || !want);
			if (want) {
				g_runCoverPhase.store(std::fmod(s_phase + s_now.stride.down[0], 1.0f));
				for (int q = 0; q < 2; ++q) g_runCoverDown[q].store(s_now.stride.down[q]);
				g_runCoverAt.store(now.time_since_epoch().count());
				g_dualLegsPhase.store(s_phase);
				if (s_now.gait == 1) g_dualLegsRunAt.store(now.time_since_epoch().count());
			}

			Q4 chest = Slerp(chestNow.q, chestRun.q, over);
			const float hipsRun = VerticalTwist(pelRun.q, restPel), hipsWish = SoftCap(0.8f * WrapPi(VerticalTwist(pelNow.q, restPel) - hipsRun), 42.0f * kDeg) * (1.0f - run);
			s_hips = begins && !s_frozen && s_w < 0.5f ? hipsWish : begins ? 0.0f : s_hips + (hipsWish - s_hips) * (1.0f - std::exp(-dt / 0.05f));
			const float left = WrapPi(VerticalTwist(chest, restSp[2]) - hipsRun - s_hips);
			const float held = WrapPi(SoftCap(left, 62.0f * kDeg) - left) * (1.0f - run) * w;
			chest = Norm(Mul(Yaw(held), chest));

			thread_local std::vector<RE::hkQsTransform> tl_out, tl_base;
			tl_base.assign(s_frozen ? s_from.data() : pose, (s_frozen ? s_from.data() : pose) + numBones);
			tl_out.assign(pose, pose + numBones);
			auto* out = tl_out.data();
			Xf comRun{};
			if (!model(to.body.data(), com, comRun)) return;
			SetModelTurn(to.body.data(), numBones, sk, com, Norm(Mul(Yaw(s_hips), comRun.q)));
			for (std::int32_t i = 1; i < numBones; ++i) {
				if (!masks.nonCamera1P[i] || !IsValidPoseTransform(to.body[i]) || !IsValidPoseTransform(tl_base[i])) continue;
				if (isLower(i)) {
					out[i] = tl_base[i];
					mix(out[i], to.body[i], w);
				} else if (over > 0.0f) {
					mix(out[i], to.body[i], over);
				}
			}
			float shortBy = 0.0f;
			for (int q = 0; q < 2; ++q) {
				Xf hip{}, knee{}, foot{};
				if (!model(tl_base.data(), legs[q].thigh, hip) || !model(tl_base.data(), legs[q].calf, knee) || !model(tl_base.data(), legs[q].foot, foot)) return;
				const float x = std::clamp(s_w * 1.5f - (q == s_first ? 0.0f : 0.5f), 0.0f, 1.0f), share = Smooth01(x);
				V3 goal = lerp3(foot.t, to.foot[q].at, share);
				goal.z += std::min(7.0f, 0.25f * Len(Sub(foot.t, to.foot[q].at))) * 4.0f * x * (1.0f - x);
				const V3 pole = lerp3(KneePole(hip.t, knee.t, foot.t), Rot(Yaw(0.45f * s_hips), to.foot[q].pole), share);
				shortBy = std::max(shortBy, SolveTwoBone(out, numBones, sk, legs[q].thigh, legs[q].calf, legs[q].foot, goal, pole, Slerp(foot.q, Norm(Mul(Yaw(0.25f * s_hips), to.foot[q].turn)), share), 0.01f));
			}
			Xf hipsNow{};
			if (!model(out, pel, hipsNow)) return;
			const Q4 fromHips = Norm(Mul(hipsNow.q, Conj(restPel))), toChest = Norm(Mul(chest, Conj(restSp[2])));
			const float shared = Smooth01(s_spine) * (1.0f - run) * w;
			for (int j = 0; j < 2; ++j) {
				SetModelTurn(out, numBones, sk, sp[j], Slerp(Slerp(spNow[j].q, spRun[j].q, over), Norm(Mul(Slerp(fromHips, toChest, static_cast<float>(j + 1) / 3.0f), restSp[j])), shared));
			}
			SetModelTurn(out, numBones, sk, sp[2], chest);
			for (std::int32_t i = 1; i < numBones; ++i) {
				if (masks.nonCamera1P[i] && !IsValidPoseTransform(out[i])) return;
			}
			std::copy(out + 1, out + numBones, pose + 1);

			const float twist = std::abs(WrapPi(VerticalTwist(chest, restSp[2]) - VerticalTwist(hipsNow.q, restPel))) / kDeg;
			if (w >= 1.0f && twist > s_worst + 12.0f) {
				s_worst = twist;
				if (GetConfig().logDiagnostics && s_logs.fetch_add(1) < 120) {
					logger::info("Dual attack legs: chest {:.0f} deg off the hips (hips turned {:.0f}, chest held back {:.0f}), step rate {:.2f}, step length {:.2f}, foot short by {:.1f}", twist, s_hips / kDeg, held / kDeg,
						to.rate, std::min(1.15f, std::sqrt(step.speed / s_now.stride.speed)), shortBy);
				}
			}
		}

		struct HoldStep
		{
			MoveClip clip[2];
			float down[2]{}, length[2]{};
			float share{ 0.0f }, hips{ 0.0f }, slide{ 1.0f };
			bool has[2]{};
			MoveStride stride;
			ArmMath::V3 mean[2]{};
			float low[2]{};
			int way{ -1 };
		};
		std::atomic<float> g_holdStridePhase{ 0.0f }, g_holdStrideRate{ 0.0f }, g_holdStrideDown{ 0.0f };
		std::atomic<std::int64_t> g_holdStrideAt{ 0 };

		bool HoldStrideRate(const RE::hkbClipGenerator* clip, float& rate)
		{
			if (g_holdStrideAt.load() == 0 || SinceStamp(g_holdStrideAt) > std::chrono::milliseconds(60)) return false;
			const auto* bound = clip->binding ? clip->binding : (clip->animationControl ? clip->animationControl->binding : nullptr);
			if (!bound || !bound->animation || bound->animation->duration < 0.3f) return false;
			const float length = bound->animation->duration;
			const float gap = PhaseGap(g_holdStridePhase.load() + g_holdStrideDown.load() - clip->localTime / length);
			rate = length * g_holdStrideRate.load() * (1.0f + std::clamp(gap * 4.0f, -0.6f, 0.6f));
			return true;
		}

		bool LayHoldStep(const RE::hkbContext& ctx, const HoldStep& s, float phase, const std::vector<std::uint8_t>& mask, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			bool ok = false;
			for (int g = 0; g < 2; ++g) {
				if (!s.has[g] || (g == 0 && s.share >= 0.999f)) continue;
				ok = SampleClipIntoPose(ctx, s.clip[g].path, Phase01(phase + s.down[g]) * s.length[g], ok ? s.share : 1.0f, &mask, pose, numBones) || ok;
			}
			return ok;
		}

		bool MeasureHoldStep(const RE::hkbContext& ctx, const BoneMaskCache& masks, const SkeletonInfo& sk, const RecoveryLegs (&legs)[2], const std::vector<std::uint8_t>& mask, std::int32_t numBones, HoldStep& out)
		{
			using namespace ArmMath;
			const int way = out.way;
			constexpr int n = MoveStride::kPhases;
			V3 toe[2][n]{};
			Xf rest{}, x{};
			if (!ModelTransform(sk.refPose, numBones, sk.parents, masks.pelvisIdx, rest)) return false;
			std::vector<RE::hkQsTransform> pose;
			for (int q = 0; q < 2; ++q) out.low[q] = 1.0e6f;
			for (int i = 0; i < n; ++i) {
				pose.assign(sk.refPose, sk.refPose + numBones);
				if (!LayHoldStep(ctx, out, static_cast<float>(i) / n, mask, pose.data(), numBones) || !ModelTransform(pose.data(), numBones, sk.parents, masks.pelvisIdx, x)) return false;
				out.hips += VerticalTwist(x.q, rest.q) / n;
				for (int q = 0; q < 2; ++q) {
					if (!ModelTransform(pose.data(), numBones, sk.parents, legs[q].foot, x)) return false;
					out.stride.foot[q][i] = x.t;
					out.mean[q] = Add(out.mean[q], Scale(x.t, 1.0f / n));
					out.low[q] = std::min(out.low[q], x.t.z);
					if (!ModelTransform(pose.data(), numBones, sk.parents, legs[q].toe, x)) return false;
					toe[q][i] = x.t;
				}
			}
			const float angle = static_cast<float>(way) * kPi / 4.0f;
			float best = 1.0e6f, travel = 150.0f;
			for (float l = 50.0f; l <= 260.0f; l += 5.0f) {
				float slide = 0.0f;
				for (const auto& t : toe) {
					float low = 1.0e6f;
					for (const auto& p : t) low = std::min(low, p.z);
					std::vector<float> off;
					for (int i = 0; i < n; ++i) {
						if (t[i].z > low + 2.0f) continue;
						const V3 v = Scale(Sub(t[(i + 1) % n], t[(i + n - 1) % n]), 0.5f * n);
						off.push_back(std::hypot(v.x + std::sin(angle) * l, v.y + std::cos(angle) * l) / l);
					}
					std::nth_element(off.begin(), off.begin() + off.size() / 3, off.end());
					slide += 0.5f * off[off.size() / 3];
				}
				if (slide < best) {
					best = slide;
					travel = l;
				}
			}
			out.slide = best;
			out.stride.path = out.clip[1].path;
			out.stride.length = 1.0f;
			out.stride.speed = travel;
			out.stride.down[0] = 0.0f;
			if (GetConfig().logDiagnostics) {
				logger::info("Held attack legs: way {}: {} and {} ({:.1f} of it), {:.0f} units a stride, planted toes slide {:.0f} % of the way, hips turned {:.0f}", way, out.has[0] ? out.clip[0].path : "no walk",
					out.has[1] ? out.clip[1].path : "no run", out.share, travel, best * 100.0f, out.hips * 180.0f / kPi);
			}
			return true;
		}

		bool LoadHoldStep(const RE::hkbContext& ctx, const ActorPoseRequest& req, int way, const BoneMaskCache& masks, const SkeletonInfo& sk, const RecoveryLegs (&legs)[2],
			const std::vector<std::uint8_t>& mask, std::int32_t numBones, HoldStep& out)
		{
			using namespace ArmMath;
			static std::vector<HoldStep> s_known;
			static constexpr const char* kWayNames[8]{ "forward", "forwardright", "right", "backwardright", "backward", "backwardleft", "left", "forwardleft" };
			static const bool s_hammerClips = RE::BSResourceNiBinaryStream("meshes\\actors\\character\\animations\\2hw_walkforward.hkx").good();
			const bool side = way == 2 || way == 6;
			out = {};

			for (int set = 0; set < (side ? 1 : 2) && out.slide > 0.14f; ++set) {
				HoldStep s{};
				s.way = way;
				for (int g = 0; g < 2; ++g) {
					MoveStride found{};
					auto& c = s.clip[g];
					const bool sideStep = side && g == 1;
					if (set == 1 || (req.rightHandType == 6 && s_hammerClips && !sideStep)) {
						c.name = c.path = std::string(set == 1 ? "animations\\2hm_" : "animations\\2hw_") + (g == 1 ? "run" : "walk") + kWayNames[way] + ".hkx";
						s.has[g] = FindMoveStride(ctx, c.path, masks, sk, numBones, found);
					}
					if (!s.has[g] && set == 0) {
						s.has[g] = GetDualClip(ctx, req, g, way, sideStep, c) && (!sideStep || c.path.find("strafe") != std::string::npos) && FindMoveStride(ctx, c.path, masks, sk, numBones, found);
					}
					s.down[g] = found.down[0];
					s.length[g] = found.length;
				}
				if (!s.has[0] && !s.has[1]) continue;
				s.share = !s.has[1] ? 0.0f : side || !s.has[0] ? 1.0f : 0.4f;
				const auto known = std::find_if(s_known.begin(), s_known.end(), [&](const HoldStep& k) { return k.way == way && k.share == s.share && k.clip[0].path == s.clip[0].path && k.clip[1].path == s.clip[1].path; });
				if (known != s_known.end()) s = *known;
				else if (!MeasureHoldStep(ctx, masks, sk, legs, mask, numBones, s)) continue;
				else if (s.has[0] && s.has[1]) {
					if (s_known.size() > 60) s_known.clear();
					s_known.push_back(s);
				}
				if (out.way < 0 || s.slide < out.slide) out = std::move(s);
			}
			return out.way >= 0;
		}

		void ApplyHoldStride(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			using namespace ArmMath;
			constexpr float kDeg = kPi / 180.0f;
			enum : int { kGraph, kStride, kBack };

			static HoldStep s_now{}, s_old{};
			static FirstSteps s_steps{};
			static std::vector<RE::hkQsTransform> s_last, s_from;
			static Xf s_held[2]{};
			static int s_stage = kGraph, s_first = 0, s_warm = 0, s_hands = 0;
			static bool s_frozen = false, s_stepBack = false, s_holding = false;
			static float s_w = 0.0f, s_in = 0.2f, s_out = 0.2f, s_left = 0.0f, s_phase = 0.0f, s_swap = 1.0f;
			static float s_slid = 0.0f, s_slidFor = 0.0f, s_shown = 0.0f;
			static V3 s_toe[2]{};
			static float s_rest = 0.0f, s_restOld = 0.0f;
			static std::chrono::steady_clock::time_point s_time{}, s_holdAt{};
			static std::atomic_int s_logs{ 0 };
			if (masks.isFirstPerson) return;
			const auto now = std::chrono::steady_clock::now();
			const float dt = std::clamp(std::chrono::duration<float>(now - s_time).count(), 0.0f, 0.1f) * std::clamp(RE::BSTimer::QGlobalTimeMultiplier(), 0.05f, 2.0f);
			if (now - s_time > std::chrono::milliseconds(200)) {
				s_stage = kGraph;
				s_holding = false;
				s_last.clear();
			}
			s_time = now;
			const bool holding = DualMounted::IsHoldingAttack();
			if (holding && !std::exchange(s_holding, holding)) s_holdAt = now;
			s_holding = holding;
			const bool on = GetConfig().holdStride && GetConfig().holdAttack && req.playableRace && req.isWeaponDrawn;

			if (const int hands = req.rightHandType * 16 + req.leftHandType; std::exchange(s_hands, hands) != hands) s_warm = 0;
			if (on && s_warm < 36) {
				MoveClip unused{};
				const int i = s_warm++ % 18;
				GetDualClip(ctx, req, i < 16 ? i / 8 : 1, i < 16 ? i % 8 : i == 16 ? 2 : 6, i >= 16, unused);
			}
			float angle = 0.0f, vx = 0.0f, vy = 0.0f;
			const bool able = !req.isInAir && !req.inJumpState && !req.poseBusy && !req.isSwimming && !req.isMounted && !req.dodgeActive;
			const bool want = on && able && DualMounted::HoldWalk(angle);
			struct KeepLast
			{
				const RE::hkQsTransform* pose;
				std::int32_t n;
				bool keep;
				~KeepLast()
				{
					if (keep) s_last.assign(pose, pose + n);
					else s_last.clear();
				}
			} keepLast{ pose, numBones, holding || s_stage != kGraph };
			if (!want && s_stage == kGraph) return;

			SkeletonInfo sk{};
			RecoveryLegs legs[2];
			const std::int16_t com = masks.comIdx, chest = masks.spineIdx[2];
			if (!GetSkeletonInfo(ctx, numBones, sk) || !sk.parents || !sk.refPose || sk.numRef < numBones || !GetRecoveryLegs(masks, numBones, legs) || std::ssize(masks.lowerBody) < numBones ||
				masks.pelvisIdx <= 0 || masks.pelvisIdx >= numBones || chest <= 0 || chest >= numBones || sk.parents[com] < 0) {
				s_stage = kGraph;
				return;
			}
			thread_local std::vector<std::uint8_t> tl_mask;
			tl_mask = masks.lowerBody;
			tl_mask[com] = 1;
			const auto model = [&](const RE::hkQsTransform* from, std::int16_t bone, Xf& out) { return ModelTransform(from, numBones, sk.parents, bone, out); };
			const auto mix = [](RE::hkQsTransform& to, const RE::hkQsTransform& from, float w) {
				to.rotation = SlerpQuat(to.rotation, from.rotation, w);
				for (int k = 0; k < 3; ++k) {
					auto& v = to.translation.quad.m128_f32[k];
					v = std::lerp(v, from.translation.quad.m128_f32[k], w);
				}
			};
			const float speed = std::min(DualMounted::LastGroundVelocity(vx, vy), 400.0f);
			const auto wayOf = [](float a) { return (static_cast<int>(std::lround(a / (kPi / 4.0f))) % 8 + 8) % 8; };
			const auto restOf = [&](const HoldStep& s) { return std::clamp(WrapPi(angle - static_cast<float>(s.way) * kPi / 4.0f), -kPi / 6.0f, kPi / 6.0f); };

			if (want) {
				int way = s_stage == kStride ? s_now.way : wayOf(angle);
				if (std::abs(WrapPi(angle - static_cast<float>(way) * kPi / 4.0f)) > 28.0f * kDeg) way = wayOf(angle);
				HoldStep next{};
				if ((s_stage != kStride || (way != s_now.way && s_swap >= 1.0f)) && LoadHoldStep(ctx, req, way, masks, sk, legs, tl_mask, numBones, next)) {
					const char* from = "turns";
					if (s_stage == kStride) {
						s_old = std::exchange(s_now, std::move(next));
						s_restOld = std::exchange(s_rest, restOf(s_now));
						s_swap = 0.0f;
					} else {
						const bool fresh = s_stage == kGraph;
						s_now = std::move(next);
						s_rest = restOf(s_now);
						s_swap = 1.0f;
						s_w = 0.0f;
						s_steps = {};
						s_frozen = false;
						s_stage = kStride;
						s_slid = s_slidFor = s_shown = 0.0f;
						float at = 0.0f;
						const int gait = GameMovePhase(1, false, 60, at) ? 1 : GameMovePhase(0, false, 150, at) ? 0 : -1;
						MoveClip clip{};
						MoveStride was{};
						if (fresh && SinceStamp(g_holdSprintPhaseAt) < std::chrono::milliseconds(100) && g_holdSprintPhaseAt.load() != 0) {
							s_phase = Phase01(g_holdSprintPhase.load() - 0.0556f);
							s_in = 0.20f;
							from = "out of the held sprint";
						} else if (fresh && now - s_holdAt < std::chrono::milliseconds(120) && speed > 60.0f && gait >= 0 && GetMoveClip(ctx, req, gait, way, clip) &&
								   FindMoveStride(ctx, clip.path, masks, sk, numBones, was)) {
							s_phase = Phase01(at - was.down[0]);
							s_w = GetConfig().holdRaiseTime > 0.01f ? 1.0f : 0.0f;
							s_in = 0.20f;
							from = gait == 1 ? "in step with his run" : "in step with his walk";
						} else {
							s_from.assign(std::ssize(s_last) == numBones ? s_last.data() : pose, (std::ssize(s_last) == numBones ? s_last.data() : pose) + numBones);
							Xf foot[2]{};
							if (!model(s_from.data(), legs[0].foot, foot[0]) || !model(s_from.data(), legs[1].foot, foot[1])) {
								s_stage = kGraph;
								return;
							}
							const V3 stand[2]{ foot[0].t, foot[1].t };
							s_phase = BeginFirstSteps(s_steps, s_now.stride, stand, angle);
							s_frozen = true;
							s_in = 0.24f;
							from = "from a stand";
						}
					}
					if (GetConfig().logDiagnostics && s_logs.fetch_add(1) < 160) {
						logger::info("Held attack legs: {}, way {} ({:.0f} deg off his facing), stride at {:.2f}, {:.0f} u/s", from, s_now.way, angle / kDeg, s_phase, speed);
					}
				}
				if (s_stage != kStride) return;
			} else if (s_stage == kStride) {
				s_stage = kBack;
				s_stepBack = holding && able && DualMounted::HoldGait() <= 0;
				s_out = s_stepBack ? 0.36f : !able ? 0.10f : holding ? 0.22f : 0.14f;
				s_frozen = std::ssize(s_last) == numBones && (s_stepBack || s_w < 1.0f || s_steps.on);
				s_w = 1.0f;
				s_left = 0.0f;
				if (s_frozen) {
					s_from = s_last;
					Xf stand[2]{};
					float off[2]{};
					for (int q = 0; q < 2; ++q) {
						if (!model(s_from.data(), legs[q].foot, s_held[q]) || !model(pose, legs[q].foot, stand[q])) {
							s_stage = kGraph;
							return;
						}
						off[q] = std::hypot(stand[q].t.x - s_held[q].t.x, stand[q].t.y - s_held[q].t.y);
					}
					const bool up[2]{ s_held[0].t.z > s_now.low[0] + 3.0f, s_held[1].t.z > s_now.low[1] + 3.0f };
					s_first = up[0] != up[1] ? (up[0] ? 0 : 1) : off[0] > off[1] ? 0 : 1;
				}
				if (GetConfig().logDiagnostics && s_logs.fetch_add(1) < 160) {
					logger::info("Held attack legs: back to the graph's over {:.2f} s{} after {:.2f} s, the lower toes slid {:.0f} u/s on average", s_out, s_stepBack ? ", stepping" : "", s_shown, s_slid / std::max(0.01f, s_slidFor));
				}
			}

			if (want) s_rest += std::clamp(restOf(s_now) - s_rest, -5.0f * dt, 5.0f * dt);
			const float sideOn = req.rightHandType == 5 || req.rightHandType == 6 ? 15.0f * kDeg : 0.0f;
			const float size = speed < 140.0f ? std::clamp(std::sqrt(speed / 165.0f), 0.4f, 1.0f) : 1.0f;
			const auto stride = [&](const HoldStep& s, float rest, std::vector<RE::hkQsTransform>& to) {
				to.assign(pose, pose + numBones);
				if (!LayHoldStep(ctx, s, s_phase, tl_mask, to.data(), numBones)) return false;
				for (int q = 0; q < 2 && size < 0.97f; ++q) {
					Xf hip{}, knee{}, foot{};
					if (!model(to.data(), legs[q].thigh, hip) || !model(to.data(), legs[q].calf, knee) || !model(to.data(), legs[q].foot, foot)) return false;
					const V3 goal{ s.mean[q].x + (foot.t.x - s.mean[q].x) * size, s.mean[q].y + (foot.t.y - s.mean[q].y) * size, s.low[q] + (foot.t.z - s.low[q]) * (0.4f + 0.6f * size) };
					SolveTwoBone(to.data(), numBones, sk, legs[q].thigh, legs[q].calf, legs[q].foot, goal, KneePole(hip.t, knee.t, foot.t), foot.q, 0.01f);
				}
				const float turn = -rest;
				if (std::abs(turn) > 0.5f * kDeg) {
					Xf hips{}, parent{};
					if (!model(to.data(), com, hips) || !model(to.data(), sk.parents[com], parent)) return false;
					const V3 at = Rot(Conj(parent.q), Sub(Rot(Yaw(turn), hips.t), parent.t));
					auto& t = to[com].translation.quad.m128_f32;
					t[0] = at.x;
					t[1] = at.y;
					t[2] = at.z;
					SetModelTurn(to.data(), numBones, sk, com, Norm(Mul(Yaw(turn), hips.q)));
				}

				const float off = WrapPi(s.hips + turn + 27.0f * kDeg), back = -0.7f * std::copysign(std::max(0.0f, std::abs(off) - 10.0f * kDeg), off), by = back - sideOn;
				if (Xf up{}, top{}; std::abs(by) > 0.5f * kDeg && model(to.data(), chest, up) && model(to.data(), masks.headIdx, top)) {
					CurveToChest(to.data(), numBones, sk, masks, Norm(Mul(Yaw(by), up.q)), 1.0f, "Held attack spine");
					SetModelTurn(to.data(), numBones, sk, masks.headIdx, Norm(Mul(Yaw(back), top.q)));
				}
				return true;
			};
			const float rate = speed / std::max(30.0f, s_now.stride.speed * size);
			s_phase = Phase01(s_phase + dt * rate);
			thread_local std::vector<RE::hkQsTransform> tl_to, tl_old, tl_out;
			const bool walks = s_stage == kStride || !s_frozen;
			if (walks) {
				if (!stride(s_now, s_rest, tl_to)) return;
				s_swap = std::min(1.0f, s_swap + dt / 0.20f);
				if (s_swap < 1.0f && s_old.way >= 0 && stride(s_old, s_restOld, tl_old)) {
					const float back = 1.0f - Smooth01(s_swap);
					for (std::int32_t i = 1; i < numBones; ++i) {
						if (IsValidPoseTransform(tl_to[i]) && IsValidPoseTransform(tl_old[i])) mix(tl_to[i], tl_old[i], back);
					}
				}
			}
			if (s_stage == kStride) {
				s_w = std::min(1.0f, s_w + dt / s_in);
				if (s_w >= 1.0f) s_frozen = false;
				g_holdStridePhase.store(s_phase);
				g_holdStrideRate.store(rate);
				g_holdStrideDown.store(s_now.down[s_now.has[0] ? 0 : 1]);
				g_holdStrideAt.store(now.time_since_epoch().count());
			} else {
				if (!holding) s_out = std::min(s_out, 0.14f);
				s_w = std::max(0.0f, s_w - dt / s_out);
				s_left += dt;
				if (s_w <= 0.0f) {
					s_stage = kGraph;
					return;
				}
			}

			const float w = Smooth01(s_w);
			const auto* under = s_stage == kStride && s_frozen ? s_from.data() : pose;
			const auto* over = walks ? tl_to.data() : s_from.data();
			tl_out.assign(pose, pose + numBones);
			const auto mine = [&](std::int32_t i) { return tl_mask[i] || i == masks.spineIdx[0] || i == masks.spineIdx[1] || i == chest || i == masks.headIdx; };
			for (std::int32_t i = 1; i < numBones; ++i) {
				if (!mine(i) || !IsValidPoseTransform(under[i]) || !IsValidPoseTransform(over[i])) continue;
				tl_out[i] = under[i];
				mix(tl_out[i], over[i], w);
			}
			auto* out = tl_out.data();
			if (s_stage == kStride) {
				ApplyFirstSteps(s_steps, s_now.stride, s_phase, speed, angle, dt, w, true, tl_to.data(), out, numBones, sk, masks);
			} else if (s_stepBack && s_frozen) {
				for (int q = 0; q < 2; ++q) {
					Xf hip{}, knee{}, foot{}, stand{};
					if (!model(out, legs[q].thigh, hip) || !model(out, legs[q].calf, knee) || !model(out, legs[q].foot, foot) || !model(pose, legs[q].foot, stand)) return;
					const float x = std::clamp((s_left - (q == s_first ? 0.0f : 0.13f)) / 0.22f, 0.0f, 1.0f), share = Smooth01(x);
					if (x <= 0.0f) s_held[q].t = Sub(s_held[q].t, { std::sin(angle) * speed * dt, std::cos(angle) * speed * dt, 0.0f });
					V3 goal = Add(s_held[q].t, Scale(Sub(stand.t, s_held[q].t), share));
					goal.z += std::min(6.0f, 0.22f * std::hypot(stand.t.x - s_held[q].t.x, stand.t.y - s_held[q].t.y)) * 4.0f * x * (1.0f - x);
					SolveTwoBone(out, numBones, sk, legs[q].thigh, legs[q].calf, legs[q].foot, goal, KneePole(hip.t, knee.t, foot.t), Slerp(s_held[q].q, stand.q, share), 0.01f);
				}
			}
			for (std::int32_t i = 1; i < numBones; ++i) {
				if (mine(i) && !IsValidPoseTransform(out[i])) return;
			}
			std::copy(out + 1, out + numBones, pose + 1);

			Xf toe[2]{};
			if (!GetConfig().logDiagnostics || !model(pose, legs[0].toe, toe[0]) || !model(pose, legs[1].toe, toe[1])) return;
			if (s_stage == kStride && dt > 0.001f) {
				const int q = toe[0].t.z < toe[1].t.z ? 0 : 1;
				if (s_shown > 0.0f) {
					s_slid += std::hypot(toe[q].t.x - s_toe[q].x + std::sin(angle) * speed * dt, toe[q].t.y - s_toe[q].y + std::cos(angle) * speed * dt);
					s_slidFor += dt;
				}
				s_shown += dt;
			}
			s_toe[0] = toe[0].t;
			s_toe[1] = toe[1].t;
		}

		bool CalmArmSourceClip(std::string_view clipLower, std::string& out)
		{
			const auto slash = clipLower.find_last_of("\\/");
			std::string_view base = slash == std::string_view::npos ? clipLower : clipLower.substr(slash + 1);
			if (!base.ends_with(".hkx")) return false;
			base.remove_suffix(4);
			std::string_view dir;
			if (base.starts_with("1hm_walk")) dir = base.substr(8);
			else if (base.starts_with("1hm_run")) dir = base.substr(7);
			else return false;
			static constexpr std::string_view kDirs[] = { "forward", "forwardleft", "forwardright", "backward", "backwardleft",
				"backwardright", "left", "right", "strafeleft", "straferight" };
			if (std::find(std::begin(kDirs), std::end(kDirs), dir) == std::end(kDirs)) return false;
			out = "Animations\\mag_";
			out += base.substr(4);
			out += ".hkx";
			return true;
		}

		bool FirstArmLog(std::string_view key)
		{
			static std::mutex s_mutex;
			static std::unordered_set<std::string> s_keys;
			std::lock_guard lk(s_mutex);
			if (s_keys.size() >= 128) return false;
			return s_keys.emplace(key).second;
		}

		struct BowArmMeans
		{
			float duration{ 0.0f };
			std::int32_t tracks{ 0 }, floats{ 0 };
			std::vector<RE::hkQuaternion> mean;
		};
		std::mutex g_bowArmMeanMutex;
		std::unordered_map<const RE::hkaAnimation*, std::shared_ptr<const BowArmMeans>> g_bowArmMeans;

		void ApplyBowRunArm(const RE::hkbClipGenerator& clip, const ActorPoseRequest& req, const BoneMaskCache& masks,
			RE::hkQsTransform* pose, std::int32_t numBones)
		{
			const float keep = std::clamp(GetConfig().bowRunArmSwing, 0.0f, 1.0f);
			const float w = std::clamp(req.bowRunArmWeight, 0.0f, 1.0f);
			if (keep >= 0.999f || w <= 0.001f || numBones <= 0 || std::ssize(masks.armBonesR) < numBones) return;
			const RE::hkaAnimationBinding* binding = clip.binding;
			if (!binding && clip.animationControl) binding = clip.animationControl->binding;
			if (!binding || !binding->animation) return;
			const auto* anim = binding->animation.get();
			std::shared_ptr<const BowArmMeans> cached;
			{
				std::lock_guard lk(g_bowArmMeanMutex);
				if (auto it = g_bowArmMeans.find(anim); it != g_bowArmMeans.end()) cached = it->second;
			}
			if (cached && (cached->duration != anim->duration || cached->tracks != anim->numberOfTransformTracks ||
							  cached->floats != anim->numberOfFloatTracks || std::ssize(cached->mean) != numBones)) {
				cached.reset();
			}
			if (!cached) {
				std::vector<RE::hkQuaternion> mean;

				thread_local std::vector<RE::hkQsTransform> tl_s;
				std::vector<std::array<float, 4>> acc(numBones, { 0.0f, 0.0f, 0.0f, 0.0f });
				std::vector<RE::hkQuaternion> first(numBones);
				constexpr int kSamples = 32;
				const float dur = std::max(0.05f, anim->duration);
				for (int i = 0; i < kSamples; ++i) {
					tl_s.assign(pose, pose + numBones);
					SampleBindingIntoPose(binding, dur * (static_cast<float>(i) + 0.5f) / kSamples, 1.0f, &masks.armBonesR, tl_s.data(), numBones, -1.0f);
					for (std::int32_t b = 1; b < numBones; ++b) {
						if (!masks.armBonesR[b]) continue;
						const auto& q = tl_s[b].rotation.vec.quad.m128_f32;
						if (i == 0) first[b] = tl_s[b].rotation;
						const auto& f0 = first[b].vec.quad.m128_f32;
						const float s = (q[0] * f0[0] + q[1] * f0[1] + q[2] * f0[2] + q[3] * f0[3]) < 0.0f ? -1.0f : 1.0f;
						for (int k = 0; k < 4; ++k) acc[b][k] += s * q[k];
					}
				}
				mean.assign(numBones, RE::hkQuaternion{});
				for (std::int32_t b = 0; b < numBones; ++b) {
					const float len = std::sqrt(acc[b][0] * acc[b][0] + acc[b][1] * acc[b][1] + acc[b][2] * acc[b][2] + acc[b][3] * acc[b][3]);
					if (len > 1e-6f) {
						for (int k = 0; k < 4; ++k) mean[b].vec.quad.m128_f32[k] = acc[b][k] / len;
					} else {
						mean[b] = pose[b].rotation;
					}
				}
				auto entry = std::make_shared<BowArmMeans>();
				entry->duration = anim->duration;
				entry->tracks = anim->numberOfTransformTracks;
				entry->floats = anim->numberOfFloatTracks;
				entry->mean = std::move(mean);
				cached = entry;
				if (GetConfig().logDiagnostics) {
					static std::atomic_int s_logged{ 0 };
					if (s_logged.fetch_add(1) < 40) {
						logger::info("Bow run arm: right arm keeps {:.0f} % of its swing in {}", keep * 100.0f, clip.animationName.c_str());
					}
				}
				std::lock_guard lk(g_bowArmMeanMutex);
				if (g_bowArmMeans.size() > 64) g_bowArmMeans.clear();
				g_bowArmMeans[anim] = cached;
			}
			const auto& mean = cached->mean;
			for (std::int32_t b = 1; b < numBones; ++b) {
				if (!masks.armBonesR[b]) continue;
				const RE::hkQuaternion calm = SlerpQuat(mean[b], pose[b].rotation, keep);
				pose[b].rotation = SlerpQuat(pose[b].rotation, calm, w);
			}

		}

		void ApplyCalmArm(const RE::hkbContext& ctx, const RE::hkaAnimationBinding* tgtBinding, float localTime, std::string_view clipLower,
			const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			using namespace ArmMath;
			const auto& cfg = GetConfig();
			const float w = std::clamp(req.calmArmWeight, 0.0f, 1.0f);
			if (!cfg.calmFreeArm || !req.isPlayer || masks.isFirstPerson || w <= 0.001f) return;

			std::string srcClip;
			if (!CalmArmSourceClip(clipLower, srcClip)) return;

			const auto& rig = masks.arm;
			SkeletonInfo sk{};
			if (!GetSkeletonInfo(ctx, numBones, sk) || !ArmRigValid(rig, sk, numBones)) {
				if (cfg.logDiagnostics && FirstArmLog("calm|rig")) {
					logger::warn("Calm arm: left-arm bone chain not found in the animation skeleton (bones={}); calm arm off", numBones);
				}
				return;
			}

			if (!tgtBinding || !tgtBinding->animation) {
				if (cfg.logDiagnostics && FirstArmLog("calm|nobind|" + std::string(clipLower))) {
					logger::warn("Calm arm: playing clip {} has no animation binding; skipped", clipLower);
				}
				return;
			}
			const auto* srcBinding = ClipReplacer::FindLoadedAnimation(ctx, srcClip);
			if (!srcBinding || !srcBinding->animation) {
				if (cfg.logDiagnostics && FirstArmLog("calm|wait|" + srcClip)) {
					logger::info("Calm arm: source clip {} not loaded yet (queued)", srcClip);
				}
				return;
			}
			const auto tgtA = GetArmAnalysis(*tgtBinding, sk, rig, numBones, false);
			const auto srcA = GetArmAnalysis(*srcBinding, sk, rig, numBones, true);
			if (!tgtA || !srcA) return;

			const float tgtT = tgtA->duration;
			const float srcT = srcA->duration;
			float phase = std::fmod((localTime - tgtA->footOnset) / tgtT, 1.0f);
			if (phase < 0.0f) phase += 1.0f;
			float srcTime = std::fmod(srcA->footOnset + phase * srcT, srcT);
			if (srcTime < 0.0f) srcTime += srcT;
			if (!std::isfinite(srcTime)) return;

			thread_local std::vector<RE::hkQsTransform> tl_src;
			if (!SampleBindingToBonePose(*srcBinding, srcTime, sk, numBones, tl_src)) return;
			const auto* src = tl_src.data();
			float srcYaw = 0.0f;
			Q4 uaFree{};
			if (!ShoulderFrame(src, numBones, sk.parents, rig, srcYaw, &uaFree)) return;
			float tgtYaw = 0.0f;
			if (!ShoulderFrame(pose, numBones, sk.parents, rig, tgtYaw, nullptr)) return;

			const Q4 clvOld = LoadQ(pose[rig.lClav].rotation);
			const float keep = std::clamp(cfg.calmArmSwingKeep, 0.0f, 1.0f);
			const Q4 clvNew = Norm(Mul(Slerp(Q4{}, Norm(Mul(clvOld, Conj(tgtA->clavMean))), keep), tgtA->clavMean));
			Xf clvParent{};
			if (const auto cp = sk.parents[rig.lClav]; cp >= 0 && !ModelTransform(pose, numBones, sk.parents, cp, clvParent)) return;
			const Q4 wClv = Norm(Mul(clvParent.q, clvNew));

			const Q4 uaNew = Norm(Mul(Conj(wClv), Mul(Yaw(tgtYaw), uaFree)));

			struct Out
			{
				std::int16_t bone;
				Q4 q;
			};
			std::array<Out, 12> outs{};
			std::size_t nOut = 0;
			auto push = [&](std::int16_t b, const Q4& q) {
				if (b >= 0 && b < numBones && nOut < outs.size()) outs[nOut++] = { b, q };
			};
			push(rig.lClav, clvNew);
			push(rig.lUpperArm, uaNew);
			for (const auto b : rig.lUpperTwist) {
				if (b >= 0 && b < numBones) push(b, LoadQ(src[b].rotation));
			}
			push(rig.lForearm, LoadQ(src[rig.lForearm].rotation));

			const float theta = SamplePalmTwist(*srcA, srcTime);
			const V3 handT = LoadV(pose[rig.lHand].translation);
			const float handLen = Len(handT);
			const V3 axis = Unit(handT);
			push(rig.lHand, Norm(Mul(AxisAngle(axis, theta), LoadQ(src[rig.lHand].rotation))));
			for (const auto b : rig.lForeTwist) {
				if (b < 0 || b >= numBones) continue;
				Q4 q = LoadQ(src[b].rotation);
				if (sk.parents[b] == rig.lForearm && handLen > 1e-4f) {
					const float share = std::clamp(Len(LoadV(pose[b].translation)) / handLen, 0.0f, 1.0f);
					q = Norm(Mul(AxisAngle(axis, theta * share), q));
				}
				push(b, q);
			}

			if (rig.lPauldron >= 0 && rig.lPauldron < numBones && sk.parents[rig.lPauldron] == rig.lClav) {
				push(rig.lPauldron, Norm(Mul(uaNew, Mul(Conj(LoadQ(pose[rig.lUpperArm].rotation)), LoadQ(pose[rig.lPauldron].rotation)))));
			}

			for (std::size_t i = 0; i < nOut; ++i) {
				auto& dst = pose[outs[i].bone].rotation;
				StoreQ(dst, w >= 0.999f ? outs[i].q : Slerp(LoadQ(dst), outs[i].q, w));
			}

			if (!SampleClipIntoPose(ctx, "Animations\\male\\mt_idle.hkx", 0.0f, w, &masks.leftFingers, pose, numBones)) {
				SampleClipIntoPose(ctx, "Animations\\female\\mt_idle.hkx", 0.0f, w, &masks.leftFingers, pose, numBones);
			}

			if (cfg.logDiagnostics && FirstArmLog("calm|on|" + srcClip + "|" + std::string(clipLower))) {
				logger::info("Calm arm: active (source clip {} on {}; foot contact {:.3f}s / {:.3f}s)", srcClip, clipLower, srcA->footOnset, tgtA->footOnset);
			}
		}

		constexpr const char* kShieldGuardClip = "Animations\\1HM_Idle.hkx";

		void ApplyShieldArmInAir(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks,
			RE::hkQsTransform* pose, std::int32_t numBones)
		{
			const auto& cfg = GetConfig();
			const float w = std::clamp(req.shieldArmWeight, 0.0f, 1.0f);
			if (!cfg.shieldArmInAir || !req.isPlayer || masks.isFirstPerson || w <= 0.001f) return;
			const bool sampled = SampleClipIntoPose(ctx, kShieldGuardClip, 0.0f, w, &masks.leftArm, pose, numBones);
			if (cfg.logDiagnostics) {
				if (sampled && FirstArmLog("shield|on")) {
					logger::info("Shield arm in air: active (pose clip {})", kShieldGuardClip);
				} else if (!sampled && FirstArmLog("shield|wait")) {
					logger::info("Shield arm in air: pose clip {} not loaded yet (queued)", kShieldGuardClip);
				}
			}
		}

		constexpr const char* kLeftGuardClip = "Animations\\Tor_BlockIdle.hkx";

		void ApplyLeftSpellGuard(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			using namespace ArmMath;
			const float w = std::clamp(req.leftSpellGuardWeight, 0.0f, 1.0f);
			if (w <= 0.001f || !req.isPlayer) return;
			const int view = masks.isFirstPerson ? 1 : 0;
			const std::int16_t clav = masks.arm.lClav, hand = masks.arm.lHand;
			SkeletonInfo sk{};
			if (clav <= 0 || clav >= numBones || hand <= 0 || hand >= numBones || !GetSkeletonInfo(ctx, numBones, sk) || !sk.parents || sk.parents[clav] < 0) return;
			const std::int16_t chest = sk.parents[clav];
			const auto* clip = ClipReplacer::FindLoadedAnimation(ctx, kLeftGuardClip);
			const float dur = clip && clip->animation ? std::max(0.05f, clip->animation->duration) : 0.0f;
			thread_local std::vector<RE::hkQsTransform> tl_clip;
			tl_clip.assign(pose, pose + numBones);
			const float at = dur > 0.0f ? std::fmod(std::chrono::duration<float>(std::chrono::steady_clock::now().time_since_epoch() % std::chrono::hours(1)).count(), dur) : 0.0f;
			const bool sampled = dur > 0.0f && SampleClipIntoPose(ctx, kLeftGuardClip, at, 1.0f, nullptr, tl_clip.data(), numBones);
			static std::atomic_int s_logged[2]{};
			static std::atomic_bool s_was[2]{};
			if (s_was[view].exchange(sampled) != sampled && GetConfig().logDiagnostics && s_logged[view].fetch_add(1) < 10) {
				logger::info("Spell and weapon: left guard arm {} person, {} {}", view ? "first" : "third", kLeftGuardClip, sampled ? "on the arm" : "not loaded yet, queued");
			}
			Xf chestClip{}, chestNow{};
			if (!sampled || !ModelTransform(tl_clip.data(), numBones, sk.parents, chest, chestClip) || !ModelTransform(pose, numBones, sk.parents, chest, chestNow)) return;
			const float turn = std::clamp(VerticalTwist(chestClip.q, chestNow.q), -0.7f, 0.7f);
			StoreQ(tl_clip[clav].rotation, Norm(Mul(Conj(chestNow.q), Mul(Yaw(turn), Mul(chestNow.q, LoadQ(tl_clip[clav].rotation))))));
			const float tip = view ? 0.26f : 0.44f;

			thread_local std::vector<RE::hkQsTransform> tl_to;
			tl_to.assign(pose, pose + numBones);
			const auto grip = [&](std::int32_t i) { return i < std::ssize(masks.leftHandGrip) && masks.leftHandGrip[i]; };
			for (std::int32_t i = 1; i < numBones && i < std::ssize(masks.armBonesL); ++i) {
				if (masks.armBonesL[i] && !grip(i) && IsValidPoseTransform(tl_clip[i])) tl_to[i] = tl_clip[i];
			}
			Xf fore{}, handNow{};
			const std::int16_t up = sk.parents[hand];
			if (up < 0 || !ModelTransform(tl_to.data(), numBones, sk.parents, up, fore) || !ModelTransform(tl_to.data(), numBones, sk.parents, hand, handNow)) return;
			StoreQ(tl_to[hand].rotation, Norm(Mul(Conj(fore.q), Mul(AxisAngle({ 0.0f, -1.0f, 0.0f }, tip), handNow.q))));
			for (std::int32_t i = 1; i < numBones && i < std::ssize(masks.armBonesL); ++i) {
				if (!masks.armBonesL[i] || grip(i) || !IsValidPoseTransform(tl_to[i]) || !IsValidPoseTransform(pose[i])) continue;
				pose[i].rotation = SlerpQuat(pose[i].rotation, tl_to[i].rotation, w);
				for (int k = 0; k < 3; ++k) pose[i].translation.quad.m128_f32[k] = std::lerp(pose[i].translation.quad.m128_f32[k], tl_to[i].translation.quad.m128_f32[k], w);
			}
		}

		void ApplySprintJumpArms(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks,
			RE::hkQsTransform* pose, std::int32_t numBones)
		{
			const auto& cfg = GetConfig();
			const float w = std::clamp(req.jumpArmWeight, 0.0f, 1.0f);
			if (!cfg.sprintJumpArms || !req.isPlayer || masks.isFirstPerson || w <= 0.001f) return;
			auto part = [&](const char* clip, bool timed, const std::vector<std::uint8_t>& mask, const char* what, float cast) {
				const float share = w * (1.0f - std::clamp(cast, 0.0f, 1.0f));
				if (!clip || share <= 0.001f) return;
				float t = 0.0f;
				if (timed) {
					const auto* b = ClipReplacer::FindLoadedAnimation(ctx, clip);
					const float dur = b && b->animation ? std::max(0.05f, b->animation->duration) : 1.0f;
					t = std::clamp(req.jumpArmTime, 0.0f, std::max(0.0f, dur - 0.01f));
				}
				const bool sampled = SampleClipIntoPose(ctx, clip, t, share, &mask, pose, numBones);
				if (cfg.logDiagnostics && FirstArmLog(std::string("jumparm|") + what + (sampled ? "|on|" : "|wait|") + clip)) {
					logger::info("Jump arms in the air: {} from {} ({})", what, clip, sampled ? "sampled" : "not loaded yet, queued");
				}
			};
			if (req.jumpTorsoWeight > 0.001f) {
				const auto* b = req.jumpTorsoClip ? ClipReplacer::FindLoadedAnimation(ctx, req.jumpTorsoClip) : nullptr;
				const float dur = b && b->animation ? std::max(0.05f, b->animation->duration) : 1.0f;
				SampleClipIntoPose(ctx, req.jumpTorsoClip ? req.jumpTorsoClip : "", std::clamp(req.jumpArmTime, 0.0f, std::max(0.0f, dur - 0.01f)),
					std::clamp(req.jumpTorsoWeight, 0.0f, 1.0f), &masks.jumpTorso, pose, numBones);
			}
			part(req.jumpArmClipR, req.jumpArmTimedR, masks.armBonesR, "right arm", req.castArmWeight[1]);
			part(req.jumpArmClipL, req.jumpArmTimedL, masks.armBonesL, "left arm", req.castArmWeight[0]);
		}

		void ApplyAirCast(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			struct Seen
			{
				float time{ 0.0f }, most[2]{}, turn{ 0.0f }, shift{ 0.0f }, side[2]{}, step{ 0.0f }, last{ 0.0f };
				bool root{ false };
				int frames{ 0 };
			};
			static Seen s_seen;
			static std::chrono::steady_clock::time_point s_last{};
			const auto now = std::chrono::steady_clock::now();
			const float dt = std::clamp(std::chrono::duration<float>(now - s_last).count(), 0.0f, 0.1f);
			s_last = now;
			const auto& cfg = GetConfig();
			const float jump = cfg.sprintJumpArms && !req.poseBusy && !masks.isFirstPerson ? std::clamp(req.jumpArmWeight, 0.0f, 1.0f) : 0.0f;
			const float w[2]{ jump * std::clamp(req.castArmWeight[0], 0.0f, 1.0f), jump * std::clamp(req.castArmWeight[1], 0.0f, 1.0f) };
			if (w[0] <= 0.001f && w[1] <= 0.001f) {
				static int s_logs = 0;
				if (s_seen.frames > 0 && cfg.logDiagnostics && s_logs++ < 150) {
					logger::info("Cast in the air: {:.2f} s, cast on the arm left {:.2f} right {:.2f} ({}), chest turned {:.0f}, heading taken off {:.0f}, arm to the side left {:.0f} right {:.0f}; largest chest change in a frame {:.1f} deg",
						s_seen.time, s_seen.most[0], s_seen.most[1], s_seen.root ? "root graph's pose" : "no root pose, the graph's arms as they are", s_seen.turn, s_seen.shift,
						s_seen.side[0], s_seen.side[1], s_seen.step);
				}
				s_seen = {};
				return;
			}
			SkeletonInfo sk{};
			if (!GetSkeletonInfo(ctx, numBones, sk) || !sk.parents) return;
			const CastAim::Bones bones = CastBones(masks, sk, numBones, req);
			if (!bones.Valid()) return;
			thread_local std::vector<RE::hkQsTransform> tl_root;
			thread_local std::vector<StepCore::Bone> tl_ground, tl_now;
			CastAim::AirResult r{};
			bool done = GetRootPose(tl_root, numBones);
			for (std::int32_t i = 1; done && i < numBones; ++i) {
				const bool used = (i < std::ssize(masks.armBonesL) && masks.armBonesL[i]) || (i < std::ssize(masks.armBonesR) && masks.armBonesR[i]) || i == masks.comIdx ||
					i == bones.spine[0] || i == bones.spine[1] || i == bones.spine[2];
				if (used && (!IsValidPoseTransform(tl_root[i]) || !IsValidPoseTransform(pose[i]))) done = false;
			}
			if (done) {
				ReadBones(tl_root.data(), numBones, tl_ground);
				ReadBones(pose, numBones, tl_now);
				done = CastAim::AirCast(tl_now.data(), tl_ground.data(), bones, w, r);
			}
			for (std::int32_t i = 1; done && i < numBones; ++i) {
				const auto& q = tl_now[i].q;
				const auto& t = tl_now[i].t;
				if (!std::isfinite(q.x + q.y + q.z + q.w + t.x + t.y + t.z)) done = false;
			}
			if (done) {
				const auto store = [&](std::int32_t i) {
					const auto& q = tl_now[i].q;
					const auto& t = tl_now[i].t;
					auto& rot = pose[i].rotation.vec.quad.m128_f32;
					auto& pos = pose[i].translation.quad.m128_f32;
					rot[0] = q.x;
					rot[1] = q.y;
					rot[2] = q.z;
					rot[3] = q.w;
					pos[0] = t.x;
					pos[1] = t.y;
					pos[2] = t.z;
				};
				for (const int i : { bones.spine[0], bones.spine[1], bones.spine[2], bones.neck, bones.head }) store(i);
				for (int s = 0; s < 2; ++s) {
					const int top = bones.arm[s].clavicle;
					for (std::int32_t i = top; w[s] > 0.0f && i < numBones; ++i) {
						if (CastAim::Under(bones.rig, i, top)) store(i);
					}
				}
			}
			s_seen.time += dt;
			if (s_seen.frames > 0) s_seen.step = std::max(s_seen.step, std::abs(r.turn - s_seen.last));
			s_seen.last = r.turn;
			s_seen.root = done;
			++s_seen.frames;
			if (std::abs(r.turn) > std::abs(s_seen.turn)) s_seen.turn = r.turn;
			if (std::abs(r.shift) > std::abs(s_seen.shift)) s_seen.shift = r.shift;
			for (int s = 0; s < 2; ++s) {
				if (w[s] < s_seen.most[s] || w[s] <= 0.0f) continue;
				s_seen.most[s] = w[s];
				s_seen.side[s] = r.side[s];
			}
		}

		using FnClipActivate = void (*)(RE::hkbClipGenerator*, const RE::hkbContext&);
		using FnClipUpdate = void (*)(RE::hkbClipGenerator*, const RE::hkbContext&, float);
		using FnClipDeactivate = void (*)(RE::hkbClipGenerator*, const RE::hkbContext&);
		using FnClipGenerate = void (*)(RE::hkbClipGenerator*, const RE::hkbContext&, const HavokLayout::hkbGeneratorOutput**, HavokLayout::hkbGeneratorOutput&, float);
		using FnGraphUpdate = void (*)(RE::hkbBehaviorGraph*, const RE::hkbContext&, float);
		using FnGraphGenerate = void (*)(RE::hkbBehaviorGraph*, const RE::hkbContext&, const HavokLayout::hkbGeneratorOutput**, HavokLayout::hkbGeneratorOutput&, float);

		FnClipActivate g_origClipActivate{ nullptr };
		FnClipUpdate g_origClipUpdate{ nullptr };
		FnClipDeactivate g_origClipDeactivate{ nullptr };
		FnClipGenerate g_origClipGenerate{ nullptr };
		FnGraphUpdate g_origGraphUpdate{ nullptr };
		FnGraphGenerate g_origGraphGenerate{ nullptr };

		void CallClipActivate(RE::hkbClipGenerator* clip, const RE::hkbContext& ctx)
		{
			HavokCtxCall::Call(g_origClipActivate, clip, ctx);
		}
		void CallClipDeactivate(RE::hkbClipGenerator* clip, const RE::hkbContext& ctx)
		{
			HavokCtxCall::Call(g_origClipDeactivate, clip, ctx);
		}

		using FnStateMachineGenerate = void (*)(RE::hkbStateMachine*, const RE::hkbContext&, const HavokLayout::hkbGeneratorOutput**, HavokLayout::hkbGeneratorOutput&, float);
		FnStateMachineGenerate g_origStateMachineGenerate{ nullptr };

		std::array<std::atomic<const RE::hkbClipGenerator*>, 8> g_runClips{};

		void NoteRunClipStart(const RE::hkbClipGenerator* clip, const RE::hkbContext& ctx, const std::string& lower)
		{
			const int way = PlayerStep::RunClipWay(lower);
			for (int i = 0; i < 8; ++i) {
				if (i != way && g_runClips[i].load(std::memory_order_relaxed) == clip) g_runClips[i].store(nullptr, std::memory_order_relaxed);
			}
			if (way < 0 || ClipReplacer::IsFirstPersonProject(ctx)) return;
			const auto* bound = clip->binding ? clip->binding : (clip->animationControl ? clip->animationControl->binding : nullptr);
			if (!bound || !bound->animation) return;
			const std::string path = ClipReplacer::GetBoundAnimationName(ctx, clip->animationBindingIndex);
			PlayerStep::SetRunClip(way, path.empty() ? std::string(clip->animationName.c_str()) : path, bound->animation->duration);
			g_runClips[way].store(clip, std::memory_order_relaxed);
		}

		void NoteSneakGait(const RE::hkbClipGenerator* clip, const RE::hkbContext& ctx, const std::string& lower)
		{
			if (lower.find("sneak") == std::string::npos || ClipReplacer::IsFirstPersonProject(ctx)) {
				SneakRoll::ForgetGait(clip);
				return;
			}
			const auto* bound = clip->binding ? clip->binding : (clip->animationControl ? clip->animationControl->binding : nullptr);
			if (!bound || !bound->animation) return;
			const std::string path = ClipReplacer::GetBoundAnimationName(ctx, clip->animationBindingIndex);
			SneakRoll::NoteGait(clip, lower, path.empty() ? std::string(clip->animationName.c_str()) : path, bound->animation->duration);
		}

		struct BoneWeightArrayView
		{
			std::uint8_t header[0x30];
			float* data;
			std::int32_t size;
			std::uint32_t capacityAndFlags;
		};
		static_assert(offsetof(BoneWeightArrayView, size) == 0x38);
		struct BoneSwitchChildView
		{
			std::uint8_t header[0x30];
			void* generator;
			BoneWeightArrayView* boneWeight;
		};
		static_assert(offsetof(BoneSwitchChildView, boneWeight) == 0x38);
		struct BoneSwitchView
		{
			std::uint8_t header[0x50];
			void* defaultGenerator;
			BoneSwitchChildView** children;
			std::int32_t numChildren;
		};
		static_assert(offsetof(BoneSwitchView, children) == 0x58);

		using FnBoneSwitchGenerate = void (*)(RE::hkbGenerator*, const RE::hkbContext&, const HavokLayout::hkbGeneratorOutput**, HavokLayout::hkbGeneratorOutput&, float);
		FnBoneSwitchGenerate g_origBoneSwitchGenerate{ nullptr };

		using FnSpeedSamplerUpdate = void (*)(void*, const RE::hkbContext&, float);
		FnSpeedSamplerUpdate g_origSpeedSamplerUpdate{ nullptr };

		struct SprintStartHold
		{
			const void* mod{ nullptr };
			float value{ 0.0f };
			bool logged{ false };
		};
		std::atomic<std::int64_t> g_sprintClipAt[2]{};
		std::mutex g_sprintHoldMutex;
		SprintStartHold g_sprintHold[2];
		constexpr float kSprintBlend = 0.25f;

		void HoldSampledSpeed(const std::uint8_t* mod, float& sampled, bool first)
		{
			const auto startedAt = g_sprintClipAt[first ? 1 : 0].load();
			const auto since = std::chrono::steady_clock::now().time_since_epoch() - std::chrono::steady_clock::duration(startedAt);
			std::lock_guard lk(g_sprintHoldMutex);
			auto& h = g_sprintHold[first ? 1 : 0];
			if (h.mod != mod || startedAt == 0 || since >= std::chrono::duration<float>(kSprintBlend)) {
				h = { mod, sampled, false };
				return;
			}
			if (!h.logged && std::abs(sampled - h.value) > 1.0f) {
				h.logged = true;
				static std::atomic_int s_logged{ 0 };
				if (GetConfig().logDiagnostics && s_logged.fetch_add(1) < 40) {
					logger::info("Sprint start: the run keeps its speed {:.0f} while it fades out (the game's own value {:.0f}, graph state {}, {} person)",
						h.value, sampled, *reinterpret_cast<const std::int32_t*>(mod + 0x50), first ? "first" : "third");
				}
			}
			sampled = h.value;
		}

		void HookedSpeedSamplerUpdate(void* mod, const RE::hkbContext& ctx, float dt)
		{
			auto* actor = mod && GetConfig().enabled ? HolderActor(GetAnimGraph(ctx)) : nullptr;
			const bool player = actor && actor->IsPlayerRef();
			auto* at = static_cast<std::uint8_t*>(mod);
			float legs = player ? DualMounted::BlockLegSpeed() : -1.0f;
			if (player && legs < 0.0f) {
				ActorPoseRequest req{};
				if (const float run = DualMounted::RunLegSpeed(); run >= 0.0f && TryGetSnapshot(actor->GetFormID(), req) && TwoWeapons(req)) legs = run;
			}
			if (legs >= 0.0f) *reinterpret_cast<float*>(at + 0x58) = legs;
			g_origSpeedSamplerUpdate(mod, ctx, dt);
			if (player) HoldSampledSpeed(at, *reinterpret_cast<float*>(at + 0x5C), ClipReplacer::IsFirstPersonProject(ctx));
		}

		void ExtendBoneList(RE::hkbGenerator* gen, BoneWeightArrayView& list, std::int32_t numBones)
		{
			static std::mutex s_mutex;
			static std::map<std::vector<float>, std::unique_ptr<float[]>> s_lists;
			std::lock_guard lk(s_mutex);
			const std::int32_t size = list.size;
			if (size <= 0 || size >= numBones || !list.data) return;
			std::vector<float> weights(list.data, list.data + size);
			weights.resize(numBones, 0.0f);
			auto& kept = s_lists[weights];
			if (!kept) {
				kept = std::make_unique<float[]>(numBones);
				std::copy(weights.begin(), weights.end(), kept.get());
			}

			std::atomic_ref(list.data).store(kept.get(), std::memory_order_release);
			list.capacityAndFlags = 0x80000000u | static_cast<std::uint32_t>(numBones);
			std::atomic_ref(list.size).store(numBones, std::memory_order_release);
			static int s_logged = 0;
			if (GetConfig().logDiagnostics && s_logged++ < 60) {
				logger::info("Bone list extended: {} -> {} bones for '{}'", size, numBones, gen->name.c_str() ? gen->name.c_str() : "?");
			}
		}

		void HookedBoneSwitchGenerate(RE::hkbGenerator* gen, const RE::hkbContext& ctx, const HavokLayout::hkbGeneratorOutput** children,
			HavokLayout::hkbGeneratorOutput& output, float timeOffset)
		{
			const auto& cfg = GetConfig();
			const auto* tracks = gen && children && children[0] ? children[0]->tracks : nullptr;
			if (cfg.enabled && cfg.extendBoneLists && tracks && tracks->numTracks > 2) {
				const std::int32_t numBones = tracks->tracks[2].numData;
				const auto* view = reinterpret_cast<const BoneSwitchView*>(gen);
				if (numBones > 0 && numBones <= 1024 && view->children && view->numChildren > 0 && view->numChildren <= 64) {
					for (std::int32_t i = 0; i < view->numChildren; ++i) {
						auto* child = view->children[i];
						if (child && child->boneWeight && child->boneWeight->size > 0 && child->boneWeight->size < numBones) {
							ExtendBoneList(gen, *child->boneWeight, numBones);
						}
					}
				}
			}
			g_origBoneSwitchGenerate(gen, ctx, children, output, timeOffset);
		}
		std::atomic_bool g_finalPoseHookSeen{ false };

		constexpr const char* kSlideClip = "Animations\\VPC\\Slide\\slide.hkx";
		constexpr const char* kRollClips8[8] = {
			"Animations\\VPC\\Dodge\\roll_forward.hkx",
			"Animations\\VPC\\Dodge\\roll_forwardright.hkx",
			"Animations\\VPC\\Dodge\\roll_right.hkx",
			"Animations\\VPC\\Dodge\\roll_backwardright.hkx",
			"Animations\\VPC\\Dodge\\roll_backward.hkx",
			"Animations\\VPC\\Dodge\\roll_backwardleft.hkx",
			"Animations\\VPC\\Dodge\\roll_left.hkx",
			"Animations\\VPC\\Dodge\\roll_forwardleft.hkx",
		};
		constexpr const char* kStepClips8[8] = {
			"Animations\\VPC\\Dodge\\sidestep_forward.hkx",
			"Animations\\VPC\\Dodge\\sidestep_forwardright.hkx",
			"Animations\\VPC\\Dodge\\sidestep_right.hkx",
			"Animations\\VPC\\Dodge\\sidestep_backwardright.hkx",
			"Animations\\VPC\\Dodge\\sidestep_backward.hkx",
			"Animations\\VPC\\Dodge\\sidestep_backwardleft.hkx",
			"Animations\\VPC\\Dodge\\sidestep_left.hkx",
			"Animations\\VPC\\Dodge\\sidestep_forwardleft.hkx",
		};

		constexpr const char* kStepClipsPlayer8[8] = {
			"Animations\\VPC\\Dodge\\sidestep_forward_player.hkx",
			"Animations\\VPC\\Dodge\\sidestep_forwardright_player.hkx",
			"Animations\\VPC\\Dodge\\sidestep_right_player.hkx",
			"Animations\\VPC\\Dodge\\sidestep_backwardright_player.hkx",
			"Animations\\VPC\\Dodge\\sidestep_backward_player.hkx",
			"Animations\\VPC\\Dodge\\sidestep_backwardleft_player.hkx",
			"Animations\\VPC\\Dodge\\sidestep_left_player.hkx",
			"Animations\\VPC\\Dodge\\sidestep_forwardleft_player.hkx",
		};

		const char* StepClip(std::uint8_t d, bool isPlayer, bool firstPerson)
		{
			d %= 8;
			return (isPlayer && !firstPerson) ? kStepClipsPlayer8[d] : kStepClips8[d];
		}

		std::mutex g_dodgeFaultMutex;
		struct DodgeFault
		{
			std::string why;
			const RE::TESRace* race{ nullptr };
		};
		std::unordered_map<RE::FormID, DodgeFault> g_dodgeFaults;

		std::string FindClipFault(const RE::hkbContext& ctx, const RE::hkaAnimationBinding& binding, const BoneMaskCache& masks, std::int32_t numBones)
		{
			auto* anim = binding.animation.get();
			const std::int32_t n = anim->numberOfTransformTracks, nFloat = anim->numberOfFloatTracks, nMap = binding.transformTrackToBoneIndices.size();
			RE::hkQsTransform tracks[512];
			float floats[64]{};
			if (n <= 0 || n > std::ssize(tracks) || nFloat < 0 || nFloat > std::ssize(floats)) return std::format("it has {} tracks and {} numbers", n, nFloat);
			if (binding.blendHint.get() != RE::hkaAnimationBinding::BlendHint::kNormal) return "it is a clip to be added to another";
			if (!masks.isFirstPerson) {
				const std::span<const std::int16_t> map(nMap > 0 ? binding.transformTrackToBoneIndices.data() : nullptr, static_cast<std::size_t>(std::max(0, nMap)));
				if (const auto bone = DodgeCheck::WithoutTrack(map, n); !bone.empty()) return std::format("it has {} tracks and none for {}", n, bone);
				if (numBones < 40) return std::format("the body has {} bones", numBones);
			}
			SkeletonInfo sk{};
			GetSkeletonInfo(ctx, numBones, sk);
			for (int step = 0; step <= 4; ++step) {
				anim->SampleTracks(std::max(0.0f, anim->duration) * 0.25f * static_cast<float>(step), tracks, nFloat > 0 ? floats : nullptr, nullptr);
				for (std::int32_t i = 1; i < (nMap > 0 ? std::min(n, nMap) : n); ++i) {
					const auto bone = nMap > 0 ? binding.transformTrackToBoneIndices[i] : i;
					if (bone < 0 || bone >= std::min(numBones, DodgeCheck::kGameBones)) continue;
					const auto* at = tracks[i].translation.quad.m128_f32;
					if (DodgeCheck::Broken(at, tracks[i].rotation.vec.quad.m128_f32)) return std::format("bone {} has no valid place at {:.0f} %", bone, step * 25.0f);
					if (masks.isFirstPerson) continue;
					for (const auto& b : DodgeCheck::kBones) {
						if (b.index != bone || !DodgeCheck::Limb(b)) continue;
						const float length = BoneLength(tracks[i]), rest = sk.refPose ? BoneLength(sk.refPose[bone]) : 0.0f;
						if (DodgeCheck::WrongLength(b, length, rest)) return std::format("{} is {:.1f} long in it, {:.1f} in the skeleton", b.name, length, rest);
					}
				}
			}
			return {};
		}

		bool DodgeClipFits(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, const char* clip, std::int32_t numBones)
		{
			const auto* binding = ClipReplacer::FindLoadedAnimation(ctx, clip);
			if (!binding || !binding->animation) return true;
			struct Seen
			{
				const void* animation{ nullptr };
				float duration{ 0.0f };
				std::int32_t bones{ 0 };
				bool fits{ true };
			};
			static std::unordered_map<const void*, Seen> s_seen;
			std::lock_guard lk(g_dodgeFaultMutex);
			auto& seen = s_seen[binding];
			if (seen.animation != binding->animation.get() || seen.duration != binding->animation->duration || seen.bones != numBones) {
				const auto fault = FindClipFault(ctx, *binding, masks, numBones);
				seen = { binding->animation.get(), binding->animation->duration, numBones, fault.empty() };
				if (!fault.empty()) {
					g_dodgeFaults[req.formID] = { std::format("{}: {}", clip, fault) };
					logger::warn("Dodge: {} is not shown on {} ({} bones), {}. The game's own movement stays, no further dodges for this body", clip, req.isPlayer ? "the player" : "an NPC", numBones, fault);
				}
				if (s_seen.size() > 256) s_seen.clear();
				else return seen.fits;
				return fault.empty();
			}
			if (!seen.fits) g_dodgeFaults.try_emplace(req.formID, DodgeFault{ clip });
			return seen.fits;
		}

		void ApplyDodgePose(
			const RE::hkbContext& ctx,
			const ActorPoseRequest& req,
			const BoneMaskCache& masks,
			RE::hkQsTransform* pose,
			std::int32_t numBones)
		{
			const auto& cfg = GetConfig();
			if ((!cfg.dodgeEnabled && !req.dodgeIsSlide) || !req.dodgeActive || req.dodgeFromSneak || (req.dodgeIsStep && !masks.isFirstPerson)) return;

			if (req.dodgeIsSlide && req.dodgeToSneak && req.isPlayer && !masks.isFirstPerson && SlideRiseReady()) return;

			const std::uint8_t d = req.dodgeDir8 % 8;
			const char* relClip = req.dodgeIsSlide ? kSlideClip : req.dodgeUseRoll ? kRollClips8[d] : StepClip(d, req.isPlayer, masks.isFirstPerson);
			const auto* pack = req.dodgePackClip;
			if (pack && !req.isPlayer && !req.dodgeIsSlide && !masks.isFirstPerson) {
				auto* binding = ClipReplacer::FindLoadedAnimation(ctx, pack);
				if (binding && binding->animation) relClip = pack;
			}
			const float dur = std::max(0.15f, req.dodgeDuration);

			float sampleTime = req.dodgeElapsed;
			float normProg = -1.0f;
			float wFull = 1.0f;

			if (req.dodgeIsSlide) {
				constexpr float kSlideOut = 0.30f;
				normProg = std::clamp(req.dodgeElapsed / dur, 0.0f, 1.0f);
				const float wIn = std::clamp(req.dodgeElapsed / 0.10f, 0.0f, 1.0f);
				const float wOut = 1.0f - std::clamp((req.dodgeElapsed - (dur - kSlideOut)) / kSlideOut, 0.0f, 1.0f);
				wFull = std::clamp(wIn * wOut, 0.0f, 1.0f);
				wFull = wFull * wFull * (3.0f - 2.0f * wFull);
			} else if (req.dodgeUseRoll) {
				static constexpr float kRollLocalStart[8] = {
					0.150f, 0.175f, 0.150f, 0.175f, 0.140f, 0.175f, 0.150f, 0.175f
				};
				constexpr float kRollStopLocal = 0.866667f;
				constexpr float kExitBlendDur = 0.120f;

				const float windup = std::max(0.0f, req.dodgeWindup);
				const float rollEl = req.dodgeElapsed - windup;
				const float activeDur = std::max(0.10f, dur - windup - kExitBlendDur);
				const float playbackRate = (kRollStopLocal - kRollLocalStart[d]) / activeDur;
				sampleTime = rollEl < 0.0f
					? kRollLocalStart[d] * std::clamp(req.dodgeElapsed / std::max(0.01f, windup), 0.0f, 1.0f)
					: std::clamp(kRollLocalStart[d] + rollEl * playbackRate, 0.0f, 0.995f);

				const float wIn = std::clamp(req.dodgeElapsed / (windup > 0.0f ? 0.12f : 0.05f), 0.0f, 1.0f);

				const float wOut = (masks.isFirstPerson && rollEl >= activeDur)
					? (1.0f - std::clamp((rollEl - activeDur) / kExitBlendDur, 0.0f, 1.0f))
					: (!masks.isFirstPerson && req.dodgeBlendOutStart >= 0.0f)
					? (1.0f - std::clamp((req.dodgeElapsed - req.dodgeBlendOutStart) / std::max(0.05f, req.dodgeBlendOutDur), 0.0f, 1.0f))
					: 1.0f;
				wFull = std::clamp(wIn * wOut, 0.0f, 1.0f);
				wFull = wFull * wFull * (3.0f - 2.0f * wFull);
			} else {
				const float exitDur = 0.20f;
				const float exitStart = std::max(0.08f, dur - exitDur);
				const float wIn = std::clamp(req.dodgeElapsed / (req.isPlayer ? 0.10f : 0.18f), 0.0f, 1.0f);
				const float wOut = (req.dodgeElapsed >= exitStart)
					? (1.0f - std::clamp((req.dodgeElapsed - exitStart) / exitDur, 0.0f, 1.0f))
					: 1.0f;
				wFull = std::clamp(wIn * wOut, 0.0f, 1.0f);
				wFull = wFull * wFull * (3.0f - 2.0f * wFull);
				normProg = std::clamp(req.dodgeElapsed / dur, 0.0f, 1.0f);
			}

			if (wFull <= 0.001f) return;
			const auto failedRoll = [&] {
				if (req.dodgeGeneration && req.isPlayer && req.dodgeUseRoll && !req.dodgeIsSlide && !masks.isFirstPerson)
					Dodge::ReportPoseFailure(req.dodgeGeneration);
			};
			if (!DodgeClipFits(ctx, req, masks, relClip, numBones)) {
				failedRoll();
				return;
			}
			if (pack && relClip == pack) normProg = std::clamp(req.dodgeElapsed / dur, 0.0f, 1.0f);

			thread_local std::vector<std::uint8_t> tl_gameBones;
			tl_gameBones = masks.nonCamera1P;
			for (std::size_t i = DodgeCheck::kGameBones; i < tl_gameBones.size(); ++i) tl_gameBones[i] = 0;
			const std::vector<std::uint8_t>* sampleMask = masks.isFirstPerson ? nullptr : &tl_gameBones;

			const std::int16_t eye = masks.eyeIdx, look = masks.lookIdx;
			const bool withEye = req.dodgeIsSlide && masks.isFirstPerson && eye > 0 && look > 0 && eye < numBones && look < numBones;
			const auto eyeWas = withEye ? pose[eye].translation : decltype(pose->translation){};

			const bool still = masks.isFirstPerson && !cfg.cameraMovement;
			const std::int16_t view[3]{ eye, look, masks.camControlIdx };
			RE::hkQsTransform viewWas[3]{};
			for (int k = 0; k < 3; ++k) {
				if (still && view[k] > 0 && view[k] < numBones) viewWas[k] = pose[view[k]];
			}
			const bool sampled = SampleClipIntoPose(ctx, relClip, sampleTime, wFull, sampleMask, pose, numBones, normProg);
			if (!sampled) failedRoll();
			for (int k = 0; k < 3; ++k) {
				if (still && view[k] > 0 && view[k] < numBones) pose[view[k]] = viewWas[k];
			}
			if (withEye && !still && sampled && eyeWas.quad.m128_f32[2] > 50.0f) {
				for (int k = 0; k < 3; ++k) pose[look].translation.quad.m128_f32[k] += pose[eye].translation.quad.m128_f32[k] - eyeWas.quad.m128_f32[k];
			}
			if (cfg.logDiagnostics) {
				static std::mutex s_dodgeLogMutex;
				static std::unordered_map<std::string, std::chrono::steady_clock::time_point> s_dodgeLogged;
				const auto now = std::chrono::steady_clock::now();
				const std::string key = std::string(req.isPlayer ? "pc|" : "npc|") + (sampled ? "ok|" : "miss|") + relClip;
				bool doLog = false;
				{
					std::lock_guard lk(s_dodgeLogMutex);
					auto it = s_dodgeLogged.find(key);
					if (it == s_dodgeLogged.end() || now - it->second > std::chrono::seconds(5)) {
						s_dodgeLogged[key] = now;
						doLog = true;
					}
				}
				if (doLog) {
					if (sampled) {
						logger::info("Dodge animation sampled: {} ({})", relClip, req.isPlayer ? "player" : "NPC");
					} else {
						auto* b = ClipReplacer::FindLoadedAnimation(ctx, relClip);
						logger::warn("Dodge animation sample missed: {} ({}, binding={}, anim={})",
							relClip, req.isPlayer ? "player" : "NPC", b != nullptr, (b && b->animation) ? b->animation->numberOfTransformTracks : -1);
					}
				}
			}
		}

		bool WantSwimSwap(const ActorPoseRequest& req)
		{
			const auto& cfg = GetConfig();
			return cfg.enabled && cfg.underwaterCombat && cfg.drawnSwimAsSheathed && GetExternalMods().hasOAR &&
				req.isPlayer && req.isSwimming && req.playableRace && !req.isMounted;
		}

		bool SwimPackHas(const char* animation)
		{
			if (!PackOrder::OthersFirst() || !animation) return false;
			const auto name = LowerStr(animation);
			const auto slash = name.find_last_of("\\/");
			return PackOrder::Swims(slash == std::string::npos ? std::string_view(name) : std::string_view(name).substr(slash + 1));
		}

		bool ApplySwimSwapOnActivate(RE::hkbClipGenerator* clip, const RE::hkbContext& ctx, RE::Actor* actor)
		{
			if (!clip || !actor || !actor->IsPlayerRef()) return false;
			const auto slot = ClipReplacer::SwimSlotOf(clip->animationName.c_str(), ClipReplacer::IsFirstPersonProject(ctx));
			if (slot == ClipReplacer::SwimSlot::kNone) return false;
			const auto swimIdx = ClipReplacer::SwimSlotBinding(ctx, slot);
			if (swimIdx == 0xFFFF) return false;
			const auto home = ClipReplacer::HomeBinding(clip, ctx);
			if (home == 0xFFFF || ClipReplacer::IsSwimSlotBinding(ctx, home)) return false;
			ActorPoseRequest req{};
			const bool want = TryGetSnapshot(actor->GetFormID(), req) && WantSwimSwap(req) && !SwimPackHas(clip->animationName.c_str());

			const auto cur = clip->animationBindingIndex;
			clip->animationBindingIndex = want ? swimIdx : (ClipReplacer::IsSwimSlotBinding(ctx, cur) ? home : cur);
			std::unique_lock lk(g_mountedFastMutex);
			g_swimSwap[clip] = SwimSwapState{ slot, want, home };
			if (want && ClipReplacer::IsSprintSwimBinding(ctx, swimIdx)) {
				g_swimSprintClips.insert(clip);
			}
			return want;
		}

		void RefreshSwimSwap(RE::hkbClipGenerator* clip, const RE::hkbContext& ctx, RE::Actor* actor, const ActorPoseRequest& req)
		{
			SwimSwapState st{};
			{
				std::shared_lock lk(g_mountedFastMutex);
				if (g_swimSwap.empty()) return;
				const auto it = g_swimSwap.find(clip);
				if (it == g_swimSwap.end()) return;
				st = it->second;
			}
			const bool want = WantSwimSwap(req) && !SwimPackHas(clip->animationName.c_str());
			if (want == st.swapped || !g_origClipDeactivate || !g_origClipActivate) return;
			std::uint16_t target = want ? ClipReplacer::SwimSlotBinding(ctx, st.slot) : st.home;
			if (target == 0xFFFF) return;
			if (!want) target = ClipReplacer::DrawnSprintBinding(clip, ctx, actor, target);
			RequestGraphCrossFade(actor->GetFormID(), 0.25f);
			CallClipDeactivate(clip, ctx);
			clip->animationBindingIndex = target;
			CallClipActivate(clip, ctx);
			{
				std::unique_lock lk(g_mountedFastMutex);
				if (auto it = g_swimSwap.find(clip); it != g_swimSwap.end()) it->second.swapped = want;
				if (want && ClipReplacer::IsSprintSwimBinding(ctx, target)) {
					g_swimSprintClips.insert(clip);
				} else {
					g_swimSprintClips.erase(clip);
				}
			}
			if (GetConfig().logDiagnostics) {
				static std::atomic_int s_logged{ 0 };
				if (s_logged.fetch_add(1) < 200) {
					logger::info("Weapon-out swim: {} {} -> plays {}", clip->animationName.c_str(), want ? "into the water" : "out of the water",
						ClipReplacer::GetBoundAnimationName(ctx, clip->animationBindingIndex));
				}
			}
		}

		bool ApplyJumpFastSwap(RE::hkbClipGenerator* clip, const RE::hkbContext& ctx, RE::Actor* actor)
		{
			if (!clip || !actor || !actor->IsPlayerRef() || !clip->animationName.c_str()) return false;
			std::string base = clip->animationName.c_str();
			if (const auto sl = base.find_last_of("\\/"); sl != std::string::npos) base.erase(0, sl + 1);
			std::transform(base.begin(), base.end(), base.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			if (base != "mt_jumpfast.hkx" && base != "mt_jumpfastleft.hkx" && base != "mt_jumpfastright.hkx") return false;
			if (ClipReplacer::IsFirstPersonProject(ctx) || !PlainJumps::Animations()) return false;

			auto restoreHome = [&]() {
				std::string lb = ClipReplacer::GetBoundAnimationName(ctx, clip->animationBindingIndex);
				std::transform(lb.begin(), lb.end(), lb.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
				if (lb.find("vpc\\jump\\") != std::string::npos || lb == "animations\\mt_jump.hkx") {
					if (const auto home = ClipReplacer::HomeBinding(clip, ctx); home != 0xFFFF) clip->animationBindingIndex = home;
				}
			};
			ActorPoseRequest req{};
			const bool known = TryGetSnapshot(actor->GetFormID(), req);
			const auto* npc = actor->GetActorBase();
			const bool theirs = PackOrder::Has(base, npc && npc->IsFemale(), known && req.weaponOut);
			if (!GetConfig().enabled || !known || !req.playableRace || req.isMounted || theirs) {
				restoreHome();
				return false;
			}
			const char* variant = nullptr;
			if (!req.weaponOut) {
				variant = "sheathed";
			} else if (req.isWeaponDrawn && req.rightHandType >= 1 && req.rightHandType <= 4 && req.leftHandType == 0) {
				variant = "drawn";
			}
			static std::atomic_int s_logged{ 0 };
			const bool log = GetConfig().logDiagnostics && s_logged.load() < 60;
			if (variant) {
				const auto path = fmt::format("Animations\\VPC\\Jump\\{}\\{}", variant, base);
				if (const auto idx = ClipReplacer::CustomBindingIfLoaded(ctx, path); idx != 0xFFFF) {
					clip->animationBindingIndex = idx;
					if (log && s_logged.fetch_add(1) < 60) logger::info("Sprint jump arms: {} -> {}", clip->animationName.c_str(), path);
					return true;
				}

				if (const auto j = ClipReplacer::ProjectBinding(ctx, "Animations\\MT_Jump.hkx"); j != 0xFFFF) {
					clip->animationBindingIndex = j;
					if (log && s_logged.fetch_add(1) < 60) {
						logger::info("Sprint jump arms: {} -> Animations\\MT_Jump.hkx ({} not loaded yet)", clip->animationName.c_str(), path);
					}
					return true;
				}
			}
			if (log && s_logged.fetch_add(1) < 60) {
				logger::info("Sprint jump arms: {} keeps its clip (weapon state {}, right {}, left {})", clip->animationName.c_str(),
					req.weaponState, req.rightHandType, req.leftHandType);
			}

			restoreHome();
			return false;
		}

		bool TheirRunTakeOff(RE::hkbClipGenerator* clip, const RE::hkbContext& ctx, RE::Actor* actor)
		{
			if (!clip || !actor || !actor->IsPlayerRef() || !clip->animationName.c_str() || !PackOrder::OthersFirst() || !PlainJumps::Animations()) return false;
			const std::string_view name = clip->animationName.c_str();
			constexpr std::string_view kStanding = "mt_jump.hkx";
			if (name.size() < kStanding.size() || _strnicmp(name.data() + name.size() - kStanding.size(), kStanding.data(), kStanding.size()) != 0) return false;
			if (ClipReplacer::IsFirstPersonProject(ctx) || !g_origClipDeactivate) return false;
			const auto fast = ClipReplacer::ProjectBinding(ctx, "Animations\\MT_JumpFast.hkx"), home = ClipReplacer::HomeBinding(clip, ctx);
			if (fast == 0xFFFF || home == 0xFFFF) return false;
			ActorPoseRequest req{};
			const auto* npc = actor->GetActorBase();
			const bool run = TryGetSnapshot(actor->GetFormID(), req) && req.isMoving && req.playableRace && !req.isMounted && PackOrder::Has("mt_jumpfast.hkx", npc && npc->IsFemale(), req.weaponOut);
			if (run) clip->animationBindingIndex = fast;
			else if (clip->animationBindingIndex == fast) clip->animationBindingIndex = home;
			return run;
		}

		void ApplyRollWindupSpeed(RE::hkbClipGenerator* clip, RE::Actor* actor)
		{
			const float want = GetConfig().rollWindupSpeed;
			if (!clip || !actor || !actor->IsPlayerRef() || want <= 0.0f) return;
			const char* nm = clip->animationName.c_str();
			if (!nm || _strnicmp(nm, "Animations\\Roll_", 16) != 0) return;
			if (clip->startTime > 0.01f || clip->variableBindingSet) return;
			if (std::abs(clip->playbackSpeed - want) > 1e-4f) {
				static std::atomic<int> s_logged{ 0 };
				if (s_logged.fetch_add(1) < 20) {
					logger::info("Roll wind-up: {} ({}) playback speed {:.2f} -> {:.2f}", clip->name.c_str() ? clip->name.c_str() : "?", nm,
						clip->playbackSpeed, want);
				}
				clip->playbackSpeed = want;
			}
		}

		struct BlockHitTiming
		{
			float elapsed{ 0.0f };
			float peak{ 0.2f };
			float len{ 0.8f };
			float rise{ 0.085f };
			float recover{ 0.4f };
			float amp{ 1.0f };
			bool shield{ false };
		};
		std::unordered_map<const RE::hkbClipGenerator*, BlockHitTiming> g_blockHitTiming;

		float BlockHitPeakTime(std::string_view boundLower)
		{
			if (boundLower.find("left hand block hits") != std::string_view::npos ||
				boundLower.find("blockhit lefthand") != std::string_view::npos) return 0.167f;
			struct Peak { std::string_view file; float t; };
			static constexpr Peak kPeaks[] = {
				{ "1hm_blockhita.hkx", 0.167f }, { "1hm_blockhitb.hkx", 0.167f }, { "1hm_blockhit.hkx", 0.167f },
				{ "2hm_blockhita.hkx", 0.167f }, { "2hm_blockhitb.hkx", 0.200f }, { "2hm_blockhit.hkx", 0.367f },
				{ "2hw_blockhita.hkx", 0.167f }, { "2hw_blockhitb.hkx", 0.167f }, { "2hw_blockhit.hkx", 0.167f },
				{ "shd_blockhit_vara.hkx", 0.233f }, { "shd_blockhit_varb.hkx", 0.167f }, { "shd_blockhit.hkx", 0.400f },
				{ "tor_blockhitmt.hkx", 0.467f }, { "tor_blockhit.hkx", 0.200f }, { "bow_blockhit.hkx", 0.267f },
			};
			for (const auto& p : kPeaks) {
				if (boundLower.ends_with(p.file)) return p.t;
			}
			return 0.2f;
		}

		float HitRise(float strength, bool stagger)
		{
			return stagger ? 0.085f : std::lerp(0.062f, 0.075f, std::clamp(strength, 0.0f, 1.0f));
		}

		float BlockHitClipDt(BlockHitTiming& bt, const RE::hkbClipGenerator& clip, float dt, float freezeScale)
		{
			bt.elapsed += dt / std::max(0.05f, freezeScale);
			const float own = clip.playbackSpeed > 0.1f ? clip.playbackSpeed : 1.0f;
			const float el = bt.elapsed;
			const float r1 = bt.peak / std::max(0.01f, bt.rise), r2 = (bt.len - bt.peak) / std::max(0.05f, bt.recover);
			const float mid = 2.0f * r1 * r2 / std::max(0.01f, r1 + r2);
			const auto part = [](float u, float a, float b, float va, float vb) {
				const float u2 = u * u, u3 = u2 * u;
				return (2.0f * u3 - 3.0f * u2 + 1.0f) * a + (u3 - 2.0f * u2 + u) * va + (3.0f * u2 - 2.0f * u3) * b + (u3 - u2) * vb;
			};
			float target = 0.0f;
			if (el < bt.rise) {
				target = part(el / std::max(0.01f, bt.rise), 0.0f, bt.peak, bt.peak, mid * bt.rise);
			} else {
				const float u = (el - bt.rise) / std::max(0.05f, bt.recover);
				if (u >= 1.0f) {
					if (clip.localTime >= bt.peak && clip.localTime < bt.len) return std::max(dt, (bt.len - clip.localTime) / own + 0.001f);
					return dt;
				}
				target = part(u, bt.peak, bt.len, mid * bt.recover, 0.6f * r2 * bt.recover);
			}
			return std::max(0.0f, (target - clip.localTime) / own);
		}

		struct BlockedHit
		{
			std::chrono::steady_clock::time_point start{};
			float rise{ 0.065f };
			float back{ 10.0f };
			float pitch{ 0.0f };
			float side{ 0.0f };
			float jolt{ 0.0f };
			int lead{ 0 };
		};
		struct TorsoKick
		{
			std::array<BlockedHit, 4> hits{};
			float clock{ 0.0f };
			bool blade[2]{};
			int hands{ 2 };
			bool shaft{ false };
			int lead{ 0 };
			bool active{ false };
		};
		std::mutex g_torsoKickMutex;
		TorsoKick g_torsoKick;
		constexpr float kHitTail = 1.2f;

		float HitPulse(float t, float rise, float back)
		{
			if (t <= 0.0f) return 0.0f;
			if (t < rise) {
				const float u = std::pow(t / std::max(0.01f, rise), 0.8f);
				return u * u * (3.0f - 2.0f * u);
			}
			constexpr float kDamp = 0.7f, kSwing = 0.714143f;
			const float x = (t - rise) * back;
			return std::exp(-kDamp * x) * (std::cos(kSwing * x) + kDamp / kSwing * std::sin(kSwing * x));
		}

		float RattlePulse(float t)
		{
			if (t <= 0.0f) return 0.0f;
			const float u = t / 0.07f;
			return u * std::exp(1.0f - u);
		}

		std::array<float, 4> HitsNow(const TorsoKick& k, std::chrono::steady_clock::time_point now, float later)
		{
			std::array<float, 4> r{};
			float room = 1.0f;
			for (std::size_t i = 0; i < k.hits.size(); ++i) {
				const auto& h = k.hits[i];
				if (h.pitch <= 0.0f && h.jolt <= 0.0f) continue;
				const float t = std::chrono::duration<float>(now - h.start).count();
				if (t <= 0.0f || t >= kHitTail) continue;
				const float f = HitPulse(t, h.rise * later, h.back / later);
				r[i] = f * room;
				room *= 1.0f - 0.6f * std::clamp(f, 0.0f, 1.0f);
			}
			return r;
		}

		float BlockSide(RE::Actor* actor)
		{
			auto weaponType = [](RE::TESForm* f) -> int {
				auto* w = f ? f->As<RE::TESObjectWEAP>() : nullptr;
				return w ? static_cast<int>(w->GetWeaponType()) : -1;
			};
			RE::TESForm* left = actor->GetEquippedObject(true);
			RE::TESForm* right = actor->GetEquippedObject(false);
			const int lt = weaponType(left), rt = weaponType(right);
			const bool left1H = lt >= 1 && lt <= 4, right1H = rt >= 1 && rt <= 4;
			if (left && left->IsArmor()) return 1.0f;
			if (rt == 5 || rt == 6) return -0.6f;
			if (left1H && right1H) return 0.0f;
			if (left1H) return 1.0f;
			if (right1H) return -1.0f;
			return -0.5f;
		}

		int BlockHands(RE::Actor* actor, bool (&blade)[2], bool& shaft)
		{
			const auto weaponType = [](RE::TESForm* f) -> int {
				auto* w = f ? f->As<RE::TESObjectWEAP>() : nullptr;
				return w ? static_cast<int>(w->GetWeaponType()) : -1;
			};
			RE::TESForm* left = actor->GetEquippedObject(true);
			RE::TESForm* right = actor->GetEquippedObject(false);
			const int lt = weaponType(left), rt = weaponType(right);
			const bool left1H = lt >= 1 && lt <= 4, right1H = rt >= 1 && rt <= 4;
			blade[0] = left1H;
			blade[1] = rt >= 1 && rt <= 6;
			shaft = rt == 5 || rt == 6;
			if ((left1H && right1H) || (!left && !right)) return 0;
			if (right1H && left && left->Is(RE::FormType::Spell)) return 2;
			if (rt == 5 || rt == 6) return 2;
			if (left || rt == 7 || rt == 9) return 1;
			return 2;
		}

		void SetRecoilSide(TorsoKick& k, BlockedHit& hit, float side, RE::Actor* actor)
		{
			const bool directed = std::isfinite(side) && side != 0.0f;
			k.lead = directed ? (side > 0.0f ? 0 : 1) : 1 - k.lead;
			hit.lead = k.lead;
			if (k.hands == 0 || k.shaft) {
				hit.side = (k.lead == 0 ? 1.0f : -0.55f) * (directed ? std::min(std::abs(side), 1.0f) : 1.0f);
			} else {
				hit.side = std::clamp(directed ? side : BlockSide(actor), -1.0f, 1.0f);
			}
		}

		void StartTorsoKick(RE::Actor* actor, float strength, bool stagger, float side = 0.0f)
		{
			const auto& cfg = GetConfig();
			if (!actor) return;
			const float s = std::clamp(strength, 0.0f, 1.0f);
			const float angle = cfg.blockImpactTorso ? std::clamp(cfg.blockImpactTorsoAngle, 0.0f, 40.0f) : 0.0f;
			const float jolt = std::clamp(cfg.blockImpactJolt, 0.0f, 2.0f) * (0.85f + 0.45f * s) * (stagger ? 1.15f : 1.0f);
			if (angle <= 0.01f && jolt <= 0.01f) return;
			const auto now = std::chrono::steady_clock::now();
			std::lock_guard lk(g_torsoKickMutex);
			auto& k = g_torsoKick;

			if (k.active && now - k.hits[0].start < std::chrono::milliseconds(120)) return;
			const float deg = angle * (0.6f + 0.4f * s) * (stagger ? 1.25f : 1.0f);
			const float t = std::chrono::duration<float>(now - k.hits[0].start).count();
			const bool on = k.active && t < kHitTail;
			if (!on) k.hits = {};
			k.clock = on ? k.clock + t : std::fmod(k.clock + 0.37f, 10.0f);
			for (std::size_t i = k.hits.size() - 1; i > 0; --i) k.hits[i] = k.hits[i - 1];
			k.hands = BlockHands(actor, k.blade, k.shaft);
			auto& h = k.hits[0];
			h = {};
			h.start = now;
			h.rise = HitRise(strength, stagger);
			h.back = stagger ? 8.0f : std::lerp(10.5f, 8.5f, s);
			h.pitch = deg * (3.14159265f / 180.0f);
			SetRecoilSide(k, h, side, actor);
			h.jolt = jolt;
			k.active = true;
			if (cfg.logDiagnostics) {
				static constexpr const char* kHands[3] = { "each hand", "left arm", "both hands on one guard" };
				logger::info("Block torso kick: strength {:.2f}, lean back {:.1f} deg, {} shoulder thrown back, arms and hips {:.2f} ({}), there in {:.0f} ms{}",
					s, deg, h.side >= 0.0f ? "left" : "right", jolt, kHands[k.hands], h.rise * 1000.0f, on ? ", on top of the last hit" : "");
			}
		}

		bool CurrentHits(TorsoKick& k, std::chrono::steady_clock::time_point now)
		{
			std::lock_guard lk(g_torsoKickMutex);
			if (!g_torsoKick.active) return false;
			if (now - g_torsoKick.hits[0].start >= std::chrono::duration<float>(kHitTail)) {
				g_torsoKick.active = false;
				return false;
			}
			k = g_torsoKick;
			return true;
		}

		void ApplyMountedGuard(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			static MountedGuard::State s_state;
			static const void* s_skeleton = nullptr;
			static std::chrono::steady_clock::time_point s_last{};
			static int s_logs = 0;
			static bool s_full = false;
			static_assert(static_cast<int>(MountedBlock::Held::kStaff) == static_cast<int>(MountedGuard::Held::kStaff) && static_cast<int>(MountedBlock::Held::kTorch) == static_cast<int>(MountedGuard::Held::kTorch));
			if (masks.isFirstPerson) return;
			MountedBlock::Guard now{};
			const bool have = req.rideFree && req.playableRace && MountedBlock::GetGuard(now);
			if (!have && !s_state.Active()) return;
			const auto sample = std::chrono::steady_clock::now();
			if (!req.rideFree && sample - s_last > std::chrono::milliseconds(500)) {
				s_state = {};
				s_full = false;
				return;
			}
			float dt = std::chrono::duration<float>(sample - s_last).count();
			if (!(dt >= 0.0f && dt <= 0.1f)) dt = 1.0f / 60.0f;
			s_last = sample;
			SkeletonInfo sk{};
			if (!GetSkeletonInfo(ctx, numBones, sk) || !sk.parents || sk.numParents < numBones || std::exchange(s_skeleton, sk.refPose) != sk.refPose) {
				s_state = {};
				s_full = false;
				return;
			}
			MountedGuard::Set want;
			if (have && now.up) want = { now.arm, static_cast<MountedGuard::Held>(now.held), static_cast<MountedGuard::Held>(now.other) };
			const StepCore::V3 up{ now.tip[0], now.tip[1], std::sqrt(std::max(0.0f, 1.0f - now.tip[0] * now.tip[0] - now.tip[1] * now.tip[1])) };

			s_state.Step(want, have ? now.yaw / StepCore::kDeg : s_state.g.yaw, have ? up : s_state.g.up, now.quick || !req.rideFree, dt);
			if (!s_state.Active()) {
				s_full = false;
				return;
			}
			s_state.g.hit = 0.0f;
			if (TorsoKick k{}; CurrentHits(k, sample)) {
				const auto share = HitsNow(k, sample, 1.0f);
				for (std::size_t i = 0; i < k.hits.size(); ++i) s_state.g.hit += k.hits[i].jolt * share[i];
				s_state.g.hit = std::clamp(s_state.g.hit, -0.5f, 1.7f);
			}
			MountedGuard::Bones bones;
			bones.body = CastBones(masks, sk, numBones, req);
			for (int side = 0; side < 2; ++side) {
				bones.held[side] = masks.heldIdx[side];
				for (int k = 0; k < 2; ++k) {
					bones.upper[side][k] = masks.arm.twist[side][k];
					bones.fore[side][k] = masks.arm.twist[side][2 + k];
				}
			}
			thread_local std::vector<StepCore::Bone> tl_bones, tl_was, tl_rest, tl_work;
			const auto* partners = RiderPartners(ctx, sk, masks, numBones);
			if (!partners || std::ssize(masks.bodyBones) < numBones || !RestBones(sk, numBones, tl_rest)) return;
			ReadBones(pose, numBones, tl_was);
			tl_was[0] = {};
			tl_bones = tl_was;
			static const MountedGuard::Data s_data;
			MountedGuard::Result r;
			if (!MountedGuard::Apply(tl_bones.data(), tl_rest.data(), partners->data(), masks.bodyBones.data(), bones, s_state.g, s_data, tl_work, r)) return;
			const auto changed = [&](std::int32_t i) {
				const auto &a = tl_was[i].q, &b = tl_bones[i].q;
				return a.x != b.x || a.y != b.y || a.z != b.z || a.w != b.w;
			};
			for (std::int32_t i = 1; i < numBones; ++i) {
				const auto& q = tl_bones[i].q;
				if (changed(i) && (!IsValidPoseTransform(pose[i]) || !std::isfinite(q.x + q.y + q.z + q.w))) return;
			}
			for (std::int32_t i = 1; i < numBones; ++i) {
				const auto& q = tl_bones[i].q;
				if (changed(i)) pose[i].rotation.vec.quad = _mm_setr_ps(q.x, q.y, q.z, q.w);
			}
			const bool full = s_state.g.weight >= 1.0f && s_state.g.reins >= 1.0f;
			if (full && !std::exchange(s_full, full) && GetConfig().logDiagnostics && s_logs++ < 60) {
				const int a = s_state.g.set.arm, o = 1 - a;
				logger::info("Mounted block: {} arm in the guard, elbow {:.0f} deg, wrist {:.0f}, {:.1f} units short; the other hand: elbow {:.0f} deg, wrist {:.0f}, {:.1f} units short; look {:.0f} deg aside, chest {:.0f} -> {:.0f}",
					a == 0 ? "left" : "right", r.elbow[a], r.wrist[a], std::max(0.0f, r.shortBy[a]), r.elbow[o], r.wrist[o], std::max(0.0f, r.shortBy[o]), s_state.g.yaw, r.chest[0], r.chest[1]);
			}
			s_full = full;
		}

		void ApplyBlockTorsoKick(const RE::hkbContext& ctx, const BoneMaskCache& masks, float stand, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			using namespace ArmMath;
			TorsoKick k{};
			const auto now = std::chrono::steady_clock::now();
			if (!CurrentHits(k, now)) return;
			const auto body = HitsNow(k, now, 1.12f), hips = HitsNow(k, now, 1.3f);
			float pitch = 0.0f, twist = 0.0f, roll = 0.0f, give = 0.0f, sway = 0.0f;
			for (std::size_t i = 0; i < k.hits.size(); ++i) {
				const auto& h = k.hits[i];
				pitch += h.pitch * body[i];
				twist += 1.3f * h.side * h.pitch * body[i];
				roll -= 0.6f * h.side * h.pitch * body[i];
				if (h.pitch > 0.0f) {
					give += h.jolt * hips[i];
					sway -= h.side * h.jolt * hips[i];
				}
			}
			stand = std::clamp(stand, 0.0f, 1.0f);
			if (std::abs(pitch) < 1e-4f && std::abs(give) < 1e-3f) return;
			SkeletonInfo sk{};
			if (!GetSkeletonInfo(ctx, numBones, sk) || !sk.parents) return;
			ShiftBody(pose, numBones, sk, masks, { 6.0f * sway * stand, -11.0f * give * stand, -10.0f * give * stand });
			struct Share { std::int16_t bone; float pitch, twist, roll; };
			const Share shares[] = {
				{ masks.spineIdx[0], 0.30f, 0.30f, 0.30f },
				{ masks.spineIdx[1], 0.35f, 0.35f, 0.35f },
				{ masks.spineIdx[2], 0.35f, 0.35f, 0.35f },
				{ masks.headIdx, -0.45f, -0.65f, -0.30f },
			};
			for (const auto& s : shares) {
				if (s.bone <= 0 || s.bone >= numBones || !IsValidPoseTransform(pose[s.bone])) continue;
				Q4 parentQ{};
				if (const std::int32_t p = sk.parents[s.bone]; p >= 0) {
					Xf px{};
					if (!ModelTransform(pose, numBones, sk.parents, p, px)) continue;
					parentQ = px.q;
				}
				const Q4 r = Norm(Mul(AxisAngle({ 0.0f, 0.0f, 1.0f }, twist * s.twist), Mul(AxisAngle({ 0.0f, 1.0f, 0.0f }, roll * s.roll), AxisAngle({ 1.0f, 0.0f, 0.0f }, pitch * s.pitch))));

				StoreQ(pose[s.bone].rotation, Norm(Mul(Mul(Conj(parentQ), Mul(r, parentQ)), LoadQ(pose[s.bone].rotation))));
			}
		}

		void PoseBlockJolt(const TorsoKick& k, std::chrono::steady_clock::time_point now, float size, const SkeletonInfo& sk, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			using namespace ArmMath;
			constexpr float kDeg = 0.0174533f;
			const auto first = HitsNow(k, now, 1.0f), second = HitsNow(k, now, 1.2f);
			float shake = 0.0f, any = 0.0f;
			for (std::size_t i = 0; i < k.hits.size(); ++i) {
				const float t = std::chrono::duration<float>(now - k.hits[i].start).count();
				if (k.hits[i].jolt > 0.0f && t < kHitTail) shake = std::max(shake, size * k.hits[i].jolt * RattlePulse(t));
				any += std::abs(k.hits[i].jolt * first[i]) + std::abs(k.hits[i].jolt * second[i]);
			}
			if (any < 1e-3f && shake < 1e-3f) return;
			const float clock = k.clock + std::chrono::duration<float>(now - k.hits[0].start).count();
			struct Arm { std::int16_t upper, fore, hand; float side; };
			const Arm arms[2] = { { masks.arm.lUpperArm, masks.arm.lForearm, masks.arm.lHand, -1.0f }, { masks.rUpperArmIdx, masks.rForearmIdx, masks.rHandIdx, 1.0f } };
			Xf was[2]{};
			for (int h = 0; h < 2; ++h) {
				for (const std::int16_t b : { arms[h].upper, arms[h].fore, arms[h].hand }) {
					if (b <= 0 || b >= numBones || !IsValidPoseTransform(pose[b])) return;
				}
				if (!ModelTransform(pose, numBones, sk.parents, arms[h].hand, was[h])) return;
			}
			const auto wave = [&](float hz, float at) { return std::sin(6.2831853f * hz * clock + at); };
			const bool together = k.hands == 2 && (k.shaft || Len(Sub(was[0].t, was[1].t)) < 32.0f);

			const auto dropTip = [&](int h, float down) {
				const std::int16_t held = masks.heldIdx[h];
				Xf w{};
				if (!k.blade[h] || held <= 0 || held >= numBones || !ModelTransform(pose, numBones, sk.parents, held, w)) return AxisAngle({ 1.0f, 0.0f, 0.0f }, -down * kDeg);
				const V3 along = Rot(w.q, { 0.0f, 1.0f, 0.0f });
				const float flat = std::sqrt(along.x * along.x + along.y * along.y);
				if (flat < 0.2f) return AxisAngle({ 1.0f, 0.0f, 0.0f }, -down * kDeg);
				return AxisAngle({ along.y / flat * -1.0f, along.x / flat, 0.0f }, down * kDeg);
			};
			struct Blow { V3 push; float down, out, tilt; };

			const auto blow = [&](const BlockedHit& hit, int h) -> Blow {
				const float s = arms[h].side;
				if (k.hands == 0) return h == hit.lead ? Blow{ { 21.0f * s, -8.0f, -13.0f }, 26.0f, 70.0f, 0.0f } : Blow{ { 2.0f * s, -7.0f, -9.0f }, 22.0f, 8.0f, 0.0f };
				if (k.hands == 1) return { { -5.0f, -15.0f, -10.0f }, 18.0f, 0.0f, 12.0f };
				if (k.shaft) return { { -3.0f * hit.side, -4.0f, -11.0f }, 12.0f, 0.0f, -18.0f * hit.side };
				return { { together ? -4.0f * hit.side : 9.0f, -4.0f, -13.0f }, 30.0f, 14.0f, 0.0f };
			};
			const float tipShake = k.hands == 1 ? 3.0f : (k.hands == 0 ? 5.0f : 4.0f);
			struct Move { bool on; Q4 turn; V3 goal; };
			Move move[2]{};
			for (int h = 0; h < 2; ++h) {
				if (k.hands == 1 && h == 1) continue;
				if (k.hands == 2 && !together && h == 0) continue;
				const float o = k.hands == 0 && h == 1 ? 1.9f : 0.0f;
				V3 push{};
				float down = 0.0f, out = 0.0f, tilt = 0.0f;
				for (std::size_t i = 0; i < k.hits.size(); ++i) {
					const auto& hit = k.hits[i];
					const float f = size * hit.jolt * (k.hands == 0 && h != hit.lead ? second[i] : first[i]);
					if (f == 0.0f) continue;
					const Blow b = blow(hit, h);
					push = Add(push, Scale(b.push, f));
					down += b.down * f;
					out += b.out * f;
					tilt += b.tilt * f;
				}
				const V3 pivot = together ? Scale(Add(was[0].t, was[1].t), 0.5f) : was[h].t;
				const Q4 rattle = Mul(AxisAngle({ 0.0f, 1.0f, 0.0f }, tipShake * shake * wave(11.0f, 2.1f + o) * kDeg), AxisAngle({ 1.0f, 0.0f, 0.0f }, tipShake * shake * wave(12.5f, o) * kDeg));
				const Q4 drop = k.hands == 1 ? AxisAngle({ 1.0f, 0.0f, 0.0f }, -down * kDeg) : dropTip(together ? 1 : h, down);

				const Q4 aside = Mul(AxisAngle({ 0.0f, 0.0f, 1.0f }, out * (h == 0 && !together ? 1.0f : -1.0f) * kDeg), AxisAngle({ 0.0f, 1.0f, 0.0f }, tilt * kDeg));
				const Q4 turn = Norm(Mul(rattle, Mul(aside, drop)));
				const V3 jitter{ 0.8f * shake * wave(10.0f, 0.7f + o), 0.6f * shake * wave(13.0f, 1.3f + o), 0.8f * shake * wave(11.5f, o) };
				move[h] = { true, turn, Add(Add(Add(pivot, Rot(turn, Sub(was[h].t, pivot))), push), jitter) };
			}

			Xf head{};
			if (!masks.isFirstPerson && masks.headIdx > 0 && ModelTransform(pose, numBones, sk.parents, masks.headIdx, head)) {
				const V3 mid = Add(head.t, { 0.0f, 0.0f, 4.0f });
				const auto nearest = [&](const V3& at, const V3& along) {
					return Sub(Add(at, Scale(along, std::clamp(Dot(Sub(mid, at), along), 0.0f, 65.0f))), mid);
				};
				for (int h = 0; h < 2; ++h) {
					const std::int16_t held = masks.heldIdx[h];
					Xf w{};
					if (!move[h].on || !k.blade[h] || held <= 0 || held >= numBones || !ModelTransform(pose, numBones, sk.parents, held, w)) continue;
					const V3 along = Rot(w.q, { 0.0f, 1.0f, 0.0f });
					const V3 off = nearest(Add(move[h].goal, Rot(move[h].turn, Sub(w.t, was[h].t))), Rot(move[h].turn, along));
					const float gap = Len(off), room = std::min(13.0f, Len(nearest(w.t, along)));
					if (gap >= room || gap < 0.5f) continue;
					const V3 away = Scale(off, (room - gap) / gap);
					move[h].goal = Add(move[h].goal, away);
					if (together && h == 1) move[0].goal = Add(move[0].goal, away);
				}
			}
			for (int h = 0; h < 2; ++h) {
				Xf upper{}, fore{};
				if (!move[h].on || !ModelTransform(pose, numBones, sk.parents, arms[h].upper, upper) || !ModelTransform(pose, numBones, sk.parents, arms[h].fore, fore)) continue;
				SolveTwoBone(pose, numBones, sk, arms[h].upper, arms[h].fore, arms[h].hand, move[h].goal, KneePole(upper.t, fore.t, was[h].t), Norm(Mul(move[h].turn, was[h].q)), 0.02f);
			}
		}

		void ApplyBlockJolt(const RE::hkbContext& ctx, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			TorsoKick k{};
			const auto now = std::chrono::steady_clock::now();
			if (!CurrentHits(k, now)) return;
			SkeletonInfo sk{};
			if (k.hits[0].jolt <= 0.0f || !GetSkeletonInfo(ctx, numBones, sk) || !sk.parents) return;
			PoseBlockJolt(k, now, masks.isFirstPerson ? 0.55f : 1.0f, sk, masks, pose, numBones);
		}

		std::unordered_map<const RE::hkbClipGenerator*, bool> g_offGuardClips;

		void ApplyGuardHold(const ActorPoseRequest& req, const BoneMaskCache& masks, bool walking, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			static float s_weight[2]{};
			static std::chrono::steady_clock::time_point s_last[2]{};
			const int v = masks.isFirstPerson ? 1 : 0;
			const auto now = std::chrono::steady_clock::now();
			const float dt = std::clamp(std::chrono::duration<float>(now - s_last[v]).count(), 0.0f, 0.05f);
			s_last[v] = now;
			const auto oneHander = [](std::int8_t type) { return type >= 1 && type <= 4; };
			const auto left = req.leftHandType, right = req.rightHandType;
			const bool pair = (oneHander(left) && oneHander(right)) || (left == 0 && right == 0);
			const bool single = v == 0 && !pair && (left == 10 || left == 11 || right == 5 || right == 6 || oneHander(left) || oneHander(right));
			if (v == 0) {
				auto* pc = RE::PlayerCharacter::GetSingleton();
				const auto* st = pc ? pc->AsActorState() : nullptr;
				const bool stands = !walking && !req.isInAir && !req.isSwimming && !req.isMounted && !req.dodgeActive && !req.poseBusy && st && !st->IsSneaking();
				g_stand = std::clamp(g_stand + (stands ? dt : -dt) / 0.15f, 0.0f, 1.0f);
			}
			bool off = false;
			if ((pair || single) && req.isBlocking && !req.isAttacking && !req.poseBusy && !req.dodgeActive && !req.isSwimming) {
				std::shared_lock lk(g_mountedFastMutex);
				for (const auto& [clip, hit] : g_offGuardClips) off = off || pair || hit;
			}
			const auto& g = g_guard[v];
			auto& held = g_guardHeld[v];
			const bool have = std::ssize(g.pose) == numBones && now - g.at < std::chrono::seconds(6);
			if (v == 0 && !have) g_bash.w = 0.0f;
			const float bash = v == 0 ? Smooth01(g_bash.w) : 0.0f;
			s_weight[v] = std::clamp(s_weight[v] + (off && have ? dt / (pair ? 0.02f : 0.06f) : -dt / 0.15f), 0.0f, 1.0f);
			if ((s_weight[v] <= 0.0f && bash <= 0.0f) || std::ssize(g.pose) != numBones) {
				held.clear();
				return;
			}

			if (std::ssize(held) == numBones) {
				const float a = 1.0f - std::exp(-dt / 0.10f);
				for (std::int32_t i = 1; i < numBones; ++i) {
					if (!IsValidPoseTransform(g.pose[i]) || !IsValidPoseTransform(held[i])) continue;
					held[i].rotation = SlerpQuat(held[i].rotation, g.pose[i].rotation, a);
					for (int c = 0; c < 3; ++c) held[i].translation.quad.m128_f32[c] = std::lerp(held[i].translation.quad.m128_f32[c], g.pose[i].translation.quad.m128_f32[c], a);
				}
			} else {
				held = g.pose;
			}
			const float w = Smooth01(s_weight[v]), stand = v == 0 ? Smooth01(g_stand) : 0.0f;
			for (std::int32_t i = 1; i < numBones && i < std::ssize(masks.upperBody) && i < std::ssize(masks.nonCamera1P); ++i) {
				const bool arm = i < std::ssize(masks.armsOnly) && masks.armsOnly[i];
				if (!masks.upperBody[i] && (!masks.nonCamera1P[i] || stand <= 0.0f)) continue;
				if (!IsValidPoseTransform(held[i]) || !IsValidPoseTransform(pose[i])) continue;
				const float wb = arm ? std::max(w, bash) : masks.upperBody[i] ? std::max(w * g.torso, bash) : std::max(w, bash) * stand;
				pose[i].rotation = SlerpQuat(pose[i].rotation, held[i].rotation, wb);
				for (int c = 0; c < 3; ++c) pose[i].translation.quad.m128_f32[c] = std::lerp(pose[i].translation.quad.m128_f32[c], held[i].translation.quad.m128_f32[c], wb);
			}
			static std::atomic_int s_logged{ 0 };
			static bool s_was[2]{};
			if (s_was[v] != off) {
				s_was[v] = off;
				if (off && GetConfig().logDiagnostics && s_logged.fetch_add(1) < 40) {
					logger::info("Block: guard held through {} ({} person, standing {:.1f}, guard pose {} ms old)", pair ? "another weapon's block clip" : "the block hit", v ? "first" : "third", g_stand,
						std::chrono::duration_cast<std::chrono::milliseconds>(now - g.at).count());
				}
			}
		}

		struct HoldLeg
		{
			std::uint16_t walk{ 0xFFFF }, run{ 0xFFFF }, sprint{ 0xFFFF };
			bool forward{ false };
		};
		std::unordered_map<const RE::hkbClipGenerator*, HoldLeg> g_holdLegClips;

		bool MakeHoldLeg(const RE::hkbClipGenerator* clip, const RE::hkbContext& ctx, HoldLeg& leg)
		{
			const char* nm = clip ? clip->animationName.c_str() : nullptr;
			if (!nm || clip->variableBindingSet || std::abs(clip->playbackSpeed - 1.5f) > 0.01f) return false;
			std::string lower = nm;
			std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			const auto w = lower.find("_walk");
			if (lower.rfind("animations\\", 0) != 0 || w == std::string::npos || w < 12 || w > 16) return false;
			const std::string dir = lower.substr(w + 5);
			static constexpr std::string_view kDirs[] = { "forward.hkx", "forwardleft.hkx", "forwardright.hkx", "left.hkx", "right.hkx",
				"backward.hkx", "backwardleft.hkx", "backwardright.hkx" };
			if (std::find(std::begin(kDirs), std::end(kDirs), dir) == std::end(kDirs)) return false;
			std::string type = std::string(nm).substr(0, w);
			leg.walk = ClipReplacer::HomeBinding(clip, ctx);

			const auto files = [] {
				static const bool s_there = RE::BSResourceNiBinaryStream("meshes\\actors\\character\\animations\\2hw_walkforward.hkx").good();
				return s_there;
			};
			if (lower.compare(11, w - 11, "2hw") == 0 && (leg.walk == 0xFFFF || !files())) {
				type = "Animations\\2HM";
				leg.walk = ClipReplacer::ProjectBinding(ctx, type + "_Walk" + dir);
			}
			leg.run = ClipReplacer::ProjectBinding(ctx, type + "_Run" + dir);
			leg.forward = dir == "forward.hkx";
			if (leg.forward) {
				for (const char* cand : { "Animations\\MT_SprintForwardSword.hkx", "Animations\\2HM_SprintForwardSword.hkx", "Animations\\MT_SprintForward.hkx" }) {
					leg.sprint = ClipReplacer::ProjectBinding(ctx, cand);
					if (leg.sprint != 0xFFFF) break;
				}
			}
			return leg.walk != 0xFFFF;
		}

		std::uint16_t HoldLegTarget(const HoldLeg& leg)
		{
			const int gait = GetConfig().enabled ? DualMounted::HoldGait() : 0;
			if (gait == 1 && leg.run != 0xFFFF) return leg.run;
			return leg.walk;
		}

		void ApplyHoldLegsOnActivate(RE::hkbClipGenerator* clip, const RE::hkbContext& ctx, RE::Actor* actor)
		{
			HoldLeg leg{};
			if (!actor || !actor->IsPlayerRef() || ClipReplacer::IsFirstPersonProject(ctx) || !MakeHoldLeg(clip, ctx, leg)) return;
			clip->animationBindingIndex = HoldLegTarget(leg);
			std::unique_lock lk(g_mountedFastMutex);
			g_holdLegClips[clip] = leg;
		}

		float RefreshHoldLegs(RE::hkbClipGenerator* clip, const RE::hkbContext& ctx, RE::Actor* actor)
		{
			HoldLeg leg{};
			{
				std::shared_lock lk(g_mountedFastMutex);
				if (g_holdLegClips.empty()) return 1.0f;
				const auto it = g_holdLegClips.find(clip);
				if (it == g_holdLegClips.end()) return 1.0f;
				leg = it->second;
			}
			const std::uint16_t target = HoldLegTarget(leg);
			if (clip->animationBindingIndex != target && g_origClipDeactivate && g_origClipActivate) {
				RequestGraphCrossFade(actor->GetFormID(), 0.20f);
				CallClipDeactivate(clip, ctx);
				clip->animationBindingIndex = target;
				CallClipActivate(clip, ctx);
				static std::atomic_int s_logged{ 0 };
				if (GetConfig().logDiagnostics && s_logged.fetch_add(1) < 120) {
					logger::info("Hold Attack legs: {} -> plays {}", clip->animationName.c_str(), ClipReplacer::GetBoundAnimationName(ctx, clip->animationBindingIndex));
				}
			}

			const float own = clip->playbackSpeed > 0.1f ? clip->playbackSpeed : 1.0f;
			const float speed = DualMounted::HoldMoveSpeed();
			if (float rate = 1.0f; target == leg.walk && HoldStrideRate(clip, rate)) return rate / own;
			if (target == leg.walk) return std::clamp(speed / 165.0f, 0.6f, 1.6f);
			return std::clamp(speed / (target == leg.sprint ? 500.0f : 370.0f), 0.5f, 1.5f) / own;
		}

		std::atomic<const RE::hkbClipGenerator*> g_bowRunClip{ nullptr };
		std::atomic<float> g_bowRunPhase{ 0.0f };
		std::atomic<std::int64_t> g_bowRunPhaseAt{ 0 };

		bool ApplySprintPhaseMatch(RE::hkbClipGenerator* clip, const RE::hkbContext& ctx, RE::Actor* actor, float& savedStart, float& phaseOut)
		{
			if (!clip || !actor || !actor->IsPlayerRef() || !clip->animationName.c_str() || !GetConfig().enabled) return false;
			const auto fresh = [now = std::chrono::steady_clock::now().time_since_epoch()](std::int64_t stamp, int ms) {
				return now - std::chrono::steady_clock::duration(stamp) <= std::chrono::milliseconds(ms);
			};
			const bool ownLegs = fresh(g_holdSprintPhaseAt.load(), Grip::ChangesInSprint() ? 40 : 150), bowRun = !ownLegs && fresh(g_bowRunPhaseAt.load(), 60);
			const bool dualRun = !ownLegs && !bowRun && fresh(g_dualLegsRunAt.load(), 100);
			if (!ownLegs && !bowRun && !dualRun) return false;
			std::string lower = clip->animationName.c_str();
			std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			const auto endsWith = [&](std::string_view tail) { return lower.size() >= tail.size() && lower.compare(lower.size() - tail.size(), tail.size(), tail) == 0; };
			float offset = 0.0f;
			if (endsWith("dw_sprintforwardsword.hkx")) offset = 0.2f;
			else if (!(endsWith("2hm_sprintforwardsword.hkx") || endsWith("2hw_sprintforwardsword.hkx") || endsWith("bow_sprint.hkx") || endsWith("mt_sprintforward.hkx") || endsWith("mt_sprintforwardsword.hkx") ||
						 endsWith("torch_sprintforward.hkx") || endsWith("staffrightleft_sprint.hkx"))) return false;
			auto* b = ClipReplacer::FindLoadedAnimation(ctx, clip->animationName.c_str());
			const float dur = b && b->animation ? b->animation->duration : 0.6f;
			if (std::fabs(dur - 0.6f) > 0.05f) return false;
			if (bowRun && (!endsWith("bow_sprint.hkx") || ClipReplacer::IsFirstPersonProject(ctx))) return false;
			phaseOut = std::fmod((bowRun ? g_bowRunPhase.load() : dualRun ? g_dualLegsPhase.load() + 0.056f : g_holdSprintPhase.load()) + offset, 1.0f);
			savedStart = clip->startTime;
			clip->startTime = phaseOut * dur;
			return true;
		}

		struct SprintStride
		{
			std::atomic<const RE::hkbClipGenerator*> clip{ nullptr };
			std::atomic<const RE::hkaAnimation*> file{ nullptr };
			std::atomic<float> time{ 0.0f }, length{ 0.0f }, lead{ 0.0f };
			std::atomic<std::int64_t> at{ 0 }, began{ 0 };
			std::atomic<int> rank{ 0 };
		};
		SprintStride g_sprintStride[2];

		thread_local const RE::hkbClipGenerator* t_updating = nullptr;

		bool IsSprintLoop(const RE::hkbClipGenerator* clip, std::string_view lower)
		{
			return clip->mode != RE::hkbClipGenerator::PlaybackMode::kModeUserControlled &&
				(lower.ends_with("mt_sprintforward.hkx") || lower.ends_with("sprintforwardsword.hkx") ||
					lower.ends_with("magic_sprintforward.hkx") || lower.ends_with("staffrightleft_sprint.hkx"));
		}

		const RE::hkaAnimation* PlayingAnimation(const RE::hkbClipGenerator* clip)
		{
			const auto* bound = clip->binding ? clip->binding : (clip->animationControl ? clip->animationControl->binding : nullptr);
			return bound ? bound->animation.get() : nullptr;
		}

		float SprintLead(const RE::hkbClipGenerator* clip, const RE::hkbContext& ctx, float length)
		{
			if (std::fabs(length - 0.6f) > 0.05f || ClipReplacer::IsFirstPersonProject(ctx)) return 0.0f;
			const std::string path = LowerStr(ClipReplacer::GetBoundAnimationName(ctx, clip->animationBindingIndex));
			if (path.find("\\vpc-run\\l\\") != std::string::npos || path.find("\\vpc-run\\lf\\") != std::string::npos) return 0.5f;
			return path.ends_with("dw_sprintforwardsword.hkx") ? 0.2f : 0.0f;
		}

		bool SameStride(float time, float was, float lead, float length, float newLead, float& there)
		{
			if (!(was > 0.3f) || !(length > 0.3f)) return false;
			const float stride = std::min(was, length), times = std::max(was, length) / stride;
			if (std::fabs(times - std::round(times)) < 0.05f) there = Phase01((time + (newLead - lead) * stride) / length) * length;
			else there = Phase01(time / was + newLead - lead) * length;
			return true;
		}

		bool SprintGoesOn(const RE::hkbClipGenerator* clip, const RE::hkbContext& ctx, const RE::hkaAnimation* animation, float& start)
		{
			const auto& run = g_sprintStride[ClipReplacer::IsFirstPersonProject(ctx) ? 1 : 0];
			if (!animation || run.at.load() == 0 || SinceStamp(run.at) > std::chrono::milliseconds(100)) return false;
			return SameStride(run.time.load(), run.length.load(), run.lead.load(), animation->duration, SprintLead(clip, ctx, animation->duration), start);
		}

		void FollowSprintClip(const RE::hkbClipGenerator* clip, const RE::hkbContext& ctx, std::string_view lower, bool inStep)
		{
			const auto* animation = PlayingAnimation(clip);
			if (!animation) return;
			auto& run = g_sprintStride[ClipReplacer::IsFirstPersonProject(ctx) ? 1 : 0];

			const int rank = lower.ends_with("dw_sprintforwardsword.hkx") ? 0 : lower.ends_with("mt_sprintforward.hkx") ? 1 : 2;
			if (rank < run.rank.load() && run.clip.load() && SinceStamp(run.began) < std::chrono::milliseconds(5)) return;
			const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
			run.rank.store(rank);
			run.file.store(animation);
			run.length.store(animation->duration);
			run.lead.store(SprintLead(clip, ctx, animation->duration));
			run.time.store(std::max(0.0f, clip->localTime));
			run.at.store(inStep ? now : 0);
			run.began.store(now);
			run.clip.store(clip);
		}

		bool ApplyRunPhaseMatch(RE::hkbClipGenerator* clip, const RE::hkbContext& ctx, RE::Actor* actor, float& savedStart, float& phaseOut)
		{
			if (!clip || !actor || !actor->IsPlayerRef() || !clip->animationName.c_str() || !GetConfig().enabled) return false;
			if (SinceStamp(g_runCoverAt) > std::chrono::milliseconds(100)) return false;
			std::string lower = clip->animationName.c_str();
			std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			int gait = 0;
			if (MoveClipWay(lower, gait) < 0 || ClipReplacer::IsFirstPersonProject(ctx)) return false;
			const auto* b = ClipReplacer::FindLoadedAnimation(ctx, clip->animationName.c_str());
			if (!b || !b->animation || b->animation->duration < 0.3f || b->animation->duration > 3.0f) return false;
			phaseOut = g_runCoverPhase.load();
			savedStart = clip->startTime;
			clip->startTime = phaseOut * b->animation->duration;
			return true;
		}

		bool ApplyBashPhaseMatch(RE::hkbClipGenerator* clip, const RE::hkbContext& ctx, RE::Actor* actor, float& savedStart, float& phaseOut)
		{
			if (!clip || !actor || !actor->IsPlayerRef() || !clip->animationName.c_str() || !GetConfig().enabled) return false;
			if (g_bashStrideAt.load() == 0 || SinceStamp(g_bashStrideAt) > std::chrono::milliseconds(100)) return false;
			std::string lower = clip->animationName.c_str();
			std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			int kind = 0, gait = 0;
			if ((MoveClipWay(lower, gait) < 0 && BowMoveClipWay(lower, kind, gait) < 0) || ClipReplacer::IsFirstPersonProject(ctx)) return false;
			const auto* b = ClipReplacer::FindLoadedAnimation(ctx, clip->animationName.c_str());
			if (!b || !b->animation || b->animation->duration < 0.3f || b->animation->duration > 3.0f) return false;
			phaseOut = Phase01(g_bashStridePhase.load() + g_bashStrideDown[gait][0].load());
			savedStart = clip->startTime;
			clip->startTime = phaseOut * b->animation->duration;
			return true;
		}

		bool ApplyBowRedrawStart(RE::hkbClipGenerator* clip, RE::Actor* actor, float& savedStart)
		{
			if (!clip || !clip->animationName.c_str() || clip->startTime > 0.01f || SinceStamp(g_bowRedrawAt) > std::chrono::milliseconds(1500) || g_bowRedrawFrom.load() < 0.02f) return false;
			if (!actor || !actor->IsPlayerRef()) return false;
			std::string lower = clip->animationName.c_str();
			std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			if (!lower.ends_with("bow_drawlight.hkx")) return false;
			savedStart = clip->startTime;
			clip->startTime = g_bowRedrawFrom.load();
			return true;
		}

		void NoteOtherClip(const RE::hkbClipGenerator* clip, const RE::hkbContext& ctx, const std::string& lower, RE::FormID player)
		{
			if (!PackOrder::OthersFirst()) return;
			const bool first = ClipReplacer::IsFirstPersonProject(ctx);
			const auto has = [&](const char* s) { return lower.find(s) != std::string::npos; };
			const bool jump = !first && has("mt_jump"), sprint = !first && has("sprint") && !has("swim"), sneakAttack = !first && has("sneak") && has("attack");
			const bool ground = sprint || (!first && (has("_run") || has("_walk")));
			const bool bash = IsBashClip(lower) && !has("sprint"), dual = !first && has("dw1hm1hm_powerattack");
			if (!jump && !ground && !sneakAttack && !bash && !dual) return;
			const auto bound = ClipReplacer::GetBoundAnimationName(ctx, clip->animationBindingIndex);
			const bool other = PackOrder::Foreign(bound, first);
			if (dual) g_otherDual = other;
			if (bash) {
				static std::atomic_int s_hands[2]{ -1, -1 };
				ActorPoseRequest req{};
				const int hands = TryGetSnapshot(player, req) ? req.leftHandType * 64 + req.rightHandType : -1;
				auto& known = s_hands[first ? 1 : 0];
				if (other || !has("intro") || known.load() != hands) g_otherBash[first ? 1 : 0] = other;
				known = hands;
			}
			if (sprint) g_otherSprint = other;
			if (sneakAttack) g_otherSneakAttack = other;
			if (ground) {
				std::unique_lock lk(g_otherMutex);
				if (other) g_otherClips.insert(clip);
				else g_otherClips.erase(clip);
			}
			if (jump && PlainJumps::NoteClip(lower, other)) RequestGraphCrossFade(player, 0.2f);
			static std::mutex s_mutex;
			static std::unordered_set<std::string> s_logged;
			if (!other || !GetConfig().logDiagnostics) return;
			std::lock_guard lk(s_mutex);
			if (s_logged.size() < 80 && s_logged.insert(lower + bound).second) logger::info("Animation packs: {} is {}, VPC adds no pose of its own to it", clip->animationName.c_str(), bound);
		}

		float SwingRate(const ActorPoseRequest& req)
		{
			if (!req.playableRace || req.isMounted || req.isSwimming) return 1.0f;
			const auto& cfg = GetConfig();
			const auto right = req.rightHandType, left = req.leftHandType;
			const bool two = right == 5 || right == 6;
			const bool one = (right >= 1 && right <= 4) || (left >= 1 && left <= 4);
			const float bonus = two ? cfg.twoHandAttackBonus : one ? cfg.oneHandAttackBonus : 0.0f;
			return 1.0f + std::clamp(bonus, 0.0f, 60.0f) * 0.01f;
		}

		float MountedSwingRate(const ActorPoseRequest& req)
		{
			const auto& cfg = GetConfig();
			const auto right = req.rightHandType, left = req.leftHandType;
			const bool two = right == 5 || right == 6;
			const bool one = !two && ((right >= 1 && right <= 4) || (left >= 1 && left <= 4));
			return std::clamp(cfg.mountedAttackSpeedMult, 1.0f, 2.0f) * (one ? std::clamp(cfg.mountedOneHandSpeed, 0.5f, 1.5f) : 1.0f);
		}

		void HookedClipActivate(RE::hkbClipGenerator* clip, const RE::hkbContext& ctx)
		{
			FrameCost::Scope fc(FrameCost::kClipActivate);
			ForgetBashAndBowClips(clip);
			BeastCombat::ForgetSwing(clip);
			auto* ag = GetAnimGraph(ctx);
			auto* actor = HolderActor(ag);
			g_precisionRecoil.End(clip);
			if (clip && actor && actor->IsPlayerRef() && PrecisionRecoil::Matches(clip->name.c_str(), clip->animationName.c_str())) {
				g_precisionRecoil.Begin(clip, ag);
				if (GetConfig().logDiagnostics)
					logger::info("Precision recoil: original clip {}", clip->name.c_str() ? clip->name.c_str() : "");
				fc.Exclude([&] { CallClipActivate(clip, ctx); });
				return;
			}
			ApplyRollWindupSpeed(clip, actor);
			ClipReplacer::EvaluateClipReplacement(clip, ctx, actor);
			ApplyHoldLegsOnActivate(clip, ctx, actor);

			const bool theirRun = TheirRunTakeOff(clip, ctx, actor);
			const bool swimSwapped = theirRun || ApplySwimSwapOnActivate(clip, ctx, actor) || ApplyJumpFastSwap(clip, ctx, actor);
			if (clip && !swimSwapped) clip->animationBindingIndex = ClipReplacer::DrawnSprintBinding(clip, ctx, actor, clip->animationBindingIndex);
			float savedStart = 0.0f, matchPhase = 0.0f;
			const bool sprintMatched = ApplySprintPhaseMatch(clip, ctx, actor, savedStart, matchPhase);
			const bool runMatched = sprintMatched || ApplyRunPhaseMatch(clip, ctx, actor, savedStart, matchPhase);
			const bool phaseMatched = runMatched || ApplyBashPhaseMatch(clip, ctx, actor, savedStart, matchPhase);
			const bool gripRun = !theirRun && !phaseMatched && Grip::ChangesInSprint() && clip && actor && actor->IsPlayerRef() &&
				clip->animationName.c_str() && IsSprintLoop(clip, LowerStr(clip->animationName.c_str()));
			const float ownStart = gripRun ? clip->startTime : 0.0f;
			bool inStep = false;
			if (gripRun) {
				const auto* b = ClipReplacer::FindLoadedAnimation(ctx, ClipReplacer::GetBoundAnimationName(ctx, clip->animationBindingIndex));
				if (float start = 0.0f; b && SprintGoesOn(clip, ctx, b->animation.get(), start)) clip->startTime = start;
			}
			float savedDraw = 0.0f;
			const bool redraw = !phaseMatched && ApplyBowRedrawStart(clip, actor, savedDraw);
			float savedSwing = 0.0f;
			const bool wholeSwing = HoldGate::BeforeClipActivate(clip, ctx, savedSwing);
			fc.Exclude([&] {
				CallClipActivate(clip, ctx);
				if (float start = 0.0f; gripRun && (inStep = SprintGoesOn(clip, ctx, PlayingAnimation(clip), start)) && std::fabs(start - clip->startTime) > 0.01f) {
					CallClipDeactivate(clip, ctx);
					clip->startTime = start;
					CallClipActivate(clip, ctx);
				}
				if (!theirRun || PackOrder::Foreign(ClipReplacer::GetBoundAnimationName(ctx, clip->animationBindingIndex), false)) return;
				CallClipDeactivate(clip, ctx);
				clip->animationBindingIndex = ClipReplacer::HomeBinding(clip, ctx);
				CallClipActivate(clip, ctx);
			});
			if (gripRun) {
				clip->startTime = ownStart;
				static std::atomic_int s_logged{ 0 };
				if (inStep && GetConfig().logDiagnostics && s_logged.fetch_add(1) < 60) {
					logger::info("Grip in a sprint: {} -> {} goes on at {:.3f} s of its cycle ({} person)", clip->animationName.c_str(),
						ClipReplacer::GetBoundAnimationName(ctx, clip->animationBindingIndex), clip->localTime, ClipReplacer::IsFirstPersonProject(ctx) ? "first" : "third");
				}
			}
			if (wholeSwing) clip->startTime = savedSwing;
			const bool holdRelease = !wholeSwing && actor && actor->IsPlayerRef() && HoldClip::AfterActivate(clip, ctx);
			if (actor && actor->IsPlayerRef()) BeastCombat::NoteSwing(clip, ctx);
			if (redraw) {
				clip->startTime = savedDraw;
				static std::atomic_int s_redrawLogs{ 0 };
				if (GetConfig().logDiagnostics && s_redrawLogs.fetch_add(1) < 40) logger::info("Bow draw cancel: the next draw starts at the quiver, {:.2f} s into its clip", clip->localTime);
			}
			if (phaseMatched) {
				const float started = clip->localTime;
				clip->startTime = savedStart;
				if (GetConfig().logDiagnostics) {
					static std::atomic_int s_logged{ 0 };
					static std::atomic_int s_runLogged{ 0 };
					if (!runMatched) {
						static std::atomic_int s_bashLogged{ 0 };
						if (s_bashLogged.fetch_add(1) < 60) logger::info("Bash on the move: the game's {} started at {:.2f} of its stride (local time now {:.3f} s)", clip->animationName.c_str(), matchPhase, started);
					} else if (!sprintMatched) {
						if (s_runLogged.fetch_add(1) < 40) logger::info("Run after a power attack: the game's {} started at {:.2f} of its stride (local time now {:.3f} s)", clip->animationName.c_str(), matchPhase, started);
					} else if (s_logged.fetch_add(1) < 40) {
						logger::info("Sprint hand-over: {} started at {:.2f} of its cycle (VPC's legs at {:.2f}, bow run at {:.2f}; local time now {:.3f} s)",
							clip->animationName.c_str(), matchPhase, g_holdSprintPhase.load(), g_bowRunPhase.load(), started);
					}
				}
			}

			if (!actor || !actor->IsPlayerRef() || !clip || !clip->animationName.c_str()) return;
			std::string orig = clip->animationName.c_str();
			std::string lower = orig;
			std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			NoteOtherClip(clip, ctx, lower, actor->GetFormID());
			Movement::NoteSitClip(clip, lower);

			if (lower.find("jumpland") != std::string::npos) {
				g_playerLandClipAt.store(std::chrono::steady_clock::now().time_since_epoch().count());
			}

			if (lower.ends_with("bow_drawlight.hkx")) {
				g_bowDrawTime.store(clip->localTime);
				g_bowDrawClip.store(clip);
				g_bowDrawStartedAt.store(std::chrono::steady_clock::now().time_since_epoch().count());
			}

			if (lower.ends_with("bow_runforward.hkx") && !ClipReplacer::IsFirstPersonProject(ctx)) g_bowRunClip.store(clip);
			NoteRunClipStart(clip, ctx, lower);
			NoteSneakGait(clip, ctx, lower);
			NoteMoveClip(clip, ctx, lower, actor->GetFormID());
			NoteBashAndBowClips(clip, ctx, lower);

			if (lower.ends_with("_runforward.hkx") && !ClipReplacer::IsFirstPersonProject(ctx)) {
				const auto* bound = clip->binding ? clip->binding : (clip->animationControl ? clip->animationControl->binding : nullptr);
				if (bound && bound->animation && bound->animation->duration > 0.4f && bound->animation->duration < 1.1f) {
					std::string path = ClipReplacer::GetBoundAnimationName(ctx, clip->animationBindingIndex);
					{
						std::lock_guard lk(g_runPathMutex);
						g_runPath = path.empty() ? orig : path;
						g_runHands = RunHands(lower);
					}
					g_runLength.store(bound->animation->duration);
					g_runPhase.store(std::fmod(std::max(0.0f, clip->localTime) / bound->animation->duration, 1.0f));
					g_runPhaseAt.store(std::chrono::steady_clock::now().time_since_epoch().count());
					g_runClip.store(clip);
				}
			}

			if (lower.find("sprint") != std::string::npos) {
				DualMounted::NoteSprintClipStarted();
				if (clip != t_updating && IsSprintLoop(clip, lower)) FollowSprintClip(clip, ctx, lower, inStep);
				if (lower.find("swim") == std::string::npos && !inStep) {
					g_sprintClipAt[ClipReplacer::IsFirstPersonProject(ctx) ? 1 : 0].store(std::chrono::steady_clock::now().time_since_epoch().count());
				}
				if (ActorPoseRequest now{}; !ClipReplacer::IsFirstPersonProject(ctx) && TryGetSnapshot(actor->GetFormID(), now) && !now.isSwimming) NoteSprintBody(clip, ctx, now, lower);
				const bool dual = lower.ends_with("dw_sprintforwardsword.hkx");
				if (!ClipReplacer::IsFirstPersonProject(ctx) && (dual || lower.ends_with("2hm_sprintforwardsword.hkx") || lower.ends_with("2hw_sprintforwardsword.hkx") || lower.ends_with("mt_sprintforward.hkx") || lower.ends_with("mt_sprintforwardsword.hkx"))) {
					const auto* bound = clip->binding ? clip->binding : (clip->animationControl ? clip->animationControl->binding : nullptr);
					if (bound && bound->animation && std::fabs(bound->animation->duration - 0.6f) < 0.05f) {
						g_gameSprintOffset.store(dual ? 0.2f : 0.0f);
						g_gameSprintClip.store(clip);
					}
				}
			}

			if (GetConfig().leftAttackCombo && lower.find("_1stperson") == std::string::npos) {
				const auto slash = lower.find_last_of("\\/");
				const std::string base = slash == std::string::npos ? lower : lower.substr(slash + 1);
				static constexpr std::string_view kLeftClips[] = { "dw1hm1hm_attackright.hkx", "dwwalkforward_attackright.hkx",
					"dwrunforward_attackright.hkx", "dwwalkright_attackright.hkx", "dwrunright_attackright.hkx",
					"dwwalkleft_attackright.hkx", "dwrunleft_attackright.hkx", "dwrunback_attackright.hkx", "dwwalkback_attackright.hkx" };
				if (std::find(std::begin(kLeftClips), std::end(kLeftClips), base) != std::end(kLeftClips)) {
					std::string bound = ClipReplacer::GetBoundAnimationName(ctx, clip->animationBindingIndex);
					std::transform(bound.begin(), bound.end(), bound.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
					const bool vanillaFile = bound.empty() || (bound.ends_with(base) && bound.find("openanimationreplacer") == std::string::npos && !PackOrder::Foreign(bound));

					static std::chrono::steady_clock::time_point s_lastSwing{};
					static int s_count = 0;
					static bool s_second = false;
					bool second = false;
					bool newSwing = false;
					int count = 0;
					{
						std::lock_guard lk(g_leftComboMutex);
						if (g_leftFamilyActive.empty() || g_leftFamilyActive.contains(clip)) {
							const auto now = std::chrono::steady_clock::now();
							s_count = (now - s_lastSwing > std::chrono::milliseconds(3000)) ? 1 : s_count + 1;
							s_lastSwing = now;
							s_second = (s_count % 2) == 0;
							newSwing = true;
						}
						g_leftFamilyActive.insert(clip);
						second = s_second;
						count = s_count;
						if (second && vanillaFile) g_leftComboClips[clip] = base;
						else g_leftComboClips.erase(clip);
					}
					if (GetConfig().logDiagnostics && newSwing) {
						logger::info("Left swing #{}: {} ({}{})", count, base, second ? "second direction" : "vanilla",
							vanillaFile ? "" : ", replaced by OAR: no overlay");
					}
				}
			}

			{
				static std::atomic<std::int64_t> s_lastBashMs{ 0 };
				const auto nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
					std::chrono::steady_clock::now().time_since_epoch()).count();
				const bool firstPersonClip = lower.find("_1stperson") != std::string::npos ||
					ClipReplacer::GetBoundAnimationName(ctx, clip->animationBindingIndex).find("_1stperson") != std::string::npos;
				if (!firstPersonClip) {
					const bool bash = lower.find("shd_blockbash") != std::string::npos;
					if (bash || (lower.find("attack") != std::string::npos && lower.find("block") == std::string::npos)) {
						auto& at = !bash ? g_bashClips.off : lower.find("intro") != std::string::npos ? g_bashClips.intro :
							lower.ends_with("shd_blockbash.hkx") ? g_bashClips.strike : g_bashClips.off;
						at.store(std::chrono::steady_clock::now().time_since_epoch().count());
						if (&at == &g_bashClips.strike) g_bashClips.playing.store(clip);
					}
					if (IsBashClip(lower) && lower.find("intro") == std::string::npos) {
						s_lastBashMs.store(nowMs);
						g_bashStarts[1].fetch_add(1);
						g_bashStruck.store(std::chrono::steady_clock::now().time_since_epoch().count());
					} else if (IsBashClip(lower)) {
						g_bashStarts[0].fetch_add(1);
					} else if (lower.find("blockidle") != std::string::npos) {
						const auto since = nowMs - s_lastBashMs.load();
						if (s_lastBashMs.load() != 0 && since >= 0 && since < 1500) {
							s_lastBashMs.store(0);
							if (!WeaponBashIsOne()) RequestGraphCrossFade(actor->GetFormID(), 0.28f);
							if (GetConfig().logDiagnostics) logger::info("Parry: block idle restarted {} ms after the bash{}", since, WeaponBashIsOne() ? "" : ", blending 0.28 s");
						}
					}
				}
			}

			if (IsMountedAttackClip(lower)) {
				std::unique_lock lk(g_mountedFastMutex);
				g_mountedFastClips.insert(clip);
			}

			const char* nodeName = clip->name.c_str();
			if (GetConfig().smoothTransitions && (lower.ends_with("_idle.hkx") || lower.find("recoil") != std::string::npos) &&
				!ClipReplacer::IsFirstPersonProject(ctx) && !g_precisionRecoil.Owns(ag)) {
				const auto* graph = GetAnimGraph(ctx);
				std::lock_guard lock(g_holdRaiseMutex);
				NoteImpactClip(g_holdRaise.impact, graph, lower, nodeName ? nodeName : "", std::chrono::steady_clock::now());
				if (GetConfig().logDiagnostics && lower.find("recoil") != std::string::npos)
					logger::info("Two-handed contact: {} phase={} sameGraph={}", lower, static_cast<int>(g_holdRaise.phase), graph == g_holdRaise.graph);
			}
			if (nodeName && GetConfig().holdAttack) {
				const std::string_view nm{ nodeName };
				if (nm.starts_with("JLHA_") && nm.ends_with("_HoldPose")) {
					std::unique_lock lk(g_mountedFastMutex);
					g_chargeClips.insert(clip);
					g_chargeElapsed[clip] = 0.0f;
				}
			}

			{
				const bool isJlha = nodeName && std::string_view{ nodeName }.starts_with("JLHA_");
				const bool isMeleeAtk = (isJlha || lower.find("attack") != std::string::npos) &&
					lower.find("block") == std::string::npos && lower.find("bash") == std::string::npos &&
					lower.find("bow") == std::string::npos && lower.find("crossbow") == std::string::npos;
				if (isMeleeAtk || holdRelease) {
					ActiveAttack active{};
					if (!isJlha && !holdRelease && GetConfig().smoothTransitions && !ClipReplacer::IsFirstPersonProject(ctx))
						active.heavySlot = SwingSlot(lower, active.left);
					if (active.heavySlot >= 0 && GetConfig().logDiagnostics) {
						static std::atomic_uint logged{};
						if (logged.fetch_add(1) < 900)
							logger::info("Two-handed clip: third person {} slot={}", nodeName ? nodeName : "", active.heavySlot);
					}
					active.swing = holdRelease || lower.find("attack") != std::string::npos;
					if (!isJlha && !holdRelease && GetConfig().smoothLightChains && GetConfig().smoothTransitions &&
						PackOrder::OriginalLight(lower) && !ClipReplacer::IsFirstPersonProject(ctx)) {
						const auto bound = LowerStr(ClipReplacer::GetBoundAnimationName(ctx, clip->animationBindingIndex));
						const auto* binding = clip->binding ? clip->binding : (clip->animationControl ? clip->animationControl->binding : nullptr);
						const auto* animation = binding ? binding->animation.get() : nullptr;
						const auto* npc = actor->GetActorBase();
						const auto file = std::string_view(lower).substr(sizeof("animations\\") - 1);
						if (bound == lower && animation && animation->numberOfTransformTracks == 99 &&
							std::abs(animation->duration - 1.3f) < 0.002f && !PackOrder::Foreign(bound, false) &&
							!PackOrder::Has(file, npc && npc->IsFemale(), true)) {
							active.lightGraph = GetAnimGraph(ctx);
							active.forward = lower.find("fwd") != std::string::npos;
							active.left = lower.ends_with("attackleft.hkx");
							active.lightAt = std::chrono::steady_clock::now();
						}
					}

					if (holdRelease) active.releaseUntil = std::chrono::steady_clock::now() + std::chrono::seconds(4);
					std::unique_lock lk(g_mountedFastMutex);
					g_attackClips[clip] = active;
				}
			}

			if (lower.find("_blockhit") != std::string::npos || lower.find("_blockanticipate") != std::string::npos) {
				std::unique_lock lk(g_mountedFastMutex);
				g_offGuardClips[clip] = lower.find("_blockhit") != std::string::npos;
			}
			if (lower.find("_blockhit") != std::string::npos && GetConfig().blockImpactRecoil) {
				BlockHitTiming bt{};
				const RE::hkaAnimationBinding* bound = clip->binding;
				if (!bound && clip->animationControl) bound = clip->animationControl->binding;
				if (bound && bound->animation) {
					bt.len = std::max(0.1f, bound->animation->duration - clip->cropEndAmountLocalTime - clip->cropStartAmountLocalTime);
				}
				std::string boundName = ClipReplacer::GetBoundAnimationName(ctx, clip->animationBindingIndex);
				std::transform(boundName.begin(), boundName.end(), boundName.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
				bt.peak = std::min(BlockHitPeakTime(boundName.empty() ? lower : boundName), bt.len * 0.6f);
				Blocking::BlockImpact imp{};
				const bool have = Blocking::GetRecentBlockImpact(actor->GetFormID(), imp);
				const float s = have ? imp.strength : 0.5f;
				bt.rise = HitRise(s, imp.stagger);
				bt.recover = imp.stagger ? 0.36f : std::lerp(0.24f, 0.32f, s);

				bt.amp = imp.stagger ? 1.0f : std::clamp(0.65f + 0.35f * s / 0.9f, 0.65f, 1.0f);

				if (lower.find("shd_blockhit") != std::string::npos) {
					bt.amp *= 0.5f;
					bt.shield = true;
				}
				StartTorsoKick(actor, s, imp.stagger);
				{
					std::unique_lock lk(g_mountedFastMutex);
					g_blockHitTiming[clip] = bt;
				}
				if (GetConfig().logDiagnostics) {
					logger::info("Block recoil: {} -> {} (furthest pose at {:.3f} s of {:.3f}); strength {:.2f}{}: there in {:.0f} ms, "
								 "back in {:.2f} s, size {:.0f}%",
						orig, boundName.empty() ? "<unknown>" : boundName, bt.peak, bt.len, s, have ? "" : " (no hit recorded, default)",
						bt.rise * 1000.0f, bt.recover, bt.amp * 100.0f);
				}
			}
			if (lower.find("swimforward_sprint") != std::string::npos) {
				std::unique_lock lk(g_mountedFastMutex);
				g_swimSprintClips.insert(clip);
			}

			if (GetConfig().logDiagnostics) {
				const bool interesting = lower.find("recoil") != std::string::npos || lower.find("1hm_") != std::string::npos || lower.find("sprint") != std::string::npos ||
					lower.find("2hm_idle") != std::string::npos || lower.find("2hw_idle") != std::string::npos ||
					lower.find("jump") != std::string::npos || lower.find("dw_") != std::string::npos || lower.find("swim") != std::string::npos ||
						lower.find("block") != std::string::npos || lower.find("attack") != std::string::npos || lower.find("equip") != std::string::npos;
				if (interesting) {
					static std::atomic_int s_logged{ 0 };
					static std::string s_last;
					static std::mutex s_logMutex;
					const std::string bound = ClipReplacer::GetBoundAnimationName(ctx, clip->animationBindingIndex);
					ActorPoseRequest req{};
					const bool hasReq = TryGetSnapshot(actor->GetFormID(), req);
					const std::string key = orig + "|" + bound;
					std::lock_guard lk(s_logMutex);
					if (key != s_last && s_logged.load() < 20000) {
						s_last = key;
						s_logged.fetch_add(1);
						logger::info("Player clip: {} -> plays {} (drawn={} R={} L={} air={} swim={})", orig,
							bound.empty() ? "<unknown index>" : bound, hasReq && req.isWeaponDrawn,
							hasReq ? req.rightHandType : -9, hasReq ? req.leftHandType : -9, hasReq && req.isInAir, hasReq && req.isSwimming);
					}
				}
			}
		}

		bool WolfChangeStage(const char* path)
		{
			if (!path) return false;
			const std::string_view full(path);
			const auto name = full.substr(full.find_last_of("\\/") + 1);
			if ((name.size() != 13 && name.size() != 14) || _strnicmp(name.data(), "WW_Stage", 8) != 0) return false;
			if (name[8] < '1' || name[8] > '9') return false;
			if (name.size() == 14 && ((name[8] != '3' && name[8] != '4') || (name[9] != 'B' && name[9] != 'b'))) return false;
			return _stricmp(name.data() + name.size() - 4, ".hkx") == 0;
		}

		void HookedClipUpdate(RE::hkbClipGenerator* clip, const RE::hkbContext& ctx, float dt)
		{
			FrameCost::Scope fc(FrameCost::kClipUpdate);
			if (g_precisionRecoil.Playing(clip)) {
				const auto* outer = std::exchange(t_updating, clip);
				fc.Exclude([&] { g_origClipUpdate(clip, ctx, dt); });
				t_updating = outer;
				return;
			}
			auto* ag = GetAnimGraph(ctx);
			auto* actor = HolderActor(ag);
			ActorPoseRequest req{};
			const bool hasReq = actor && TryGetSnapshot(actor->GetFormID(), req);

			SprintStride* stride = nullptr;
			for (auto& run : g_sprintStride) if (clip && clip == run.clip.load(std::memory_order_relaxed)) stride = &run;
			const bool strideKept = stride && Grip::ChangesInSprint();

			if (hasReq && !strideKept && g_origClipDeactivate && g_origClipActivate) {
				ClipReplacer::RefreshActiveClipOnStateChange(
					clip, ctx, actor, req.stateEpoch, &CallClipDeactivate, &CallClipActivate);
			}
			if (hasReq && req.isPlayer) {
				RefreshSwimSwap(clip, ctx, actor, req);
			}

			bool chargeClip = false;
			bool attackClip = false, swingClip = false, heavyLeft = false;
			int heavySlot = -1;
			float clipDt = dt;
			if (hasReq && req.isPlayer) clipDt = dt * RefreshHoldLegs(clip, ctx, actor);
			{
				std::shared_lock lk(g_mountedFastMutex);
				if (hasReq && req.isPlayer && !g_attackClips.empty()) {
					const auto it = g_attackClips.find(clip);
					attackClip = it != g_attackClips.end();
					swingClip = attackClip && it->second.swing;
					if (attackClip) {
						heavySlot = it->second.heavySlot;
						heavyLeft = it->second.left;
					}
				}
				if (!g_mountedFastClips.empty() && g_mountedFastClips.contains(clip)) {
					const float rate = MountedSwingRate(req);
					clipDt = dt * rate;
					if (GetConfig().logDiagnostics && dt > 0.0f && clip->localTime < clip->cropStartAmountLocalTime + 0.002f && clip->animationName.c_str()) {
						static std::atomic_int s_logs{ 0 };
						if (s_logs.fetch_add(1) < 60) logger::info("Mounted melee speed: {} x{:.2f} (hands {}/{})", clip->animationName.c_str(), rate, req.rightHandType, req.leftHandType);
					}
				} else if (!g_chargeClips.empty() && g_chargeClips.contains(clip)) {
					chargeClip = true;
				} else if (auto bt = g_blockHitTiming.find(clip); bt != g_blockHitTiming.end()) {
					clipDt = BlockHitClipDt(bt->second, *clip, dt, actor ? Blocking::GetAnimFreezeScale(actor->GetFormID()) : 1.0f);
				} else if (!g_swimSprintClips.empty() && g_swimSprintClips.contains(clip)) {
					clipDt = dt * std::clamp(GetConfig().swimSprintAnimSpeed, 0.5f, 1.0f);
				}
			}

			if (attackClip && !chargeClip && GetConfig().enabled) {
				const float speed = swingClip ? SwingRate(req) : 1.0f;
				clipDt *= WaterAttackSpeed(req.submergeLevel) * speed;
				if (heavySlot >= 0 && !req.firstView && req.meleeWeapon && !g_precisionRecoil.Owns(ag) && (req.rightHandType == 5 || req.rightHandType == 6) &&
					(req.meleePhase == ActorPoseRequest::MeleePhase::swing || req.meleePhase == ActorPoseRequest::MeleePhase::draw ||
					 (req.meleePhase == ActorPoseRequest::MeleePhase::ready && (SwingPath::Released(req.poseTime) || SwingPath::Stopped(req.poseTime))))) {
					const auto* binding = clip->binding ? clip->binding : (clip->animationControl ? clip->animationControl->binding : nullptr);
					const float rate = clip->playbackSpeed * speed * WaterAttackSpeed(req.submergeLevel);
					std::lock_guard lock(g_holdRaiseMutex);
					auto& path = g_holdRaise.impact.path;
					if (path.selected < 0) {
						auto& tail = path.clips[heavySlot];
						CaptureSwing(tail, binding, ag, req, heavyLeft, rate);
						if (tail.seen == req.poseTime && tail.graph == ag && tail.weapon == req.meleeWeapon &&
							!g_holdRaise.impact.graph && req.meleePhase == ActorPoseRequest::MeleePhase::swing && clip->localTime >= 0.08f)
							path.strike = { ag, req.meleeWeapon, req.poseTime, heavyLeft, clip->localTime };
					}
				}
				if (GetConfig().logDiagnostics && speed > 1.0f && dt > 0.0f && clip->localTime < clip->cropStartAmountLocalTime + 0.002f && clip->animationName.c_str()) {
					static std::atomic_int s_logs{ 0 };
					if (s_logs.fetch_add(1) < 90) logger::info("Melee speed: {} x{:.2f}, air={}", clip->animationName.c_str(), speed, req.isInAir);
				}
			}
			if (attackClip && Blocking::IsAttackCancelBraking()) {
				clipDt = dt * 0.15f;
			} else if (chargeClip) {
				const float raise = GetConfig().holdRaiseTime;
				const float len = HoldClip::FitPose(clip, ctx);
				if (raise > 0.01f && len > 0.05f && hasReq && req.isPlayer && !ClipReplacer::IsFirstPersonProject(ctx)) {
					const float own = clip->playbackSpeed > 0.1f ? clip->playbackSpeed : 1.0f;
					if (clip->localTime < len - 0.02f) clipDt = (len - clip->localTime) / own;
				} else {
					clipDt = dt * std::clamp(GetConfig().powerChargeSpeed, 1.0f, 3.0f);
				}
			}
			if (!GetConfig().enabled) clipDt = dt;
			else if (GetConfig().fastWerewolfTransform && clip && actor && actor->IsPlayerRef() && WolfChangeStage(clip->animationName.c_str())) {
				clipDt *= 1.8f;
				if (GetConfig().logDiagnostics && clip->localTime <= 0.001f && dt > 0.0f) {
					static std::atomic_int s_stages{ 0 };
					if (s_stages.fetch_add(1) < 40) logger::info("Werewolf transformation: {} at 1.8x", clip->animationName.c_str());
				}
			}
			clipDt = BeastCombat::SwingDt(clip, clipDt);
			KeepBashTime(clip);
			if (clip && SneakRoll::Watches()) SneakRoll::MoveGait(clip, clip->localTime);
			const auto* outer = std::exchange(t_updating, clip);
			fc.Exclude([&] { g_origClipUpdate(clip, ctx, clipDt); });
			t_updating = outer;
			if (clip && SneakRoll::Watches()) SneakRoll::SeeGait(clip, clip->localTime);
			if (actor && actor->IsPlayerRef()) BeastFirstPerson::NoteClip(clip, ctx);
			TrackBashAndBowClips(clip);
			if (clip && clip == g_bowDrawClip.load(std::memory_order_relaxed)) {
				g_bowDrawTime.store(clip->localTime);
				g_bowDrawAt.store(std::chrono::steady_clock::now().time_since_epoch().count());
			}
			if (clip && clip == g_bowRunClip.load(std::memory_order_relaxed)) {
				const auto* bound = clip->binding ? clip->binding : (clip->animationControl ? clip->animationControl->binding : nullptr);
				if (bound && bound->animation && bound->animation->duration > 0.3f) {
					g_bowRunPhase.store(std::fmod(std::max(0.0f, clip->localTime) / bound->animation->duration, 1.0f));
					g_bowRunPhaseAt.store(std::chrono::steady_clock::now().time_since_epoch().count());
				}
			}

			struct Moving
			{
				float last{ -1.0f };
				int steps{ 0 };
				std::chrono::steady_clock::time_point at{};
				bool Step(float time)
				{
					const auto now = std::chrono::steady_clock::now();
					if (time != last) {
						steps = now - at < std::chrono::milliseconds(150) ? std::min(steps + 1, 2) : 1;
						last = time;
						at = now;
					}
					return steps >= 2 && now - at < std::chrono::milliseconds(40);
				}
			};
			static Moving s_run, s_sprint;
			if (clip && clip == g_runClip.load(std::memory_order_relaxed) && s_run.Step(clip->localTime)) {
				g_runPhase.store(std::fmod(std::max(0.0f, clip->localTime) / g_runLength.load(), 1.0f));
				g_runPhaseAt.store(std::chrono::steady_clock::now().time_since_epoch().count());
			}
			for (int gait = 0; clip && gait < 2; ++gait) {
				if (clip != g_moveClipPlaying[gait].load(std::memory_order_relaxed)) continue;
				static Moving s_move[2];
				const auto* bound = clip->binding ? clip->binding : (clip->animationControl ? clip->animationControl->binding : nullptr);
				if (!bound || !bound->animation || bound->animation->duration < 0.3f || !s_move[gait].Step(clip->localTime)) continue;
				g_moveClipPhase[gait].store(std::fmod(std::max(0.0f, clip->localTime) / bound->animation->duration, 1.0f));
				g_moveClipPhaseAt[gait].store(std::chrono::steady_clock::now().time_since_epoch().count());
			}
			for (int way = 0; clip && way < 8; ++way) {
				if (clip == g_runClips[way].load(std::memory_order_relaxed)) PlayerStep::NoteRunClip(way, clip->localTime);
			}
			if (stride && clip == stride->clip.load(std::memory_order_relaxed)) {
				if (const auto* file = PlayingAnimation(clip); file && file != stride->file.load()) {
					const float lead = SprintLead(clip, ctx, file->duration);

					if (float there = 0.0f; strideKept && SameStride(stride->time.load() + clipDt * clip->playbackSpeed, stride->length.load(), stride->lead.load(), file->duration, lead, there)) {
						clip->localTime = there;
						if (clip->animationControl) clip->animationControl->localTime = there;
						static std::atomic_int s_logged{ 0 };
						if (GetConfig().logDiagnostics && s_logged.fetch_add(1) < 30) logger::info("Grip in a sprint: {} got another file, goes on at {:.3f} s of it", clip->animationName.c_str(), there);
					}
					stride->file.store(file);
					stride->length.store(file->duration);
					stride->lead.store(lead);
				}
				stride->time.store(std::max(0.0f, clip->localTime));
				stride->at.store(std::chrono::steady_clock::now().time_since_epoch().count());
			}
			if (clip && clip == g_gameSprintClip.load(std::memory_order_relaxed) && s_sprint.Step(clip->localTime)) {
				g_gameSprintPhase.store(std::fmod(std::max(0.0f, clip->localTime) / 0.6f - g_gameSprintOffset.load() + 1.0f, 1.0f));
				g_gameSprintPhaseAt.store(std::chrono::steady_clock::now().time_since_epoch().count());
			}
		}

		void HookedClipDeactivate(RE::hkbClipGenerator* clip, const RE::hkbContext& ctx)
		{
			FrameCost::Scope fc(FrameCost::kClipDeactivate);
			if (g_precisionRecoil.End(clip)) {
				fc.Exclude([&] { CallClipDeactivate(clip, ctx); });
				return;
			}
			ClipReplacer::OnClipDeactivate(clip);
			Movement::ForgetSitClip(clip);
			BeastCombat::ForgetSwing(clip);
			if (clip == g_gameSprintClip.load(std::memory_order_relaxed)) g_gameSprintClip.store(nullptr);
			for (auto& run : g_sprintStride) {
				if (clip != t_updating && clip == run.clip.load(std::memory_order_relaxed)) run.clip.store(nullptr);
			}
			if (clip == g_runClip.load(std::memory_order_relaxed)) g_runClip.store(nullptr);
			if (clip == g_bowDrawClip.load(std::memory_order_relaxed)) g_bowDrawClip.store(nullptr);
			if (clip == g_bowRunClip.load(std::memory_order_relaxed)) g_bowRunClip.store(nullptr);
			if (clip == g_bashClips.playing.load(std::memory_order_relaxed)) g_bashClips.playing.store(nullptr);
			ForgetBashAndBowClips(clip);
			SneakRoll::ForgetGait(clip);
			for (auto& r : g_moveClipPlaying) {
				if (clip == r.load(std::memory_order_relaxed)) r.store(nullptr, std::memory_order_relaxed);
			}
			for (auto& r : g_runClips) {
				if (clip == r.load(std::memory_order_relaxed)) r.store(nullptr, std::memory_order_relaxed);
			}
			if (PackOrder::OthersFirst()) {
				std::unique_lock lk(g_otherMutex);
				g_otherClips.erase(clip);
			}
			{
				std::unique_lock lk(g_mountedFastMutex);
				g_mountedFastClips.erase(clip);
				g_holdLegClips.erase(clip);
				g_blockHitTiming.erase(clip);
				g_offGuardClips.erase(clip);
				g_chargeClips.erase(clip);
				g_attackClips.erase(clip);
				g_chargeElapsed.erase(clip);
				g_swimSprintClips.erase(clip);
				g_swimSwap.erase(clip);
			}
			{
				std::lock_guard lk(g_leftComboMutex);
				g_leftComboClips.erase(clip);
				g_leftFamilyActive.erase(clip);
			}
			fc.Exclude([&] { CallClipDeactivate(clip, ctx); });
		}

		std::atomic<float> g_leftFistTime{ 0.0f }, g_leftFistSpeed{ 1.0f };
		std::atomic<std::int64_t> g_leftFistAt{ 0 };
		std::atomic_bool g_leftFistFP{ false };
		struct LeftSwing
		{
			std::atomic<float> time{ 0.0f }, speed{ 1.0f };
			std::atomic<std::int64_t> at{ 0 };
		};

		LeftSwing g_leftSwing[2];

		void NoteLeftSwingClip(const RE::hkbClipGenerator* clip, RE::BShkbAnimationGraph* ag, const ActorPoseRequest& req)
		{
			static constexpr std::string_view kTail = "jlha_lh_attackpowerfwd.hkx";
			const char* name = clip->animationName.c_str();
			if (!name || clip->cropEndAmountLocalTime > 0.0f || clip->cropStartAmountLocalTime > 0.0f) return;
			const std::size_t len = std::strlen(name);
			if (len < kTail.size() || _strnicmp(name + len - kTail.size(), kTail.data(), kTail.size()) != 0) return;
			const RE::hkaAnimationBinding* bound = clip->binding;
			if (!bound && clip->animationControl) bound = clip->animationControl->binding;
			if (!bound || !bound->animation || std::abs(bound->animation->duration - 1.5f) > 0.02f) return;
			const char* project = ag ? ag->projectName.c_str() : nullptr;
			const bool first = project && LowerStr(project).find("firstperson") != std::string::npos;
			auto& swing = g_leftSwing[first ? 1 : 0];
			swing.time.store(clip->localTime);
			swing.speed.store(clip->playbackSpeed * SwingRate(req) * WaterAttackSpeed(req.submergeLevel));
			const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
			const auto last = swing.at.exchange(now);
			static std::atomic_int s_logs{ 0 };
			if (GetConfig().logDiagnostics && std::chrono::steady_clock::duration(now - last) > std::chrono::milliseconds(200) && s_logs.fetch_add(1) < 40) {
				logger::info("Left weapon power attack: travel matched to the right-hand swing from {:.2f} s of the {}-person clip", clip->localTime, first ? "first" : "third");
			}
		}

		void NoteLeftFistClip(const RE::hkbClipGenerator* clip, RE::BShkbAnimationGraph* ag)
		{
			static constexpr std::string_view kTail = "h2h_attackpowerforwardlefthand.hkx";
			const char* name = clip->animationName.c_str();
			if (!name || clip->cropEndAmountLocalTime > 0.0f || clip->cropStartAmountLocalTime > 0.0f) return;
			const std::size_t len = std::strlen(name);
			if (len < kTail.size() || _strnicmp(name + len - kTail.size(), kTail.data(), kTail.size()) != 0) return;
			const char* project = ag ? ag->projectName.c_str() : nullptr;
			g_leftFistFP.store(project && LowerStr(project).find("firstperson") != std::string::npos);
			g_leftFistTime.store(clip->localTime);
			g_leftFistSpeed.store(clip->playbackSpeed);
			g_leftFistAt.store(std::chrono::steady_clock::now().time_since_epoch().count());
		}

		void HookedClipGenerate(
			RE::hkbClipGenerator* clip,
			const RE::hkbContext& ctx,
			const HavokLayout::hkbGeneratorOutput** activeChildren,
			HavokLayout::hkbGeneratorOutput& output,
			float timeOffset)
		{
			FrameCost::Scope fc(FrameCost::kClipGenerate);
			if (g_precisionRecoil.Playing(clip)) {
				fc.Exclude([&] { g_origClipGenerate(clip, ctx, activeChildren, output, timeOffset); });
				return;
			}
			KeepBashTime(clip);
			fc.Exclude([&] { g_origClipGenerate(clip, ctx, activeChildren, output, timeOffset); });

			const auto& cfg = GetConfig();
			if (!cfg.enabled || !clip || !clip->animationName.c_str()) return;

			auto* ag = GetAnimGraph(ctx);
			auto* actor = HolderActor(ag);
			if (!actor || (g_precisionRecoil.active.load(std::memory_order_acquire) && actor->IsPlayerRef() && g_precisionRecoil.Owns(ag))) return;
			if (actor->IsPlayerRef()) NoteLeftFistClip(clip, ag);
			ActorPoseRequest req{};
			if (!TryGetSnapshot(actor->GetFormID(), req)) return;
			if (req.isPlayer && TwoWeapons(req)) NoteLeftSwingClip(clip, ag, req);

			RE::hkQsTransform* pose = nullptr;
			std::int32_t numBones = 0;
			if (!GetTrack2Pose(output, pose, numBones)) return;

			const auto masks = GetOrBuildMasks(ag);
			if (!masks || !masks->initialized) return;
			if (req.beastForm && !masks->isFirstPerson) {
				BeastCombat::NoteClip(clip->animationName.c_str());
				BeastJump::NoteClip(clip->animationName.c_str());
				BeastAttack::NoteClip(clip);
				return;
			}

			const std::string clipNm = LowerStr(clip->animationName.c_str());
			if (clipNm.find("paired") != std::string::npos || clipNm.find("killmove") != std::string::npos) return;
			if (req.isPlayer) CaptureGuardPose(masks->isFirstPerson, clipNm, pose, numBones);

			if (req.isPlayer && req.isSwimming && !masks->isFirstPerson && GetExternalMods().hasSvimex &&
				clipNm.find("sprint") != std::string::npos &&
				ClipReplacer::IsSprintSwimBinding(ctx, clip->animationBindingIndex)) {
				const RE::hkaAnimationBinding* stroke = clip->binding;
				if (!stroke && clip->animationControl) stroke = clip->animationControl->binding;
				if (stroke && stroke->animation && stroke->animation->duration > 0.05f) {
					const bool swapped = req.swimSprintTime >= 0.0f && clipNm.find("swimforward_sprint") == std::string::npos;
					const float t = swapped ? std::fmod(req.swimSprintTime, stroke->animation->duration) :
						std::max(0.0f, clip->localTime);
					if (swapped) SampleBindingIntoPose(stroke, t, 1.0f, &masks->validBoneMask, pose, numBones);
					if (cfg.swimSprintLegSpeed < 0.999f)
						SampleSprintKick(stroke, t, cfg.swimSprintLegSpeed, *masks, pose, numBones);
					if (cfg.logDiagnostics && FirstArmLog(swapped ? "swim-sprint-swap" : "swim-sprint-native"))
						logger::info("Sprint swim: synchronized stroke, drawn swap={}, duration {:.2f}", swapped, stroke->animation->duration);
					return;
				}
			}

			if (req.isPlayer) {
				float amp = 1.0f;
				bool shield = false;
				{
					std::shared_lock lk(g_mountedFastMutex);
					if (!g_blockHitTiming.empty()) {
						if (auto it = g_blockHitTiming.find(clip); it != g_blockHitTiming.end()) {
							amp = it->second.amp;
							shield = it->second.shield;
						}
					}
				}
				if (amp < 0.999f) {
					const RE::hkaAnimationBinding* bound = clip->binding;
					if (!bound && clip->animationControl) bound = clip->animationControl->binding;
					const auto& guard = g_guard[masks->isFirstPerson ? 1 : 0].pose;
					thread_local std::vector<RE::hkQsTransform> tl_hit;
					shield = shield && std::ssize(guard) == numBones;
					if (shield) tl_hit.assign(pose, pose + numBones);
					SampleBindingIntoPose(bound, clip->cropStartAmountLocalTime, 1.0f - amp,
						masks->isFirstPerson ? &masks->nonCamera1P : &masks->validBoneMask, pose, numBones);
					for (std::int32_t i = 1; shield && i < numBones && i < std::ssize(masks->upperBody); ++i) {
						if (!masks->upperBody[i] || !IsValidPoseTransform(guard[i]) || !IsValidPoseTransform(tl_hit[i])) continue;
						pose[i].rotation = SlerpQuat(guard[i].rotation, tl_hit[i].rotation, amp);
						for (int k = 0; k < 3; ++k) pose[i].translation.quad.m128_f32[k] = std::lerp(guard[i].translation.quad.m128_f32[k], tl_hit[i].translation.quad.m128_f32[k], amp);
					}
				}
			}

			const bool oarOwnsClips = !GetExternalMods().UseBuiltinClipReplacer();

			if (!oarOwnsClips && cfg.customJumpLanding && PlainJumps::Shown() && clipNm.find("jumpland") != std::string::npos && req.isMoving && !req.isInAir) {
				const float t = clip->localTime;
				const float w = std::clamp((t - 0.08f) / 0.22f, 0.0f, 1.0f);
				if (w > 0.01f) {
					SampleClipIntoPose(ctx, "Animations\\mt_runforward.hkx",
						std::fmod(t, 0.8f), w, &masks->lowerBody, pose, numBones);
				}
			}

			const bool locomotionClip = clipNm.find("_walk") != std::string::npos || clipNm.find("_run") != std::string::npos ||
				clipNm.find("sprint") != std::string::npos || clipNm.find("idle") != std::string::npos ||
				clipNm.find("swim") != std::string::npos || clipNm.find("turn") != std::string::npos;
			const bool equipClip = clipNm.find("equip") != std::string::npos;
			if (false && !masks->isFirstPerson && req.isSwimming && !req.dodgeActive && !locomotionClip &&
				(req.isWeaponDrawn || equipClip)) {
				const char* swimLegClip = req.isMoving
					? "Animations\\VPC\\Swim\\swim_move.hkx"
					: "Animations\\VPC\\Swim\\swim_idle.hkx";
				const float swimCycle = SwimLegCycle(ctx, swimLegClip, req.isMoving ? 1.5f : 2.9333f);
				SampleClipIntoPose(ctx, swimLegClip, std::fmod(req.swimClock, swimCycle), 1.0f, &masks->lowerBody, pose, numBones);
			}

			const float airPoseW = req.isPlayer ? req.airPoseWeight : (req.isInAir ? 1.0f : 0.0f);
			const float airAtkW = req.isPlayer ? req.airAttackLegWeight : (req.isInAir ? 1.0f : 0.0f);

			const bool aiming1P = masks->isFirstPerson && req.isPlayer && req.rightHandType == 7 && req.isAttacking;
			if (!aiming1P && !oarOwnsClips && (req.isInAir || airPoseW > 0.001f || airAtkW > 0.001f) && !req.isMounted && !req.isSwimming) {
				const bool combatClip = clipNm.find("attack") != std::string::npos || clipNm.find("bash") != std::string::npos || clipNm.find("block") != std::string::npos;
				const bool staleGroundLocomotion = clipNm.find("walk") != std::string::npos || clipNm.find("run") != std::string::npos || clipNm.find("sprint") != std::string::npos;
				if (cfg.jumpAttacks && combatClip) {
					if (airAtkW > 0.001f) {
						SampleClipIntoPose(ctx, "Animations\\mt_jumpfall.hkx",
							req.isPlayer ? req.airAttackLegTime : std::clamp(req.timeInAir, 0.0f, 0.43f), airAtkW, &masks->lowerBody, pose, numBones);
					}
				} else if (cfg.jumpSlideFix && PlainJumps::Shown() && staleGroundLocomotion && airPoseW > 0.001f && !DualMounted::IsHoldingAttack()) {
					SampleClipIntoPose(ctx, "Animations\\mt_jumpfall.hkx",
						std::clamp(req.isPlayer ? req.airPoseTime : req.timeInAir, 0.0f, 0.43f), airPoseW, &masks->nonCamera1P, pose, numBones);
				} else if (cfg.fallLegs && !cfg.jumpSlideFix && req.isPlayer && !masks->isFirstPerson && staleGroundLocomotion && airPoseW > 0.001f &&
					!DualMounted::IsHoldingAttack()) {
					thread_local std::vector<std::uint8_t> tl_airLegs;
					tl_airLegs = masks->lowerBody;
					if (masks->comIdx > 0 && masks->comIdx < std::ssize(tl_airLegs)) tl_airLegs[masks->comIdx] = 1;
					SampleClipIntoPose(ctx, "Animations\\mt_jumpfall.hkx", std::clamp(req.airPoseTime, 0.0f, 0.43f), airPoseW,
						&tl_airLegs, pose, numBones);
				}
			}

			if (req.isPlayer && req.drawnSprintOneSpell && !OtherClip(clip) && !req.isSwimming && !masks->isFirstPerson &&
				(clipNm == "animations\\male\\mt_sprintforward.hkx" || clipNm == "animations\\magic_sprintforward.hkx")) {
				const auto sheathed = ClipReplacer::FindSheathedSprint(ctx, actor);
				if (sheathed.index != 0xFFFF && clip->animationBindingIndex != sheathed.index) {
					const RE::hkaAnimationBinding* bound = clip->binding;
					if (!bound && clip->animationControl) bound = clip->animationControl->binding;
					float phase = -1.0f;
					if (bound && bound->animation && bound->animation->duration > 0.05f) {
						phase = std::clamp(std::fmod(std::max(0.0f, clip->localTime) / bound->animation->duration, 1.0f), 0.0f, 1.0f);
					}
					const bool sampled = SampleClipIntoPose(ctx, sheathed.path, clip->localTime, 1.0f, &masks->nonCamera1P, pose, numBones, phase);
					if (cfg.logDiagnostics) {
						const std::string boundName = ClipReplacer::GetBoundAnimationName(ctx, clip->animationBindingIndex);
						if (FirstArmLog(std::string("dsprint|") + (sampled ? "on|" : "wait|") + boundName)) {
							logger::info("Drawn sprint as sheathed: {} plays {} (one spell, one empty hand); {} {}", clip->animationName.c_str(),
								boundName, sampled ? "showing the pose of" : "waiting for", sheathed.path);
						}
					}
				}
			}

			if (req.calmArmWeight > 0.001f && !OtherClip(clip)) {
				const auto* bound = clip->binding ? clip->binding : (clip->animationControl ? clip->animationControl->binding : nullptr);
				ApplyCalmArm(ctx, bound, clip->localTime, clipNm, req, *masks, pose, numBones);
			}

			if (req.bowRunArmWeight > 0.001f && req.isPlayer && !masks->isFirstPerson && !OtherClip(clip) &&
				(clipNm.find("bow_run") != std::string::npos || clipNm.find("bow_walk") != std::string::npos)) {
				ApplyBowRunArm(*clip, req, *masks, pose, numBones);
			}

			if (req.isPlayer && !masks->isFirstPerson && GetConfig().leftAttackCombo) {
				std::string base;
				{
					std::lock_guard lk(g_leftComboMutex);
					if (auto it = g_leftComboClips.find(clip); it != g_leftComboClips.end()) base = it->second;
				}

				if (!base.empty() && clipNm.ends_with(base)) {
					const std::string comboPath = "Animations\\VPC\\LeftCombo\\" + base;
					SampleClipIntoPose(ctx, comboPath.c_str(), clip->localTime, 1.0f, &masks->upperBody, pose, numBones);
				}
			}

			if (req.isPlayer && !masks->isFirstPerson && req.isMounted && MountedLeftSwing::Active()) ApplyMountedLeftSwing(ctx, clipNm, clip->localTime, *masks, pose, numBones);

			if (req.isPlayer && (masks->isFirstPerson || !IsAdditivePose(output))) ApplyDodgePose(ctx, req, *masks, pose, numBones);
		}

		void HookedGraphUpdate(RE::hkbBehaviorGraph* graph, const RE::hkbContext& ctx, float dt)
		{
			g_origGraphUpdate(graph, ctx, dt);
		}

		void HookedGraphGenerate(
			RE::hkbBehaviorGraph* graph,
			const RE::hkbContext& ctx,
			const HavokLayout::hkbGeneratorOutput** activeChildren,
			HavokLayout::hkbGeneratorOutput& output,
			float timeOffset)
		{
			FrameCost::Scope fc(FrameCost::kGraphGenerate);
			fc.Exclude([&] { g_origGraphGenerate(graph, ctx, activeChildren, output, timeOffset); });

			const auto& cfg = GetConfig();
			if (!cfg.enabled) return;

			auto* ag = GetAnimGraph(ctx);
			auto* actor = HolderActor(ag);
			if (!actor || (g_precisionRecoil.active.load(std::memory_order_acquire) && actor->IsPlayerRef() && g_precisionRecoil.Owns(ag))) return;
			ActorPoseRequest req{};
			if (!TryGetSnapshot(actor->GetFormID(), req)) return;

			if (graph == ctx.character->behaviorGraph.get()) {
				ClipReplacer::ScheduleCustomClipPreload(*ag, actor->IsPlayerRef());
			}

			RE::hkQsTransform* pose = nullptr;
			std::int32_t numBones = 0;
			if (!GetTrack2Pose(output, pose, numBones)) return;

			const auto masks = GetOrBuildMasks(ag);
			if (!masks || !masks->initialized) return;

			if (masks->isFirstPerson || !IsAdditivePose(output)) ApplyDodgePose(ctx, req, *masks, pose, numBones);

			const bool rootGraph = graph == ctx.character->behaviorGraph.get();
			if (req.isPlayer && !masks->isFirstPerson && cfg.logDiagnostics) {
				static std::atomic_bool s_rootSeen{ false };
				if (rootGraph && !s_rootSeen.exchange(true)) logger::info("Pose engine: root graph generate runs through the hook (player, third person)");
			}

			if (!g_finalPoseHookSeen.load(std::memory_order_relaxed) &&
				!masks->isFirstPerson && req.swimLegWeight > 0.001f && !req.dodgeActive && !req.isMounted) {
				const char* swimLegClip = req.isMoving ? "Animations\\VPC\\Swim\\swim_move.hkx" : "Animations\\VPC\\Swim\\swim_idle.hkx";
				const float swimCycle = SwimLegCycle(ctx, swimLegClip, req.isMoving ? 1.5f : 2.9333f);
				const bool sampled = SampleClipIntoPose(ctx, swimLegClip, std::fmod(req.swimClock, swimCycle), req.swimLegWeight, &masks->lowerBody, pose, numBones);
				if (req.isPlayer && cfg.logDiagnostics) {
					static std::atomic_int s_logged{ 0 };
					static std::atomic<std::uint32_t> s_lastEpoch{ 0xFFFFFFFFu };
					if (s_lastEpoch.exchange(req.stateEpoch) != req.stateEpoch && s_logged.fetch_add(1) < 60) {
						logger::info("Swim legs: {} on the {} graph, weight {:.2f}, sampled={}", swimLegClip, rootGraph ? "root" : "nested",
							req.swimLegWeight, sampled);
					}
				}
			}

			if (graph == ctx.character->behaviorGraph.get() && req.shieldArmWeight > 0.001f) {
				ApplyShieldArmInAir(ctx, req, *masks, pose, numBones);
			}
			if (graph == ctx.character->behaviorGraph.get() && req.jumpArmWeight > 0.001f) {
				ApplySprintJumpArms(ctx, req, *masks, pose, numBones);
			}

			if (!g_finalPoseHookSeen.load(std::memory_order_relaxed) &&
				!masks->isFirstPerson && req.isSwimming && req.isWeaponDrawn && req.hasRightWeapon &&
				!req.isAttacking && !req.dodgeActive) {
				SampleClipIntoPose(ctx, "Animations\\1hm_idle.hkx", 0.0f, 1.0f, &masks->rightHandGrip, pose, numBones);
			}

			if (graph == ctx.character->behaviorGraph.get() && !actor->IsInKillMove()) {
				ApplyRootCrossFade(graph, req.formID, *masks, pose, numBones);
			}
		}

		void ApplyPlayerStep(const RE::hkbContext& ctx, RE::Actor* actor, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			static std::vector<RE::hkQsTransform> s_shown;
			if (!PlayerStep::Wanted() && !PlayerStep::PoseActive()) {
				s_shown.clear();
				return;
			}
			SkeletonInfo sk{};
			if (!req.playableRace || !GetSkeletonInfo(ctx, numBones, sk) || !sk.parents) return;
			PlayerStep::PoseContext c{};
			c.pose = pose;
			c.numBones = numBones;
			c.rig.n = numBones;
			c.rig.parent = sk.parents;
			c.rig.com = masks.comIdx;
			c.rig.pelvis = masks.pelvisIdx;
			for (int i = 0; i < 3; ++i) c.rig.spine[i] = masks.spineIdx[i];
			c.rig.neck = masks.neckIdx;
			c.rig.head = masks.headIdx;
			c.rig.thigh[0] = masks.lThighIdx;
			c.rig.thigh[1] = masks.rThighIdx;
			c.rig.calf[0] = masks.lCalfIdx;
			c.rig.calf[1] = masks.rCalfIdx;
			c.rig.foot[0] = masks.arm.lFoot;
			c.rig.foot[1] = masks.rFootIdx;
			c.rig.toe[0] = masks.lToeIdx;
			c.rig.toe[1] = masks.rToeIdx;
			c.rig.upperArm[0] = masks.arm.lUpperArm;
			c.rig.upperArm[1] = masks.rUpperArmIdx;
			c.valid = &masks.validBoneMask;
			c.camControl = masks.camControlIdx;
			c.shown = std::ssize(s_shown) == numBones ? s_shown.data() : nullptr;
			const auto& guard = g_guard[0];
			const bool guardFresh = std::chrono::steady_clock::now() - guard.at < std::chrono::milliseconds(100);
			c.guard = req.isBlocking && !req.isAttacking && guardFresh && std::ssize(guard.pose) == numBones ? guard.pose.data() : nullptr;
			c.right = req.rightHandType;
			c.left = req.leftHandType;
			c.drawn = req.isWeaponDrawn;
			c.attacking = req.isAttacking;
			c.inAir = req.isInAir;
			c.busy = req.poseBusy || req.isMounted || req.isSwimming;
			c.sample = [&](const char* path, float time, RE::hkQsTransform* out) { return SampleClipIntoPose(ctx, path, time, 1.0f, nullptr, out, numBones); };
			PlayerStep::ApplyPose(c);
			s_shown.assign(pose, pose + numBones);
		}

		void ApplySneakRoll(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			if (!SneakRoll::PoseActive() || !req.playableRace) return;
			SkeletonInfo sk{};
			if (!GetSkeletonInfo(ctx, numBones, sk) || !sk.parents) return;
			SneakRoll::PoseContext c{};
			c.pose = pose;
			c.numBones = numBones;
			c.valid = &masks.validBoneMask;
			c.all = &masks.bodyBones;
			c.grip[0] = &masks.leftHandGrip;
			c.grip[1] = &masks.rightHandGrip;
			const auto holds = [](std::int8_t type) { return type != 0 && type != 9; };
			c.holds[0] = req.leftHandType == 11 || (req.isWeaponDrawn && holds(req.leftHandType));
			c.holds[1] = req.isWeaponDrawn && holds(req.rightHandType);
			c.bow = req.isWeaponDrawn ? static_cast<std::int8_t>(g_handsNow.load(std::memory_order_relaxed)) : std::int8_t{ 0 };
			c.camControl = masks.camControlIdx;
			c.busy = req.poseBusy || req.isMounted || req.isSwimming;
			c.loose = req.isAttacking || req.isInAir;
			c.sample = [&](const char* path, float time, RE::hkQsTransform* out) { return SampleClipIntoPose(ctx, path, time, 1.0f, nullptr, out, numBones); };
			c.length = SwimLegCycle(ctx, "Animations\\SneakRun_ForwardRoll.hkx", 0.0f);
			if (masks.isFirstPerson) {
				if (GetConfig().cameraMovement) SneakRoll::ApplyEye(c, masks.eyeIdx, masks.lookIdx);
				return;
			}
			c.rig.n = numBones;
			c.rig.parent = sk.parents;
			c.rig.com = masks.comIdx;
			c.rig.pelvis = masks.pelvisIdx;
			for (int i = 0; i < 3; ++i) c.rig.spine[i] = masks.spineIdx[i];
			c.rig.neck = masks.neckIdx;
			c.rig.head = masks.headIdx;
			c.rig.thigh[0] = masks.lThighIdx;
			c.rig.thigh[1] = masks.rThighIdx;
			c.rig.calf[0] = masks.lCalfIdx;
			c.rig.calf[1] = masks.rCalfIdx;
			c.rig.foot[0] = masks.arm.lFoot;
			c.rig.foot[1] = masks.rFootIdx;
			c.rig.toe[0] = masks.lToeIdx;
			c.rig.toe[1] = masks.rToeIdx;
			c.rig.upperArm[0] = masks.arm.lUpperArm;
			c.rig.upperArm[1] = masks.rUpperArmIdx;
			SneakRoll::ApplyPose(c);
		}

		void ApplyStaffClear(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			if (!StaffClear::PoseActive() || !req.playableRace || req.poseTaken) return;
			SkeletonInfo sk{};
			if (!GetSkeletonInfo(ctx, numBones, sk) || !sk.parents) return;
			thread_local std::vector<std::uint8_t> tl_arm[2];
			tl_arm[0] = masks.armBonesL;
			tl_arm[1] = masks.armBonesR;
			if (masks.arm.lClav > 0 && masks.arm.lClav < std::ssize(tl_arm[0])) tl_arm[0][masks.arm.lClav] = 1;
			if (masks.arm.rClav > 0 && masks.arm.rClav < std::ssize(tl_arm[1])) tl_arm[1][masks.arm.rClav] = 1;
			StaffClear::PoseContext c{};
			c.pose = pose;
			c.numBones = numBones;
			c.arm[0] = &tl_arm[0];
			c.arm[1] = &tl_arm[1];
			c.hand[0] = masks.arm.lHand;
			c.hand[1] = masks.rHandIdx;
			c.held[0] = masks.heldIdx[0];
			c.held[1] = masks.heldIdx[1];
			c.ground = !req.isInAir;
			c.rig.n = numBones;
			c.rig.parent = sk.parents;
			c.rig.pelvis = masks.pelvisIdx;
			c.rig.spine[2] = masks.spineIdx[2];
			c.rig.neck = masks.neckIdx;
			c.rig.head = masks.headIdx;
			c.rig.thigh[0] = masks.lThighIdx;
			c.rig.thigh[1] = masks.rThighIdx;
			c.rig.calf[0] = masks.lCalfIdx;
			c.rig.calf[1] = masks.rCalfIdx;
			c.rig.foot[0] = masks.arm.lFoot;
			c.rig.foot[1] = masks.rFootIdx;
			c.rig.toe[0] = masks.lToeIdx;
			c.rig.toe[1] = masks.rToeIdx;
			c.sample = [&](const char* path, float time, float weight, const std::vector<std::uint8_t>& mask, RE::hkQsTransform* out) {
				return SampleClipIntoPose(ctx, path, time, weight, &mask, out, numBones);
			};
			StaffClear::ApplyPose(c);
		}

		void SoundPose(const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			using namespace ArmMath;
			for (std::int32_t i = 1; i < numBones && i < std::ssize(masks.validBoneMask); ++i) {
				if (!masks.validBoneMask[i] || IsValidPoseTransform(pose[i])) continue;
				auto& r = pose[i].rotation.vec.quad.m128_f32;
				auto& s = pose[i].scale.quad.m128_f32;
				const float len = r[0] * r[0] + r[1] * r[1] + r[2] * r[2] + r[3] * r[3];
				static std::atomic_int s_logs{ 0 };
				if (GetConfig().logDiagnostics && s_logs.fetch_add(1) < 40) logger::info("Pose made sound: bone {} had a turn of length {:.3f}, scale {:.2f} {:.2f} {:.2f}", i, std::sqrt(len), s[0], s[1], s[2]);
				if (std::isfinite(len) && len > 1e-6f) {
					for (int k = 0; k < 4; ++k) r[k] /= std::sqrt(len);
				}
				const auto in = [&](const std::vector<std::uint8_t>& m) { return i < std::ssize(m) && m[i] != 0; };
				for (int k = 0; k < 3 && !in(masks.rightHandGrip) && !in(masks.leftHandGrip); ++k) {
					if (!(s[k] > 0.05f && s[k] < 50.0f)) s[k] = 1.0f;
				}
			}
		}

		struct ChestLook
		{
			float lean{ 0.0f }, yaw{ 0.0f };
		};
		ChestLook g_chestLook[4];

		void LookAtChest(const RE::hkbContext& ctx, const BoneMaskCache& masks, const RE::hkQsTransform* pose, std::int32_t numBones, int k)
		{
			using namespace ArmMath;
			if (!GetConfig().logDiagnostics) return;
			SkeletonInfo sk{};
			Xf chest{}, rest{};
			if (!GetSkeletonInfo(ctx, numBones, sk) || !sk.parents || !sk.refPose || sk.numRef < numBones || !ModelTransform(pose, numBones, sk.parents, masks.spineIdx[2], chest) ||
				!ModelTransform(sk.refPose, numBones, sk.parents, masks.spineIdx[2], rest)) return;
			float yaw = 0.0f;
			const Q4 lean = LeanOf(Norm(Mul(chest.q, Conj(rest.q))), yaw);
			g_chestLook[k] = { 2.0f * std::acos(std::min(1.0f, std::abs(lean.w))) * 57.3f, yaw * 57.3f };
		}

		void ApplySteadyGuard(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			using namespace ArmMath;
			static WeaponBash::Ease s_ease;
			static std::vector<RE::hkQsTransform> s_shown, s_to;
			static Xf s_foot[2]{};
			static Q4 s_chest{};
			static bool s_known = false;
			static float s_left = 0.0f;
			static std::chrono::steady_clock::time_point s_last{}, s_open{};
			const auto now = std::chrono::steady_clock::now();
			const float dt = std::clamp(std::chrono::duration<float>(now - s_last).count(), 0.0f, 0.1f);
			if (now - s_last > std::chrono::milliseconds(200)) s_known = false;
			s_last = now;
			const auto& b = g_weaponBash;
			const auto oneHander = [](std::int8_t type) { return type >= 1 && type <= 4; };
			RecoveryLegs legs[2];
			SkeletonInfo sk{};
			Xf chest{};
			TorsoKick hit{};
			if (!GetConfig().smoothTransitions || !oneHander(req.leftHandType) || !oneHander(req.rightHandType) || !req.playableRace || req.poseBusy || req.isMounted || req.isSwimming || req.dodgeActive ||
				!GetRecoveryLegs(masks, numBones, legs) || !GetSkeletonInfo(ctx, numBones, sk) || !sk.parents || !ModelTransform(pose, numBones, sk.parents, masks.spineIdx[2], chest)) {
				s_known = false;
				s_left = 0.0f;
				return;
			}
			const bool home = b.part >= 2 && now - b.homeAt > std::chrono::milliseconds(250);
			if (home || (b.part == 0 && g_airGuardW >= 1.0f)) s_open = now;
			const bool watch = b.part != 1 && (b.part == 0 || home) && now - s_open < std::chrono::milliseconds(800) && IsGuardOrBash(req) && DualMounted::HoldGait() < 2 && !CurrentHits(hit, now);
			const float turned = 2.0f * std::acos(std::min(1.0f, std::abs(QDot(chest.q, s_chest)))) * 57.3f;
			const bool snap = s_known && watch && dt < 0.06f && turned > 3.0f + 250.0f * dt && std::ssize(s_shown) == numBones;
			s_chest = chest.q;
			if (snap) {
				static int s_logs = 0;
				if (GetConfig().logDiagnostics && s_logs++ < 60) {
					const auto& c = g_chestLook;
					logger::info("Guard snap held back: chest {:.0f} deg in {:.0f} ms; lean/turn graph {:.0f}/{:.0f}, air guard {:.0f}/{:.0f} (share {:.2f}), bash {:.0f}/{:.0f} (part {}), end before {:.0f}/{:.0f}; in the air {}, jump state {}, clips {}", turned, dt * 1000.0f,
						c[0].lean, c[0].yaw, c[1].lean, c[1].yaw, g_airGuardW, c[2].lean, c[2].yaw, b.part, c[3].lean, c[3].yaw, req.isInAir, req.inJumpState, b.wasOn);
				}
				if (s_left <= 0.0f || std::ssize(s_ease.off) != numBones) {
					s_ease = {};
					s_ease.off.assign(numBones, {});
				}
				s_left = 0.6f;
			}
			if (s_left > 0.0f && std::ssize(s_shown) == numBones && std::ssize(s_ease.off) == numBones) {
				s_to.assign(pose, pose + numBones);
				EasePose(s_ease, sk, masks, legs, s_to, s_shown, nullptr, s_foot, snap, snap, false, 12.0f, 12.0f, dt, pose, numBones);
				s_left -= dt;
			}
			s_shown.assign(pose, pose + numBones);
			for (int q = 0; q < 2; ++q) (void)ModelTransform(pose, numBones, sk.parents, legs[q].foot, s_foot[q]);
			s_known = true;
		}

		void ApplyFistBash(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, int n)
		{
			using Clock = std::chrono::steady_clock;
			enum class Phase { idle, wind, strike, fade };
			struct Track
			{
				Phase phase{ Phase::idle };
				Clock::time_point captured{}, last{};
				std::int64_t token{ 0 };
				float time{}, load{}, join{};
				std::vector<RE::hkQsTransform> guard, shown, from;
				std::vector<StepCore::Bone> bones;
				int traces{};
			};
			static Track tracks[2];
			const bool first = masks.isFirstPerson;
			const int view = first ? 1 : 0;
			auto& g = tracks[view];
			const auto token = g_bashBegan[view].load();
			if (!req.playableRace || req.poseTaken || req.dodgeActive || req.isMounted || req.isSwimming || !req.weaponOut ||
				req.leftHandType != 0 || req.rightHandType != 0 || !OwnBashIn(first)) {
				g.captured = {};
				g.phase = Phase::idle;
				g.token = token;
				return;
			}
			const auto now = Clock::now();
			const float elapsed = std::chrono::duration<float>(now - g.last).count();
			const float dt = std::clamp(elapsed, 0.0f, 0.065f);
			g.last = now;
			if (elapsed > 0.28f || std::ssize(g.guard) != n) {
				g.phase = Phase::idle;
				g.captured = {};
			}
			const auto& b = g_bashNow[view];
			const auto age = b.at.load() ? std::chrono::duration<float>(SinceStamp(b.at)).count() : 1000.0f;
			const bool intro = b.windUp.load();
			const bool normal = !b.power.load() && !b.charge.load();
			const bool changed = token && token != g.token;
			g.token = token;
			const auto used = [&](int i) {
				return i == masks.arm.lClav || i == masks.arm.rClav || i == masks.arm.lUpperArm || i == masks.arm.lForearm || i == masks.arm.lHand ||
					i == masks.rUpperArmIdx || i == masks.rForearmIdx || i == masks.rHandIdx || i == masks.arm.lPauldron ||
					i == masks.arm.lForeTwist[0] || i == masks.arm.lForeTwist[1] ||
					i == masks.spineIdx[0] || i == masks.spineIdx[1] || i == masks.spineIdx[2] || (!first && (i == masks.neckIdx || i == masks.headIdx)) ||
					(i < std::ssize(masks.armBones) && masks.armBones[i]) || (i < std::ssize(masks.bodyBones) && masks.bodyBones[i] >= 2);
			};
			if (changed && normal && age < 0.13f) {
				if (g.phase == Phase::idle && (std::ssize(g.guard) != n || now - g.captured > std::chrono::milliseconds(240))) {
					const auto& idle = g_guard[view];
					if (std::ssize(idle.pose) != n || now - idle.at > std::chrono::milliseconds(100)) return;
					g.guard.assign(pose, pose + n);
					for (int i = 1; i < n; ++i)
						if (used(i) && IsValidPoseTransform(idle.pose[i])) g.guard[i].rotation = idle.pose[i].rotation;
				}
				if (intro || g.phase != Phase::wind) {
					g.load = 0.0f;
					g.join = 1.0f;
					if (g.phase != Phase::idle && std::ssize(g.shown) == n) {
						g.from = g.shown;
						g.join = 0.0f;
					}
				}
				g.phase = intro ? Phase::wind : Phase::strike;
				g.time = 0.0f;
			}
			if (g.phase == Phase::idle) {
				if ((req.isBlocking || req.guardHeld) && !req.isAttacking) {
					g.guard.assign(pose, pose + n);
					g.captured = now;
				}
				return;
			}
			if (g.phase != Phase::fade && (!normal || (g.phase == Phase::wind && age > 0.065f))) {
				g.phase = Phase::fade;
				g.from = g.shown;
				g.time = 0.0f;
			}
			if (g.phase == Phase::fade) {
				g.time += dt;
				if (g.time >= 0.12f || std::ssize(g.from) != n) {
					g.phase = Phase::idle;
					return;
				}
				const float u = StepCore::Smooth01(g.time / 0.12f);
				for (int i = 1; i < n; ++i) {
					if (!used(i) || !IsValidPoseTransform(g.from[i]) || !IsValidPoseTransform(pose[i])) continue;
					pose[i].rotation = SlerpQuat(g.from[i].rotation, pose[i].rotation, u);
					if (first && i == masks.arm.lClav) {
						for (int axis = 0; axis < 3; ++axis) {
							auto& value = pose[i].translation.quad.m128_f32[axis];
							value = std::lerp(g.from[i].translation.quad.m128_f32[axis], value, u);
						}
					}
				}
				g.shown.assign(pose, pose + n);
				return;
			}

			const bool wind = g.phase == Phase::wind;
			const float clipTime = std::max(0.0f, b.time.load());
			if (age < 0.030f && b.clip.load() && (wind || g.time < 0.205f))
				g.time = std::max(g.time, clipTime);
			else g.time += dt;
			if (wind) g.load = StepCore::Smooth01(g.time / 0.112f);
			const float t = wind ? 0.0f : g.time;
			const float weight = 1.0f - StepCore::Smooth01((t - 0.296f) / 0.174f);
			if (weight <= 0.0f) {
				g.phase = Phase::idle;
				return;
			}
			const Elbow::Joints joints{ { masks.spineIdx[0], masks.spineIdx[1], masks.spineIdx[2] }, masks.neckIdx,
				masks.arm.lClav, masks.arm.lUpperArm, masks.arm.lForearm, masks.arm.lHand, masks.arm.rClav, masks.rUpperArmIdx, masks.rForearmIdx, masks.arm.lPauldron,
				{ masks.arm.lForeTwist[0], masks.arm.lForeTwist[1] } };
			SkeletonInfo sk{};
			if (!GetSkeletonInfo(ctx, n, sk) || !sk.parents) return;
			StepCore::Rig rig{};
			rig.n = n;
			rig.parent = sk.parents;
			ReadBones(g.guard.data(), n, g.bones);
			if (!Elbow::Animate(g.bones.data(), rig, joints, first, Elbow::Sample(t, g.load))) return;

			const int base = joints.spine[0];
			if (!first && base > 0 && base < n) {
				StepCore::Xf spine{};
				ArmMath::Xf parent{};
				if (StepCore::Model(g.bones.data(), rig, base, spine) && ModelTransform(pose, n, sk.parents, sk.parents[base], parent)) {
					const StepCore::Q4 q{ parent.q.x, parent.q.y, parent.q.z, parent.q.w };
					const auto local = StepCore::Norm(StepCore::Mul(StepCore::Conj(q), spine.q));
					g.bones[base].q = StepCore::Slerp(g.bones[base].q, local, 0.92f);
				}
			}
			g.join = std::min(1.0f, g.join + dt / 0.075f);
			for (int i = 1; i < n; ++i) {
				if (!used(i) || !IsValidPoseTransform(pose[i]) || !IsValidPoseTransform(g.guard[i])) continue;
				auto target = g.guard[i].rotation;
				auto& q = target.vec.quad.m128_f32;
				const auto& out = g.bones[i].q;
				if (!std::isfinite(out.x + out.y + out.z + out.w)) continue;
				q[0] = out.x; q[1] = out.y; q[2] = out.z; q[3] = out.w;
				if (g.join < 1.0f && std::ssize(g.from) == n && IsValidPoseTransform(g.from[i]))
					target = SlerpQuat(g.from[i].rotation, target, StepCore::Smooth01(g.join));
				pose[i].rotation = SlerpQuat(pose[i].rotation, target, weight);
				if (first && i == joints.clav) {
					const auto& pos = g.bones[i].t;
					float xyz[]{ pos.x, pos.y, pos.z };
					for (int axis = 0; axis < 3; ++axis) {
						if (g.join < 1.0f && std::ssize(g.from) == n && IsValidPoseTransform(g.from[i]))
							xyz[axis] = std::lerp(g.from[i].translation.quad.m128_f32[axis], xyz[axis], StepCore::Smooth01(g.join));
						auto& value = pose[i].translation.quad.m128_f32[axis];
						if (std::isfinite(xyz[axis])) value = std::lerp(value, xyz[axis], weight);
					}
				}
			}
			g.shown.assign(pose, pose + n);
			if (GetConfig().logDiagnostics && g.traces < 180) {
				++g.traces;
				ReadBones(pose, n, g.bones);
				StepCore::Xf elbow{}, hand{}, shoulder{};
				if (StepCore::Model(g.bones.data(), rig, joints.fore, elbow) && StepCore::Model(g.bones.data(), rig, joints.wrist, hand) && StepCore::Model(g.bones.data(), rig, joints.upper, shoulder))
					logger::info("Elbow {} t {:.3f} load {:.2f} shoulder {:.1f} {:.1f} {:.1f} point {:.1f} {:.1f} {:.1f} wrist {:.1f} {:.1f} {:.1f}",
						view, wind ? -g.time : t, g.load, shoulder.t.x, shoulder.t.y, shoulder.t.z, elbow.t.x, elbow.t.y, elbow.t.z, hand.t.x, hand.t.y, hand.t.z);
			}
		}

		GripCore::Arms GripArmIndices(const BoneMaskCache& masks)
		{
			GripCore::Arms arms{};
			arms.hand[0] = masks.arm.lHand;
			arms.fore[0] = masks.arm.lForearm;
			arms.upper[0] = masks.arm.lUpperArm;
			arms.hand[1] = masks.rHandIdx;
			arms.fore[1] = masks.rForearmIdx;
			arms.upper[1] = masks.rUpperArmIdx;
			arms.shield = masks.heldIdx[0];
			arms.weapon = masks.heldIdx[1];
			return arms;
		}

		void CorrectGrip(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones, float toWeapon = -1.0f)
		{
			auto want = Grip::WantedPose(masks.isFirstPerson);
			if (toWeapon >= 0.0f) {
				want.want.toWeapon = toWeapon;
				want.on = want.want.hands > 0.0f || toWeapon > 0.0f;
			}
			if (!want.on) return;
			SkeletonInfo sk{};
			if (!GetSkeletonInfo(ctx, numBones, sk) || !sk.parents) return;
			const auto arms = GripArmIndices(masks);
			if (!arms.Valid(numBones)) return;
			thread_local std::vector<StepCore::Bone> bones;
			ReadBones(pose, numBones, bones);
			StepCore::Rig rig{};
			rig.n = numBones;
			rig.parent = sk.parents;
			const bool pair = want.want.kind == GripCore::Kind::kStaffPair;
			if (!masks.isFirstPerson && (pair || want.want.kind == GripCore::Kind::kStaffLeft || want.want.kind == GripCore::Kind::kStaffRight)) {
				const bool left = want.want.kind == GripCore::Kind::kStaffLeft;
				rig.pelvis = masks.pelvisIdx;
				rig.spine[2] = masks.spineIdx[2];
				rig.neck = masks.neckIdx;
				rig.head = masks.headIdx;
				rig.thigh[0] = masks.lThighIdx;
				rig.thigh[1] = masks.rThighIdx;
				rig.calf[0] = masks.lCalfIdx;
				rig.calf[1] = masks.rCalfIdx;
				rig.foot[0] = masks.arm.lFoot;
				rig.foot[1] = masks.rFootIdx;
				StaffClear::ClearMelee(bones.data(), rig, arms, left, want.want.staffAt, want.want.hands, !req.isInAir, req.isAttacking);
				if (pair) StaffClear::ClearMelee(bones.data(), rig, arms, true, want.want.secondAt, want.want.hands, !req.isInAir, req.isAttacking);
			}
			GripCore::Got got{};
			if (!GripCore::Apply(bones.data(), rig, arms, want.want, got)) return;
			for (const int i : { arms.hand[0], arms.hand[1], arms.fore[0], arms.fore[1], arms.upper[0], arms.upper[1], arms.weapon, arms.shield }) {
				auto& q = pose[i].rotation.vec.quad.m128_f32;
				auto& t = pose[i].translation.quad.m128_f32;
				q[0] = bones[i].q.x; q[1] = bones[i].q.y; q[2] = bones[i].q.z; q[3] = bones[i].q.w;
				t[0] = bones[i].t.x; t[1] = bones[i].t.y; t[2] = bones[i].t.z;
			}
			Grip::NotePose(got, masks.isFirstPerson);
		}

		struct GripFrames
		{
			std::mutex lock;
			const RE::BShkbAnimationGraph* graph{};
			std::chrono::steady_clock::time_point last{};
			std::uint64_t change{};
			float elapsed{}, blend{}, bad{}, good{};
			float leave{ -1.0f };
			bool movingHands{}, repair{};
			bool left{}, sprint{}, two{}, off{};
			RE::hkQsTransform lies{};
			std::vector<RE::hkQsTransform> shown, from, target;
			std::vector<StepCore::Bone> bones;
		};

		bool GripTransform(RE::hkQsTransform tr, bool socket)
		{
			if (socket) tr.scale.quad = _mm_set1_ps(1.0f);
			return IsValidPoseTransform(tr);
		}

		bool SampleReadyArms(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks,
			const GripCore::Arms& arms, const StepCore::Rig& rig, GripFrames& g, RE::hkQsTransform* pose, int n)
		{
			const char* path = req.rightHandType == 6 ? "Animations\\2HW_Idle.hkx" :
				req.rightHandType == 5 ? "Animations\\2HM_Idle.hkx" : "Animations\\1HM_Idle.hkx";
			if (req.isMoving) {
				if (masks.isFirstPerson) return false;
				if (req.rightHandType == 6) path = req.gripRun ? "Animations\\2HW_RunArmBlend.hkx" : "Animations\\2HW_WalkArmBlend.hkx";
				else if (req.rightHandType == 5) path = req.gripRun ? "Animations\\2HM_RunForward.hkx" : "Animations\\2HM_WalkForward.hkx";
				else path = req.gripRun ? "Animations\\1HM_RunForward.hkx" : "Animations\\1HM_WalkForward.hkx";
			}
			const auto* binding = ClipReplacer::FindLoadedAnimation(ctx, path);
			if (!binding || !binding->animation || binding->blendHint.get() != RE::hkaAnimationBinding::BlendHint::kNormal ||
				!(binding->animation->duration > 0.05f)) return false;
			g.target.assign(pose, pose + n);
			const float t = std::fmod(g.elapsed, binding->animation->duration);
			if (!SampleBindingIntoPose(binding, t, 1.0f, &masks.armsOnly, g.target.data(), n)) return false;
			for (int i = 1; i < n; ++i) {
				if (!masks.armBones[i] && i != arms.weapon && i != arms.shield) continue;
				if (!GripTransform(g.target[i], i == arms.weapon || i == arms.shield)) return false;
			}
			StepCore::Xf weapon{}, shield{}, hands[2]{};
			GripCore::Got at{};
			ReadBones(g.target.data(), n, g.bones);
			if (!GripCore::Measure(g.bones.data(), rig, arms, at, weapon, shield, hands) ||
				GripCore::WrongGrip(req.rightHandType >= 5, at.apart, at.off)) return false;
			for (int i = 1; i < n; ++i) {
				if (masks.armBones[i] || i == arms.weapon || i == arms.shield) pose[i].rotation = g.target[i].rotation;
				if (i == arms.weapon || i == arms.shield) pose[i].translation = g.target[i].translation;
			}
			return true;
		}

		void ApplyGrip(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, int n)
		{
			static GripFrames views[2];
			auto& g = views[masks.isFirstPerson ? 1 : 0];
			std::lock_guard lock(g.lock);
			const auto* graph = GetAnimGraph(ctx);
			const float dt = std::chrono::duration<float>(req.poseTime - g.last).count();
			const bool next = dt >= 0.0f && dt < 0.15f && g.graph == graph, fresh = next && std::ssize(g.shown) == n;
			const bool onWay = fresh && g.movingHands && g.sprint && !req.poseTaken;

			const bool goOn = onWay && req.gripWait;
			const auto change = goOn ? g.change : req.gripChange;
			const bool start = change && change != g.change;
			const bool two = goOn ? g.two : req.rightHandType >= 5;
			if (const int fist = masks.heldIdx[0]; fist > 0 && fist < n) {
				const bool known = g.graph == graph && dt >= 0.0f && dt < 1.0f;
				if (!req.gripWait || !req.gripInLeft || req.rightHandType < 5 || !known) g.lies = pose[fist];
				pose[fist].rotation = g.lies.rotation;
				pose[fist].translation = g.lies.translation;
			}
			g.graph = graph;
			g.last = req.poseTime;
			g.change = change;
			g.two = two;

			const bool ready = req.gripReady || (onWay && !g.off);
			g.off = !req.gripReady;
			if ((onWay && (!ready || !g.change)) ||
				(start && fresh && !ready && req.gripSprint && !req.poseTaken)) {
				g.from = g.shown;
				g.leave = 0.0f;
			} else if (!fresh || start || req.poseTaken) g.leave = -1.0f;
			if (!fresh || !ready || !g.change || start) {
				g.elapsed = g.blend = g.bad = g.good = 0.0f;
				g.movingHands = g.repair = false;
				if (g.leave < 0.0f) g.from.clear();
			}
			if (!g.change || !next || start) g.left = g.sprint = false;
			if (start && fresh && ready) {
				g.left = req.gripInLeft;
				g.sprint = req.gripSprint;
			}
			const float toWeapon = g.left ? (two ? 1.0f : 0.0f) : -1.0f;
			const auto runOut = [&] {
				if (g.leave < 0.0f) return;
				g.leave += dt;
				const float w = StepCore::Smooth01(g.leave / 0.10f);
				if (w >= 1.0f || std::ssize(g.from) != n || std::ssize(masks.armBones) < n) {
					g.leave = -1.0f;
					g.from.clear();
					return;
				}
				for (int i = 1; i < n; ++i) {
					const bool socket = i == masks.heldIdx[0] || i == masks.heldIdx[1];
					if ((!masks.armBones[i] && !socket) || !GripTransform(g.from[i], socket) || !GripTransform(pose[i], socket)) continue;
					pose[i].rotation = SlerpQuat(g.from[i].rotation, pose[i].rotation, w);
					if (socket) pose[i].translation.quad = _mm_add_ps(g.from[i].translation.quad,
						_mm_mul_ps(_mm_sub_ps(pose[i].translation.quad, g.from[i].translation.quad), _mm_set1_ps(w)));
				}
			};
			if (!ready) {
				CorrectGrip(ctx, req, masks, pose, n, toWeapon);
				runOut();
				if (g.leave >= 0.0f || req.gripWait) g.shown.assign(pose, pose + n);
				else g.shown.clear();
				return;
			}

			const auto arms = GripArmIndices(masks);
			SkeletonInfo sk{};
			if (!g.change || !arms.Valid(n) || std::ssize(masks.armBones) < n || std::ssize(masks.armBonesL) < n ||
				std::ssize(masks.leftFingers) < n || std::ssize(masks.rightHandGrip) < n || !GetSkeletonInfo(ctx, n, sk) || !sk.parents) {
				CorrectGrip(ctx, req, masks, pose, n, toWeapon);
				runOut();
				g.shown.assign(pose, pose + n);
				return;
			}
			StepCore::Rig rig{};
			rig.parent = sk.parents;
			rig.n = n;
			if (start && fresh) {
				g.from = g.shown;
				g.movingHands = true;
			}
			if (fresh) {
				g.elapsed += dt;
				g.blend += dt;
			}

			ReadBones(pose, n, g.bones);
			GripCore::Got at{};
			StepCore::Xf weapon{}, shield{}, hands[2]{};
			const bool wrong = !req.gripInLeft && GripCore::Measure(g.bones.data(), rig, arms, at, weapon, shield, hands) &&
				GripCore::WrongGrip(two, at.apart, at.off) && !req.isSprinting &&
				(!req.isMoving || (!masks.isFirstPerson && (!two || (at.apart < -10.0f && at.off > 28.0f))));
			g.bad = wrong ? g.bad + (fresh ? dt : 0.0f) : 0.0f;
			g.good = wrong ? 0.0f : g.good + (fresh ? dt : 0.0f);
			const bool need = g.repair ? g.good < 0.045f && !req.isSprinting : wrong && ((g.movingHands && !req.isMoving) || g.bad >= 0.10f);
			const bool sampled = need && SampleReadyArms(ctx, req, masks, arms, rig, g, pose, n);
			if (sampled != g.repair) {
				g.repair = sampled;
				if (fresh && !g.movingHands) {
					g.from = g.shown;
					g.blend = 0.0f;
				}
				if (GetConfig().logDiagnostics) logger::info("Grip: {} {} ready arms, type {}, separation {:.1f}, off axis {:.1f}",
					masks.isFirstPerson ? "1P" : "3P", sampled ? "restoring" : "native", req.rightHandType, at.apart, at.off);
			}

			CorrectGrip(ctx, req, masks, pose, n, toWeapon);
			if (g.leave >= 0.0f) runOut();
			else if (!g.from.empty()) {
				const float u = g.blend / (g.movingHands ? 0.30f : 0.12f);
				if (u >= 1.0f) {
					g.from.clear();
					g.movingHands = false;
				} else {
					const auto phase = GripCore::ChangeAt(u, two);
					for (int i = 1; i < n; ++i) {
						const bool socket = i == arms.weapon || i == arms.shield;
						if ((!masks.armBones[i] && !socket) || !GripTransform(g.from[i], socket) || !GripTransform(pose[i], socket)) continue;
						const bool leftArm = masks.armBonesL[i] || i == arms.shield;
						const bool fingers = g.left ? masks.rightHandGrip[i] && !socket : masks.leftFingers[i];
						const float w = !g.movingHands ? StepCore::Smooth01(u) : fingers ? phase.fingers :
							g.left && i == arms.shield ? GripCore::InFist(u, masks.isFirstPerson) : leftArm != g.left ? phase.support : phase.main;
						pose[i].rotation = SlerpQuat(g.from[i].rotation, pose[i].rotation, w);
						if (socket) for (int k = 0; k < 3; ++k) {
							auto& t = pose[i].translation.quad.m128_f32[k];
							t = std::lerp(g.from[i].translation.quad.m128_f32[k], t, w);
						}
					}
					if (g.movingHands) {
						ReadBones(pose, n, g.bones);
						GripCore::Arc(g.bones.data(), rig, arms, phase, masks.isFirstPerson, g.left);
						for (int i : { arms.upper[0], arms.fore[0], arms.hand[0], arms.upper[1], arms.fore[1], arms.hand[1] }) {
							const auto& q = g.bones[i].q;
							pose[i].rotation.vec.quad = _mm_setr_ps(q.x, q.y, q.z, q.w);
						}
					}
				}
			}
			g.shown.assign(pose, pose + n);
		}

		void ApplyBeastAir(const RE::hkbContext& ctx, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			BeastCombat::AirPose air{};
			if (!BeastCombat::GetAirPose(air)) return;
			const char* jump = air.wolf ? "Animations\\WW_Jump.hkx" : "Animations\\MT_Jump.hkx";
			const char* fall = air.wolf ? "Animations\\WW_Fall.hkx" : "Animations\\MT_JumpFall.hkx";
			const float apex = air.wolf ? 0.30f : 0.23f;
			const float u = air.jumped ? std::clamp((air.time - apex) / 0.35f, 0.0f, 1.0f) : 1.0f;
			const float mix = u * u * (3.0f - 2.0f * u);
			const float fallTime = std::fmod(air.jumped ? std::max(0.0f, air.time - apex) : air.time, 4.9f);
			const auto put = [&](float w, const std::vector<std::uint8_t>& mask) {
				const float over = w * mix;
				bool ok = true;
				if (mix < 0.999f) ok = SampleClipIntoPose(ctx, jump, std::min(air.time, air.wolf ? 0.82f : 0.49f), w * (1.0f - mix) / std::max(1e-3f, 1.0f - over), &mask, pose, numBones);
				if (over > 0.001f) ok = SampleClipIntoPose(ctx, fall, fallTime, over, &mask, pose, numBones) && ok;
				return ok;
			};
			bool ok = true;
			if (air.legs > 0.001f || air.land > 0.001f) {
				thread_local std::vector<std::uint8_t> tl_legs;
				tl_legs = masks.lowerBody;
				const auto com = masks.comIdx;
				const bool hips = com > 0 && com < numBones && com < std::ssize(tl_legs);
				if (hips) tl_legs[com] = 1;
				const auto turn = hips ? pose[com].rotation : pose[0].rotation;
				if (air.land > 0.001f) ok = SampleClipIntoPose(ctx, "Animations\\WW_JumpLand.hkx", std::min(air.landTime, 0.98f), air.land, &tl_legs, pose, numBones);
				if (air.legs > 0.001f) ok = put(air.legs, tl_legs) && ok;
				if (hips) pose[com].rotation = turn;
			}
			if (air.body > 0.001f) ok = put(air.body, masks.nonCamera1P) && ok;
			static std::atomic_int s_logs{ 0 };
			static std::atomic<std::int64_t> s_at{ 0 };
			const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
			if (std::chrono::steady_clock::duration(now - s_at.exchange(now)) > std::chrono::milliseconds(300) && GetConfig().logDiagnostics && s_logs.fetch_add(1) < 60) {
				logger::info("Beast air: {} on {}, clips found={}", air.body > air.legs ? "whole jump pose" : air.land > air.legs ? "landing legs under the swing" : "jump legs under the swing", air.wolf ? "the werewolf" : "the vampire lord", ok);
			}
		}

		void KeepDodgeLimbs(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
		{
			if (!req.dodgeActive || !req.dodgeUseRoll || req.dodgeIsSlide || req.dodgeIsStep || req.dodgeFromSneak) return;
			SkeletonInfo sk{};
			if (!GetSkeletonInfo(ctx, numBones, sk) || !sk.refPose) return;
			const DodgeCheck::Bone* wrong = nullptr;
			float length = 0.0f, rest = 0.0f;
			for (const auto& b : DodgeCheck::kBones) {
				if (!DodgeCheck::Limb(b) || b.index >= numBones) continue;
				const float now = BoneLength(pose[b.index]), of = BoneLength(sk.refPose[b.index]);
				if (!DodgeCheck::WrongLength(b, now, of)) continue;
				if (!wrong) {
					wrong = &b;
					length = now;
					rest = of;
				}
				pose[b.index].translation = sk.refPose[b.index].translation;
			}
			if (!wrong) return;
			ApplyDodgePose(ctx, req, masks, pose, numBones);
			static std::atomic_int s_logged{ 0 };
			if (s_logged.fetch_add(1) < 10) logger::warn("Dodge: {} was {:.1f} long on the final pose, {:.1f} in the skeleton: something else writes the pose too. The roll was laid over it again", wrong->name, length, rest);
		}

		struct BowRoot
		{
			const RE::BShkbAnimationGraph* graph{};
			std::int64_t stamp{};
			std::vector<RE::hkQsTransform> pose;
		};
		std::mutex g_bowRootLock;
		BowRoot g_bowRoot;

		bool AirDraw(const ActorPoseRequest& req)
		{
			return req.isPlayer && req.rightHandType == 7 && req.isAttacking && req.isWeaponDrawn && req.playableRace &&
				!req.isMounted && !req.isSwimming && !req.dodgeActive && (req.isInAir || req.inJumpState || req.airPoseWeight > 0.001f);
		}

		void HookedStateMachineGenerate(
			RE::hkbStateMachine* sm,
			const RE::hkbContext& ctx,
			const HavokLayout::hkbGeneratorOutput** activeChildren,
			HavokLayout::hkbGeneratorOutput& output,
			float timeOffset)
		{
			FrameCost::Scope fc(FrameCost::kStateMachineGenerate);
			fc.Exclude([&] { g_origStateMachineGenerate(sm, ctx, activeChildren, output, timeOffset); });
			if (!sm || !ctx.character) return;
			auto* top = ctx.character->behaviorGraph.get();
			auto* topRoot = top ? top->rootGenerator.get() : nullptr;
			if (!topRoot) return;
			if (static_cast<RE::hkbGenerator*>(sm) != topRoot) {
				const char* a = sm->name.c_str();
				const char* b = topRoot->name.c_str();
				if (!a || !b) return;
				if (a[0] == 'R' && std::strcmp(a, "RootBehaviorGraph") == 0 && std::strcmp(a, b) != 0) {
					auto* rootAg = GetAnimGraph(ctx);
					auto* owner = HolderActor(rootAg);
					if (!owner || !owner->IsPlayerRef() || !GetConfig().enabled) return;
					RE::hkQsTransform* rootPose = nullptr;
					std::int32_t rootBones = 0;
					const auto rootMasks = GetOrBuildMasks(rootAg);
					if (!rootMasks || !rootMasks->initialized || !GetTrack2Pose(output, rootPose, rootBones)) return;
					if (!rootMasks->isFirstPerson) CaptureRootHips(ctx, *rootMasks, rootPose, rootBones);
					else if (!REL::Module::IsVR()) {
						ActorPoseRequest draw{};
						if (TryGetSnapshot(owner->GetFormID(), draw) && AirDraw(draw)) {
							std::lock_guard lock(g_bowRootLock);
							g_bowRoot.graph = rootAg;
							g_bowRoot.stamp = g_bowClock.load();
							g_bowRoot.pose.assign(rootPose, rootPose + rootBones);
						}
					}
					return;
				}
				if (a[0] != b[0] || std::strcmp(a, b) != 0) return;
			}
			const auto& cfg = GetConfig();
			if (!cfg.enabled) return;
			auto* ag = GetAnimGraph(ctx);
			auto* actor = HolderActor(ag);
			if (!actor && g_bowStringOn.load(std::memory_order_relaxed)) ApplyBowString(ag, output);
			if (!actor || !actor->IsPlayerRef() || g_precisionRecoil.Owns(ag)) return;
			const auto masks = GetOrBuildMasks(ag);
			if (!masks || !masks->initialized) return;
			ActorPoseRequest req{};
			if (!TryGetSnapshot(actor->GetFormID(), req)) return;
			if (masks->isFirstPerson) {
				RE::hkQsTransform* pose1P = nullptr;
				std::int32_t numBones1P = 0;
				if (!GetTrack2Pose(output, pose1P, numBones1P)) return;

				if (!REL::Module::IsVR() && AirDraw(req)) {
					std::lock_guard lock(g_bowRootLock);
					if (std::exchange(g_bowRoot.graph, nullptr) == ag && g_bowRoot.stamp == g_bowClock.load() &&
						std::ssize(g_bowRoot.pose) == numBones1P) {
						std::copy(g_bowRoot.pose.begin(), g_bowRoot.pose.end(), pose1P);
						static bool shown = false;
						if (cfg.logDiagnostics && !std::exchange(shown, true)) logger::info("Bow in air: first-person root draw retained");
					}
				}
				ApplySneakRoll(ctx, req, *masks, pose1P, numBones1P);
				ApplyHoldRaise(ctx, *masks, pose1P, numBones1P, req, ag);
				ApplyBowLower(ctx, req, *masks, pose1P, numBones1P);
				if (!req.poseBusy) ApplyFastGuard(ctx, *masks, false, false, pose1P, numBones1P);
				ApplyGuardHold(req, *masks, false, pose1P, numBones1P);
				ApplyLeftSpellGuard(ctx, req, *masks, pose1P, numBones1P);
				ApplyBlockJolt(ctx, *masks, pose1P, numBones1P);
				if (req.swimWeaponVisible) ShowWeaponFloatSlots(output);

				if (req.swim1PWeight > 0.001f) {
					static constexpr const char* kSwim1P[3] = { "Animations\\VPC\\Swim\\swim1p_idle.hkx",
						"Animations\\VPC\\Swim\\swim1p_forward.hkx", "Animations\\VPC\\Swim\\swim1p_sprint.hkx" };
					const auto sample = [&](std::uint8_t slot, float w) {
						const char* path = kSwim1P[slot % 3];
						auto* b = ClipReplacer::FindLoadedAnimation(ctx, path);
						if (!b || !b->animation || w <= 0.001f) return false;
						const float dur = std::max(0.05f, b->animation->duration);
						const float rate = (slot % 3) == 2 ? std::clamp(cfg.swimSprintAnimSpeed, 0.5f, 1.0f) : 1.0f;
						return SampleClipIntoPose(ctx, path, std::fmod(req.swim1PClock * rate, dur), w, &masks->armBones, pose1P, numBones1P);
					};
					bool sampled = false;
					if (req.swim1PMix < 0.999f) {
						sample(req.swim1PPrevSlot, req.swim1PWeight);
						sampled = sample(req.swim1PSlot, req.swim1PWeight * req.swim1PMix);
					} else {
						sampled = sample(req.swim1PSlot, req.swim1PWeight);
					}
					if (cfg.logDiagnostics) {
						static std::atomic_int s_logged{ 0 };
						static std::atomic<int> s_lastKey{ -1 };
						const int key = req.swim1PSlot * 2 + (sampled ? 1 : 0);
						if (s_lastKey.exchange(key) != key && s_logged.fetch_add(1) < 40) {
							logger::info("First-person swim arms: {} on the arms, weight {:.2f}, sampled={}", kSwim1P[req.swim1PSlot % 3],
								req.swim1PWeight, sampled);
						}
					}
				}

				if (req.swimGripWeight > 0.001f && !req.dodgeActive) {
					bool sampled = false;
					for (const char* src : { req.gripBow ? "Animations\\Bow_IdleHeld.hkx" : "Animations\\DW1HM1HMIdle.hkx", "Animations\\1hm_idle.hkx" }) {
						bool r = !req.gripRight, l = !req.gripLeft;
						if (req.gripRight) r = SampleClipIntoPose(ctx, src, 0.0f, req.swimGripWeight, &masks->rightHandGrip, pose1P, numBones1P);
						if (req.gripLeft) l = SampleClipIntoPose(ctx, src, 0.0f, req.swimGripWeight, &masks->leftHandGrip, pose1P, numBones1P);
						if (r && l) {
							sampled = true;
							break;
						}
					}
					static std::atomic_bool s_grip1PLogged{ false };
					if (cfg.logDiagnostics && !s_grip1PLogged.exchange(true)) {
						logger::info("Swim grip (first person): right={} left={}, sampled={}", req.gripRight, req.gripLeft, sampled);
					}
				}
				ApplyFistBash(ctx, req, *masks, pose1P, numBones1P);
				ApplyGrip(ctx, req, *masks, pose1P, numBones1P);

				if (req.hopWeight <= 0.001f || req.hopPhase < 0.0f || req.weaponOut || !req.playableRace || req.isMounted) return;
				const bool sampled = SampleClipIntoPose(ctx, "Animations\\mt_jumpfall.hkx", req.hopPhase * 0.8f, req.hopWeight,
					&masks->armsOnly, pose1P, numBones1P);
				static std::atomic_bool s_hop1PLogged{ false };
				if (cfg.logDiagnostics && !s_hop1PLogged.exchange(true)) {
					logger::info("Surface hop pose (first person): mt_jumpfall.hkx on the arms, sampled={}", sampled);
				}
				return;
			}
			RE::hkQsTransform* pose = nullptr;
			std::int32_t numBones = 0;
			if (!GetTrack2Pose(output, pose, numBones)) {
				static std::atomic_bool s_warned{ false };
				if (const auto* t = output.tracks; t && t->numTracks > 2 && cfg.logDiagnostics && !s_warned.exchange(true)) {
					const auto& p = t->tracks[2];
					logger::warn("Pose engine: final pose hook on '{}' cannot use the pose track (n={} cap={} elem={} type={} flags={:#x} weight={:.2f})",
						sm->name.c_str() ? sm->name.c_str() : "?", p.numData, p.capacity, p.elementSize, p.type, p.flags, p.weight);
				}
				return;
			}
			if (!g_finalPoseHookSeen.exchange(true) && cfg.logDiagnostics) {
				logger::info("Pose engine: final pose hook runs on the top graph's root state machine '{}' (player, third person, {} bones)",
					sm->name.c_str() ? sm->name.c_str() : "?", numBones);
			}

			SoundPose(*masks, pose, numBones);
			ApplyCameraBoneEase(ctx, actor, *masks, pose, numBones);
			if (req.beastForm) {
				ApplySwimTilt(ctx, req, *masks, pose, numBones);
				ApplySwimLookFade(req, *masks, pose, numBones);
				ApplyBeastAir(ctx, *masks, pose, numBones);
				TracePose(ctx, req, *masks, pose, numBones);
				return;
			}
			if (SkeletonInfo skT{}; cfg.logDiagnostics && GetSkeletonInfo(ctx, numBones, skT) && skT.parents) TraceTurns(skT, *masks, pose, numBones, 3);
			ApplyLandingReach(ctx, req, *masks, pose, numBones);
			ApplyBowAir(ctx, req, *masks, pose, numBones);
			ApplyLayerTurn(ctx, req, *masks, pose, numBones);
			ApplyBowHold(ctx, req, *masks, pose, numBones);
			ApplySoftLanding(ctx, req, *masks, pose, numBones);
			KeepDodgeLimbs(ctx, req, *masks, pose, numBones);
			ApplyDodgeExitFade(req, *masks, pose, numBones);
			ApplySlideRise(ctx, req, *masks, pose, numBones);
			ApplyRollFootGround(ctx, req, *masks, pose, numBones);
			if (req.jumpArmWeight > 0.001f) ApplySprintJumpArms(ctx, req, *masks, pose, numBones);
			ApplySteadyAirTorso(ctx, req, *masks, pose, numBones);
			ApplyJumpHeadAhead(ctx, req, *masks, pose, numBones);
			ApplyFistJumpGuard(ctx, req, *masks, pose, numBones);
			ApplyAirCast(ctx, req, *masks, pose, numBones);
			const float blockLegs = DualMounted::BlockLegSpeed();
			const bool blockWalk = req.isMoving && (blockLegs < 0.0f || blockLegs > 1.0f);
			StepShieldBash(req);
			ApplyGuardHold(req, *masks, blockWalk, pose, numBones);
			LookAtChest(ctx, *masks, pose, numBones, 0);
			ApplyAirGuard(ctx, req, *masks, pose, numBones);
			LookAtChest(ctx, *masks, pose, numBones, 1);
			ApplyWeaponBash(ctx, req, *masks, pose, numBones);
			LookAtChest(ctx, *masks, pose, numBones, 2);
			ApplyHoldSprintLegs(ctx, req, *masks, pose, numBones);
			ApplyRunAfterSwing(ctx, req, *masks, pose, numBones);
			ApplyBashStride(ctx, req, *masks, pose, numBones);
			ApplyDualAttackLegs(ctx, req, *masks, pose, numBones);
			ApplyHoldStride(ctx, req, *masks, pose, numBones);
			ApplyShieldBash(ctx, *masks, pose, numBones);
			float sneakCameraHeight = 0.0f;
			ApplySneakAttackLegs(ctx, req, *masks, pose, numBones, sneakCameraHeight);
			ApplyHoldRaise(ctx, *masks, pose, numBones, req, ag);
			StabilizeAttackFeet(ctx, req, *masks, pose, numBones);
			ApplyBowLower(ctx, req, *masks, pose, numBones);
			{
				if (!req.poseBusy) ApplyFastGuard(ctx, *masks, blockWalk, !req.isInAir && !req.dodgeActive && !req.isSwimming && !req.isMounted, pose, numBones);
			}
			ApplyLeftSpellGuard(ctx, req, *masks, pose, numBones);
			if (!req.isMounted) {
				ApplyBlockTorsoKick(ctx, *masks, g_stand, pose, numBones);
				ApplyBlockJolt(ctx, *masks, pose, numBones);
			}

			if (req.swimLegWeight > 0.001f && !req.dodgeActive && !req.isMounted) {
				const char* clip = req.isMoving ? "Animations\\VPC\\Swim\\swim_move.hkx" : "Animations\\VPC\\Swim\\swim_idle.hkx";
				const float cycle = SwimLegCycle(ctx, clip, req.isMoving ? 1.5f : 2.9333f);
				const bool sampled = SampleClipIntoPose(ctx, clip, std::fmod(req.swimClock, cycle), req.swimLegWeight, &masks->lowerBody, pose, numBones);
				if (cfg.logDiagnostics) {
					static std::atomic_int s_logged{ 0 };
					static std::atomic<std::uint32_t> s_lastKey{ 0xFFFFFFFFu };
					const std::uint32_t key = req.stateEpoch * 8u + req.weaponState;
					if (s_lastKey.exchange(key) != key && s_logged.fetch_add(1) < 200) {
						logger::info("Swim legs: {} on the final pose, weight {:.2f}, sampled={}, weapon state {}", clip, req.swimLegWeight,
							sampled, req.weaponState);
					}
				}
			}

			if (req.swimWeaponVisible) ShowWeaponFloatSlots(output);

			if (req.swimGripWeight > 0.001f && !req.dodgeActive) {
				bool sampledR = false;
				bool sampledL = false;
				if (req.gripRight) {
					sampledR = SampleClipIntoPose(ctx, "Animations\\1hm_idle.hkx", 0.0f, req.swimGripWeight, &masks->rightHandGrip, pose, numBones);
				}
				if (req.gripLeft) {
					sampledL = req.gripBow && SampleClipIntoPose(ctx, "Animations\\Bow_IdleHeld.hkx", 0.0f, req.swimGripWeight, &masks->leftHandGrip, pose, numBones);
					if (!sampledL) sampledL = SampleClipIntoPose(ctx, "Animations\\1hm_idle.hkx", 0.0f, req.swimGripWeight, &masks->leftHandGrip, pose, numBones);
				}
				if (cfg.logDiagnostics) {
					static std::atomic_bool s_gripLogged{ false };
					if (!s_gripLogged.exchange(true)) {
						logger::info("Swim grip: right={} (sampled {}), left={} (sampled {}), weight {:.2f}", req.gripRight, sampledR,
							req.gripLeft, sampledL, req.swimGripWeight);
					}
				}
			}

			static std::atomic_bool s_hopLogged{ false };
			if (req.hopWeight > 0.001f && req.hopPhase >= 0.0f && req.playableRace && !req.isMounted) {
				constexpr float kTakeoff = 0.10f;
				constexpr float kAirEnd = 0.7333f;
				const float t = kTakeoff + req.hopPhase * (kAirEnd - kTakeoff);
				const bool armsKept = req.weaponOut;
				const bool sampled = SampleClipIntoPose(ctx, "Animations\\VPC\\Swim\\swim_hop.hkx", t, req.hopWeight,
					armsKept ? &masks->bodyNoArms : &masks->nonCamera1P, pose, numBones);
				if (cfg.logDiagnostics && !s_hopLogged.exchange(true)) {
					logger::info("Surface hop pose: swim_hop.hkx at {:.2f}s, weight {:.2f}, {}, sampled={}", t, req.hopWeight,
						armsKept ? "arms kept (weapon out)" : "full body", sampled);
				}
			} else if (req.hopPhase < 0.0f) {
				s_hopLogged.store(false);
			}
			ApplySwimTilt(ctx, req, *masks, pose, numBones);
			ApplyTorchArmSteady(ctx, req, *masks, pose, numBones);
			ApplyStaffClear(ctx, req, *masks, pose, numBones);
			ApplyCastAhead(ctx, req, *masks, pose, numBones);
			ApplyCastArmAim(ctx, req, *masks, pose, numBones);

			ApplySwimLookFade(req, *masks, pose, numBones);
			ApplyBowSprintCrossFade(ctx, *masks, pose, numBones);
			ApplyBowTurn(ctx, req, *masks, pose, numBones);
			ApplyLandingFade(ctx, req, *masks, pose, numBones);
			ApplySteadyGuard(ctx, req, *masks, pose, numBones);
			LookAtChest(ctx, *masks, pose, numBones, 3);
			ApplySneakRoll(ctx, req, *masks, pose, numBones);
			ApplyPlayerStep(ctx, actor, req, *masks, pose, numBones);
			ApplyJumpSteady(ctx, actor, req, *masks, pose, numBones);

			ApplyLandingDip(ctx, req, *masks, pose, numBones);
			ApplyFistBash(ctx, req, *masks, pose, numBones);
			ApplyGrip(ctx, req, *masks, pose, numBones);
			ApplyMountedGuard(ctx, req, *masks, pose, numBones);
			ApplyMountedCast(ctx, req, *masks, pose, numBones);
			static SneakAttackCamera sneakCamera;
			const auto camera = masks->camera3rdIdx;
			if ((sneakCameraHeight > 0.0f || sneakCamera.graph) && camera > 0 && camera < numBones) {
				const auto* state = actor->AsActorState();
				const bool allowed = cfg.sneakAttackMove && req.playableRace && !req.poseBusy && !req.dodgeActive &&
					!req.isInAir && !req.isSwimming && !req.isMounted && !req.isBlocking && !req.isSprinting &&
					state && state->IsSneaking() && !state->IsStaggered() && !actor->IsInKillMove() &&
					!g_otherSneakAttack.load(std::memory_order_relaxed);
				sneakCamera.Apply(ag, req.poseTime, allowed, sneakCameraHeight, pose[camera].translation.quad.m128_f32[2]);
			}
			TraceLanding(ctx, req, *masks, pose, numBones);
			TraceBash(ctx, req, *masks, pose, numBones);
			TracePose(ctx, req, *masks, pose, numBones);
		}
	}

	std::string DodgeBodyFault(RE::Actor* actor)
	{
		if (!actor) return {};
		{
			std::lock_guard lk(g_dodgeFaultMutex);
			if (const auto it = g_dodgeFaults.find(actor->GetFormID()); it != g_dodgeFaults.end()) {
				if (!it->second.race) it->second.race = actor->GetRace();
				if (it->second.race == actor->GetRace()) return it->second.why;
				g_dodgeFaults.erase(it);
			}
		}
		RE::BSTSmartPointer<RE::BSAnimationGraphManager> manager;
		if (!actor->GetAnimationGraphManager(manager) || !manager) return {};
		for (const auto& graph : manager->graphs) {
			if (!graph || LowerStr(graph->projectName.c_str() ? graph->projectName.c_str() : "").find("firstperson") != std::string::npos) continue;
			std::vector<std::string_view> names;
			if (!SkeletonBoneNames(graph.get(), names)) return {};
			const auto bone = DodgeCheck::OutOfPlace(names);
			return bone.empty() ? std::string() : std::format("its skeleton ({} bones) has {} in another place than the game's", names.size(), bone);
		}
		return {};
	}

	bool DodgeClipsThere(RE::Actor* actor, int dir, bool roll, std::string_view stepPath)
	{
		RE::BSTSmartPointer<RE::BSAnimationGraphManager> manager;
		if (!actor || !GetConfig().poseEngine || !actor->GetAnimationGraphManager(manager) || !manager) return false;
		const auto* camera = RE::PlayerCamera::GetSingleton();
		const bool first = actor->IsPlayerRef() && camera && camera->IsInFirstPerson();
		for (const auto& graph : manager->graphs) {
			if (!graph || (LowerStr(graph->projectName.c_str() ? graph->projectName.c_str() : "").find("firstperson") != std::string::npos) != first) continue;
			const std::string_view required = !first && !stepPath.empty() ? stepPath :
				dir < 0 ? "" : roll ? kRollClips8[dir % 8] : StepClip(static_cast<std::uint8_t>(dir), actor->IsPlayerRef(), first);
			return ClipReplacer::DodgeClipsThere(*graph, required);
		}
		return false;
	}

	bool LandClipTrackingActive()
	{
		return g_origClipActivate != nullptr;
	}

	float SecondsSincePlayerLandClip()
	{
		const auto at = g_playerLandClipAt.load();
		if (at == 0) return 1.0e6f;
		const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
		return std::chrono::duration<float>(std::chrono::steady_clock::duration(now - at)).count();
	}

	const char* DodgeClip(const ActorPoseRequest& request)
	{
		const auto direction = request.dodgeDir8 % 8;
		return request.dodgeIsSlide ? kSlideClip : request.dodgeUseRoll ? kRollClips8[direction] : kStepClips8[direction];
	}

	void Install()
	{
		const auto& cfg = GetConfig();
		if (!cfg.enabled || !cfg.poseEngine) {
			logger::info("Havok PoseEngine disabled via INI (bEnabled={}, bPoseEngine={})", cfg.enabled, cfg.poseEngine);
			return;
		}

		HavokCtxCall::Install();

		REL::Relocation<std::uintptr_t> clipVtbl{ RE::VTABLE_hkbClipGenerator[0] };
		g_origClipActivate = reinterpret_cast<FnClipActivate>(clipVtbl.write_vfunc(0x04, &HookedClipActivate));
		g_origClipUpdate = reinterpret_cast<FnClipUpdate>(clipVtbl.write_vfunc(0x05, &HookedClipUpdate));
		g_origClipDeactivate = reinterpret_cast<FnClipDeactivate>(clipVtbl.write_vfunc(0x07, &HookedClipDeactivate));
		g_origClipGenerate = reinterpret_cast<FnClipGenerate>(clipVtbl.write_vfunc(0x17, &HookedClipGenerate));

		REL::Relocation<std::uintptr_t> graphVtbl{ RE::VTABLE_hkbBehaviorGraph[0] };
		g_origGraphUpdate = reinterpret_cast<FnGraphUpdate>(graphVtbl.write_vfunc(0x05, &HookedGraphUpdate));
		g_origGraphGenerate = reinterpret_cast<FnGraphGenerate>(graphVtbl.write_vfunc(0x17, &HookedGraphGenerate));

		REL::Relocation<std::uintptr_t> smVtbl{ RE::VTABLE_hkbStateMachine[0] };
		g_origStateMachineGenerate = reinterpret_cast<FnStateMachineGenerate>(smVtbl.write_vfunc(0x17, &HookedStateMachineGenerate));

		REL::Relocation<std::uintptr_t> samplerVtbl{ RE::VTABLE_BSSpeedSamplerModifier[0] };
		g_origSpeedSamplerUpdate = reinterpret_cast<FnSpeedSamplerUpdate>(samplerVtbl.write_vfunc(0x05, &HookedSpeedSamplerUpdate));

		REL::Relocation<std::uintptr_t> switchVtbl{ RE::VTABLE_BSBoneSwitchGenerator[0] };
		g_origBoneSwitchGenerate = reinterpret_cast<FnBoneSwitchGenerate>(switchVtbl.write_vfunc(0x17, &HookedBoneSwitchGenerate));

		logger::info("Installed Havok PoseEngine vtable hooks on hkbClipGenerator (4 slots), hkbBehaviorGraph (2 slots) and hkbStateMachine (Generate, final pose)");
	}

	void RequestHoldRaise(RE::FormID, float duration)
	{
		std::lock_guard lk(g_holdRaiseMutex);
		if (g_holdRaise.raising && !g_holdRaise.cancel) {
			if (g_holdRaise.applied != g_holdRaise.token) return;
			if (!g_holdRaise.source.empty() && std::chrono::steady_clock::now() - g_holdRaise.start < std::chrono::milliseconds(100)) return;
		}
		++g_holdRaise.token;
		g_holdRaise.raising = true;
		g_holdRaise.grip = false;
		g_holdRaise.automatic = false;
		g_holdRaise.cancel = false;
		g_holdRaise.lower = false;
		g_holdRaise.duration = std::clamp(duration, 0.05f, 2.0f);
		g_holdRaise.legDuration = std::min(0.25f, g_holdRaise.duration);
	}

	bool GetRunCoverStride(float& phase, float& left, float& right)
	{
		if (SinceStamp(g_runCoverAt) > std::chrono::milliseconds(80)) return false;
		phase = g_runCoverPhase.load();
		left = g_runCoverDown[0].load();
		right = g_runCoverDown[1].load();
		return true;
	}

	bool GetBashStride(float& phase, float& left, float& right)
	{
		if (g_bashStrideAt.load() == 0 || SinceStamp(g_bashStrideAt) > std::chrono::milliseconds(80)) return false;
		left = g_bashStrideDown[0][0].load();
		right = g_bashStrideDown[0][1].load();
		phase = Phase01(g_bashStridePhase.load() + left);
		return true;
	}

	void NoteBashAsked() { g_bashAsked.store(std::chrono::steady_clock::now().time_since_epoch().count()); }
	void NoteBashPressed() { g_bashPressed.store(std::chrono::steady_clock::now().time_since_epoch().count()); }
	void NoteBashOver() { g_bashOver.store(std::chrono::steady_clock::now().time_since_epoch().count()); }
	std::uint32_t BashStrikes() { return g_bashStarts[1].load(); }
	bool BashAfterPress() { return g_bashOver.load() > g_bashPressed.load() && g_bashStruck.load() > g_bashOver.load(); }
	float BashWindUpAge() { return g_bashNow[0].windUp.load() ? std::chrono::duration<float>(SinceStamp(g_bashBegan[0])).count() : 1000.0f; }

	bool BashRuns()
	{
		for (const auto& b : g_bashNow) {
			if (b.at.load() != 0 && !b.charge.load() && SinceStamp(b.at) < std::chrono::milliseconds(100) && (b.length.load() <= 0.0f || b.time.load() < b.length.load() - 0.02f)) return true;
		}
		return false;
	}

	bool BashWindsUp()
	{
		for (const auto& b : g_bashNow) {
			if (b.clip.load() && b.windUp.load() && b.at.load() != 0 && SinceStamp(b.at) < std::chrono::milliseconds(100)) return true;
		}
		return false;
	}

	bool ShieldChargeRuns()
	{
		for (const auto& b : g_bashNow) {
			if (b.at.load() != 0 && b.charge.load() && SinceStamp(b.at) < std::chrono::milliseconds(200)) return true;
		}
		return false;
	}

	std::uint32_t BashStarts()
	{
		return g_bashNowStarts.load();
	}

	std::int64_t SwingBackAt()
	{
		return g_swingBackAt.load();
	}

	float SwingTwist()
	{
		const auto at = std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(g_swingTwistAt.load()));
		return std::chrono::steady_clock::now() - at < std::chrono::milliseconds(100) ? g_swingTwist.load() : 180.0f;
	}

	bool GuardClipPose(std::array<std::array<float, 4>, 8>& out)
	{
		std::lock_guard lk(g_guardClipMutex);
		out = g_guardClip;
		return std::chrono::steady_clock::now() - g_guardClipAt < std::chrono::milliseconds(100);
	}

	BowLowerTimes StartBowLower(bool fullyDrawn, bool sneaking, bool mounted)
	{
		const auto now = std::chrono::steady_clock::now();
		const bool fresh = SinceStamp(g_bowDrawAt) < std::chrono::milliseconds(150);
		std::lock_guard lk(g_bowLowerMutex);
		static std::uint32_t s_serial = 0;
		if (++s_serial == 0) ++s_serial;
		g_bowLower = {};
		g_bowLower.serial = s_serial;
		g_bowLower.at = now;
		g_bowLower.clip = mounted ? 2 : sneaking ? 1 : 0;
		const float from = !fullyDrawn && fresh ? std::clamp(g_bowDrawTime.load(), 0.0f, kBowClipLen) : kBowClipLen;
		g_bowLower.curve.Plan(from);
		g_bowLowerSerial.store(s_serial);
		g_bowRedrawAt.store(0);
		return { g_bowLower.curve.TimeOf(kBowClipPull), g_bowLower.curve.TimeOf(kBowClipQuiver), g_bowLower.curve.Length(), from };
	}

	float EndBowLower(bool redraw)
	{
		const auto now = std::chrono::steady_clock::now();
		std::lock_guard lk(g_bowLowerMutex);
		if (g_bowLower.leave != BowLowerRequest::Leave::kNo) return 0.0f;
		g_bowLower.leave = redraw ? BowLowerRequest::Leave::kRedraw : BowLowerRequest::Leave::kFade;
		g_bowLower.leaveAt = now;
		if (!redraw || g_bowLower.curve.n == 0) return 0.0f;

		const float from = std::clamp(g_bowLower.curve.At(std::chrono::duration<float>(now - g_bowLower.at).count()), 0.0f, 0.28f);
		g_bowRedrawFrom.store(from);
		g_bowRedrawAt.store(now.time_since_epoch().count());
		return from;
	}

	void TrackBowString(const RE::BShkbAnimationGraph* third, const RE::BShkbAnimationGraph* first)
	{
		const bool on = third || first;
		if (!on && !g_bowStringOn.load()) return;
		std::lock_guard lk(g_bowStringMutex);
		const RE::BShkbAnimationGraph* graphs[2]{ third, first };
		for (int i = 0; i < 2; ++i) {
			if (g_bowString[i].graph != graphs[i]) g_bowString[i] = { graphs[i], {}, 0 };
		}
		g_bowStringOn.store(on);
	}

	void OnBlockedHit(RE::Actor* player, float strength, bool stagger, float side)
	{
		StartTorsoKick(player, strength, stagger, side);
	}

	void DropHoldRaise()
	{
		std::lock_guard lk(g_holdRaiseMutex);
		g_holdRaise.source.clear();
		g_holdRaise.impact = {};
		g_holdRaise.cancel = false;
		g_holdRaise.applied = g_holdRaise.token;
	}

	void NoteMeleeStop()
	{
		SwingPath::stoppedAt.store(std::chrono::steady_clock::now().time_since_epoch().count(), std::memory_order_relaxed);
	}

	void NoteMeleeSwing()
	{
		SwingPath::stoppedAt.store(0, std::memory_order_relaxed);
		SwingPath::swungAt.store(std::chrono::steady_clock::now().time_since_epoch().count(), std::memory_order_relaxed);
	}

	const void* HeavyReturnGraph(RE::FormID weapon)
	{
		std::lock_guard lk(g_holdRaiseMutex);
		const auto& st = g_holdRaise;
		const auto& hit = st.impact;
		const auto now = std::chrono::steady_clock::now();
		if (st.firstView || st.weapon != weapon || hit.recoil || now < st.lastSeen || now - st.lastSeen > std::chrono::milliseconds(150) ||
			!hit.path.strike.ReturnLeft(st.graph, weapon, now)) return nullptr;
		if (GetConfig().logDiagnostics)
			logger::info("Two-handed chain: right swing interrupted at {:.3f}, next tap {:.0f} ms later", hit.path.strike.local,
				std::chrono::duration<float, std::milli>(now - hit.path.strike.seen).count());
		return st.graph;
	}

	bool HoldReleaseActive()
	{
		std::shared_lock lk(g_mountedFastMutex);
		const auto now = std::chrono::steady_clock::now();
		for (const auto& entry : g_attackClips) {
			if (entry.second.releaseUntil > now) return true;
		}
		return false;
	}

	void RequestHoldLower(float duration, bool upperOnly)
	{
		std::lock_guard lk(g_holdRaiseMutex);
		for (auto* s : { &g_holdRaise, &g_holdLower1P }) {
			++s->token;
			s->cancel = false;
			s->lower = true;
			s->grip = upperOnly;
			s->raising = false;
			s->automatic = false;
			s->duration = std::clamp(duration, 0.05f, 2.0f);
			s->legDuration = upperOnly && s == &g_holdRaise ? 0.0f : std::min(0.25f, s->duration);
		}
	}

	void CancelHoldRaise(RE::FormID)
	{
		std::lock_guard lk(g_holdRaiseMutex);
		if (!g_holdRaise.raising || g_holdRaise.cancel) return;
		g_holdRaise.raising = false;
		g_holdRaise.cancel = !g_holdRaise.source.empty() || g_holdRaise.token != g_holdRaise.applied;
	}

	bool WeaponBashIsOne()
	{
		const auto* pc = RE::PlayerCharacter::GetSingleton();
		const auto* cam = RE::PlayerCamera::GetSingleton();
		const auto* st = pc ? pc->AsActorState() : nullptr;
		const auto oneHander = [&](bool left) {
			const auto* item = pc->GetEquippedObject(left);
			const auto* weapon = item ? item->As<RE::TESObjectWEAP>() : nullptr;
			return weapon && (weapon->IsOneHandedSword() || weapon->IsOneHandedDagger() || weapon->IsOneHandedAxe() || weapon->IsOneHandedMace());
		};
		return st && GetConfig().smoothTransitions && OwnBashIn(false) && g_finalPoseHookSeen.load() && !(cam && cam->IsInFirstPerson()) && !st->IsSwimming() && !pc->IsOnMount() &&
			DualMounted::HoldGait() < 2 && oneHander(false) && oneHander(true);
	}

	bool OwnBash()
	{
		const auto* cam = RE::PlayerCamera::GetSingleton();
		return OwnBashIn(cam && cam->IsInFirstPerson());
	}

	bool OtherDual()
	{
		return g_otherDual.load();
	}

	void RequestGraphCrossFade(RE::FormID formID, float duration)
	{
		if (formID == 0 || !GetConfig().smoothTransitions) return;
		std::lock_guard lk(g_fadeReqMutex);
		auto& req = g_fadeRequests[formID];
		++req.token;
		req.duration = std::clamp(duration, 0.04f, 0.45f);
	}

	void ResetState()
	{
		StaffClear::Reset();
		{
			std::lock_guard lock(g_holdRaiseMutex);
			g_holdRaise = {};
			g_holdLower1P = {};
			g_precisionRecoil.clips.clear();
			g_precisionRecoil.active.store(false, std::memory_order_release);
			SwingPath::swungAt.store(0, std::memory_order_relaxed);
			g_groundStride = {};
		}
		g_bowClock.fetch_add(std::chrono::steady_clock::duration(std::chrono::seconds(10)).count());
		g_weaponBashReset.store(true);
		for (auto& b : g_bashNow) b.clip.store(nullptr);
		{
			std::lock_guard lk(g_bowArmMeanMutex);
			g_bowArmMeans.clear();
		}
		{
			std::lock_guard lk(g_fadeReqMutex);
			g_fadeRequests.clear();
		}
		{
			std::unique_lock lk(g_mountedFastMutex);
			g_mountedFastClips.clear();
			g_chargeClips.clear();
			g_attackClips.clear();
			g_offGuardClips.clear();
			g_bashClips.playing.store(nullptr);
			g_chargeElapsed.clear();
			g_swimSprintClips.clear();
			g_swimSwap.clear();
		}
		{
			std::lock_guard lk(g_leftComboMutex);
			g_leftComboClips.clear();
			g_leftFamilyActive.clear();
		}
		{
			std::lock_guard lock(g_graphTransMutex);
			g_graphTransitions.clear();
		}
		{
			std::unique_lock lk(g_maskMutex);
			g_masks.clear();
		}
		{
			std::unique_lock lk(g_armAnalysisMutex);
			g_armAnalysis.clear();
		}
		{
			std::unique_lock lk(g_snapMutex);
			g_snapshots.clear();
		}
		g_playerSwimLook.store(-1, std::memory_order_relaxed);
	}

	bool GetLeftFistPowerClip(float& outTime, float& outSpeed, bool& outFirstPerson)
	{
		const auto at = std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(g_leftFistAt.load()));
		if (std::chrono::steady_clock::now() - at > std::chrono::milliseconds(100)) return false;
		outTime = g_leftFistTime.load();
		outSpeed = g_leftFistSpeed.load();
		outFirstPerson = g_leftFistFP.load();
		return true;
	}

	bool GetLeftWeaponPowerClip(float& outTime, float& outSpeed, bool& outFirstPerson)
	{
		const auto* cam = RE::PlayerCamera::GetSingleton();
		const bool first = cam && cam->IsInFirstPerson();
		const auto& swing = g_leftSwing[first ? 1 : 0];
		if (SinceStamp(swing.at) > std::chrono::milliseconds(60)) return false;
		outTime = swing.time.load();
		outSpeed = swing.speed.load();
		outFirstPerson = first;
		return true;
	}

	bool RunCoverInStep()
	{
		return g_runCoverInStep.load() && g_dualLegsInStep.load();
	}

	bool GetHoldSprintPhase(float& outPhase)
	{
		const auto at = std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(g_holdSprintPhaseAt.load()));
		if (std::chrono::steady_clock::now() - at > std::chrono::milliseconds(100)) return false;
		outPhase = g_holdSprintPhase.load();
		return true;
	}

	void UpdateActorSnapshot(const ActorPoseRequest& req)
	{
		std::unique_lock lk(g_snapMutex);
		g_snapshots[req.formID] = req;
	}

	float WaterAttackSpeed(float submergeLevel)
	{
		const auto& cfg = GetConfig();
		if (!cfg.waterAttackSlow || submergeLevel <= 0.25f) return 1.0f;
		return 1.0f - std::clamp(cfg.waterAttackSpeedReduction, 0.0f, 80.0f) / 100.0f * std::clamp((submergeLevel - 0.25f) / 0.30f, 0.0f, 1.0f);
	}

	float PlayerWaterAttackSpeed()
	{
		ActorPoseRequest req{};
		return TryGetSnapshot(0x14, req) ? WaterAttackSpeed(req.submergeLevel) : 1.0f;
	}

	bool TryGetSnapshot(RE::FormID formID, ActorPoseRequest& out)
	{
		std::shared_lock lk(g_snapMutex);
		auto it = g_snapshots.find(formID);
		if (it == g_snapshots.end()) return false;
		out = it->second;
		return true;
	}

	bool PlayerSwimLook(bool a_engineSwimming)
	{
		const int v = g_playerSwimLook.load(std::memory_order_relaxed);
		return v < 0 ? a_engineSwimming : v != 0;
	}

	namespace
	{
		struct JumpArmPlan
		{
			const char* torso{ nullptr };
			const char* r{ nullptr };
			const char* l{ nullptr };
			bool rTimed{ false }, lTimed{ false };
			bool fists{ false };
		};

		JumpArmPlan PlanJumpArms(RE::TESForm* rObj, RE::TESForm* lObj)
		{
			constexpr const char* kJumpR = "Animations\\VPC\\Jump\\drawn\\mt_jump.hkx";
			constexpr const char* kJumpL = "Animations\\VPC\\Jump\\drawn_left\\mt_jump.hkx";
			auto weapType = [](RE::TESForm* f) {
				const auto* w = f ? f->As<RE::TESObjectWEAP>() : nullptr;
				return w ? static_cast<int>(w->GetWeaponType()) : -1;
			};
			const int r = weapType(rObj), l = weapType(lObj);
			const bool r1 = r >= 1 && r <= 4, l1 = l >= 1 && l <= 4;
			const bool shield = lObj && lObj->Is(RE::FormType::Armor);
			const bool torch = lObj && lObj->Is(RE::FormType::Light);
			const bool rSpell = rObj && rObj->Is(RE::FormType::Spell);
			const bool lSpell = lObj && lObj->Is(RE::FormType::Spell);
			JumpArmPlan p{ kJumpR };
			switch (r) {
			case 5: p.r = p.l = "Animations\\2HM_Idle.HKX"; return p;
			case 6: p.r = p.l = "Animations\\2HW_Idle.HKX"; return p;
			case 7: p.r = p.l = "Animations\\Bow_IdleHeld.hkx"; return p;
			case 9: p.r = p.l = "Animations\\DLC01\\CrossBow_IdleHeld.hkx"; return p;
			default: break;
			}
			if (!rObj && !lObj) {
				p.r = p.l = "Animations\\H2H_LocoMotionPose.HKX";
				p.fists = true;
				return p;
			}
			if (r1) {
				p.r = kJumpR;
				p.rTimed = true;
			} else if (r == 8) {
				p.r = "Animations\\StaffRight_Idle.hkx";
			} else if (rSpell) {
				p.r = "Animations\\MRh_ReadyLoop.hkx";
			} else if (!rObj) {
				p.r = kJumpL;
				p.rTimed = true;
				if (l1 || shield) p.torso = kJumpL;
			}
			if (l1) {
				p.l = kJumpL;
				p.lTimed = true;
			} else if (shield) {
				p.l = "Animations\\1HM_Idle.hkx";
			} else if (l == 8) {
				p.l = "Animations\\Staff_Idle.hkx";
			} else if (lSpell) {
				p.l = "Animations\\MLh_ReadyLoop.hkx";
			} else if (torch) {
				p.l = nullptr;
			} else if (!lObj) {
				p.l = kJumpR;
				p.lTimed = true;
			}
			return p;
		}
	}

	namespace
	{
		std::atomic<float> g_playerLandDue{ 1.0e6f };
		float s_plan[3]{};
		bool g_groundPoseAsked{ false };

		float FallGravity()
		{
			static RE::Setting* setting = [] {
				auto* ini = RE::INISettingCollection::GetSingleton();
				return ini ? ini->GetSetting("fInAirFallingCharGravityMult:Havok") : nullptr;
			}();
			const float mult = setting && setting->GetType() == RE::Setting::Type::kFloat ? setting->GetFloat() : 1.35f;
			static float s_logged = 1.35f;
			if (mult != s_logged) logger::info("Landing: the fall is measured with fInAirFallingCharGravityMult {:.2f}", s_logged = mult);
			return mult == 1.35f ? 741.0f : 741.0f * std::clamp(mult, 0.3f, 10.0f) / 1.35f;
		}

		void PlanLanding(RE::PlayerCharacter* pc, ActorPoseRequest& req, float dt)
		{
			static float s_reach = 0.0f, s_impact = 1.0f, s_age = 10.0f, s_air = 0.0f;
			static bool s_soft = false, s_wasAir = false, s_runOn = false, s_stride = false, s_ownAir = false;
			static std::uint32_t s_token = 0;
			static RE::NiPoint3 s_v{};
			static float s_sink = 0.0f, s_landIn = 0.0f;
			constexpr int kSteps = 6;
			constexpr float kReach = 0.34f, kStep = kReach / static_cast<float>(kSteps);
			const float kGravity = FallGravity();
			const auto& cfg = GetConfig();
			const float step = std::clamp(dt, 0.0f, 0.1f);

			const auto impactOf = [](const RE::NiPoint3& v, const RE::NiPoint3& n) {
				const float tilt = std::acos(std::clamp(n.z, -1.0f, 1.0f)) * 57.3f;
				const float into = -v.z - (v.x * n.x + v.y * n.y) / std::max(0.3f, n.z);
				const float fall = std::lerp(-v.z, std::min(-v.z, into), Smooth01((tilt - 18.0f) / 12.0f));
				return std::clamp(std::max((fall - 60.0f) / 262.0f, std::min(0.5f, (-(v.x * n.x + v.y * n.y + v.z * n.z) - 60.0f) / 262.0f)), 0.0f, 1.0f);
			};

			static float s_fallAt = 10.0f, s_fall = 0.0f;
			static float s_seen = 0.0f, s_seenFor = 0.0f, s_eta = -1.0f;
			s_fallAt += step;
			const bool body = cfg.enabled && cfg.jumpOverhaulEnabled && cfg.landingFix && PlainJumps::Shown() && req.playableRace && !req.isMounted && !req.isSwimming && !req.dodgeActive && !req.poseBusy;
			float want = 0.0f;

			static float s_keptImpact = 1.0f, s_keptAge = 10.0f, s_keptSink = 0.0f;
			static bool s_keptSoft = false, s_keptRunOn = false;

			static float s_touch = 0.0f, s_slide = 0.0f, s_gap = 0.0f, s_tilt = 0.0f;
			static int s_support = 0;
			bool touching = false, hold = false;
			static bool run = false, s_newJump = false;
			float pushX = 0.0f, pushY = 0.0f;
			const bool moves = req.isMoving || DualMounted::GetRawMoveInput(pushX, pushY);
			req.landMoves = moves;
			static int s_losses = 0;
			const bool jumped = Movement::SecondsSinceJumpAsked() < (req.isInAir && !s_wasAir ? 0.0f : s_air) + 0.30f;

			const auto stepsDown = [&](float air, float up) { return s_stride && !s_runOn && !jumped && air < 0.5f && up > -420.0f; };
			if (req.isInAir && !s_wasAir) {
				s_eta = -1.0f;
				s_keptImpact = s_impact;
				s_keptAge = s_age;
				s_keptSink = s_sink;
				s_keptSoft = s_soft;
				s_keptRunOn = s_runOn;
			}
			if (req.isInAir) {
				s_air = s_wasAir ? s_air + step : 0.0f;
				auto* ctl = pc->GetCharController();
				if (ctl) {
					RE::hkVector4 v{};
					ctl->GetLinearVelocityImpl(v);
					const float scale = RE::bhkWorld::GetWorldScale();
					s_v = { v.quad.m128_f32[0] / scale, v.quad.m128_f32[1] / scale, v.quad.m128_f32[2] / scale };
					if (!s_wasAir || s_v.z <= s_fall || s_fallAt > 0.08f) {
						s_fall = s_v.z;
						s_fallAt = 0.0f;
					}
				}
				if (!s_wasAir) {
					float up = s_v.z, ground = 0.0f;
					if (RE::NiPoint3 n{ 0.0f, 0.0f, 1.0f }; Water::PlayerGroundHit(pc->GetPosition(), 45.0f, 60.0f, ground, n)) {
						const float along = std::hypot(s_v.x, s_v.y);
						up += std::clamp((s_v.x * n.x + s_v.y * n.y) / std::max(0.3f, n.z), -along, along);
					}
					s_newJump = Movement::SecondsSinceJumpAsked() < s_keptAge + 0.05f || up > 200.0f;
					if (!s_newJump) ++s_losses;
				}

				hold = body && s_keptSoft && s_air < 0.15f && s_keptAge < 0.8f && !s_newJump;
				s_soft = hold;
				s_age = hold ? s_keptAge + s_air : 10.0f;
				{
					const float face = pc->GetAngleZ(), along = std::hypot(s_v.x, s_v.y);
					const auto* st = pc->AsActorState();
					const auto atk = st ? st->GetAttackState() : RE::ATTACK_STATE_ENUM::kNone;
					const bool ahead = along > 200.0f && s_v.x * std::sin(face) + s_v.y * std::cos(face) > 0.8f * along;
					const bool melee = req.isBlocking || (atk != RE::ATTACK_STATE_ENUM::kNone && atk < RE::ATTACK_STATE_ENUM::kBowDraw);
					s_runOn = body && ahead && melee && Movement::IsSprintHeld();

					s_stride = body && !(st && st->IsSneaking()) && (ahead || (s_stride && along <= 200.0f)) && (s_runOn || (!melee && (!req.isAttacking || req.bowAim)));
				}
				const float landInBefore = s_landIn;
				s_landIn = kReach;
				if (ctl && body && (req.inJumpState || s_air > 0.12f) && s_air > 0.04f) {
					const auto at = pc->GetPosition();
					float before = 60.0f;

					constexpr float kRadius = 16.0f;
					const float along = std::hypot(s_v.x, s_v.y), face = pc->GetAngleZ();
					const bool front = along > 60.0f || req.isMoving;
					const float dx = along > 60.0f ? s_v.x / along : std::sin(face), dy = along > 60.0f ? s_v.y / along : std::cos(face);

					const auto edgeOf = [&](const RE::NiPoint3& feet, float& gap, RE::NiPoint3& n) {
						if (!front || gap <= 0.0f) return;
						float edge = 0.0f;
						RE::NiPoint3 side{ 0.0f, 0.0f, 1.0f };
						if (Water::PlayerGroundHit({ feet.x + dx * kRadius, feet.y + dy * kRadius, feet.z }, 45.0f, 60.0f, edge, side) && side.z > 0.6f && feet.z - edge < gap - 6.0f) {
							gap = feet.z - edge;
							n = side;
						}
					};
					const auto feetAt = [&](float t) { return RE::NiPoint3{ at.x + s_v.x * t, at.y + s_v.y * t, at.z + s_v.z * t - 0.5f * kGravity * t * t }; };
					const auto gapAt = [&](const RE::NiPoint3& feet, RE::NiPoint3& n) {
						float ground = 0.0f;
						n = { 0.0f, 0.0f, 1.0f };
						const float gap = Water::PlayerGroundHit(feet, 45.0f, 60.0f, ground, n) ? feet.z - ground : 60.0f;
						return gap - (n.z < 0.95f ? kRadius * (1.0f / std::max(0.5f, n.z) - 1.0f) : 0.0f);
					};
					for (int i = 0; i <= kSteps; ++i) {
						const float t = static_cast<float>(i) * kStep;
						const RE::NiPoint3 feet = feetAt(t);
						RE::NiPoint3 n{};
						float gap = gapAt(feet, n);
						if (i == 0) {
							s_gap = gap;
							s_tilt = std::acos(std::clamp(n.z, -1.0f, 1.0f)) * 57.3f;
							const float off = s_v.x * n.x + s_v.y * n.y + s_v.z * n.z;
							touching = s_air > 0.12f && gap < 6.0f && std::abs(off) < 100.0f;
							run = req.inJumpState && s_stride && s_tilt < 46.0f;
							if (!req.inJumpState) {
								touching = touching && s_tilt >= 46.0f;
								break;
							}
						}
						edgeOf(feet, gap, n);
						if (gap <= 0.0f) {
							float rem = 0.0f;
							if (i > 0) {
								float lo = t - kStep, hi = t, over = before, under = gap;
								for (int k = 0; k < 4 && over > 0.0f; ++k) {
									const float mid = 0.5f * (lo + hi);
									const RE::NiPoint3 there = feetAt(mid);
									RE::NiPoint3 m{};
									float g = gapAt(there, m);
									edgeOf(there, g, m);
									if (g > 0.0f) {
										lo = mid;
										over = g;
									} else {
										hi = mid;
										under = g;
										n = m;
									}
								}
								rem = lo + (hi - lo) * over / std::max(0.01f, over - under);
							}
							const RE::NiPoint3 v{ s_v.x, s_v.y, s_v.z - kGravity * rem };

							if ((i == 0 || before <= 0.0f) && v.x * n.x + v.y * n.y + v.z * n.z >= 0.0f) {
								before = 0.0f;
								continue;
							}

							const float due = s_eta - step;

							s_eta = s_eta < 0.0f ? rem + 0.035f : std::max(0.0f, due + std::clamp(rem + 0.035f - due, -2.0f * step, step));
							const float x = std::clamp(1.0f - s_eta / kReach, 0.0f, 1.0f);

							want = (moves && !s_runOn ? x * x : x * x * (3.0f - 2.0f * x)) * (s_runOn || stepsDown(s_air + rem, v.z) ? 1.0f : 1.0f - LandHard(impactOf(v, n)));
							s_landIn = s_eta;
							break;
						}
						before = gap;
					}
					if (touching && req.inJumpState) want = 1.0f;
				}

				s_plan[0] = want;
				if (!s_wasAir) s_seen = s_seenFor = 0.0f;
				s_seenFor = want >= 0.7f * s_seen ? 0.0f : s_seenFor + step;
				if (s_landIn >= kReach) s_eta = s_seenFor < 0.10f && s_eta >= 0.0f ? std::max(0.0f, s_eta - step) : -1.0f;
				s_seen = std::max(want, s_seen - step * (s_seenFor < 0.10f ? 0.5f : 7.0f));
				if (want < 0.7f * s_seen && s_seenFor < 0.10f) s_landIn = std::max(0.0f, landInBefore - step);
				want = hold ? 0.0f : s_seen;
			} else if (s_wasAir) {
				float ground = 0.0f;
				RE::NiPoint3 n{ 0.0f, 0.0f, 1.0f };
				Water::PlayerGroundHit(pc->GetPosition(), 45.0f, 60.0f, ground, n);
				if (s_fallAt <= 0.10f) s_v.z = std::min(s_v.z, s_fall);
				if (body && !s_ownAir) {
					const float face = pc->GetAngleZ(), along = std::hypot(s_v.x, s_v.y);
					const auto* st = pc->AsActorState();
					s_stride = !(st && st->IsSneaking()) && !req.isAttacking && !req.isBlocking && along > 200.0f && s_v.x * std::sin(face) + s_v.y * std::cos(face) > 0.8f * along;
				}
				s_impact = impactOf(s_v, n);
				const auto* cam = RE::PlayerCamera::GetSingleton();

				const bool again = s_air <= 0.15f && !s_newJump && s_keptAge < 0.8f;
				const bool real = body && req.inJumpState && !again && !(cam && cam->IsInFirstPerson());
				s_runOn = s_runOn && real;
				const bool down = real && s_impact > 0.9f && stepsDown(s_air, s_v.z);

				const bool swings = req.isAttacking && !req.bowAim;
				const bool runsOn = real && s_impact > 0.9f && !s_runOn && moves && std::hypot(s_v.x, s_v.y) > 60.0f && s_v.z > -800.0f && !swings && !req.isBlocking;
				if (down || runsOn) s_impact = 0.9f;
				s_soft = real && s_impact < 0.99f && !(swings && !req.isBlocking) && !s_runOn;
				s_age = 0.0f;
				const float along = std::hypot(s_v.x, s_v.y);
				float rise = std::clamp((s_v.x * n.x + s_v.y * n.y) / std::max(0.3f, n.z), -along, along);

				if (rise < 0.0f) rise *= 1.0f - Smooth01((std::acos(std::clamp(n.z, -1.0f, 1.0f)) * 57.3f - 30.0f) / 16.0f);
				s_sink = s_v.z + rise;
				if (real) {
					++s_token;
					s_losses = 0;
				}
				if (again) {
					s_impact = s_keptImpact;
					s_sink = s_keptSink;
					s_soft = s_keptSoft && body;
					s_runOn = s_keptRunOn && body;
					s_age = s_keptAge + s_air;
				}
				static int s_logs = 0;
				if (cfg.logDiagnostics && req.inJumpState && s_logs++ < 100) {
					logger::info("Landing: impact {:.2f} ({} landing), {:.2f} s in the air, speed {:.0f} along {:.0f} up, ground tilted {:.0f} degrees, legs reached {:.2f}, into the ground {:.0f}, on the run {}, bow aimed {}{}", s_impact,
						s_runOn ? "running" : s_soft ? "soft" : "full", s_air, std::hypot(s_v.x, s_v.y), s_v.z, std::acos(std::clamp(n.z, -1.0f, 1.0f)) * 57.3f, s_reach, -s_sink, s_stride, req.bowOver ? "no more" : req.bowAim ? "yes" : "no",
						again ? " (the last landing goes on)" : jumped && s_air <= 0.12f ? " (the jump was over before it began)" : down ? " (a step down on the run)" : runsOn ? " (hard, and he runs on)" : "");
				}
			} else {
				s_age = std::min(10.0f, s_age + step);
				if (s_age > 1.2f || !body) s_soft = false;
				const auto* cam = RE::PlayerCamera::GetSingleton();
				if (g_groundPoseAsked && body && !(cam && cam->IsInFirstPerson())) {
					s_soft = true;
					s_runOn = s_stride = false;
					s_impact = s_sink = s_age = 0.0f;
					++s_token;
				}
			}
			g_groundPoseAsked = false;
			if (touching) {
				if (auto* ctl = pc->GetCharController()) s_support = static_cast<int>(ctl->surfaceInfo.supportedState.get());
				s_touch += step;
			} else if (s_touch > 0.0f) {
				static int s_logs = 0;
				if (cfg.logDiagnostics && s_touch > 0.05f && s_logs++ < 60) {
					logger::info("On the ground while the game says in the air: {:.2f} s, support state {}, ground tilted {:.0f} degrees, {:.0f} below, speed {:.0f} along {:.0f} up, jump state {}, both feet down {:.2f}",
						s_touch, s_support, s_tilt, s_gap, std::hypot(s_v.x, s_v.y), s_v.z, req.inJumpState, s_slide);
				}
				s_touch = 0.0f;
			}
			s_slide = req.isInAir && body ? std::clamp(s_slide + (s_touch > 0.05f ? step / 0.12f : -step / 0.12f), 0.0f, 1.0f) : 0.0f;
			req.landSlide = Smooth01(s_slide);
			req.landSlideRun = run && req.isInAir;
			s_ownAir = req.isInAir && PlainJumps::Shown();
			s_wasAir = req.isInAir;
			s_reach = req.isInAir && body ? std::clamp(s_reach + std::clamp(want - s_reach, -step / 0.15f, step / 0.10f), 0.0f, 1.0f) : 0.0f;
			req.landReach = s_plan[1] = s_reach;
			s_plan[2] = s_landIn;
			req.landImpact = s_impact;
			req.landAge = s_age;
			req.softLanding = s_soft;
			req.softLandToken = s_token;
			req.landStride = s_stride;
			req.landRunOn = s_runOn;
			req.landSprint = s_stride && !s_runOn && Movement::IsSprintHeld() && std::hypot(s_v.x, s_v.y) > 420.0f;
			req.landIn = s_landIn;
			req.landSink = s_sink;
			req.landHold = hold;
			req.landLosses = s_losses;
			req.landSpeed = 0.0f;
			if (auto* ctl = !req.isInAir && s_age < 1.2f ? pc->GetCharController() : nullptr; ctl && cfg.logDiagnostics) {
				RE::hkVector4 v{};
				ctl->GetLinearVelocityImpl(v);
				req.landSpeed = std::hypot(v.quad.m128_f32[0], v.quad.m128_f32[1]) / RE::bhkWorld::GetWorldScale();
			}
			if (!req.isInAir && s_age > 1.2f) s_runOn = false;

			g_playerLandDue.store(s_runOn && !req.isInAir ? 0.0f : s_soft ? (LandHard(s_impact) > 0.0f ? s_impact - 0.5f : 0.0f) : 1.0e6f);
		}
	}

	const float* LandPlan()
	{
		return s_plan;
	}

	float TurnTrace(int i)
	{
		return g_turnTrace[i].load();
	}

	void RequestGroundPose()
	{
		g_groundPoseAsked = true;
	}

	float PlayerLandDue()
	{
		return g_playerLandDue.load();
	}

	namespace
	{
		void WatchCasting(RE::PlayerCharacter* pc, ActorPoseRequest& req, float dt)
		{
			struct Hand
			{
				bool on{ false }, aimed{ false }, graph{ false }, missile{ false };
				float idle{ 0.0f };
			};
			static Hand s_hand[2];
			static float s_show[2]{};
			static int s_logged{ 0 };
			static std::uint8_t s_lastHands{ 0 };
			static float s_yaw{ 0.0f }, s_turnFor{ 0.0f }, s_turnHold{ 0.0f };
			const auto& cfg = GetConfig();
			req.castHands = 0;
			req.castDual = false;
			req.castAside = 0.0f;
			req.castLook = req.castShows = req.castMoves = req.castTurns = false;
			req.castHeadFree = true;
			req.castQuick = req.dodgeActive || req.isSwimming;
			req.castGraphPitch = 0.0f;
			req.castArmWeight[0] = req.castArmWeight[1] = 0.0f;
			MountedCasting::Arms riding;
			if (!cfg.enabled || !req.isWeaponDrawn || !req.playableRace || req.poseBusy || (req.isMounted && MountedCasting::GetArms(riding))) {
				for (int s = 0; s < 2; ++s) {
					s_hand[s] = {};
					s_show[s] = 0.0f;
				}
				s_lastHands = 0;
				return;
			}
			bool graph[2]{}, dual = false;
			pc->GetGraphVariableBool("IsCastingLeft", graph[0]);
			pc->GetGraphVariableBool("IsCastingRight", graph[1]);
			pc->GetGraphVariableBool("IsCastingDual", dual);
			constexpr RE::MagicSystem::CastingSource kSource[2]{ RE::MagicSystem::CastingSource::kLeftHand, RE::MagicSystem::CastingSource::kRightHand };
			const RE::MagicItem* spell[2]{};
			for (int s = 0; s < 2; ++s) {
				auto& h = s_hand[s];
				auto* caster = pc->GetMagicCaster(kSource[s]);
				const bool active = caster && caster->currentSpell && caster->state != RE::MagicCaster::State::kNone;
				const bool shown = graph[s] || dual;
				if (active) {
					spell[s] = caster->currentSpell;

					bool ward = false;
					h.missile = false;
					for (const auto* effect : spell[s]->effects) {
						if (!effect || !effect->baseEffect) continue;
						const auto& data = effect->baseEffect->data;
						ward = ward || data.primaryAV == RE::ActorValue::kWardPower;
						h.missile = h.missile || (data.projectileBase && data.projectileBase->IsMissile());
					}
					h.on = true;
					h.aimed = ward || spell[s]->GetDelivery() != RE::MagicSystem::Delivery::kSelf;
					h.graph = shown;
					h.idle = 0.0f;
				} else if (h.on) {
					h.idle += dt;
					h.graph = h.graph || shown;
					if (h.graph ? !shown || h.idle > 1.5f : h.idle > 0.4f) h = {};
				}
			}

			for (int s = 0; s < 2; ++s) {
				const bool show = s_hand[s].on || (dual && s_hand[1 - s].on);
				s_show[s] = std::clamp(s_show[s] + (show ? dt / 0.12f : -dt / 0.25f), 0.0f, 1.0f);
				req.castArmWeight[s] = s_show[s] * s_show[s] * (3.0f - 2.0f * s_show[s]);
			}

			const float yaw = pc->GetAngleZ(), rate = std::abs(StepCore::WrapPi(yaw - s_yaw)) / std::max(dt, 0.001f);
			s_yaw = yaw;
			s_turnFor = rate > 0.5f && rate < 20.0f ? s_turnFor + dt : 0.0f;
			s_turnHold = s_turnFor > 0.12f ? 0.30f : std::max(0.0f, s_turnHold - dt);

			auto* cam = RE::PlayerCamera::GetSingleton();
			if (!cfg.castArmAim || cfg.castArmAimStrength < 1.0f || req.isSwimming || req.dodgeActive || (cam && cam->IsInFirstPerson())) {
				s_lastHands = 0;
				return;
			}
			req.castShows = req.castArmWeight[0] > 0.001f || req.castArmWeight[1] > 0.001f;
			const auto* state = pc->AsActorState();
			req.castMoves = req.isMoving || (s_turnHold > 0.0f && !(state && state->IsSneaking()));
			req.castTurns = !req.isMounted && !req.isAttacking && !req.isBlocking && req.leftSpellGuardWeight <= 0.001f;
			const bool left = s_hand[0].aimed && !req.isMounted, right = s_hand[1].aimed;

			bool npc = false, tracked = false;
			pc->GetGraphVariableBool("IsNPC", npc);
			pc->GetGraphVariableBool("bHeadTracking", tracked);
			req.castHeadFree = !(npc && tracked);
			req.castDual = dual && (s_hand[0].aimed || right) && !req.isMounted;
			req.castHands = req.castDual ? 3 : static_cast<std::uint8_t>((left ? 1 : 0) | (right ? 2 : 0));
			if (!req.castHands) {
				s_lastHands = 0;
				return;
			}

			const float aim = -pc->GetAimAngle() / CastAim::kDeg;
			req.castAim = std::isfinite(aim) ? std::clamp(aim, -90.0f, 90.0f) : 0.0f;
			RE::NiPoint3 point{};
			bool locked = false;
			if ((!left || s_hand[0].missile) && (!right || s_hand[1].missile) && TDMBuiltin::SpellGuidancePoint(point)) {
				const auto from = pc->GetPosition();
				const float flat = std::hypot(point.x - from.x, point.y - from.y);
				const float up = std::atan2(point.z - (from.z + 105.0f), std::max(60.0f, flat)) / CastAim::kDeg;
				if (std::isfinite(up)) {
					req.castAim = up;
					locked = true;
					const float aside = -StepCore::WrapPi(std::atan2(point.x - from.x, point.y - from.y) - pc->GetAngleZ()) / CastAim::kDeg;
					if (flat > 60.0f && std::abs(aside) < 90.0f) req.castAside = aside;
				}
			}
			bool aimed = false;
			if (npc && pc->GetGraphVariableBool("bAimActive", aimed) && aimed) req.castGraphPitch = aim;
			req.castLook = !req.isMounted && req.castHeadFree;
			if (req.castHands != s_lastHands && cfg.logDiagnostics && s_logged < 200) {
				++s_logged;
				const auto* shown = spell[1] ? spell[1] : spell[0];
				logger::info("Cast arm: {}{}, {}, aim {:.0f} deg up ({}), graph casting left {} right {} dual {}, spine pitched by the graph {:.0f} deg, hands {}/{}{}",
					req.castDual ? "both on one spell" : req.castHands == 3 ? "both" : right ? "right" : "left", req.isMounted ? ", riding" : "",
					shown && shown->GetName() ? shown->GetName() : "release", req.castAim, locked ? "locked target" : "crosshair", graph[0], graph[1], dual,
					req.castGraphPitch, req.leftHandType, req.rightHandType, req.isInAir ? ", in the air" : "");
			}
			s_lastHands = req.castHands;
		}
	}

	void PublishMainThreadSnapshot(float dt)
	{
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (!pc) return;
		g_bowClock.fetch_add(std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<float>(std::clamp(dt, 0.0f, 0.1f) * std::clamp(RE::BSTimer::QGlobalTimeMultiplier(), 0.05f, 2.0f))).count());

		if (GetConfig().poseEngine) {
			RE::BSAnimationGraphManagerPtr manager;
			if (pc->GetAnimationGraphManager(manager) && manager) {
				for (const auto& graph : manager->graphs) {
					if (graph) ClipReplacer::ScheduleCustomClipPreload(*graph, true);
				}
			}
			ClipReplacer::PollPendingLoads();
		}

		static float airTimer = 0.0f;
		static float landTimer = 10.0f;
		static float swimClock = 0.0f;
		static bool prevAttacking = false;
		static bool prevSwim = false;
		static bool prevSub68 = false;
		static bool prevDrawn = false;
		static bool prevAir = false;
		static bool prevDodge = false;
		static bool prevAirCombat = false;
		static bool prevHold = false;
		static std::uint32_t stateEpoch = 1;
		static float cachedFpLean = -1.0f;
		static float cachedTpLean = -1.0f;
		static float cachedNoise = -1.0f;
		static bool cachedLeanEn = false;

		const auto& cfg = GetConfig();
		if (cachedLeanEn != cfg.enableLeaning ||
			std::abs(cachedFpLean - cfg.leanMultiplier1stPerson) > 1e-4f ||
			std::abs(cachedTpLean - cfg.leanMultiplier3rdPerson) > 1e-4f ||
			std::abs(cachedNoise - cfg.cameraNoiseMult1stPerson) > 1e-4f) {
			cachedLeanEn = cfg.enableLeaning;
			cachedFpLean = cfg.leanMultiplier1stPerson;
			cachedTpLean = cfg.leanMultiplier3rdPerson;
			cachedNoise = cfg.cameraNoiseMult1stPerson;
			ApplyLeaningSettings();
		}

		{
			static float s_leanCheck = 0.0f;
			s_leanCheck += std::clamp(dt, 0.0f, 0.1f);
			if (s_leanCheck >= 0.5f) {
				s_leanCheck = 0.0f;
				const bool eff = cfg.enabled && cfg.enableLeaning;
				const float wantTp = eff ? cfg.leanMultiplier3rdPerson : 0.0f;
				float tp = 0.0f, maxAngle = 0.0f;
				const bool haveTp = pc->GetGraphVariableFloat("fLeanMult_ThirdPerson", tp);
				const bool haveMax = pc->GetGraphVariableFloat("fVPC_MaxLeanAngle", maxAngle);
				if ((haveTp && std::abs(tp - wantTp) > 1e-3f) || (haveMax && std::abs(maxAngle - cfg.tdmMaxLeaningStrength) > 1e-3f)) {
					if (cfg.logDiagnostics) {
						static int s_logged = 0;
						if (s_logged++ < 40) {
							logger::info("Leaning: graph values were reset (lean mult {:.2f}, max angle {:.2f}; want {:.2f} / {:.2f}), sent again",
								tp, maxAngle, wantTp, cfg.tdmMaxLeaningStrength);
						}
					}
					ApplyLeaningSettings();
				}
			}
		}

		ActorPoseRequest req{};
		TryGetSnapshot(pc->GetFormID(), req);
		req.formID = pc->GetFormID();
		req.isPlayer = true;

		auto* st = pc->AsActorState();
		req.isMoving = IsActorMoving(st);
		req.isSprinting = st && st->IsSprinting();
		req.isBlocking = pc->IsBlocking() && !pc->IsOnMount();
		req.guardHeld = DualMounted::IsGuardHeld();
		req.isSwimming = st && st->IsSwimming();
		req.isWeaponDrawn = st && st->IsWeaponDrawn();
		req.weaponOut = st && st->GetWeaponState() != RE::WEAPON_STATE::kSheathed;
		req.weaponState = st ? static_cast<std::uint8_t>(st->GetWeaponState()) : 0;
		req.hasRightWeapon = pc->GetEquippedObject(false) && pc->GetEquippedObject(false)->As<RE::TESObjectWEAP>() != nullptr;
		auto handType = [](RE::TESForm* f) -> std::int8_t {
			if (!f) return 0;
			if (auto* w = f->As<RE::TESObjectWEAP>()) return static_cast<std::int8_t>(w->GetWeaponType());
			if (f->Is(RE::FormType::Spell)) return 9;
			if (f->Is(RE::FormType::Armor)) return 10;
			if (f->Is(RE::FormType::Light)) return 11;
			return -1;
		};
		req.rightHandType = handType(pc->GetEquippedObject(false));
		req.leftHandType = handType(pc->GetEquippedObject(true));
		{
			const auto* held = pc->GetEquippedObject(false);
			const auto* weapon = held ? held->As<RE::TESObjectWEAP>() : nullptr;
			g_handsNow.store(!req.weaponOut || !weapon ? 0 : weapon->IsCrossbow() ? 2 : weapon->IsBow() ? 1 : 0);
		}
		{
			auto weapType = [](RE::TESForm* f) -> int {
				const auto* w = f ? f->As<RE::TESObjectWEAP>() : nullptr;
				return w ? static_cast<int>(w->GetWeaponType()) : -1;
			};
			auto* rObj = pc->GetEquippedObject(false);
			auto* lObj = pc->GetEquippedObject(true);
			const int rT = weapType(rObj);
			const int lT = weapType(lObj);
			const bool bow = rT == 7 || lT == 7;
			req.gripBow = bow;
			req.gripRight = !bow && rT >= 1 && rT <= 9;
			req.gripLeft = bow || (lT >= 1 && lT <= 4) || lT == 8 ||
				(lObj && (lObj->Is(RE::FormType::Armor) || lObj->Is(RE::FormType::Light)));
		}
		{
			auto isSpell = [](RE::TESForm* f) { return f && (f->Is(RE::FormType::Spell) || f->Is(RE::FormType::Scroll)); };
			auto isEmpty = [](RE::TESForm* f) {
				if (!f) return true;
				const auto* w = f->As<RE::TESObjectWEAP>();
				return w && w->GetWeaponType() == RE::WEAPON_TYPE::kHandToHandMelee;
			};
			auto* r = pc->GetEquippedObject(false);
			auto* l = pc->GetEquippedObject(true);
			req.drawnSprintOneSpell = cfg.enabled && cfg.drawnSprintAsSheathed && req.weaponOut &&
				((isSpell(r) && isEmpty(l)) || (isEmpty(r) && isSpell(l)));
		}
		req.isMounted = pc->IsOnMount();
		req.playableRace = HasHumanBody(pc);
		req.beastForm = BeastCombat::IsBeast(pc);
		req.isInAir = Offsets::InMidair(pc);
		{
			auto* stB = pc->AsActorState();
			bool skyParkour = false;
			pc->GetGraphVariableBool("SkyParkourOngoing", skyParkour);
			bool animDriven = false;
			pc->GetGraphVariableBool("bAnimationDriven", animDriven);
			req.poseTaken = pc->IsInKillMove() || skyParkour || pc->IsDead() ||
				(stB && (stB->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal || stB->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal ||
					stB->GetLifeState() != RE::ACTOR_LIFE_STATE::kAlive || stB->IsFlying()));
			req.poseBusy = req.poseTaken || animDriven;
			req.rideFree = req.isMounted && stB && stB->GetSitSleepState() == RE::SIT_SLEEP_STATE::kIsSitting && !pc->IsInKillMove() && !skyParkour && !pc->IsDead() &&
				stB->GetKnockState() == RE::KNOCK_STATE_ENUM::kNormal && stB->GetLifeState() == RE::ACTOR_LIFE_STATE::kAlive && !stB->IsFlying();
			if (static bool s_was = false; std::exchange(s_was, req.rideFree) != req.rideFree && req.rideFree && cfg.logDiagnostics) {
				static int s_logs = 0;
				if (s_logs++ < 20) logger::info("Riding: the arms are ours (animation driven {}, busy {})", animDriven, req.poseBusy);
			}
		}
		const bool holding = DualMounted::IsHoldingAttack();
		req.isAttacking = holding || (st && st->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone);
		req.bowAim = cfg.bowLandingTurn && !REL::Module::IsVR() && req.playableRace && !req.isMounted && req.rightHandType == 7 && st && st->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone &&
			st->GetAttackState() != RE::ATTACK_STATE_ENUM::kBash;
		req.bowOver = req.bowAim && DualMounted::IsBowShotOver() && (cfg.sprintJumpArms || !req.isInAir);

		float subLvl = 0.0f;
		if (auto* cell = pc->GetParentCell()) {
			using FnGetSub = float (*)(RE::Actor*, float, RE::TESObjectCELL*);
			static REL::Relocation<FnGetSub> getSub{ Offsets::GetSubmergeLevel };
			subLvl = getSub(pc, pc->GetPosition().z, cell);
		}
		req.submergeLevel = subLvl;

		static bool swimLook = false;
		static bool prevEngineSwim = false;
		static int engineFlips = 0;
		static float swimOnTime = 0.0f;
		static float swimOffTime = 0.0f;
		static float swimLookAge = 10.0f;
		static std::uint32_t swimFadeToken = 0;
		static float swimFadeDuration = 0.30f;
		{
			constexpr float kOnHold = 0.20f;
			constexpr float kOffHold = 0.30f;
			constexpr float kMinDwell = 0.35f;
			const float step = std::clamp(dt, 0.0f, 0.1f);
			const auto& mods = GetExternalMods();
			const bool ownSwimClips = cfg.underwaterCombat && cfg.clipReplacer && !mods.hasSvimex && mods.UseBuiltinClipReplacer();
			auto* ctrl = pc->GetCharController();
			const bool support = ctrl && ctrl->flags.any(RE::CHARACTER_FLAGS::kSupport);
			if (req.isSwimming != prevEngineSwim) {
				prevEngineSwim = req.isSwimming;
				++engineFlips;
			}
			swimOnTime = req.isSwimming ? swimOnTime + step : 0.0f;
			swimOffTime = req.isSwimming ? 0.0f : swimOffTime + step;
			swimLookAge = std::min(10.0f, swimLookAge + step);
			bool want = req.isSwimming;
			bool immediate = !ownSwimClips;
			if (ownSwimClips) {
				if (!swimLook) {
					want = req.isSwimming && (swimOnTime >= kOnHold || subLvl >= 0.85f);
				} else if (subLvl <= 0.05f) {
					want = false;
					immediate = true;
				} else {
					want = !(swimOffTime >= kOffHold || (!req.isSwimming && support && subLvl < 0.65f && swimOffTime >= 0.06f));
				}
			}
			if (want != swimLook && (immediate || swimLookAge >= kMinDwell)) {
				swimLook = want;
				swimLookAge = 0.0f;
				if (ownSwimClips) {
					++swimFadeToken;
					swimFadeDuration = want ? 0.25f : 0.20f;
					if (cfg.logDiagnostics) {
						static int s_logged = 0;
						if (s_logged++ < 200) {
							logger::info("Swim look: {} (engine swim={} for {:.2f}s, submerge {:.2f}, support={}, {} engine flag change(s) since the "
										 "last look change), fade {:.2f}s",
								want ? "swimming" : "on the ground", req.isSwimming, req.isSwimming ? swimOnTime : swimOffTime, subLvl, support,
								engineFlips, swimFadeDuration);
						}
					}
				}
				engineFlips = 0;
			}
		}
		req.swimLook = swimLook;
		req.swimFadeToken = swimFadeToken;
		req.swimFadeDuration = swimFadeDuration;
		g_playerSwimLook.store(swimLook ? 1 : 0, std::memory_order_relaxed);

		{
			constexpr float kSwimStop = 0.60f;
			constexpr float kSwimStart = 0.40f;
			static bool applied = false;
			static float ownStop = 0.30f;
			static float ownStart = 0.30f;
			static float recheck = 0.0f;
			const bool want = cfg.underwaterCombat && !GetExternalMods().hasSvimex && swimLook && req.playableRace && !req.isMounted;
			auto setAll = [pc](const char* a_name, float a_val) {
				const RE::BSFixedString name{ a_name };
				pc->SetGraphVariableFloat(name, a_val);
				RE::BSAnimationGraphManagerPtr mgr;
				if (pc->GetAnimationGraphManager(mgr) && mgr) {
					auto& rt = mgr->GetRuntimeData();
					RE::BSSpinLockGuard lk(rt.updateLock);
					for (std::uint32_t i = 0; i < mgr->graphs.size(); ++i) {
						if (i != rt.activeGraph && mgr->graphs[i]) Offsets::SetGraphVariableFloat(mgr->graphs[i].get(), name, a_val);
					}
				}
			};
			if (want && !applied) {
				float v = 0.0f;
				if (pc->GetGraphVariableFloat("blendMoveStop", v) && std::abs(v - kSwimStop) > 1e-3f) ownStop = v;
				if (pc->GetGraphVariableFloat("blendMoveStart", v) && std::abs(v - kSwimStart) > 1e-3f) ownStart = v;
				setAll("blendMoveStop", kSwimStop);
				setAll("blendMoveStart", kSwimStart);
				applied = true;
				if (cfg.logDiagnostics) {
					float s = -1.0f;
					float b = -1.0f;
					pc->GetGraphVariableFloat("blendMoveStop", s);
					pc->GetGraphVariableFloat("blendMoveStart", b);
					logger::info("Swim move blends: blendMoveStop {:.2f} -> {:.2f}, blendMoveStart {:.2f} -> {:.2f} (read back {:.2f} / {:.2f})",
						ownStop, kSwimStop, ownStart, kSwimStart, s, b);
				}
			} else if (!want && applied) {
				setAll("blendMoveStop", ownStop);
				setAll("blendMoveStart", ownStart);
				applied = false;
				if (cfg.logDiagnostics) logger::info("Swim move blends: restored blendMoveStop {:.2f}, blendMoveStart {:.2f}", ownStop, ownStart);
			} else if (!want && (recheck += std::clamp(dt, 0.0f, 0.1f)) >= 1.0f) {
				recheck = 0.0f;
				float v = 0.0f;
				if (pc->GetGraphVariableFloat("blendMoveStop", v) && std::abs(v - kSwimStop) < 1e-3f) setAll("blendMoveStop", ownStop);
				if (pc->GetGraphVariableFloat("blendMoveStart", v) && std::abs(v - kSwimStart) < 1e-3f) setAll("blendMoveStart", ownStart);
			}
		}

		if (cfg.logDiagnostics && swimLook && req.isMoving) {
			static auto s_next = std::chrono::steady_clock::time_point{};
			static int s_count = 0;
			const auto tnow = std::chrono::steady_clock::now();
			if (tnow >= s_next && s_count < 40) {
				s_next = tnow + std::chrono::seconds(1);
				++s_count;
				auto* root = pc->Get3D1(false);
				auto* head = root ? root->GetObjectByName("NPC Head [Head]") : nullptr;
				auto* mouth = root ? root->GetObjectByName("NPC Head MagicNode [Hmag]") : nullptr;
				const float water = pc->GetWaterHeight();
				if (head && water > -1.0e6f) {
					logger::info("Swim head: head {:+.1f}, mouth {:+.1f} over the water (water z {:.1f}, feet z {:.1f}, submerge {:.2f}, sprint={})",
						head->world.translate.z - water, mouth ? mouth->world.translate.z - water : -999.0f, water, pc->GetPositionZ(), subLvl,
						req.isSprinting);
				}
			}
		}

		const bool sub68 = subLvl >= 0.68f;
		const bool airCombat = req.isInAir && (req.isAttacking || req.isBlocking);
		const bool dodgeStartup = req.dodgeActive && req.dodgeElapsed < 0.12f;
		const bool swimDrawChanged = req.isSwimming && (req.isWeaponDrawn != prevDrawn);
		if (airCombat != prevAirCombat || (req.isInAir != prevAir && PlainJumps::Animations()) || holding != prevHold ||
			swimDrawChanged || (req.isAttacking != prevAttacking && !req.dodgeActive)) {
			float fadeDur = req.isInAir != prevAir ? 0.14f : 0.13f;
			if (req.isAttacking != prevAttacking) {
				if (req.isSwimming) {
					fadeDur = (!req.isAttacking && prevAttacking) ? 0.34f : 0.24f;
				} else {
					fadeDur = (req.isInAir && req.isAttacking && !prevAttacking) ? 0.10f : 0.16f;
				}
			} else if (swimDrawChanged) {
				fadeDur = 0.24f;
			}
			RequestGraphCrossFade(req.formID, fadeDur);
		}
		prevAttacking = req.isAttacking;

		if (airCombat != prevAirCombat || dodgeStartup != prevDodge || req.swimLook != prevSwim || sub68 != prevSub68 || req.isWeaponDrawn != prevDrawn || req.isInAir != prevAir || holding != prevHold) {
			prevAirCombat = airCombat;
			prevDodge = dodgeStartup;
			prevSwim = req.swimLook;
			prevSub68 = sub68;
			prevDrawn = req.isWeaponDrawn;
			prevAir = req.isInAir;
			prevHold = holding;
			++stateEpoch;
		}
		req.stateEpoch = stateEpoch;

		if (req.isInAir) {
			airTimer += dt;
			landTimer = 0.0f;
		} else {
			airTimer = 0.0f;
			landTimer = std::min(10.0f, landTimer + dt);
		}
		req.timeInAir = airTimer;
		req.timeSinceLand = landTimer;
		WatchCasting(pc, req, dt);
		static float airPoseRamp = 0.0f;
		static bool airFromJump = false;
		static bool airPoseHeld = false;
		{
			static float airPoseTime = 0.0f;
			static float fallClock = 0.0f;
			const float step = std::clamp(dt, 0.0f, 0.1f);
			bool inJumpState = false;
			pc->GetGraphVariableBool("bInJumpState", inJumpState);
			if (!req.isInAir) airPoseHeld = false;
			if (req.dodgeActive || req.poseBusy) {
				airPoseRamp = 0.0f;
				fallClock = 0.0f;
				airFromJump = false;
			} else if (req.isInAir) {
				airPoseTime = airTimer;
				if (inJumpState) {
					airPoseRamp = airPoseHeld ? std::min(1.0f, airPoseRamp + step / 0.12f) : 1.0f;
					airFromJump = !airPoseHeld;
				} else {
					fallClock += step;
					float vz = 0.0f;
					if (auto* ctl = pc->GetCharController()) {
						RE::hkVector4 v{};
						ctl->GetLinearVelocityImpl(v);
						vz = v.quad.m128_f32[2] / RE::bhkWorld::GetWorldScale();
					}

					static bool farFromGround = false;

					static bool rampedThisPhase = false;
					if (fallClock <= step) rampedThisPhase = farFromGround = false;

					if (!rampedThisPhase && fallClock < 0.25f && (vz < -120.0f || fallClock >= 0.10f)) {
						const float g = Water::PlayerGroundDistance(200.0f);
						farFromGround = g < 0.0f || g > 40.0f;
					}
					if (fallClock >= 0.25f || ((vz < -120.0f || fallClock >= 0.10f) && farFromGround) || rampedThisPhase) {
						airPoseRamp = std::min(1.0f, airPoseRamp + step / 0.12f);
						rampedThisPhase = true;
					}
				}
			} else {
				fallClock = 0.0f;
				airPoseRamp = airFromJump ? 0.0f : std::max(0.0f, airPoseRamp - step / 0.15f);
				airFromJump = false;
			}
			if (!PlainJumps::Shown()) airPoseRamp = 0.0f;
			req.airPoseWeight = airPoseRamp * airPoseRamp * (3.0f - 2.0f * airPoseRamp);
			req.airPoseTime = airPoseTime;
		}
		req.airborneCombatActive = req.isInAir && (req.isAttacking || req.isBlocking);

		{
			static float calmRamp = 0.0f;
			static float shieldRamp = 0.0f;
			const float step = std::clamp(dt, 0.0f, 0.1f);
			const bool calmWant = cfg.calmFreeArm && req.isWeaponDrawn && req.rightHandType >= 1 && req.rightHandType <= 4 &&
				req.leftHandType == 0 && !req.isMounted && !req.isSwimming && !req.dodgeActive && !req.isAttacking && !req.isInAir && !req.poseBusy;
			calmRamp = std::clamp(calmRamp + (calmWant ? step : -step) / 0.15f, 0.0f, 1.0f);
			const bool shieldWant = cfg.shieldArmInAir && PlainJumps::Shown() && !Movement::IsShouting() && req.isInAir && req.leftHandType == 10 && req.isWeaponDrawn &&
				!req.isMounted && !req.isSwimming && !req.dodgeActive && !req.isAttacking && !req.isBlocking;
			shieldRamp = std::clamp(shieldRamp + (shieldWant ? step / 0.10f : -step / 0.15f), 0.0f, 1.0f);
			req.calmArmWeight = calmRamp * calmRamp * (3.0f - 2.0f * calmRamp);
			static float bowArmRamp = 0.0f;
			const bool bowArmWant = cfg.bowRunArmSwing < 0.999f && req.isWeaponDrawn && req.rightHandType == 7 && !req.isAttacking &&
				!req.isInAir && !req.isSwimming && !req.isMounted && !req.dodgeActive && !req.poseBusy;
			bowArmRamp = std::clamp(bowArmRamp + (bowArmWant ? step : -step) / 0.15f, 0.0f, 1.0f);
			req.bowRunArmWeight = bowArmRamp * bowArmRamp * (3.0f - 2.0f * bowArmRamp);
			req.shieldArmWeight = shieldRamp * shieldRamp * (3.0f - 2.0f * shieldRamp);
			static float spellGuardRamp = 0.0f;
			const bool spellGuardWant = DualMounted::IsLeftSpellGuard() && req.isWeaponDrawn && !req.isMounted && !req.isSwimming && !req.dodgeActive &&
				!req.poseBusy && !(st && st->IsStaggered());
			spellGuardRamp = std::clamp(spellGuardRamp + (spellGuardWant ? step / 0.16f : -step / 0.22f), 0.0f, 1.0f);
			req.leftSpellGuardWeight = spellGuardRamp * spellGuardRamp * (3.0f - 2.0f * spellGuardRamp);

			static float jumpArmRamp = 0.0f;
			static float jumpArmTime = 0.0f;
			static JumpArmPlan jumpArmPlan{};
			float sprintJumpAge = 0.0f;
			static JumpArmPlan plan{};
			if (!Grip::ChangeWaits()) plan = PlanJumpArms(pc->GetEquippedObject(false), pc->GetEquippedObject(true));

			const bool jumping = Movement::GetSprintJumpAge(sprintJumpAge);

			const bool falling = !jumping && req.isInAir && req.airPoseWeight > 0.05f;

			static bool s_armsRealJump = false;
			static bool s_armsWasAir = false;
			if (auto* ctlA = pc->GetCharController()) {
				const bool jumpingNow = ctlA->context.currentState == RE::hkpCharacterStateType::kJumping ||
					ctlA->flags.any(RE::CHARACTER_FLAGS::kJumping);
				if (req.isInAir && !s_armsWasAir) s_armsRealJump = jumpingNow;
				else if (req.isInAir && req.timeInAir < 0.15f && jumpingNow) s_armsRealJump = true;
			}
			s_armsWasAir = req.isInAir;
			bool inJumpStateArms = false;
			pc->GetGraphVariableBool("bInJumpState", inJumpStateArms);

			const bool bowLanding = !req.isInAir && inJumpStateArms && req.rightHandType == 7 && req.timeSinceLand < 0.40f && (jumpArmRamp > 0.0f || !cfg.bowLandingTurn || REL::Module::IsVR());
			const bool jumpArmWant = cfg.sprintJumpArms && PlainJumps::Shown() && (jumping || falling || bowLanding) && req.playableRace &&
				req.isWeaponDrawn && (plan.r || plan.l) && !req.isMounted && !req.isSwimming && !req.dodgeActive &&
				(!req.isAttacking || req.bowOver) && !req.isBlocking && !BashRuns() && !req.poseBusy && !Movement::IsShouting();

			static float jumpTorsoRamp = 0.0f;
			const bool jumpTorsoWant = jumpArmWant && req.isInAir;
			jumpTorsoRamp = req.poseBusy ? 0.0f : std::clamp(jumpTorsoRamp + (jumpTorsoWant ? step / 0.12f : -step / (req.isInAir ? 0.20f : 0.05f)), 0.0f, 1.0f);
			req.jumpTorsoWeight = jumpTorsoRamp * jumpTorsoRamp * (3.0f - 2.0f * jumpTorsoRamp);
			if (cfg.logDiagnostics) {
				static float maxBlend = 0.0f, maxTwist = 0.0f;
				static bool airSeen = false;
				if (req.isInAir && inJumpStateArms) {
					float b = 0.0f, tw = 0.0f;
					if (pc->GetGraphVariableFloat("fJumpUpperBodyBlend", b)) maxBlend = std::max(maxBlend, b);
					if (pc->GetGraphVariableFloat("fJumpTwist", tw)) maxTwist = std::max(maxTwist, std::abs(tw));
					airSeen = true;
				} else if (!req.isInAir && airSeen) {
					static int s_logged = 0;
					if (s_logged++ < 80) logger::info("Jump layer over the last jump: upper body blend max {:.2f}, body twist max {:.0f} deg (R={} drawn={})",
						maxBlend, maxTwist, req.rightHandType, req.isWeaponDrawn);
					maxBlend = maxTwist = 0.0f;
					airSeen = false;
				}
			}
			if (jumpArmWant) {
				constexpr float kJumpArmHold = 0.45f;
				const float target = (jumping && (s_armsRealJump || AirJump::SecondsSince() < AirJump::kNone)) ? std::min(sprintJumpAge, kJumpArmHold) : kJumpArmHold;

				jumpArmTime = AirJump::SecondsSince() < 0.3f ? std::max(target, jumpArmTime - step * 4.5f) : target;
				jumpArmPlan = plan;
			}
			jumpArmRamp = req.poseBusy ? 0.0f : std::clamp(jumpArmRamp + (jumpArmWant ? step / 0.12f : -step / 0.20f), 0.0f, 1.0f);
			if (cfg.logDiagnostics) {
				static bool prevJumpArmWant = false;
				static int jumpArmLogged = 0;
				if (jumpArmWant != prevJumpArmWant && jumpArmLogged < 120) {
					++jumpArmLogged;
					if (jumpArmWant) {
						logger::info("Jump upper body: on (R={} L={}: right {}, left {})", req.rightHandType, req.leftHandType,
							req.castArmWeight[1] > 0.5f ? "casts" : plan.r ? plan.r : "graph", req.castArmWeight[0] > 0.5f ? "casts" : plan.l ? plan.l : "graph");
					} else {
						logger::info("Jump upper body: off after {:.2f} s (air={} attacking={} blocking={} drawn={} dodge={})", jumpArmTime,
							req.isInAir, req.isAttacking, req.isBlocking, req.isWeaponDrawn, req.dodgeActive);
					}
				}
				prevJumpArmWant = jumpArmWant;
			}
			req.jumpArmWeight = jumpArmRamp * jumpArmRamp * (3.0f - 2.0f * jumpArmRamp);
			req.jumpArmTime = jumpArmTime;
			static float steadyRamp = 0.0f;
			{
				bool inJumpState = false;
				pc->GetGraphVariableBool("bInJumpState", inJumpState);

				bool casting = Movement::IsShouting() || req.castArmWeight[0] > 0.5f || req.castArmWeight[1] > 0.5f;
				for (auto src : { RE::MagicSystem::CastingSource::kLeftHand, RE::MagicSystem::CastingSource::kRightHand }) {
					if (auto* mc = pc->GetMagicCaster(src); mc && mc->state != RE::MagicCaster::State::kNone) casting = true;
				}

				static bool realJump = false;
				static bool wasInAir = false;
				float vz = 0.0f;
				if (auto* ctl = pc->GetCharController()) {
					RE::hkVector4 v{};
					ctl->GetLinearVelocityImpl(v);
					vz = v.quad.m128_f32[2] / RE::bhkWorld::GetWorldScale();
					const bool jumpingNow = ctl->context.currentState == RE::hkpCharacterStateType::kJumping ||
						ctl->flags.any(RE::CHARACTER_FLAGS::kJumping);
					if (req.isInAir && !wasInAir) realJump = jumpingNow;
					else if (req.isInAir && req.timeInAir < 0.15f && jumpingNow) realJump = true;
				}
				wasInAir = req.isInAir;

				const bool steadyWant = cfg.steadyAirTorso && PlainJumps::Shown() && req.isInAir && req.playableRace && !req.dodgeActive && !req.isMounted &&
					!req.isSwimming && (!req.isAttacking || req.bowOver) && !req.isBlocking && !BashRuns() && !casting && !req.poseBusy &&
					((inJumpState && (realJump || AirJump::SecondsSince() < AirJump::kNone)) ? std::min(req.timeInAir, AirJump::SecondsSince()) >= 0.40f : req.airPoseWeight > 0.5f);
				const float outTime = req.isInAir ? 0.20f : 0.06f;
				steadyRamp = req.poseBusy ? 0.0f : std::clamp(steadyRamp + (steadyWant ? step / 0.25f : -step / outTime), 0.0f, 1.0f);
				req.steadyAirWeight = steadyRamp * steadyRamp * (3.0f - 2.0f * steadyRamp);
				(void)vz;
			}
			{
				static float airAtkRamp = 0.0f;
				static float airAtkTime = 0.0f;
				const bool want = req.isInAir && !req.dodgeActive && !req.isMounted && !req.isSwimming && !req.poseBusy;
				if (want) airAtkTime = std::clamp(req.timeInAir, 0.0f, 0.43f);
				airAtkRamp = req.poseBusy ? 0.0f : std::clamp(airAtkRamp + (want ? step / 0.10f : -step / 0.15f), 0.0f, 1.0f);
				req.airAttackLegWeight = airAtkRamp * airAtkRamp * (3.0f - 2.0f * airAtkRamp);
				req.airAttackLegTime = airAtkTime;
			}
			req.inJumpState = inJumpStateArms;
			if (!pc->GetGraphVariableFloat("fJumpUpperBodyBlend", req.jumpUpperBlend)) req.jumpUpperBlend = 0.0f;
			PlanLanding(pc, req, dt);
			if (req.landHold) {
				airPoseRamp = req.airPoseWeight = 0.0f;
				airFromJump = false;
				airPoseHeld = true;
			}

			req.landWhole = req.softLanding && (!req.isInAir || req.landHold) && LandHard(req.landImpact) <= 0.0f && (!req.isAttacking || req.bowAim) && !req.isBlocking && !BashRuns();
			if (req.landWhole) steadyRamp = jumpTorsoRamp = jumpArmRamp = req.steadyAirWeight = req.jumpTorsoWeight = req.jumpArmWeight = 0.0f;
			req.jumpTorsoClip = jumpArmPlan.torso;
			req.jumpArmFists = jumpArmPlan.fists;
			req.jumpArmClipR = jumpArmPlan.r;
			req.jumpArmClipL = jumpArmPlan.l;
			req.jumpArmTimedR = jumpArmPlan.rTimed;
			req.jumpArmTimedL = jumpArmPlan.lTimed;

			static float legRamp = 0.0f;
			static float legHold = 0.0f;

			const bool inWater = req.swimLook && req.submergeLevel > 0.30f && req.playableRace;

			req.swimSwapWanted = WantSwimSwap(req);
			const auto ws = static_cast<RE::WEAPON_STATE>(req.weaponState);
			const bool plainSwapSwim = req.swimSwapWanted && (ws == RE::WEAPON_STATE::kDrawn || ws == RE::WEAPON_STATE::kSheathed) &&
				!req.isAttacking && !req.isBlocking && !req.dodgeActive;
			const bool wantNow = inWater && !plainSwapSwim && (req.weaponOut || (GetExternalMods().hasSvimex && Water::GraphSwimStopped()));
			legHold = plainSwapSwim && req.isSprinting ? 0.0f : (wantNow ? 0.2f : std::max(0.0f, legHold - step));
			const bool wantLegs = wantNow || (inWater && legHold > 0.0f);
			legRamp = std::clamp(legRamp + (wantLegs ? step / 0.1f : -step / 0.2f), 0.0f, 1.0f);
			req.swimLegWeight = legRamp * legRamp * (3.0f - 2.0f * legRamp);

			static float gripRamp = 0.0f;
			const bool bowLowers = req.gripBow && BowLowerPlaying();
			const bool gripWant = cfg.enabled && cfg.underwaterCombat && cfg.drawnSwimAsSheathed && req.isSwimming &&
				req.playableRace && !req.isMounted && ws == RE::WEAPON_STATE::kDrawn && !req.isAttacking && !req.dodgeActive &&
				(req.gripRight || req.gripLeft) && !bowLowers;
			gripRamp = std::clamp(gripRamp + (gripWant ? step : -step) / 0.15f, 0.0f, 1.0f);
			req.swimGripWeight = gripRamp * gripRamp * (3.0f - 2.0f * gripRamp);
			req.swimWeaponVisible = cfg.enabled && cfg.underwaterCombat && req.isSwimming && req.playableRace && !req.isMounted &&
				ws != RE::WEAPON_STATE::kSheathed;

			static float swim1PRamp = 0.0f;
			static float swim1PMix = 1.0f;
			static float swim1PClock = 0.0f;
			static std::uint8_t swim1PSlot = 0;
			static std::uint8_t swim1PPrev = 0;
			const bool spellOut = ws == RE::WEAPON_STATE::kDrawn && (req.rightHandType == 9 || req.leftHandType == 9);
			const bool swim1PWant = cfg.enabled && cfg.firstPersonSwimArms && !GetExternalMods().hasSvimex && inWater &&
				!req.isMounted && !req.isAttacking && !req.isBlocking && !req.dodgeActive && !spellOut && !bowLowers &&
				(ws == RE::WEAPON_STATE::kSheathed || ws == RE::WEAPON_STATE::kDrawn);
			const std::uint8_t swim1PNow = !req.isMoving ? 0 : (req.isSprinting ? 2 : 1);
			if (swim1PNow != swim1PSlot) {
				swim1PPrev = swim1PSlot;
				swim1PSlot = swim1PNow;
				swim1PMix = 0.0f;
			}
			swim1PMix = std::clamp(swim1PMix + step / 0.25f, 0.0f, 1.0f);
			swim1PRamp = std::clamp(swim1PRamp + (swim1PWant ? step : -step) / 0.2f, 0.0f, 1.0f);
			swim1PClock = swim1PRamp > 0.0f ? std::fmod(swim1PClock + step, 3600.0f) : 0.0f;
			req.swim1PWeight = swim1PRamp * swim1PRamp * (3.0f - 2.0f * swim1PRamp);
			req.swim1PSlot = swim1PSlot;
			req.swim1PPrevSlot = swim1PPrev;
			req.swim1PMix = swim1PMix * swim1PMix * (3.0f - 2.0f * swim1PMix);
			req.swim1PClock = swim1PClock;

			const bool sprintSwap = plainSwapSwim && req.isSprinting && req.isMoving && GetExternalMods().hasSvimex;
			req.swimSprintTime = sprintSwap ? std::fmod(std::max(0.0f, req.swimSprintTime) +
				step * std::clamp(cfg.swimSprintAnimSpeed, 0.5f, 1.0f), 600.0f) : -1.0f;

			static float hopTail = 0.0f;
			static float hopTailDuration = 0.8f;
			constexpr float kHopTail = 0.25f;
			float hopPhase = 0.0f;
			float hopElapsed = 0.0f;
			float hopDuration = 0.0f;
			if (req.playableRace && !req.isMounted && Water::GetSurfaceHop(hopPhase, hopElapsed, hopDuration)) {
				const float in = std::clamp(hopElapsed / 0.12f, 0.0f, 1.0f);
				req.hopPhase = hopPhase;
				req.hopWeight = in * in * (3.0f - 2.0f * in);
				hopTail = kHopTail;
				hopTailDuration = std::max(0.3f, hopDuration);
			} else if (hopTail > 0.0f && req.playableRace && req.isSwimming) {
				hopTail = std::max(0.0f, hopTail - step);
				const float w = hopTail / kHopTail;
				req.hopPhase = 1.0f + (kHopTail - hopTail) / hopTailDuration;
				req.hopWeight = w * w * (3.0f - 2.0f * w);
			} else {
				hopTail = 0.0f;
				req.hopPhase = -1.0f;
				req.hopWeight = 0.0f;
			}
		}

		swimClock = std::fmod(swimClock + std::clamp(dt, 0.0f, 0.1f), 600.0f);
		req.swimClock = swimClock;

		pc->SetGraphVariableBool("bVPC_HeadCounterLean", !req.isWeaponDrawn);

		{
			const auto attack = st ? st->GetAttackState() : RE::ATTACK_STATE_ENUM::kNone;
			StaffClear::Input in{};
			in.punching = holding || (attack >= RE::ATTACK_STATE_ENUM::kDraw && attack <= RE::ATTACK_STATE_ENUM::kFollowThrough);
			in.left = req.leftHandType;
			in.right = req.rightHandType;
			in.allowed = req.isWeaponDrawn && req.playableRace && !req.isMounted && !req.isSwimming && !req.poseTaken;
			for (int side = 0; side < 2; ++side) {
				const auto* caster = pc->GetMagicCaster(side == 0 ? RE::MagicSystem::CastingSource::kLeftHand : RE::MagicSystem::CastingSource::kRightHand);
				in.casting[side] = caster && caster->currentSpell && caster->state != RE::MagicCaster::State::kNone;
			}
			StaffClear::Update(in, dt);
		}

		req.poseTime = std::chrono::steady_clock::now();
		const bool drawnForGrip = st && (st->GetWeaponState() == RE::WEAPON_STATE::kDrawn || Grip::DrawingMelee(st->GetWeaponState()));
		const auto hands = Grip::MeleeChange(pc, drawnForGrip);
		req.gripChange = hands.id;
		req.gripInLeft = hands.left;
		req.gripWait = hands.waits;
		req.gripSprint = hands.sprint;
		req.gripRun = st && req.isMoving && st->IsRunning();
		req.gripReady = cfg.gripSwitch && cfg.twoHandGrip && drawnForGrip && !REL::Module::IsVR() && req.playableRace &&
			!req.poseTaken && (!req.poseBusy || Grip::DrawingMelee(st->GetWeaponState())) && !st->IsStaggered() &&
			!req.isMounted && !req.isSwimming && !req.dodgeActive && !req.isInAir && !req.inJumpState && !DualMounted::IsReleasingHold() &&
			!req.isAttacking && !req.isBlocking && !req.guardHeld && !req.castShows && !st->IsSneaking() &&
			((req.rightHandType >= 1 && req.rightHandType <= 4 && req.leftHandType == 0) ||
				(req.rightHandType == 0 && req.leftHandType >= 1 && req.leftHandType <= 4) ||
				((req.rightHandType == 5 || req.rightHandType == 6) && (req.leftHandType == 0 || req.leftHandType == req.rightHandType)));
		req.meleePhase = ActorPoseRequest::MeleePhase::off;
		req.meleeWeapon = 0;
		req.chainSwing = 0;
		req.chainBlend = 0.0f;
		req.chainStance = false;
		req.firstView = req.trackFeet = false;
		req.groundPosition = {};
		req.groundHeading = 0.0f;
		req.groundScale = 1.0f;
		if (cfg.smoothTransitions && !REL::Module::IsVR() && req.isWeaponDrawn && req.playableRace && !req.poseBusy &&
			!req.isMounted && !req.isSwimming && !req.dodgeActive && !req.isInAir && !req.inJumpState && req.timeSinceLand > 0.12f &&
			!req.isBlocking && !req.guardHeld && !req.castShows && !req.beastForm && st && !AttackCompat::OtherAttacks() &&
			((req.rightHandType != 5 && req.rightHandType != 6) || !st->IsStaggered()) &&
			((req.rightHandType >= 1 && req.rightHandType <= 6) || (!req.rightHandType && !req.leftHandType))) {
			using Phase = ActorPoseRequest::MeleePhase;
			using Atk = RE::ATTACK_STATE_ENUM;
			const auto attack = st->GetAttackState();
			if (holding) req.meleePhase = Phase::hold;
			else if (attack == Atk::kDraw) req.meleePhase = Phase::draw;
			else if (attack == Atk::kSwing || attack == Atk::kHit || attack == Atk::kNextAttack || attack == Atk::kFollowThrough) req.meleePhase = Phase::swing;
			else if (attack == Atk::kNone) req.meleePhase = Phase::ready;
			if (auto* w = pc->GetEquippedObject(false)) req.meleeWeapon = w->GetFormID();
			if (const auto* cam = RE::PlayerCamera::GetSingleton()) req.firstView = cam->IsInFirstPerson();
			if (cfg.smoothLightChains && req.rightHandType >= 1 && req.rightHandType <= 4 && req.leftHandType == 0 && req.meleeWeapon &&
				!req.firstView && !req.isSprinting && !st->IsSneaking() && !st->IsStaggered() && !pc->IsInKillMove() &&
				(req.meleePhase == Phase::draw || req.meleePhase == Phase::swing)) {
				req.chainStance = true;
				if (req.meleePhase == Phase::draw) {
					req.chainSwing = DualMounted::ChainedLight(pc, req.chainBlend);
				}
			}
			req.trackFeet = !req.firstView && req.isMoving && !st->IsSneaking() && !req.isSprinting &&
				(req.meleePhase == Phase::draw || req.meleePhase == Phase::swing);
			if (req.trackFeet) {
				req.groundPosition = pc->GetPosition();
				req.groundHeading = pc->GetAngleZ();
				const auto* body = pc->Get3D(false);
				req.groundScale = body ? body->world.scale : 0.0f;
				req.trackFeet = req.groundScale >= 0.70f && req.groundScale <= 1.40f && std::isfinite(req.groundHeading);
			}
		}
		UpdateActorSnapshot(req);
	}
}
