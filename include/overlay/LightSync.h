// SPDX-License-Identifier: AGPL-3.0-only
// Added by Shinyflvres, 2026-12-31. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#pragma once

#include "Protocol.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <string>

struct LightSync
{
	enum Link { Off, Searching, Connecting, Pairing, Connected, VersionMismatch };
	enum Cameras { CamerasOff, CamerasStarting, CamerasRunning, CamerasBlocked };
	enum State { LookingForStations, Checking, Aligned, Holding };
	enum Hint { NoHint, LookAround, OneStation, BrightLight, NoDevices, StationsDisagree, NoPose };

	static constexpr double declineSeconds = 60.0;

	bool enabled = false;
	bool paired = false;
	bool compare = false;

	bool active = false;
	bool declined = false;
	bool known = false;
	bool unsaved = false;
	bool stalled = false;
	double lastConnected = -1e9;
	double lastListening = -1e9;
	uint32_t command = protocol::LightSyncNothing;
	std::string address;
	std::array<uint8_t, 32> key{};
	protocol::LightSyncStatus status = {};

	bool connected() const { return known && status.listening && status.link == Connected; }

	void turnOn()
	{
		enabled = true;
		declined = false;
		unsaved = true;
		if (connected() && !compare && !status.otherAligner)
			active = true;
	}

	void turnOff()
	{
		if (active)
			declined = true;
		else
			enabled = false;
		active = false;
		unsaved = true;
	}

	// the driver tells its key as soon as it listens
	bool hasKey() const
	{
		return known && status.listening && std::any_of(status.ownKey, status.ownKey + sizeof status.ownKey, [](uint8_t b) { return b != 0; });
	}

	void trust(const std::array<uint8_t, 32>& headset)
	{
		key = headset;
		command = protocol::LightSyncTrust;
	}

	void forget()
	{
		command = protocol::LightSyncForget;
		active = declined = paired = enabled = false;
		unsaved = true;
	}

	void driverGone()
	{
		known = false;
		status = {};
	}

	void update(const protocol::LightSyncStatus& now, double time)
	{
		const bool first = !known;
		const bool was = connected();
		status = now;
		known = true;
		if (first || status.listening || !enabled)
			lastListening = time;
		stalled = time - lastListening > 5.0;

		if (!enabled || !status.listening || status.otherAligner)
		{
			active = false;
			declined = false;
			return;
		}
		if (connected())
		{
			if (first && !status.aligning && !compare)
				declined = true;
			else if (!was && !declined && !compare)
				active = true;
			lastConnected = time;
			if (!paired && !status.local)
			{
				paired = true;
				unsaved = true;
			}
		}
		else if (declined && time - lastConnected > declineSeconds)
			declined = false;
		if (first && status.aligning && !compare)
			active = true;
	}

	protocol::SetLightSync request(const std::string& computerName)
	{
		protocol::SetLightSync r = {};
		r.listen = enabled || command == protocol::LightSyncForget;
		r.align = active && !compare;
		r.compare = compare && enabled;
		r.allowPairing = enabled && !paired;
		r.command = command;
		std::copy(key.begin(), key.end(), r.key);
		std::strncpy(r.address, address.c_str(), sizeof r.address - 1);
		std::strncpy(r.computerName, computerName.c_str(), sizeof r.computerName - 1);
		command = protocol::LightSyncNothing;
		return r;
	}
};
