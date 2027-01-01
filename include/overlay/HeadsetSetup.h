// SPDX-License-Identifier: AGPL-3.0-only
// Added for SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

// installs the module on a Quest Pro over adb and swaps the keys, so no code has to be confirmed
namespace setup
{
	using Key = std::array<uint8_t, 32>;

	enum class Step
	{
		Idle,
		Searching,
		DownloadingAdb,
		Authorize,
		AllowRoot,
		Installing,
		Pairing,
		ReadingLog,

		Paired,
		LogSaved,

		NoAdb,
		NoHeadset,
		NoRoot,
		NoModule,
		InstallFailed,
		StartFailed,
		LogFailed,
	};

	struct Status
	{
		Step step = Step::Idle;
		bool busy = false;
		std::string detail;
		// headsets and phones that offer adb in the network, but are not connected
		std::vector<std::string> nearby;
	};

	// address is only needed for one of the nearby devices
	void Start(const Key& computer, const std::string& address = "");
	void SaveLog();
	Status Now();
	// true once after the keys were swapped
	bool TakeHeadset(Key& headset);
}
