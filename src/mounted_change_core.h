// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once

#include "mounted_view_core.h"

namespace VPC::MountedView
{
	struct Glide
	{
		V3 off{}, speed{};
		float yaw{ 0.0f }, yawSpeed{ 0.0f }, pitch{ 0.0f }, pitchSpeed{ 0.0f };
		float rate{ 7.0f }, turnRate{ 3.5f };
		bool on{ false };

		void Begin(const V3& from, const V3& moving, float turn, float tilt, float turnsAt)
		{
			*this = {};
			off = from;
			const float l = Len(moving);
			speed = l > kMostSpeed ? Scale(moving, kMostSpeed / l) : moving;
			yaw = WrapPi(turn);
			pitch = tilt;
			turnRate = turnsAt;
			Pace();
			on = true;
		}

		void Jump(const V3& by)
		{
			off = Sub(off, by);
			Pace();
			on = true;
		}
		void Step(float dt)
		{
			if (!on) return;
			const auto spring = [dt](float& x, float& v, float w) {
				const float k = (v + x * w) * dt, d = std::exp(-w * dt);
				x = (x + k) * d;
				v = (v - k * w) * d;
			};
			spring(off.x, speed.x, rate);
			spring(off.y, speed.y, rate);
			spring(off.z, speed.z, rate);
			spring(yaw, yawSpeed, turnRate);
			spring(pitch, pitchSpeed, turnRate);
			if (Len(off) < 0.05f && Len(speed) < 1.0f && std::abs(yaw) + std::abs(pitch) < 0.0005f) *this = {};
		}

	private:
		static constexpr float kMostSpeed = 400.0f;
		void Pace() { rate = std::clamp(7.0f - (Len(off) - 60.0f) / 40.0f, 4.0f, 7.0f); }
	};

	inline bool Stepped(const V3& by, float dt) { return Len(by) > 6.0f + 450.0f * dt; }

	constexpr float kChangeRate = 11.0f;

	inline V3 ClearOfHorse(V3 p)
	{
		const auto above = [](float d, float soft) { return 0.5f * (d + std::sqrt(d * d + soft * soft)); };
		const float along = Smooth01((p.y + 130.0f) / 40.0f) * (1.0f - Smooth01((p.y - 130.0f) / 40.0f));
		const float across = 1.0f - Smooth01((std::abs(p.x) - 15.0f) / 32.0f);
		const float back = std::lerp(152.0f, 185.0f, Smooth01((p.y - 30.0f) / 45.0f));
		p.z += above(back - p.z, 8.0f) * along * across;
		return p;
	}
}
