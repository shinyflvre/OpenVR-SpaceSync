// SPDX-License-Identifier: AGPL-3.0-only
// Added for SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#pragma once

#include <string>
#include <vector>

namespace setup
{
	enum class Found
	{
		Unknown,
		NoAdb,
		Nothing,
		DebuggingOff,
		NotSupported,
		NotAllowed,
		Headsets,
	};

	enum class Doing
	{
		Nothing,
		LoadingAdb,
		Installing,
		Opening,
		Pairing,
	};

	enum class Problem
	{
		None,
		NoAdb,
		NoApp,
		NotInstalled,
		NotPaired,
	};

	enum class App
	{
		Missing,
		Different,
		Current,
	};

	struct Headset
	{
		std::string serial, id;
		const char* name = "";
		App app = App::Missing;
		bool root = false;
	};

	struct Status
	{
		Found found = Found::Unknown;
		Doing doing = Doing::Nothing;
		Problem problem = Problem::None;
		std::string detail;
		std::string target;
		std::string pairingAddress;
		std::vector<Headset> headsets;
	};

	void Look(int seconds);
	void LoadAdb();
	void Install(const std::string& serial);
	void Open(const std::string& serial);
	void Pair(const std::string& address, const std::string& code);
	Status Now();
}
