// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "player_step.h"

#include "config.h"
#include "dodge_sneak.h"
#include "dual_mounted.h"
#include "havok_pose_engine.h"
#include "offsets.h"
#include "tdm_builtin.h"

namespace VPC::PlayerStep
{
	namespace
	{
		using namespace StepCore;
		using Clock = std::chrono::steady_clock;

		struct StepClip
		{
			const char* path;
			float angle;
			int foot;
			float lands;
			float far_[21];
		};

		constexpr StepClip kClips[]{
#include "step_clips.inc"
#include "dodge3_clips.inc"
		};
		constexpr int kForward = 0, kForwardMirrored = 8;

		constexpr int kMixed = 9, kHop = 11, kMixedEnd = 14;
		static_assert(std::size(kClips) == kMixedEnd);
		constexpr float kRollWithin = 60.0f;
		constexpr float kForwardRate = 0.835f;
		constexpr float kClipLength = 20.0f / 30.0f;
		constexpr float kStops = 17.0f / 30.0f;
		constexpr float kIn = 0.10f;
		constexpr float kOnBefore = 0.12f, kOn = 0.24f;
		constexpr float kOnSpeed = 380.0f;
		constexpr float kOutFrom = 0.42f, kOut = 0.26f;
		constexpr float kTurnMax = 8.2f, kTurnOmega = 16.0f;

		float ClipSpeed(const StepClip& c, float at)
		{
			const auto knot = [&](int i) { return i <= 0 || i >= 20 ? 0.0f : (c.far_[i + 1] - c.far_[i - 1]) * 15.0f; };
			const float x = std::clamp(at, 0.0f, kClipLength) * 30.0f;
			const int i = std::min(19, static_cast<int>(x));
			return std::lerp(knot(i), knot(i + 1), x - static_cast<float>(i));
		}

		int NearestClip(float angle, float& rest, int from = 0, int to = 8)
		{
			int best = from;
			rest = 10.0f;
			for (int i = from; i < to; ++i) {
				const float off = WrapPi(angle - kClips[i].angle * kDeg);
				if (std::abs(off) < std::abs(rest)) {
					rest = off;
					best = i;
				}
			}
			return best;
		}

		struct State
		{
			std::uint32_t token{ 0 };
			std::uint32_t generation{ 0 };
			bool active{ false };
			bool abort{ false };
			int clip{ 0 };
			float skip{ 0.0f };
			float t{ 0.0f }, dt{ 0.016f };
			V3 rest0{};
			V3 dir{ 0.0f, 1.0f, 0.0f };
			float faceFrom{ 0.0f }, faceTo{ 0.0f };
			float go{ 0.0f };
			bool goHeld{ false };
			float scale{ 1.0f };
			float blocked{ 1.0f };
			float yawGoal{ 0.0f }, yawSpeed{ 0.0f }, yaw{ 0.0f };
			bool turning{ false };
			RE::NiPoint3 at{};
			float gameX{ 0.0f }, gameY{ 0.0f };

			V3 way{ 0.0f, 1.0f, 0.0f };
			float runSpeed{ 0.0f };
			float align{ 1.0f };

			const StepClip& Clip() const { return kClips[clip]; }
			float onFrom{ 0.38f };
			float Rate() const { return clip == kForward || clip == kForwardMirrored ? kForwardRate : 1.0f; }
			float ClipAt(float when) const { return skip + when * Rate(); }
			float When(float clipAt) const { return (clipAt - skip) / Rate(); }
			float Speed(float clipAt) const { return ClipSpeed(Clip(), clipAt) * Rate(); }
			float OnFrom() const { return When(onFrom); }
			float Free() const { return clip >= kHop ? 0.40f : 0.36f; }
		};
		std::mutex g_mutex;
		State g_state;

		float g_turnSpeed{ 0.0f };
		bool g_turnOurs{ false };

		State Read()
		{
			std::lock_guard lk(g_mutex);
			return g_state;
		}

		V3 OwnVelocity(const State& s, float when, float& share)
		{
			const float on = Smooth01(s.go) * Smooth01((when - s.OnFrom()) / kOn);
			const V3 step = Add(Scale(s.dir, s.Speed(s.ClipAt(when))), Scale(s.rest0, 1.0f - Smooth01(when / kIn)));
			share = on * s.align;
			return Lerp(step, Scale(s.way, (s.runSpeed > 1.0f ? s.runSpeed : 370.0f) / s.scale), on);
		}

		float Length(const State& s)
		{
			const float on = s.OnFrom() + kOn + 0.01f, go = s.align > 0.97f ? on : std::max(on, std::min(s.t + 0.05f, 0.85f));
			return std::lerp(s.When(kStops), go, Smooth01(s.go));
		}

