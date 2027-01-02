// SPDX-License-Identifier: AGPL-3.0-only
// Added by Shinyflvres, 2026-12-31. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#include "HeadsetProfile.h"

namespace camera
{
	static const AddProfile galaxyXr({
		.id = SSL_GALAXY_XR,
		.name = "Galaxy XR",
		.start = {
			.turn = { 0, 0, 0 }, .turnSigma = { 1.5 * degrees, 1.5 * degrees, 1.5 * degrees },
			.head = { 0.061, -0.024, 0.051 }, .headSigma = { 0.04, 0.04, 0.04 },
			.delay = 0.045, .delaySigma = 0.015,
			.scale = 0.995, .scaleSigma = 0.012,
			.clockRate = 0, .clockRateSigma = 30 * 1e-6,
			.forecast = 0.06
		},
		.shortNs = 1000000,
		.longNs = 15000000,
		.sweepArea = 22,
		.glowArea = 12.0f,
		.clearGlowArea = 25,
		.spotNoise = 0.2 * degrees,
		.lensNoise = 0.25 * degrees,
		.followSlips = true
	});
}
