// SPDX-License-Identifier: AGPL-3.0-only
// Added by Shinyflvres, 2027-01-01. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#pragma once

#include "CameraLink.h"

#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <vector>

namespace camera
{
	// The lens calibration Pimax keeps on the PC.
	class PimaxRig
	{
	public:
		PimaxRig();
		~PimaxRig();

		bool read(const std::string& xml);
		const std::string& serial() const { return name; }
		const std::vector<ssl_camera>& lenses() const { return grids; }
		bool inside(int camera, double x, double y) const;

	private:
		struct Eye
		{
			double center[2], focal[2], lens[6];
			double turn[9], shift[3];
		};

		std::string name;
		std::vector<Eye> eyes;
		std::vector<ssl_camera> grids;
	};

	// The images arrive up to 16 ms late, never early. The earliest ones show the real offset.
	class ArrivalClock
	{
	public:
		void reset();
		void add(double headset, double pc);
		const ClockFit& fit() const { return current; }

	private:
		struct Window { double headset, offset; };
		void solve();

		std::deque<Window> windows;
		double first = 0.0, windowEnd = 0.0;
		ClockFit current;
	};

	// The Pimax tracking cameras hang on this PC, so no app is needed. They are read next to the
	// Pimax software in Windows' shared camera mode, nothing is changed and no image is kept.
	class PimaxCameras
	{
	public:
		explicit PimaxCameras(LinkListener& listener);
		~PimaxCameras();

		void start();
		void stop();
		void wantCameras(bool want);
		LinkStatus status() const;

	private:
		struct Impl;
		std::unique_ptr<Impl> impl;
	};
}
