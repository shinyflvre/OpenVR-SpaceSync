// SPDX-License-Identifier: AGPL-3.0-only
// Added for SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#pragma once

#include <openvr.h>

#include "Protocol.h"

#include <deque>
#include <vector>

#include <imgui.h>

class MotionPreview
{
public:
	float Render(ImVec2 pos, float width);

private:
	struct Point
	{
		float x;
		float before;
		float after;
	};

	void Choose(double now);
	void Collect(double now);
	std::vector<Point> Recorded();
	static std::vector<Point> Example();

	std::deque<protocol::MotionSample> samples_;
	uint32_t device_ = vr::k_unTrackedDeviceIndexInvalid;
	float activity_[vr::k_unMaxTrackedDeviceCount] = {};
	float axis_[3] = { 0.0f, 1.0f, 0.0f };
	float middle_ = 0.0f;
	float reach_ = 0.0f;
	double shownAt_ = -1e9;
	double chosenAt_ = -1e9;
	double askedAt_ = -1e9;
	double arrivedAt_ = -1e9;
};
