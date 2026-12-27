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
		float delay{ 0.2f };
		bool  can{ false };
		bool  blow{ false };
		bool  cast{ false };
		bool  breaks{ true };
		bool  key{ false };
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
		enum class Stage : unsigned char
		{
			kUp,
			kWaits,
			kGuards,
			kSpent
		};

		void Down()
		{
			stage = Stage::kWaits;
			held = silent = 0.0f;
			if (!keyWas) yield = false;
		}

		void Found()
		{
			stage = Stage::kGuards;
			silent = 0.0f;
		}
		void Seen() { silent = 0.0f; }

		bool Up(float delay)
		{
			const bool tap = stage == Stage::kWaits && held < delay;
			stage = Stage::kUp;
			return tap;
		}
		void Spend()
		{
			if (stage != Stage::kUp) stage = Stage::kSpent;
		}
		void Reset() { *this = {}; }

		bool Ours() const { return stage != Stage::kUp; }
		bool Waits() const { return stage == Stage::kWaits; }
		bool Yields() const { return yield; }

		void Attack()
		{
			if (stage != Stage::kWaits && stage != Stage::kGuards && !keyWas) return;
			yield = true;
			struck = false;
			since = quiet = 0.0f;
			up = false;
		}

		Order Step(const Frame& f)
		{
			const float dt = std::clamp(f.dt, 0.0f, 0.05f);
			if (Ours() && (silent += dt) > kLost) stage = Stage::kUp;
			if (stage == Stage::kWaits && (held += dt) >= f.delay) stage = Stage::kGuards;
			keyWas = f.key;
			after = std::max(0.0f, after - dt);
			if (stage != Stage::kGuards && !f.key) {
				up = false;
				if (stage != Stage::kWaits) yield = false;
				else GiveWay(f, dt);
				return {};
			}
			GiveWay(f, dt);
			const bool blow = f.blow && after <= 0.0f;
			if (yield || !f.can || f.cast) {
				up = false;
				return {};
			}
			Order o;
			if (blow) {
				if (up) {
					Attack();
					return {};
				}
				if (!f.breaks) return {};
				o.stop = true;
				after = kStopping;
			}
			o.guard = up = true;
			return o;
		}

		static constexpr float kLost = 0.25f;
		static constexpr float kStopping = 0.35f;
		static constexpr float kStarts = 0.40f;

	private:
		void GiveWay(const Frame& f, float dt)
		{
			if (!yield) return;
			since += dt;
			struck = struck || f.blow;
			quiet = f.blow || f.attack ? 0.0f : quiet + dt;
			if (quiet > (struck ? 0.03f : kStarts)) yield = false;
		}

		Stage stage{ Stage::kUp };
		float held{ 0.0f }, silent{ 0.0f };
		float since{ 0.0f }, quiet{ 0.0f }, after{ 0.0f };
		bool  yield{ false }, struck{ false }, up{ false }, keyWas{ false };
	};

	class Strike
	{
	public:
		enum class Do : unsigned char { kNothing, kPress, kHold, kLetGo };

		void Ask()
		{
			if (down) return;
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
		float Held() const { return kHeld + time; }

		Do Step(float dt, bool free)
		{
			dt = std::clamp(dt, 0.0f, 0.05f);
			if (down) {
				time += dt;
				if (++frames < 3 || time < 0.05f) return Do::kHold;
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
		int   frames{ 0 };
	};
}
