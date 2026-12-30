// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "bow_graph_patch.h"

#include "config.h"
#include "havok_ctx_call.h"
#include "havok_pose_engine.h"

namespace VPC::BowGraphPatch
{
	namespace
	{
		static constexpr bool kEnabled = true;

		namespace Off
		{
			constexpr std::size_t kBindableVBS = 0x10;
			constexpr std::size_t kVBSBindings = 0x10;
			constexpr std::size_t kBindingVarIdx = 0x1C;

			constexpr std::size_t kNodeName = 0x38;

			constexpr std::size_t kGraphRootGenerator = 0x80;
			constexpr std::size_t kGraphData = 0x88;
			constexpr std::size_t kGraphRootGeneratorClone = 0x90;

			constexpr std::size_t kDataStringData = 0x78;
			constexpr std::size_t kStringEventNames = 0x10;
			constexpr std::size_t kStringVariableNames = 0x30;

			constexpr std::size_t kSMStartStateID = 0x68;
			constexpr std::size_t kSMStates = 0x90;

			constexpr std::size_t kSIExitNotifyEvents = 0x48;
			constexpr std::size_t kSIGenerator = 0x58;
			constexpr std::size_t kSIName = 0x60;
			constexpr std::size_t kSIStateId = 0x68;

			constexpr std::size_t kEPAEvents = 0x10;
			constexpr std::size_t kEventPropertySize = 0x10;

			constexpr std::size_t kModifierGenGenerator = 0x50;
			constexpr std::size_t kManualSelGenerators = 0x48;
			constexpr std::size_t kBlenderChildren = 0x60;
			constexpr std::size_t kBlenderChildGenerator = 0x30;
			constexpr std::size_t kBSDefaultGenerator = 0x50;
			constexpr std::size_t kBSCyclicBlender = 0x50;
			constexpr std::size_t kBoneSwitchChildren = 0x58;
			constexpr std::size_t kBoneDataGenerator = 0x30;
			constexpr std::size_t kOffsetAnimClipGenerator = 0x60;
			constexpr std::size_t kBehaviorRefBehavior = 0x50;
		}

		static_assert(offsetof(RE::hkbBindable, variableBindingSet) == Off::kBindableVBS);
		static_assert(offsetof(RE::hkbNode, name) == Off::kNodeName);
		static_assert(offsetof(RE::hkbBehaviorGraph, rootGenerator) == Off::kGraphRootGenerator);
		static_assert(offsetof(RE::hkbBehaviorGraph, data) == Off::kGraphData);
		static_assert(offsetof(RE::hkbBehaviorGraph, rootGeneratorClone) == Off::kGraphRootGeneratorClone);
		static_assert(offsetof(RE::hkbBehaviorGraphData, stringData) == Off::kDataStringData);
		static_assert(offsetof(RE::hkbBehaviorGraphStringData, eventNames) == Off::kStringEventNames);
		static_assert(offsetof(RE::hkbBehaviorGraphStringData, variableNames) == Off::kStringVariableNames);
		static_assert(offsetof(RE::hkbStateMachine, startStateID) == Off::kSMStartStateID);
		static_assert(offsetof(RE::hkbStateMachine, states) == Off::kSMStates);
		static_assert(sizeof(RE::hkbStateMachine::StateInfo) == 0x78);

		constexpr const char kStateName[] = "Bow_AttackState";
		constexpr const char kKeepEvent[] = "HeadTrackingOn";
		constexpr const char kDropEvent[] = "attackRelease";
		constexpr const char kSneakVar[] = "iIsInSneak";

		constexpr std::size_t kMaxNodes = 250000;
		constexpr std::int32_t kMaxArray = 8192;
		constexpr int kMaxScansPerGraphSet = 6;
		constexpr auto kRetryInterval = std::chrono::seconds(10);

		bool PlausiblePtr(std::uintptr_t p) noexcept
		{
			return p >= 0x10000 && p < 0x00007FFFFFFFFFFFull && (p & 0x7) == 0;
		}

		bool SafeRead(std::uintptr_t src, void* dst, std::size_t n) noexcept
		{
			if (src < 0x10000) return false;
			__try {
				std::memcpy(dst, reinterpret_cast<const void*>(src), n);
				return true;
			} __except (1) {
				return false;
			}
		}

		bool SafeWriteI32(std::uintptr_t dst, std::int32_t value) noexcept
		{
			if (!PlausiblePtr(dst & ~std::uintptr_t{ 7 }) || (dst & 0x3) != 0) return false;
			__try {
				*reinterpret_cast<volatile std::int32_t*>(dst) = value;
				return true;
			} __except (1) {
				return false;
			}
		}

		bool SafeWritePtr(std::uintptr_t dst, std::uintptr_t value) noexcept
		{
			if (!PlausiblePtr(dst) || (dst & 0x7) != 0) return false;
			__try {
				*reinterpret_cast<volatile std::uintptr_t*>(dst) = value;
				return true;
			} __except (1) {
				return false;
			}
		}

		bool SafeWriteI8(std::uintptr_t dst, std::int8_t value) noexcept
		{
			if (!PlausiblePtr(dst & ~std::uintptr_t{ 7 })) return false;
			__try {
				*reinterpret_cast<volatile std::int8_t*>(dst) = value;
				return true;
			} __except (1) {
				return false;
			}
		}

