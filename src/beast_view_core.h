// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once

#include "beast_arms_core.h"
#include "beast_view_data.h"

#include <charconv>
#include <memory>
#include <string>
#include <vector>

namespace VPC::BeastView
{
	using namespace BeastArms;

	struct Pose
	{
		V3 at{ 40.0f, 35.0f, -33.0f };
		Quat hand{};
		V3 elbow{ 0.30f, -0.80f, -0.52f };
		float curl{ 0.42f };
		float spread{ 0.62f };
	};
	struct Shown : Pose
	{
		float finger[5]{};
	};
	struct Kick
	{
		float forward{ 0.0f }, side{ 0.0f }, up{ 0.0f }, pitch{ 0.0f }, yaw{ 0.0f }, roll{ 0.0f };
	};

	inline V3 Way(const V3& a) { return Unit(a, { 0.0f, 1.0f, 0.0f }); }
	inline V3 TurnTo(const Quat& from, const Quat& to) { return ToVector(Mul(to, Conj(from))); }

	inline Pose Mix(const Pose& a, const Pose& b, float s)
	{
		if (s <= 0.0f) return a;
		if (s >= 1.0f) return b;
		Pose p;
		p.at = a.at + (b.at - a.at) * s;
		p.hand = Norm(Mul(FromVector(TurnTo(a.hand, b.hand) * s), a.hand));
		p.elbow = Way(a.elbow + (b.elbow - a.elbow) * s);
		p.curl = a.curl + (b.curl - a.curl) * s;
		p.spread = a.spread + (b.spread - a.spread) * s;
		return p;
	}

	struct Side180
	{
		bool any{ false };
		V3 last{};
	};
	inline Pose Mix(const Pose& a, const Pose& b, float s, Side180& side)
	{
		V3 turn = TurnTo(a.hand, b.hand);
		if (const float n = Len(turn); n > 0.01f) {
			const V3 other = turn * (1.0f - 2.0f * kPi / n);
			const auto inwards = [&](const V3& v) { return ToMatrix(Mul(FromVector(v * 0.5f), a.hand)).y.x; };
			if (side.any ? Len(other - side.last) < Len(turn - side.last) : n > 2.1f && inwards(other) > inwards(turn)) turn = other;
		}
		side = { true, turn };
		Pose p = Mix(a, b, s);
		if (s > 0.0f && s < 1.0f) p.hand = Norm(Mul(FromVector(turn * s), a.hand));
		return p;
	}

	struct Key
	{
		float t{ 0.0f };
		Pose p{};
	};

	inline float Slope(float d0, float d1, float h0, float h1)
	{
		if (d0 * d1 <= 0.0f) return 0.0f;
		const float w0 = 2.0f * h1 + h0, w1 = h1 + 2.0f * h0;
		return (w0 + w1) / (w0 / d0 + w1 / d1);
	}
	struct Cubic
	{
		float a, b, c, d;
		Cubic(float q, float h) : a((1 + 2 * q) * (1 - q) * (1 - q)), b(q * (1 - q) * (1 - q) * h), c(q * q * (3 - 2 * q)), d(q * q * (q - 1) * h) {}
	};

	class Track
	{
	public:
		static constexpr int kMost = 24;

		Track() = default;
		Track(const Key* keys, int count, const V3& speed = {})
		{
			_n = std::min(count, kMost);
			for (int i = 0; i < _n; ++i) {
				auto& k = _k[i];
				k.t = keys[i].t;
				k.hand = keys[i].p.hand;
				const V3 e = Way(keys[i].p.elbow);
				const float v[8]{ keys[i].p.at.x, keys[i].p.at.y, keys[i].p.at.z, e.x, e.y, e.z, keys[i].p.curl, keys[i].p.spread };
				std::copy(std::begin(v), std::end(v), k.v);
			}
			for (int i = 0; i + 1 < _n; ++i) _k[i].turn = TurnTo(_k[i].hand, _k[i + 1].hand);
			for (int i = 1; i + 1 < _n; ++i) {
				const float h0 = _k[i].t - _k[i - 1].t, h1 = _k[i + 1].t - _k[i].t;
				for (int n = 0; n < 8; ++n) _k[i].m[n] = Slope((_k[i].v[n] - _k[i - 1].v[n]) / h0, (_k[i + 1].v[n] - _k[i].v[n]) / h1, h0, h1);
				const V3 a = _k[i - 1].turn * (1.0f / h0), b = _k[i].turn * (1.0f / h1);
				_k[i].w = { Slope(a.x, b.x, h0, h1), Slope(a.y, b.y, h0, h1), Slope(a.z, b.z, h0, h1) };
			}
			if (_n > 1) {
				_k[0].m[0] = speed.x;
				_k[0].m[1] = speed.y;
				_k[0].m[2] = speed.z;
			}
		}
		int Count() const { return _n; }
		float Time(int i) const { return _k[i].t; }
		Pose At(float t) const
		{
			if (!_n) return {};
			if (t <= _k[0].t || _n == 1) return Is(0);
			if (t >= _k[_n - 1].t) return Is(_n - 1);
			int i = 0;
			while (t >= _k[i + 1].t) ++i;
			const auto &a = _k[i], &b = _k[i + 1];
			const float h = b.t - a.t;
			const Cubic c((t - a.t) / h, h);
			float v[8];
			for (int n = 0; n < 8; ++n) v[n] = a.v[n] * c.a + a.m[n] * c.b + b.v[n] * c.c + b.m[n] * c.d;
			return { { v[0], v[1], v[2] }, Norm(Mul(FromVector(a.turn * c.c + a.w * c.b + b.w * c.d), a.hand)), Way({ v[3], v[4], v[5] }), v[6], v[7] };
		}

	private:
		struct K
		{
			float t{ 0.0f }, v[8]{}, m[8]{};
			Quat hand{};
			V3 turn{}, w{};
		};
		Pose Is(int i) const
		{
			const auto& k = _k[i];
			return { { k.v[0], k.v[1], k.v[2] }, k.hand, Way({ k.v[3], k.v[4], k.v[5] }), k.v[6], k.v[7] };
		}
		std::array<K, kMost> _k{};
		int _n{ 0 };
	};

	class Curve
	{
	public:
		static constexpr int kMost = 12;
		bool Add(float t, const float (&v)[6], float k)
		{
			if (_n >= kMost || (_n && t <= _k[_n - 1].t)) return false;
			_k[_n].t = t;
			for (int i = 0; i < 6; ++i) _k[_n].v[i] = i < 3 ? v[i] * k : v[i];
			++_n;
			return true;
		}
		void Done()
		{
			for (int i = 1; i + 1 < _n; ++i) {
				const float h0 = _k[i].t - _k[i - 1].t, h1 = _k[i + 1].t - _k[i].t;
				for (int n = 0; n < 6; ++n) _k[i].m[n] = Slope((_k[i].v[n] - _k[i - 1].v[n]) / h0, (_k[i + 1].v[n] - _k[i].v[n]) / h1, h0, h1);
			}
		}
		int Count() const { return _n; }
		void AddTo(float (&sum)[6], float t, bool left, float k) const
		{
			if (!_n) return;
			float v[6];
			if (t <= _k[0].t) {
				std::copy(std::begin(_k[0].v), std::end(_k[0].v), v);
			} else if (t >= _k[_n - 1].t) {
				std::copy(std::begin(_k[_n - 1].v), std::end(_k[_n - 1].v), v);
			} else {
				int i = 0;
				while (t >= _k[i + 1].t) ++i;
				const auto &a = _k[i], &b = _k[i + 1];
				const float h = b.t - a.t;
				const Cubic c((t - a.t) / h, h);
				for (int n = 0; n < 6; ++n) v[n] = a.v[n] * c.a + a.m[n] * c.b + b.v[n] * c.c + b.m[n] * c.d;
			}
			for (int n = 0; n < 6; ++n) sum[n] += v[n] * k * (left && (n == 1 || n >= 4) ? -1.0f : 1.0f);
		}

	private:
		struct K
		{
			float t{ 0.0f }, v[6]{}, m[6]{};
		};
		std::array<K, kMost> _k{};
		int _n{ 0 };
	};

	enum PoseId : int
	{
		kRest,
		kFight,
		kRunFront,
		kRunBack,
		kRise,
		kFall,
		kLand,
		kAway,
		kSwim0,
		kSwim1,
		kSwim2,
		kSwim3,
		kFeedDig,
		kFeedPull,
		kWolfPoses,
		kHover = kWolfPoses,
		kGlide,
		kSpell,
		kCharge,
		kHold,
		kDrain,
		kDualHold,
		kDualDrain,
		kPoses,
	};
	struct Move
	{
		std::string name;
		bool both{ false };
		std::vector<Key> a, b;
		Curve cam;
	};
	struct Beast
	{
		std::array<Pose, kPoses> pose{};
		std::array<bool, kPoses> has{};
		float finger[5]{};
		std::vector<Move> moves;
		Track fours, swim;
		const Move* Find(std::string_view name) const
		{
			for (const auto& m : moves) {
				if (m.name == name) return &m;
			}
			return nullptr;
		}
	};