		bool MoveInput(RE::PlayerCharacter* pc)
		{
			float x = 0.0f, y = 0.0f;
			auto* controls = RE::ControlMap::GetSingleton();
			return DualMounted::GetRawMoveInput(x, y) && std::hypot(x, y) > 0.22f && pc && controls && controls->IsMovementControlsEnabled();
		}

		bool MoveWay(RE::PlayerCharacter* pc, V3& way)
		{
			float x = 0.0f, y = 0.0f;
			if (!MoveInput(pc) || !DualMounted::GetRawMoveInput(x, y)) return false;
			float yaw = pc->GetAngleZ();
			if (auto* cam = RE::PlayerCamera::GetSingleton(); cam && cam->currentState && cam->IsCurrentState(RE::CameraState::kThirdPerson, RE::CameraState::kVRThirdPerson)) {
				yaw += static_cast<RE::ThirdPersonState*>(cam->currentState.get())->freeRotation.x;
			}
			way = Unit({ std::cos(yaw) * x + std::sin(yaw) * y, std::cos(yaw) * y - std::sin(yaw) * x, 0.0f });
			return true;
		}
	}

	bool Wanted() { return GetConfig().playerDodgeStyle == 1 || GetConfig().playerDodgeStyle == 3; }

	bool Rolls(RE::PlayerCharacter* pc, float dirX, float dirY)
	{
		const int style = GetConfig().playerDodgeStyle;
		if (style != 3 || !pc) return style != 1;
		const auto* st = pc->AsActorState();
		if (st && st->IsSneaking()) return true;
		float front = pc->GetAngleZ(), enemy = 0.0f;
		if (TDMBuiltin::TurnsFreely() && EnemyHeading(pc, enemy)) front = enemy;
		return std::abs(WrapPi(std::atan2(dirX, dirY) - front)) < kRollWithin * kDeg;
	}

	bool Start(RE::PlayerCharacter* pc, float dirX, float dirY, std::uint32_t generation)
	{
		if (!pc) return false;
		auto* root = pc->Get3D(false);
		State s{};
		s.generation = generation;
		s.scale = root ? std::clamp(root->world.scale, 0.2f, 5.0f) : 1.0f;
		s.active = true;
		s.dir = s.way = Unit({ dirX, dirY, 0.0f });
		V3 v0{};
		float vx = 0.0f, vy = 0.0f;
		if (DualMounted::LastGroundVelocity(vx, vy) > 5.0f && std::isfinite(vx) && std::isfinite(vy)) v0 = Scale({ vx, vy, 0.0f }, 1.0f / s.scale);
		if (const float speed = Len(v0); speed > 600.0f) v0 = Scale(v0, 600.0f / speed);
		s.goHeld = MoveInput(pc);
		s.go = s.goHeld ? 1.0f : 0.0f;
		s.yaw = pc->GetAngleZ();
		s.at = pc->GetPosition();
		const float heading = std::atan2(s.dir.x, s.dir.y);
		float enemy = 0.0f;
		const bool free = TDMBuiltin::TurnsFreely(), faces = free && EnemyHeading(pc, enemy);
		float rest = 0.0f;
		const bool mixed = GetConfig().playerDodgeStyle == 3;
		s.clip = NearestClip(WrapPi(heading - (faces ? enemy : s.yaw)), rest, mixed ? kMixed : 0, mixed ? kMixedEnd : 8);

		static bool s_left = false;
		const bool forward = s.clip == kForward;
		if (forward && s_left) s.clip = kForwardMirrored;
		if (!PoseEngine::DodgeClipsThere(pc, -1, false, s.Clip().path)) return false;
		if (forward) s_left = !s_left;
		s.onFrom = s.Clip().lands - kOnBefore;
		for (float at = 0.25f; at < s.onFrom; at += 1.0f / 120.0f) {
			if (s.Speed(at) < kOnSpeed) s.onFrom = at;
		}
		s.faceFrom = s.yaw;
		s.faceTo = s.yaw + WrapPi(heading - kClips[s.clip].angle * kDeg - s.yaw);
		s.yawGoal = faces ? enemy : free ? s.faceTo : s.yaw;

		if (const float along = Dot(v0, s.dir); along > 60.0f) {
			while (s.skip < 0.20f && ClipSpeed(s.Clip(), s.skip + 1.0f / 120.0f) < std::min(0.8f * along, 480.0f)) s.skip += 1.0f / 120.0f;
		}
		s.rest0 = Sub(v0, Scale(s.dir, s.Speed(s.skip)));
		g_turnSpeed = 0.0f;
		g_turnOurs = false;
		{
			std::lock_guard lk(g_mutex);
			s.token = g_state.token + 1;
			g_state = s;
		}
		if (GetConfig().logDiagnostics) {
			logger::info("Step: {:.0f} deg from his front, from {:.0f} u/s, movement {}, {}; {} from {:.2f} s, turned {:.0f} deg", WrapPi(heading - s.yaw) / kDeg, Len(v0), s.goHeld ? "held" : "not held",
				faces ? fmt::format("turns {:.0f} deg to an enemy", WrapPi(enemy - s.yaw) / kDeg) : "keeps his heading", s.Clip().path, s.skip, rest / kDeg);
		}
		return true;
	}