		bool SafeStrEquals(const char* s, const char* expected, std::size_t len) noexcept
		{
			if (reinterpret_cast<std::uintptr_t>(s) < 0x10000) return false;
			__try {
				for (std::size_t i = 0; i < len; ++i) {
					if (s[i] != expected[i]) return false;
				}
				return s[len] == '\0';
			} __except (1) {
				return false;
			}
		}

		void SafeCopyStr(const char* s, char* out, std::size_t cap) noexcept
		{
			out[0] = '\0';
			if (reinterpret_cast<std::uintptr_t>(s) < 0x10000 || cap == 0) return;
			__try {
				std::size_t i = 0;
				for (; i + 1 < cap && s[i]; ++i) out[i] = s[i];
				out[i] = '\0';
			} __except (1) {
				out[0] = '\0';
			}
		}

		template <class T>
		bool Read(std::uintptr_t addr, T& out) noexcept
		{
			return SafeRead(addr, &out, sizeof(T));
		}

		std::uintptr_t ReadPtr(std::uintptr_t addr) noexcept
		{
			std::uintptr_t p{};
			return (Read(addr, p) && PlausiblePtr(p)) ? p : 0;
		}

		std::uintptr_t VtableOf(std::uintptr_t obj) noexcept
		{
			return PlausiblePtr(obj) ? ReadPtr(obj) : 0;
		}

		const char* ReadHkString(std::uintptr_t fieldAddr) noexcept
		{
			std::uintptr_t p{};
			if (!Read(fieldAddr, p)) return nullptr;
			p &= ~std::uintptr_t{ 1 };
			return p >= 0x10000 ? reinterpret_cast<const char*>(p) : nullptr;
		}

		template <std::size_t N>
		bool HkStringEquals(std::uintptr_t fieldAddr, const char (&expected)[N]) noexcept
		{
			return SafeStrEquals(ReadHkString(fieldAddr), expected, N - 1);
		}

		bool IsSneakPowerHoldStateMachine(const char* name) noexcept
		{
			if (!name) return false;
			static constexpr std::string_view kNames[] = {
				"Weap_AttackPowerFwd_Behavior",
				"Weap_AttackPowerBwd_Behavior",
				"Weap_AttackPowerLft_Behavior",
				"Weap_AttackPowerRight_Behavior",
				"Weap_AttackPower_Behavior",
				"LeftHand_AttackPowerInPlaceBehavior",
				"Weap_AttackPowerLftFromLeft_Behavior",
				"Weap_AttackPowerRightFromLeft_Behavior",
			};
			for (const auto& k : kNames) {
				if (SafeStrEquals(name, k.data(), k.size())) return true;
			}
			return false;
		}

		struct RawArray
		{
			std::uintptr_t data{ 0 };
			std::int32_t size{ 0 };
			std::int32_t capacityAndFlags{ 0 };
		};
		static_assert(sizeof(RawArray) == 0x10);

		bool ReadArray(std::uintptr_t addr, RawArray& out) noexcept
		{
			if (!Read(addr, out)) return false;
			if (out.size < 0 || out.size > kMaxArray) return false;
			if (out.size > 0 && !PlausiblePtr(out.data)) return false;
			return true;
		}

		struct Vtables
		{
			std::uintptr_t graph{}, graphData{}, stringData{};
			std::uintptr_t stateMachine{}, stateInfo{}, eventPropertyArray{};
			std::uintptr_t modifierGen{}, manualSelector{}, blender{}, blenderChild{}, poseMatching{};
			std::uintptr_t bsStateTagging{}, bsCyclicBlend{}, bsBoneSwitch{}, bsBoneSwitchData{}, bsOffsetAnim{};
			std::uintptr_t behaviorRef{};
		};

		const Vtables& GetVtables()
		{
			static const Vtables vt = [] {
				Vtables v;
				v.graph = RE::VTABLE_hkbBehaviorGraph[0].address();
				v.graphData = RE::VTABLE_hkbBehaviorGraphData[0].address();
				v.stringData = RE::VTABLE_hkbBehaviorGraphStringData[0].address();
				v.stateMachine = RE::VTABLE_hkbStateMachine[0].address();
				v.stateInfo = RE::VTABLE_hkbStateMachine__StateInfo[0].address();
				v.eventPropertyArray = RE::VTABLE_hkbStateMachine__EventPropertyArray[0].address();
				v.modifierGen = RE::VTABLE_hkbModifierGenerator[0].address();
				v.manualSelector = RE::VTABLE_hkbManualSelectorGenerator[0].address();
				v.blender = RE::VTABLE_hkbBlenderGenerator[0].address();
				v.blenderChild = RE::VTABLE_hkbBlenderGeneratorChild[0].address();
				v.poseMatching = RE::VTABLE_hkbPoseMatchingGenerator[0].address();
				v.bsStateTagging = RE::VTABLE_BSiStateTaggingGenerator[0].address();
				v.bsCyclicBlend = RE::VTABLE_BSCyclicBlendTransitionGenerator[0].address();
				v.bsBoneSwitch = RE::VTABLE_BSBoneSwitchGenerator[0].address();
				v.bsBoneSwitchData = RE::VTABLE_BSBoneSwitchGeneratorBoneData[0].address();
				v.bsOffsetAnim = RE::VTABLE_BSOffsetAnimationGenerator[0].address();
				v.behaviorRef = RE::VTABLE_hkbBehaviorReferenceGenerator[0].address();
				return v;
			}();
			return vt;
		}

