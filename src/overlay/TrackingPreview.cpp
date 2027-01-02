// SPDX-License-Identifier: AGPL-3.0-only
// Added by Shinyflvres, 2026-09-25. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#include "TrackingPreview.h"
#include "Calibration.h"
#include "Localization.h"
#include "Theme.h"

#include <openvr.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace ui;

namespace
{
	struct V3 { float x = 0, y = 0, z = 0; };

	V3 operator+(V3 a, V3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
	V3 operator-(V3 a, V3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
	V3 operator*(V3 a, float s) { return { a.x * s, a.y * s, a.z * s }; }
	float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
	V3 Cross(V3 a, V3 b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
	float Len(V3 a) { return std::sqrt(Dot(a, a)); }
	V3 Norm(V3 a, V3 fallback = { 0, 1, 0 }) { float l = Len(a); return l > 1e-6f ? a * (1.0f / l) : fallback; }

	struct Cam
	{
		V3 pos, r, u, f;
		float focal = 1.0f;
		ImVec2 center;
	};

	bool Project(const Cam& c, V3 p, ImVec2& out, float* depth = nullptr)
	{
		V3 d = p - c.pos;
		float z = Dot(d, c.f);
		if (z < 0.05f)
			return false;
		out = ImVec2(c.center.x + Dot(d, c.r) * c.focal / z, c.center.y - Dot(d, c.u) * c.focal / z);
		if (depth) *depth = z;
		return true;
	}

	void Line3(ImDrawList* dl, const Cam& c, V3 a, V3 b, ImU32 col, float width)
	{
		constexpr int steps = 12;
		std::vector<ImVec2> line;
		for (int i = 0; i <= steps; i++)
		{
			ImVec2 p;
			if (Project(c, a + (b - a) * ((float)i / (float)steps), p))
				line.push_back(p);
			else
			{
				Stroke(dl, line, col, width, false, false);
				line.clear();
			}
		}
		Stroke(dl, line, col, width, false, false);
	}

	std::string DeviceProp(vr::IVRSystem* sys, uint32_t id, vr::ETrackedDeviceProperty prop)
	{
		char buf[vr::k_unMaxPropertyStringSize] = {};
		vr::ETrackedPropertyError err = vr::TrackedProp_Success;
		uint32_t n = sys->GetStringTrackedDeviceProperty(id, prop, buf, sizeof buf, &err);
		return (err == vr::TrackedProp_Success && n > 1) ? std::string(buf) : std::string();
	}

	std::string TrackerRoleName(const std::string& controllerType)
	{
		struct Entry { const char* type; const char* name; };
		static const Entry kRoles[] = {
			{ "vive_tracker_waist", "Waist" },
			{ "vive_tracker_chest", "Chest" },
			{ "vive_tracker_left_foot", "Left foot" },
			{ "vive_tracker_right_foot", "Right foot" },
			{ "vive_tracker_left_knee", "Left knee" },
			{ "vive_tracker_right_knee", "Right knee" },
			{ "vive_tracker_left_elbow", "Left elbow" },
			{ "vive_tracker_right_elbow", "Right elbow" },
			{ "vive_tracker_left_shoulder", "Left shoulder" },
			{ "vive_tracker_right_shoulder", "Right shoulder" },
			{ "vive_tracker_left_wrist", "Left wrist" },
			{ "vive_tracker_right_wrist", "Right wrist" },
			{ "vive_tracker_left_ankle", "Left ankle" },
			{ "vive_tracker_right_ankle", "Right ankle" },
			{ "vive_tracker_handed", "Hand tracker" },
			{ "vive_tracker_camera", "Camera" },
			{ "vive_tracker_keyboard", "Keyboard" },
		};
		for (const Entry& e : kRoles)
			if (controllerType == e.type)
				return e.name;
		return std::string();
	}

	enum class Shape { Head, Hand, Tracker };

	struct Marker
	{
		V3 pos;
		std::string label;
		Shape shape;
		float side;
		ImVec2 at;
		float depth = 0.0f, scale = 1.0f, rx = 0.0f, ry = 0.0f;
	};

	struct Area { float left, top, right, bottom; };

	constexpr unsigned kInks[3] = { 0xb69afa, 0xf5a9cf, 0xffa387 };
	constexpr unsigned kPlates[3] = { 0x352853, 0x482a3d, 0x4b2e25 };
	constexpr unsigned kGrid = 0x393939;
	constexpr unsigned kGridAxis = 0x575757;
	constexpr unsigned kWaiting = 0xb2b6bf;
	constexpr unsigned kLabel = 0xd8dce4;
	constexpr unsigned kNote = 0xa1a8b5;

	void DrawDevice(ImDrawList* dl, const Marker& m)
	{
		const float scale = m.scale;
		const ImU32 ink = Col(kInks[(int)m.shape]), plate = Col(kPlates[(int)m.shape]);
		Affine at = Affine().moved(m.at.x, m.at.y).scaled(scale, scale);
		auto path = [&](const char* spec, ImU32 fill, float width = 1.6f) { Path(dl, spec, at, fill, ink, width * scale); };
		auto lens = [&](float x, float y, float radius, ImU32 col) { dl->AddCircleFilled(at(ImVec2(x, y)), radius * scale, col); };

		if (m.shape == Shape::Head)
		{
			path("M-16 -4 Q-15 -15 0 -15 Q15 -15 16 -4", 0, 2.4f);
			path("M-19 -5 L-22 -3 V5 L-19 6 M19 -5 L22 -3 V5 L19 6", 0);
			path("M-20 1 Q-20 -9 -12 -9 H12 Q20 -9 20 1 V4 Q20 11 13 11 H8 C4 11 4 7 0 7 S-4 11 -8 11 H-13 Q-20 11 -20 4Z", plate);
			path("M-11 -5 H11", 0, 1.2f);
			lens(-14.0f, 2.0f, 1.8f, ink);
			lens(14.0f, 2.0f, 1.8f, ink);
		}
		else if (m.shape == Shape::Hand)
		{
			at = at.scaled(m.side, 1.0f).turned(-0.27f);
			path("M-6 -4 L-3 13 C-2 19 5 19 5 13 L6 -4Z", plate);
			path("M-4 -14 C10 -20 16 -10 12 0 Q10 6 5 9", 0, 2.4f);
			path("M-8 -7 C-8 -17 8 -17 8 -7 C8 4 -8 4 -8 -7Z", plate);
			lens(-2.2f, -7.8f, 2.4f, ink);
			lens(3.2f, -6.2f, 1.05f, ink);
			lens(3.2f, -9.6f, 1.05f, ink);
			path("M-1 5 L0 12", 0, 1.3f);
		}
		else
		{
			constexpr float turn = 2.0943951f;
			const float shoulder = 4.25f * std::sqrt(3.0f);
			const ImVec2 curves[13] = {
				{ -shoulder, -4.25f },
				{ -6.2f, -6.25f }, { -5.9f, -8.7f }, { -5.3f, -11.2f },
				{ -4.75f, -13.6f }, { -3.2f, -14.4f }, { 0.0f, -14.4f },
				{ 3.2f, -14.4f }, { 4.75f, -13.6f }, { 5.3f, -11.2f },
				{ 5.9f, -8.7f }, { 6.2f, -6.25f }, { shoulder, -4.25f },
			};
			std::vector<ImVec2> outline;
			for (int arm = 0; arm < 3; arm++)
			{
				const Affine part = at.turned(turn * (float)arm);
				for (int k = 0; k < 4; k++)
					for (int i = 0; i < 8; i++)
					{
						const float t = (float)i / 8.0f, s = 1.0f - t;
						const ImVec2 &a = curves[k * 3], &b = curves[k * 3 + 1], &c = curves[k * 3 + 2], &d = curves[k * 3 + 3];
						const float wa = s * s * s, wb = 3.0f * s * s * t, wc = 3.0f * s * t * t, wd = t * t * t;
						outline.push_back(part(ImVec2(a.x * wa + b.x * wb + c.x * wc + d.x * wd, a.y * wa + b.y * wb + c.y * wc + d.y * wd)));
					}
			}
			dl->AddConcavePolyFilled(outline.data(), (int)outline.size(), plate);
			Stroke(dl, outline, ink, 1.6f * scale, true);
			for (int arm = 0; arm < 3; arm++)
				dl->AddCircleFilled(at.turned(turn * (float)arm)(ImVec2(0.0f, -9.4f)), 1.65f * scale, ink);
			lens(0.0f, 0.0f, 4.4f, ink);
			lens(0.0f, 0.0f, 2.8f, plate);
		}
	}
}

std::string DeviceLabel(uint32_t id)
{
	vr::IVRSystem* sys = vr::VRSystem();
	const vr::ETrackedDeviceClass kind = sys->GetTrackedDeviceClass(id);
	if (kind == vr::TrackedDeviceClass_HMD)
		return "HMD";
	if (kind == vr::TrackedDeviceClass_Controller)
	{
		const vr::ETrackedControllerRole role = sys->GetControllerRoleForTrackedDeviceIndex(id);
		return role == vr::TrackedControllerRole_LeftHand ? "Left controller" : role == vr::TrackedControllerRole_RightHand ? "Right controller" : "Controller";
	}
	const std::string serial = DeviceProp(sys, id, vr::Prop_SerialNumber_String);
	if (!CalCtx.trackerSerial.empty() && serial == CalCtx.trackerSerial)
		return "Head tracker";
	const std::string role = TrackerRoleName(DeviceProp(sys, id, vr::Prop_ControllerType_String));
	if (!role.empty())
		return role;
	return serial.size() >= 4 ? std::string(loc::tr("Tracker")) + " " + serial.substr(serial.size() - 4) : "Tracker";
}

void TrackingPreview::Render(ImVec2 size)
{
	ImDrawList* dl = ImGui::GetWindowDrawList();
	const ImVec2 p0 = ImGui::GetCursorScreenPos();
	const ImVec2 p1(p0.x + size.x, p0.y + size.y);
	ImGuiIO& io = ImGui::GetIO();

	ImGui::InvisibleButton("##trackingPreview", size);
	const bool hovered = ImGui::IsItemHovered();

	if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f))
	{
		camYaw -= io.MouseDelta.x / S() * 0.011f;
		camPitch += io.MouseDelta.y / S() * 0.009f;
		camPitch = std::max(0.03f, std::min(1.25f, camPitch));
	}
	if (hovered && io.MouseWheel != 0.0f)
	{
		camDist *= std::exp(-io.MouseWheel * 0.15f);
		camDist = std::max(1.4f, std::min(7.0f, camDist));
	}

	Box(dl, p0, p1, P.viewport, P.edge, Radius());

	vr::IVRSystem* sys = vr::VRSystem();
	vr::TrackedDevicePose_t poses[vr::k_unMaxTrackedDeviceCount] = {};
	bool hmdValid = false;
	if (sys)
	{
		sys->GetDeviceToAbsoluteTrackingPose(vr::TrackingUniverseStanding, 0.0f, poses, vr::k_unMaxTrackedDeviceCount);
		hmdValid = poses[vr::k_unTrackedDeviceIndex_Hmd].bPoseIsValid;
	}

	const Type type = Sized(F.medium, px(size.x < px(550.0f) ? 12.0f : 13.0f));
	if (!hmdValid)
	{
		const Block text = Wrap(type, "Waiting for SteamVR tracking...", size.x - px(20.0f));
		PutCentered(dl, type, ImVec2((p0.x + p1.x) * 0.5f, (p0.y + p1.y - text.height) * 0.5f), kWaiting, text);
		return;
	}

	std::vector<Marker> markers;
	for (uint32_t id = 0; id < vr::k_unMaxTrackedDeviceCount; id++)
	{
		if (!poses[id].bPoseIsValid)
			continue;
		const vr::ETrackedDeviceClass cls = sys->GetTrackedDeviceClass(id);
		const vr::HmdMatrix34_t& m = poses[id].mDeviceToAbsoluteTracking;
		Marker marker;
		marker.pos = { m.m[0][3], m.m[1][3], m.m[2][3] };
		marker.side = 1.0f;

		if (cls == vr::TrackedDeviceClass_HMD)
			marker.shape = Shape::Head;
		else if (cls == vr::TrackedDeviceClass_Controller)
		{
			marker.side = sys->GetControllerRoleForTrackedDeviceIndex(id) == vr::TrackedControllerRole_LeftHand ? -1.0f : 1.0f;
			marker.shape = Shape::Hand;
		}
		else if (cls == vr::TrackedDeviceClass_GenericTracker)
			marker.shape = Shape::Tracker;
		else
			continue;
		marker.label = DeviceLabel(id);
		markers.push_back(marker);
	}

	const vr::HmdMatrix34_t& head = poses[vr::k_unTrackedDeviceIndex_Hmd].mDeviceToAbsoluteTracking;
	const V3 focus = { head.m[0][3], 1.0f, head.m[2][3] };
	if (!targetInit) { targetX = focus.x; targetY = focus.y; targetZ = focus.z; targetInit = true; }
	const float follow = std::min(1.0f, io.DeltaTime * 1.5f);
	targetX += (focus.x - targetX) * follow;
	targetY += (focus.y - targetY) * follow;
	targetZ += (focus.z - targetZ) * follow;

	Cam cam;
	const V3 target = { targetX, targetY, targetZ };
	cam.pos = target + V3{ std::cos(camPitch) * std::sin(camYaw), std::sin(camPitch), std::cos(camPitch) * std::cos(camYaw) } * camDist;
	cam.f = Norm(target - cam.pos, { 0, 0, -1 });
	cam.r = Norm(Cross(cam.f, { 0, 1, 0 }), { 1, 0, 0 });
	cam.u = Cross(cam.r, cam.f);
	cam.focal = 0.5f * size.y / std::tan(0.42f);
	cam.center = ImVec2((p0.x + p1.x) * 0.5f, (p0.y + p1.y) * 0.5f);

	char count[96];
	std::snprintf(count, sizeof count, "%d %s", (int)markers.size(), loc::tr("devices tracked"));
	const char* hint = "Drag to orbit  \xc2\xb7  Scroll to zoom";
	const Type note = Sized(F.medium, px(12.0f));
	const float countWidth = Width(note, count), hintWidth = Width(note, hint);
	const bool stacked = countWidth + hintWidth + px(54.0f) > size.x;
	const float bottom = p1.y - px(stacked ? 51.0f : 33.0f);

	dl->PushClipRect(ImVec2(p0.x + Hair(), p0.y + Hair()), ImVec2(p1.x - Hair(), bottom), true);
	const float extent = 3.0f;
	const float gx = target.x - std::fmod(target.x, 0.5f);
	const float gz = target.z - std::fmod(target.z, 0.5f);
	for (int i = -6; i <= 6; i++)
	{
		const float offset = (float)i * 0.5f, alpha = 0.68f * (1.0f - (float)std::abs(i) / 7.6f);
		const float x = gx + offset, z = gz + offset;
		Line3(dl, cam, { x, 0, gz - extent }, { x, 0, gz + extent }, Col(std::fabs(x) < 0.01f ? kGridAxis : kGrid, alpha), Hair());
		Line3(dl, cam, { gx - extent, 0, z }, { gx + extent, 0, z }, Col(std::fabs(z) < 0.01f ? kGridAxis : kGrid, alpha), Hair());
	}

	if (CalCtx.chaperone.valid && CalCtx.chaperone.playSpaceSize.v[0] > 0.1f)
	{
		const float hx = CalCtx.chaperone.playSpaceSize.v[0] * 0.5f, hz = CalCtx.chaperone.playSpaceSize.v[1] * 0.5f;
		const V3 corners[4] = { { -hx, 0.002f, -hz }, { hx, 0.002f, -hz }, { hx, 0.002f, hz }, { -hx, 0.002f, hz } };
		for (int i = 0; i < 4; i++)
			Line3(dl, cam, corners[i], corners[(i + 1) % 4], Col(P.violet, 0.35f), px(1.3f));
	}
	dl->PopClipRect();

	auto clamp = [](float v, float least, float most) { return std::min(std::max(least, most), std::max(least, v)); };
	const float room = clamp(std::min(size.x / px(440.0f), size.y / px(380.0f)), 0.68f, 1.15f);
	std::vector<Marker> seen;
	for (Marker& m : markers)
	{
		if (!Project(cam, m.pos, m.at, &m.depth))
			continue;
		m.scale = S() * room * clamp(3.4f / m.depth, 0.8f, 1.28f);
		m.rx = (m.shape == Shape::Head ? 23.0f : 16.0f) * m.scale;
		m.ry = 18.0f * m.scale;
		m.at.x = clamp(m.at.x, p0.x + m.rx + px(6.0f), p1.x - m.rx - px(6.0f));
		m.at.y = clamp(m.at.y, p0.y + m.ry + px(6.0f), bottom - m.ry - px(4.0f));
		seen.push_back(m);
	}
	std::stable_sort(seen.begin(), seen.end(), [](const Marker& a, const Marker& b) { return a.depth > b.depth; });

	std::vector<Area> occupied;
	for (const Marker& m : seen)
	{
		DrawDevice(dl, m);
		occupied.push_back({ m.at.x - m.rx, m.at.y - m.ry, m.at.x + m.rx, m.at.y + m.ry });
	}

	for (const Marker& m : seen)
	{
		const float width = Width(type, m.label.c_str());
		const float left = m.at.x - m.rx - width - px(8.0f), right = m.at.x + m.rx + px(8.0f), middle = m.at.x - width * 0.5f;
		const bool leftHalf = m.at.x < (p0.x + p1.x) * 0.5f;
		const float xs[3] = { leftHalf ? left : right, leftHalf ? right : left, middle };
		std::vector<ImVec2> spots = { { xs[0], m.at.y }, { xs[1], m.at.y }, { middle, m.at.y - m.ry - px(11.0f) }, { middle, m.at.y + m.ry + px(11.0f) } };
		for (int i = 1; (float)i <= std::ceil(size.y / px(18.0f)); i++)
			for (float x : xs)
			{
				spots.emplace_back(x, m.at.y - px(18.0f) * (float)i);
				spots.emplace_back(x, m.at.y + px(18.0f) * (float)i);
			}

		float lowest = 1e30f;
		ImVec2 best;
		Area area = {};
		for (ImVec2 spot : spots)
		{
			spot.x = clamp(spot.x, p0.x + px(9.0f), p1.x - width - px(9.0f));
			if (spot.y < p0.y + px(11.0f) || spot.y > bottom - px(10.0f))
				continue;
			const Area box = { spot.x - px(4.0f), spot.y - px(9.0f), spot.x + width + px(4.0f), spot.y + px(9.0f) };
			const bool overlaps = std::any_of(occupied.begin(), occupied.end(), [&](const Area& o) {
				return box.left < o.right && box.right > o.left && box.top < o.bottom && box.bottom > o.top;
			});
			const float score = (overlaps ? px(10000.0f) : 0.0f) + std::fabs(spot.y - m.at.y) * 2.0f + std::fabs(spot.x + width * 0.5f - m.at.x) * 0.5f;
			if (score < lowest)
			{
				lowest = score;
				best = spot;
				area = box;
			}
			if (!overlaps && spot.y == m.at.y)
				break;
		}
		if (lowest < 1e30f)
		{
			occupied.push_back(area);
			Put(dl, type, ImVec2(best.x, best.y - type.line * 0.5f), kLabel, m.label.c_str());
		}
	}

	const float line = note.line * 0.5f;
	Put(dl, note, ImVec2(p0.x + px(15.0f), p1.y - px(stacked ? 33.0f : 18.0f) - line), kNote, count);
	Put(dl, note, ImVec2(stacked ? p0.x + px(15.0f) : p1.x - px(15.0f) - hintWidth, p1.y - px(stacked ? 15.0f : 18.0f) - line), kNote, hint);
}