	struct Gloss
	{
		float shine, mirror, soft;
	};
	inline constexpr Gloss kGloss[2]{ { 100.0f, 100.0f, 100.0f }, { 0.3f, 0.15f, 0.0f } };

	struct Table
	{
		Beast wolf, lord;

		float camera{ 1.0f }, size{ 1.0f }, slow{ 1.0f };
		std::optional<Gloss> gloss;
		std::string freeze;
		float freezeAt{ 0.0f };
		const Beast& Of(Form f) const { return f == Form::kLord ? lord : wolf; }
	};

	class Builder
	{
	public:
		std::string fault;

		bool Begin(std::string_view form, std::string_view like = {}, float k = 1.0f)
		{
			_f = form == "wolf" ? &_t->wolf : form == "lord" ? &_t->lord : nullptr;
			_isLord = form == "lord";
			_m = nullptr;
			_part = 0;
			if (!_f) return Bad("unknown form");
			if (like.empty()) return true;
			if (!_isLord || like != "wolf") return Bad("only lord like wolf");
			for (const auto& m : _t->wolf.moves) {
				Move n = m;
				for (auto* part : { &n.a, &n.b }) {
					for (auto& key : *part) key.p.at = key.p.at * k;
				}
				n.cam = {};
				_f->moves.push_back(std::move(n));
			}
			for (const auto& [name, rows] : _cams) {
				auto* m = Edit(name);
				for (const auto& r : rows) m->cam.Add(r[0], { r[1], r[2], r[3], r[4], r[5], r[6] }, k);
				m->cam.Done();
			}
			return true;
		}
		bool Fingers(const float (&v)[5])
		{
			if (!_f) return Bad("no form yet");
			std::copy(std::begin(v), std::end(v), _f->finger);
			return true;
		}
		bool Named(std::string_view name, const float (&v)[14])
		{
			if (!_f) return Bad("no form yet");
			static constexpr std::string_view kNames[kPoses]{ "rest", "ready", "runfront", "runback", "rise", "fall", "land", "away", "swim0", "swim1", "swim2", "swim3", "feeddig", "feedpull", "hover", "glide", "ready", "charge", "hold", "drain", "dualhold", "dualdrain" };
			for (int i = 0; i < (_isLord ? int(kPoses) : int(kWolfPoses)); ++i) {
				if (name != (_isLord && i == kFight ? std::string_view("claws") : kNames[i])) continue;
				_f->pose[i] = Made(v);
				_f->has[i] = true;
				return true;
			}
			return Bad("unknown pose");
		}
		bool Begins(std::string_view move)
		{
			if (!_f) return Bad("no form yet");
			_m = Edit(move);
			if (!_m) {
				_f->moves.emplace_back();
				_m = &_f->moves.back();
				_m->name = move;
			} else {
				*_m = Move{};
				_m->name = move;
			}
			if (!_isLord) _cams.push_back({ _m->name, {} });
			_part = 0;
			return true;
		}
		bool Part(std::string_view name)
		{
			if (!_m) return Bad("no move yet");
			_part = name == "hand" || name == "right" ? 1 : name == "off" || name == "left" ? 2 : name == "cam" ? 3 : 0;
			if (_part == 1) _m->both = name == "right";
			return _part || Bad("unknown part");
		}
		int Numbers() const { return _part == 3 ? 7 : _part ? 15 : 0; }
		bool Row(const float* v)
		{
			if (!_m || !_part) return Bad("no part yet");
			if (_part == 3) {
				if (!_m->cam.Add(v[0], { v[1], v[2], v[3], v[4], v[5], v[6] }, 1.0f)) return Bad("times have to rise, 12 keys at most");
				_m->cam.Done();
				if (!_isLord) _cams.back().rows.push_back({ v[0], v[1], v[2], v[3], v[4], v[5], v[6] });
				return true;
			}
			auto& keys = _part == 1 ? _m->a : _m->b;
			if (keys.size() >= 16 || (!keys.empty() && v[0] <= keys.back().t)) return Bad("times have to rise, 16 keys at most");
			keys.push_back({ v[0], Made({ v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8], v[9], v[10], v[11], v[12], v[13], v[14] }) });
			return true;
		}
		bool Bad(std::string_view why)
		{
			if (fault.empty()) fault = why;
			return false;
		}
		Table& Extra() { return *_t; }
		std::shared_ptr<const Table> Done()
		{
			if (!fault.empty()) return nullptr;
			for (auto* f : { &_t->wolf, &_t->lord }) {
				const bool lord = f == &_t->lord;
				for (int i = 0; i < (lord ? int(kPoses) : int(kWolfPoses)); ++i) {
					if (!f->has[i]) Bad("a pose is missing");
				}
				static constexpr std::string_view kBoth[]{ "slash", "hook", "rake", "back", "maul", "gut", "scissor", "slam", "rip", "pounce", "airslam", "howl", "stagger", "fours" };
				static constexpr std::string_view kLordOnly[]{ "impale", "pincer", "dualrake", "shove", "release", "dualrelease" };
				const auto need = [&](std::string_view name) {
					const auto* m = f->Find(name);
					if (!m || m->a.size() < 2 || (m->both && m->b.size() < 2)) Bad("a move is missing: " + std::string(name));
				};
				for (const auto& name : kBoth) need(name);
				if (lord) {
					for (const auto& name : kLordOnly) need(name);
				}
				if (!fault.empty()) return nullptr;
				const auto& leap = f->Find("fours")->a;
				f->fours = Loop(leap.data(), static_cast<int>(leap.size()));
				const Key stroke[5]{ { 0.0f, f->pose[kSwim0] }, { 0.28f, f->pose[kSwim1] }, { 0.50f, f->pose[kSwim2] }, { 0.74f, f->pose[kSwim3] }, { 1.0f, f->pose[kSwim0] } };
				f->swim = Loop(stroke, 5);
			}
			return _t;
		}

