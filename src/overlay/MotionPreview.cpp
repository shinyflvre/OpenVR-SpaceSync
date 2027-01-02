// SPDX-License-Identifier: AGPL-3.0-only
// Added for SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#include "MotionPreview.h"
#include "Calibration.h"
#include "OneEuroFilter.h"
#include "Theme.h"
#include "TrackingPreview.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

using namespace ui;

namespace
{
	constexpr double Shown = 3.0;
	constexpr double Silence = 1.0;
	constexpr double Patience = 0.7;
	constexpr float LeastReach = 0.0005f;

	std::string Property(uint32_t id, vr::ETrackedDeviceProperty property)
	{
		char text[vr::k_unMaxPropertyStringSize] = {};
		vr::VRSystem()->GetStringTrackedDeviceProperty(id, property, text, sizeof text);
		return text;
	}

	bool Followable(uint32_t id, const vr::TrackedDevicePose_t& pose)
	{
		if (!pose.bPoseIsValid || !pose.bDeviceIsConnected)
			return false;
		const vr::ETrackedDeviceClass kind = vr::VRSystem()->GetTrackedDeviceClass(id);
		if (kind != vr::TrackedDeviceClass_Controller && kind != vr::TrackedDeviceClass_GenericTracker)
			return false;
		if (Property(id, vr::Prop_TrackingSystemName_String) != "lighthouse")
			return false;
		const bool onHead = !CalCtx.lightSync.active && !CalCtx.noHeadTracker && !CalCtx.trackerSerial.empty();
		return !onHead || Property(id, vr::Prop_SerialNumber_String) != CalCtx.trackerSerial;
	}

	float Length(const vr::HmdVector3_t& v)
	{
		return std::sqrt(v.v[0] * v.v[0] + v.v[1] * v.v[1] + v.v[2] * v.v[2]);
	}
}

void MotionPreview::Choose(double now)
{
	constexpr uint32_t none = vr::k_unTrackedDeviceIndexInvalid;
	if (now - shownAt_ > 0.5)
	{
		device_ = none;
		samples_.clear();
		std::fill(std::begin(activity_), std::end(activity_), 0.0f);
	}
	shownAt_ = now;

	uint32_t best = none;
	bool present = false;
	if (vr::VRSystem() && DriverConnected())
	{
		vr::TrackedDevicePose_t poses[vr::k_unMaxTrackedDeviceCount];
		vr::VRSystem()->GetDeviceToAbsoluteTrackingPose(vr::TrackingUniverseRawAndUncalibrated, 0.0f, poses, vr::k_unMaxTrackedDeviceCount);
		const float blend = 1.0f - std::exp(-ImGui::GetIO().DeltaTime / 0.4f);
		for (uint32_t id = 0; id < vr::k_unMaxTrackedDeviceCount; id++)
		{
			if (!Followable(id, poses[id]))
			{
				activity_[id] = 0.0f;
				continue;
			}
			activity_[id] += (Length(poses[id].vVelocity) + 0.15f * Length(poses[id].vAngularVelocity) - activity_[id]) * blend;
			present |= id == device_;
			if (best == none || activity_[id] > activity_[best])
				best = id;
		}
	}

	const bool livelier = present && best != device_ && activity_[best] > 0.15f && activity_[best] > 2.0f * activity_[device_] && now - chosenAt_ > 1.0;
	if (present && !livelier)
		return;
	if (best != device_)
	{
		samples_.clear();
		chosenAt_ = now;
	}
	device_ = best;
}

void MotionPreview::Collect(double now)
{
	if (device_ == vr::k_unTrackedDeviceIndexInvalid || now - askedAt_ < 0.012)
		return;
	askedAt_ = now;
	for (int i = 0; i < 10; i++)
	{
		protocol::MotionSamples got = {};
		if (!ReadMotion(device_, got) || got.openVRID != device_ || got.count > protocol::MaxMotionSamples)
			return;
		for (uint32_t k = 0; k < got.count; k++)
		{
			const protocol::MotionSample& sample = got.sample[k];
			if (!samples_.empty() && (sample.time <= samples_.back().time || sample.time - samples_.back().time > 0.5))
				samples_.clear();
			samples_.push_back(sample);
			arrivedAt_ = now;
		}
		if (got.count < protocol::MaxMotionSamples)
			break;
	}
	while (!samples_.empty() && samples_.back().time - samples_.front().time > Shown + 0.1)
		samples_.pop_front();
}

