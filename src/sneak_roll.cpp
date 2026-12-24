// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "sneak_roll.h"

#include "config.h"
#include "dodge_sneak.h"
#include "dual_mounted.h"
#include "human_body.h"
#include "offsets.h"
#include "pack_order.h"
#include "tdm_builtin.h"

namespace VPC::SneakRoll
{
	namespace
	{
		using namespace StepCore;

		constexpr const char* kClip = "Animations\\SneakRun_ForwardRoll.hkx";
		constexpr float kLength = 0.8667f;
		constexpr float kLength1P = 1.0f;
		constexpr float kFrom = 0.08f;
		constexpr float kOutAt = 0.70f;
		constexpr float kMeet = 0.80f;
		constexpr float kBackFrom = 0.84f;
		constexpr float kBackOutAt = 0.17f;
		constexpr float kBackMeet = 0.12f;
		constexpr float kRate = 1.15f;
		constexpr float kBackIn = 0.22f;
		constexpr float kBackSlow = 0.75f;
		constexpr float kBackSits = 0.66f;
		constexpr float kBackGo = 0.80f;
		constexpr float kBackGoes = 0.36f;
		constexpr float kBackLand = 0.50f;
		constexpr float kBackLands = 0.30f;
		constexpr float kReach = 0.82f;
		constexpr float kSideShare = 0.7f;
		constexpr float kRiseRate = 0.70f;
		constexpr float kFar = 0.80f;
		constexpr float kIn = 0.14f, kOut = 0.20f;
		constexpr float kTurn = 0.16f;
		constexpr float kGait = 145.0f;
		constexpr float kPush = 190.0f;

		constexpr float kWay[][2]{ { 0.0f, 0.0f }, { 0.0667f, 12.96f }, { 0.1333f, 38.18f }, { 0.2333f, 90.76f }, { 0.3667f, 178.6f }, { 0.5333f, 291.9f },
			{ 0.6333f, 348.6f }, { 0.7f, 376.9f }, { 0.7667f, 395.2f }, { 0.8667f, 409.3f } };

		float ClipSpeed(float at)
		{
			constexpr int n = static_cast<int>(std::size(kWay)) - 1;
			const auto mid = [](int i) { return 0.5f * (kWay[i][0] + kWay[i + 1][0]); };
			const auto speed = [](int i) { return (kWay[i + 1][1] - kWay[i][1]) / (kWay[i + 1][0] - kWay[i][0]); };
			if (at <= mid(0)) return speed(0);
			for (int i = 0; i + 1 < n; ++i) {
				if (at <= mid(i + 1)) return std::lerp(speed(i), speed(i + 1), (at - mid(i)) / (mid(i + 1) - mid(i)));
			}
			return speed(n - 1);
		}

		float BackRate(float at) { return std::lerp(std::lerp(kBackSlow, kRate, Smooth01((kBackSits + 0.04f - at) / 0.10f)), 0.80f, Smooth01((0.32f - at) / 0.08f)); }

		struct ClipClock
		{
			static constexpr float kStep = 1.0f / 240.0f;
			std::array<float, 300> at[2]{};

			ClipClock()
			{
				at[0][0] = kFrom;
				at[1][0] = kBackFrom;
				for (std::size_t i = 1; i < at[0].size(); ++i) {
					const float f = at[0][i - 1], b = at[1][i - 1];
					at[0][i] = std::min(kLength - 0.001f, f + kStep * std::lerp(std::lerp(0.95f, kRate, Smooth01((f - 0.12f) / 0.12f)), kRiseRate, Smooth01((f - 0.64f) / 0.08f)));
					at[1][i] = std::max(0.0f, b - kStep * BackRate(b));
				}
			}
			float At(bool back, float when) const
			{
				const float x = std::clamp(when / kStep, 0.0f, 298.99f);
				const auto i = static_cast<std::size_t>(x);
				return std::lerp(at[back][i], at[back][i + 1], x - static_cast<float>(i));
			}
			float When(bool back, float clipAt) const
			{
				std::size_t i = 0;
				while (i + 1 < at[back].size() && (back ? at[1][i] > clipAt : at[0][i] < clipAt)) ++i;
				return static_cast<float>(i) * kStep;
			}
		};
		const ClipClock g_clock;

		struct RollClip
		{
			struct Stand
			{
				float from, to;
			};
			const char* free;
			const char* held;
			const char* name;
			float length;
			float angle;
			int lead;
			const float* way;
			Stand stands[2][3];
			int count[2];

			float Speed(float at) const
			{
				const int last = static_cast<int>(length * 60.0f + 0.5f);
				const auto speed = [&](int i) {
					const int a = std::max(0, i - 1), b = std::min(last, i + 1);
					return (way[b] - way[a]) * 60.0f / static_cast<float>(b - a);
				};
				const float x = std::clamp(at * 60.0f, 0.0f, static_cast<float>(last) - 0.001f);
				const int i = static_cast<int>(x);
				return std::lerp(speed(i), speed(i + 1), x - static_cast<float>(i));
			}
			float Left(float at) const
			{
				const int last = static_cast<int>(length * 60.0f + 0.5f);
				const float x = std::clamp(at * 60.0f, 0.0f, static_cast<float>(last) - 0.001f);
				const int i = static_cast<int>(x);
				return way[last] - std::lerp(way[i], way[i + 1], x - static_cast<float>(i));
			}
		};
#include "sneak_roll_clips.inc"
		constexpr float kRollIn = 0.12f;
		constexpr float kRollLength = 0.90f;
		constexpr V3 kStance[2]{ { -13.0f, 32.0f, 0.0f }, { 23.0f, -15.0f, 0.0f } };
		std::atomic_bool g_missing[std::size(kRolls)]{};

		struct State
		{
			std::uint32_t token{ 0 };
			bool active{ false }, aborted{ false };
			int roll{ -1 };
			float moves{ 0.0f };
			V3 slope{};
			bool back{ false };
			float t{ 0.0f }, dt{ 0.016f }, abortAt{ 0.0f }, air{ 0.0f };
			float clock{ 0.0f };
			float part{ 1.0f };
			V3 lag{};
			float held{ 0.0f };
			int woken{ 0 };
			bool later{ false }, sounded{ false };
			bool fell{ false };
			float scale{ 1.0f };
			V3 dir{ 0.0f, 1.0f, 0.0f }, had{};
			bool again{ false };
			bool free{ false };
			bool across{ false };
			float faceFrom{ 0.0f }, faceTo{ 0.0f };
			float yaw{ 0.0f }, yawSpeed{ 0.0f };
			float gait{ 0.0f };
			RE::NiPoint3 at{};
			float gameX{ 0.0f }, gameY{ 0.0f };

			const RollClip& Roll() const { return kRolls[roll]; }
			float Late() const { return Roll().length - kRollLength; }
			float At(float when) const { return g_clock.At(back, when); }
			float OutFrom() const { return roll >= 0 ? std::lerp(0.68f, 0.60f, moves) + Late() : g_clock.When(back, back ? kBackOutAt : kOutAt); }
			float OutTime() const { return roll >= 0 ? std::lerp(0.20f, 0.24f, moves) : kOut; }
			float Meets() const { return g_clock.When(back, back ? kBackMeet : kMeet); }
			float End() const { return aborted ? abortAt : OutFrom() + OutTime(); }
			float Out(float when) const { return Smooth01((when - OutFrom()) / OutTime()); }
			float Weight(float when) const
			{
				const float w = Smooth01(when / (roll >= 0 ? kRollIn : back ? kBackIn : kIn)) * (1.0f - Out(when));
				return aborted ? w * (1.0f - Smooth01((when - abortAt) / 0.12f)) : w;
			}
			float Face(float when) const
			{
				const float quarters = std::abs(faceTo - faceFrom) / (90.0f * kDeg);
				return std::lerp(faceFrom, faceTo, Smooth01(when / (kTurn * std::max(1.0f, quarters))));
			}

			V3 Own(float when) const
			{
				if (roll >= 0) {
					const V3 own = Lerp(had, Scale(dir, Roll().Speed(when)), Smooth01(when / (Len(had) < 30.0f ? 0.14f : 0.10f)));
					return Lerp(own, Scale(dir, gait / scale), Smooth01((when - 0.50f - Late()) / 0.20f) * moves);
				}
				const float a = At(when), fast = ClipSpeed(a) * (back ? BackRate(a) : kRate) * kFar;
				const float go = back ? Smooth01((kBackGo - a) / kBackGoes) : Smooth01((a - 0.12f) / 0.20f), land = back ? Smooth01((kBackLand - a) / kBackLands) : Smooth01((a - 0.56f) / 0.14f);
				const V3 push = Lerp(had, Scale(dir, std::clamp(Dot(had, dir), kPush, 400.0f)), Smooth01(when / kIn));
				const float on = gait / scale, after = std::lerp(std::max(on, kPush), on, Smooth01((when - OutFrom()) / kOut));
				return Lerp(Lerp(push, Scale(dir, fast), go), Scale(dir, after), land);
			}
		};
		std::mutex g_mutex;
		State g_state;
		std::atomic_bool g_watch{ false };

		State Read()
		{
			std::lock_guard lk(g_mutex);
			return g_state;
		}

