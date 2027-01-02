// SPDX-License-Identifier: AGPL-3.0-only
// Added for SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#pragma once

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

// Bluetooth LE on Linux, through the BlueZ service
namespace bluez
{
	struct Heard
	{
		uint64_t address = 0;
		std::string name;
		int rssi = 0;
		// what a base station says about its power, -1 without
		int power = -1;
	};

	class Scanner
	{
	public:
		~Scanner() { stop(); }

		// false without a Bluetooth adapter that is turned on
		bool start(std::function<void(const Heard&)> listener);
		void stop();

	private:
		std::thread thread;
		std::mutex mutex;
		std::condition_variable wake;
		bool quit = true;
	};

	// writes the power state of a base station, or reads it into raw with value -1. Returns what went wrong
	const char* Power(uint64_t address, int value, int& raw);
}
