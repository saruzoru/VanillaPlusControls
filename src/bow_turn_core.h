// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

std::atomic<std::int64_t> g_bowClock{ std::chrono::steady_clock::duration(std::chrono::hours(1)).count() };

std::chrono::steady_clock::time_point BowNow()
{
	return std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(g_bowClock.load(std::memory_order_relaxed)));
}

struct BowTurn
{
	std::vector<RE::hkQsTransform> shown, before;
	std::vector<RE::hkQsTransform> from;
	std::vector<ArmMath::V3> glide;
	std::vector<ArmMath::Q4> leg;
	std::chrono::steady_clock::time_point last{}, at{}, downAt{}, runAt{}, sprintAt{};
	float frame{ 0.0f };
	float hips{ 0.40f }, chest{ 0.45f }, hands{ 0.30f };
	float left{ 1.0f };
	bool on{ false }, aim{ false }, toAim{ false }, air{ false }, legs{ false };
	bool straight{ false };
	bool draws{ false };
	float under[2]{};
	std::string text;
	float peak[3]{}, was[3]{};
};
BowTurn g_bowTurn;

bool BowTurnRuns()
{
	return g_bowTurn.on;
}

bool BowTurnTakesDraw()
{
	return g_bowTurn.on || !g_bowTurn.aim;
}

bool BowTurnLately()
{
	return g_bowTurn.aim || BowNow() - g_bowTurn.at < std::chrono::seconds(3);
}

struct BowHold
{
	float at[2]{}, speed[2]{};
	float share{ 0.0f };
	std::chrono::steady_clock::time_point last{};
	bool on{ false };
};
BowHold g_bowHold;