std::vector<MotionPreview::Point> MotionPreview::Recorded()
{
	double mean[3] = {}, spread[3][3] = {};
	for (const auto& s : samples_)
		for (int i = 0; i < 3; i++)
			mean[i] += s.before[i] / (double)samples_.size();
	for (const auto& s : samples_)
		for (int i = 0; i < 3; i++)
			for (int k = 0; k < 3; k++)
				spread[i][k] += (s.before[i] - mean[i]) * (s.before[k] - mean[k]);
	for (int round = 0; round < 3; round++)
	{
		double next[3];
		for (int i = 0; i < 3; i++)
			next[i] = spread[i][0] * axis_[0] + spread[i][1] * axis_[1] + spread[i][2] * axis_[2];
		const double length = std::sqrt(next[0] * next[0] + next[1] * next[1] + next[2] * next[2]);
		if (length < 1e-12)
			break;
		for (int i = 0; i < 3; i++)
			axis_[i] = (float)(next[i] / length);
	}

	auto along = [&](const float (&p)[3])
	{
		return (float)((p[0] - mean[0]) * axis_[0] + (p[1] - mean[1]) * axis_[1] + (p[2] - mean[2]) * axis_[2]);
	};
	std::vector<Point> points;
	points.reserve(samples_.size());
	for (const auto& s : samples_)
		points.push_back({ (float)(1.0 - (samples_.back().time - s.time) / Shown), along(s.before), along(s.after) });
	return points;
}

std::vector<MotionPreview::Point> MotionPreview::Example()
{
	constexpr double step = 0.005, delay = 0.05, turn = 2.0 * 3.14159265358979;
	constexpr int shown = (int)(Shown / step), settle = 200;
	struct Wave { double size, rate, shift; };
	constexpr Wave waves[3] = { { 0.013, 0.42, 0.3 }, { 0.006, 0.9, 1.1 }, { 0.002, 2.1, 0.0 } };

	const double strength = CalCtx.latencyCompensation / 100.0;
	const bool smooth = CalCtx.lighthouseSmoothing >= 0.5;
	oneeuro::Vec3 filter;
	filter.params = oneeuro::deviceParams(CalCtx.lighthouseSmoothing);
	uint32_t seed = 0x2545f491;
	auto noise = [&seed]
	{
		double sum = 0.0;
		for (int i = 0; i < 4; i++)
		{
			seed ^= seed << 13;
			seed ^= seed >> 17;
			seed ^= seed << 5;
			sum += seed / 4294967296.0 - 0.5;
		}
		return sum * 0.0021;
	};

	std::vector<Point> points;
	points.reserve(shown + 1);
	for (int i = -settle; i <= shown; i++)
	{
		const double late = i * step - delay;
		double place = 0.0, speed = 0.0;
		for (const Wave& wave : waves)
		{
			place += wave.size * std::sin(turn * wave.rate * late + wave.shift);
			speed += wave.size * turn * wave.rate * std::cos(turn * wave.rate * late + wave.shift);
		}
		const double before = place + noise();
		double after = before + speed * delay * strength;
		if (smooth)
			after = filter.filter({ after, 0.0, 0.0 }, step).v[0];
		if (i >= 0)
			points.push_back({ (float)i / (float)shown, (float)before, (float)after });
	}
	return points;
}