		V3 GroundSlope(RE::PlayerCharacter* pc)
		{
			const auto* ctrl = pc && !REL::Module::IsVR() ? pc->GetCharController() : nullptr;
			if (!ctrl || ctrl->surfaceInfo.supportedState.get() == RE::hkpSurfaceInfo::SupportedState::kUnsupported) return {};
			const auto& n = ctrl->surfaceInfo.surfaceNormal.quad.m128_f32;
			const float l = n[0] * n[0] + n[1] * n[1] + n[2] * n[2];
			if (!(l > 0.8f && l < 1.25f && n[2] > 0.5f)) return {};
			return { -n[0] / n[2], -n[1] / n[2], 0.0f };
		}

		bool MoveInput()
		{
			float x = 0.0f, y = 0.0f;
			auto* controls = RE::ControlMap::GetSingleton();
			return DualMounted::GetRawMoveInput(x, y) && std::hypot(x, y) > 0.22f && controls && controls->IsMovementControlsEnabled();
		}

		void WakeBody(RE::PlayerCharacter* pc, const State& s)
		{
			auto* ctrl = REL::Module::IsVR() ? nullptr : pc->GetCharController();
			const float ws = RE::bhkWorld::GetWorldScale();
			const V3 v = Scale(s.Own(s.t + 0.5f * s.dt), s.scale * ws);
			if (!ctrl || ctrl->context.currentState != RE::hkpCharacterStateType::kOnGround || s.aborted || s.air > 0.0f || Len(v) < 5.0f * ws) return;
			RE::hkVector4 now{};
			ctrl->GetLinearVelocityImpl(now);
			auto& n = now.quad.m128_f32;
			if (std::abs(n[0]) + std::abs(n[1]) > 1.0e-4f) return;
			n[0] = v.x, n[1] = v.y;
			ctrl->SetLinearVelocityImpl(now);
			std::lock_guard lk(g_mutex);
			if (g_state.token != s.token) return;
			if (g_state.held < 0.5f) g_state.part = 1.0f;
			g_state.woken += 1;
		}

		bool ShoulderRolls()
		{
			const bool on = GetConfig().shoulderRolls, other = on && PackOrder::Foreign(kClip);
			static int s_told = -1;
			if (const int now = !on ? 0 : other ? 1 : 2; now != s_told) {
				s_told = now;
				logger::info("Sneak rolls to the front and the sides: {}", now == 2 ? "VPC's, over the shoulder" : now == 1 ? "another mod's SneakRun_ForwardRoll.hkx (iAnimationPackOrder 0)" : "the game's clip (bShoulderRolls 0)");
			}
			return on && !other;
		}

		Bone Load(const RE::hkQsTransform& x)
		{
			const auto& q = x.rotation.vec.quad.m128_f32;
			const auto& t = x.translation.quad.m128_f32;
			return { Norm({ q[0], q[1], q[2], q[3] }), { t[0], t[1], t[2] } };
		}

		void Store(const Bone& b, RE::hkQsTransform& x)
		{
			auto& q = x.rotation.vec.quad.m128_f32;
			auto& t = x.translation.quad.m128_f32;
			q[0] = b.q.x, q[1] = b.q.y, q[2] = b.q.z, q[3] = b.q.w;
			t[0] = b.t.x, t[1] = b.t.y, t[2] = b.t.z;
		}

		bool Sound(const RE::hkQsTransform& x)
		{
			const auto& q = x.rotation.vec.quad.m128_f32;
			const auto& t = x.translation.quad.m128_f32;
			const float l = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
			return std::isfinite(l) && l > 0.2f && l < 2.5f && std::isfinite(t[0]) && std::isfinite(t[1]) && std::isfinite(t[2]);
		}

		void Load(const RE::hkQsTransform* from, std::int32_t n, std::vector<Bone>& to)
		{
			to.resize(n);
			for (std::int32_t i = 0; i < n; ++i) to[i] = Load(from[i]);
		}

		bool Sample(const PoseContext& c, const char* path, float time, std::vector<Bone>& out)
		{
			thread_local std::vector<RE::hkQsTransform> tl_raw;
			tl_raw.assign(c.pose, c.pose + c.numBones);
			if (!c.sample || !c.sample(path, time, tl_raw.data())) return false;
			Load(tl_raw.data(), c.numBones, out);
			return true;
		}

		float Stretch(const PoseContext& c, float own) { return c.length > 0.05f && std::abs(c.length - own) > 0.02f ? c.length / own : 1.0f; }

		void TurnBody(std::vector<Bone>& pose, const Rig& rig, float angle)
		{
			Xf up{}, com{};
			if (!Model(pose.data(), rig, rig.parent[rig.com], up) || !Model(pose.data(), rig, rig.com, com)) return;
			const Q4 turn = Yaw(-angle), back = Conj(up.q);
			pose[rig.com] = { Norm(Mul(back, Mul(turn, com.q))), Rot(back, Sub(Rot(turn, com.t), up.t)) };
		}

		bool Kept(const PoseContext& c, std::int32_t i, const bool* holds = nullptr)
		{
			const bool own = holds != nullptr;
			if (!holds) holds = c.holds;
			for (int h = 0; h < 2; ++h) {
				if (holds[h] && c.grip[h] && i < std::ssize(*c.grip[h]) && (*c.grip[h])[i]) return true;
			}
			const auto* valid = own && c.all && !c.all->empty() ? c.all : c.valid;
			if (i == c.camControl || !valid || i >= std::ssize(*valid) || !(*valid)[i]) return true;
			return own && (*valid)[i] >= 2 && holds[(*valid)[i] - 2];
		}
	}

	bool Applies(RE::PlayerCharacter* pc)
	{
		const auto& cfg = GetConfig();
		auto* st = pc ? pc->AsActorState() : nullptr;
		return cfg.enabled && cfg.dodgeEnabled && cfg.sneakRoll && cfg.poseEngine && cfg.clipReplacer && st && st->IsSneaking() && !st->IsSwimming() &&
			!pc->IsOnMount() && !pc->IsDead() && !Offsets::InMidair(pc) && HasHumanBody(pc);
	}

	void Start(RE::PlayerCharacter* pc, float dirX, float dirY)
	{
		if (!pc) return;
		auto* root = pc->Get3D(false);
		State s{};
		s.active = true;
		s.scale = root ? std::clamp(root->world.scale, 0.2f, 5.0f) : 1.0f;
		s.dir = Unit({ dirX, dirY, 0.0f });
		s.yaw = s.faceFrom = pc->GetAngleZ();

		auto* cam = RE::PlayerCamera::GetSingleton();
		const bool third = cam && !cam->IsInFirstPerson(), input = MoveInput();
		const bool locked = static_cast<bool>(TDMBuiltin::GetCurrentTargetLock());
		const bool free = input && third && !locked && (TDMBuiltin::TurnsFreely() || (!GetExternalMods().UseBuiltinTDM() && TDMBuiltin::IsDirectionalActive()));
		const float off = WrapPi(std::atan2(s.dir.x, s.dir.y) - s.yaw);
		s.free = free;
		s.at = pc->GetPosition();
		s.back = !free && std::abs(off) > 100.0f * kDeg;
		s.across = !free && std::abs(off) > 20.0f * kDeg;
		s.faceTo = s.faceFrom + (s.back ? WrapPi(off + kPi) : off);
		if (!s.back) {
			s.roll = free || std::abs(off) <= 67.5f * kDeg ? 0 : off < 0.0f ? 1 : 2;
			if (!ShoulderRolls()) s.roll = -1;
			else s.faceTo = s.faceFrom + WrapPi(off - s.Roll().angle);
			s.later = s.roll >= 0;
			s.moves = input ? 1.0f : 0.0f;
			s.slope = GroundSlope(pc);
		}
		V3 had{};
		float vx = 0.0f, vy = 0.0f;
		if (DualMounted::LastGroundVelocity(vx, vy) > 5.0f && std::isfinite(vx) && std::isfinite(vy)) had = Scale({ vx, vy, 0.0f }, 1.0f / s.scale);
		if (const float speed = Len(had); speed > 600.0f) had = Scale(had, 600.0f / speed);
		s.had = had;
		s.gait = input ? Len(had) * s.scale : 0.0f;
		{
			std::lock_guard lk(g_mutex);
			s.token = g_state.token + 1;
			s.again = g_state.active;
			if (s.again) s.lag = g_state.lag;
			g_state = s;
		}
		if (GetConfig().logDiagnostics) {
			logger::info("Sneak roll: {:.0f} deg from his front, from {:.0f} u/s, movement {}, {}, clip {}, body turned {:.0f} deg", off / kDeg, Len(had), input ? "held" : "not held",
				free ? "free movement" : third ? "keeps his heading" : "first person", s.back ? "backward" : s.roll >= 0 ? s.Roll().name : "forward", (s.faceTo - s.faceFrom) / kDeg);
		}
	}