	void Tick(RE::PlayerCharacter* pc, float dt)
	{
		std::lock_guard lk(g_mutex);
		auto& s = g_state;
		if (!s.active || !pc) return;
		const auto at = pc->GetPosition();

		float share = 0.0f;
		const V3 v = OwnVelocity(s, s.t, share);
		const float want = Len(v) * s.scale * dt;
		if (s.t > 0.04f && share < 0.5f && want > 0.5f) {
			const float got = ((at.x - s.at.x) * v.x + (at.y - s.at.y) * v.y) / std::max(1.0f, Len(v));
			s.blocked += (std::clamp(got / want, 0.05f, 1.0f) - s.blocked) * (1.0f - std::exp(-dt / 0.04f));
		}
		s.at = at;
		s.dt = dt;
		s.t += dt;
		s.goHeld = MoveInput(pc);
		s.go = std::clamp(s.go + (s.goHeld ? dt : -dt) / 0.12f, 0.0f, 1.0f);
		const float yaw = pc->GetAngleZ();
		s.yawSpeed = dt > 0.0f ? std::clamp(WrapPi(yaw - s.yaw) / dt, -12.0f, 12.0f) : 0.0f;
		s.yaw = yaw;
		if (s.t > s.OnFrom() - 0.05f && s.go > 0.0f) {
			if (V3 way{}; MoveWay(pc, way)) {
				const float have = std::atan2(s.way.x, s.way.y), turn = std::clamp(WrapPi(std::atan2(way.x, way.y) - have), -8.0f * dt, 8.0f * dt);
				s.way = { std::sin(have + turn), std::cos(have + turn), 0.0f };
			}
		}
		if (const float game = Dodge::BlendGameSpeed(); game > 0.0f && s.go > 0.5f) s.runSpeed = std::max(60.0f, game);
		if (g_turnOurs) s.align = 1.0f - Smooth01((std::abs(WrapPi(yaw - std::atan2(s.way.x, s.way.y))) / kDeg - 8.0f) / 45.0f);
		else {
			s.yawGoal = yaw;
			s.align = 1.0f;
		}
		g_turnOurs = false;
		DualMounted::LastGroundVelocity(s.gameX, s.gameY);
		if (s.t > 2.0f) s.active = false;
	}

	void Abort()
	{
		std::lock_guard lk(g_mutex);
		g_state.abort = true;
	}

	void Reset()
	{
		std::lock_guard lk(g_mutex);
		g_state.active = false;
	}

	float Duration()
	{
		return Length(Read());
	}

	float LandsAt()
	{
		const auto s = Read();
		return std::max(0.20f, s.When(s.Free()));
	}

	void Velocity(float& x, float& y, float& gameShare)
	{
		const auto s = Read();
		float share = 0.0f;
		const V3 v = OwnVelocity(s, s.t, share);
		x = v.x * s.scale;
		y = v.y * s.scale;
		gameShare = share > 0.0f || (s.go > 0.0f && s.t > 0.10f) ? share : -1.0f;
	}

	bool EnemyHeading(RE::PlayerCharacter* pc, float& yaw)
	{
		const auto& cfg = GetConfig();
		auto* st = pc ? pc->AsActorState() : nullptr;
		auto* lists = RE::ProcessLists::GetSingleton();
		if (!cfg.stepFaceEnemy || !st || !lists || !st->IsWeaponDrawn() || !pc->IsInCombat()) return false;
		const auto from = pc->GetPosition();
		const float now = pc->GetAngleZ();
		float best = 1.0e9f;
		for (auto& h : lists->highActorHandles) {
			const auto ptr = h.get();
			auto* a = ptr.get();
			if (!a || a == pc || a->IsDead() || !a->Is3DLoaded() || a->IsPlayerTeammate() || !a->IsHostileToActor(pc)) continue;
			const auto to = a->GetPosition() - from;
			const float dist = std::hypot(to.x, to.y);
			if (dist < 20.0f || dist > 700.0f || std::abs(to.z) > 200.0f) continue;
			const float heading = std::atan2(to.x, to.y), off = std::abs(WrapPi(heading - now));
			if (off > 100.0f * kDeg) continue;
			const float score = dist * (1.0f + off / kPi);
			if (score < best) {
				best = score;
				yaw = heading;
			}
		}
		return best < 1.0e9f;
	}