float MotionPreview::Render(ImVec2 pos, float width)
{
	const double now = ImGui::GetTime();
	Choose(now);
	Collect(now);
	const bool chosen = device_ != vr::k_unTrackedDeviceIndexInvalid;
	const bool live = chosen && samples_.size() > 20 && now - arrivedAt_ < Silence;
	const bool pending = chosen && !live && now - chosenAt_ < Patience;

	ImDrawList* dl = ImGui::GetWindowDrawList();
	const Type title = Strong(), note = Text(F.medium, 0.92f), small = Small();
	const float pad = rem(1.4f) + Hair(), inner = width - 2.0f * pad;
	const float head = title.line + 2.0f * rem(1.1f);
	const float plot = vh(13.0f, 76.0f, 150.0f);

	std::string caption;
	if (live)
	{
		char text[32];
		const float millimetres = reach_ * 1000.0f;
		if (millimetres < 9.95f)
			std::snprintf(text, sizeof text, "\xC2\xB1%.1f mm", millimetres);
		else if (millimetres < 99.5f)
			std::snprintf(text, sizeof text, "\xC2\xB1%.0f mm", millimetres);
		else
			std::snprintf(text, sizeof text, "\xC2\xB1%.0f cm", millimetres * 0.1f);
		caption = text;
	}
	else if (!pending)
	{
		if (!vr::VRSystem())
			caption = "Start SteamVR to see your real movement here.";
		else if (!DriverConnected())
			caption = "SpaceSync driver not loaded";
		else if (!chosen)
			caption = "Turn on a controller or tracker to see your real movement here.";
		else if (!CalCtx.validProfile && !CalCtx.lightSync.active)
			caption = "Calibrate first to see your real movement here.";
		else
			caption = "Waiting for SteamVR tracking...";
	}
	const Block below = Wrap(small, caption.empty() ? " " : caption.c_str(), inner);
	const float height = head + plot + rem(0.55f) + below.height + rem(1.0f) + 2.0f * Hair();

	const ImVec2 a = pos, b(pos.x + width, pos.y + height);
	Box(dl, a, b, P.plot, P.edge, Radius());

	const float top = a.y + Hair() + rem(1.1f), noteY = a.y + Hair() + (head - note.line) * 0.5f;
	const float smoothed = Width(note, "Smoothed"), raw = Width(note, "Raw input");
	const float legend = b.x - pad - smoothed - rem(1.0f) - raw;
	Put(dl, title, ImVec2(a.x + pad, top), P.ink, "Motion preview");
	Put(dl, note, ImVec2(b.x - pad - smoothed, noteY), P.violet, "Smoothed");
	Put(dl, note, ImVec2(legend, noteY), P.mute, "Raw input");

	const float nameX = a.x + pad + Width(title, "Motion preview") + rem(0.8f);
	const std::string name = chosen && (live || pending) ? DeviceLabel(device_) : "Example";
	if (legend - rem(1.0f) - nameX > rem(3.0f))
		Put(dl, note, ImVec2(nameX, noteY), live || pending ? P.ink : P.warn, Shorten(note, name.c_str(), legend - rem(1.0f) - nameX).c_str());

	const ImVec2 p(a.x + pad, a.y + Hair() + head), q(p.x + inner, p.y + plot);
	const ImU32 grid = Col(P.white, 0.035f);
	for (float x = 0.0f; x < inner; x += px(26.0f))
		dl->AddRectFilled(ImVec2(Snap(p.x + x), p.y), ImVec2(Snap(p.x + x) + Hair(), q.y), grid);
	for (float line = 0.0f; line < plot; line += px(16.0f))
		dl->AddRectFilled(ImVec2(p.x, Snap(p.y + line)), ImVec2(q.x, Snap(p.y + line) + Hair()), grid);
	Put(dl, small, ImVec2(p.x, q.y + rem(0.55f)), P.mute, below);

	const std::vector<Point> points = live ? Recorded() : pending ? std::vector<Point>() : Example();
	if (points.empty())
	{
		reach_ = 0.0f;
		return b.y;
	}

	float least = points[0].before, most = least;
	for (const Point& point : points)
	{
		least = std::min({ least, point.before, point.after });
		most = std::max({ most, point.before, point.after });
	}
	const float middle = (least + most) * 0.5f, reach = std::max(LeastReach, (most - least) * 0.575f);
	if (!live || reach_ <= 0.0f)
	{
		middle_ = middle;
		reach_ = reach;
	}
	else
	{
		const float passed = ImGui::GetIO().DeltaTime;
		middle_ += (middle - middle_) * (1.0f - std::exp(-passed / 0.15f));
		reach_ += (reach - reach_) * (1.0f - std::exp(-passed / (reach > reach_ ? 0.05f : 0.6f)));
	}

	std::vector<ImVec2> before, after;
	before.reserve(points.size());
	after.reserve(points.size());
	const float centre = (p.y + q.y) * 0.5f, scale = plot * 0.5f / reach_;
	for (const Point& point : points)
	{
		const float x = p.x + inner * point.x;
		before.emplace_back(x, centre - (point.before - middle_) * scale);
		after.emplace_back(x, centre - (point.after - middle_) * scale);
	}
	dl->PushClipRect(p, q, true);
	auto trace = [dl](const std::vector<ImVec2>& line, ImU32 col, float thick)
	{
		for (size_t i = 1; i < line.size(); i++)
			dl->AddLine(line[i - 1], line[i], col, thick);
	};
	trace(before, Col(P.plotRaw), px(1.1f));
	trace(after, Col(P.plotSmooth), px(1.6f));
	dl->PopClipRect();
	return b.y;
}