	void Tick(RE::PlayerCharacter* pc, float dt)
	{
		std::lock_guard lk(g_mutex);
		auto& s = g_state;
		if (!s.active || !pc) return;
		s.clock += dt;
		const V3 went{ pc->GetPositionX() - s.at.x, pc->GetPositionY() - s.at.y, 0.0f };
		if (s.roll >= 0) dt = std::clamp(RE::GetSecondsSinceLastFrame(), 0.0001f, 0.1f);
		s.dt = dt;
		s.t += dt;
		const float yaw = pc->GetAngleZ();
		s.yawSpeed = dt > 0.0f ? std::clamp(WrapPi(yaw - s.yaw) / dt, -12.0f, 12.0f) : 0.0f;
		s.yaw = yaw;
		s.air = Offsets::InMidair(pc) ? s.air + dt : 0.0f;
		if (s.air > 0.12f && !s.aborted) {
			s.aborted = true;
			s.abortAt = s.t;
			s.fell = s.roll >= 0;
		}
		s.at = pc->GetPosition();
		DualMounted::LastGroundVelocity(s.gameX, s.gameY);
		if (s.roll >= 0) {
			const V3 sent = Scale({ s.gameX, s.gameY, 0.0f }, dt);
			s.part = s.t > dt && Len(sent) > 0.5f ? std::clamp(Len(went) / Len(sent), 0.0f, 1.2f) : 1.0f;
			const float held = s.t < 0.60f + s.Late() || s.moves > 0.5f ? Smooth01((0.95f - s.part) / 0.35f) : 0.0f;
			s.held += std::clamp(held - s.held, -dt / 0.08f, dt / 0.05f);
			s.lag = Add(s.lag, Scale(Sub(sent, went), s.held));
			s.moves += std::clamp((MoveInput() ? 1.0f : 0.0f) - s.moves, -dt / 0.12f, dt / 0.12f);
			if (s.air <= 0.0f) s.slope = Lerp(s.slope, GroundSlope(pc), 1.0f - std::exp(-10.0f * dt));
		}

		auto* avo = pc->AsActorValueOwner();
		float game = Dodge::BlendGameSpeed();
		if (s.roll >= 0 && s.t > s.End()) game = std::hypot(s.gameX, s.gameY);
		const float gait = !MoveInput() ? 0.0f : game > 40.0f ? game : kGait * (avo ? std::clamp(avo->GetActorValue(RE::ActorValue::kSpeedMult) / 100.0f, 0.3f, 3.0f) : 1.0f);
		s.gait += std::clamp(gait - s.gait, -1500.0f * dt, 1500.0f * dt);
		if (s.t > s.End() + (s.roll >= 0 ? 2.20f : 1.20f)) {
			s.active = false;
			g_watch.store(false, std::memory_order_relaxed);
		}
	}

	void Abort()
	{
		std::lock_guard lk(g_mutex);
		if (!g_state.active || g_state.aborted) return;
		g_state.aborted = true;
		g_state.abortAt = g_state.t;
	}

	namespace
	{
		void ForgetGaits();
	}

	void Reset()
	{
		{
			std::lock_guard lk(g_mutex);
			g_state.active = false;
			g_watch.store(false, std::memory_order_relaxed);
		}
		ForgetGaits();
	}

	float Duration()
	{
		const auto s = Read();
		return s.roll >= 0 ? s.End() + s.clock - s.t : s.End();
	}
	float OpensAt()
	{
		const auto s = Read();
		return s.roll >= 0 ? 0.60f + s.Late() + s.clock - s.t : s.OutFrom();
	}
	float Behind()
	{
		const auto s = Read();
		return s.roll >= 0 ? s.clock - s.t : 0.0f;
	}
	bool SoundsLater() { return Read().later; }
	bool SoundNow()
	{
		std::lock_guard lk(g_mutex);
		auto& s = g_state;
		if (!s.active || !s.later || s.aborted || s.sounded || s.t < 0.28f + (s.roll >= 0 ? s.Late() : 0.0f)) return false;
		s.sounded = true;
		return true;
	}
	bool PoseActive() { return Read().active; }

	void Velocity(float& x, float& y, float& gameShare, float& exitSpeed)
	{
		const auto s = Read();
		const V3 v = s.Own(s.roll >= 0 ? s.t + 0.5f * s.dt : s.t);
		x = v.x * s.scale;
		y = v.y * s.scale;
		if (s.roll >= 0) {
			if (auto* pc = RE::PlayerCharacter::GetSingleton()) WakeBody(pc, s);

			const bool on = s.t >= 0.70f + s.Late() && s.moves > 0.99f;
			gameShare = on ? Smooth01((s.t - 0.70f - s.Late()) / 0.12f) : -2.0f;
			exitSpeed = on ? s.gait : -1.0f;
			return;
		}
		const bool out = s.t >= s.OutFrom();
		gameShare = s.Out(s.t);
		exitSpeed = out ? s.gait : -1.0f;
	}

	namespace
	{
		struct Gait
		{
			const void* clip{ nullptr };
			std::string path;
			float length{ 0.0f }, phase{ 0.0f }, rate{ 0.0f };
			float seen{ -1.0f };
			int moved{ 0 };
		};
		struct Move
		{
			int id{ 0 };
			float by{ 0.0f };
		};
		std::mutex g_gaitMutex;
		std::array<Gait, 16> g_gaits;
		Move g_move;

		struct FootWay
		{
			std::string path;
			std::array<std::array<V3, 2>, 32> toe{};
			bool ok{ false };
		};
		std::deque<FootWay> g_footWays;

		void ForgetGaits()
		{
			std::lock_guard lk(g_gaitMutex);
			g_gaits = {};
		}

		struct Pose
		{
			std::uint32_t token{ 0 };
			bool on{ false };
			float last{ 0.0f };
			V3 at{};
			struct Foot
			{
				bool stands{ false };
				V3 on{};
				V3 off{};
				float step{ -1.0f };
				V3 from{};
				V3 speed{};
				V3 was{};
				bool known{ false };
				float lift{ 0.0f };
			} foot[2];
			int moves{ 0 };
			float movedAt{ -1.0f };
			float drag{ 0.0f };
		};
		Pose g_pose;

		float Gap(float p) { return p - std::floor(p + 0.5f); }

		const FootWay& FindFeet(const PoseContext& c, const Gait& g)
		{
			for (const auto& f : g_footWays) {
				if (f.path == g.path) return f;
			}
			FootWay way{ g.path };
			std::vector<Bone> pose;
			way.ok = g.length > 0.3f && g.length < 4.0f;
			for (std::size_t i = 0; way.ok && i < way.toe.size(); ++i) {
				way.ok = Sample(c, g.path.c_str(), g.length * static_cast<float>(i) / static_cast<float>(way.toe.size()), pose);
				for (int f = 0; way.ok && f < 2; ++f) {
					Xf x{};
					way.ok = Model(pose.data(), c.rig, c.rig.toe[f], x);
					way.toe[i][f] = x.t;
				}
			}
			static const FootWay s_none;
			if (!way.ok) return s_none;
			return g_footWays.emplace_back(std::move(way));
		}

		float Apart(const std::array<V3, 2>& a, const std::array<V3, 2>& want, bool up = false)
		{
			float sum = 0.0f;
			for (int f = 0; f < 2; ++f) {
				const float high = up ? static_cast<float>(f) : std::clamp((want[f].z - 1.0f) / 5.0f, 0.0f, 1.0f);
				sum += std::hypot(a[f].x - want[f].x, a[f].y - want[f].y) * std::lerp(1.0f, 0.4f, high) + (up && f == 1 ? 0.4f : 1.5f) * std::abs(a[f].z - want[f].z);
			}
			return sum;
		}

		bool Toes(const std::vector<Bone>& pose, const Rig& rig, std::array<V3, 2>& toe)
		{
			for (int f = 0; f < 2; ++f) {
				Xf x{};
				if (!Model(pose.data(), rig, rig.toe[f], x)) return false;
				toe[f] = x.t;
			}
			return true;
		}

		float ApartLater(const FootWay& way, std::size_t from, const std::array<V3, 2>& want, const V3& speed, float rate)
		{
			const auto n = way.toe.size();
			std::size_t k = 0;
			while (k < n && way.toe[(from + k) % n][0].z < 2.0f) ++k;
			const float stands = static_cast<float>(k) / (static_cast<float>(n) * rate);
			if (stands < 0.14f || k == n) return 1.0e9f;
			const auto& lifted = way.toe[(from + k) % n][0];
			const V3 there = Sub(want[0], Scale(speed, stands));
			return std::hypot(lifted.x - there.x, lifted.y - there.y) + 0.3f * std::hypot(way.toe[from][0].x - want[0].x, way.toe[from][0].y - want[0].y) +
				0.5f * std::hypot(way.toe[from][1].x - want[1].x, way.toe[from][1].y - want[1].y) + 0.4f * std::abs(way.toe[from][1].z - want[1].z);
		}

		V3 Turned(const V3& v, float yaw)
		{
			const float cs = std::cos(yaw), sn = std::sin(yaw);
			return { v.x * cs + v.y * sn, v.y * cs - v.x * sn, v.z };
		}

