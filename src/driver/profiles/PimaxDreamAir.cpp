// SPDX-License-Identifier: AGPL-3.0-only
// Added by Shinyflvres, 2027-01-01. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#include "HeadsetProfile.h"

namespace camera
{
	// Measured on a Dream Air: a real meter is 0.89 m in its own tracking, and its world can lean by more than 8 degrees.
	static HeadsetProfile dreamAir(uint16_t id, const char* name)
	{
		return {
			.id = id,
			.name = name,
			.start = {
				.turn = { 0.52 * degrees, -0.85 * degrees, 0.58 * degrees }, .turnSigma = { 1.0 * degrees, 1.0 * degrees, 1.0 * degrees },
				.head = { -0.006, -0.028, 0.006 }, .headSigma = { 0.02, 0.02, 0.02 },
				.delay = 0.009, .delaySigma = 0.015,
				.scale = 0.89, .scaleSigma = 0.03,
				.clockRate = 0, .clockRateSigma = 30 * 1e-6,
				.forecast = 0.0
			},
			.shortNs = 1000000,
			.longNs = 15000000,
			.sweepArea = 200,
			.glowArea = 12.0f,
			.clearGlowArea = 25,
			.spotNoise = 0.2 * degrees,
			.lensNoise = 0.12 * degrees,
			.leastScale = 0.80,
			.mostScale = 1.06,
			.widestTilt = 2.5 * degrees,
			.strangeTilt = 6.0 * degrees,
			.widestLean = 10.5 * degrees,
			.correctHeadset = true
		};
	}

	static const AddProfile pimaxDreamAir(dreamAir(SSL_PIMAX_DREAM_AIR, "Pimax Dream Air (SLAM)"));

	// Same cameras and software. Not checked on a real one yet.
	static const AddProfile pimaxDreamAirSe(dreamAir(SSL_PIMAX_DREAM_AIR_SE, "Pimax Dream Air SE (SLAM)"));
}