	bool Turn(float yaw, bool hasWanted, float wanted, bool attacking, float dt, float& next)
	{
		std::lock_guard lk(g_mutex);
		auto& s = g_state;
		if (!s.active || s.abort || (attacking && s.t > s.When(s.Free()))) return false;

		if (s.t >= Length(s) && !(s.turning && hasWanted && s.t < 1.0f && std::abs(WrapPi(wanted - yaw)) > 1.0f * kDeg)) return false;
		if (s.go > 0.5f && hasWanted) {
			const float wide = Smooth01((std::abs(WrapPi(wanted - s.yaw)) / kDeg - 60.0f) / 90.0f);
			if (s.t > s.OnFrom() - 0.08f * wide || s.turning) {
				s.turning = true;
				s.yawGoal = wanted;
			}
		}

		const float x = kTurnOmega * std::clamp(dt, 0.0f, 0.05f), decay = 1.0f / (1.0f + x + 0.48f * x * x + 0.235f * x * x * x), most = kTurnMax * 2.0f / kTurnOmega;
		const float change = std::clamp(WrapPi(yaw - s.yawGoal), -most, most), temp = (g_turnSpeed + kTurnOmega * change) * std::clamp(dt, 0.0f, 0.05f);
		g_turnSpeed = (g_turnSpeed - kTurnOmega * temp) * decay;
		next = WrapPi((yaw - change) + (change + temp) * decay);
		g_turnOurs = true;
		return true;
	}

	bool Running(std::uint32_t& token, float& when)
	{
		const auto s = Read();
		token = s.token;
		when = s.t;
		return s.active && !s.abort;
	}

	bool PoseActive() { return Read().active; }

	namespace
	{
		struct RunClip
		{
			std::string path;
			float angle{ 0.0f };
			float phase{ 0.0f }, length{ 0.0f };
			Clock::time_point at{};
		};
		std::mutex g_runMutex;
		std::array<RunClip, 8> g_runs;

		struct Stride
		{
			std::string path;
			float down[2]{ 0.0f, 0.5f };
			float speed{ 350.0f };
			std::array<bool, 48> stands{};
			bool ok{ false };
		};
		std::vector<Stride> g_strides;

		struct Pose
		{
			std::uint32_t token{ 0 };
			bool on{ false };
			std::vector<std::uint8_t> part;
			std::vector<Bone> shown;
			std::string path;
			float length{ 0.0f }, phase{ -1.0f }, down{ 0.0f };
			float yaw{ 0.0f }, turned{ 0.0f };
			float angle{ 0.0f };
			float goal{ 0.0f };
			float turnOn{ 0.0f }, run{ 0.0f }, leave{ 0.0f }, cutUp{ 0.0f }, cutLow{ 0.0f }, guard{ 0.0f };
			bool turns{ false }, leaving{ false }, cutting{ false }, swing{ false }, calm{ false }, go{ false };
			const char* why{ "" };
			float last{ 0.0f };
			int moved{ 0 }, frames{ 0 };
		};
		Pose g_pose;

		Bone Load(const RE::hkQsTransform& x)
		{
			const auto& q = x.rotation.vec.quad.m128_f32;
			const auto& t = x.translation.quad.m128_f32;
			return { { q[0], q[1], q[2], q[3] }, { t[0], t[1], t[2] } };
		}

		void Load(const RE::hkQsTransform* from, std::int32_t n, std::vector<Bone>& to)
		{
			to.resize(n);
			for (std::int32_t i = 0; i < n; ++i) {
				to[i] = Load(from[i]);
				to[i].q = Norm(to[i].q);
			}
		}

		bool Sample(const PoseContext& c, const char* path, float time, std::vector<Bone>& out)
		{
			thread_local std::vector<RE::hkQsTransform> tl_raw;
			tl_raw.assign(c.pose, c.pose + c.numBones);
			if (!c.sample || !c.sample(path, time, tl_raw.data())) return false;
			Load(tl_raw.data(), c.numBones, out);
			return true;
		}

