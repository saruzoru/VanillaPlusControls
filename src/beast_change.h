// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once

#include "beast_arms_core.h"

namespace VPC::BeastArms
{
	class Change
	{
	public:
		enum class Step
		{
			kNone,
			kRise,
			kBeast,
			kBackRise,
			kBackWait,
			kBackSink,
		};
		enum class Do
		{
			kNothing,
			kSendIdle,
			kThirdPerson,
			kDone,
		};
		struct Facts
		{
			bool first{ false };
			bool allowed{ false };
			bool dead{ false };
			bool beast{ false };
			bool human{ false };
			bool clip{ false };
			bool beastArms{ false };
			bool humanArms{ false };
			bool drawn{ false };
		};

		static constexpr float kUp = 0.45f, kSettle = 0.30f, kDown = 0.90f, kDownArmed = 0.45f;
		static constexpr float kLook = 0.40f;
		static constexpr float kIdleAfter = 3.0f;
		static constexpr float kNoClip = 6.0f;
		static constexpr float kNoRace = 11.5f;
		static constexpr float kNoArms = 1.5f;
		static constexpr float kBeastTime = 2.2f;
		static constexpr float kNoHuman = 8.0f;
		static constexpr float kNoHumanArms = 2.5f;

		void Begin() { Start(Step::kRise); }
		void BeginBack() { Start(Step::kBackRise); }
		void Reset() { *this = {}; }

		Step Now() const { return _step; }
		bool Busy() const { return _step != Step::kNone; }
		bool There() const { return _step == Step::kRise || _step == Step::kBeast; }
		bool Back() const { return _step == Step::kBackRise || _step == Step::kBackWait || _step == Step::kBackSink; }
		float Time() const { return _all; }
		float InStep() const { return _t; }
		float Weight() const { return Smooth(0.0f, 1.0f, _ramp); }
		const char* Why() const { return _why; }

		Do Advance(float dt, const Facts& f)
		{
			if (_step == Step::kNone) {
				_ramp = std::max(0.0f, _ramp - dt / 0.5f);
				return Do::kNothing;
			}
			_t += dt;
			_all += dt;
			if (!f.first) return End(Do::kDone, "something else left first person");
			if (f.dead) return End(Do::kDone, "dead");
			if (!f.allowed) return End(_step == Step::kRise ? Do::kThirdPerson : Do::kDone, "switched off");
			switch (_step) {
			case Step::kRise:
				Ramp(1.0f, kUp, dt);
				if (f.beast) {
					Go(Step::kBeast);
					break;
				}
				if (f.clip) _clip = true;
				if (!_clip) {
					if (_t > kNoClip) return End(Do::kThirdPerson, "the transformation did not start");
					if (_t > kIdleAfter && !_asked) {
						_asked = true;
						return Do::kSendIdle;
					}
				}
				if (_t > (_clip ? kNoRace : kNoClip)) return End(Do::kThirdPerson, "no beast after the transformation");
				break;
			case Step::kBeast:
				if (f.human && !f.beast) return End(Do::kDone, "human again");
				if (f.beastArms) {
					Ramp(0.0f, kSettle, dt);
				} else if (_t > kNoArms) {
					return End(Do::kDone, "no arms for this beast");
				}
				if (_t > kBeastTime) return End(Do::kDone, "through");
				break;
			case Step::kBackRise:
				Ramp(1.0f, kUp, dt);
				if (f.human) {
					Go(Step::kBackWait);
				} else if (_t > kNoHuman) {
					return End(Do::kDone, "he stayed a beast", true);
				}
				break;
			case Step::kBackWait:
				Ramp(1.0f, kUp, dt);
				if (f.beast) return End(Do::kDone, "a beast again", true);
				if (f.humanArms) {
					Go(Step::kBackSink);
				} else if (_t > kNoHumanArms) {
					return End(Do::kDone, "the game loaded no arms of his");
				}
				break;
			case Step::kBackSink:
				if (f.drawn || _t > kLook) Ramp(0.0f, f.drawn ? kDownArmed : kDown, dt);
				if (f.beast) return End(Do::kDone, "a beast again", true);
				if (_ramp <= 0.0f) return End(Do::kDone, "through");
				break;
			default:
				break;
			}
			return Do::kNothing;
		}

	private:
		void Start(Step s)
		{
			const float ramp = _ramp;
			*this = {};
			_ramp = ramp;
			_step = s;
		}
		void Go(Step s)
		{
			_step = s;
			_t = 0.0f;
		}

		Do End(Do what, const char* why, bool keep = false)
		{
			_step = Step::kNone;
			_why = why;
			if (!keep) _ramp = 0.0f;
			return what;
		}
		void Ramp(float to, float time, float dt)
		{
			const float d = dt / time;
			_ramp = _ramp < to ? std::min(to, _ramp + d) : std::max(to, _ramp - d);
		}

		Step _step{ Step::kNone };
		float _t{ 0.0f }, _all{ 0.0f }, _ramp{ 0.0f };
		bool _clip{ false }, _asked{ false };
		const char* _why{ "" };
	};

	class EyeGlide
	{
	public:

		float At(float height, bool glide)
		{
			if (!_known) {
				_known = true;
				_last = height;
				_off = 0.0f;
				return height;
			}
			if (glide && std::abs(height) > kNonsense) return _last + _off;
			if (glide && std::abs(height - _last) > kJump) _off = std::clamp(_off + _last - height, -kNonsense, kNonsense);
			_last = height;
			return height + _off;
		}
		void Tick(float dt)
		{
			for (dt = std::clamp(dt, 0.0f, 0.1f); dt > 0.0f; dt -= 0.01f) {
				const float h = std::min(dt, 0.01f);
				_speed += (-2.0f * kRate * _speed - kRate * kRate * _off) * h;
				_off += _speed * h;
			}
			if (std::abs(_off) < 0.05f && std::abs(_speed) < 1.0f) _off = _speed = 0.0f;
		}
		float Off() const { return _off; }
		void Reset() { *this = {}; }

	private:
		static constexpr float kJump = 3.0f, kNonsense = 400.0f, kRate = 8.0f;
		bool _known{ false };
		float _last{ 0.0f }, _off{ 0.0f }, _speed{ 0.0f };
	};
}
