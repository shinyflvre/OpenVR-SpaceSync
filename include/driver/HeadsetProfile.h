// SPDX-License-Identifier: AGPL-3.0-only
// Added by Shinyflvres, 2026-12-31. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#pragma once

#include "CameraSolver.h"
#include "ss_headsets.h"

namespace camera
{
	inline constexpr double degrees = 3.14159265358979323846 / 180.0;

	// What Light Sync has to know about a headset. The defaults are the generic profile, a copy of the Galaxy XR.
	// How to add a headset: LightSyncReadme.md
	struct HeadsetProfile
	{
		uint16_t id = 0;
		const char* name = "Generic";

		// First guess, every headset learns its own values from here. Meters, seconds, radians.
		Learned start = {
			.turn = { 0, 0, 0 }, .turnSigma = { 1.5 * degrees, 1.5 * degrees, 1.5 * degrees },
			.head = { 0.061, -0.024, 0.051 }, .headSigma = { 0.04, 0.04, 0.04 },
			.delay = 0.045, .delaySigma = 0.015,
			.scale = 0.995, .scaleSigma = 0.012,
			.clockRate = 0, .clockRateSigma = 30 * 1e-6,
			.forecast = 0.06
		};

		// Frames below shortNs carry the sweep timing, the ones up to longNs only show where a station is.
		uint32_t shortNs = 1000000, longNs = 15000000;

		// Size of a base station in pixels: at most sweepArea in short frames, at least glowArea in long ones.
		int sweepArea = 22;
		float glowArea = 12.0f;
		int clearGlowArea = 25;

		// A base station lights up in 3 of 100 short frames, a lamp in all of them. When the frames come almost in step with a
		// laser it lights up in several right behind each other. Up to this share around it a light is no lamp.
		double steadyShare = 0.0;

		// Sensitive cameras see a base station glow while its laser points a bit beside them, at least this many times weaker
		// than the laser itself. 0 = they do not.
		double glowBeside = 0.0;

		// How exact a spot is, and how exact the lens calibration is.
		double spotNoise = 0.2 * degrees, lensNoise = 0.12 * degrees;

		// How long a meter may be in the headset's own tracking, and how far its floor may be from level.
		double leastScale = 0.91, mostScale = 1.06;
		double widestTilt = 1.0 * degrees, strangeTilt = 2.0 * degrees;

		// Some headsets start with a world that leans by several degrees. Up to this angle it is searched for, 0 = never.
		double widestLean = 0.0;

		// Put the headset itself into a level world with real meters. Only for headsets whose SteamVR driver runs on this PC.
		bool correctHeadset = false;
	};

	struct AddProfile
	{
		explicit AddProfile(const HeadsetProfile& profile);
	};

	const HeadsetProfile& profileOf(uint16_t id);
}