		struct Candidate
		{
			std::uintptr_t stateInfo{ 0 };
			std::uintptr_t ownerGraph{ 0 };
		};

		struct SneakAttackCandidate
		{
			std::uintptr_t node{ 0 };
			std::uintptr_t ownerGraph{ 0 };
			bool isStateMachine{ true };
			bool inCloneTree{ false };
		};

		class Walker
		{
		public:
			explicit Walker(const Vtables& a_vt) :
				vt(a_vt)
			{
				visited.reserve(65536);
				stack.reserve(1024);
			}

			void AddRootGraph(std::uintptr_t graph) { Push(graph, graph, false); }

			void Run()
			{
				while (!stack.empty()) {
					if (visited.size() > kMaxNodes) {
						budgetHit = true;
						return;
					}
					const auto [node, owner, clone] = stack.back();
					stack.pop_back();
					cur = clone;
					const auto v = VtableOf(node);
					if (!v) continue;

					if (v == vt.graph) {
						cur = false;
						PushPtrAt(node + Off::kGraphRootGenerator, node);
						cur = true;
						PushPtrAt(node + Off::kGraphRootGeneratorClone, node);
						cur = clone;
					} else if (v == vt.behaviorRef) {
						PushPtrAt(node + Off::kBehaviorRefBehavior, owner);
					} else if (v == vt.stateMachine) {
						VisitStateMachine(node, owner);
					} else if (v == vt.modifierGen) {
						PushPtrAt(node + Off::kModifierGenGenerator, owner);
					} else if (v == vt.manualSelector) {
						if (HkStringEquals(node + Off::kNodeName, "JLHA_LHInPlace_NotSneaking_MSG")) {
							const bool dup = std::ranges::any_of(sneakHoldFound, [&](const SneakAttackCandidate& c) { return c.node == node && c.inCloneTree == cur; });
							if (!dup) sneakHoldFound.push_back({ node, owner, false, cur });
						}
						PushPtrArray(node + Off::kManualSelGenerators, owner, 0, 0);
					} else if (v == vt.blender || v == vt.poseMatching) {
						PushPtrArray(node + Off::kBlenderChildren, owner, vt.blenderChild, Off::kBlenderChildGenerator);
					} else if (v == vt.bsStateTagging) {
						PushPtrAt(node + Off::kBSDefaultGenerator, owner);
					} else if (v == vt.bsCyclicBlend) {
						PushPtrAt(node + Off::kBSCyclicBlender, owner);
					} else if (v == vt.bsBoneSwitch) {
						PushPtrAt(node + Off::kBSDefaultGenerator, owner);
						PushPtrArray(node + Off::kBoneSwitchChildren, owner, vt.bsBoneSwitchData, Off::kBoneDataGenerator);
					} else if (v == vt.bsOffsetAnim) {
						PushPtrAt(node + Off::kBSDefaultGenerator, owner);
						PushPtrAt(node + Off::kOffsetAnimClipGenerator, owner);
					}

				}
			}

			std::vector<Candidate> found;
			std::vector<SneakAttackCandidate> sneakHoldFound;
			std::vector<SneakAttackCandidate> sneakLightFound;
			std::unordered_set<std::uintptr_t> visited;
			bool budgetHit{ false };

		private:
			void Push(std::uintptr_t p, std::uintptr_t owner, bool clone)
			{
				if (PlausiblePtr(p) && visited.insert(p ^ (clone ? 1ull : 0ull)).second) {
					stack.emplace_back(p, owner, clone);
				}
			}

			void Push(std::uintptr_t p, std::uintptr_t owner) { Push(p, owner, cur); }

			void PushPtrAt(std::uintptr_t addr, std::uintptr_t owner)
			{
				if (const auto p = ReadPtr(addr)) Push(p, owner);
			}

			void PushPtrArray(std::uintptr_t arrAddr, std::uintptr_t owner, std::uintptr_t a_elemVtable, std::size_t a_childOffset)
			{
				RawArray arr;
				if (!ReadArray(arrAddr, arr) || arr.size == 0) return;
				std::vector<std::uintptr_t> elems(static_cast<std::size_t>(arr.size));
				if (!SafeRead(arr.data, elems.data(), elems.size() * sizeof(std::uintptr_t))) return;
				for (const auto e : elems) {
					if (!a_elemVtable) {
						Push(e, owner);
					} else if (VtableOf(e) == a_elemVtable) {
						PushPtrAt(e + a_childOffset, owner);
					}
				}
			}

