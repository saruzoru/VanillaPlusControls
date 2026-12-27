// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once

#include <algorithm>
#include <cmath>

namespace VPC::MountedBlock
{
	inline bool Covers(float bearing, float look, int arm)
	{
		constexpr float kPi = 3.14159265f, kDegree = kPi / 180.0f;
		constexpr float kOut = 67.0f * kDegree, kAcross = 50.0f * kDegree, kHalf = 60.0f * kDegree;
		if (!std::isfinite(bearing) || !std::isfinite(look)) return false;
		const float side = arm == 0 ? -1.0f : 1.0f, to = std::remainder(look, 2.0f * kPi);
		const float back = std::clamp((std::abs(to) - 110.0f * kDegree) / (60.0f * kDegree), 0.0f, 1.0f);
		const float centre = side * std::clamp(side * to, -kAcross, kOut) * (1.0f - back * back * (3.0f - 2.0f * back));
		return std::abs(std::remainder(bearing - centre, 2.0f * kPi)) <= kHalf;
	}

	struct Frame
	{
		float dt{ 0.0f };
		bool  can{ false };
		bool  blow{ false };
		bool  started{ false };
		bool  cast{ false };
		bool  breaks{ true };
		bool  key{ false };
		bool  both{ false };
		bool  attack{ false };
	};

	struct Order
	{
		bool guard{ false };
		bool stop{ false };
	};

	class Press
	{
	public:
		void Reset() { *this = {}; }
		bool Yields() const { return yield; }

		void Attack()
		{
			if (!keyWas) return;
			yield = true;
			struck = false;
			quiet = 0.0f;
			up = false;
		}

		Order Step(const Frame& f)
		{
			const float dt = std::clamp(f.dt, 0.0f, 0.05f);
			keyWas = f.key;
			after = std::max(0.0f, after - dt);
			if (f.both || !f.key) yield = false;
			if (!f.key && !f.both) {
				up = false;
				return {};
			}
			GiveWay(f, dt);
			if (yield || !f.can || f.cast) {
				up = false;
				return {};
			}
			Order o;
			if (f.blow && (after <= 0.0f || f.started)) {
				if (up && !f.both) {
					Attack();
					return {};
				}
				if (!f.breaks) {
					up = false;
					return {};
				}
				o.stop = true;
				after = kStopping;
			}
			o.guard = up = true;
			return o;
		}

		static constexpr float kStopping = 0.35f;
		static constexpr float kStarts = 0.40f;

	private:
		void GiveWay(const Frame& f, float dt)
		{
			if (!yield) return;
			struck = struck || f.blow;
			quiet = f.blow || f.attack ? 0.0f : quiet + dt;
			if (quiet > (struck ? 0.03f : kStarts)) yield = false;
		}

		float quiet{ 0.0f }, after{ 0.0f };
		bool  yield{ false }, struck{ false }, up{ false }, keyWas{ false };
	};

	class Strike
	{
	public:
		enum class Do : unsigned char { kNothing, kPress, kHold, kLetGo };

		void Ask(int a_side)
		{
			if (down) return;
			side = a_side;
			on = true;
			waited = 0.0f;
		}
		void Drop() { on = false; }
		bool LetGo()
		{
			const bool was = down;
			on = down = false;
			return was;
		}
		bool Busy() const { return on || down; }
		bool Down() const { return down; }
		int Side() const { return side; }
		float Time() const { return time; }
		float Held() const { return kHeld + time; }

		Do Step(float dt, bool free, bool held)
		{
			dt = std::clamp(dt, 0.0f, 0.05f);
			if (down) {
				time += dt;
				++frames;
				if (held || frames < 3 || time < 0.05f) return Do::kHold;
				down = false;
				return Do::kLetGo;
			}
			if (!on) return Do::kNothing;
			if (!free) {
				if ((waited += dt) > kWait) on = false;
				return Do::kNothing;
			}
			on = false;
			down = true;
			time = 0.0f;
			frames = 0;
			return Do::kPress;
		}

		static constexpr float kHeld = 0.07f;
		static constexpr float kWait = 0.60f;

	private:
		bool  on{ false }, down{ false };
		float waited{ 0.0f }, time{ 0.0f };
		int   frames{ 0 }, side{ 0 };
	};
}