	private:
		struct CamRows
		{
			std::string name;
			std::vector<std::array<float, 7>> rows;
		};
		static Pose Made(const float (&v)[14]) { return { { v[0], v[1], v[2] }, BeastArms::Hand({ v[3], v[4], v[5] }, { v[6], v[7], v[8] }), Way({ v[9], v[10], v[11] }), v[12], v[13] }; }
		static Track Loop(const Key* k, int n)
		{
			std::vector<Key> keys;
			for (int i = std::max(0, n - 3); i < n - 1; ++i) keys.push_back({ k[i].t - 1.0f, k[i].p });
			keys.insert(keys.end(), k, k + n);
			for (int i = 1; i < std::min(n, 3); ++i) keys.push_back({ k[i].t + 1.0f, k[i].p });
			return { keys.data(), static_cast<int>(keys.size()) };
		}
		Move* Edit(std::string_view name)
		{
			for (auto& m : _f->moves) {
				if (m.name == name) return &m;
			}
			return nullptr;
		}
		std::shared_ptr<Table> _t{ std::make_shared<Table>() };
		Beast* _f{ nullptr };
		Move* _m{ nullptr };
		int _part{ 0 };
		bool _isLord{ false };
		std::vector<CamRows> _cams;
	};

	inline std::shared_ptr<const Table> BuiltIn()
	{
		static const std::shared_ptr<const Table> s_table = [] {
			Builder b;
			const auto form = [&](const Data::Form& f) {
				b.Begin(f.name, f.like ? std::string_view(f.like) : std::string_view(), f.k);
				b.Fingers(f.finger);
				for (int i = 0; i < f.poses; ++i) b.Named(f.pose[i].name, f.pose[i].v);
				for (int i = 0; i < f.moves; ++i) {
					const auto& m = f.move[i];
					b.Begins(m.name);
					b.Part(m.both ? "right" : "hand");
					for (int k = 0; k < m.countA; ++k) b.Row(m.a[k].v);
					if (m.countB) b.Part(m.both ? "left" : "off");
					for (int k = 0; k < m.countB; ++k) b.Row(m.b[k].v);
					if (m.countCam) b.Part("cam");
					for (int k = 0; k < m.countCam; ++k) b.Row(m.cam[k].v);
				}
			};
			for (const auto& f : Data::kForms) form(f);
			return b.Done();
		}();
		return s_table;
	}

	inline std::shared_ptr<const Table> Parse(std::string_view text, std::string& error)
	{
		Builder b;
		int line = 0;
		const auto bad = [&](std::string_view why) {
			error = "line " + std::to_string(line) + ": " + std::string(why);
			return nullptr;
		};
		while (!text.empty()) {
			++line;
			const auto end = text.find('\n');
			auto row = text.substr(0, end);
			text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
			row = row.substr(0, row.find('#'));
			std::vector<std::string_view> word;
			for (std::size_t i = 0; i < row.size();) {
				const auto from = row.find_first_not_of(" \t\r", i);
				if (from == std::string_view::npos) break;
				i = std::min(row.find_first_of(" \t\r", from), row.size());
				word.push_back(row.substr(from, i - from));
			}
			if (word.empty()) continue;
			std::vector<float> v;
			std::size_t names = 0;
			for (auto w : word) {
				if (w.starts_with('+')) w.remove_prefix(1);
				float x = 0.0f;
				const auto r = std::from_chars(w.data(), w.data() + w.size(), x);
				if (r.ec == std::errc() && r.ptr == w.data() + w.size() && std::isfinite(x)) {
					v.push_back(x);
				} else if (word[names++] != w) {
					return bad("not a number: " + std::string(w));
				}
			}
			const auto& w = word[0];
			if (names > (w == "form" ? 4u : w == "pose" || w == "move" || w == "freeze" ? 2u : 1u)) return bad("not a number: " + std::string(word[names - 1]));
			bool good = false;
			if (w == "form") {
				good = word.size() == 2 ? b.Begin(word[1]) : word.size() == 5 && word[2] == "like" && v.size() == 1 && b.Begin(word[1], word[3], v[0]);
			} else if (w == "fingers") {
				good = v.size() == 5 && b.Fingers({ v[0], v[1], v[2], v[3], v[4] });
			} else if (w == "pose") {
				if (v.size() != 14) return bad("a pose has 14 numbers, not " + std::to_string(v.size()));
				good = b.Named(word[1], { v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8], v[9], v[10], v[11], v[12], v[13] });
			} else if (w == "move") {
				good = word.size() == 2 && b.Begins(word[1]);
			} else if (w == "camera" || w == "size" || w == "slow") {
				good = v.size() == 1 && v[0] >= 0.0f && v[0] <= 10.0f && (w == "camera" || v[0] >= 0.05f);
				if (good) (w == "camera" ? b.Extra().camera : w == "size" ? b.Extra().size : b.Extra().slow) = v[0];
			} else if (w == "gloss") {
				good = v.size() == 3;
				if (good) b.Extra().gloss = Gloss{ v[0], v[1], v[2] };
			} else if (w == "freeze") {
				good = word.size() == 3 && v.size() == 1;
				if (good) {
					b.Extra().freeze = word[1];
					b.Extra().freezeAt = v[0];
				}
			} else if (word.size() == 1 && v.empty()) {
				good = b.Part(w);
			} else if (v.size() == word.size()) {
				if (!b.Numbers()) return bad("numbers without a part above them");
				if (static_cast<int>(v.size()) != b.Numbers()) return bad("needs " + std::to_string(b.Numbers()) + " numbers, not " + std::to_string(v.size()));
				good = b.Row(v.data());
			}
			if (!good) return bad(b.fault.empty() ? "not understood" : b.fault);
		}
		auto table = b.Done();
		if (!table) error = b.fault;
		return table;
	}

	struct Lens
	{
		float x{ 1.0f }, y{ 1.0f }, z{ 1.0f };
	};
	constexpr float kHalf = 0.91633117f;

	inline Lens LensOf(float fov, float aspect = 16.0f / 9.0f, float size = 1.0f)
	{
		const float t = std::tan(std::clamp(fov, 20.0f, 160.0f) * kPi / 360.0f);
		const float kx = t / kHalf, kz = kx * (16.0f / 9.0f) / std::clamp(aspect, 0.5f, 6.0f), k = std::sqrt(kx * kz);
		const float y = std::pow(k, (k > 1.0f ? 0.35f : 0.80f) - 1.0f) / size;
		return { kx * y, y, kz * y };
	}

	inline void Guard(V3& wrist, V3& elbow, float fore, int left, const Lens& k)
	{
		if (wrist.y < 3.0f) return;
		const float hx = kHalf * k.x / k.y, hz = kHalf * 9.0f / 16.0f * k.z / k.y, r = fore * 0.20f;
		const V3 d = Way(elbow - wrist);
		const V3 side = V3{ left ? -1.0f : 1.0f, -hx, 0.0f } * (1.0f / std::sqrt(1.0f + hx * hx));
		const V3 down = V3{ 0.0f, -hz, -1.0f } * (1.0f / std::sqrt(1.0f + hz * hz));
		const auto need = [&](const V3& n) {
			const float raw = (r - Dot(n, wrist)) / fore;
			return std::max(0.0f, std::acos(std::clamp(Dot(n, d), -1.0f, 1.0f)) - std::acos(std::clamp(raw, -0.98f, 0.98f))) + 8.0f * std::max(0.0f, raw - 0.98f);
		};
		const float s = need(side), b = need(down);
		if (s <= 0.0f || b <= 0.0f) return;
		const float w = s * s / (s * s + b * b);
		const V3 n = Way(side * (1.0f - w) + down * w);
		float c = (r * (1.0f - 2.6f * w * (1.0f - w)) - Dot(n, wrist)) / fore;
		if (c > 0.98f) {
			wrist = wrist + n * ((c - 0.98f) * fore);
			c = 0.98f;
		}
		const float a = Dot(n, d);
		elbow = wrist + (a >= c ? d : n * std::max(c, -0.98f) + Way(d - n * a) * std::sqrt(1.0f - c * c)) * fore;
	}

	inline Arm Solve(const Rig& rig, int left, const Shown& p, const Lens& k)
	{
		const auto& of = rig.side[left];
		const float o = left ? -1.0f : 1.0f;
		const V3 e = p.at + Way(p.elbow) * rig.fore;
		V3 wrist{ p.at.x * k.x * o, p.at.y * k.y, p.at.z * k.z };
		V3 elbow = wrist + Way(V3{ e.x * k.x * o, e.y * k.y, e.z * k.z } - wrist) * rig.fore;
		Guard(wrist, elbow, rig.fore, left, k);

		Arm a;
		a.hand = { ToMatrix(left ? Quat{ p.hand.x, -p.hand.y, -p.hand.z, p.hand.w } : p.hand), wrist };

		const V3 fz = Way(wrist - elbow);
		const float c = std::clamp(Dot(a.hand.r.z, fz), -1.0f, 1.0f);
		const M3 swung = (std::abs(c) > 0.99999f ? a.hand.r : About(Way(Cross(a.hand.r.z, fz)), std::acos(c)) * a.hand.r) * of.hand.r.T();
		const V3 hinge = Way(swung.x - fz * Dot(swung.x, fz));
		a.fore = { { hinge, Cross(fz, hinge), fz }, elbow };
		const auto turnOf = [](const M3& m) { return std::atan2(m.x.y - m.y.x, m.x.x + m.y.y); };
		float turn = turnOf(a.fore.r.T() * a.hand.r) - turnOf(of.hand.r);
		while (turn > kPi) turn -= 2.0f * kPi;
		while (turn < -kPi) turn += 2.0f * kPi;
		const float part[2]{ 1.0f, 0.5f };
		for (int i = 0; i < 2; ++i) a.foreTwist[i] = { a.fore.r * RotZ(turn * part[i]) * of.foreTwist[i].r, a.fore.r * of.foreTwist[i].t + elbow };
		const Xf fold{ a.fore.r, elbow + fz * 2.0f };
		a.clavicle = a.upper = a.upperTwist[0] = a.upperTwist[1] = fold;
		a.magic = a.hand * of.magic;
		for (int f = 0; f < 5; ++f) {
			Xf parent = a.hand;
			const float more = (p.finger[f] - 0.35f) * (f == 0 ? 0.7f : 1.0f);
			const float fan = f == 0 ? 0.0f : (static_cast<float>(f) - 2.4f) * (p.spread - 0.5f) * 0.26f * o * -1.0f;
			const float claw = f == 0 ? 0.0f : std::max(0.0f, p.spread - 0.5f) * 2.0f;
			static constexpr float kHook[3]{ -0.30f, 0.42f, 0.36f };
			for (int j = 0; j < 3; ++j) {
				Xf rest = of.finger[f][j];
				const V3 axis = Way(parent.r.T() * a.hand.r.x);
				rest.r = About(axis, more * (j == 0 ? 1.05f : 1.25f) + claw * kHook[j]) * rest.r;
				if (j == 0 && fan != 0.0f) rest.r = About({ 0.0f, 1.0f, 0.0f }, fan) * rest.r;
				a.finger[f][j] = parent * rest;
				parent = a.finger[f][j];
			}
		}
		return a;
	}

	inline Pose Read(const Arm& a, int left, const Lens& k)
	{
		const float o = left ? -1.0f : 1.0f;
		const auto back = [&](const V3& v) { return V3{ v.x * o / k.x, v.y / k.y, v.z / k.z }; };
		Pose p;
		p.at = back(a.hand.t);
		p.elbow = Way(back(a.fore.t) - p.at);
		p.hand = ToQuat(a.hand.r);
		if (left) p.hand = { p.hand.x, -p.hand.y, -p.hand.z, p.hand.w };
		return p;
	}

	inline Xf Kicked(const Xf& view, const Kick& k)
	{
		const float deg = kPi / 180.0f, c = std::cos(k.roll * deg), s = std::sin(k.roll * deg);
		const M3 roll{ { c, 0.0f, -s }, { 0.0f, 1.0f, 0.0f }, { s, 0.0f, c } };
		return { view.r * RotZ(k.yaw * deg) * RotX(k.pitch * deg) * roll, view.t + view.r * V3{ k.side, k.forward, k.up } };
	}

	struct Blow
	{
		float t{ 0.0f };
		std::uint8_t sides{ 1 };
		const char* move{ "slash" };
		float camera{ 1.0f };
		bool power{ false };
	};
	struct Attack
	{
		int count{ 0 };
		Blow blow[6]{};
	};

	inline Attack Choose(std::string_view clip, const BeastArms::Attack& hits, Form form, bool air, int (&turn)[2])
	{
		Attack a;
		const auto has = [&](std::string_view part) { return clip.find(part) != std::string_view::npos; };
		for (int i = 0; i < hits.count && a.count < 6; ++i) {
			const auto& h = hits.hit[i];
			auto& b = a.blow[a.count++];
			b = { h.t, h.sides, "slash", 1.0f, h.power };
			const int hand = h.sides == 2 ? 1 : 0;
			const auto big = [&](const char* move, float camera = 1.0f) {
				b.move = move;
				b.camera = camera;
				b.power = true;
			};
			if (has("attackshove")) {
				big("shove");
				b.sides = 3;
			} else if (has("dualattackpincer")) {
				big("pincer");
				b.sides = 3;
			} else if (has("dualattackburst")) {
				big("rip");
				b.sides = 3;
			} else if (has("dualattackrake")) {
				big(air ? "airslam" : "dualrake");
				b.sides = 3;
			} else if (has("howlexplode")) {
				big("rip");
				b.sides = 3;
			} else if (h.sides == 3) {
				big(has("sprint") ? "pounce" : air ? "airslam" : has("dualattackslam") || has("center") ? "slam" : "scissor");
			} else if (has("backhand") && !(has("combo") && i < 2)) {
				big("back", 1.6f);
			} else if (has("combo")) {
				if (air) {
					big("airslam");
					b.sides = 3;
				} else {
					big(i == 0 ? "hook" : i == 1 ? "slash" : hand ? "gut" : "maul");
				}
			} else if (has("mt_powerattack")) {
				big(air ? "airslam" : hand ? "gut" : "impale");
				if (air) b.sides = 3;
			} else if (h.power) {
				if (air) {
					big("airslam");
					b.sides = 3;
				} else if (has("syncpower")) {
					hand ? big("hook", 1.8f) : big("maul");
				} else if (has("side.hkx")) {
					big("hook", 1.5f);
				} else {
					big(hand ? "gut" : "maul");
				}
			} else {
				static constexpr const char* kLight[4]{ "slash", "hook", "slash", "rake" };
				b.move = air ? (turn[hand] + hand) % 2 ? "hook" : "slash" : kLight[(turn[hand] + hand) % 4];
				++turn[hand];
			}
			if (form == Form::kBear) b.camera *= 1.2f;
		}
		return a;
	}

	enum class Spell : std::uint8_t
	{
		kNone,
		kReady,
		kCharge,
		kHold,
		kStream,
		kRelease,
	};

	struct Input
	{
		Body body{ Body::kNormal };
		bool combat{ true };
		bool tired{ false };
		bool drawn{ true };
		float speed{ 0.0f };
		float accel{ 0.0f };
		bool fours{ false };
		float phase{ 0.0f };
		bool air{ false };
		float rise{ 0.0f };
		float landed{ 9.0f };
		float hard{ 1.0f };
		bool swim{ false };
		bool hover{ false };
		float yaw{ 0.0f }, pitch{ 0.0f };
		Spell spell[2]{ Spell::kNone, Spell::kNone };
		bool dual{ false };
		float leaving[2]{ 0.0f, 0.0f };
		float charge[2]{};
		V3 travel[2]{};

		const Attack* attack{ nullptr };
		std::uint32_t serial{ 0 };
		float time{ 0.0f };
		float across{ 0.0f };
		float stride{ -1.0f };
	};

	class View
	{
#ifdef VPC_VIEW_TEST
		friend struct Peek;
#endif
	public:
		View()
		{
			_side[0].flex = 3.0;
			_side[1].flex = 5.0;
		}

		void Reset(Form form)
		{
			auto table = std::move(_table);
			*this = View{};
			_table = table ? std::move(table) : BuiltIn();
			_form = form;
		}
		void Use(std::shared_ptr<const Table> table)
		{
			if (table) _table = std::move(table);
		}
		Form Of() const { return _form; }
		float Size() const { return _table ? _table->size : 1.0f; }
		Gloss Skin(Form f) const { return _table && _table->gloss ? *_table->gloss : kGloss[f == Form::kLord]; }

		void From(const Pose (&pose)[2], float over = 0.35f)
		{
			for (int a = 0; a < 2; ++a) {
				auto& s = _side[a];
				s.shown = pose[a];
				s.any = true;
				s.speed = {};
				s.join = { true, pose[a], {}, _t, over };
			}
		}
		void Contact(bool power)
		{
			_stop = power ? 0.075f : 0.045f;
			_stopAt = _clock;
			for (int i = _kicks; i-- > 0;) {
				if (_kick[i].start > _clock + 0.12f) continue;
				_kick[i].goal = _kick[i].full;
				_stopAt = _kick[i].start;
				break;
			}
			_thud = 0.0f;
			_thudHard = (power ? 1.5f : 0.8f) * (_form == Form::kLord ? 0.75f : 1.0f);
		}
		bool Striking(int hand) const { return _side[hand].runs && _side[hand].mover.strike; }

		Kick Ride(float dt, const Input& in)
		{
			if (dt <= 0.0f || !_table) return _ridden;
			dt = std::min(dt, 0.1f);
			const bool lord = _form == Form::kLord;
			const float k = lord ? 0.55f : _form == Form::kBear ? 1.15f : 1.0f, still = 1.0f - 0.6f * std::max(_side[0].load, _side[1].load);
			const auto ease = [dt](float& v, float to, float rate) { v += (to - v) * (1.0f - std::exp(-dt * rate)); };
			const auto turn = [](float x) { return std::cos(2.0f * kPi * x); };
			Kick r;

			const float walk = _w.walk * (1.0f - _w.run) * still, run = _w.run * still, low = lord ? -0.07f : 0.04f;
			r.up -= k * (0.8f * walk * turn(2.0f * (_stride - 0.37f)) + 1.7f * run * turn(2.0f * (_stride - low)));
			r.side -= k * (0.35f * walk + (lord ? 1.5f : 0.7f) * run) * turn(_stride - 0.34f);
			r.roll -= (0.20f * walk + 0.45f * run) * turn(_stride - 0.34f);
			r.pitch -= (0.08f * walk + 0.28f * run) * turn(2.0f * (_stride - low - 0.05f));

			if (_w.fours > 0.002f) {
				r.up += 4.2f * k * _w.fours * turn(_leap);
				r.pitch += 1.3f * _w.fours * turn(_leap + 0.25f);
				r.forward += 1.4f * k * _w.fours * turn(_leap + 0.35f);
				r.roll += 0.5f * _w.fours * Wave(0.41);
			}

			ease(_flies, _w.air * std::clamp(in.rise / 500.0f, -1.0f, 0.8f), 6.0f);
			r.pitch += 1.1f * _flies;
			const float dip = in.air ? 0.0f : in.hard * Smooth(0.0f, 0.07f, in.landed) * (1.0f - Smooth(0.10f, 0.48f, in.landed));
			ease(_dip, dip, 45.0f);
			r.up -= 6.0f * k * _dip;
			r.pitch -= 2.4f * _dip;
			r.roll += 0.6f * _dip;

			if (_w.feed > 0.002f) {
				for (int a = 0; a < 2; ++a) {
					float m = _meal + (a ? 0.5f : 0.0f);
					m -= std::floor(m);
					const float tug = _w.feed * Smooth(0.42f, 0.53f, m) * (1.0f - Smooth(0.66f, 0.92f, m)), o = a ? -1.0f : 1.0f;
					r.roll += 1.5f * tug * o;
					r.side += 0.7f * k * tug * o;
					r.pitch += 1.0f * tug;
					r.up += 0.6f * k * tug;
				}
			}

			ease(_lean, std::clamp(in.across / 350.0f, -1.0f, 1.0f) * (1.8f * _w.hover + 0.5f * _w.run) + std::clamp(in.yaw, -2.5f, 2.5f) * (0.7f * _w.hover + 0.5f * _w.fours), 3.5f);
			r.roll += _lean;
			r.up += _w.hover * (0.45f + 0.5f * _w.glide) * Wave(0.43);
			r.side += _w.hover * 0.35f * Wave(0.21, 0.7);

			if (_thud < 0.20f) {
				const float a = _thudHard * std::exp(-_thud / 0.045f) * std::sin(2.0f * kPi * 15.0f * _thud);
				r.pitch += a;
				r.roll -= 0.7f * a;
				_thud += dt;
			}
			for (float* v : { &r.forward, &r.side, &r.up, &r.pitch, &r.yaw, &r.roll }) *v *= _table->camera;
			return _ridden = r;
		}

		void Step(float dt, const Input& in, Shown (&out)[2], Kick& kick)
		{
			if (!_table) _table = BuiltIn();
			const auto& f = _table->Of(_form);
			if (dt <= 0.0f && _side[0].any) {
				out[0] = _last[0];
				out[1] = _last[1];
				kick = _lastKick;
				return;
			}
			if (!_table->freeze.empty() && Frozen(f, out, kick)) return;
			dt = std::clamp(dt, 0.0f, 0.1f) * _table->slow;
			const bool entering = _fresh && !_side[0].any;
			if (_fresh) {
				_fresh = false;
				Weights(10.0f, in);
				for (int a = 0; a < 2; ++a) {
					if (!_side[a].any) _side[a].shown = Base(in, a);
					_side[a].any = true;
				}
			}
			if (in.attack && in.serial != _serial) {
				_serial = in.serial;
				_clipFrom = _clip = in.time - dt;
				_rate = 1.0f;
				Begin(*in.attack, _clipFrom, f);
			}
			_went = 0.0f;
			Weights(dt, in);
			Doing(f, in);
			Clock(dt, in, f);

			bool busy[2]{ Busy(0), Busy(1) };
			const float k = _form == Form::kLord ? 0.6f : 1.0f;
			for (int a = 0; a < 2; ++a) {
				auto& s = _side[a];
				const float o = a ? -1.0f : 1.0f, n = static_cast<float>(a);
				const Pose base = Base(in, a);
				Pose p = base;
				const int c = SpellOf(in, a);
				const bool out_ = c == kLeaves || c == kBothLeave;
				if (c != s.spell) {
					if (busy[a] && _clock - s.start > s.mover.last && !s.mover.hold) busy[a] = s.runs = false;
					const float blend = c == kHold && s.spell == kCharge ? 0.06f : 0.20f;
					s.join = { s.any && !entering, s.shown, s.speed, _t, blend };
					s.spell = c;
					if (c == kLeaves || (c == kBothLeave && !a)) {
						if (const auto* m = f.Find(c == kLeaves ? "release" : "dualrelease")) AddKick(*m, _clock, a == 1, 1.0f, 1.0f);
					}
				}
				if (out_) {
					const auto* m = f.Find(c == kBothLeave ? "dualrelease" : "release");

					p = s.join.from;
					if (m && m->a.size() > 2) p = BeastView::Mix(p, m->a[2].p, Smooth(0.0f, 0.10f, Since(s.join.at)));
				} else if (c != kNothing) {
					p = f.pose[c];

					const auto origin = BeastView::Mix(f.pose[kFight], f.pose[kHover], _w.hover);
					p.at = p.at + (base.at - origin.at) * (c == kSpell ? 0.23f : 0.10f);
					const float bank = o * _bank * _w.hover;
					if (c == kSpell) {
						p.at = p.at + V3{ -1.7f, 2.3f - 1.3f * bank, 3.8f - 0.7f * bank + (a ? 0.35f : 0.0f) };
						p.hand = Norm(Mul(FromVector({ -0.055f * _w.glide, 0.11f * bank, 0.05f * _w.glide }), p.hand));
						p.curl += 0.065f * _w.glide;
					} else if (c == kCharge) {
						p.at = p.at + V3{ -0.5f, 1.3f, 2.2f };
						p.curl -= 0.12f;
						Pose held = f.pose[kHold];
						held.at = held.at + V3{ -1.7f, 2.5f, 0.8f } + (base.at - origin.at) * 0.10f;
						p = BeastView::Mix(p, held, Smooth(0.35f, 1.0f, in.charge[a]));
					} else if (c == kHold) {
						p.at = p.at + V3{ -1.7f, 2.5f, 0.8f };
					}
					if (in.leaving[a] > 0.0f && (c == kHold || c == kDualHold)) {
						const float t = in.leaving[a];
						const auto& d = in.travel[a];
						const float arc = Smooth(0.0f, 0.10f, t) * (1.0f - Smooth(0.26f, 0.40f, t));
						const float pull = Smooth(0.0f, 0.17f, t) * (1.0f - Smooth(0.18f, 0.33f, t));

						const float side = std::clamp(d.x * 0.48f, -5.0f, 5.0f);
						const float thrust = std::clamp(d.y * 0.48f, -5.0f, 9.0f);
						const float lift = std::clamp(d.z * 0.48f, -4.0f, 7.0f);
						p.at = p.at + V3{ side, thrust, lift } * arc + V3{ 1.0f, -2.2f, 1.0f } * pull;
						p.curl += 0.10f * pull;
						const auto* release = f.Find(c == kDualHold ? "dualrelease" : "release");
						if (release && release->a.size() > 1) {
							p = BeastView::Mix(p, release->a[1].p, Smooth(0.19f, 0.39f, t));
						}
					}
				}
				if (s.join.any && !out_ && Since(s.join.at) < s.join.over) p = BeastView::Mix(Carried(s.join), p, Smooth(0.0f, s.join.over, Since(s.join.at)), s.join.side);
				if (busy[a]) p = s.mover.At(_clock - s.start, p);
				const auto toward = [dt](float& v, float to, float rate) { v += (to - v) * (1.0f - std::exp(-dt * rate)); };
				toward(s.load, busy[a] ? 1.0f : 0.0f, 14.0f);
				toward(s.free, !busy[a] && c == kNothing ? 1.0f : 0.0f, 14.0f);
				const float quiet = 1.0f - 0.75f * s.load;
				float shake = 0.0f;
				if (busy[a] && s.mover.waits) {
					const float w0 = s.mover.wait[0], w1 = s.mover.wait[1], q = _clock - s.start;
					shake = 0.45f * Smooth(0.0f, 1.0f, (q - w0) / std::max(0.08f, w1 - w0)) * (1.0f - Smooth(w1, w1 + 0.05f, q)) * Smooth(0.08f, 0.30f, w1 - w0);
				}

				const float period = 3.4f - 1.9f * _w.tired;
				_breath[a] += dt / period;
				_breath[a] -= std::floor(_breath[a]);
				const float turn = 2.0f * kPi * _breath[a], breath = std::sin(turn - (a ? 0.35f : 0.0f)) + 0.25f * std::sin(2.0f * turn);
				V3 more = V3{ 0.7f * Wave(a ? 0.11 : 0.137, n), 0.5f * breath, (1.1f + 0.8f * _w.tired) * breath } * (k * quiet);
				if (_w.hover > 0.01f) more = more + V3{ 0.5f * Wave(0.21, n), 0.0f, Wave(0.31, 0.9 * n) } * (k * quiet * _w.hover);
				const bool drains = c == kDrain || c == kDualDrain;
				toward(s.power, c == kCharge ? 0.035f : c == kHold ? 0.07f : c == kDualHold || drains ? 0.09f : 0.0f, 12.0f);
				toward(s.drain, drains ? 0.6f : 0.0f, 6.0f);
				more = more + V3{ Wave(11.3, n), 0.5f * Wave(9.1), Wave(13.7, 2.0 * n) } * s.power;
				more.y += s.drain * Wave(0.35);
				if (s.mover.hold && busy[a]) shake = 1.1f * Smooth(0.5f, 0.8f, _clock - s.start);
				toward(s.shake, shake, 25.0f);
				more = more + V3{ Wave(11.3, n), 0.4f * Wave(7.3), 0.8f * Wave(13.1, 1.0) } * (s.shake * k);

				const float aim[4]{ std::clamp(-in.yaw * 1.6f, -4.5f, 4.5f) * o, std::clamp(-in.accel * 0.004f, -2.5f, 2.5f), std::clamp(in.pitch * 1.3f - (in.air && in.rise > 0.0f && _airTime < 0.12f ? 3.5f : 0.0f), -5.0f, 5.0f), std::clamp(-in.yaw * 2.5f, -8.0f, 8.0f) };
				s.sway.Step(aim, a ? 2.2f : 2.6f, dt);
				more = more + V3{ s.sway.x[0], s.sway.x[1], s.sway.x[2] } * (k * (1.0f - 0.4f * s.load) * (1.0f - 0.38f * _w.hover));
				const float roll = (2.5f * Wave(0.19, 1.7 * n) * quiet + s.sway.x[3] * o) * kPi / 180.0f;
				float finger[5];
				for (int i = 0; i < 5; ++i) finger[i] = 0.045f * Wave(0.31, 2.0 * 3.14159265358979 * 0.17 * i + n) * quiet;

				const float tf = Since(s.flex);
				if (tf > 0.9f) {
					++s.flexed;
					const float r = 0.754877666f * static_cast<float>(s.flexed) + 0.37f * n;
					s.flex = _t + 5.0 + 4.0 * (r - std::floor(r));
				} else if (tf > 0.0f) {
					for (int i = 0; i < 5; ++i) {
						const float late = tf - 0.04f * static_cast<float>(4 - i);
						finger[i] += s.free * (-0.28f * Smooth(0.0f, 0.12f, tf) * (1.0f - Smooth(0.18f, 0.30f, late)) + 0.30f * Smooth(0.18f, 0.34f, late) * (1.0f - Smooth(0.45f, 0.85f, tf)));
					}
				}
				if (s.runs && !busy[a]) s.runs = false;
				const float old = std::pow(0.5f, dt * 60.0f);
				s.speed = s.any ? s.speed * old + (p.at - s.shown.at) * ((1.0f - old) / std::max(dt, 1e-3f)) : V3{};
				s.shown = p;
				s.any = true;
				static_cast<Pose&>(out[a]) = p;
				out[a].at = p.at + more;
				out[a].hand = Norm(Mul(FromVector({ 0.0f, roll, 0.0f }), p.hand));
				for (int i = 0; i < 5; ++i) out[a].finger[i] = p.curl + finger[i] + f.finger[i];
				_last[a] = out[a];
			}
			float sum[6];
			for (int n = 0; n < 6; ++n) sum[n] = _tail[n] *= std::exp(-dt * 11.0f);
			int left = 0;
			for (int i = 0; i < _kicks; ++i) {
				auto& c = _kick[i];
				c.strength += (c.goal - c.strength) * (1.0f - std::exp(-dt * 60.0f));
				c.curve.AddTo(sum, _clock - c.start, c.left, c.strength);
				if (_clock - c.start < 0.8f || c.hold) _kick[left++] = c;
			}
			_kicks = left;
			for (float& v : sum) v *= _table->camera;
			_lastKick = { sum[0], sum[1], sum[2], sum[3], sum[4], sum[5] };
			kick = _lastKick;
		}

	private:
		static constexpr int kNothing = -1, kLeaves = 100, kBothLeave = 101;
		static constexpr float kGone = 0.10f;

		struct Mover
		{
			Track track{};
			float hit{ 0.0f }, last{ 0.0f }, end{ 0.0f }, wait[2]{};
			bool strike{ false }, hold{ false }, waits{ false };

			Mover() = default;
			Mover(const std::vector<Key>& move, float toHit, const Pose& from, const V3& speed, bool striking, bool lord) : hit(toHit), strike(striking)
			{
				const float size = lord ? 0.6f : 1.0f;
				std::size_t neg = 0;
				while (neg < move.size() && move[neg].t < -1e-4f) ++neg;
				Key keys[Track::kMost + 4]{};
				int n = 0;
				const auto add = [&](float t, const Pose& p) {
					if (n < Track::kMost) keys[n++] = { t, p };
				};
				add(0.0f, from);
				if (striking && neg) {
					Key coil = move[0];

					if (neg > 1 && Len(from.at - coil.p.at) > Len(from.at - move[1].p.at)) coil.p = BeastView::Mix(from, move[1].p, from.at.z > move[1].p.at.z + 12.0f ? 1.0f : 0.55f);
					if (toHit >= 0.30f && neg > 1) {
						const float till = toHit + move[1].t - 0.09f, there = std::min(0.15f, std::max(0.08f, till));
						add(there, coil.p);
						if (till > there + 0.04f) {
							Pose q = BeastView::Mix(coil.p, move[1].p, 0.10f + 0.30f * Smooth(0.10f, 0.45f, till - there));
							q.curl -= 0.12f * Smooth(0.1f, 0.4f, till - there);
							add(till, q);
							waits = true;
							wait[0] = there;
							wait[1] = till;
						}
						for (std::size_t i = 1; i < neg; ++i) add(toHit + move[i].t, move[i].p);
					} else {
						const float a = std::min(1.0f, toHit / 0.22f);
						for (std::size_t i = neg > 1 ? 1 : 0; i < neg; ++i) {
							const bool wind = move[i].t < -0.06f;
							const float t = toHit + move[i].t * (wind ? a : std::max(a, 0.75f));
							if (t > 0.025f) add(t, wind ? BeastView::Mix(from, move[i].p, std::min(1.0f, std::max(0.55f, toHit / 0.16f))) : move[i].p);
						}
					}
				} else {
					for (std::size_t i = 1; i < neg; ++i) {
						const float t = toHit + move[i].t * std::min(1.0f, toHit / 0.22f);
						if (t > 0.03f) add(t, move[i].p);
					}
				}

				for (std::size_t i = neg || move.size() < 3 ? neg : 1; i < move.size(); ++i) {
					if (toHit + move[i].t > keys[n - 1].t + 0.004f) add(toHit + move[i].t, move[i].p);
				}

				if (lord && striking) {
					for (int i = 1; i + 1 < n; ++i) {
						const float d = keys[i].t - toHit;
						const float stretch = Smooth(-0.14f, -0.01f, d) * (1.0f - Smooth(0.035f, 0.18f, d));
						auto& at = keys[i].p.at;
						at.y += std::clamp(37.0f - at.y, 0.0f, 10.5f) * stretch;
						at.x *= 1.0f + 0.25f * stretch;
						at.z -= 1.4f * stretch;
					}
				}

				const float most_ = (striking ? 1100.0f : 360.0f) * size, turn = (striking ? 2200.0f : 800.0f) * kPi / 180.0f;
				const auto takes = [&](int i) { return std::max(Len(keys[i].p.at - keys[i - 1].p.at) / most_, Len(TurnTo(keys[i - 1].p.hand, keys[i].p.hand)) / turn); };
				const auto need = [&] { return std::max(takes(1), striking ? 0.0f : std::min(0.10f, Len(keys[1].p.at - keys[0].p.at) / (140.0f * size))); };
				while (n > 3 && keys[1].t < need() && keys[1].t < toHit - 1e-4f) {
					std::copy(keys + 2, keys + n, keys + 1);
					--n;
				}
				if ((toHit <= 0.01f || !striking) && n > 2 && keys[1].t < need()) {
					const float d = need() - keys[1].t;
					for (int i = 1; i < n; ++i) keys[i].t += d;
				}
				for (int i = 2; !striking && i < n; ++i) {
					const float d = takes(i) - (keys[i].t - keys[i - 1].t);
					for (int j = i; d > 0.0f && j < n; ++j) keys[j].t += d;
				}
				const auto most = [](float v) { return std::clamp(v, -400.0f, 400.0f); };
				track = Track(keys, n, { most(speed.x), most(speed.y), most(speed.z) });
				last = n > 2 ? track.Time(n - 2) : 0.0f;
				end = n ? track.Time(n - 1) : 0.0f;
			}
			Side180 side{};
			Pose At(float t, const Pose& base)
			{
				if (strike && !hold && t > 0.0f && t < last) {
					const float d = t - hit;
					const float width = std::min(0.17f, d < 0.0f ? hit : last - hit);
					if (width > 0.001f && std::abs(d) < width) {
						const float a = 1.0f - d * d / (width * width);
						t -= 0.36f * d * a * a;
					}
				}
				if (hold || t <= last) return track.At(t);
				return BeastView::Mix(track.At(t), base, Smooth(last, end, t), side);
			}
		};
		struct Join
		{
			bool any{ false };
			Pose from{};
			V3 speed{};
			double at{ 0.0 };
			float over{ 0.25f };
			Side180 side{};
		};
		struct Spring
		{
			float x[4]{}, v[4]{};
			void Step(const float (&aim)[4], float hz, float dt)
			{
				const float w = 2.0f * kPi * hz;
				const int n = std::max(1, static_cast<int>(std::ceil(dt / 0.004f)));
				const float h = dt / static_cast<float>(n);
				for (int i = 0; i < n; ++i) {
					for (int q = 0; q < 4; ++q) {
						v[q] += (w * w * (aim[q] - x[q]) - 2.0f * 0.55f * w * v[q]) * h;
						x[q] += v[q] * h;
					}
				}
			}
		};
		struct Side
		{
			bool any{ false };
			Pose shown{};
			V3 speed{};
			bool runs{ false };
			Mover mover{};
			float start{ 0.0f };
			bool later{ false };
			float laterAt{ 0.0f }, laterHit{ 0.0f };
			std::vector<Key> laterKeys;
			Join join{};
			int spell{ kNothing };
			Spring sway{};
			float load{ 0.0f }, free{ 1.0f }, shake{ 0.0f }, power{ 0.0f }, drain{ 0.0f };
			double flex{ 0.0 };
			int flexed{ 0 };
		};
		struct Shake
		{
			Curve curve{};
			float start{ 0.0f };
			float strength{ 0.55f }, goal{ 0.55f }, full{ 1.0f };
			bool left{ false }, hold{ false };
		};
		struct Queued
		{
			Blow blow{};
			float hit{ 0.0f };
			bool begun{ false };
		};

		Pose Carried(const Join& j) const
		{
			const float u = std::clamp(Since(j.at) / j.over, 0.0f, 1.0f), far_ = j.over / 3.0f * (1.0f - (1.0f - u) * (1.0f - u) * (1.0f - u));
			const auto most = [](float v) { return std::clamp(v, -200.0f, 200.0f); };
			Pose p = j.from;
			p.at = p.at + V3{ most(j.speed.x), most(j.speed.y), most(j.speed.z) } * far_;
			return p;
		}

		float Since(double when) const { return static_cast<float>(_t - when); }
		float Wave(double hz, double more = 0.0) const { return static_cast<float>(std::sin(2.0 * 3.14159265358979 * hz * _t + more)); }
		bool Busy(int a) const { return _side[a].runs && _clock - _side[a].start < _side[a].mover.end; }

		void Run(int a, const std::vector<Key>& keys, float toHit, bool strike)
		{
			auto& s = _side[a];
			s.mover = Mover(keys, toHit, s.shown, s.speed, strike, _form == Form::kLord);
			s.start = _clock - _went;
			s.runs = true;
			s.later = false;
		}
		template <class F>
		void Drop(F test)
		{
			int left = 0;
			for (int i = 0; i < _kicks; ++i) {
				if (test(_kick[i])) {
					_kick[i].curve.AddTo(_tail, _clock - _kick[i].start, _kick[i].left, _kick[i].strength);
				} else {
					_kick[left++] = _kick[i];
				}
			}
			_kicks = left;
		}
		void AddKick(const Move& m, float at, bool left, float strength, float full, bool hold = false)
		{
			if (!m.cam.Count()) return;
			if (_kicks >= static_cast<int>(_kick.size())) Drop([this](const Shake& c) { return &c == &_kick[0]; });
			_kick[_kicks++] = { m.cam, at, 0.0f, strength, full, left, hold };
		}

		void Weights(float dt, const Input& in)
		{
			const auto ease = [dt](float& v, float to, float rate) { v += (to - v) * (1.0f - std::exp(-dt * rate)); };
			const bool ground = !in.air && !in.swim && !in.hover, fours = in.fours && !in.air;
			ease(_w.combat, in.combat ? 1.0f : 0.0f, in.combat ? 4.0f : 1.2f);
			ease(_w.walk, ground && !fours ? std::clamp(in.speed / 90.0f, 0.0f, 1.0f) : 0.0f, 7.0f);
			ease(_w.run, ground && !fours ? std::clamp((in.speed - 120.0f) / 220.0f, 0.0f, 1.0f) : 0.0f, 7.0f);
			ease(_w.fours, fours ? 1.0f : 0.0f, 9.0f);
			ease(_w.air, in.air && !in.hover ? 1.0f : 0.0f, 12.0f);
			ease(_w.fall, in.rise < -20.0f ? 1.0f : 0.0f, 5.0f);
			ease(_w.swim, in.swim ? 1.0f : 0.0f, 6.0f);
			ease(_w.hover, in.hover ? 1.0f : 0.0f, 5.0f);
			ease(_w.glide, in.hover ? std::clamp(in.speed / 350.0f, 0.0f, 1.0f) : 0.0f, 4.0f);
			ease(_bank, in.hover ? std::clamp(in.across / 380.0f + in.yaw * 0.18f, -1.0f, 1.0f) : 0.0f, 5.0f);
			ease(_w.away, !in.drawn || in.body == Body::kBatDash || in.body == Body::kPaired ? 1.0f : 0.0f, 8.0f);
			ease(_w.tired, in.tired ? 1.0f : 0.0f, 0.6f);
			ease(_w.feed, in.body == Body::kFeed ? 1.0f : 0.0f, 5.0f);
			const float impact = 0.9f * in.hard * Smooth(0.0f, 0.07f, in.landed) * (1.0f - Smooth(0.14f, 0.55f, in.landed));
			ease(_w.land, impact * (1.0f - _w.fours), 45.0f);
			float ahead = in.phase - _leap + 0.5f;
			ahead -= std::floor(ahead) + 0.5f;
			_leap += _w.fours < 0.01f ? ahead : std::clamp(ahead, -6.0f * dt, 6.0f * dt);
			_leap -= std::floor(_leap);
		}

		void Whole(const Beast& f, const char* name, float toHit, bool hold)
		{
			const auto* m = f.Find(name);
			if (!m) return;
			_queue.clear();
			for (int a = 0; a < 2; ++a) {
				Run(a, a ? m->b : m->a, toHit, false);
				auto& mv = _side[a].mover;
				mv.hold = hold;
				if (hold) mv.end = 99.0f;
			}
			AddKick(*m, _clock + toHit, false, 1.0f, 1.0f, hold);
		}
		void Doing(const Beast& f, const Input& in)
		{
			if (in.body == _body) return;
			const auto holds = [](Body b) { return b == Body::kHowl || b == Body::kChange; };
			if (in.body == Body::kHowl) Whole(f, "howl", 0.45f, true);
			if (in.body == Body::kChange) Whole(f, "howl", 0.22f, true);
			if (in.body == Body::kStagger) Whole(f, "stagger", 0.0f, false);
			if (holds(_body) && !holds(in.body)) {
				for (auto& s : _side) {
					if (!s.runs || !s.mover.hold) continue;
					s.runs = false;
					s.join = { true, s.shown, s.speed, _t, 0.5f };
				}
				Drop([](const Shake& c) { return c.hold; });
			}
			_body = in.body;
		}

		void Begin(const Attack& attack, float time, const Beast& f)
		{
			Drop([this](const Shake& c) { return c.start >= _clock; });
			for (auto& s : _side) s.start -= _clock;
			for (int i = 0; i < _kicks; ++i) _kick[i].start -= _clock;
			_queue.clear();
			for (int i = 0; i < attack.count; ++i) {
				if (attack.blow[i].t - time > -0.05f) _queue.push_back({ attack.blow[i], attack.blow[i].t - time, false });
			}
			_side[0].later = _side[1].later = false;
			_clock = _behind = _stop = _went = 0.0f;
			if (_queue.empty()) return;

			const auto& q = _queue.back();
			const float want = q.blow.sides == 2 ? 0.25f : 0.75f, hz = 0.75f + 0.62f * _w.run, off = want - (_stride + (q.hit + 0.24f) * hz) + 0.5f;
			_nudge = off - std::floor(off) - 0.5f;
			_nudgeRate = _nudge / std::max(0.25f, q.hit);
			Pump(f);
		}
		void Pump(const Beast& f)
		{
			for (std::size_t i = 0; i < _queue.size(); ++i) {
				auto& q = _queue[i];
				if (q.begun) continue;
				if (i && _clock + 1e-6f < _queue[i - 1].hit + 0.06f) break;
				const auto* m = f.Find(q.blow.move);
				if (!m) m = f.Find("slash");
				if (!m) break;
				const float toHit = q.hit - _clock + _went;
				for (int a = 0; a < 2; ++a) {
					const bool strike = m->both || (a == 1) == (q.blow.sides == 2);
					const auto& part = m->both ? (a ? m->b : m->a) : strike ? m->a : m->b;
					if (part.empty()) continue;
					auto& s = _side[a];

					if (!strike && s.runs && s.mover.strike && s.start + s.mover.last > _clock + 0.02f) {
						s.later = true;
						s.laterAt = s.start + s.mover.last;
						s.laterHit = q.hit;
						s.laterKeys = part;
						continue;
					}
					Run(a, part, toHit, strike);
				}
				AddKick(*m, q.hit, q.blow.sides == 2, 0.55f * q.blow.camera, q.blow.camera);
				q.begun = true;
			}
		}
		void Lost()
		{
			for (auto& s : _side) {
				s.later = false;
				if (!s.runs || !s.mover.strike || _clock - s.start >= s.mover.hit) continue;
				s.runs = false;
				s.join = { true, s.shown, s.speed, _t, 0.25f };
			}
			std::erase_if(_queue, [](const Queued& q) { return !q.begun; });
			Drop([this](const Shake& c) { return c.start > _clock; });
		}

		void Clock(float dt, const Input& in, const Beast& f)
		{
			_meal += dt / 0.66f;
			_meal -= std::floor(_meal);
			_airTime = in.air ? _airTime + dt : 0.0f;
			_t += dt;
			const float push = std::copysign(std::min(std::abs(_nudge), std::abs(_nudgeRate) * dt), _nudge);
			_nudge -= push;
			_stride += dt * (0.75f + 0.62f * _w.run) + push;
			if (in.stride >= 0.0f && _w.walk > 0.01f) {
				float ahead = in.stride - _stride + 0.5f;
				ahead -= std::floor(ahead) + 0.5f;
				_stride += std::clamp(ahead * (1.0f - std::exp(-dt * 8.0f)), -0.7f * dt, 0.7f * dt);
			}
			_stride -= std::floor(_stride);
			_stroke += dt / 1.5f;
			_stroke -= std::floor(_stroke);

			float rate = 1.0f;
			if (_stop > 0.0f) {
				const float way = dt * _rate, first = way > 0.0f ? std::clamp((_stopAt - _clock) / way, 0.0f, 1.0f) : 0.0f, rest = dt * (1.0f - first);
				rate = first + (1.0f - first) * 0.08f;
				_stop -= rest;
				_behind += rest * _rate * 0.92f;
			} else if (_behind > 0.0f) {
				rate = 1.35f;
				_behind = std::max(0.0f, _behind - dt * _rate * 0.35f);
			}

			const float went = in.time - _clip;
			const bool follows = in.attack && _table->slow == 1.0f && dt > 0.0f;
			if (follows && went > -0.001f && went < 0.15f) _rate += (std::clamp(went / dt, 0.3f, 3.0f) - _rate) * (1.0f - std::exp(-dt * 12.0f));
			if (!in.attack) _rate += (1.0f - _rate) * (1.0f - std::exp(-dt * 12.0f));
			_clip = in.time;
			const float before = _clock;
			_clock += dt * rate * _rate;
			if (follows) {
				const float step = _clock - before, off = (in.time - _clipFrom - _behind - _clock) * (1.0f - std::exp(-dt * 20.0f));
				_clock += std::clamp(off, -0.5f * step, 0.4f * step);
			}
			_went = _clock - before;

			const bool was = _gone > kGone;
			_gone = in.attack ? 0.0f : _gone + dt;
			if (_gone > kGone && !was) Lost();
			if (!_queue.empty()) Pump(f);
			for (int a = 0; a < 2; ++a) {
				auto& s = _side[a];
				if (!s.later || _clock < s.laterAt) continue;
				s.later = false;
				if (s.laterHit - _clock > -0.05f) {
					const auto keys = std::move(s.laterKeys);
					Run(a, keys, s.laterHit - _clock + _went, false);
				}
			}
		}

		int SpellOf(const Input& in, int a) const
		{
			if (_form != Form::kLord) return kNothing;
			switch (in.spell[a]) {
			case Spell::kReady: return in.drawn ? kSpell : kNothing;
			case Spell::kCharge: return in.dual ? kDualHold : kCharge;
			case Spell::kHold: return in.dual ? kDualHold : kHold;
			case Spell::kStream: return in.dual ? kDualDrain : kDrain;
			case Spell::kRelease: return in.dual ? kBothLeave : kLeaves;
			default: return kNothing;
			}
		}

		Pose Base(const Input& in, int a) const
		{
			const auto& f = _table->Of(_form);
			const auto P = [&](int i) -> const Pose& { return f.pose[i]; };
			const float k = _form == Form::kLord ? 0.6f : 1.0f, half = a ? 0.5f : 0.0f;
			Pose p = BeastView::Mix(P(kRest), P(kFight), _w.combat);
			const float ph = 2.0f * kPi * (_stride + half), sw = std::sin(ph);
			if (_w.walk > 0.002f) p.at = p.at + V3{ -0.5f * sw, 1.7f * sw, 0.9f * std::cos(2.0f * ph) } * (k * _w.walk);
			if (_w.run > 0.002f) p = BeastView::Mix(p, BeastView::Mix(P(kRunBack), P(kRunFront), 0.5f + 0.5f * sw), _w.run);
			if (_w.hover > 0.002f && _form == Form::kLord) p = BeastView::Mix(p, BeastView::Mix(P(kHover), P(kGlide), _w.glide), _w.hover);
			if (_w.fours > 0.002f) p = BeastView::Mix(p, Around(f.fours, _leap + (a ? 0.0f : 0.13f)), _w.fours);
			if (_w.air > 0.002f) p = BeastView::Mix(p, BeastView::Mix(P(kRise), P(kFall), _w.fall), _w.air);
			if (_w.land > 0.002f) p = BeastView::Mix(p, P(kLand), _w.land);
			if (_w.swim > 0.002f) p = BeastView::Mix(p, Around(f.swim, _stroke), _w.swim);
			if (_w.feed > 0.002f) {
				float m = _meal + half;
				m -= std::floor(m);
				Pose q = BeastView::Mix(P(kFeedPull), P(kFeedDig), Smooth(0.0f, 0.30f, m) * (1.0f - Smooth(0.42f, 0.95f, m)));
				const float tug = Smooth(0.42f, 0.55f, m) * (1.0f - Smooth(0.70f, 0.95f, m));
				q.at = q.at + V3{ Wave(13.0), 0.0f, Wave(11.0, a) } * (k * tug * 0.7f);
				p = BeastView::Mix(p, q, _w.feed);
			}
			if (_w.away > 0.002f) p = BeastView::Mix(p, P(kAway), _w.away);
			return p;
		}
		static Pose Around(const Track& loop, float phase) { return loop.At(phase - std::floor(phase)); }

		bool Frozen(const Beast& f, Shown (&out)[2], Kick& kick)
		{
			const auto* m = f.Find(_table->freeze);
			if (!m || m->a.empty()) return false;
			for (int a = 0; a < 2; ++a) {
				const auto& part = a && !m->b.empty() ? m->b : m->a;
				static_cast<Pose&>(out[a]) = Track(part.data(), static_cast<int>(part.size())).At(_table->freezeAt);
				for (int i = 0; i < 5; ++i) out[a].finger[i] = out[a].curl + f.finger[i];
			}
			float sum[6]{};
			m->cam.AddTo(sum, _table->freezeAt, false, _table->camera);
			kick = { sum[0], sum[1], sum[2], sum[3], sum[4], sum[5] };
			return true;
		}

		struct
		{
			float combat{ 0.0f }, walk{ 0.0f }, run{ 0.0f }, fours{ 0.0f }, air{ 0.0f }, fall{ 0.0f }, swim{ 0.0f }, hover{ 0.0f }, glide{ 0.0f }, away{ 0.0f }, tired{ 0.0f }, feed{ 0.0f }, land{ 0.0f };
		} _w;
		std::shared_ptr<const Table> _table;
		Form _form{ Form::kWolf };
		Body _body{ Body::kNormal };
		Side _side[2]{};
		std::array<Shake, 8> _kick{};
		int _kicks{ 0 };
		float _bank{ 0.0f };
		bool _fresh{ true };
		float _breath[2]{};
		float _tail[6]{};
		std::vector<Queued> _queue;
		std::uint32_t _serial{ 0 };
		double _t{ 0.0 };
		float _clock{ 0.0f };
		float _went{ 0.0f }, _stop{ 0.0f }, _stopAt{ 0.0f }, _behind{ 0.0f }, _clipFrom{ 0.0f }, _clip{ 0.0f }, _rate{ 1.0f }, _gone{ 1.0f };
		float _flies{ 0.0f }, _dip{ 0.0f }, _lean{ 0.0f }, _thud{ 9.0f }, _thudHard{ 0.0f };
		float _stride{ 0.0f }, _stroke{ 0.0f }, _leap{ 0.0f }, _meal{ 0.0f }, _airTime{ 0.0f }, _nudge{ 0.0f }, _nudgeRate{ 0.0f };
		Shown _last[2]{};
		Kick _lastKick{}, _ridden{};
	};
}