			void VisitStateMachine(std::uintptr_t sm, std::uintptr_t owner)
			{
				if (IsSneakPowerHoldStateMachine(ReadHkString(sm + Off::kNodeName))) {
					const bool dup = std::ranges::any_of(sneakHoldFound, [&](const SneakAttackCandidate& c) { return c.node == sm && c.inCloneTree == cur; });
					if (!dup) sneakHoldFound.push_back({ sm, owner, true, cur });
				}
				RawArray arr;
				if (!ReadArray(sm + Off::kSMStates, arr) || arr.size == 0) return;
				std::vector<std::uintptr_t> states(static_cast<std::size_t>(arr.size));
				if (!SafeRead(arr.data, states.data(), states.size() * sizeof(std::uintptr_t))) return;

				struct LightAttack { std::string_view machine, standing, crouched; };
				static constexpr LightAttack lights[] = {
					{ "AttackRight_H2H_Behavior", "DefaultH2H_AttackRight", "SneakH2H_AttackRightHand" },
					{ "AttackLeft_H2HBehavior", "DefaultH2H_AttackLeftHand", "SneakH2HAttackLeftHand" },
					{ "AttackRight_1HM_Behavior", "1HM_AttackRight_DefaultState", "1HM_AttackRight_SneakState" },
					{ "LeftHandAttack_Behavior", "DW_AttackRight", "1HM_SneakAttackRight" },
					{ "AttackRight_2HM_SwordBehavior", "Default2HM_AttackRight", "Sneak2HM_AttackRight" },
					{ "2HM_AttackRightType_Behavior", "2HM_AttackRightPerspectiveState_TEST", "Sneak_2HMAttackState" },
					{ "AttackRight_2HWBehavior", "DefaultAttackRight_2HW", "SneakAttackRight_2HW" },
				};
				const auto* name = ReadHkString(sm + Off::kNodeName);
				for (const auto& light : lights) {
					if (!SafeStrEquals(name, light.machine.data(), light.machine.size())) continue;
					auto matches = [&](std::int32_t id, std::string_view expected) {
						return std::ranges::any_of(states, [&](auto si) {
							std::int32_t actual{};
							return VtableOf(si) == vt.stateInfo && Read(si + Off::kSIStateId, actual) && actual == id &&
								SafeStrEquals(ReadHkString(si + Off::kSIName), expected.data(), expected.size());
						});
					};
					if (matches(0, light.standing) && matches(1, light.crouched)) sneakLightFound.push_back({ sm, owner, true, cur });
					break;
				}
				for (const auto si : states) {
					if (VtableOf(si) != vt.stateInfo) continue;
					if (HkStringEquals(si + Off::kSIName, kStateName)) {
						const bool dup = std::ranges::any_of(found, [si](const Candidate& c) { return c.stateInfo == si; });
						if (!dup) found.push_back({ si, owner });
					}
					PushPtrAt(si + Off::kSIGenerator, owner);
				}
			}

			const Vtables& vt;
			bool cur{ false };
			std::vector<std::tuple<std::uintptr_t, std::uintptr_t, bool>> stack;
		};

		struct NameTable
		{
			RawArray names;
			bool valid{ false };

			const char* Resolve(std::int32_t id) const noexcept
			{
				if (!valid || id < 0 || id >= names.size) return nullptr;
				return ReadHkString(names.data + static_cast<std::uintptr_t>(id) * sizeof(std::uintptr_t));
			}
		};

		NameTable GetEventNames(const Vtables& vt, std::uintptr_t graph)
		{
			NameTable t;
			if (VtableOf(graph) != vt.graph) return t;
			const auto data = ReadPtr(graph + Off::kGraphData);
			if (VtableOf(data) != vt.graphData) return t;
			const auto sd = ReadPtr(data + Off::kDataStringData);
			if (VtableOf(sd) != vt.stringData) return t;
			t.valid = ReadArray(sd + Off::kStringEventNames, t.names) && t.names.size > 0;
			return t;
		}

		NameTable GetVariableNames(const Vtables& vt, std::uintptr_t graph)
		{
			NameTable t;
			if (VtableOf(graph) != vt.graph) return t;
			const auto data = ReadPtr(graph + Off::kGraphData);
			if (VtableOf(data) != vt.graphData) return t;
			const auto sd = ReadPtr(data + Off::kDataStringData);
			if (VtableOf(sd) != vt.stringData) return t;
			t.valid = ReadArray(sd + Off::kStringVariableNames, t.names) && t.names.size > 0;
			return t;
		}

		template <std::size_t N>
		bool NameIs(const NameTable& t, std::int32_t id, const char (&expected)[N])
		{
			return SafeStrEquals(t.Resolve(id), expected, N - 1);
		}

		std::string GraphLabel(const RE::BShkbAnimationGraph* ag, std::uintptr_t ownerGraph)
		{
			char buf[96];
			SafeCopyStr(ReadHkString(ownerGraph + Off::kNodeName), buf, sizeof(buf));
			std::string label;
			if (ag && ag->projectName.c_str()) {
				label = ag->projectName.c_str();
				label += '/';
			}
			label += buf[0] ? buf : "?";
			return label;
		}

		enum class Verdict
		{
			kPatched,
			kAlreadyPatched,
			kMismatch
		};

		struct Outcome
		{
			Verdict verdict{ Verdict::kMismatch };
			std::string detail;
		};

		std::unordered_set<std::uintptr_t> g_patchedArrays;