		const Stride& FindStride(const PoseContext& c, const std::string& path, float length)
		{
			for (const auto& s : g_strides) {
				if (s.path == path) return s;
			}
			Stride s{ path };
			constexpr int kPhases = 48;
			float z[2][kPhases]{};
			V3 toe[2][kPhases]{};
			bool ok = length > 0.3f && length < 2.5f;
			std::vector<Bone> pose;
			for (int i = 0; ok && i < kPhases; ++i) {
				ok = Sample(c, path.c_str(), length * static_cast<float>(i) / kPhases, pose);
				for (int f = 0; ok && f < 2; ++f) {
					Xf at{};
					ok = Model(pose.data(), c.rig, c.rig.foot[f], at);
					z[f][i] = at.t.z;
					ok = ok && Model(pose.data(), c.rig, c.rig.toe[f], at);
					toe[f][i] = at.t;
				}
			}
			for (int f = 0; ok && f < 2; ++f) {
				const float low = *std::min_element(z[f], z[f] + kPhases) + 2.5f;
				int best = -1, longest = 0;
				for (int i = 0; i < kPhases; ++i) {
					if (z[f][i] > low) continue;
					int air = 0;
					while (air < kPhases && z[f][(i - 1 - air + 2 * kPhases) % kPhases] > low) ++air;
					if (air > longest) {
						longest = air;
						best = i;
					}
				}
				ok = best >= 0 && longest >= 6;
				if (ok) s.down[f] = static_cast<float>(best) / kPhases;
			}
			float way = 0.0f, time = 0.0f;
			for (int f = 0; ok && f < 2; ++f) {
				float low = 1.0e9f;
				for (const auto& x : toe[f]) low = std::min(low, x.z);
				for (int i = 0; i < kPhases; ++i) {
					const V3 &a = toe[f][i], &b = toe[f][(i + 1) % kPhases];
					if (a.z > low + 1.5f || b.z > low + 1.5f) continue;
					s.stands[i] = true;
					way += std::hypot(b.x - a.x, b.y - a.y);
					time += length / kPhases;
				}
			}
			if (time > 0.05f) s.speed = std::clamp(way / time, 100.0f, 800.0f);
			const float apart = std::abs(s.down[0] - s.down[1]);
			s.ok = ok && apart > 0.25f && apart < 0.75f;
			if (GetConfig().logDiagnostics) logger::info("Step: {} ({:.2f} s), left foot down at {:.2f}, right at {:.2f}, {:.0f} u/s{}", path, length, s.down[0], s.down[1], s.speed, s.ok ? "" : " (not used)");
			if (g_strides.size() > 64) g_strides.clear();
			return g_strides.emplace_back(std::move(s));
		}

		float Gap(float p) { return p - std::floor(p + 0.5f); }

		bool PickRun(float way, RunClip& out)
		{
			std::lock_guard lk(g_runMutex);
			const auto now = Clock::now();
			float best = 50.0f * kDeg;
			bool found = false;
			for (const auto& r : g_runs) {
				if (r.path.empty() || now - r.at > std::chrono::milliseconds(60)) continue;
				const float off = std::abs(WrapPi(way - r.angle));
				if (off < best) {
					best = off;
					out = r;
					found = true;
				}
			}
			if (!found) {
				const auto& r = g_runs[0];
				if (!r.path.empty() && now - r.at <= std::chrono::milliseconds(60)) {
					out = r;
					found = true;
				}
			}
			return found;
		}

		bool RunPhase(const Pose& p, float& phase)
		{
			std::lock_guard lk(g_runMutex);
			for (const auto& r : g_runs) {
				if (r.path == p.path && Clock::now() - r.at < std::chrono::milliseconds(60)) {
					phase = r.phase;
					return true;
				}
			}
			return false;
		}

		void Parts(const Rig& rig, std::vector<std::uint8_t>& part)
		{
			part.assign(rig.n, 0);
			const int arm[2]{ rig.parent[rig.upperArm[0]], rig.parent[rig.upperArm[1]] };
			for (int i = 1; i < rig.n; ++i) {
				if (const int up = rig.parent[i]; up >= 0 && up < i) part[i] = part[up];
				if (i == rig.com) part[i] = 1;
				else if (i == rig.spine[0]) part[i] = 2;
				else if (i == arm[0] || i == arm[1]) part[i] = 3;
			}
		}

		Bone Mix(const Bone& a, const Bone& b, float w) { return w <= 0.0f ? a : w >= 1.0f ? b : Bone{ Slerp(a.q, b.q, w), Lerp(a.t, b.t, w) }; }

		void TurnBody(std::vector<Bone>& pose, const Rig& rig, float angle)
		{
			Xf up{}, com{};
			if (std::abs(angle) < 1e-4f || !Model(pose.data(), rig, rig.parent[rig.com], up) || !Model(pose.data(), rig, rig.com, com)) return;
			const Q4 turn = AxisAngle({ 0.0f, 0.0f, 1.0f }, -angle), back = Conj(up.q);
			pose[rig.com] = { Norm(Mul(back, Mul(turn, com.q))), Rot(back, Sub(Rot(turn, com.t), up.t)) };
		}

		struct Leg
		{
			V3 at{}, knee{};
			Q4 q{};
		};
		using Legs = std::array<Leg, 2>;