void ApplyBowHold(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
{
	using namespace ArmMath;
	constexpr float kGoal[2]{ -47.0f * kPi / 180.0f, -84.0f * kPi / 180.0f }, kRate = 14.0f;
	auto& h = g_bowHold;
	const auto now = BowNow();
	const float since = std::chrono::duration<float>(now - h.last).count(), dt = std::clamp(since, 0.0f, 0.05f);
	h.last = now;
	const std::int16_t bone[2]{ masks.comIdx, masks.spineIdx[2] };
	SkeletonInfo sk{};
	Xf is[2]{}, rest[2]{};
	const auto yaws = [&](const RE::hkQsTransform* from, float (&out)[2]) {
		for (int i = 0; i < 2; ++i) {
			if (!ModelTransform(from, numBones, sk.parents, bone[i], is[i]) || !ModelTransform(sk.refPose, numBones, sk.parents, bone[i], rest[i])) return false;
			out[i] = WrapPi(VerticalTwist(is[i].q, rest[i].q));
		}
		return true;
	};
	float a[2]{};
	const bool layer = req.isInAir && !req.landHold;
	const bool want = (layer || (h.on && h.share > 0.0f)) && BowAimShown(req, masks) && !req.bowOver && !req.dodgeActive && !req.poseBusy && !req.isSwimming &&
		bone[0] > 0 && bone[1] > 0 && bone[0] < numBones && bone[1] < numBones && GetSkeletonInfo(ctx, numBones, sk) && sk.parents && sk.refPose && sk.numRef >= numBones && yaws(pose, a);
	if (!want) {
		h.on = false;
		return;
	}
	if (!h.on || since > 0.2f) {
		if (g_bowTurn.on && g_bowTurn.toAim && now - g_bowTurn.last < std::chrono::milliseconds(200)) std::copy(std::begin(g_bowTurn.under), std::end(g_bowTurn.under), h.at);
		else if (!g_bowTurn.aim || now - g_bowTurn.last > std::chrono::milliseconds(200) || std::ssize(g_bowTurn.shown) != numBones || !yaws(g_bowTurn.shown.data(), h.at)) std::copy(std::begin(kGoal), std::end(kGoal), h.at);
		h.speed[0] = h.speed[1] = 0.0f;
		h.share = 1.0f;
		h.on = true;
	}
	h.share = std::clamp(h.share + (layer ? dt / 0.1f : -dt / 0.2f), 0.0f, 1.0f);
	for (int i = 0; i < 2; ++i) {
		const float x = WrapPi(h.at[i] - kGoal[i]), j = (h.speed[i] + kRate * x) * dt, e = std::exp(-kRate * dt);
		h.at[i] = kGoal[i] + (x + j) * e;
		h.speed[i] = (h.speed[i] - kRate * j) * e;
	}
	const float w = Smooth01(h.share), hips = WrapPi(h.at[0] - a[0]) * w;
	TurnSpine0(pose, numBones, sk, bone[0], hips);
	const float chest = WrapPi(h.at[1] - a[1]) * w - hips;
	for (const auto b : masks.spineIdx) TurnSpine0(pose, numBones, sk, b, chest / 3.0f);
}

float BowLayerTwist(const ActorPoseRequest& req)
{
	return 55.0f * ArmMath::kPi / 180.0f * std::clamp(req.jumpUpperBlend, 0.0f, 1.0f);
}

bool BowStraight()
{
	return g_bowTurn.straight;
}

void ApplyBowAir(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
{
	auto& u = g_bowTurn;
	const bool shown = u.aim && BowNow() - u.last < std::chrono::milliseconds(200);
	if (!GetConfig().bowLandingTurn || !req.isInAir || req.landHold || req.rightHandType != 7 || (BowAimShown(req, masks) && !req.bowOver)) u.straight = false;
	else if (shown || req.bowOver) u.straight = true;
	const std::int16_t com = masks.comIdx;
	SkeletonInfo sk{};
	if (u.straight && com > 0 && com < numBones && GetSkeletonInfo(ctx, numBones, sk) && sk.parents) TurnSpine0(pose, numBones, sk, com, BowLayerTwist(req));
}

bool PlayBowTurn(const RE::hkbContext& ctx, const BoneMaskCache& masks, float t, bool ground, RE::hkQsTransform* pose, std::int32_t numBones)
{
	using namespace ArmMath;
	auto& u = g_bowTurn;
	SkeletonInfo sk{};
	if (std::ssize(u.from) != numBones || !GetSkeletonInfo(ctx, numBones, sk) || !sk.parents || !sk.refPose || sk.numRef < numBones) return false;
	enum { Com, Pel, LTh, RTh, S0, S1, S2, Neck, Head, LFore, LHand, RFore, RHand, N };
	const std::int16_t bone[N]{ masks.comIdx, masks.pelvisIdx, masks.lThighIdx, masks.rThighIdx, masks.spineIdx[0], masks.spineIdx[1], masks.spineIdx[2],
		masks.neckIdx, masks.headIdx, masks.arm.lForearm, masks.arm.lHand, masks.rForearmIdx, masks.rHandIdx };
	const std::int16_t upper[2]{ masks.arm.lUpperArm, masks.rUpperArmIdx };
	for (const auto b : bone) if (b <= 0 || b >= numBones) return false;
	for (const auto b : upper) if (b <= 0 || b >= numBones) return false;

	thread_local std::vector<RE::hkQsTransform> tl_from;
	tl_from = u.from;
	const float roll = 0.08f * (1.0f - std::exp(-t / 0.08f));
	for (std::int32_t i = 1; i < numBones && i < std::ssize(u.glide); ++i) {
		const float l = Len(u.glide[i]);
		if (l > 0.01f && IsValidPoseTransform(tl_from[i])) StoreQ(tl_from[i].rotation, Norm(Mul(AxisAngle(Scale(u.glide[i], 1.0f / l), l * roll), LoadQ(tl_from[i].rotation))));
	}
	Xf a[N]{}, b[N]{}, rest[N]{};
	for (int i = 0; i < N; ++i) {
		if (!ModelTransform(tl_from.data(), numBones, sk.parents, bone[i], a[i]) || !ModelTransform(pose, numBones, sk.parents, bone[i], b[i]) ||
			!ModelTransform(sk.refPose, numBones, sk.parents, bone[i], rest[i])) return false;
	}
	const auto share = [&](float over) { return 1.0f - (1.0f - Smooth01(t / over)) * u.left; };
	const float wh = share(u.hips), wc = share(u.chest), wf = share(u.hands);
	const auto set = [&](int i, const Q4& q) { SetModelTurn(pose, numBones, sk, bone[i], q); };
	set(Com, Slerp(a[Com].q, b[Com].q, wh));
	if (u.draws) {
		const float w = share(0.20f);
		pose[bone[Pel]].rotation = SlerpQuat(tl_from[bone[Pel]].rotation, pose[bone[Pel]].rotation, w);
		set(LTh, Slerp(a[LTh].q, b[LTh].q, w));
		set(RTh, Slerp(a[RTh].q, b[RTh].q, w));
		for (std::int32_t i = 1; w < 1.0f && i < numBones && i < std::ssize(masks.lowerBody); ++i) {
			if (!masks.lowerBody[i] || i == bone[Com] || i == bone[Pel] || i == bone[LTh] || i == bone[RTh] || !IsValidPoseTransform(pose[i]) || !IsValidPoseTransform(tl_from[i])) continue;
			pose[i].rotation = SlerpQuat(tl_from[i].rotation, pose[i].rotation, w);
		}
	} else if (ground) {
		const float off = (1.0f - Smooth01(t / 0.25f)) * u.left;
		const bool legs = u.legs && off > 0.0f && std::ssize(u.leg) == numBones;
		set(LTh, legs ? Norm(Mul(Slerp(Q4{}, u.leg[bone[LTh]], off), b[LTh].q)) : b[LTh].q);
		set(RTh, legs ? Norm(Mul(Slerp(Q4{}, u.leg[bone[RTh]], off), b[RTh].q)) : b[RTh].q);
		for (std::int32_t i = 1; legs && i < numBones && i < std::ssize(masks.lowerBody); ++i) {
			if (!masks.lowerBody[i] || i == bone[Com] || i == bone[Pel] || i == bone[LTh] || i == bone[RTh] || !IsValidPoseTransform(pose[i])) continue;
			StoreQ(pose[i].rotation, Norm(Mul(Slerp(Q4{}, u.leg[i], off), LoadQ(pose[i].rotation))));
		}
	}
	Xf hips{};
	if (!ModelTransform(pose, numBones, sk.parents, bone[Pel], hips)) return false;
	const Q4 chest = Slerp(a[S2].q, b[S2].q, wc);
	const Q4 low = Norm(Mul(hips.q, Conj(rest[Pel].q))), high = Norm(Mul(chest, Conj(rest[S2].q)));
	const float even = std::sin(kPi * std::clamp(wc, 0.0f, 1.0f));
	set(S0, Slerp(Slerp(a[S0].q, b[S0].q, wc), Mul(Slerp(low, high, 1.0f / 3.0f), rest[S0].q), even));
	set(S1, Slerp(Slerp(a[S1].q, b[S1].q, wc), Mul(Slerp(low, high, 2.0f / 3.0f), rest[S1].q), even));
	set(S2, chest);
	for (std::int32_t i = 1; i < numBones && i < std::ssize(masks.armsOnly); ++i) {
		if (!masks.armsOnly[i] || !IsValidPoseTransform(pose[i]) || !IsValidPoseTransform(tl_from[i])) continue;
		const float w = masks.leftHandGrip[i] || masks.rightHandGrip[i] ? wf : wc;
		pose[i].rotation = SlerpQuat(tl_from[i].rotation, pose[i].rotation, w);
		for (int k = 0; k < 3; ++k) pose[i].translation.quad.m128_f32[k] = std::lerp(tl_from[i].translation.quad.m128_f32[k], pose[i].translation.quad.m128_f32[k], w);
	}

	Xf com{};
	if (!ModelTransform(pose, numBones, sk.parents, bone[Com], com)) return false;
	const auto way = [&](int i) {
		return Add(com.t, Rot(com.q, Add(Scale(Rot(Conj(a[Com].q), Sub(a[i].t, a[Com].t)), 1.0f - wc), Scale(Rot(Conj(b[Com].q), Sub(b[i].t, b[Com].t)), wc))));
	};
	for (int q = 0; q < 2; ++q) {
		const int fore = q ? RFore : LFore, hand = q ? RHand : LHand;
		Xf shoulder{};
		if (!ModelTransform(pose, numBones, sk.parents, upper[q], shoulder)) return false;
		Xf elbow{}, now{};
		if (!ModelTransform(pose, numBones, sk.parents, bone[fore], elbow) || !ModelTransform(pose, numBones, sk.parents, bone[hand], now)) return false;
		const V3 goal = Add(now.t, Scale(Sub(way(hand), now.t), even)), side = Add(elbow.t, Scale(Sub(way(fore), elbow.t), even));
		SolveTwoBone(pose, numBones, sk, upper[q], bone[fore], bone[hand], goal, Sub(side, shoulder.t), Slerp(a[hand].q, b[hand].q, wc), 0.002f);
	}
	set(Neck, Slerp(a[Neck].q, b[Neck].q, wc));
	set(Head, Slerp(a[Head].q, b[Head].q, wc));
	return true;
}

void ApplyBowTurn(const RE::hkbContext& ctx, const ActorPoseRequest& req, const BoneMaskCache& masks, RE::hkQsTransform* pose, std::int32_t numBones)
{
	using namespace ArmMath;
	auto& u = g_bowTurn;
	const auto now = BowNow();
	const float since = std::chrono::duration<float>(now - u.last).count();
	const bool fresh = since < 0.2f && std::ssize(u.shown) == numBones;
	const float dt = std::clamp(since, 0.0f, 0.1f);
	u.last = now;
	const auto& cfg = GetConfig();
	constexpr float kDeg = kPi / 180.0f;
	const auto keep = [&] {
		std::swap(u.before, u.shown);
		u.shown.assign(pose, pose + numBones);
		u.frame = dt;
	};
	if (!cfg.enabled || !cfg.bowLandingTurn || req.poseBusy || req.isMounted || req.isSwimming || !req.playableRace || !fresh) {
		u.on = u.aim = u.straight = false;
		keep();
		return;
	}
	const bool bow = req.rightHandType == 7;
	const bool lowers = bow && BowLowerPlaying();
	const bool aim = BowAimShown(req, masks) && !req.bowOver && !DualMounted::IsBowSprintCarry();
	const bool ground = !req.isInAir || req.landHold;
	if (!ground) u.downAt = now;
	const bool landing = !ground || req.inJumpState || now - u.downAt < std::chrono::milliseconds(1200);
	if (DualMounted::IsBowSprintCarry() || req.bowOver) u.runAt = now;
	const bool ran = now - u.runAt < std::chrono::milliseconds(600);
	const bool bowSprint = DualMounted::IsBowSprinting();
	if (req.isSprinting && !bowSprint) u.sprintAt = now;
	const bool draws = aim && ground && (now - u.sprintAt < std::chrono::milliseconds(200) || (bowSprint && !ran));

	SkeletonInfo sk{};
	const std::int16_t three[3]{ masks.comIdx, masks.spineIdx[2], masks.headIdx };
	const auto angles = [&](const RE::hkQsTransform* from, float (&out)[3]) {
		for (int i = 0; i < 3; ++i) {
			Xf x{}, r{};
			if (three[i] <= 0 || three[i] >= numBones || !ModelTransform(from, numBones, sk.parents, three[i], x) || !ModelTransform(sk.refPose, numBones, sk.parents, three[i], r)) return false;
			out[i] = -WrapPi(VerticalTwist(x.q, r.q)) / kDeg;
		}
		return true;
	};
	const bool known = GetSkeletonInfo(ctx, numBones, sk) && sk.parents && sk.refPose && sk.numRef >= numBones;
	if (known && cfg.logDiagnostics) TraceTurns(sk, masks, pose, numBones, 6);
	const auto finish = [&](const char* how) {
		static int s_logs = 0;
		float is[3]{};
		if (u.on && cfg.logDiagnostics && known && angles(pose, is) && s_logs++ < 60) {
			logger::info("Bow landing turn: {} -> {:.0f} {:.0f} {:.0f}, peak {:.0f} / {:.0f} / {:.0f} deg/s, ended after {:.2f} s: {}", u.text, is[0], is[1], is[2], u.peak[0], u.peak[1], u.peak[2],
				std::chrono::duration<float>(now - u.at).count(), how);
		}
		u.on = false;
	};
	const bool starts = aim != u.aim && known && !req.dodgeActive && (u.on || landing || ran || draws);
	u.aim = aim;
	if (float a[3]{}, b[3]{}; starts && angles(u.shown.data(), a) && angles(pose, b)) {
		finish(aim ? "next arrow" : "shot");
		u.from = u.shown;
		u.draws = draws;
		u.glide.assign(numBones, V3{});
		const bool moving = std::ssize(u.before) == numBones && u.frame > 0.004f;
		const auto speed = [&](const Q4& is, const Q4& was, float most) {
			Q4 step = Norm(Mul(is, Conj(was)));
			if (step.w < 0.0f) step = { -step.x, -step.y, -step.z, -step.w };
			const float s = std::sqrt(step.x * step.x + step.y * step.y + step.z * step.z);
			return s < 1e-5f ? V3{} : Scale(V3{ step.x / s, step.y / s, step.z / s }, std::min(2.0f * std::atan2(s, step.w) / u.frame, most));
		};
		constexpr float kLeg = 12.0f;
		for (std::int32_t i = 1; moving && i < numBones; ++i) {
			const bool leg = i < std::ssize(masks.lowerBody) && masks.lowerBody[i] && i != masks.comIdx;
			if (i >= std::ssize(masks.validBoneMask) || !masks.validBoneMask[i] || (leg && !draws)) continue;
			if (!IsValidPoseTransform(u.before[i]) || !IsValidPoseTransform(u.shown[i])) continue;
			u.glide[i] = speed(LoadQ(u.shown[i].rotation), LoadQ(u.before[i].rotation), leg ? kLeg : 4.0f);
		}
		u.leg.assign(numBones, Q4{});
		u.legs = ground;
		for (std::int32_t i = 1; ground && i < numBones && i < std::ssize(masks.lowerBody); ++i) {
			if (!masks.lowerBody[i] || !IsValidPoseTransform(u.shown[i]) || !IsValidPoseTransform(pose[i])) continue;
			Xf x{}, y{}, z{};
			const bool thigh = i == masks.lThighIdx || i == masks.rThighIdx;
			if (thigh && (!ModelTransform(u.shown.data(), numBones, sk.parents, i, x) || !ModelTransform(pose, numBones, sk.parents, i, y))) continue;
			Q4 is = thigh ? x.q : LoadQ(u.shown[i].rotation);
			if (moving && IsValidPoseTransform(u.before[i]) && (!thigh || ModelTransform(u.before.data(), numBones, sk.parents, i, z))) {
				const V3 v = speed(is, thigh ? z.q : LoadQ(u.before[i].rotation), kLeg);
				if (const float l = Len(v); l > 0.01f) is = Norm(Mul(AxisAngle(Scale(v, 1.0f / l), l * dt), is));
			}
			u.leg[i] = Norm(Mul(is, Conj(thigh ? y.q : LoadQ(pose[i].rotation))));
		}
		const float turn = std::abs(WrapPi((a[1] - b[1]) * kDeg)) / kDeg;

		u.chest = aim ? std::clamp((draws ? std::max(turn, 84.0f - a[1]) : turn) / 230.0f, 0.20f, 0.35f) : req.bowOver || DualMounted::IsBowSprintCarry() ? std::clamp(turn / 180.0f, 0.36f, 0.50f) : 0.50f;
		u.hips = u.chest * 0.89f;
		u.hands = std::min(u.chest, 0.30f);
		u.on = true;
		u.toAim = aim;
		u.at = now - std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<float>(dt));
		u.left = 1.0f;
		std::copy(std::begin(a), std::end(a), u.was);
		std::fill(std::begin(u.peak), std::end(u.peak), 0.0f);
		if (cfg.logDiagnostics) {
			u.text = fmt::format("{} hips {:.0f} chest {:.0f} head {:.0f} (live {:.0f} {:.0f} {:.0f}), {:.2f} s, {}{}", aim ? "to the aim," : "back,", a[0], a[1], a[2], b[0], b[1], b[2], u.chest,
				ground ? (now - u.downAt < std::chrono::seconds(10) ? fmt::format("{:.2f} s after the touchdown", std::chrono::duration<float>(now - u.downAt).count()) : std::string("on the ground")) : std::string("in the air"),
				lowers ? ", draw cancelled" : req.bowOver ? ", sprint yes" : draws ? ", out of a sprint" : "");
		}
	}
	if (u.on) {
		const float t = std::chrono::duration<float>(now - u.at).count();
		if (req.dodgeActive || (!bow && !u.toAim)) u.left = std::max(0.0f, u.left - dt / 0.10f);
		if (float b[3]{}; known && angles(pose, b)) {
			for (int i = 0; i < 2; ++i) u.under[i] = -b[i] * kDeg;
		}
		if (t >= std::max({ u.chest, u.hips, u.hands, ground && u.legs ? 0.25f : 0.0f })) finish("done");
		else if (u.left <= 0.0f) finish(req.dodgeActive ? "dodge" : "other weapon");
		else if (!PlayBowTurn(ctx, masks, t, ground, pose, numBones)) finish("bones missing");
		if (float is[3]{}; u.on && angles(pose, is)) {
			for (int i = 0; i < 3 && dt > 0.004f; ++i) {
				if (t > 0.0f) u.peak[i] = std::max(u.peak[i], std::abs(WrapPi((is[i] - u.was[i]) * kDeg)) / kDeg / dt);
				u.was[i] = is[i];
			}
		}
	}
	if (cfg.logDiagnostics) g_turnTrace[9].store((u.on ? 1.0f : 0.0f) + (u.aim ? 2.0f : 0.0f) + (req.bowAim ? 4.0f : 0.0f) + (req.bowOver ? 8.0f : 0.0f));
	keep();
}