		Outcome EvaluateAndPatch(const Vtables& vt, const Candidate& c, std::uintptr_t rootGraph)
		{
			if (VtableOf(c.stateInfo) != vt.stateInfo || !HkStringEquals(c.stateInfo + Off::kSIName, kStateName)) {
				return { Verdict::kMismatch, "state info changed during validation" };
			}
			std::int32_t stateId{ -1 };
			Read(c.stateInfo + Off::kSIStateId, stateId);

			const auto epa = ReadPtr(c.stateInfo + Off::kSIExitNotifyEvents);
			if (!epa) {
				return { Verdict::kMismatch, fmt::format("stateId {} has no exit notify events", stateId) };
			}
			if (VtableOf(epa) != vt.eventPropertyArray) {
				return { Verdict::kMismatch, fmt::format("stateId {} exit notify events object has an unexpected type", stateId) };
			}
			const auto arrAddr = epa + Off::kEPAEvents;
			RawArray arr;
			if (!ReadArray(arrAddr, arr)) {
				return { Verdict::kMismatch, fmt::format("stateId {} exit events array unreadable", stateId) };
			}

			const NameTable local = GetEventNames(vt, c.ownerGraph);
			const NameTable root = GetEventNames(vt, rootGraph);
			if (!local.valid && !root.valid) {
				return { Verdict::kMismatch, "no event name table found" };
			}

			std::int32_t ids[2]{ -1, -1 };
			const auto n = std::min<std::int32_t>(arr.size, 2);
			for (std::int32_t i = 0; i < n; ++i) {
				if (!Read(arr.data + static_cast<std::uintptr_t>(i) * Off::kEventPropertySize, ids[i])) {
					return { Verdict::kMismatch, fmt::format("stateId {} exit event {} unreadable", stateId, i) };
				}
			}

			if (arr.size == 1) {
				const bool keepOnly = NameIs(local, ids[0], kKeepEvent) || NameIs(root, ids[0], kKeepEvent);
				if (keepOnly) {
					return { Verdict::kAlreadyPatched,
						g_patchedArrays.contains(arrAddr) ? "already patched" : "exit events already [HeadTrackingOn] only" };
				}
			}
			if (arr.size != 2) {
				return { Verdict::kMismatch, fmt::format("stateId {} has {} exit events (expected 2)", stateId, arr.size) };
			}

			const char* table = nullptr;
			if (NameIs(local, ids[0], kKeepEvent) && NameIs(local, ids[1], kDropEvent)) {
				table = "behaviour";
			} else if (NameIs(root, ids[0], kKeepEvent) && NameIs(root, ids[1], kDropEvent)) {
				table = "root";
			}
			if (!table) {
				return { Verdict::kMismatch,
					fmt::format("stateId {} exit event ids ({}, {}) are not [HeadTrackingOn, attackRelease] in the behaviour or root event table",
						stateId, ids[0], ids[1]) };
			}
			if ((arr.capacityAndFlags & 0x3FFFFFFF) < 2) {
				return { Verdict::kMismatch, fmt::format("stateId {} exit events capacity is inconsistent", stateId) };
			}

			std::int32_t sizeNow{ -1 };
			if (!Read(arrAddr + 0x8, sizeNow) || sizeNow != 2) {
				return { Verdict::kMismatch, "exit events changed during validation" };
			}
			if (!SafeWriteI32(arrAddr + 0x8, 1)) {
				return { Verdict::kMismatch, "write failed" };
			}
			g_patchedArrays.insert(arrAddr);
			return { Verdict::kPatched,
				fmt::format("stateId {}, event ids {}/{} via {} table", stateId, ids[0], ids[1], table) };
		}

		Verdict PatchSneakAttackNode(const Vtables& vt, const SneakAttackCandidate& c, std::uintptr_t rootGraph, bool light)
		{
			const auto vbs = ReadPtr(c.node + Off::kBindableVBS);
			if (!vbs || !VtableOf(vbs)) return Verdict::kMismatch;
			const auto arrAddr = vbs + Off::kVBSBindings;
			RawArray arr;
			if (!ReadArray(arrAddr, arr)) return Verdict::kMismatch;
			if (arr.size == 0) {
				if (c.isStateMachine) SafeWriteI32(c.node + Off::kSMStartStateID, 0);
				return Verdict::kAlreadyPatched;
			}
			if (arr.size != 1 || !PlausiblePtr(arr.data) || (arr.capacityAndFlags & 0x3FFFFFFF) < 1) return Verdict::kMismatch;
			if (light && !HkStringEquals(arr.data, "startStateId")) return Verdict::kMismatch;
			std::int32_t varIdx{ -1 };
			if (!Read(arr.data + Off::kBindingVarIdx, varIdx)) return Verdict::kMismatch;
			const NameTable local = GetVariableNames(vt, c.ownerGraph);
			const NameTable root = GetVariableNames(vt, rootGraph);
			if (!NameIs(local, varIdx, kSneakVar) && !NameIs(root, varIdx, kSneakVar)) return Verdict::kMismatch;
			if (!SafeWriteI32(arrAddr + 0x8, 0)) return Verdict::kMismatch;
			if (c.isStateMachine) SafeWriteI32(c.node + Off::kSMStartStateID, 0);
			return Verdict::kPatched;
		}

		std::mutex g_sneakCloneMutex;
		std::unordered_map<std::uintptr_t, std::uintptr_t> g_sneakCloneVbs;

		bool IsSharedNode(const std::vector<SneakAttackCandidate>& all, std::uintptr_t node)
		{
			return std::ranges::any_of(all, [node](const SneakAttackCandidate& c) { return !c.inCloneTree && c.node == node; });
		}