		bool FindLegs(const std::vector<Bone>& pose, const Rig& rig, Legs& legs)
		{
			for (int f = 0; f < 2; ++f) {
				Xf hip{}, knee{}, foot{};
				if (!Model(pose.data(), rig, rig.thigh[f], hip) || !Model(pose.data(), rig, rig.calf[f], knee) || !Model(pose.data(), rig, rig.foot[f], foot)) return false;
				const V3 line = Unit(Sub(foot.t, hip.t)), out = Sub(knee.t, hip.t);
				legs[f] = { foot.t, Unit(Sub(out, Scale(line, Dot(out, line)))), foot.q };
			}
			return true;
		}

		void Turn(Legs& legs, float angle)
		{
			const Q4 q = AxisAngle({ 0.0f, 0.0f, 1.0f }, -angle);
			for (auto& l : legs) l = { Rot(q, l.at), Rot(q, l.knee), Norm(Mul(q, l.q)) };
		}

		void Fade(Legs& legs, const Legs& to, float w, bool lift)
		{
			for (int f = 0; f < 2; ++f) {
				auto& a = legs[f];
				const auto& b = to[f];
				float up = 0.0f;
				if (lift) {
					const float apart = std::hypot(b.at.x - a.at.x, b.at.y - a.at.y), over = std::max(a.at.z, b.at.z) - 7.0f;
					up = std::min(5.0f, 0.22f * apart) * Smooth01((apart - 1.5f) / 4.0f) * (1.0f - Smooth01(over / 5.0f)) * 16.0f * w * w * (1.0f - w) * (1.0f - w);
				}
				a = { Add(Lerp(a.at, b.at, w), { 0.0f, 0.0f, up }), Lerp(a.knee, b.knee, w), Slerp(a.q, b.q, w) };
			}
		}

		void TwoBone(Bone* p, const Rig& rig, int a, int b, int c, const V3& goal, V3 pole, const Q4& endQ)
		{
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
			SetModelTurn(p, rig, c, endQ);
		}
	}

	int RunClipWay(const std::string& name)
	{
		static constexpr std::pair<std::string_view, int> kWays[]{ { "forward", 0 }, { "forwardright", 1 }, { "right", 2 }, { "straferight", 2 },
			{ "backwardright", 3 }, { "backward", 4 }, { "backwardleft", 5 }, { "left", 6 }, { "strafeleft", 6 }, { "forwardleft", 7 } };
		const auto at = name.rfind("_run");
		if (at == std::string::npos || !name.ends_with(".hkx") || name.size() < at + 9) return -1;
		const std::string_view way(name.data() + at + 4, name.size() - at - 8);
		for (const auto& [key, dir] : kWays) {
			if (way == key) return dir;
		}
		return -1;
	}

	void SetRunClip(int way, const std::string& path, float length)
	{
		if (way < 0 || way > 7) return;
		std::lock_guard lk(g_runMutex);
		g_runs[way] = {};
		if (length < 0.3f || path.empty()) return;
		g_runs[way].path = path;
		g_runs[way].angle = WrapPi(static_cast<float>(way) * 0.25f * kPi);
		g_runs[way].length = length;
	}

	void NoteRunClip(int way, float localTime)
	{
		std::lock_guard lk(g_runMutex);
		auto& r = g_runs[way];
		if (r.path.empty()) return;
		r.phase = std::fmod(std::max(0.0f, localTime) / r.length, 1.0f);
		r.at = Clock::now();
	}

