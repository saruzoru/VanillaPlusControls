// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#pragma once
#include "pch.h"

namespace VPC::BeastFirstPerson
{
	void ResolveEarly();
	void Install();
	void OnDataLoaded();
	void OnGameLoaded();
	void OnGameStarted(bool newGame);
	void OnSaveGame();

	void UpdateView(float dt);
	void Update(float dt);
	void ResetState();

	bool Active();
	bool Changing();
	const char* LeftTo();

	bool HeadStyleAllowed();
	bool HeadViewReady();
	bool HeadViewWanted();
	void ToggleHeadView();

	void NoteHit(bool power);

	void NoteClip(const RE::hkbClipGenerator* clip, const RE::hkbContext& ctx);
}
