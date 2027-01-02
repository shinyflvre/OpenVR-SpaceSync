// SPDX-License-Identifier: AGPL-3.0-only
// Added by Shinyflvres, 2026-12-31. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#pragma once

#include <cstdint>
#include <memory>

namespace camera
{
	inline constexpr int maxStations = 16;
	inline constexpr int maxCameras = 8;
	inline constexpr int maxSpots = 64;
	inline constexpr int lensGrid = 65;

	struct Vector
	{
		double x = 0, y = 0, z = 0;
	};

	struct Quaternion
	{
		double w = 1, x = 0, y = 0, z = 0;
	};

	struct Relation
	{
		Quaternion rotation;
		Vector translation;
	};

	struct Lens
	{
		uint8_t camera = 0;
		uint16_t width = 0, height = 0;
		Relation headFromCamera;
		const float (*angle)[2] = nullptr;
	};

	struct Spot
	{
		float x, y;
		uint32_t flux;
		uint16_t area, saturated;
		uint8_t peak, background, flags, pad;
	};

	struct Frame
	{
		uint8_t camera = 0, count = 0;
		uint32_t sequence = 0, exposureNs = 0;
		int64_t startNs = 0;
		const Spot* spots = nullptr;
	};

	struct Clock
	{
		int64_t headsetNs = 0;
		double pcSeconds = 0, drift = 0, sigma = 0;
	};

	struct HeadSample
	{
		double time = 0;
		uint32_t epoch = 0;
		Quaternion rotation;
		Vector position;
	};

	struct Station
	{
		uint64_t id = 0;
		uint8_t channel = 0;
		bool flash = false; // a base station 1.0
		Relation pose;
		double sigma = 0.04;
		bool proven = false;
	};

	struct StationShift
	{
		uint64_t id = 0;
		Vector shift;
	};

	struct DeviceSample
	{
		uint32_t id = 0;
		double time = 0;
		Vector position;
	};

	struct Learned
	{
		Vector turn, turnSigma;
		Vector head, headSigma;
		double delay = 0, delaySigma = 0;
		double scale = 1, scaleSigma = 0;
		double clockRate = 0, clockRateSigma = 0;
		double forecast = 0;
	};

	struct Alignment
	{
		uint32_t epoch = 0;
		bool immediate = false;
		bool swift = false;
		Relation headsetFromLighthouse;
		double scale = 1;
		double sigmaHand = 0, sigmaFoot = 0;
		uint32_t layout = 0;
		bool level = true; // false while it is still open how the headset's own world leans
	};

	enum class State : uint8_t { Searching, Checking, Aligned, Holding };
	enum class Hint : uint8_t { None, LookAround, OneStation, BrightLight, NoDevices, StationsDisagree, NoPose };

	struct ChannelStatus
	{
		bool known = false, candidate = false, confirmed = false, dropped = false, missing = false, proven = false;
		double age = -1;
	};

	struct Status
	{
		State state = State::Searching;
		Hint hint = Hint::NoDevices;
		ChannelStatus channels[maxStations];
		int stationsKnown = 0, stationsConfirmed = 0, sightings = 0;
		double missDegrees = -1, sigmaHand = -1, tiltDegrees = 0;
	};

	struct HeadsetProfile;

	class Solver
	{
	public:
		Solver();
		~Solver();
		Solver(const Solver&) = delete;
		Solver& operator=(const Solver&) = delete;

		void lenses(const Lens* list, int count);
		void stations(const Station* list, int count);
		void clock(const Clock& value);
		void head(const HeadSample& sample);
		void headJump(uint32_t epoch, const Relation* newFromOld, double sigmaYaw = 0, double sigmaPlace = 0);
		void device(const DeviceSample& sample);
		void frame(const Frame& value);

		void useProfile(const HeadsetProfile& value);
		void useLearned(const Learned& value);
		bool learned(Learned& out) const;
		int shifts(StationShift* list, int count) const;
		void seed(const Alignment& saved);

		bool step(double now, Alignment& out);
		bool busy() const;
		Status status() const;
		void reset();

	private:
		struct Core;
		std::unique_ptr<Core> core;
	};
}
