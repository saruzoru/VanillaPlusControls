// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once

#include <array>
#include <mutex>
#include <utility>

namespace VPC
{
	class HoldViews
	{
	public:
		enum class Let
		{
			kNothing,
			kRelease,
			kStop
		};

		void Graphs(const void* a_third, const void* a_first)
		{
			std::lock_guard lk(_mutex);
			if (_graphs[0] == a_third && _graphs[1] == a_first) return;
			_graphs = { a_third, a_first };
			Clear();
		}

		void Reset()
		{
			std::lock_guard lk(_mutex);
			Clear();
		}

		bool Start(const void* a_graph)
		{
			std::lock_guard lk(_mutex);
			const int g = Index(a_graph);
			_over = false;
			if (g < 0) {
				_held = { true, true };
				return true;
			}
			_held[g] = true;
			_unseen = g != _shown && !_held[_shown];
			return g == _shown || _held[_shown];
		}

		bool End(const void* a_graph)
		{
			std::lock_guard lk(_mutex);
			const int g = Index(a_graph);
			if (g < 0 || (_held[0] && _held[1])) {
				_held = {};
				return true;
			}
			if (_held[1 - g]) _over = true;
			const bool own = g == _shown || _held[g] || !_held[_shown];
			_held[g] = false;
			return own;
		}

		int View(bool a_first)
		{
			std::lock_guard lk(_mutex);
			const int before = std::exchange(_shown, a_first ? 1 : 0);
			if (before == _shown || _held[0] == _held[1]) return 0;
			_unseen = false;
			_age = _retry = 0.0f;
			return _held[_shown] ? 1 : -1;
		}

		Let Update(float a_dt, float a_windUp)
		{
			std::lock_guard lk(_mutex);
			if (!_held[1 - _shown] || _held[_shown]) {
				_age = _retry = 0.0f;
				return Let::kNothing;
			}
			_age += a_dt;
			_retry -= a_dt;
			if (_retry > 0.0f || _age < 0.1f) return Let::kNothing;
			if (_age > 3.5f) {
				_held = {};
				return Let::kStop;
			}
			if (_unseen) {
				if (_age < a_windUp) return Let::kNothing;
				_retry = 0.1f;
				return Let::kRelease;
			}

			if (!_over && _age < 1.5f) return Let::kNothing;
			_retry = 0.25f;
			return Let::kStop;
		}

	private:
		int Index(const void* a_graph) const
		{
			if (!_graphs[1] || !a_graph) return -1;
			return a_graph == _graphs[1] ? 1 : a_graph == _graphs[0] ? 0 : -1;
		}

		void Clear()
		{
			_held = {};
			_unseen = _over = false;
			_age = _retry = 0.0f;
		}

		std::mutex _mutex;
		std::array<const void*, 2> _graphs{};
		std::array<bool, 2> _held{};
		int _shown{ 0 };
		bool _unseen{ false };
		bool _over{ false };
		float _age{ 0.0f }, _retry{ 0.0f };
	};
}
