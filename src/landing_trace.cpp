// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "landing_trace.h"
#include "config.h"
#include "havok_pose_engine.h"
#include "offsets.h"

namespace VPC::PoseEngine
{
	float TurnTrace(int i);
}

namespace VPC::LandingTrace
{
	void Update(float dt)
	{
		static auto& s_file = *new std::ofstream();
		static std::string s_text;
		static float s_time = 0.0f, s_left = 0.0f;
		static int s_jump = 0;
		static bool s_was = false;
		static std::size_t s_size = 0;
		auto* pc = RE::PlayerCharacter::GetSingleton();
		s_time += dt;
		if (!GetConfig().logDiagnostics || !pc || s_size > 60'000'000) return;
		auto* root = pc->Get3D(false);
		auto* ctl = pc->GetCharController();
		auto* cam = RE::PlayerCamera::GetSingleton();
		if (!root || !ctl || !cam || !cam->cameraRoot) return;
		bool jumpState = false;
		pc->GetGraphVariableBool("bInJumpState", jumpState);
		const bool air = Offsets::InMidair(pc);
		if ((air || jumpState) && !s_was) ++s_jump;
		s_was = air || jumpState;
		if (const auto* st = pc->AsActorState(); s_was || (st && st->GetAttackState() >= RE::ATTACK_STATE_ENUM::kBowDraw && st->GetAttackState() <= RE::ATTACK_STATE_ENUM::kBowFollowThrough)) s_left = 1.5f;
		if (s_left <= 0.0f) return;
		s_left -= dt;

		const float k = 1.0f / std::max(1e-5f, RE::bhkWorld::GetWorldScale());
		RE::hkVector4 v{}, p{};
		ctl->GetLinearVelocityImpl(v);
		ctl->GetPositionImpl(p, false);
		const auto& vf = v.quad.m128_f32;
		const auto& pf = p.quad.m128_f32;
		const auto& nf = ctl->surfaceInfo.surfaceNormal.quad.m128_f32;
		const auto at = [&](const char* name) {
			auto* n = root->GetObjectByName(name);
			return n ? n->world.translate : RE::NiPoint3{};
		};
		const auto put = [&](const RE::NiPoint3& q) { s_text += std::format("{:.2f},{:.2f},{:.2f},", q.x, q.y, q.z); };
		if (s_text.empty() && s_size == 0) {
			s_text = "t,dt,jump,air,jumpstate,state,support,vx,vy,vz,nx,ny,nz,cx,cy,cz,px,py,pz,rx,ry,rz,hx,hy,hz,sx,sy,sz,ex,ey,ez,lx,ly,lz,fx,fy,fz,camx,camy,camz,camyaw,campitch,wall,cyaw,cpitch,croll,syaw,spitch,sroll,eyaw,epitch,eroll,yaw,seen,reach,landin,ax,ay,az,bx,by,bz,kx,ky,kz,mx,my,mz,ux,uy,uz,wx,wy,wz,r0,r1,r2,g0,g1,g2,u0,u1,u2,bow,attack,blend\n";
		}
		s_text += std::format("{:.4f},{:.4f},{},{},{},{},{},", s_time, dt, s_jump, air ? 1 : 0, jumpState ? 1 : 0, static_cast<int>(ctl->context.currentState), static_cast<int>(ctl->surfaceInfo.supportedState.get()));
		s_text += std::format("{:.1f},{:.1f},{:.1f},{:.3f},{:.3f},{:.3f},", vf[0] * k, vf[1] * k, vf[2] * k, nf[0], nf[1], nf[2]);
		s_text += std::format("{:.2f},{:.2f},{:.2f},", pf[0] * k, pf[1] * k, pf[2] * k);
		put(pc->GetPosition());
		put(root->world.translate);
		put(at("NPC COM [COM ]"));
		put(at("NPC Spine2 [Spn2]"));
		put(at("NPC Head [Head]"));
		put(at("NPC L Foot [Lft ]"));
		put(at("NPC R Foot [Rft ]"));
		const auto& c = cam->cameraRoot->world.translate;
		const auto& cr = cam->cameraRoot->world.rotate.entry;
		const double wall = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
		s_text += std::format("{:.2f},{:.2f},{:.2f},{:.2f},{:.2f},{:.4f},", c.x, c.y, c.z, std::atan2(cr[0][1], cr[1][1]) * 57.2958f, std::asin(std::clamp(cr[2][1], -1.0f, 1.0f)) * 57.2958f, wall);
		const auto turn = [&](const char* name) {
			auto* n = root->GetObjectByName(name);
			if (!n) { s_text += "0,0,0,"; return; }
			const auto& m = n->world.rotate.entry;
			s_text += std::format("{:.2f},{:.2f},{:.2f},", std::atan2(m[0][1], m[1][1]) * 57.2958f, std::asin(std::clamp(m[2][1], -1.0f, 1.0f)) * 57.2958f, std::asin(std::clamp(m[2][0], -1.0f, 1.0f)) * 57.2958f);
		};
		turn("NPC COM [COM ]");
		turn("NPC Spine2 [Spn2]");
		turn("NPC Head [Head]");
		const auto* plan = PoseEngine::LandPlan();
		s_text += std::format("{:.2f},{:.2f},{:.2f},{:.3f},", pc->GetAngleZ() * 57.2958f, plan[0], plan[1], plan[2]);
		put(at("NPC L Hand [LHnd]"));
		put(at("NPC R Hand [RHnd]"));
		put(at("NPC L Calf [LClf]"));
		put(at("NPC R Calf [RClf]"));
		put(at("NPC L Forearm [LLar]"));
		put(at("NPC R Forearm [RLar]"));
		for (int i = 0; i < 10; ++i) s_text += std::format("{:.1f},", PoseEngine::TurnTrace(i));
		float blend = 0.0f;
		pc->GetGraphVariableFloat("fJumpUpperBodyBlend", blend);
		s_text += std::format("{},{:.2f},", pc->AsActorState() ? static_cast<int>(pc->AsActorState()->GetAttackState()) : 0, blend);
		s_text.back() = '\n';
		if (s_left > 0.0f && s_text.size() < 200'000) return;
		if (!s_file.is_open()) {
			auto dir = SKSE::log::log_directory();
			if (!dir) return;
			s_file.open(*dir / "VanillaPlusControls_Landing.csv", std::ios::trunc);
		}
		s_file << s_text;
		s_file.flush();
		s_size += s_text.size();
		s_text.clear();
	}
}
