// SPDX-License-Identifier: AGPL-3.0-only
// Added by Shinyflvres, 2027-01-01. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#pragma once

#include "CameraSolver.h"
#include "HeadsetProfile.h"

#include <memory>
#include <vector>

namespace camera
{
	// The solver expects a level headset world. Some headsets start with one that leans by several degrees,
	// for them one solver per possible lean runs until it is clear which one is right.
	// Without a lean in the profile this is just one solver.
	class WorldSolver
	{
	public:
		WorldSolver();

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

		int running() const { return static_cast<int>(worlds.size()); }
		double leanDegrees() const;

	private:
		struct World
		{
			Quaternion level;
			bool flat = true;
			std::unique_ptr<Solver> solver;
			double next = 0;
			Alignment last;
			bool placed = false;
			int seen = 0, most = 0;
		};

		World made(const Quaternion& level) const;
		void search();
		bool aligned(const World& w) const;
		bool follow(double now);

		HeadsetProfile profile;
		bool haveProfile = false, haveLearned = false, haveClock = false;
		Learned constants;
		Clock lastClock;
		std::vector<Lens> lensList;
		std::vector<Station> stationList;
		std::vector<World> worlds;
		size_t leader = 0;
		bool searching = false, wanted = false, sure = false, haveKnown = false;
		Vector known;
		double sureSince = 0, blindSince = -1;
	};
}