		Verdict PatchSneakAttackClone(const Vtables& vt, const SneakAttackCandidate& c, std::uintptr_t rootGraph, bool light)
		{
			constexpr std::size_t kMSGSelected = 0x58;
			const auto vbs = ReadPtr(c.node + Off::kBindableVBS);
			auto writeMember = [&] {
				return c.isStateMachine ? SafeWriteI32(c.node + Off::kSMStartStateID, 0) : SafeWriteI8(c.node + kMSGSelected, 0);
			};
			if (!vbs) {
				std::lock_guard lk(g_sneakCloneMutex);
				if (!g_sneakCloneVbs.contains(c.node)) return Verdict::kMismatch;
				writeMember();
				return Verdict::kAlreadyPatched;
			}
			if (!VtableOf(vbs)) return Verdict::kMismatch;
			RawArray arr;
			if (!ReadArray(vbs + Off::kVBSBindings, arr)) return Verdict::kMismatch;
			if (arr.size != 1 || !PlausiblePtr(arr.data)) return Verdict::kMismatch;
			if (light && !HkStringEquals(arr.data, "startStateId")) return Verdict::kMismatch;
			std::int32_t varIdx{ -1 };
			if (!Read(arr.data + Off::kBindingVarIdx, varIdx)) return Verdict::kMismatch;
			const NameTable local = GetVariableNames(vt, c.ownerGraph);
			const NameTable root = GetVariableNames(vt, rootGraph);
			if (!NameIs(local, varIdx, kSneakVar) && !NameIs(root, varIdx, kSneakVar)) return Verdict::kMismatch;
			if (!writeMember() || !SafeWritePtr(c.node + Off::kBindableVBS, 0)) return Verdict::kMismatch;
			std::lock_guard lk(g_sneakCloneMutex);
			g_sneakCloneVbs[c.node] = vbs;
			return Verdict::kPatched;
		}

		std::mutex g_sneakArmMutex;
		std::unordered_set<std::uintptr_t> g_sneakArmed;
		std::unordered_set<std::uintptr_t> g_sneakTemplates;
		std::unordered_map<std::string, std::int32_t> g_sneakArmedNames;
		using FnNodeActivate = void (*)(void*, const RE::hkbContext&);
		FnNodeActivate g_origSMActivate{ nullptr };
		FnNodeActivate g_origMSGActivate{ nullptr };
		std::atomic_int g_sneakActivatePatched{ 0 };

		bool ContextIsPlayer(const RE::hkbContext& ctx)
		{
			if (!ctx.character) return false;
			auto* graph = reinterpret_cast<RE::BShkbAnimationGraph*>(
				reinterpret_cast<std::uintptr_t>(ctx.character) - offsetof(RE::BShkbAnimationGraph, characterInstance));
			static const auto graphVtable = RE::VTABLE_BShkbAnimationGraph[0].address();
			std::uintptr_t vtable{};
			std::memcpy(&vtable, graph, sizeof(vtable));
			if (vtable != graphVtable) return false;
			auto* holder = graph->holder;
			return holder && holder == RE::PlayerCharacter::GetSingleton();
		}

		void PatchOnActivate(std::uintptr_t node, const RE::hkbContext& ctx, bool isStateMachine)
		{
			if (!GetConfig().enabled || !GetConfig().sneakAttackMove) return;
			const auto vbs = ReadPtr(node + Off::kBindableVBS);
			if (!vbs) return;
			{
				std::lock_guard lk(g_sneakArmMutex);
				if (g_sneakArmed.empty() || g_sneakTemplates.contains(node)) return;
			}
			if (!ContextIsPlayer(ctx)) return;
			bool armed = false;
			{
				std::lock_guard lk(g_sneakArmMutex);
				armed = g_sneakArmed.contains(vbs);
				if (!armed) {
					const char* nm = ReadHkString(node + Off::kNodeName);
					const auto it = nm ? g_sneakArmedNames.find(nm) : g_sneakArmedNames.end();
					RawArray arr;
					std::int32_t varIdx{ -1 };
					armed = it != g_sneakArmedNames.end() && VtableOf(vbs) && ReadArray(vbs + Off::kVBSBindings, arr) && arr.size == 1 &&
						PlausiblePtr(arr.data) && Read(arr.data + Off::kBindingVarIdx, varIdx) && varIdx == it->second;
				}
			}
			if (!armed) return;
			constexpr std::size_t kMSGSelected = 0x58;
			const bool ok = isStateMachine ? SafeWriteI32(node + Off::kSMStartStateID, 0) : SafeWriteI8(node + kMSGSelected, 0);
			if (!ok || !SafeWritePtr(node + Off::kBindableVBS, 0)) return;
			{
				std::lock_guard lk(g_sneakCloneMutex);
				g_sneakCloneVbs[node] = vbs;
			}
			const int n = g_sneakActivatePatched.fetch_add(1) + 1;
			if (GetConfig().logDiagnostics && n <= 40) {
				logger::info("Sneak attack patch (player only): the player's copy of {} patched at its activation ({} so far)",
					ReadHkString(node + Off::kNodeName) ? ReadHkString(node + Off::kNodeName) : "?", n);
			}
		}

		bool ReturnSwing(RE::hkbStateMachine& sm, const RE::hkbContext& ctx)
		{
			if (!PoseEngine::heavyReturnGraph || !ctx.character ||
				ctx.character != &(static_cast<const RE::BShkbAnimationGraph*>(PoseEngine::heavyReturnGraph)->characterInstance) ||
				!sm.name.c_str() || std::strcmp(sm.name.c_str(), "1HM_AttackBehavior") != 0 || !ContextIsPlayer(ctx)) return false;

			using Clone = RE::hkbNode::CloneState;
			if (GetConfig().logDiagnostics)
				logger::info("Two-handed chain: activation copy={} start={} override={}", sm.cloneState.underlying(), sm.startStateID, sm.nextStartStateIndexOverride);
			if (sm.cloneState.get() != Clone::kClone || sm.startStateMode.get() != RE::hkbStateMachine::StartStateMode::kDefault ||
				sm.startStateID != 0 || sm.nextStartStateIndexOverride > 0 || sm.states.size() < 2) return false;
			auto matches = [&](int index, std::string_view name) {
				const auto si = reinterpret_cast<std::uintptr_t>(sm.states[index]);
				std::int32_t id{};
				return si && VtableOf(si) == GetVtables().stateInfo && Read(si + Off::kSIStateId, id) && id == index &&
					SafeStrEquals(ReadHkString(si + Off::kSIName), name.data(), name.size());
			};
			return matches(0, "AttackRight_State") && matches(1, "AttackLeft_State");
		}

