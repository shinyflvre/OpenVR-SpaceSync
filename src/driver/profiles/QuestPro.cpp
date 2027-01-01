// SPDX-License-Identifier: AGPL-3.0-only
// Added for SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#include "HeadsetProfile.h"

namespace camera
{
	// The calibration of the Quest already uses the axes and the middle of the head. Measured over Steam Link with three
	// base stations 1.0: delay -2 ms, turn below 0.2 degrees, head within 4 mm. The delay stays loose for other streamers.
	// A cycle of the cameras takes 79.99 ms, 4.004 turns of channel 1. That one lights up in six short frames in a row.
	// The glow beside a laser was 4 to 6 times weaker than the laser in the side cameras.
	static const AddProfile questPro({
		.id = SSL_QUEST_PRO,
		.name = "Quest Pro",
		.start = {
			.turn = { 0, 0, 0 }, .turnSigma = { 1.5 * degrees, 1.5 * degrees, 1.5 * degrees },
			.head = { 0, 0, 0 }, .headSigma = { 0.04, 0.04, 0.04 },
			.delay = 0.0, .delaySigma = 0.02,
			.scale = 1, .scaleSigma = 0.012,
			.clockRate = 0, .clockRateSigma = 30 * 1e-6,
			.forecast = 0.06
		},
		.steadyShare = 0.45,
		.glowBeside = 2.5
	});
}
