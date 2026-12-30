// SPDX-License-Identifier: AGPL-3.0-only
// Added by Shinyflvres, 2026-12-30. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#pragma once

#include <openvr.h>

#include <algorithm>
#include <cmath>

struct MotionMeter
{
	float update(const vr::TrackedDevicePose_t& pose, double now)
	{
		const float dt = (float)(now - time);
		if (primed && dt <= 0.0f)
			return glow;

		const bool usable = pose.bPoseIsValid && pose.bDeviceIsConnected;
		const vr::HmdMatrix34_t& m = pose.mDeviceToAbsoluteTracking;
		float intensity = 0.0f;
		if (usable && primed && dt < 0.25f)
		{
			float trace = 0.0f, distance2 = 0.0f;
			for (int r = 0; r < 3; r++)
			{
				for (int c = 0; c < 3; c++)
					trace += m.m[r][c] * last.m[r][c];
				const float d = m.m[r][3] - last.m[r][3];
				distance2 += d * d;
			}
			const float angle = std::acos((std::min)(1.0f, (std::max)(-1.0f, (trace - 1.0f) * 0.5f)));
			intensity = (std::max)(angle / dt / strongTurn, std::sqrt(distance2) / dt / strongMove);
			intensity = (std::min)(intensity, 2.0f);
		}

		if (primed)
		{
			average += (intensity - average) * (1.0f - std::exp(-dt / averageSeconds));
			glow *= std::exp(-dt / fadeSeconds);
		}
		float t = (std::min)(1.0f, (std::max)(0.0f, (average - glowFrom) / (glowFull - glowFrom)));
		glow = (std::max)(glow, t * t * (3.0f - 2.0f * t));

		primed = usable;
		last = m;
		time = now;
		if (!usable)
			average = 0.0f;
		return glow;
	}

	float glow = 0.0f;

private:
	bool primed = false;
	double time = 0.0;
	float average = 0.0f;
	vr::HmdMatrix34_t last = {};

	static constexpr float strongTurn = 4.0f;
	static constexpr float strongMove = 2.5f;
	static constexpr float glowFrom = 0.45f;
	static constexpr float glowFull = 1.0f;
	static constexpr float averageSeconds = 0.15f;
	static constexpr float fadeSeconds = 0.5f;
};
