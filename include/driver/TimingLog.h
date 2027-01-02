// SPDX-License-Identifier: AGPL-3.0-only
// Added for SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#pragma once

#include <cstdint>

// Measures how long poses and inputs of other drivers are held up, and what the CPU does meanwhile. Written every 10 seconds
// to spacesync_timing.log. Only on Linux, does nothing elsewhere
namespace timing
{
#ifdef _WIN32
	inline int64_t Now() { return 0; }
	inline void Start() {}
	inline void Stop() {}
	inline void Pose(uint32_t, double, int64_t, int64_t, int64_t) {}
	inline void Input(double, int64_t, int64_t) {}
	inline void Frame(int64_t, int64_t) {}
	inline void Settings(double, double, double) {}
#else
	int64_t Now();
	void Start();
	void Stop();
	// begin: the other driver called, own: SpaceSync is done, end: SteamVR has it. age: how old the driver says it is, in seconds
	void Pose(uint32_t id, double age, int64_t begin, int64_t own, int64_t end);
	void Input(double age, int64_t begin, int64_t end);
	void Frame(int64_t begin, int64_t end);
	void Settings(double smoothing, double turnLead, double moveLead);
#endif
}