		void MatchStride(const PoseContext& c, const State& s, float t, const std::array<V3, 2>& shown)
		{
			auto& p = g_pose;
			const float left = s.Meets() - t;
			if (p.moves >= 4 || left < 0.0f || t - p.movedAt < 0.05f) return;
			std::array<Gait, 16> gaits;
			{
				std::lock_guard lk(g_gaitMutex);
				gaits = g_gaits;
			}
			if (g_footWays.size() > 40) g_footWays.clear();
			const Gait* gait = nullptr;
			const FootWay* way = nullptr;
			float best = 1.0e9f;
			for (const auto& g : gaits) {
				if (!g.clip || g.seen < 0.0f || s.t - g.seen > 0.06f || g.rate < 0.1f) continue;
				const auto& w = FindFeet(c, g);
				if (!w.ok) continue;
				const auto i = static_cast<std::size_t>(g.phase * static_cast<float>(w.toe.size())) % w.toe.size();
				if (const float off = Apart(w.toe[i], shown); off < best) {
					best = off;
					gait = &g;
					way = &w;
				}
			}
			if (!gait) return;
			thread_local std::vector<Bone> tl_meet;
			std::array<V3, 2> want{};
			if (!Sample(c, kClip, s.At(s.Meets()) * Stretch(c, kLength), tl_meet)) return;
			TurnBody(tl_meet, c.rig, s.free ? 0.0f : WrapPi(s.faceTo - s.yaw) * (1.0f - s.Out(s.Meets())));
			if (!Toes(tl_meet, c.rig, want)) return;
			const V3 speed = Scale(Turned(s.dir, -s.yaw), kSideShare * s.gait / s.scale);
			std::size_t to = 0;
			float least = 1.0e9f;
			for (std::size_t i = 0; i < way->toe.size(); ++i) {
				if (const float off = s.across ? ApartLater(*way, i, want, speed, gait->rate) : Apart(way->toe[i], want, true); off < least) {
					least = off;
					to = i;
				}
			}
			const float goal = static_cast<float>(to) / static_cast<float>(way->toe.size()), by = Gap(goal - (gait->phase + gait->rate * left));
			if (std::abs(by) < 0.04f || least > 1.0e8f) return;
			p.movedAt = t;
			p.moves += 1;
			{
				std::lock_guard lk(g_gaitMutex);
				g_move.id += 1;
				g_move.by = by;
			}
			static int s_logs = 0;
			if (GetConfig().logDiagnostics && s_logs++ < 120) logger::info("Sneak roll: {:.2f} s, stride {} at {:.2f} moved by {:+.2f} to be at {:.2f} when he is up (toes {:.0f} units off there)", t, gait->path, gait->phase, by, goal, least);
		}

		struct Leg
		{
			V3 at{}, knee{}, hip{};
			Q4 q{};
			float length{ 1.0f };
		};

		bool FindLeg(const std::vector<Bone>& pose, const Rig& rig, int f, Leg& leg)
		{
			Xf hip{}, knee{}, foot{};
			if (!Model(pose.data(), rig, rig.thigh[f], hip) || !Model(pose.data(), rig, rig.calf[f], knee) || !Model(pose.data(), rig, rig.foot[f], foot)) return false;
			const V3 line = Unit(Sub(foot.t, hip.t)), out = Sub(knee.t, hip.t);
			leg = { foot.t, Unit(Sub(out, Scale(line, Dot(out, line)))), hip.t, foot.q, std::max(1.0f, Len(out) + Len(Sub(foot.t, knee.t))) };
			return true;
		}

		void PlaceFoot(std::vector<Bone>& pose, const Rig& rig, int f, const V3& goal, V3 pole, const Q4& footQ, float share)
		{
			const Q4 was[3]{ pose[rig.thigh[f]].q, pose[rig.calf[f]].q, pose[rig.foot[f]].q };
			Bone* p = pose.data();
			const int a = rig.thigh[f], b = rig.calf[f], c = rig.foot[f];
			Xf xa{}, xb{}, xc{};
			if (!Model(p, rig, a, xa) || !Model(p, rig, b, xb) || !Model(p, rig, c, xc)) return;
			const float l1 = Len(Sub(xb.t, xa.t)), l2 = Len(Sub(xc.t, xb.t));
			const V3 to = Sub(goal, xa.t);
			const float d = Len(to);
			if (l1 < 1.0f || l2 < 1.0f || d < 1.0f) return;
			const V3 dir = Scale(to, 1.0f / d);
			const float soft = (l1 + l2) * 0.03f, bent = (l1 + l2) - soft;
			const float reach = std::max(std::abs(l1 - l2) + 1.0f, d > bent ? bent + soft * 0.95f * (1.0f - std::exp((bent - d) / soft)) : d);
			pole = Sub(pole, Scale(dir, Dot(pole, dir)));
			if (Len(pole) < 0.01f) pole = Sub({ 0.0f, 1.0f, 0.0f }, Scale(dir, dir.y));
			pole = Unit(pole);
			const float along = (l1 * l1 - l2 * l2 + reach * reach) / (2.0f * reach), off = std::sqrt(std::max(0.0f, l1 * l1 - along * along));
			const V3 mid = Add(xa.t, Add(Scale(dir, along), Scale(pole, off))), end = Add(xa.t, Scale(dir, reach));
			SetModelTurn(p, rig, a, Norm(Mul(TurnFromTo(Sub(xb.t, xa.t), Sub(mid, xa.t)), xa.q)));
			Xf b2{}, c2{};
			if (!Model(p, rig, b, b2) || !Model(p, rig, c, c2)) return;
			SetModelTurn(p, rig, b, Norm(Mul(TurnFromTo(Sub(c2.t, b2.t), Sub(end, b2.t)), b2.q)));
			SetModelTurn(p, rig, c, footQ);
			if (share >= 1.0f) return;
			p[a].q = Slerp(was[0], p[a].q, share);
			p[b].q = Slerp(was[1], p[b].q, share);
			p[c].q = Slerp(was[2], p[c].q, share);
		}

		bool StandFeet(const PoseContext& c, const State& s, float t, float dt, float yaw, float hips, float w, const std::array<V3, 2>& toe, const Leg (&leg)[2], V3 (&add)[2])
		{
			auto& p = g_pose;
			const bool after = t > s.End(), still = s.gait < 20.0f && std::hypot(s.gameX, s.gameY) < 30.0f, loose = s.air > 0.0f || c.loose;
			const float most = 36.0f * std::clamp((hips - 14.0f) / 32.0f, 0.0f, 1.0f);
			bool left = false;
			for (int f = 0; f < 2; ++f) {
				auto& foot = p.foot[f];
				const V3 at = Add(p.at, Turned(toe[f], yaw));
				V3 up{};
				const float way = foot.known && dt > 0.001f ? std::hypot(at.x - foot.was.x, at.y - foot.was.y) / dt : 0.0f;
				foot.was = at;
				foot.known = true;

				const float high = w > 0.0f && !foot.stands && toe[f].z < 6.0f ? 5.0f * Smooth01((way - 260.0f) / 200.0f) * (1.0f - Smooth01((toe[f].z - 2.0f) / 4.0f)) : 0.0f;
				foot.lift += (high - foot.lift) * (1.0f - std::exp(-dt / 0.025f));
				if (foot.step >= 0.0f) {
					foot.step += dt / 0.20f;
					const float u = std::min(foot.step, 1.0f), apart = Len(foot.from);
					foot.off = Scale(foot.from, 1.0f - Smooth01(u));
					up.z = std::min(4.0f, 0.3f * apart) * 16.0f * u * u * (1.0f - u) * (1.0f - u);
					if (u >= 1.0f) foot = {};
				} else {
					const bool down = !loose && toe[f].z < 2.5f && (foot.stands || way < 300.0f);
					if (down && !foot.stands && !after && (t < 0.06f || t > 0.30f)) {
						foot.on = Add(at, foot.off);
						foot.stands = true;
					} else if (!down) {
						if (foot.stands) foot.speed = Scale(foot.speed, 0.5f);
						foot.stands = false;
					}
					if (foot.stands) {
						if (after) {
							const V3 over = Sub(foot.on, at);
							const float apart = std::hypot(over.x, over.y);
							foot.on = Sub(foot.on, Scale({ over.x, over.y, 0.0f }, std::min(1.0f, (still ? 12.0f : 60.0f + 3.0f * apart) * dt / std::max(0.1f, apart))));
						}
						const V3 was = foot.off;
						foot.off = Sub(foot.on, at);
						foot.off.z = 0.0f;
						if (dt > 0.001f) foot.speed = Scale(Sub(foot.off, was), 1.0f / dt);
						if (const float apart = Len(foot.off); apart > most) {
							p.drag += apart - most;
							foot.off = Scale(foot.off, most / apart);
							foot.on = Add(at, foot.off);
						}
						const bool other = p.foot[1 - f].step >= 0.0f;
						const auto far_ = [&](const V3& off) { return Len(Sub(Add(leg[f].at, off), leg[f].hip)) / leg[f].length; };
						if ((s.across || !still) && Len(foot.off) > 1.0f && far_(Turned(foot.off, -yaw)) > std::max(kReach, far_({}) + 0.01f)) {
							foot.step = 0.0f;
							foot.from = foot.off;
							foot.stands = false;
						} else if (const float apart = Len(foot.off); !other && ((still && ((apart > 4.0f && t > s.End() - 0.04f) || (apart > 22.0f && t > s.OutFrom() + 0.10f))) || (apart > 1.0f && t > s.End() + 0.45f))) {
							foot.step = 0.0f;
							foot.from = foot.off;
							foot.stands = false;
						} else if (after && Len(foot.off) <= 0.2f) {
							foot = {};
						}
					} else {
						const float omega = loose ? 40.0f : 24.0f, fade = std::exp(-omega * dt);
						const V3 pull = Scale(Add(foot.speed, Scale(foot.off, omega)), dt);
						foot.speed = Scale(Sub(foot.speed, Scale(pull, omega)), fade);
						foot.off = Scale(Add(foot.off, pull), fade);
					}
				}
				up.z += foot.lift;
				left = left || foot.stands || foot.step >= 0.0f || Len(foot.off) > 0.2f;
				add[f] = Add(Turned(foot.off, -yaw), up);
			}
			return left;
		}

		struct Stride
		{
			std::string path;
			float down[2]{}, off[2]{};
			float speed{ 130.0f };
			bool ok{ false };
		};
		std::deque<Stride> g_strides;