		void HookedSMActivate(void* node, const RE::hkbContext& ctx)
		{
			PatchOnActivate(reinterpret_cast<std::uintptr_t>(node), ctx, true);
			auto* sm = static_cast<RE::hkbStateMachine*>(node);
			const bool back = sm && ReturnSwing(*sm, ctx);
			if (back) {
				PoseEngine::heavyReturnGraph = nullptr;
				sm->startStateID = 1;
				if (sm->nextStartStateIndexOverride == 0) sm->nextStartStateIndexOverride = 1;
			}
			HavokCtxCall::Call(reinterpret_cast<HavokCtxCall::ClipFn>(g_origSMActivate), static_cast<RE::hkbClipGenerator*>(node), ctx);
			if (back) {
				sm->startStateID = 0;
				if (sm->nextStartStateIndexOverride == 1) sm->nextStartStateIndexOverride = -1;
				if (GetConfig().logDiagnostics)
					logger::info("Two-handed chain: resumed opposite swing, state={}", sm->currentStateID);
			}
		}

		void HookedMSGActivate(void* node, const RE::hkbContext& ctx)
		{
			PatchOnActivate(reinterpret_cast<std::uintptr_t>(node), ctx, false);
			HavokCtxCall::Call(reinterpret_cast<HavokCtxCall::ClipFn>(g_origMSGActivate), static_cast<RE::hkbClipGenerator*>(node), ctx);
		}

		void InstallSneakActivateHooks()
		{
			static bool s_done = false;
			if (s_done) return;
			s_done = true;
			REL::Relocation<std::uintptr_t> sm{ RE::VTABLE_hkbStateMachine[0] };
			REL::Relocation<std::uintptr_t> msg{ RE::VTABLE_hkbManualSelectorGenerator[0] };
			g_origSMActivate = reinterpret_cast<FnNodeActivate>(sm.write_vfunc(0x04, &HookedSMActivate));
			g_origMSGActivate = reinterpret_cast<FnNodeActivate>(msg.write_vfunc(0x04, &HookedMSGActivate));
			logger::info("Sneak attack patch: Activate hooks on hkbStateMachine / hkbManualSelectorGenerator installed (player-only copies)");
		}

		bool ArmSneakTemplate(const Vtables& vt, const SneakAttackCandidate& c, std::uintptr_t rootGraph, bool light)
		{
			const auto vbs = ReadPtr(c.node + Off::kBindableVBS);
			if (!vbs || !VtableOf(vbs)) return false;
			RawArray arr;
			if (!ReadArray(vbs + Off::kVBSBindings, arr) || arr.size != 1 || !PlausiblePtr(arr.data)) return false;
			if (light && !HkStringEquals(arr.data, "startStateId")) return false;
			std::int32_t varIdx{ -1 };
			if (!Read(arr.data + Off::kBindingVarIdx, varIdx)) return false;
			const NameTable local = GetVariableNames(vt, c.ownerGraph);
			const NameTable root = GetVariableNames(vt, rootGraph);
			if (!NameIs(local, varIdx, kSneakVar) && !NameIs(root, varIdx, kSneakVar)) return false;
			std::lock_guard lk(g_sneakArmMutex);
			g_sneakArmed.insert(vbs);
			g_sneakTemplates.insert(c.node);
			if (const char* nm = ReadHkString(c.node + Off::kNodeName)) g_sneakArmedNames[nm] = varIdx;
			return true;
		}

		void RestoreSneakClones()
		{
			std::lock_guard lk(g_sneakCloneMutex);
			g_sneakCloneVbs.clear();
		}

		using GraphSet = std::array<std::uintptr_t, 4>;

		struct DriverState
		{
			GraphSet graphs{};
			bool done{ false };
			int scans{ 0 };
			std::chrono::steady_clock::time_point nextScan{};
		};
		DriverState g_state;
		int g_notInstalledLogs = 0;

		void LogNotInstalled(const std::string& reason)
		{
			if (g_notInstalledLogs < 12) {
				++g_notInstalledLogs;
				logger::info("Bow release-on-jump patch NOT installed ({})", reason);
			}
		}
	}

