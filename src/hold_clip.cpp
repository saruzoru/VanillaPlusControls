// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Saruzoru

#include "hold_clip.h"

#include "config.h"
#include "havok_clip_replacer.h"
#include "hold_gate.h"
#include "hold_point.h"

namespace VPC::HoldClip
{
	namespace
	{
		std::string FileOf(const char* a_path)
		{
			std::string s = a_path ? a_path : "";
			if (const auto cut = s.find_last_of("\\/"); cut != std::string::npos) s.erase(0, cut + 1);
			for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			if (s.ends_with(".hkx")) s.resize(s.size() - 4);
			return s;
		}

		const RE::hkaAnimation* Bound(const RE::hkbClipGenerator* a_clip)
		{
			const RE::hkaAnimationBinding* b = a_clip->animationControl ? a_clip->animationControl->binding : nullptr;
			if (!b) b = a_clip->binding;
			return b ? b->animation.get() : nullptr;
		}

		float FirstMark(const RE::hkaAnimation& a_anim)
		{
			float first = -1.0f;
			for (const auto& track : a_anim.annotationTracks) {
				for (const auto& a : track.annotations) {
					const char* text = a.text.c_str();
					if (!text || a.time < 0.05f || (first >= 0.0f && a.time >= first)) continue;
					for (const char* mark : { "preHitFrame", "weaponSwing", "weaponLeftSwing", "HitFrame" }) {
						if (_strnicmp(text, mark, std::strlen(mark)) == 0) first = a.time;
					}
				}
			}
			return first;
		}

		bool Fit(const RE::hkbClipGenerator* a_clip, float a_vanilla, float a_hold, const char* a_what, float& a_out)
		{
			const auto* anim = Bound(a_clip);
			if (!anim || anim->duration <= 0.0f || a_vanilla <= 0.0f) return false;
			const float mark = FirstMark(*anim);
			if (std::fabs(anim->duration - a_vanilla) < 0.02f && mark < 0.0f) return false;
			a_out = HoldPoint(a_hold, a_vanilla, anim->duration, mark);
			static std::mutex s_mutex;
			static std::unordered_set<const void*> s_logged;
			std::lock_guard lk(s_mutex);
			if (GetConfig().logDiagnostics && s_logged.size() < 80 && s_logged.insert(anim).second) {
				logger::info("Held power attack: {} plays another animation, {:.2f} s long instead of {:.2f}, first swing mark {:.2f}: {} {:.2f} s instead of {:.2f}",
					FileOf(a_clip->animationName.c_str()), anim->duration, a_vanilla, mark, a_what, a_out, a_hold);
			}
			return true;
		}
	}

	bool AfterActivate(RE::hkbClipGenerator* clip, const RE::hkbContext& ctx)
	{
		if (!clip || clip->startTime <= 0.0f || !HoldGate::IsSwing(clip)) return false;
		if (!clip->animationControl) return true;
		const float vanilla = VanillaLength(FileOf(clip->animationName.c_str()), ClipReplacer::IsFirstPersonProject(ctx));
		float at = 0.0f;
		if (vanilla <= 0.0f || !Fit(clip, vanilla, clip->startTime, "the swing starts at", at)) return true;
		clip->localTime = at;
		clip->animationControl->localTime = at;
		return true;
	}

	float FitPose(RE::hkbClipGenerator* clip, const RE::hkbContext& ctx)
	{
		const auto* anim = clip ? Bound(clip) : nullptr;
		if (!anim) return 0.0f;
		float crop = clip->cropEndAmountLocalTime;
		if (auto* control = clip->animationControl.get()) {
			const float vanilla = VanillaLength(FileOf(clip->animationName.c_str()), ClipReplacer::IsFirstPersonProject(ctx));
			float at = 0.0f;
			if (Fit(clip, vanilla, vanilla - crop, "raised pose at", at)) control->cropEndAmountLocalTime = crop = (std::max)(0.0f, anim->duration - at);
		}
		return anim->duration - crop - clip->cropStartAmountLocalTime;
	}
}