		struct RollPose
		{
			struct Foot
			{
				int stage{ 0 };
				bool stands{ false };
				bool over{ false };
				V3 on{}, off{};
				V3 from{};
				float at{ 0.0f }, until{ 9.0f }, early{ 0.0f };
				int landings{ 0 };
				V3 was{};
				bool stood{ false };
				float slid{ 0.0f };
			} foot[2];
			std::vector<Bone> shown, start;
			std::vector<std::int8_t> arm;
			bool again{ false }, met{ false }, lost{ false };
			std::string path;
			float t0{ 0.0f };
			float length{ 1.0f }, phase{ -1.0f }, chase{ 0.0f }, keep{ 1.0f }, unseen{ 0.0f }, loose{ 0.0f };
			V3 began{}, hand{};
			bool handDown{ false };
			float handSlid{ 0.0f }, way77{ 0.0f }, metAt{ 0.0f }, apart{ 0.0f }, pace{ 0.0f };
		};
		RollPose g_roll;

		const Stride& FindStride(const PoseContext& c, const std::string& path, float length)
		{
			for (const auto& s : g_strides) {
				if (s.path == path) return s;
			}
			constexpr int kPhases = 48;
			Stride s{ path };
			std::array<std::array<V3, kPhases>, 2> toe{};
			std::vector<Bone> pose;
			std::array<V3, 2> at{};
			for (int i = 0; i < kPhases; ++i) {
				static const Stride s_none;
				if (!Sample(c, path.c_str(), length * static_cast<float>(i) / kPhases, pose) || !Toes(pose, c.rig, at)) return s_none;
				toe[0][i] = at[0];
				toe[1][i] = at[1];
			}
			float way = 0.0f, time = 0.0f;
			s.ok = true;
			for (int f = 0; f < 2; ++f) {
				float low = 1.0e9f;
				for (const auto& x : toe[f]) low = std::min(low, x.z);
				const auto down = [&](int i) { return toe[f][(i + 2 * kPhases) % kPhases].z <= low + 1.5f; };
				int best = 0, longest = 0;
				for (int i = 0; i < kPhases; ++i) {
					int air = 0;
					while (down(i) && air < kPhases && !down(i - 1 - air)) ++air;
					if (air > longest) {
						longest = air;
						best = i;
					}
					if (down(i) && down(i + 1)) {
						const V3 go = Sub(toe[f][(i + 1) % kPhases], toe[f][i]);
						way += std::hypot(go.x, go.y);
						time += length / kPhases;
					}
				}
				int stands = 0;
				while (stands < kPhases && down(best + stands)) ++stands;
				s.down[f] = static_cast<float>(best) / kPhases;
				s.off[f] = static_cast<float>((best + stands) % kPhases) / kPhases;
				s.ok = s.ok && longest >= 6 && stands >= 6;
			}
			if (time > 0.05f) s.speed = std::clamp(way / time, 25.0f, 400.0f);
			if (GetConfig().logDiagnostics) logger::info("Sneak roll: {} ({:.2f} s), left foot {:.2f} to {:.2f}, right {:.2f} to {:.2f}, {:.0f} u/s{}", path, length, s.down[0], s.off[0], s.down[1], s.off[1], s.speed, s.ok ? "" : " (not used)");
			if (g_strides.size() > 40) g_strides.clear();
			return g_strides.emplace_back(std::move(s));
		}

		float Part(float p) { return p - std::floor(p); }

		std::array<Gait, 16> Gaits()
		{
			std::lock_guard lk(g_gaitMutex);
			return g_gaits;
		}

		bool PickStride(const PoseContext& c, const State& s, const std::array<V3, 2>& shown)
		{
			auto& r = g_roll;
			float best = 1.0e9f;
			for (const auto& g : Gaits()) {
				if (!g.clip || g.seen < 0.0f || s.t - g.seen > 0.06f) continue;
				if (!FindStride(c, g.path, g.length).ok) continue;
				const auto& w = FindFeet(c, g);
				if (!w.ok) continue;
				const auto i = static_cast<std::size_t>(g.phase * static_cast<float>(w.toe.size())) % w.toe.size();
				if (const float off = Apart(w.toe[i], shown); off < best) {
					best = off;
					r.path = g.path;
					r.length = g.length;
				}
			}
			return best < 1.0e8f;
		}

		bool StridePhase(const State& s, float& phase, float& rate)
		{
			for (const auto& g : Gaits()) {
				if (!g.clip || g.seen < 0.0f || s.t - g.seen > 0.06f || g.path != g_roll.path) continue;
				phase = g.phase;
				rate = std::clamp(g.rate, 0.3f / g.length, 2.0f / g.length);
				return true;
			}
			return false;
		}

		void SwingBody(std::vector<Bone>& pose, const Rig& rig, const Q4& turn)
		{
			Xf up{}, com{};
			if (!Model(pose.data(), rig, rig.parent[rig.com], up) || !Model(pose.data(), rig, rig.com, com)) return;
			const Q4 back = Conj(up.q);
			pose[rig.com] = { Norm(Mul(back, Mul(turn, com.q))), Rot(back, Sub(Rot(turn, com.t), up.t)) };
		}

		Bone Mix(const Bone& a, const Bone& b, float w) { return { Slerp(a.q, b.q, w), Lerp(a.t, b.t, w) }; }