	void Update()
	{
		if constexpr (!kEnabled) {
			return;
		}
		const auto& cfg = GetConfig();
		if (!cfg.enabled) return;

		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (!pc) return;
		if (cfg.smoothTransitions && !REL::Module::IsVR()) InstallSneakActivateHooks();
		RE::BSAnimationGraphManagerPtr manager;
		if (!pc->GetAnimationGraphManager(manager) || !manager) return;

		std::vector<RE::BShkbAnimationGraph*> animGraphs;
		GraphSet set{};
		std::size_t n = 0;
		for (const auto& g : manager->graphs) {
			if (!g || n >= set.size()) continue;
			auto* root = g->characterInstance.behaviorGraph.get();
			if (!root) continue;
			set[n++] = reinterpret_cast<std::uintptr_t>(root);
			animGraphs.push_back(g.get());
		}
		if (n == 0) return;

		const auto now = std::chrono::steady_clock::now();
		if (set != g_state.graphs) {
			g_state = DriverState{};
			g_state.graphs = set;
			g_state.nextScan = now;
		}
		if (g_state.done || now < g_state.nextScan) return;
		++g_state.scans;
		g_state.nextScan = now + kRetryInterval;

		const auto& vt = GetVtables();
		const auto t0 = std::chrono::steady_clock::now();

		bool anyInstalled = false;
		bool anyCandidate = false;
		std::size_t walked = 0;
		bool budgetHit = false;
		std::string mismatch;

		for (auto* ag : animGraphs) {
			const auto rootGraph = reinterpret_cast<std::uintptr_t>(ag->characterInstance.behaviorGraph.get());
			if (VtableOf(rootGraph) != vt.graph) {
				mismatch = "player root behaviour graph has an unexpected type";
				continue;
			}
			Walker w(vt);
			w.AddRootGraph(rootGraph);
			w.Run();
			walked += w.visited.size();
			budgetHit = budgetHit || w.budgetHit;

			if (!cfg.sneakAttackMove) RestoreSneakClones();
			if (cfg.sneakAttackMove && !w.sneakHoldFound.empty()) {
				int sPatched = 0, sAlready = 0, sShared = 0;

				const auto* projH = ag->projectName.c_str();
				const bool playerOnlyProject = projH && _stricmp(projH, "FirstPerson") == 0;
				for (const auto& sc : w.sneakHoldFound) {
					if (playerOnlyProject) {
						if (sc.inCloneTree) continue;
						const auto v = PatchSneakAttackNode(vt, sc, rootGraph, false);
						if (v == Verdict::kPatched) ++sPatched;
						else if (v == Verdict::kAlreadyPatched) ++sAlready;
						continue;
					}
					if (sc.inCloneTree) continue;
					if (ArmSneakTemplate(vt, sc, rootGraph, false)) ++sShared;
				}
				if (sPatched > 0 || sShared > 0 || cfg.logDiagnostics) {
					logger::info("Sneak power hold patch (player only): {} first-person node(s) patched ({} already), {} third-person binding set(s) armed, on {}",
						sPatched, sAlready, sShared, GraphLabel(ag, rootGraph));
				}
				if (sShared > 0) InstallSneakActivateHooks();
			}

			const auto* project = ag->projectName.c_str();
			if (cfg.sneakAttackMove && project && (_stricmp(project, "DefaultMale") == 0 || _stricmp(project, "DefaultFemale") == 0)) {
				int patched = 0, already = 0, shared = 0;
				for (const auto& sc : w.sneakLightFound) {
					if (sc.inCloneTree) continue;
					if (ArmSneakTemplate(vt, sc, rootGraph, true)) ++shared;
				}
				if (shared > 0) InstallSneakActivateHooks();
				if (shared || cfg.logDiagnostics)
					logger::info("Sneak light timing (player only): {} binding set(s) armed for the player's copies ({} patched so far), {} candidates on {}",
						shared, g_sneakActivatePatched.load(), w.sneakLightFound.size(), project);
			}

			for (const auto& c : w.found) {
				anyCandidate = true;
				anyInstalled = true;
				if (cfg.logDiagnostics) {
					logger::info("Bow release-on-jump: Bow_AttackState found on {}, left unchanged (edit retired 1.2.5)", GraphLabel(ag, c.ownerGraph));
				}
				continue;
				const auto label = GraphLabel(ag, c.ownerGraph);
				const auto out = EvaluateAndPatch(vt, c, rootGraph);
				switch (out.verdict) {
				case Verdict::kPatched:
					anyInstalled = true;
					logger::info("Bow release-on-jump patch: installed on {} (Bow_AttackState exit events 2 -> 1; {})", label, out.detail);
					break;
				case Verdict::kAlreadyPatched:
					anyInstalled = true;
					if (cfg.logDiagnostics) {
						logger::info("Bow release-on-jump patch: {} on {} (graph reloaded)", out.detail, label);
					}
					break;
				case Verdict::kMismatch:
					mismatch = fmt::format("{}: {}", label, out.detail);
					break;
				}
			}
		}

		if (cfg.logDiagnostics) {
			const auto us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
			logger::info("Bow release-on-jump patch: scan {} walked {} graph objects in {} us", g_state.scans, walked, us);
		}

		if (anyInstalled) {
			g_state.done = true;
			if (!mismatch.empty()) {
				LogNotInstalled(fmt::format("another Bow_AttackState left unchanged - {}", mismatch));
			}
			return;
		}
		if (anyCandidate) {
			g_state.done = true;
			LogNotInstalled(mismatch.empty() ? "Bow_AttackState did not validate" : mismatch);
			return;
		}
		if (g_state.scans == 1 || g_state.scans >= kMaxScansPerGraphSet) {
			std::string reason = !mismatch.empty() ? mismatch :
			                     budgetHit         ? fmt::format("walk stopped at the {}-object budget before Bow_AttackState", kMaxNodes) :
			                                         fmt::format("Bow_AttackState not found in the player's graph ({} objects walked)", walked);
			if (g_state.scans >= kMaxScansPerGraphSet) {
				reason += "; giving up until the graph changes";
				g_state.done = true;
			} else {
				reason += "; retrying";
			}
			LogNotInstalled(reason);
		}
	}
}