	void ApplyPose(const PoseContext& c)
	{
		auto& p = g_pose;
		const State s = Read();
		if (!s.active) {
			p.on = false;
			return;
		}
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (!pc || !c.rig.Valid()) return;
		const auto finish = [&] {
			p.on = false;
			std::lock_guard lk(g_mutex);
			if (g_state.token == p.token) g_state.active = false;
		};

		const float t = s.t + s.dt, scale = std::max(0.2f, s.scale), at = s.ClipAt(t);
		float share = 0.0f;
		const V3 own = OwnVelocity(s, t, share), motion = Scale(Lerp(own, Scale({ s.gameX, s.gameY, 0.0f }, 1.0f / scale), share), s.blocked);
		const auto here = pc->GetPosition();
		const float yaw = WrapPi(pc->GetAngleZ() + s.yawSpeed * s.dt);
		const StepClip& clip = s.Clip();

		thread_local std::vector<Bone> tl_in, tl_live, tl_step, tl_run;
		RunClip run{};
		if (p.token != s.token) {
			p.token = s.token;
			p.on = false;
			if (s.t > 0.15f) {
				finish();
				return;
			}
			Load(c.shown ? c.shown : c.pose, c.numBones, p.shown);
			Parts(c.rig, p.part);
			p.on = true;
			p.path.clear();
			p.phase = -1.0f;
			p.yaw = yaw;
			p.turned = s.faceFrom + WrapPi(yaw - s.faceFrom);
			p.goal = s.faceTo;
			p.turnOn = p.run = p.leave = p.cutUp = p.cutLow = p.guard = 0.0f;
			p.turns = p.leaving = p.cutting = p.swing = p.calm = false;
			p.go = s.goHeld;
			p.why = "";
			p.moved = p.frames = 0;
			p.last = t - s.dt;
		}
		if (!p.on || std::ssize(p.shown) != c.numBones || std::ssize(p.part) != c.numBones) return;
		const float dt = std::clamp(t - p.last, 0.0f, 0.1f);
		p.last = t;
		p.frames += 1;
		p.moved += std::hypot(here.x - s.at.x, here.y - s.at.y) > 0.01f ? 1 : 0;
		p.turned += WrapPi(yaw - p.yaw);
		p.yaw = yaw;

		Load(c.pose, c.numBones, tl_live);
		tl_in = tl_live;
		if (const float w = Smooth01(t / 0.08f); w < 1.0f) {
			for (std::int32_t i = 1; i < c.numBones; ++i) tl_in[i] = Mix(p.shown[i], tl_in[i], w);
		}
		if (!Sample(c, clip.path, std::min(at, kClipLength - 0.001f), tl_step)) {
			if (s.generation && !s.abort && s.t < Length(s)) Dodge::ReportPoseFailure(s.generation);
			else finish();
			return;
		}

		const bool held = s.go > 0.5f, late = t >= s.OnFrom();
		if (!late || (!p.go && held && t < s.When(clip.lands) + 0.06f)) p.go = held;
		if (!c.attacking) p.calm = true;
		if (p.go && late) {
			const float to = std::atan2(s.way.x, s.way.y);
			if (p.path.empty() || p.run <= 0.0f) {
				if (PickRun(WrapPi(to - yaw), run)) {
					if (const auto& st = FindStride(c, run.path, run.length); st.ok) {
						p.path = run.path;
						p.angle = run.angle;
						p.length = run.length;
						p.down = st.down[clip.foot];
					}
				}
			}
			if (!p.path.empty()) {
				const auto& st = FindStride(c, p.path, p.length);
				const float rate = std::clamp(Len(motion) / st.speed, 0.70f, 1.40f) / p.length;
				if (p.phase < 0.0f) {
					p.phase = p.down - (clip.lands - at) / (s.Rate() * p.length);
				} else {
					float game = 0.0f;
					const bool known = RunPhase(p, game);
					const float gap = known ? Gap(game - p.phase) : 0.0f;
					const bool stands = st.stands[static_cast<std::size_t>((p.phase - std::floor(p.phase)) * 48.0f) % 48];
					p.phase += dt * (stands || p.run < 1.0f ? rate : rate + std::clamp(gap / 0.12f, -0.28f / p.length, 0.28f / p.length));
					const float after = t - s.When(clip.lands);
					if (!known || after > 1.20f || (p.run >= 1.0f && std::abs(gap) < 0.05f)) p.leaving = true;
				}
				p.phase -= std::floor(p.phase);
				p.run = std::min(1.0f, p.run + dt / kOn);
				if (!p.turns) p.goal = p.turned;
				p.turns = true;
				p.goal += WrapPi(to - p.angle - p.goal);
			}
			const float wide = std::abs(p.goal - s.faceTo) / kPi;
			p.turnOn = std::min(1.0f, p.turnOn + dt / std::lerp(kOn, 0.40f, std::clamp(wide, 0.0f, 1.0f)));
		}
		if (p.leaving) p.leave = std::min(1.0f, p.leave + dt / 0.15f);
		const bool strides = !p.path.empty() && p.run > 0.0f && Sample(c, p.path.c_str(), std::min(p.phase * p.length, p.length - 0.001f), tl_run);

		const auto cut = [&](const char* why) {
			if (!p.cutting) p.why = why;
			p.cutting = true;
		};
		if (s.abort) cut("he lost his footing");
		else if (c.busy) cut("another animation");
		else if (c.inAir && at > s.Free()) cut("in the air");
		else if (c.attacking && t > 0.20f && (p.calm || t > 0.30f)) {
			if (!p.cutting) p.swing = true;
			cut("an attack");
		}
		else if (late && p.go && p.path.empty()) cut("no run to go into");
		else if (p.go && !held && p.run > 0.0f) cut("stopped");
		else if (late && !p.go && held) cut("moving on");
		if (p.cutting) {
			const bool now = s.abort || c.busy || c.inAir;
			p.cutUp = std::min(1.0f, p.cutUp + dt / (now || p.swing ? 0.12f : 0.22f));

			if (!p.swing || now || at > 0.40f) p.cutLow = std::min(1.0f, p.cutLow + dt / (now ? 0.12f : 0.22f));
		}
		float low = Smooth01(p.cutLow), up = Smooth01(p.cutUp);
		if (p.go) {
			low = std::max(low, Smooth01(p.leave));
			up = std::max(up, Smooth01(p.leave));
		} else {
			const float w = Smooth01((at - kOutFrom) / kOut);
			low = std::max(low, w);
			up = std::max(up, w);
		}

		p.guard = std::clamp(p.guard + (c.guard ? dt : -dt) / 0.12f, 0.0f, 1.0f);
		const bool grip = c.drawn && (c.right == 5 || c.right == 6 || c.right == 9);
		const float in = Smooth01(t / kIn), on = strides ? Smooth01(p.run) : 0.0f, guard = c.guard ? Smooth01(p.guard) : 0.0f;
		Legs legsIn{}, legsLive{}, legs{}, legsRun{};
		const bool legsKnown = FindLegs(tl_in, c.rig, legsIn) && FindLegs(tl_live, c.rig, legsLive) && FindLegs(tl_step, c.rig, legs) && (on <= 0.0f || FindLegs(tl_run, c.rig, legsRun));
		for (std::int32_t i = 1; i < c.numBones; ++i) {
			if (!p.part[i]) continue;
			Bone b = tl_step[i];
			if (p.part[i] == 3 && grip) b = tl_in[i];
			if (on > 0.0f) b = Mix(b, tl_run[i], on);
			if (p.part[i] == 3 && guard > 0.0f) {
				Bone g = Load(c.guard[i]);
				g.q = Norm(g.q);
				b = Mix(b, g, guard);
			}
			tl_step[i] = Mix(tl_in[i], b, in);
		}

		float face = std::lerp(s.faceFrom, s.faceTo, Smooth01(t / 0.18f));
		if (p.turns) face = std::lerp(face, p.goal, Smooth01(p.turnOn));
		const float turn = (face - p.turned) * (1.0f - std::max(low, up));
		TurnBody(tl_step, c.rig, turn);
		for (std::int32_t i = 1; i < c.numBones; ++i) {
			if (p.part[i]) tl_step[i] = Mix(tl_step[i], tl_live[i], p.part[i] == 1 ? low : up);
		}
		const auto part = [](float w) { return Smooth01(std::min(w, 1.0f - w) / 0.08f); };
		if (const float mixed = std::max({ part(in), part(on), part(low) }); legsKnown && mixed > 0.0f) {
			if (on > 0.0f) Fade(legs, legsRun, on, false);
			Fade(legsIn, legs, in, true);
			Turn(legsIn, turn);
			Fade(legsIn, legsLive, low, !p.go);
			for (int f = 0; f < 2; ++f) {
				const int bones[3]{ c.rig.thigh[f], c.rig.calf[f], c.rig.foot[f] };
				const Q4 plain[3]{ tl_step[bones[0]].q, tl_step[bones[1]].q, tl_step[bones[2]].q };
				TwoBone(tl_step.data(), c.rig, bones[0], bones[1], bones[2], legsIn[f].at, legsIn[f].knee, legsIn[f].q);
				for (int i = 0; i < 3; ++i) tl_step[bones[i]].q = Slerp(plain[i], tl_step[bones[i]].q, mixed);
			}
		}

		for (std::int32_t i = 1; i < c.numBones; ++i) {
			if (!p.part[i] || i == c.camControl || !c.valid || i >= std::ssize(*c.valid) || !(*c.valid)[i]) continue;
			const Bone& b = tl_step[i];
			if (!std::isfinite(b.q.x + b.q.y + b.q.z + b.q.w + b.t.x + b.t.y + b.t.z)) continue;
			auto& q = c.pose[i].rotation.vec.quad.m128_f32;
			auto& v = c.pose[i].translation.quad.m128_f32;
			q[0] = b.q.x;
			q[1] = b.q.y;
			q[2] = b.q.z;
			q[3] = b.q.w;
			v[0] = b.t.x;
			v[1] = b.t.y;
			v[2] = b.t.z;
		}
		if (low >= 1.0f && up >= 1.0f) {
			static int s_logs = 0;
			if (GetConfig().logDiagnostics && s_logs++ < 120) {
				logger::info("Step on screen: {:.2f} s, {} ({}), way {:.2f}, {} of {} poses after the move", t, p.run > 0.0f ? "on into " + p.path : std::string("to a stand"), p.cutting ? p.why : "through", s.blocked, p.moved, p.frames);
			}
			finish();
		}
	}
}