		bool ApplyRoll(const PoseContext& c, const State& s, std::vector<Bone>& pose, const std::array<V3, 2>& toe0, float t, float dt, float yaw, bool first, bool again)
		{
			auto& r = g_roll;
			const V3 here = g_pose.at;
			const RollClip& clip = s.Roll();
			const float late = s.Late();
			bool holds[2]{ c.holds[0], c.holds[1] };
			if (c.bow == 1) holds[0] = true, holds[1] = false;
			if (c.bow == 2) holds[1] = true;
			const auto world = [&](const V3& v) { return Add(here, Turned({ v.x, v.y, 0.0f }, yaw)); };
			const auto own = [&](const V3& v) { return Turned({ v.x - here.x, v.y - here.y, 0.0f }, -yaw); };
			const V3 slope = Turned(s.slope, -yaw);
			const auto ground = [&](const V3& v) { return v.x * slope.x + v.y * slope.y; };
			const auto lifted = [&](const V3& v, float by) { return V3{ v.x, v.y, ground(v) + by }; };

			if (first) {
				auto shown = std::move(r.shown);
				r = {};
				r.again = again && std::ssize(shown) == c.numBones;
				if (r.again) r.start = std::move(shown);
				r.began = here;
				r.t0 = t - dt;
				r.arm.assign(c.numBones, -1);
				for (std::int32_t i = 1; i < c.numBones; ++i) {
					for (int b = i; b > 0; b = c.rig.parent[b]) {
						for (int h = 0; h < 2; ++h) {
							if (b == c.rig.parent[c.rig.upperArm[h]]) r.arm[i] = static_cast<std::int8_t>(h);
						}
					}
				}
			}
			if (std::ssize(r.arm) != c.numBones) return false;

			thread_local std::vector<Bone> tl_base, tl_roll, tl_held, tl_out, tl_own, tl_game;
			const float at = std::min(t, clip.length - 0.001f);
			if (!Sample(c, clip.free, at, tl_roll)) return false;
			if ((holds[clip.lead] || !holds[1 - clip.lead]) && Sample(c, clip.held, at, tl_held)) {
				for (std::int32_t i = 1; i < c.numBones; ++i) {
					if (const int h = r.arm[i]; h >= 0 && holds[h] == (h == clip.lead)) tl_roll[i] = tl_held[i];
				}
			}

			if ((c.loose || s.air > 0.0f) && t > 0.54f + late) r.loose = std::min(1.0f, r.loose + dt / (s.air > 0.0f && !s.fell && t > 0.60f + late ? 0.10f : 0.18f));
			const float cut = s.fell ? Smooth01((t - std::max(s.abortAt, 0.50f + late)) / 0.18f) : s.aborted ? Smooth01((t - s.abortAt) / 0.12f) : 0.0f, loose = Smooth01(r.loose);
			const float since = t - r.t0, in = Smooth01(since / kRollIn), out = std::max({ s.Out(t), cut, loose }), free = std::max(cut, loose);
			const bool goes = s.moves > 0.5f;
			const float turn = WrapPi(s.Face(t) - yaw) * (s.free ? 1.0f : 1.0f - Smooth01((t - 0.55f - late) / 0.30f)) * (1.0f - cut);
			std::array<V3, 2> clipToe{};
			SwingBody(tl_roll, c.rig, Yaw(-turn));
			if (const float rise = std::hypot(slope.x, slope.y); rise > 0.01f) {
				const float angle = std::atan(rise);
				SwingBody(tl_roll, c.rig, Slerp(Q4{}, TurnFromTo({ 0.0f, 0.0f, 1.0f }, { -slope.x, -slope.y, 1.0f }), std::min(1.0f, 20.0f * kDeg / angle)));
			}
			if (!Toes(tl_roll, c.rig, clipToe)) return false;
			tl_base = pose;
			if (r.again && since < 0.10f) {
				for (std::int32_t i = 1; i < c.numBones; ++i) tl_base[i] = Mix(r.start[i], pose[i], Smooth01(since / 0.10f));
			}
			std::array<V3, 2> baseToe = toe0;
			if (r.again && since < 0.10f && !Toes(tl_base, c.rig, baseToe)) return false;
			if (since < kRollIn) SwingBody(tl_base, c.rig, Yaw(-turn));

			tl_out = pose;
			const V3 speed = Scale(s.dir, s.gait / s.scale);
			if (goes && r.phase < 0.0f && !r.lost && free <= 0.0f && t >= 0.52f + late) {
				if (PickStride(c, s, toe0)) {
					const auto& st = FindStride(c, r.path, r.length);
					r.phase = 1.0f + st.down[clip.lead] - (0.69f + late - t) * std::clamp(Len(speed) / st.speed, 0.6f, 1.7f) / r.length;
				} else if (t > 0.90f + late) {
					r.lost = true;
				}
			}
			const Stride* stride = nullptr;
			float with = 0.0f;
			if (r.phase >= 0.0f && !r.met) {
				const auto& st = FindStride(c, r.path, r.length);
				float game = 0.0f, rate = 1.0f / r.length;
				const bool seen = StridePhase(s, game, rate);
				r.unseen = seen ? 0.0f : r.unseen + dt;
				if (r.unseen > 0.05f || t > s.End() + 1.50f) r.lost = true;
				if (r.lost || free > 0.0f) r.keep = std::max(0.0f, r.keep - dt / (free > 0.0f ? 0.10f : 0.18f));
				const float ground_ = std::clamp(Len(speed) / st.speed, 0.6f, 1.7f) / r.length;
				float mine = ground_;
				const float ahead = Part(game - r.phase);
				if (seen && t > 0.80f + late) {
					const float up = std::max(1.12f * ground_, 1.35f * rate), down = std::min(ground_, 0.62f * rate);
					if (r.chase == 0.0f) {
						const float fast = up - rate, slow = rate - down;

						r.chase = ahead / fast <= 1.3f * (1.0f - ahead) / slow || (ground_ > rate && ahead < 0.95f) ? 1.0f : -1.0f;
						r.metAt = ahead;
						r.apart = r.chase > 0.0f ? ahead : ahead - 1.0f;
						r.pace = ground_ / rate;
					}
					const float rest = r.chase > 0.0f ? ahead : 1.0f - ahead, was = r.chase > 0.0f ? r.metAt : 1.0f - r.metAt;
					r.metAt = ahead;
					const float quick = r.chase > 0.0f ? up : down;
					mine = rate + (quick - rate) * std::clamp(rest / 0.10f, 0.30f, 1.0f);
					if (rest < 0.012f || (was < 0.3f && rest > 0.7f)) {
						r.met = true;
						r.metAt = t;
					}
				}
				if (!first) r.phase += dt * mine;
				const float with_ = r.keep * Smooth01(s.moves);
				if (!r.met && with_ > 0.0f && Sample(c, r.path.c_str(), Part(r.phase) * r.length * 0.9995f, tl_own)) {
					const bool both = seen && Sample(c, r.path.c_str(), game * r.length * 0.9995f, tl_game);
					const float near_ = Smooth01((0.16f - std::min(ahead, 1.0f - ahead)) / 0.14f);
					stride = &st;
					with = with_;
					for (std::int32_t i = 1; i < c.numBones; ++i) {
						if (!both) {
							tl_out[i] = r.arm[i] >= 0 ? pose[i] : Mix(pose[i], tl_own[i], with);
							continue;
						}
						const Bone moved{ Norm(Mul(pose[i].q, Mul(Conj(tl_game[i].q), tl_own[i].q))), Add(pose[i].t, Sub(tl_own[i].t, tl_game[i].t)) };
						bool leg = i == c.rig.com || i == c.rig.pelvis;
						for (int f = 0; f < 2; ++f) leg = leg || i == c.rig.thigh[f] || i == c.rig.calf[f] || i == c.rig.foot[f] || i == c.rig.toe[f];
						tl_out[i] = Mix(pose[i], leg ? Mix(tl_own[i], moved, near_) : moved, with);
					}
				}
			}
			std::array<V3, 2> outToe{};
			Leg from[2]{}, mid[2]{}, to[2]{};
			if (!Toes(tl_out, c.rig, outToe)) return false;
			for (int f = 0; f < 2; ++f) {
				if (!FindLeg(tl_base, c.rig, f, from[f]) || !FindLeg(tl_roll, c.rig, f, mid[f]) || !FindLeg(tl_out, c.rig, f, to[f])) return false;
			}
			for (std::int32_t i = 1; i < c.numBones; ++i) {
				if (Kept(c, i, holds) || !Sound(c.pose[i])) continue;
				pose[i] = Mix(Mix(tl_base[i], tl_roll[i], in), tl_out[i], out);
			}

			bool left = false;
			for (int f = 0; f < 2; ++f) {
				auto& foot = r.foot[f];
				const auto* stands = clip.stands[f];
				const int count = clip.count[f];
				const V3 sole = tl_roll[c.rig.toe[f]].t;
				const Q4 footQ = Slerp(Slerp(from[f].q, mid[f].q, in), to[f].q, out);
				if (first) {
					foot.from = baseToe[f];
					const float high = std::min(std::abs(baseToe[f].z), std::abs(baseToe[f].z - ground(baseToe[f])));
					foot.stands = high < 2.5f;
					foot.on = world(baseToe[f]);

					const V3 way = Turned(s.dir, -yaw);
					foot.early = foot.stands && f == clip.lead && Dot(baseToe[f], way) > Dot(Turned(kStance[f], WrapPi(s.faceTo - yaw)), way) + 12.0f ? 0.035f : 0.0f;
				}
				V3 goal = Lerp(Lerp(baseToe[f], clipToe[f], in), outToe[f], out);
				const V3 plain = goal;
				const float high = std::max(0.0f, goal.z - ground(goal));
				const auto leave = [&](int stage) {
					foot.stage = stage;
					foot.at = t;
					foot.off = Sub(world(goal), world(plain));
					foot.stands = false;
				};
				if (free > 0.0f && foot.stage < 3) {
					if (foot.stands) goal = lifted(own(foot.on), 0.0f);
					leave(3);
				}
				if (foot.stage == 0) {
					const float lift = std::max(0.0f, foot.from.z - ground(foot.from));
					if (!foot.stands && stands[0].to > 0.12f) {
						const float u = std::min(1.0f, since / 0.10f);
						if (foot.landings == 0) {
							foot.landings = -1;
							foot.on = Add(world(Turned(kStance[f], WrapPi(s.faceTo - yaw))), Scale(s.dir, 0.085f * Len(s.had)));
						}
						const V3 there = own(foot.on);
						goal = Lerp(foot.from, there, Smooth01(u / 0.88f));
						goal = lifted(goal, lift * (1.0f - Smooth01(u)) + 4.0f * std::sin(kPi * u));
						if (u >= 1.0f) {
							foot.stands = true;
							foot.landings = 0;
							goal = lifted(there, 0.0f);
						}
					} else if (foot.stands) {
						goal = own(foot.on);
						goal.z = std::lerp(foot.from.z, ground(goal) + std::min(high, 8.0f) * Smooth01((t - stands[0].to + 0.05f) / 0.05f), Smooth01(since / 0.08f));
						const float far_ = Len(Sub(goal, mid[f].hip)) / (mid[f].length + 8.0f);
						if (t > stands[0].to - foot.early || (far_ > 0.84f && t > 0.03f)) leave(1);
					} else {
						foot.stage = 1;
						foot.at = -1.0f;
					}
				}
				if (foot.stage == 1) {
					const V3 off = Turned(foot.off, -yaw);
					goal = Add(plain, Scale(off, 1.0f - Smooth01((t - foot.at) / 0.10f)));
					const float apart = std::max(std::hypot(off.x, off.y), t < 0.20f ? std::hypot(clipToe[f].x - foot.from.x, clipToe[f].y - foot.from.y) : 0.0f);
					goal.z += std::min(7.0f, 0.18f * apart) * std::sin(kPi * std::clamp((t - foot.at + 0.012f) / 0.13f, 0.0f, 1.0f));
					int landed = 0;
					float until = 9.0f;

					const auto rest = [&] { return Add(world(toe0[f]), Scale(s.dir, clip.Left(t) * (s.part < 0.85f ? s.part : 1.0f))); };
					if (const auto& last = stands[count - 1]; !goes && last.to > 2.0f && last.from > 0.05f && t > last.from - 0.10f) {
						const V3 there = own(rest());
						const float u = Smooth01((t - last.from + 0.10f) / 0.10f);
						goal.x = std::lerp(goal.x, there.x, u);
						goal.y = std::lerp(goal.y, there.y, u);
					}
					for (int k = 0; k < count; ++k) {
						if (stands[k].from > 0.05f && t >= stands[k].from && !(goes && stands[k].from > 0.72f)) {
							++landed;
							until = stands[k].to;
						}
					}
					if (landed > foot.landings) {
						foot.landings = landed;
						foot.until = until;
						foot.stage = 2;
						foot.stands = true;
						foot.on = !goes && until > 2.0f ? rest() : world(clipToe[f]);
					} else if (goes && out > 0.3f) {
						leave(3);
						foot.off.z = goal.z - plain.z;
						foot.until = -1.0f;
					}
				}
				if (foot.stage == 2) {
					goal = lifted(own(foot.on), t < foot.until && !goes ? std::min(high, 12.0f) * (1.0f - out) : 0.0f);
					const float apart = std::hypot(goal.x - outToe[f].x, goal.y - outToe[f].y);
					const auto& other = r.foot[1 - f];
					const bool busy = other.stage == 3 && t - other.at < 0.20f;
					if (t > foot.until && !(goes && out > 0.3f)) {
						leave(1);
					} else if (stride) {
						const bool lead = f == clip.lead, stretched = Len(Sub(goal, to[f].hip)) > 0.9f * (to[f].length + 8.0f);
						const float gone = Part(stride->off[f] - stride->down[clip.lead]);
						if (lead ? r.phase - 1.0f - stride->down[clip.lead] > gone || stretched : t > 0.625f + late) leave(3);
					} else if (goes ? t > (f == clip.lead ? 0.80f : 0.625f) + late : t > s.End() - 0.04f && (apart < 1.5f || !busy)) {
						leave(3);
						foot.over = !goes && apart >= 1.5f;
					}
				}
				float fade = 1.0f;
				if (foot.stage == 3) {
					const float time = foot.over ? 0.20f : free > 0.0f ? 0.08f : 0.16f, u = std::clamp((t - foot.at) / time, 0.0f, 1.0f);
					const V3 off = Turned(foot.off, -yaw);
					goal = Add(plain, Scale({ off.x, off.y, 0.0f }, 1.0f - Smooth01(u)));
					const float step = foot.over ? std::min(4.0f, 0.3f * std::hypot(off.x, off.y)) * 16.0f * u * u * (1.0f - u) * (1.0f - u) :
						f != clip.lead && goes && free <= 0.0f && foot.until > 0.0f ? 4.0f * std::sin(kPi * std::clamp((t - foot.at) / 0.20f, 0.0f, 1.0f)) : 0.0f;
					goal.z = plain.z + step + foot.off.z * (1.0f - Smooth01(u));
					fade = out >= 0.999f && u >= 1.0f && step <= 0.0f ? 0.0f : 1.0f;
				}
				left = left || foot.stage != 3 || fade > 0.0f;
				goal.z = std::max(goal.z, ground(goal) * std::min(1.0f, in + 0.001f));
				if (fade > 0.0f) {
					const V3 knee = Lerp(Lerp(from[f].knee, mid[f].knee, in), to[f].knee, out);
					PlaceFoot(pose, c.rig, f, Sub(goal, Rot(footQ, sole)), Unit(knee), footQ, 1.0f);
				}

				Xf x{};
				if (Model(pose.data(), c.rig, c.rig.toe[f], x)) {
					const V3 now = world(x.t);
					const bool on = foot.stands && (foot.stage == 0 || foot.stage == 2) && t > 0.02f;
					if (on && foot.stood) foot.slid = std::max(foot.slid, std::hypot(now.x - foot.was.x, now.y - foot.was.y));
					foot.was = now;
					foot.stood = on;
				}
			}
			if (!holds[clip.lead]) {
				Xf x{};
				const bool down = t > 0.195f + late && t < 0.255f + late;
				int hand = -1;
				for (std::int32_t i = 1; i < c.numBones && hand < 0; ++i) {
					if (r.arm[i] == clip.lead && c.grip[clip.lead] && i < std::ssize(*c.grip[clip.lead]) && (*c.grip[clip.lead])[i]) hand = c.rig.parent[i];
				}
				if (hand > 0 && down && Model(pose.data(), c.rig, hand, x)) {
					const V3 now = world(x.t);
					if (r.handDown) r.handSlid = std::max(r.handSlid, std::hypot(now.x - r.hand.x, now.y - r.hand.y));
					r.hand = now;
				}
				r.handDown = down;
			}
			if (t <= 0.785f) r.way77 = std::hypot(here.x - s.lag.x / s.scale - r.began.x, here.y - s.lag.y / s.scale - r.began.y);
			r.shown = pose;
			const bool over = t >= s.End() && out > 0.999f && !left && (r.met || r.phase < 0.0f || with <= 0.001f || r.keep <= 0.0f);
			if (over) {
				static int s_logs = 0;
				if (GetConfig().logDiagnostics && s_logs++ < 120) {
					logger::info("Sneak roll {} over after {:.2f} s{}: {:.0f} units in 0.77 s, feet slid {:.1f} / {:.1f} a picture, hand {:.1f}; {}{}; ground {:.0f} deg{}", clip.name, t, s.aborted ? " (cut short)" : "", r.way77 * s.scale,
						r.foot[0].slid, r.foot[1].slid, r.handSlid, r.phase < 0.0f ? "no stride" : r.path, r.met ? fmt::format(" met the game's step {:+.2f} of one on at {:.2f} s ({:.2f} of its pace)", r.apart, r.metAt, r.pace) : r.phase < 0.0f ? "" : " left early",
						std::atan(std::hypot(s.slope.x, s.slope.y)) / kDeg, s.woken ? fmt::format("; pushed on {}x, he stood still", s.woken) : std::string{});
				}
			}
			return !over;
		}
	}

	void NoteGait(const void* clip, std::string_view lowerName, const std::string& path, float length)
	{
		std::lock_guard lk(g_gaitMutex);
		for (auto& g : g_gaits) {
			if (g.clip == clip) g = {};
		}
		const auto cut = lowerName.rfind('\\');
		const auto name = cut == std::string_view::npos ? lowerName : lowerName.substr(cut + 1);
		if (!(name.starts_with("sneakrun_") || name.starts_with("sneakwalk_")) || name.find("roll") != std::string_view::npos || length < 0.3f) return;
		for (auto& g : g_gaits) {
			if (g.clip) continue;
			g.clip = clip;
			g.path = path;
			g.length = length;
			g.moved = g_move.id;
			return;
		}
	}

	void ForgetGait(const void* clip)
	{
		std::lock_guard lk(g_gaitMutex);
		for (auto& g : g_gaits) {
			if (g.clip == clip) g = {};
		}
	}

	bool Watches() { return g_watch.load(std::memory_order_relaxed); }

	void MoveGait(const void* clip, float& localTime)
	{
		std::lock_guard lk(g_gaitMutex);
		for (auto& g : g_gaits) {
			if (g.clip != clip) continue;
			if (g.moved == g_move.id) return;
			g.moved = g_move.id;
			if (g.seen < 0.0f) return;
			const float phase = localTime / g.length + g_move.by;
			localTime = (phase - std::floor(phase)) * g.length;
			g.phase = phase - std::floor(phase);
			return;
		}
	}

	void SeeGait(const void* clip, float localTime)
	{
		const State s = Read();
		std::lock_guard lk(g_gaitMutex);
		for (auto& g : g_gaits) {
			if (g.clip != clip) continue;
			const float phase = localTime / g.length - std::floor(localTime / g.length), dt = s.t - g.seen;
			if (g.seen < 0.0f || dt < 0.0f || dt > 0.1f) g.rate = 1.0f / g.length;
			else if (dt > 0.001f) g.rate = std::lerp(g.rate, std::clamp(Gap(phase - g.phase) / dt, 0.0f, 3.0f / g.length), 0.15f);
			g.phase = phase;
			g.seen = s.t;
			return;
		}
	}

	void ApplyPose(const PoseContext& c)
	{
		State s = Read();
		auto& p = g_pose;
		const auto finish = [&] {
			static int s_logs = 0;
			if (GetConfig().logDiagnostics && s.roll < 0 && s_logs++ < 120) logger::info("Sneak roll: feet back in the game's stride after {:.2f} s{}{}", s.t, s.aborted ? ", cut short" : "", p.drag > 1.0f ? fmt::format(", dragged {:.0f} units", p.drag) : std::string{});
			p.on = false;
			g_watch.store(false, std::memory_order_relaxed);
			std::lock_guard lk(g_mutex);
			if (g_state.token == p.token) g_state.active = false;
		};
		const auto leave = [&] {
			p.on = false;
			g_watch.store(false, std::memory_order_relaxed);
		};
		if (!s.active) {
			p.on = false;
			g_watch.store(false, std::memory_order_relaxed);
			return;
		}
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (c.busy || !c.rig.Valid() || !pc) {
			p.on = false;
			for (auto& f : p.foot) f = {};
			return;
		}
		if (thread_local std::vector<Bone> tl_there; s.roll >= 0 && p.token != s.token && !Sample(c, s.Roll().free, 0.0f, tl_there)) {
			if (!g_missing[s.roll].exchange(true)) logger::warn("Sneak roll: {} is not loaded yet, this time the old roll is used", s.Roll().free);
			s.roll = -1;
			s.faceTo = s.faceFrom + WrapPi(std::atan2(s.dir.x, s.dir.y) - s.faceFrom);
			std::lock_guard lk(g_mutex);
			if (g_state.token == s.token) {
				g_state.roll = -1;
				g_state.faceTo = s.faceTo;
			}
		}

		if (s.roll >= 0) s.dt = std::clamp(RE::GetSecondsSinceLastFrame(), 0.0001f, 0.1f);
		const float t = s.t + s.dt, w = s.Weight(t), yaw = pc->GetAngleZ() + s.yawSpeed * s.dt;
		thread_local std::vector<Bone> tl_pose, tl_roll;
		Load(c.pose, c.numBones, tl_pose);
		std::array<V3, 2> shown{};
		if (!Toes(tl_pose, c.rig, shown)) return;
		const V3 was = p.at;
		V3 moves{ s.gameX, s.gameY, 0.0f };
		if (s.roll >= 0 && (s.t < 0.70f + s.Late() || s.moves <= 0.99f)) moves = Scale(s.Own(s.t + 0.5f * s.dt), s.scale);
		if (s.roll >= 0) moves = Scale(moves, s.part + std::max(0.0f, 1.0f - s.part) * s.held);
		p.at = Scale({ s.at.x + s.lag.x + moves.x * s.dt, s.at.y + s.lag.y + moves.y * s.dt, 0.0f }, 1.0f / s.scale);
		const bool first = p.token != s.token, before = p.on && s.again;
		if (p.token != s.token) {
			const bool again = p.on && s.again;
			p.token = s.token;
			p.on = true;
			p.last = t - s.dt;
			p.moves = 0;
			p.movedAt = -1.0f;
			p.drag = 0.0f;
			if (!again) {
				for (auto& f : p.foot) f = {};
			}
			{
				std::lock_guard lk(g_gaitMutex);
				for (auto& g : g_gaits) g.seen = -1.0f;
			}
			g_watch.store(true, std::memory_order_relaxed);
			if (s.roll >= 0 && s.t > 0.15f) {
				leave();
				return;
			}
			const float stretch = Stretch(c, kLength);
			const bool sampled = Sample(c, kClip, s.At(0.0f) * stretch, tl_roll);
			static float s_told = 1.0f;
			if (stretch != s_told && s.roll < 0) logger::info("Sneak roll: {} is {:.2f} s long, the game's {:.2f}: another mod's roll, played over VPC's time", kClip, c.length, kLength);
			if (s.roll < 0) s_told = stretch;
			if (GetConfig().logDiagnostics && s.roll < 0) logger::info("Sneak roll: {} on the final pose, {}{}", kClip, sampled ? "sampled" : "not loaded yet (he slides in the crouch)", again ? ", out of the roll before it" : "");
		} else if (!p.on) {
			return;
		} else if (Len(Sub(p.at, was)) > 60.0f) {
			for (auto& f : p.foot) f = {};
		}
		const float dt = std::clamp(t - p.last, 0.0f, 0.1f);
		p.last = t;
		if (s.roll >= 0) {
			for (auto& f : p.foot) f = {};
			if (!first && Len(Sub(p.at, was)) > 60.0f) {
				leave();
				return;
			}
			bool holds[2]{ c.holds[0], c.holds[1] };
			if (c.bow == 1) holds[0] = true, holds[1] = false;
			if (c.bow == 2) holds[1] = true;
			if (!ApplyRoll(c, s, tl_pose, shown, t, dt, yaw, first, before)) t >= s.End() ? finish() : leave();
			for (std::int32_t i = 1; i < c.numBones; ++i) {
				if (!Kept(c, i, holds) && Sound(c.pose[i])) Store(tl_pose[i], c.pose[i]);
			}
			return;
		}
		if (w > 0.999f && s.gait > 20.0f) MatchStride(c, s, t, shown);

		Leg leg[2]{};
		bool legs = FindLeg(tl_pose, c.rig, 0, leg[0]) && FindLeg(tl_pose, c.rig, 1, leg[1]);
		if (w > 0.001f) {
			if (!Sample(c, kClip, s.At(t) * Stretch(c, kLength), tl_roll)) return;

			const float turn = WrapPi(s.Face(t) - yaw) * (1.0f - s.Out(t)) * (s.aborted ? w : 1.0f);
			TurnBody(tl_roll, c.rig, turn);
			TurnBody(tl_pose, c.rig, turn);
			Leg from[2]{}, to[2]{};
			for (int f = 0; f < 2; ++f) {
				legs = legs && FindLeg(tl_pose, c.rig, f, from[f]) && FindLeg(tl_roll, c.rig, f, to[f]);
				leg[f] = { Lerp(from[f].at, to[f].at, w), Lerp(from[f].knee, to[f].knee, w), {}, Slerp(from[f].q, to[f].q, w) };
			}
			for (std::int32_t i = 1; i < c.numBones; ++i) {
				if (Kept(c, i) || !Sound(c.pose[i])) continue;
				tl_pose[i] = { Slerp(tl_pose[i].q, tl_roll[i].q, w), Lerp(tl_pose[i].t, tl_roll[i].t, w) };
			}
		}
		if (legs) {
			const float mixed = w > 0.0f ? Smooth01(std::min(w, 1.0f - w) / 0.10f) * (s.aborted ? 1.0f - Smooth01((t - s.abortAt) / 0.05f) : 1.0f) : 0.0f;
			std::array<V3, 2> toe{};
			for (int f = 0; f < 2; ++f) {
				if (mixed > 0.0f) PlaceFoot(tl_pose, c.rig, f, leg[f].at, leg[f].knee, leg[f].q, mixed);
			}
			V3 add[2]{};
			Xf com{};
			const float hips = Model(tl_pose.data(), c.rig, c.rig.com, com) ? com.t.z : 0.0f;
			if (Toes(tl_pose, c.rig, toe) && FindLeg(tl_pose, c.rig, 0, leg[0]) && FindLeg(tl_pose, c.rig, 1, leg[1])) {
				const bool left = StandFeet(c, s, t, dt, yaw, hips, w, toe, leg, add);
				for (int f = 0; f < 2; ++f) {
					if (w > 0.0f) add[f].z = std::max(add[f].z, -toe[f].z);
					const float share = Smooth01(Len(add[f]) / 1.5f);
					if (share <= 0.0f || !FindLeg(tl_pose, c.rig, f, leg[f])) continue;
					PlaceFoot(tl_pose, c.rig, f, Add(leg[f].at, add[f]), leg[f].knee, leg[f].q, share);
				}
				if (t > s.End() && w <= 0.001f && !left) finish();
			}
		}
		for (std::int32_t i = 1; i < c.numBones; ++i) {
			if (!Kept(c, i) && Sound(c.pose[i])) Store(tl_pose[i], c.pose[i]);
		}
		g_roll.shown = tl_pose;
	}

	namespace
	{
		constexpr float kEyeHeight[][2]{ { 0.0f, 0.0f }, { 0.08f, -4.0f }, { 0.16f, -16.0f }, { 0.24f, -26.0f }, { 0.32f, -30.0f }, { 0.42f, -28.0f }, { 0.52f, -20.0f }, { 0.62f, -11.0f }, { 0.72f, -4.0f }, { 0.82f, 0.0f } };
		constexpr float kEyeNod[][2]{ { 0.0f, 0.0f }, { 0.10f, -6.0f }, { 0.20f, -10.0f }, { 0.30f, -4.0f }, { 0.40f, 4.0f }, { 0.50f, 6.0f }, { 0.62f, 2.0f }, { 0.75f, 0.0f } };
		constexpr float kEyeLean[][2]{ { 0.0f, 0.0f }, { 0.10f, 3.0f }, { 0.22f, 7.0f }, { 0.34f, 5.0f }, { 0.50f, 1.0f }, { 0.62f, 0.0f } };

		template <std::size_t N>
		float Along(const float (&keys)[N][2], float at)
		{
			if (at <= keys[0][0]) return keys[0][1];
			for (std::size_t i = 0; i + 1 < N; ++i) {
				if (at > keys[i + 1][0]) continue;
				const auto slope = [&](std::size_t k) { return k == 0 || k + 1 == N ? 0.0f : (keys[k + 1][1] - keys[k - 1][1]) / (keys[k + 1][0] - keys[k - 1][0]); };
				const float h = keys[i + 1][0] - keys[i][0], u = (at - keys[i][0]) / h, v = 1.0f - u;
				return keys[i][1] * (1.0f + 2.0f * u) * v * v + slope(i) * h * u * v * v + keys[i + 1][1] * u * u * (3.0f - 2.0f * u) - slope(i + 1) * h * u * u * v;
			}
			return keys[N - 1][1];
		}
	}

	void ApplyEye(const PoseContext& c, std::int16_t eye, std::int16_t look)
	{
		const State s = Read();
		if (!s.active || c.busy || eye <= 0 || eye >= c.numBones) return;
		const float t = s.t + s.dt, w = s.Weight(t);
		if (w <= 0.001f) return;
		thread_local std::vector<Bone> tl_roll, tl_first;
		if (!Sample(c, kClip, (s.roll >= 0 ? t / s.Roll().length * kLength1P * 0.999f : s.At(t) / kLength * kLength1P) * Stretch(c, kLength1P), tl_roll) || !Sample(c, kClip, 0.0f, tl_first)) return;

		V3 move = Scale(Sub(tl_roll[eye].t, tl_first[eye].t), w);
		Q4 nod = Slerp(Q4{}, Norm(Mul(Conj(tl_first[eye].q), tl_roll[eye].q)), w);
		if (s.roll >= 0) {
			const float at = t * kRollLength / s.Roll().length, still = s.aborted ? 1.0f - Smooth01((t - s.abortAt) / 0.12f) : 1.0f;
			move = { 0.0f, 0.0f, still * Along(kEyeHeight, at) };
			nod = Mul(AxisAngle({ 1.0f, 0.0f, 0.0f }, still * Along(kEyeNod, at) * kDeg), AxisAngle({ 0.0f, 1.0f, 0.0f }, still * (s.Roll().lead == 1 ? 1.0f : -1.0f) * Along(kEyeLean, at) * kDeg));
		}
		for (std::int32_t i = 1; i < c.numBones; ++i) {
			if (i == eye || i == look || Kept(c, i) || !Sound(c.pose[i])) continue;
			const Bone live = Load(c.pose[i]);
			Store({ Slerp(live.q, tl_roll[i].q, w), Lerp(live.t, tl_roll[i].t, w) }, c.pose[i]);
		}
		Bone at = Load(c.pose[eye]);
		Store({ Norm(Mul(at.q, nod)), Add(at.t, move) }, c.pose[eye]);
		if (look > 0 && look < c.numBones) {
			at = Load(c.pose[look]);
			Store({ at.q, Add(at.t, move) }, c.pose[look]);
		}
	}
}
