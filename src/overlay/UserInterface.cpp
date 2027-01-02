// SPDX-License-Identifier: AGPL-3.0-only
// Modified by Shinyflvres, 2026-08-23. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#include "UserInterface.h"
#include "Calibration.h"
#include "Configuration.h"
#include "HeadsetSetup.h"
#include "Lighthouse.h"
#include "Localization.h"
#include "TrackingSystems.h"
#include "Version.h"
#include "Widgets.h"

#include <string>
#include <vector>
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <imgui.h>
#include <imgui_internal.h>
#include <SDL3/SDL.h>

using namespace ui;

float UserInterface::sHeaderHeight = 0.0f;
float UserInterface::sLangZoneMinX = 0.0f;
float UserInterface::sLangZoneMaxX = 0.0f;
float UserInterface::sButtonZoneMinX = 0.0f;

static const char* kCreditLine = "SpaceSync Beta by Shinyflvres. A modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). Thanks to tach/pushrax for SpaceCalibrator.";
static const char* kVersionLabel = "v" SPACESYNC_VERSION;

namespace
{
	constexpr float Pi = 3.14159265f;

	enum class Cue { Left, Right, Up, Down, Dot, Ring, Success, Failure };

	struct WizardStep { const char* title; Cue cue; };
	const WizardStep kSteps[] = {
		{ "Look left", Cue::Left },
		{ "Look straight ahead", Cue::Dot },
		{ "Look right", Cue::Right },
		{ "Look straight ahead", Cue::Dot },
		{ "Look up", Cue::Up },
		{ "Look straight ahead", Cue::Dot },
		{ "Look down", Cue::Down },
		{ "Look straight ahead", Cue::Dot },
	};
	constexpr int kStepCount = (int)(sizeof(kSteps) / sizeof(kSteps[0]));

	// Last progress + last log line from the calibration.
	void CalibrationFeedback(float& fraction, std::string& lastLine)
	{
		fraction = 0.0f;
		lastLine.clear();
		for (auto it = CalCtx.messages.rbegin(); it != CalCtx.messages.rend(); ++it)
		{
			if (it->type == CalibrationContext::Message::Progress)
			{
				if (it->target > 0)
					fraction = (float)it->progress / (float)it->target;
				break;
			}
		}
		for (auto it = CalCtx.messages.rbegin(); it != CalCtx.messages.rend() && lastLine.empty(); ++it)
		{
			if (it->type != CalibrationContext::Message::String)
				continue;
			const std::string& s = it->str;
			size_t end = s.find_last_not_of("\r\n");
			if (end == std::string::npos)
				continue;
			size_t start = s.find_last_of("\r\n", end);
			lastLine = s.substr(start == std::string::npos ? 0 : start + 1, end - (start == std::string::npos ? 0 : start + 1) + 1);
		}
	}

	struct LightText
	{
		const char* title;
		const char* headline;
		std::string detail;
		unsigned color;
		bool good;
	};

	int HeadsetsInUse(const protocol::LightSyncStatus& st)
	{
		int n = 0;
		for (uint32_t i = 0; i < st.found && i < protocol::MaxLightSyncHeadsets; i++)
			n += st.headsets[i].inUse;
		return n;
	}

	const protocol::LightSyncHeadset* HeadsetToPair(const protocol::LightSyncStatus& st)
	{
		for (uint32_t i = 0; i < st.found && i < protocol::MaxLightSyncHeadsets; i++)
			if (st.headsets[i].inUse && !st.headsets[i].paired && !st.headsets[i].open)
				return &st.headsets[i];
		return nullptr;
	}

	LightText DescribeLightSync()
	{
		const LightSync& light = CalCtx.lightSync;
		const auto& st = light.status;

		if (DriverHasOtherVersion())
			return { "Stopped", "Driver and app have different versions", "Restart SteamVR. If that does not help, reinstall SpaceSync", P.bad, false };
		if (!DriverConnected())
			return { "Stopped", "SpaceSync driver not loaded", "Restart SteamVR and enable the SpaceSync add-on", P.bad, false };
		if (st.otherAligner)
			return { "Stopped", "Another alignment program is loaded", "Turn off LHSync in the SteamVR add-ons, then restart SteamVR", P.bad, false };
		if (st.failed || light.stalled)
			return { "Stopped", "Light Sync stopped because of an error", "Restart SteamVR. The driver log shows the reason", P.bad, false };
		if (!light.known || !st.listening)
			return { "Starting", "Starting Light Sync", "", P.mute, false };

		switch (st.link)
		{
		case LightSync::VersionMismatch:
			return { "Stopped", "SpaceSync on the headset has a different version", "Update SpaceSync on the PC and on the headset", P.bad, false };
		case LightSync::Connecting:
			return { "Connecting", "Connecting to your headset", st.name, P.mute, false };
		case LightSync::Pairing:
			return { "Connecting", "Compare the code and confirm it on your headset", st.name, P.warn, false };
		case LightSync::Connected:
			break;
		default:
			if (HeadsetsInUse(st) > 1)
				return { "Connecting", "Several headsets are in use", "Choose yours", P.warn, false };
			if (const auto* h = HeadsetToPair(st))
				return { "Connecting", "Your headset does not know this PC yet", std::string(h->name) + ": " + loc::tr("open the SpaceSync app, tap Choose PC and pick this PC"), P.warn, false };
			if (light.active)
				return { "Holding", "Connection to the headset lost", "The last alignment is kept until the headset is back", P.warn, false };
			if (!light.paired && st.found > 1)
				return { "Connecting", "Several headsets found", "Choose yours", P.warn, false };
			return { "Connecting", "Waiting for your headset", "Open the SpaceSync app on the headset and press Start", P.mute, false };
		}

		if (light.compare)
			return { "Comparing", "Comparing only, nothing is moved", "The driver log shows the difference", P.mute, false };
		if (!light.active)
			return { "Connected", "Headset connected, not in use", "Pick Light Sync Driven to use it", P.mute, false };
		if (st.cameraState == LightSync::CamerasBlocked)
			return { "Stopped", "The headset cameras are not available", st.local ? "Start Pimax Play and allow desktop apps to use the camera in Windows" : "The SpaceSync app on the headset shows the reason", P.bad, false };
		if (st.cameraState != LightSync::CamerasRunning)
			return { "Starting", "Starting the headset cameras", "", P.mute, false };
		if (st.hint == LightSync::NoPose)
			return { "Waiting", "Waiting for the headset", "It continues on its own once you are back in SteamVR", P.mute, false };
		if (st.state == LightSync::Holding)
			return { "Holding", "Light Sync active", "No base station in sight, the last alignment is kept", P.violet, true };
		if (st.state == LightSync::Aligned)
		{
			char line[96];
			std::snprintf(line, sizeof line, loc::tr("Estimated accuracy %.1f cm"), st.sigmaHandM * 100.0f);
			return { "Aligned", "Light Sync active", line, P.violet, true };
		}

		const char* title = st.state == LightSync::Checking ? "Checking" : "Searching";
		switch (st.hint)
		{
		case LightSync::OneStation:
			return { title, "Only one base station seen", "Look towards another one", P.warn, false };
		case LightSync::BrightLight:
			return { title, "Looking for your base stations", "A bright light may cover a base station", P.warn, false };
		case LightSync::NoDevices:
			return { title, "Turn on a controller or tracker", "SteamVR needs one to know where your base stations are", P.warn, false };
		case LightSync::StationsDisagree:
			return { title, "Your base stations do not fit together", "Redo SteamVR Room Setup", P.warn, false };
		default:
			return { title, "Looking for your base stations", "Look around the room slowly", P.mute, false };
		}
	}

	struct SetupText
	{
		const char* headline;
		const char* detail;
		unsigned color;
	};

	SetupText DescribeSearch(const setup::Status& now)
	{
		if (now.doing == setup::Doing::LoadingAdb)
			return { "Downloading adb from Google", "SpaceSync needs it to talk to the headset", P.mute };
		switch (now.found)
		{
		case setup::Found::NoAdb:
			return { "App not on your headset yet?", "Connect your Quest Pro or Galaxy XR with a USB cable. This downloads adb from Google", P.mute };
		case setup::Found::DebuggingOff:
			return { "Headset connected, but USB debugging is off", "Turn on developer mode and USB debugging on the headset", P.warn };
		case setup::Found::NotSupported:
			return { "This headset is not supported", "Light Sync needs a Quest Pro, a Galaxy XR or a Pimax Dream Air", P.bad };
		case setup::Found::NotAllowed:
			return { "Allow USB debugging in the headset", "Put it on and confirm the question", P.warn };
		case setup::Found::Nothing:
			return { "App not on your headset yet?", "Turn on USB debugging on your Quest Pro or Galaxy XR and connect it with a USB cable", P.mute };
		default:
			return { "Looking for a connected headset", "", P.mute };
		}
	}

	SetupText DescribeApp(const setup::Status& now, const setup::Headset& headset)
	{
		if (now.target == headset.serial && now.doing == setup::Doing::Installing)
			return { headset.name, "Installing the SpaceSync app", P.mute };
		if (now.target == headset.serial && now.doing == setup::Doing::Opening)
			return { headset.name, "Opening the SpaceSync app", P.mute };
		if (!headset.root)
			return { headset.name, "No root found. Light Sync needs KernelSU or Magisk", P.bad };
		if (headset.app == setup::App::Missing)
			return { headset.name, "The SpaceSync app is not installed yet", P.warn };
		if (headset.app == setup::App::Different)
			return { headset.name, "The SpaceSync app does not match this PC version", P.warn };
		return { headset.name, "The SpaceSync app is installed. Put the headset on, open it and press Start", P.violet };
	}

	SetupText DescribeProblem(const setup::Status& now)
	{
		switch (now.problem)
		{
		case setup::Problem::NoAdb:
			return { "adb could not be downloaded", "Check the internet connection, or install the Android platform tools yourself", P.bad };
		case setup::Problem::NoApp:
			return { "The headset app is missing in this installation", "Reinstall SpaceSync", P.bad };
		case setup::Problem::NotPaired:
			return { "Pairing over Wi-Fi failed", "Check the code and try again", P.bad };
		default:
			return { "The app could not be installed", now.detail.c_str(), P.bad };
		}
	}

	bool NeedsSetup(const setup::Headset& headset)
	{
		return headset.app != setup::App::Current;
	}

	const setup::Headset* HeadsetToSetUp(const setup::Status& now, const std::string& wanted)
	{
		const setup::Headset* best = nullptr;
		for (const setup::Headset& headset : now.headsets)
		{
			if (headset.id == wanted)
				return &headset;
			if (!best || (!NeedsSetup(*best) && NeedsSetup(headset)))
				best = &headset;
		}
		return best;
	}

	struct Flow
	{
		std::vector<ImVec2> at;
		float height = 0.0f;
	};

	Flow Arrange(const std::vector<ImVec2>& sizes, float width, float gap, bool centered = false)
	{
		Flow flow;
		size_t first = 0;
		float x = 0.0f, y = 0.0f, line = 0.0f;
		auto finish = [&](size_t end)
		{
			const float shift = centered ? std::max(0.0f, (width - (x - gap)) * 0.5f) : 0.0f;
			for (size_t i = first; i < end; i++)
			{
				flow.at[i].x += shift;
				flow.at[i].y += (line - sizes[i].y) * 0.5f;
			}
		};
		for (size_t i = 0; i < sizes.size(); i++)
		{
			if (i > first && x + sizes[i].x > width + 0.5f)
			{
				finish(i);
				y += line + gap;
				x = line = 0.0f;
				first = i;
			}
			flow.at.emplace_back(x, y);
			x += sizes[i].x + gap;
			line = std::max(line, sizes[i].y);
		}
		finish(sizes.size());
		flow.height = y + line;
		return flow;
	}

	ImVec2 operator+(ImVec2 a, ImVec2 b) { return ImVec2(a.x + b.x, a.y + b.y); }

	float SectionTitle(const char* title, ImVec2 pos)
	{
		const Type type = Heading();
		pos.y += rem(1.8f);
		Put(ImGui::GetWindowDrawList(), type, pos, P.ink, title);
		return pos.y + type.line + rem(0.85f);
	}

	float Paragraph(const Type& type, ImVec2 pos, float width, unsigned rgb, const char* text)
	{
		const Block block = Wrap(type, text, width);
		Put(ImGui::GetWindowDrawList(), type, pos, rgb, block);
		return pos.y + block.height;
	}
}

void UserInterface::CollectDevices(VRState& state) const
{
	if (!vr::VRSystem())
		return;

	auto& trackingSystems = state.trackingSystems;
	char buffer[vr::k_unMaxPropertyStringSize];

	for (uint32_t id = 0; id < vr::k_unMaxTrackedDeviceCount; ++id)
	{
		vr::ETrackedPropertyError err = vr::TrackedProp_Success;
		auto deviceClass = vr::VRSystem()->GetTrackedDeviceClass(id);
		if (deviceClass == vr::TrackedDeviceClass_Invalid || deviceClass == vr::TrackedDeviceClass_TrackingReference)
			continue;

		vr::VRSystem()->GetStringTrackedDeviceProperty(id, vr::Prop_TrackingSystemName_String, buffer, vr::k_unMaxPropertyStringSize, &err);
		if (err != vr::TrackedProp_Success)
			continue;

		std::string system(buffer);
		vr::VRSystem()->GetStringTrackedDeviceProperty(id, vr::Prop_SerialNumber_String, buffer, vr::k_unMaxPropertyStringSize);
		if (IsLighthouse(system, buffer))
			system = "lighthouse";
		auto existing = std::find(trackingSystems.begin(), trackingSystems.end(), system);
		if (existing != trackingSystems.end())
		{
			if (deviceClass == vr::TrackedDeviceClass_HMD)
			{
				trackingSystems.erase(existing);
				trackingSystems.insert(trackingSystems.begin(), system);
			}
		}
		else
		{
			trackingSystems.push_back(system);
		}

		VRDevice device;
		device.id = id;
		device.deviceClass = deviceClass;
		device.trackingSystem = system;

		vr::VRSystem()->GetStringTrackedDeviceProperty(id, vr::Prop_ModelNumber_String, buffer, vr::k_unMaxPropertyStringSize, &err);
		device.model = std::string(buffer);

		vr::VRSystem()->GetStringTrackedDeviceProperty(id, vr::Prop_SerialNumber_String, buffer, vr::k_unMaxPropertyStringSize, &err);
		device.serial = std::string(buffer);

		device.controllerRole = (vr::ETrackedControllerRole)vr::VRSystem()->GetInt32TrackedDeviceProperty(id, vr::Prop_ControllerRoleHint_Int32, &err);
		state.devices.push_back(device);
	}
}

UserInterface::Status UserInterface::BuildStatus(const VRState& state) const
{
	Status s;
	for (auto& device : state.devices)
	{
		if (device.id == vr::k_unTrackedDeviceIndex_Hmd)
			s.hmd = &device;
		if (!CalCtx.trackerSerial.empty() && device.serial == CalCtx.trackerSerial)
			s.tracker = &device;
	}

	if (CalCtx.lightSync.active || (vr::VRSystem() && DriverHasOtherVersion()))
	{
		LightText text = DescribeLightSync();
		s.headline = text.headline;
		s.detail = text.detail;
		s.color = text.color;
		s.ok = text.good;
	}
	else if (vr::VRSystem() && !DriverConnected())
	{
		s.headline = "SpaceSync driver not loaded";
		s.detail = "Restart SteamVR and enable the SpaceSync add-on";
		s.color = P.bad;
	}
	else if (!CalCtx.validProfile)
	{
		s.headline = "No calibration yet";
		s.detail = "Click Calibrate to start";
		s.color = P.mute;
	}
	else if (!CalCtx.noHeadTracker && CalCtx.calibratedNoTracker)
	{
		s.headline = "Calibrated without a head tracker";
		s.detail = "Calibrate again with the tracker on your head";
		s.color = P.bad;
	}
	else if (!s.tracker && !CalCtx.noHeadTracker)
	{
		s.headline = "Headset tracker not connected";
		s.detail = CalCtx.trackerSerial;
		s.color = P.bad;
	}
	else if (CalCtx.noHeadTracker)
	{
		s.headline = "HMD Driven, one-time calibration";
		s.detail = "no running alignment";
		s.color = P.violet;
		s.ok = true;
	}
	else if (!CalCtx.enabled)
	{
		s.headline = "Override disabled";
		s.detail = "HMD tracking system changed?";
		s.color = P.bad;
	}
	else if (CalCtx.followSlamHmd)
	{
		s.headline = "HMD Driven active";
		s.detail = s.tracker->serial;
		s.color = P.violet;
		s.ok = true;
	}
	else
	{
		s.headline = "Lighthouse Driven active";
		s.detail = s.tracker->serial;
		s.color = P.violet;
		s.ok = true;
	}
	return s;
}

std::vector<UserInterface::Candidate> UserInterface::CollectCandidates(int& current)
{
	const std::string& picked = CalCtx.PickedDevice();
	const bool vrReady = vr::VRSystem() != nullptr;

	std::vector<Candidate> entries(1);
	entries[0].model = "Automatic (move your head)";
	current = 0;
	if (vrReady)
	{
		vr::TrackedDevicePose_t poses[vr::k_unMaxTrackedDeviceCount];
		vr::VRSystem()->GetDeviceToAbsoluteTrackingPose(vr::TrackingUniverseRawAndUncalibrated, 0.0f, poses, vr::k_unMaxTrackedDeviceCount);
		const double now = ImGui::GetTime();
		char buffer[vr::k_unMaxPropertyStringSize];
		for (uint32_t id = 0; id < vr::k_unMaxTrackedDeviceCount; ++id)
		{
			if (!vr::VRSystem()->IsTrackedDeviceConnected(id) || !IsCalibrationCandidate(id))
				continue;
			Candidate e;
			buffer[0] = '\0';
			vr::VRSystem()->GetStringTrackedDeviceProperty(id, vr::Prop_SerialNumber_String, buffer, sizeof buffer);
			e.serial = buffer;
			if (e.serial.empty())
				continue;
			buffer[0] = '\0';
			vr::VRSystem()->GetStringTrackedDeviceProperty(id, vr::Prop_ModelNumber_String, buffer, sizeof buffer);
			e.model = buffer[0] ? buffer : e.serial.c_str();
			e.glow = motion_[id].update(poses[id], now);
			if (!poses[id].bPoseIsValid)
				e.note = "not tracking";
			if (e.serial == picked)
				current = (int)entries.size();
			entries.push_back(e);
		}
	}
	if (!picked.empty() && current == 0)
	{
		Candidate e;
		e.serial = picked;
		e.model = picked;
		e.note = vrReady ? "not connected" : nullptr;
		current = (int)entries.size();
		entries.push_back(e);
	}
	return entries;
}

UserInterface::WindowAction UserInterface::Render()
{
	ImGuiIO& io = ImGui::GetIO();
	const float W = io.DisplaySize.x;
	const float H = io.DisplaySize.y;
	ui::SetContentScale(CalCtx.uiScale);
	ui::SetView(io.DisplaySize);

	VRState state;
	CollectDevices(state);
	Status status = BuildStatus(state);
	if (editView_ && CalCtx.lightSync.active)
		LeaveEdit(false);

	ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
	ImGui::SetNextWindowSize(io.DisplaySize);

	const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
		ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBringToFrontOnFocus |
		ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings;

	WindowAction action = WindowAction::None;

	if (ImGui::Begin("SpaceSync", nullptr, flags))
	{
		ImDrawList* dl = ImGui::GetWindowDrawList();
		dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), Col(P.page));

		action = RenderHeader();
		const float below = RenderTabs(sHeaderHeight), top = std::floor(below);

		const Type credit = Text(F.medium, Container() <= 960.0f ? 0.69f : 0.76f);
		const float creditWidth = W - 2.0f * Gutter() - Width(Mono(0.79f), kVersionLabel) - rem(1.0f);
		const float footer = Wrap(credit, kCreditLine, creditWidth).height + 2.0f * rem(0.62f);
		contentHeight_ = std::max(1.0f, H - footer - below);
		const float visible = std::max(1.0f, Snap(H - footer) - top);

		ImGui::SetCursorPos(ImVec2(0.0f, top));
		ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, px(10.0f));
		if (ImGui::BeginChild("content", ImVec2(W, visible),ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollWithMouse))
		{
			const float current = ImGui::GetScrollY();

			if (scrollTab_ != (int)tab_ || std::abs(current - scrollApplied_) > 0.5f)
			{
				scrollTab_ = (int)tab_;
				scrollTarget_ = current;
			}

			const float maxScroll = ImGui::GetScrollMaxY();
			if (tab_ != Tab::Preview && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && io.MouseWheel != 0.0f)
				scrollTarget_ -= io.MouseWheel * px(110.0f);
			scrollTarget_ = std::min(maxScroll, std::max(0.0f, scrollTarget_));
			const float blend = 1.0f - std::exp(-io.DeltaTime / 0.055f);
			const float next = current + (scrollTarget_ - current) * blend;
			scrollApplied_ = std::abs(scrollTarget_ - next) < 0.5f ? scrollTarget_ : next;
			ImGui::SetScrollY(scrollApplied_);

			const ImVec2 start = ImGui::GetCursorScreenPos();
			const ImVec2 pos(start.x + Gutter(), start.y + below - top + Space());
			const float width = W - 2.0f * Gutter();
			float bottom = pos.y;
			switch (tab_)
			{
			case Tab::Calibration:
				bottom = editView_ ? RenderEdit(pos, width, status) : RenderCalibration(pos, width, status);
				break;
			case Tab::Preview:
			{
				const float height = std::max(px(240.0f), contentHeight_ - 2.0f * Space());
				ImGui::SetCursorScreenPos(pos);
				preview_.Render(ImVec2(width, height));
				bottom = pos.y + height;
				break;
			}
			case Tab::Smoothing:
				bottom = RenderSmoothing(pos, width);
				break;
			case Tab::Lighthouse:
				bottom = RenderLighthouse(pos, width);
				break;
			case Tab::Settings:
				bottom = RenderSettings(pos, width);
				break;
			}
			ImGui::SetCursorScreenPos(ImVec2(start.x, std::floor(bottom + Space())));
			ImGui::Dummy(ImVec2(1.0f, 0.0f));
		}
		ImGui::EndChild();
		ImGui::PopStyleVar();

		RenderFooter(H - footer, footer);
		Box(dl, ImVec2(0.0f, 0.0f), ImVec2(W, H), None, P.line, 0.0f);

		RenderPicker();
		RenderWizard();
		RenderRemove();
		RenderStop();
		RenderSetup();
		RenderAbout();
		RenderClosingOverlay();
	}
	ImGui::End();

	if (closing_)
		action = WindowAction::None;
	return action;
}

UserInterface::WindowAction UserInterface::RenderHeader()
{
	static const char* const names[4] = { "English", "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E", "\xE4\xB8\xAD\xE6\x96\x87", "\xED\x95\x9C\xEA\xB5\xAD\xEC\x96\xB4" };
	ImDrawList* dl = ImGui::GetWindowDrawList();
	const float W = ImGui::GetIO().DisplaySize.x;
	const bool tight = Container() <= 1150.0f;
	const float height = rem(4.43f) + px(8.0f);
	sHeaderHeight = height;

	float x = Gutter();
	const float logo = px(36.0f);
	Logo(dl, ImVec2(x, (height - logo * 50.0f / 88.0f) * 0.5f), logo);
	x += logo;
	if (Container() > 700.0f)
	{
		const Type word = Text(F.bold, 1.38f, -0.045f);
		x += rem(0.75f);
		const ImVec2 at(x, (height - word.line) * 0.5f);
		Put(dl, word, at, P.ink, "SpaceSync");
		Put(dl, word, ImVec2(at.x + word.em * 0.018f, at.y), P.ink, "SpaceSync");
		x += Width(word, "SpaceSync") + px(1.0f);
	}

	x += tight ? rem(0.85f) : rem(2.0f);
	dl->AddRectFilled(ImVec2(Snap(x), Snap((height - px(30.0f)) * 0.5f)), ImVec2(Snap(x) + Hair(), Snap((height + px(30.0f)) * 0.5f)), Col(P.edge));
	x += tight ? rem(0.9f) : rem(1.6f);

	const Type type = Text(F.medium, 0.88f);
	const float gap = tight ? rem(0.85f) : rem(1.0f);
	sLangZoneMinX = x - gap * 0.5f;
	for (int i = 0; i < 4; i++)
	{
		const float w = Width(type, names[i]);
		const bool active = (int)loc::Current() == i;
		const Touch touch = Hit(names[i], ImVec2(x - gap * 0.5f, (height - px(34.0f)) * 0.5f), ImVec2(x + w + gap * 0.5f, (height + px(34.0f)) * 0.5f));
		Put(dl, type, ImVec2(x, (height - type.line) * 0.5f), active || touch.hovered ? P.white : P.dim, names[i]);
		if (touch.clicked && !active)
		{
			loc::SetLanguage((loc::Lang)i);
			CalCtx.language = i;
			SaveProfile(CalCtx);
		}
		x += w + gap;
	}
	sLangZoneMaxX = x - gap * 0.5f;

	WindowAction action = WindowAction::None;
	sButtonZoneMinX = W;
	if (overlayInput_)
		return action;

	const ImVec2 size(px(36.0f), px(34.0f));
	const float top = (height - size.y) * 0.5f;
	float left = W - Gutter() - 2.0f * size.x - px(4.0f) + px(8.0f);
	sButtonZoneMinX = left - px(4.0f);
	for (int i = 0; i < 2; i++)
	{
		const ImVec2 a(left, top), b(left + size.x, top + size.y);
		const Touch touch = Hit(i == 0 ? "##minimize" : "##close", a, b);
		if (touch.hovered)
			Box(dl, a, b, i == 0 ? P.buttonHover : P.danger, None, px(6.0f));
		const ImVec2 c(Snap((a.x + b.x) * 0.5f) + 0.5f, Snap((a.y + b.y) * 0.5f) + 0.5f);
		const float arm = px(5.0f), thick = std::max(1.0f, px(1.2f));
		const ImU32 col = Col(touch.hovered ? P.white : P.mute);
		if (i == 0)
			dl->AddLine(ImVec2(c.x - arm, c.y), ImVec2(c.x + arm, c.y), col, thick);
		else
		{
			dl->AddLine(ImVec2(c.x - arm, c.y - arm), ImVec2(c.x + arm, c.y + arm), col, thick);
			dl->AddLine(ImVec2(c.x - arm, c.y + arm), ImVec2(c.x + arm, c.y - arm), col, thick);
		}
		if (touch.clicked)
			action = i == 0 ? WindowAction::Minimize : WindowAction::Close;
		left += size.x + px(4.0f);
	}
	return action;
}

float UserInterface::RenderTabs(float y)
{
	static const char* const names[5] = { "Calibration", "Tracking Preview", "Smoothing", "Basestations", "Settings" };
	ImDrawList* dl = ImGui::GetWindowDrawList();
	const float left = Gutter(), right = ImGui::GetIO().DisplaySize.x - Gutter();
	const float height = rem(3.4f);

	float room = right - left;
	if (Container() > 960.0f)
	{
		const Type type = Text(F.medium, 0.84f);
		const char* text = vr::VRSystem() ? "SteamVR Running" : "SteamVR Not Running";
		const float w = Width(type, text);
		Put(dl, type, ImVec2(right - w, y + (height - type.line) * 0.5f), P.mute, text);
		room -= w + rem(1.0f);
	}

	Type type = Text(F.semibold, 1.0f);
	float gap = vw(3.0f, 20.0f, 60.0f), sum = 0.0f;
	for (const char* name : names)
		sum += Width(type, name);
	if (sum + 4.0f * gap > room)
	{
		gap = std::max(px(10.0f), (room - sum) / 4.0f);
		if (sum + 4.0f * gap > room)
			type = Sized(F.semibold, type.em * (room - 4.0f * gap) / sum);
	}

	dl->AddRectFilled(ImVec2(Snap(left), Snap(y + height)), ImVec2(Snap(right), Snap(y + height) + Hair()), Col(P.tabLine));
	float x = left;
	for (int i = 0; i < 5; i++)
	{
		const float w = Width(type, names[i]);
		const Touch touch = Hit(names[i], ImVec2(x - gap * 0.4f, y), ImVec2(x + w + gap * 0.4f, y + height));
		const bool active = (int)tab_ == i;
		Put(dl, type, ImVec2(x, y + (height - type.line) * 0.5f), active || touch.hovered ? P.white : P.mute, names[i]);
		if (active)
		{
			const ImVec2 a(Snap(x), Snap(y + height) - Snap(px(3.0f))), b(Snap(x + w), Snap(y + height));
			if (i == 0)
				GradientBox(dl, a, b, px(1.5f), 90.0f, { { 0.0f, 0xffa19d }, { 0.5f, 0xe8c9f5 }, { 1.0f, 0x9480f0 } });
			else
				dl->AddRectFilled(a, b, Col(P.violet), px(1.5f));
		}
		if (touch.clicked)
			tab_ = (Tab)i;
		x += w + gap;
	}
	return y + height + Hair();
}

void UserInterface::RenderFooter(float y, float height)
{
	ImDrawList* dl = ImGui::GetWindowDrawList();
	const float right = ImGui::GetIO().DisplaySize.x - Gutter();
	const Type credit = Text(F.medium, Container() <= 960.0f ? 0.69f : 0.76f);
	const Type version = Mono(0.79f);
	const float w = Width(version, kVersionLabel);
	Put(dl, credit, ImVec2(Gutter(), y + rem(0.62f)), P.dim, Wrap(credit, kCreditLine, right - Gutter() - w - rem(1.0f)));
	Put(dl, version, ImVec2(right - w, y + (height - version.line) * 0.5f), P.dim, kVersionLabel);
}

float UserInterface::RenderCalibration(ImVec2 pos, float width, const Status& status)
{
	ImDrawList* dl = ImGui::GetWindowDrawList();
	LightSync& light = CalCtx.lightSync;
	const bool calibrated = light.active ? status.ok : CalCtx.validProfile;
	const bool vrReady = vr::VRSystem() != nullptr;
	const bool stacked = Container() <= 680.0f, narrow = Container() <= 850.0f;
	const float gap = Space(), radius = Radius();

	Look look;
	look.size = stacked ? 0.92f : 1.0f;
	look.padX = stacked ? 0.6f : narrow ? 0.85f : 1.5f;
	look.radius = 10.0f;
	look.least = stacked ? 2.65f : 3.05f;

	const float controlPad = stacked ? px(12.0f) : rem(1.35f);
	const float controlWidth = width - 2.0f * (controlPad + Hair());
	int current = 0;
	std::string picked;
	std::vector<ImVec2> sizes;
	const Type pickerType = Text(F.semibold, look.size);
	if (light.active)
	{
		look.kind = Kind::Single;
		sizes.push_back(ButtonSize("Turn off Light Sync", look));
	}
	else
	{
		const std::vector<Candidate> entries = CollectCandidates(current);
		picked = loc::tr(entries[current].model.c_str());
		if (!entries[current].serial.empty() && entries[current].serial != entries[current].model)
			picked += " \xC2\xB7 " + entries[current].serial;
		const ImVec2 edit = ButtonSize("Edit Calibration", look);
		const float wanted = Width(pickerType, picked.c_str()) + 2.0f * rem(look.padX) + rem(0.55f) + px(10.0f);
		sizes = { edit, ImVec2(std::min(controlWidth, std::max(px(310.0f), wanted)), edit.y), ButtonSize("Remove Calibration", look) };
	}
	const Flow flow = Arrange(sizes, controlWidth, narrow ? px(8.0f) : rem(1.0f), true);
	const float controls = flow.height + 2.0f * (controlPad + Hair());

	const float heroWidth = stacked ? width : (width - gap) * (narrow ? 1.4f / 2.4f : 1.8f / 2.8f);
	const float sideWidth = stacked ? width : width - gap - heroWidth;

	const float sidePad = (stacked ? px(19.0f) : vw(2.6f, 22.0f, 58.0f)) + Hair();
	const float sideInner = sideWidth - 2.0f * sidePad;
	const Type top = Sized(F.mono, rem(0.98f), 0.1f, 1.32f);
	const Type name = Sized(F.bold, cq(3.2f, 28.0f, 67.0f), -0.045f, 1.15f);
	const Type headline = Text(F.semibold, 1.16f);
	const Type small = Small();
	const float logoWidth = stacked ? px(43.0f) : vw(5.0f, 52.0f, 110.0f);
	const float logoHeight = logoWidth * 50.0f / 88.0f;
	const Block model = Wrap(name, status.hmd ? (status.hmd->model.empty() ? status.hmd->serial.c_str() : status.hmd->model.c_str()) : "not detected", sideInner);
	const Block state = Wrap(headline, status.headline.c_str(), sideInner);
	const Block detail = Wrap(small, status.detail.c_str(), sideInner);
	Block moved;
	if (calibrated && !light.active && CalCtx.driverStatus.mountShiftSuspected)
	{
		char warn[256];
		std::snprintf(warn, sizeof warn, loc::tr("The head tracker seems to have moved on the headset. The driver corrected %.1f deg / %.1f cm so far, a fresh calibration is the clean fix."),
			CalCtx.driverStatus.tiltDeg, CalCtx.driverStatus.translationDeviationM * 100.0);
		moved = Wrap(small, warn, sideInner);
	}
	const float nameGap = stacked ? px(8.0f) : rem(1.4f);
	const float stateGap = stacked ? px(14.0f) : vh(4.2f, 22.0f, 76.0f);
	const float statePad = stacked ? px(12.0f) : rem(1.65f);
	float sideContent = logoHeight + nameGap + model.height + stateGap + Hair() + statePad + state.height;
	if (detail.height > 0.0f)
		sideContent += rem(0.55f) + detail.height;
	if (moved.height > 0.0f)
		sideContent += rem(0.55f) + moved.height;

	const float available = contentHeight_ - 2.0f * Space() - gap - controls;
	const float sideNeeds = sideContent + 2.0f * sidePad;
	const float sideHeight = stacked ? sideNeeds : std::max(std::max(px(262.0f), sideNeeds), available);
	const float heroHeight = stacked ? std::max(px(190.0f), available - gap - sideNeeds) : sideHeight;

	const ImVec2 a(Snap(pos.x), Snap(pos.y)), b(Snap(pos.x + heroWidth), Snap(pos.y + heroHeight));
	const Touch hero = Hit("##calibrate", a, b, vrReady && !light.active);
	if (hero.clicked && CalCtx.state == CalibrationState::None && !wizardOpen_)
	{
		StartCalibration();
		wizardOpen_ = true;
	}
	GradientBox(dl, ImVec2(a.x + 0.5f, a.y + 0.5f), ImVec2(b.x - 0.5f, b.y - 0.5f), radius, 125.0f, { { 0.1f, 0x211e29 }, { 0.75f, 0x2a2337 }, { 1.0f, 0x342845 } });
	Contours(dl, a, b, radius);
	Box(dl, a, b, None, hero.hovered ? P.violet : P.heroEdge, radius);

	const float heroPad = vw(4.0f, 24.0f, 90.0f) + Hair();
	const Type title = Sized(F.bold, cq(5.25f, 36.0f, 114.0f), -0.058f, 1.09f);
	const Type caption = Sized(F.medium, cq(1.45f, 16.0f, 30.0f));
	const char* titleText = light.active ? DescribeLightSync().title : calibrated ? "Calibrated" : "Calibrate";
	const char* captionText = light.active ? "Aligns by itself" : !vrReady ? "Start SteamVR to calibrate" : calibrated ? "Click to calibrate again" : "Click to start";
	const Block big = Wrap(title, titleText, heroWidth - 2.0f * heroPad, true);
	const Block sub = Wrap(caption, captionText, heroWidth - 2.0f * heroPad, true);
	const float heroText = big.height + rem(0.65f) + sub.height;
	const float heroTop = pos.y + (heroHeight - heroText) * 0.5f;
	Put(dl, title, ImVec2(pos.x + heroPad, heroTop), P.ink, big);
	Put(dl, caption, ImVec2(pos.x + heroPad, heroTop + big.height + rem(0.65f)), P.heroText, sub);

	const ImVec2 side(stacked ? pos.x : pos.x + heroWidth + gap, stacked ? pos.y + heroHeight + gap : pos.y);
	Box(dl, side, ImVec2(side.x + sideWidth, side.y + sideHeight), P.card, P.cardEdge, radius);
	const float sx = side.x + sidePad;
	float sy = side.y + (sideHeight - sideContent) * 0.5f;
	Put(dl, top, ImVec2(sx, sy + (logoHeight - top.line) * 0.5f), P.mute, "HMD");
	Logo(dl, ImVec2(sx + sideInner - logoWidth, sy), logoWidth);
	sy += logoHeight + nameGap;
	Put(dl, name, ImVec2(sx, sy), P.ink, model);
	sy += model.height + stateGap;
	dl->AddRectFilled(ImVec2(Snap(sx), Snap(sy)), ImVec2(Snap(sx + sideInner), Snap(sy) + Hair()), Col(P.cardLine));
	sy += Hair() + statePad;
	Put(dl, headline, ImVec2(sx, sy), status.color, state);
	sy += state.height;
	if (detail.height > 0.0f)
	{
		Put(dl, small, ImVec2(sx, sy + rem(0.55f)), P.mute, detail);
		sy += rem(0.55f) + detail.height;
	}
	if (moved.height > 0.0f)
		Put(dl, small, ImVec2(sx, sy + rem(0.55f)), P.warn, moved);

	const ImVec2 bar(pos.x, side.y + sideHeight + gap);
	Box(dl, bar, ImVec2(bar.x + width, bar.y + controls), P.card, P.cardEdge, radius);
	const ImVec2 inner(bar.x + controlPad + Hair(), bar.y + controlPad + Hair());
	if (light.active)
	{
		if (Button("Turn off Light Sync", inner + flow.at[0], look))
			stopOpen_ = true;
		return bar.y + controls;
	}

	if (Button("Edit Calibration", inner + flow.at[0], look, calibrated))
	{
		editView_ = true;
		CalCtx.state = CalibrationState::Editing;
	}
	{
		const ImVec2 p = inner + flow.at[1], q = p + sizes[1];
		const Touch touch = Hit("##picker", p, q, vrReady);
		if (!vrReady)
			PushOpacity(0.54f);
		Box(dl, p, q, touch.hovered ? P.buttonHover : P.picker, P.buttonEdge, px(look.radius));
		const float arrow = rem(0.55f) + px(8.0f);
		const std::string label = Shorten(pickerType, picked.c_str(), sizes[1].x - 2.0f * rem(0.6f) - arrow);
		const float w = Width(pickerType, label.c_str());
		const float x = p.x + (sizes[1].x - w - arrow) * 0.5f;
		Put(dl, pickerType, ImVec2(x, p.y + (sizes[1].y - pickerType.line) * 0.5f), P.violet, label.c_str());
		Chevron(dl, ImVec2(x + w + rem(0.55f) + px(3.5f), (p.y + q.y) * 0.5f), Col(P.violet));
		if (!vrReady)
			PopOpacity();
		if (touch.clicked)
			pickerOpen_ = true;
	}
	if (Button("Remove Calibration", inner + flow.at[2], look, calibrated))
		removeOpen_ = true;
	return bar.y + controls;
}

void UserInterface::LeaveEdit(bool save)
{
	if (save)
		SaveProfile(CalCtx);
	else
		LoadProfile(CalCtx);
	CalCtx.state = CalibrationState::None;
	editView_ = false;
}

float UserInterface::RenderEdit(ImVec2 pos, float width, const Status& status)
{
	ImDrawList* dl = ImGui::GetWindowDrawList();
	dl->ChannelsSplit(2);
	dl->ChannelsSetCurrent(1);

	const float pad = vw(2.1f, 16.0f, 36.0f) + Hair();
	const float x = pos.x + pad, inner = width - 2.0f * pad;
	const float gap = Container() <= 620.0f ? rem(1.0f) : rem(1.45f);
	float y = pos.y + pad;

	const Type line = Text(F.medium, 0.98f, 0.0f, 1.4f), code = Mono(0.95f);
	auto put = [&](const Type& type, float& at, unsigned rgb, const char* text)
	{
		Put(dl, type, ImVec2(at, y + (line.line - type.line) * 0.5f), rgb, text);
		at += Width(type, text);
	};
	{
		float at = x;
		put(line, at, P.mute, "HMD: ");
		put(code, at, P.ink, status.hmd ? status.hmd->serial.c_str() : "not detected");
		if (status.hmd)
			put(line, at, P.mute, (" (" + status.hmd->trackingSystem + ")").c_str());
		y += line.line + rem(0.5f);
		at = x;
		put(line, at, status.color, status.headline.c_str());
		if (!status.detail.empty())
		{
			put(line, at, status.color, " via ");
			put(code, at, P.ink, status.detail.c_str());
		}
		y += line.line + rem(1.3f);
		dl->AddRectFilled(ImVec2(Snap(x), Snap(y)), ImVec2(Snap(x + inner), Snap(y) + Hair()), Col(P.edge));
		y += Hair() + gap;
	}

	bool leave = ImGui::IsKeyPressed(ImGuiKey_Escape, false), save = false;
	{
		static const char* const labels[3] = { "0.01", "0.1", "1.0" };
		static const double steps[3] = { 0.01, 0.1, 1.0 };
		const Type mono = Mono(0.89f);
		const ImVec2 chips = ChipsSize(labels, 3, mono);
		Look flat;
		flat.kind = Kind::Flat;
		const ImVec2 back = ButtonSize("Back", flat);
		const float row = std::max(chips.y, back.y);
		leave |= Button("Back", ImVec2(x, y + (row - back.y) * 0.5f), flat);
		int active = 0;
		for (int i = 0; i < 3; i++)
			if (editStep_ == steps[i])
				active = i;
		const int clicked = Chips("##step", ImVec2(x + inner - chips.x, y + (row - chips.y) * 0.5f), labels, 3, active, mono);
		if (clicked >= 0)
			editStep_ = steps[clicked];
		y += row + gap;
	}

	struct Field { const char* label; double* value; double stepMul; bool worksInHmdDriven; };
	const Field fields[8] = {
		{ "Yaw", &CalCtx.calibratedRotation(1), 1.0, false }, { "Pitch", &CalCtx.calibratedRotation(2), 1.0, true }, { "Roll", &CalCtx.calibratedRotation(0), 1.0, true },
		{ "X", &CalCtx.calibratedTranslation(0), 1.0, false }, { "Y", &CalCtx.calibratedTranslation(1), 1.0, false }, { "Z", &CalCtx.calibratedTranslation(2), 1.0, false },
		{ "Scale", &CalCtx.calibratedScale, 0.01, false }, { "HMD Scale", &CalCtx.hmdScale, 0.01, true },
	};

	const bool runtimeAlignment = CalCtx.followSlamHmd && !CalCtx.noHeadTracker;
	if (runtimeAlignment)
		y = Paragraph(Text(F.medium, 0.96f, 0.0f, 1.6f), ImVec2(x, y), inner, P.mute,
			"Greyed out fields do nothing in HMD Driven mode: the runtime alignment measures yaw and position against your head every frame and undoes those edits within a few seconds. Switch to Lighthouse Driven to use them.") + gap;

	const Eigen::Vector3d rotationBefore = CalCtx.calibratedRotation;
	const int columns = Container() <= 620.0f ? 1 : Container() <= 900.0f ? 2 : 3;
	const float gapX = columns == 3 ? rem(1.5f) : rem(1.0f), gapY = columns == 3 ? rem(1.15f) : rem(1.0f);
	const float column = (inner - gapX * (float)(columns - 1)) / (float)columns;
	const Type label = Text(F.semibold, 0.95f), value = Mono(0.9f);
	const float box = rem(2.55f), tie = rem(0.38f);
	const float fieldHeight = label.line + rem(0.5f) + box;
	for (int i = 0; i < 8; i++)
	{
		const Field& field = fields[i];
		const bool live = field.worksInHmdDriven || !runtimeAlignment;
		const ImVec2 at(x + (float)(i % columns) * (column + gapX), y + (float)(i / columns) * (fieldHeight + gapY));
		if (!live)
			PushOpacity(0.52f);
		Put(dl, label, at, P.mute, field.label);
		const float top = at.y + label.line + rem(0.5f);
		const float buttons = at.x + column - 2.0f * box - tie;
		Box(dl, ImVec2(at.x, top), ImVec2(buttons - tie, top + box), P.field, P.edge, rem(0.5f));
		char text[64];
		std::snprintf(text, sizeof text, "%.8f", *field.value);
		Put(dl, value, ImVec2(at.x + Hair() + rem(0.82f), top + (box - value.line) * 0.5f), P.ink, Shorten(value, text, buttons - tie - at.x - 2.0f * rem(0.82f)).c_str());
		ImGui::PushID(field.label);
		for (int k = 0; k < 2; k++)
		{
			const ImVec2 a(buttons + (float)k * (box + tie), top), b(a.x + box, a.y + box);
			const Touch touch = Hit(k == 0 ? "##less" : "##more", a, b, live);
			Box(dl, a, b, touch.hovered ? P.buttonHover : P.button, P.buttonEdge, px(8.0f));
			const float thick = std::max(1.0f, Snap(rem(0.12f))), even = std::fmod(thick, 2.0f) * 0.5f, arm = Snap(rem(0.24f)) + even;
			const ImVec2 c(Snap((a.x + b.x) * 0.5f) + even, Snap((a.y + b.y) * 0.5f) + even);
			dl->AddRectFilled(ImVec2(c.x - arm, c.y - thick * 0.5f), ImVec2(c.x + arm, c.y + thick * 0.5f), Col(P.ink));
			if (k == 1)
				dl->AddRectFilled(ImVec2(c.x - thick * 0.5f, c.y - arm), ImVec2(c.x + thick * 0.5f, c.y + arm), Col(P.ink));
			if (touch.clicked)
				*field.value += (k == 0 ? -1.0 : 1.0) * editStep_ * field.stepMul;
		}
		ImGui::PopID();
		if (!live)
			PopOpacity();
	}
	const int rows = (8 + columns - 1) / columns;
	y += (float)rows * fieldHeight + (float)(rows - 1) * gapY + gap + rem(0.25f);
	if (CalCtx.calibratedRotation != rotationBefore)
		KeepCalibrationSpotAfterRotationEdit(rotationBefore);

	Look primary;
	primary.kind = Kind::Primary;
	primary.least = 3.0f;
	save = Button("Save Profile", ImVec2(x, y), primary, true, inner);
	y += ButtonSize("Save Profile", primary).y + pad;

	dl->ChannelsSetCurrent(0);
	Box(dl, pos, ImVec2(pos.x + width, y), P.tile, P.edge, Radius());
	dl->ChannelsMerge();

	if (save || leave)
		LeaveEdit(save);
	return y;
}

float UserInterface::RenderSmoothing(ImVec2 pos, float width)
{
	ImDrawList* dl = ImGui::GetWindowDrawList();
	bool changed = false;
	float y = pos.y;

	{
		const float pad = rem(1.4f) + Hair(), inner = width - 2.0f * pad;
		const float head = Strong().line + 2.0f * rem(1.1f);
		const float plot = vh(14.0f, 92.0f, 185.0f);
		const float height = head + plot + rem(1.42f) + 2.0f * Hair();
		const ImVec2 a(pos.x, y), b(pos.x + width, y + height);
		Box(dl, a, b, P.plot, P.edge, Radius());

		Put(dl, Strong(), ImVec2(a.x + pad, y + Hair() + rem(1.1f)), P.ink, "Motion preview");
		const Type legend = Text(F.medium, 0.86f);
		const float smoothed = Width(legend, "Smoothed"), raw = Width(legend, "Raw input");
		const float legendY = y + Hair() + (head - legend.line) * 0.5f;
		Put(dl, legend, ImVec2(b.x - pad - smoothed, legendY), P.violet, "Smoothed");
		Put(dl, legend, ImVec2(b.x - pad - smoothed - rem(1.0f) - raw, legendY), P.mute, "Raw input");

		const ImVec2 p(a.x + pad, y + Hair() + head), q(p.x + inner, p.y + plot);
		const ImU32 grid = Col(P.white, 0.035f);
		for (float x = 0.0f; x < inner; x += px(45.0f))
			dl->AddRectFilled(ImVec2(Snap(p.x + x), p.y), ImVec2(Snap(p.x + x) + Hair(), q.y), grid);
		for (float line = 0.0f; line < plot; line += px(28.0f))
			dl->AddRectFilled(ImVec2(p.x, Snap(p.y + line)), ImVec2(q.x, Snap(p.y + line) + Hair()), grid);

		const float alpha = 1.0f / (1.0f + (float)CalCtx.lighthouseSmoothing * 0.09f);
		const float lead = 5.0f * (float)CalCtx.latencyCompensation / 100.0f;
		float filtered = 0.0f, velocity = 0.0f;
		std::vector<ImVec2> input, output;
		for (int i = 0; i <= 400; i++)
		{
			const float t = (float)i * 2.0f;
			const float sample = 63.0f + std::sin(t / 39.0f) * 28.0f + std::sin(t / 19.0f) * 10.0f + std::cos(t * 2.7f) * 6.0f + std::sin(t * 11.0f) * 4.0f;
			const float previous = i ? filtered : sample;
			filtered = previous + (sample - previous) * alpha;
			velocity += 0.18f * (filtered - previous - velocity);
			const float x = p.x + inner * t / 800.0f;
			input.emplace_back(x, p.y + sample * plot / 125.0f);
			output.emplace_back(x, p.y + (filtered + velocity * lead) * plot / 125.0f);
		}
		dl->PushClipRect(p, q, true);
		Stroke(dl, input, Col(P.plotRaw), px(1.6f), false, false);
		Stroke(dl, output, Col(P.plotSmooth), px(2.1f), false, false);
		dl->PopClipRect();
		y += height + rem(1.0f);
	}

	{
		Look flat;
		flat.kind = Kind::Flat;
		const ImVec2 size = ButtonSize("Reset", flat);
		const Block note = Wrap(Small(), "NOTE: Changes here take effect instantly, no need to re-calibrate.", width - size.x - rem(1.0f));
		const float row = std::max(size.y, note.height);
		Put(dl, Small(), ImVec2(pos.x, y + (row - note.height) * 0.5f), P.mute, note);
		if (Button("Reset", ImVec2(pos.x + width - size.x, y + (row - size.y) * 0.5f), flat))
		{
			const CalibrationContext fresh{};
			CalCtx.lighthouseSmoothing = fresh.lighthouseSmoothing;
			CalCtx.latencyCompensation = fresh.latencyCompensation;
			CalCtx.headFilterEnabled = fresh.headFilterEnabled;
			CalCtx.headFilterParams = fresh.headFilterParams;
			changed = true;
		}
		y += row;
	}

	y = SectionTitle("Lighthouse Trackers & Controllers", ImVec2(pos.x, y));
	{
		Panel panel(ImVec2(pos.x, y), width);
		changed |= SliderRow(panel, "Smoothing",
			"Smooths all lighthouse devices (Vive/Tundra trackers, Index controllers) so they show less jittery movement, "
			"for example for dancing or full body recordings. Recommended: 25% - smooth movement while keeping latency minimal. "
			"The higher the percentage, the more latency you get on fast movement. 0% turns it off.",
			&CalCtx.lighthouseSmoothing, 0.0, 100.0, 1.0, "%.0f %%");
		y = panel.End();
	}

	y = SectionTitle("Latency Compensation", ImVec2(pos.x, y));
	{
		Panel panel(ImVec2(pos.x, y), width);
		changed |= SliderRow(panel, "Strength",
			"Lighthouse devices reach the headset about 40-60 ms late. SpaceSync predicts where they are right now and learns your movement while you play. "
			"100% removes the delay, 0% turns the prediction off. Lower it if devices overshoot when you stop quickly.",
			&CalCtx.latencyCompensation, 0.0, 100.0, 1.0, "%.0f %%");
		if (!CalCtx.calibrationLatencyValid)
		{
			if (CalCtx.lightSync.active)
				NoteRow(panel, "With Light Sync the headset cameras measure the delay while you play. The prediction starts on its own once that is done.");
			else if (CalCtx.noHeadTracker && CalCtx.validProfile)
				NoteRow(panel, "Not active yet without a head tracker. Calibrate once so SpaceSync can measure the delay.");
		}
		y = panel.End();
	}

	y = SectionTitle("Headset Tracker", ImVec2(pos.x, y));
	{
		protocol::OneEuroParams& params = CalCtx.headFilterParams;
		Panel panel(ImVec2(pos.x, y), width);
		if (ToggleRow(panel, "Smooth headset tracker",
			"Steadies what you see through the headset to reduce shaking (HMD Driven mode only). Adds a tiny bit of delay - if the view feels laggy when you move quickly, adjust the sliders below.",
			CalCtx.headFilterEnabled))
		{
			CalCtx.headFilterEnabled = !CalCtx.headFilterEnabled;
			changed = true;
		}
		changed |= SliderRow(panel, "minCutoff", "How steady things look when you are not moving. Lower = calmer image, higher = more responsive (drag right if things feel laggy or floaty).",
			&params.minCutoff, 0.1, 10.0, 0.001, "%.3f Hz");
		changed |= SliderRow(panel, "beta", "How quickly the smoothing keeps up when you move fast. Drag right if fast movements feel delayed; drag left if they look shaky.",
			&params.beta, 0.0, 2.0, 0.001, "%.3f");
		changed |= SliderRow(panel, "dCutoff", "Fine-tunes how the smoothing reacts as your movement speed changes. Most people can leave this alone.",
			&params.dCutoff, 0.1, 4.0, 0.001, "%.3f Hz");
		y = panel.End();
	}

	if (changed)
	{
		SendOneEuroParams();
		smoothingDirty_ = true;
	}
	if (smoothingDirty_ && !ImGui::IsAnyMouseDown())
	{
		SaveProfile(CalCtx);
		smoothingDirty_ = false;
	}
	return y;
}

namespace
{
	constexpr int kPictureSizes[3] = { 384, 192, 96 };

	struct Picture
	{
		ImTextureData* level[3] = {};

		explicit Picture(const char* file)
		{
			const char* base = SDL_GetBasePath();
			const std::string path = std::string(base ? base : "") + "images/" + file;
			SDL_Surface* loaded = SDL_LoadPNG(path.c_str());
			if (!loaded)
				return;
			SDL_Surface* image = SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_RGBA32);
			SDL_DestroySurface(loaded);
			for (int i = 0; i < 3 && image; i++)
			{
				const int target = kPictureSizes[i];
				while (image && image->h / 2 >= target)
				{
					SDL_Surface* half = SDL_ScaleSurface(image, image->w / 2, image->h / 2, SDL_SCALEMODE_LINEAR);
					SDL_DestroySurface(image);
					image = half;
				}
				if (!image)
					break;
				const int width = (int)std::lround((double)image->w * target / image->h);
				SDL_Surface* sized = SDL_ScaleSurface(image, width, target, SDL_SCALEMODE_LINEAR);
				if (!sized)
					break;
				ImTextureData* texture = IM_NEW(ImTextureData)();
				texture->Create(ImTextureFormat_RGBA32, sized->w, sized->h);
				for (int y = 0; y < sized->h; y++)
					std::memcpy(texture->GetPixelsAt(0, y), (const unsigned char*)sized->pixels + (size_t)y * sized->pitch, (size_t)sized->w * 4);
				SDL_DestroySurface(sized);
				ImGui::RegisterUserTexture(texture);
				level[i] = texture;
			}
			SDL_DestroySurface(image);
		}

		void Draw(ImDrawList* dl, ImVec2 a, float size) const
		{
			int best = 0;
			while (best < 2 && kPictureSizes[best + 1] >= (int)size && level[best + 1])
				best++;
			if (level[best])
				dl->AddImage(level[best]->GetTexRef(), a, ImVec2(a.x + size, a.y + size), ImVec2(0, 0), ImVec2(1, 1), Col(P.white));
		}
	};
}

float UserInterface::RenderLighthouse(ImVec2 pos, float width)
{
	ImDrawList* dl = ImGui::GetWindowDrawList();
	const float between = rem(1.0f);
	float y = Paragraph(Small(), pos, width, P.mute,
		"Turn your basestations on, into standby, or to sleep without a Lighthouse headset. "
		"Works with V2 basestations over Bluetooth LE.") + between;

	{
		Panel panel(ImVec2(pos.x, y), width);
		if (ToggleRow(panel, "Basestation Management",
			"SpaceSync connects to your basestations over Bluetooth LE to show and switch their power state. Turn this off if another tool (for example Oyasumi) already controls your basestations, or if the Bluetooth scanning interferes with other BLE devices such as a heart rate monitor used by HRtoOSC.",
			CalCtx.basestationManagement))
		{
			CalCtx.basestationManagement = !CalCtx.basestationManagement;
			lighthouse::SetManaged(CalCtx.basestationManagement);
			if (!CalCtx.basestationManagement)
				lighthouse::SetAutoWake(false);
			SaveProfile(CalCtx);
		}
		y = panel.End() + between;
	}

	if (!CalCtx.basestationManagement)
		return Paragraph(Small(), ImVec2(pos.x, y), width, P.mute, "Basestation management is off. SpaceSync does not scan for or connect to any Bluetooth LE devices, so it will not conflict with tools like Oyasumi or HRtoOSC.");

	lighthouse::EnsureScanning();
	if (!lighthouse::Available())
	{
		y = Paragraph(Body(), ImVec2(pos.x, y), width, P.warn, "Bluetooth LE is not available on this PC.") + rem(0.25f);
		return Paragraph(Small(), ImVec2(pos.x, y), width, P.mute, "A Bluetooth 4.0+ adapter is required to control basestations.");
	}

	{
		Panel panel(ImVec2(pos.x, y), width);
		if (ToggleRow(panel, "Dynamic Power",
			"When enabled, SpaceSync wakes up all basestations as soon as it runs. When SpaceSync gets closed, it puts all basestations into standby or sleep (see Dynamic Power Mode).",
			CalCtx.dynamicBasestationPower))
		{
			CalCtx.dynamicBasestationPower = !CalCtx.dynamicBasestationPower;
			lighthouse::SetAutoWake(CalCtx.dynamicBasestationPower);
			if (CalCtx.dynamicBasestationPower)
				lighthouse::RequestPowerAll(lighthouse::Power::Awake);
			SaveProfile(CalCtx);
		}
		if (CalCtx.dynamicBasestationPower)
		{
			static const char* const powerModes[] = { "Standby", "Sleep" };
			if (SelectRow(panel, "Dynamic Power Mode", "What the basestations do when SpaceSync closes. Standby wakes up faster, sleep uses less power.", &CalCtx.dynamicPowerMode, powerModes, 2))
				SaveProfile(CalCtx);
		}
		y = panel.End();
	}

	const auto stations = lighthouse::Stations();
	const Type heading = Heading();
	y += rem(1.8f);
	Put(dl, heading, ImVec2(pos.x, y), P.ink, "Basestations");
	y += heading.line + between;

	if (stations.empty())
	{
		y = Paragraph(Body(), ImVec2(pos.x, y), width, P.ink, "Scanning for basestations...") + rem(0.25f);
		return Paragraph(Small(), ImVec2(pos.x, y), width, P.mute, "Make sure the stations have power and are within Bluetooth range.");
	}

	static const Picture body("Basestation 2.0.png"), on("Basestation 2.0 On Layer.png"), standby("Basestation 2.0 Standby Layer.png");
	const bool tight = Container() <= 1150.0f;
	const float pad = (Container() <= 700.0f ? px(14.0f) : vw(1.8f, 18.0f, 40.0f)) + Hair();
	const int columns = Container() <= 960.0f ? 1 : 2;
	const float card = (width - between * (float)(columns - 1)) / (float)columns;
	const float picture = vw(6.1f, 60.0f, 125.0f);
	const float lead = picture + (tight ? px(12.0f) : rem(1.25f));
	const float inner = card - 2.0f * pad - lead;

	Look small;
	small.padX = tight ? 0.72f : 0.95f;
	small.padY = tight ? 0.51f : 0.54f;
	Look refresh = small;
	refresh.kind = Kind::Primary;
	static const char* const actions[4] = { "Wake", "Standby", "Sleep", "Refresh" };
	std::vector<ImVec2> buttons;
	for (int i = 0; i < 4; i++)
		buttons.push_back(ButtonSize(actions[i], i == 3 ? refresh : small));
	const Flow row = Arrange(buttons, inner, rem(0.58f));

	struct Entry { Flow names; std::vector<ImVec2> sizes; Block error; float height; const char* state; unsigned color; char signal[24]; };
	const Type nameType = Text(F.bold, 1.07f, -0.02f), stateType = Text(F.medium, 0.93f), monoType = Mono(0.86f);
	std::vector<Entry> entries;
	for (const auto& s : stations)
	{
		Entry e;
		e.state = "Unknown";
		e.color = P.dim;
		switch (s.state)
		{
		case lighthouse::Power::Awake: e.state = "Awake"; e.color = P.violet; break;
		case lighthouse::Power::Standby: e.state = "Standby"; e.color = P.warn; break;
		case lighthouse::Power::Sleep: e.state = "Sleeping"; e.color = P.mute; break;
		default: break;
		}
		std::snprintf(e.signal, sizeof e.signal, "%d dBm", s.rssi);
		e.sizes = { ImVec2(Width(nameType, s.name.c_str()), nameType.line), ImVec2(Width(stateType, e.state), stateType.line), ImVec2(Width(monoType, e.signal), monoType.line) };
		if (s.busy)
			e.sizes.emplace_back(Width(monoType, "working..."), monoType.line);
		e.names = Arrange(e.sizes, inner, tight ? rem(0.65f) : rem(1.0f));
		if (!s.error.empty())
			e.error = Wrap(Small(), s.error.c_str(), inner);
		e.height = e.names.height + rem(0.9f) + row.height + (e.error.height > 0.0f ? rem(0.4f) + e.error.height : 0.0f);
		entries.push_back(e);
	}

	for (size_t first = 0; first < stations.size(); first += columns)
	{
		const size_t last = std::min(stations.size(), first + columns);
		float content = picture;
		for (size_t i = first; i < last; i++)
			content = std::max(content, entries[i].height);
		for (size_t i = first; i < last; i++)
		{
			const auto& s = stations[i];
			const Entry& e = entries[i];
			const ImVec2 a(pos.x + (float)(i - first) * (card + between), y);
			Box(dl, a, ImVec2(a.x + card, a.y + content + 2.0f * pad), P.tile, P.edge, Radius());

			const ImVec2 image(Snap(a.x + pad), Snap(a.y + pad + (content - picture) * 0.5f));
			body.Draw(dl, image, picture);
			if (s.state == lighthouse::Power::Awake)
				on.Draw(dl, image, picture);
			else if (s.state == lighthouse::Power::Standby)
				standby.Draw(dl, image, picture);

			const ImVec2 text(a.x + pad + lead, a.y + pad + (content - e.height) * 0.5f);
			Put(dl, nameType, text + e.names.at[0], P.ink, s.name.c_str());
			Put(dl, stateType, text + e.names.at[1], e.color, e.state);
			Put(dl, monoType, text + e.names.at[2], P.mute, e.signal);
			if (s.busy)
				Put(dl, monoType, text + e.names.at[3], P.mute, "working...");

			const ImVec2 controls(text.x, text.y + e.names.height + rem(0.9f));
			ImGui::PushID((void*)(uintptr_t)s.address);
			if (Button("Wake", controls + row.at[0], small, !s.busy))
				lighthouse::RequestPower(s.address, lighthouse::Power::Awake);
			if (Button("Standby", controls + row.at[1], small, !s.busy))
				lighthouse::RequestPower(s.address, lighthouse::Power::Standby);
			if (Button("Sleep", controls + row.at[2], small, !s.busy))
				lighthouse::RequestPower(s.address, lighthouse::Power::Sleep);
			if (Button("Refresh", controls + row.at[3], refresh, !s.busy))
				lighthouse::RequestRefresh(s.address);
			ImGui::PopID();
			if (e.error.height > 0.0f)
				Put(dl, Small(), ImVec2(text.x, controls.y + row.height + rem(0.4f)), P.bad, e.error);
		}
		y += content + 2.0f * pad + between;
	}

	{
		static const char* const all[3] = { "Wake all", "Standby all", "Sleep all" };
		static const lighthouse::Power powers[3] = { lighthouse::Power::Awake, lighthouse::Power::Standby, lighthouse::Power::Sleep };
		const float wide = width - 2.0f * pad;
		std::vector<ImVec2> sizes;
		for (const char* label : all)
			sizes.push_back(ButtonSize(label, small));
		const Flow flow = Arrange(sizes, wide, rem(0.58f));
		const Block note = Wrap(Small(), "Sleeping or standby stations stop tracking immediately. Standby wakes up faster than sleep; older station firmware only supports sleep.", wide);
		const float height = 2.0f * pad + heading.line + rem(0.9f) + flow.height + rem(0.9f) + note.height;
		Box(dl, ImVec2(pos.x, y), ImVec2(pos.x + width, y + height), P.tile, P.edge, Radius());
		ImVec2 at(pos.x + pad, y + pad);
		Put(dl, heading, at, P.ink, "All Basestations");
		at.y += heading.line + rem(0.9f);
		for (int i = 0; i < 3; i++)
			if (Button(all[i], at + flow.at[i], small))
				lighthouse::RequestPowerAll(powers[i]);
		at.y += flow.height + rem(0.9f);
		Put(dl, Small(), at, P.mute, note);
		y += height;
	}
	return y;
}

float UserInterface::RenderMethods(ImVec2 pos, float width)
{
	struct Method { const char* name; const char* tag; unsigned color; const char* hint; const char* needs; };
	const Method methods[4] = {
		{ "HMD Driven", "Highly Recommended", P.violet,
			"The headset owns the tracking space and your lighthouse devices follow it. A tracker on your head keeps them lined up continuously, even when the headset silently re-centres.",
			"Requires a tracker on top of your head." },
		{ "Lighthouse Driven", "Recommended", P.warn,
			"The tracker on your head owns the tracking space and the headset follows it. Not recommended on Galaxy XR, Vive Pro or Pico 4, where it can cause jitter.",
			"Requires a tracker on top of your head." },
		{ "HMD Driven + No Tracker", "Not Recommended", P.bad,
			"The headset owns the tracking space and your lighthouse devices follow it, but there is no running alignment. You calibrate once by holding a controller or a tracker against your head, then put it back.",
			"No permanent tracker needed. Drifts over time." },
		{ "Light Sync Driven", "Beta", P.violet,
			"The cameras of your headset watch your base stations and keep your lighthouse devices lined up. No tracker on your head and no calibration.",
			"A Pimax Dream Air works right away. A rooted Galaxy XR or Quest Pro needs the SpaceSync app." },
	};

	ImDrawList* dl = ImGui::GetWindowDrawList();
	LightSync& light = CalCtx.lightSync;
	const bool active[4] = {
		!light.active && CalCtx.followSlamHmd && !CalCtx.noHeadTracker,
		!light.active && !CalCtx.followSlamHmd,
		!light.active && CalCtx.followSlamHmd && CalCtx.noHeadTracker,
		light.active,
	};

	const float between = rem(1.0f);
	const int columns = Container() <= 700.0f ? 1 : 2;
	const float card = (width - between * (float)(columns - 1)) / (float)columns;
	const float pad = (columns == 1 ? px(14.0f) : vw(1.8f, 18.0f, 40.0f)) + Hair();
	const float lead = rem(2.12f);
	const float inner = card - 2.0f * pad - lead;
	const Type strong = Strong(), small = Small();
	const float gap = rem(0.25f);

	struct Body { Block name, tag, hint, needs; float height; };
	std::vector<Body> bodies;
	for (int i = 0; i < 4; i++)
	{
		Body body;
		body.name = Wrap(strong, methods[i].name, inner);
		body.tag = Wrap(small, light.active && i != 3 ? "Using Light Sync" : methods[i].tag, inner);
		body.hint = Wrap(small, methods[i].hint, inner);
		body.needs = Wrap(small, methods[i].needs, inner);
		body.height = body.name.height + gap + body.tag.height + gap + body.hint.height + gap + rem(0.35f) + Hair() + rem(0.6f) + body.needs.height;
		bodies.push_back(body);
	}

	int clicked = -1;
	float y = pos.y;
	for (int first = 0; first < 4; first += columns)
	{
		float height = 0.0f;
		for (int i = first; i < first + columns; i++)
			height = std::max(height, bodies[i].height);
		height += 2.0f * pad;
		for (int i = first; i < first + columns; i++)
		{
			const bool blocked = light.active && i != 3;
			const ImVec2 a(pos.x + (float)(i - first) * (card + between), y), b(a.x + card, a.y + height);
			const Touch touch = Hit(methods[i].name, a, b, !blocked);
			if (touch.clicked && !active[i])
				clicked = i;
			if (blocked)
				PushOpacity(0.54f);
			Box(dl, a, b, touch.hovered ? P.buttonHover : active[i] ? P.method : P.tile, active[i] ? P.methodEdge : P.edge, Radius());
			const ImVec2 corner(a.x + pad, a.y + pad);
			Radio(dl, ImVec2(corner.x + rem(0.56f), corner.y + rem(0.74f)), active[i]);
			const float x = corner.x + lead;
			float at = corner.y;
			Put(dl, strong, ImVec2(x, at), P.ink, bodies[i].name);
			at += bodies[i].name.height + gap;
			Put(dl, small, ImVec2(x, at), blocked ? P.mute : methods[i].color, bodies[i].tag);
			at += bodies[i].tag.height + gap;
			Put(dl, small, ImVec2(x, at), P.mute, bodies[i].hint);
			at += bodies[i].hint.height + gap + rem(0.35f);
			dl->AddRectFilled(ImVec2(Snap(x), Snap(at)), ImVec2(Snap(x + inner), Snap(at) + Hair()), Col(P.white, 0.07f));
			at += Hair() + rem(0.6f);
			Put(dl, small, ImVec2(x, at), P.mute, bodies[i].needs);
			if (blocked)
				PopOpacity();
		}
		y += height + between;
	}

	if (clicked == 3)
	{
		light.turnOn();
		ApplySoon();
	}
	else if (clicked >= 0)
	{
		CalCtx.followSlamHmd = clicked != 1;
		CalCtx.noHeadTracker = clicked == 2;
		if (CalCtx.validProfile)
			SaveProfile(CalCtx);
	}
	return y - between;
}

float UserInterface::RenderLightSync(ImVec2 pos, float width)
{
	ImDrawList* dl = ImGui::GetWindowDrawList();
	LightSync& light = CalCtx.lightSync;
	const auto& st = light.status;
	const LightText text = DescribeLightSync();
	const bool local = light.known && st.local;
	const bool connected = light.connected();
	const bool pairing = light.known && st.link == LightSync::Pairing && st.code[0];
	const bool looking = connected && st.state == LightSync::LookingForStations;
	const bool choose = light.known && st.found > 1 && (st.link == LightSync::Searching || looking);

	Panel panel(pos, width);
	const float lead = rem(1.25f), between = rem(1.0f);

	auto row = [&](const char* id, const char* headline, const char* detail, unsigned color, const char* code, const std::vector<const char*>& labels)
	{
		std::vector<ImVec2> sizes;
		float buttons = 0.0f;
		for (const char* label : labels)
		{
			sizes.push_back(ButtonSize(label));
			buttons += sizes.back().x + between;
		}
		const Type mono = Mono(1.6f);
		const float codeWidth = code ? Width(mono, code) + between : 0.0f;
		const bool below = panel.Inner() - lead - buttons - codeWidth < px(190.0f);
		const Copy copy = MakeCopy(headline, detail, below ? panel.Inner() - lead : panel.Inner() - lead - buttons - codeWidth);
		const Flow flow = Arrange(sizes, panel.Inner(), between);
		const float side = std::max(flow.height, code ? mono.line : 0.0f);
		const float height = below ? copy.height + (side > 0.0f ? between + side : 0.0f) : std::max(copy.height, side);
		const Panel::Row at = panel.Add(id, height);
		const float copyY = below ? at.pos.y : at.pos.y + (height - copy.height) * 0.5f;
		PutCopy(dl, copy, ImVec2(at.pos.x + lead, copyY));
		const unsigned dot = color == P.violet ? P.dotGood : color == P.bad ? P.dotBad : color == P.warn ? P.warn : P.dotIdle;
		dl->AddCircleFilled(ImVec2(at.pos.x + rem(0.25f), copyY + rem(0.75f)), rem(0.25f), Col(dot));

		const ImVec2 base(below ? at.pos.x : at.pos.x + at.width - buttons + between, below ? at.pos.y + copy.height + between : at.pos.y);
		const float room = below ? side : height;
		int clicked = -1;
		ImGui::PushID(id);
		float x = base.x;
		if (code)
		{
			Put(dl, mono, ImVec2(below ? x : x - codeWidth, base.y + (room - mono.line) * 0.5f), P.ink, code);
			if (below)
				x += codeWidth;
		}
		for (size_t i = 0; i < labels.size(); i++)
		{
			const ImVec2 spot = below && !code ? base + flow.at[i] : ImVec2(x, base.y + (room - sizes[i].y) * 0.5f);
			if (Button(labels[i], spot))
				clicked = (int)i;
			x += sizes[i].x + between;
		}
		ImGui::PopID();
		return clicked;
	};

	std::vector<const char*> buttons;
	const bool canTurnOff = light.active || !light.paired;
	if (canTurnOff)
		buttons.push_back(light.active ? "Turn off" : "Cancel");
	if (light.paired)
		buttons.push_back("Forget headset");
	char code[16];
	std::snprintf(code, sizeof code, "%.3s %.3s", st.code, st.code + 3);
	const int clicked = row("##light", text.headline, text.detail.c_str(), text.color, pairing ? code : nullptr, buttons);

	if (choose)
	{
		std::vector<std::string> labels;
		std::vector<std::string> addresses;
		std::vector<ImVec2> sizes;
		for (uint32_t i = 0; i < st.found && i < protocol::MaxLightSyncHeadsets; i++)
		{
			const auto& found = st.headsets[i];
			if (looking && !std::strcmp(found.address, st.address))
				continue;
			char label[128];
			std::snprintf(label, sizeof label, loc::tr(looking ? "Use %s (%s) instead" : "%s (%s)"), found.name, found.address);
			labels.push_back(label);
			addresses.push_back(found.address);
			sizes.push_back(ButtonSize(label));
		}
		if (!labels.empty())
		{
			const Flow flow = Arrange(sizes, panel.Inner() - lead, rem(0.58f));
			const Panel::Row at = panel.Add("##choose", flow.height);
			for (size_t i = 0; i < labels.size(); i++)
			{
				if (!Button(labels[i].c_str(), ImVec2(at.pos.x + lead, at.pos.y) + flow.at[i]))
					continue;
				light.address = addresses[i];
				light.command = protocol::LightSyncConnect;
				ApplySoon();
			}
		}
	}

	if (local)
		row("##headset", st.name, connected ? "Connected" : "Searching", connected ? P.violet : P.mute, nullptr, {});
	else
	{
		if (!setupOpen_)
			setup::Look(connected ? 60 : 5);
		const setup::Status now = setup::Now();
		const setup::Headset* headset = HeadsetToSetUp(now, setupTarget_);
		SetupText line = { "Headset", light.paired ? "Paired" : "Not paired", light.paired ? P.violet : P.mute };
		if (headset && (!connected || NeedsSetup(*headset)))
			line = DescribeApp(now, *headset);
		else if (connected)
			line.headline = st.name;
		else if (!light.paired || st.link == LightSync::VersionMismatch)
			line = DescribeSearch(now);
		else if (st.name[0])
			line.headline = st.name;
		if (row("##headset", line.headline, line.detail, line.color, nullptr, { "Headset setup" }) == 0)
			setupOpen_ = true;
		if (now.problem != setup::Problem::None)
		{
			const SetupText problem = DescribeProblem(now);
			row("##problem", problem.headline, problem.detail, problem.color, nullptr, {});
		}
	}

	if (clicked >= 0)
	{
		if (canTurnOff && clicked == 0)
		{
			if (light.active)
				stopOpen_ = true;
			else
				light.turnOff();
		}
		else
			light.forget();
		ApplySoon();
	}
	return panel.End();
}

float UserInterface::RenderSettings(ImVec2 pos, float width)
{
	LightSync& light = CalCtx.lightSync;
	const Type heading = Heading();
	float y = Paragraph(Body(), pos, width, P.warn, "NOTE: Most settings below require re-calibration to be applied") + px(16.0f);
	Put(ImGui::GetWindowDrawList(), heading, ImVec2(pos.x, y), P.ink, "Tracking Method");
	y = RenderMethods(ImVec2(pos.x, y + heading.line + rem(1.0f)), width);
	if (light.enabled || light.active)
		y = RenderLightSync(ImVec2(pos.x, y + px(14.0f)), width);
	y += px(24.0f);

	const float between = px(20.0f);
	const bool stacked = width < px(800.0f);
	const float column = stacked ? width : (width - between) * 0.5f;

	float left = y;
	{
		Panel panel(ImVec2(pos.x, y), column);
		auto toggle = [&](const char* label, const char* hint, bool& value)
		{
			const bool clicked = ToggleRow(panel, label, hint, value);
			if (clicked)
				value = !value;
			return clicked;
		};

		toggle("Fallback to SLAM", "Temporarily uses the headset's own (SLAM) tracking if the head tracker loses line of sight.", CalCtx.fallbackToSlam);
		toggle("Enable Angular Velocity", "Passes the tracker's angular velocity through to SteamVR. Off by default, it can cause issues with some devices.", CalCtx.enableAngularVelocity);
		if (toggle("Allow Same Tracking Space",
			"Normally calibration requires the head tracker to come from a different tracking system than the headset. Turn this on if you want to use a lighthouse tracker as the head tracker for a lighthouse headset (e.g. Vive Tracker + Valve Index). Only enable this if you know what you are doing.",
			CalCtx.allowSameSpaceCalibration))
			SaveProfile(CalCtx);
		toggle("Relative Calibration",
			"Continuously re-aligns SLAM-tracked devices (controllers etc.) to the calibrated space by comparing the headset's SLAM pose with the tracker-driven pose.",
			CalCtx.continuousSync);
		if (toggle("Hide Head Tracker",
			"Parks the tracker mounted on your headset far out of the way so games and SteamVR stop treating it as a device in your play space. Alignment is unaffected. Needs HMD Driven with a tracker, and pauses itself while you calibrate.",
			CalCtx.hideHeadTracker) && CalCtx.validProfile)
			SaveProfile(CalCtx);
		if (toggle("Stay Aligned",
			"Only for HMD Driven + No Tracker, and it still requires at least one Vive/Tundra hip tracker (SteamVR role \"Waist\"). It reduces drift over time when hiccups occur. It will not completely eliminate drift, but it reduces it drastically.",
			CalCtx.stayAligned) && CalCtx.validProfile)
			SaveProfile(CalCtx);
		if (CalCtx.stayAligned)
		{
			const auto& st = CalCtx.driverStatus;
			if (light.active)
				NoteRow(panel, "Not used with Light Sync.");
			else if (!(CalCtx.followSlamHmd && CalCtx.noHeadTracker))
				NoteRow(panel, "Inactive: needs HMD Driven + No Tracker.");
			else if (!st.stayActive)
				NoteRow(panel, "Waiting for calibration.");
			else if (!st.stayHipFound)
				NoteRow(panel, "No tracker with SteamVR role Waist found. Only headset recenters and hiccups are handled.");
			else if (!st.stayBodyReady)
				NoteRow(panel, "Learning the hip tracker. Stand normally for about a minute in total.");
			else if (st.stayRescuing)
				NoteRow(panel, "Re-aligning after a headset pause.");
			else
			{
				char line[192];
				std::snprintf(line, sizeof line, "%s %.1f deg / %.1f cm, %s %u, %s %u", loc::tr("Correction"), st.stayYawDeg, st.stayShiftM * 100.0,
					loc::tr("recenters"), st.stayRecenters, loc::tr("hiccups held"), st.stayHeld);
				NoteRow(panel, line);
			}
		}

		const bool lockBlocked = light.active || CalCtx.openHouse;
		if (ToggleRow(panel, "Lock Base Stations",
			"Keeps your base stations where they were when you calibrated. SteamVR sometimes moves base stations by mistake (for example after a tracker loses tracking or the headset wakes from standby), which makes your hands, feet or the whole view jump. Works in all modes. If you really move a base station, just calibrate again.",
			CalCtx.lockBaseStations && !lockBlocked, !lockBlocked))
		{
			CalCtx.lockBaseStations = !CalCtx.lockBaseStations;
			SendUniverseLock();
			if (CalCtx.validProfile)
				SaveProfile(CalCtx);
		}
		if (light.active)
			NoteRow(panel, "Not needed with Light Sync and stays off while it is active.");
		else if (CalCtx.openHouse)
			NoteRow(panel, "OpenHouse is installed and takes care of your base stations itself, so Lock Base Stations is not needed and stays off.");
		else if (CalCtx.lockBaseStations)
		{
			const auto& st = CalCtx.driverStatus;
			if (st.lockState == 1)
				NoteRow(panel, "Calibrate once to activate the lock.");
			else if (st.lockState == 3)
				NoteRow(panel, "Paused while calibrating.");
			else if (st.lockState == 2)
			{
				char line[256];
				std::snprintf(line, sizeof line, "%s: %u. %s: %u, %s %.0f cm.", loc::tr("Locked base stations"), st.lockBases,
					loc::tr("SteamVR moves held this session"), st.lockHeldJumps, loc::tr("largest"), st.lockLargestHeldM * 100.0);
				std::string note = line;
				if (st.lockOffsetM > 0.02)
				{
					std::snprintf(line, sizeof line, "\n%s %.0f cm / %.1f deg. %s", loc::tr("SteamVR currently places your devices away from the calibration by"),
						st.lockOffsetM * 100.0, st.lockOffsetDeg, loc::tr("This is held. If you really moved a base station, calibrate again."));
					note += line;
				}
				if (st.lockInconsistentM > 0.1)
				{
					std::snprintf(line, sizeof line, "\n%s (%.0f cm). %s", loc::tr("Your SteamVR base station layout is inconsistent"),
						st.lockInconsistentM * 100.0, loc::tr("Redo SteamVR Room Setup, then calibrate again."));
					note += line;
				}
				NoteRow(panel, note.c_str());
			}
		}
		if (toggle("Disable Voice Help", "Disables the voice that tells you how to calibrate during the calibration.", CalCtx.disableVoiceHelp))
			SaveProfile(CalCtx);
		left = panel.End();
	}

	const ImVec2 corner(stacked ? pos.x : pos.x + column + between, stacked ? left + between : y);
	float right = corner.y;
	{
		ImDrawList* dl = ImGui::GetWindowDrawList();
		Panel panel(corner, column);
		double prediction = CalCtx.predictionTime;
		if (SliderRow(panel, "Prediction Time", "How many frames of prediction SteamVR applies to the tracker. Some wireless solutions may need more prediction to feel smooth.", &prediction, 0.0, 10.0, 0.1, "%.1f"))
			CalCtx.predictionTime = (float)prediction;

		{
			static const char* const labels[4] = { "1.00", "1.25", "1.50", "2.00" };
			static const float scales[4] = { 1.0f, 1.25f, 1.5f, 2.0f };
			const Type strong = Strong();
			const ImVec2 chips = ChipsSize(labels, 4, Body());
			const float title = Width(strong, "UI Scale");
			const bool below = title + rem(1.0f) + chips.x > panel.Inner();
			const Block hint = Wrap(Small(), "Size of text and controls in this window and in the SteamVR dashboard overlay.", panel.Inner());
			const float head = below ? strong.line + rem(0.6f) + chips.y : chips.y;
			const Panel::Row row = panel.Add("##scale", head + rem(1.0f) + hint.height);
			Put(dl, strong, ImVec2(row.pos.x, row.pos.y + (below ? 0.0f : (chips.y - strong.line) * 0.5f)), P.ink, "UI Scale");
			int active = -1;
			for (int i = 0; i < 4; i++)
				if (std::fabs(CalCtx.uiScale - scales[i]) < 0.001f)
					active = i;
			const int clicked = Chips("##scales", ImVec2(below ? row.pos.x : row.pos.x + row.width - chips.x, row.pos.y + head - chips.y), labels, 4, active, Body());
			if (clicked >= 0 && clicked != active)
			{
				CalCtx.uiScale = scales[clicked];
				SaveProfile(CalCtx);
			}
			Put(dl, Small(), ImVec2(row.pos.x, row.pos.y + head + rem(1.0f)), P.mute, hint);
		}

		{
			const Panel::Row row = panel.Add("##speed", Strong().line);
			Put(dl, Strong(), row.pos, P.ink, "Calibration Speed");
		}
		struct SpeedOpt { const char* label; const char* hint; CalibrationContext::Speed speed; };
		static const SpeedOpt speeds[3] = {
			{ "Fast", "One pass through the look-around sequence. Quickest option, but small mistakes during calibration show up as inaccuracy.", CalibrationContext::FAST },
			{ "Slow", "Recommended. Two passes through the look-around sequence, so the same samples cover more directions.", CalibrationContext::SLOW },
			{ "Very Slow", "Three passes and the most samples. Use this when you want the most precise result.", CalibrationContext::VERY_SLOW },
		};
		for (const SpeedOpt& option : speeds)
			if (RadioRow(panel, option.label, option.hint, CalCtx.calibrationSpeed == option.speed))
				CalCtx.calibrationSpeed = option.speed;

		{
			const Panel::Row row = panel.Add("##about", Body().line, true);
			Put(dl, Body(), row.pos, P.ink, "About SpaceSync");
			if (row.touch.clicked)
				aboutOpen_ = true;
		}
		right = panel.End();
	}
	return std::max(left, right);
}

namespace
{
	ImVec2 DialogPad() { return ImVec2(Container() <= 700.0f ? px(14.0f) : rem(1.35f), Container() <= 700.0f ? px(14.0f) : rem(1.15f)); }

	float DialogHead(const char* title, bool& open)
	{
		const ImVec2 origin = ImGui::GetCursorScreenPos(), pad = DialogPad();
		const float width = ImGui::GetWindowSize().x;
		Look flat;
		flat.kind = Kind::Flat;
		const ImVec2 size = ButtonSize("Close", flat);
		const float y = origin.y + Hair() + pad.y;
		const Type heading = Heading();
		Put(ImGui::GetWindowDrawList(), heading, ImVec2(origin.x + pad.x + Hair(), y + (size.y - heading.line) * 0.5f), P.ink,
			Shorten(heading, title, width - 2.0f * pad.x - size.x - rem(1.0f)).c_str());
		if (Button("Close", ImVec2(origin.x + width - pad.x - Hair() - size.x, y), flat))
			open = false;
		DialogLine(y + size.y + pad.y);
		return y + size.y + pad.y + Hair();
	}

	int DialogFoot(float& y, const std::vector<std::pair<const char*, Kind>>& buttons, bool enabled = true)
	{
		const ImVec2 pad = DialogPad();
		DialogLine(y);
		y += Hair() + pad.y;
		std::vector<Look> looks;
		std::vector<ImVec2> sizes;
		float total = 0.0f, height = 0.0f;
		for (const auto& button : buttons)
		{
			Look look;
			look.kind = button.second;
			looks.push_back(look);
			sizes.push_back(ButtonSize(button.first, look));
			total += sizes.back().x + rem(1.0f);
			height = std::max(height, sizes.back().y);
		}
		float x = ImGui::GetWindowPos().x + ImGui::GetWindowSize().x - pad.x - Hair() - total + rem(1.0f);
		int clicked = -1;
		for (size_t i = 0; i < buttons.size(); i++)
		{
			if (Button(buttons[i].first, ImVec2(x, y + (height - sizes[i].y) * 0.5f), looks[i], enabled || buttons[i].second == Kind::Normal))
				clicked = (int)i;
			x += sizes[i].x + rem(1.0f);
		}
		y += height + pad.y + Hair();
		return clicked;
	}

	void DrawCue(ImDrawList* dl, Cue cue, ImVec2 c, float size)
	{
		const unsigned wrong = 0xef9395;
		auto turned = [&](float angle, std::initializer_list<ImVec2> points)
		{
			const float s = std::sin(angle), k = std::cos(angle);
			std::vector<ImVec2> out;
			for (const ImVec2& p : points)
				out.emplace_back(c.x + (p.x * k - p.y * s) * size, c.y + (p.x * s + p.y * k) * size);
			return out;
		};
		switch (cue)
		{
		case Cue::Ring:
			dl->AddCircle(c, size * 0.5f - rem(0.105f), Col(P.violet), 0, rem(0.21f));
			break;
		case Cue::Dot:
			dl->AddCircleFilled(c, size * 0.5f, Col(P.ink));
			break;
		case Cue::Success:
			Stroke(dl, turned(0.0f, { ImVec2(0.4455f, -0.2173f), ImVec2(-0.1414f, 0.3696f), ImVec2(-0.4455f, 0.0655f) }), Col(P.violet), rem(0.24f), false, false);
			break;
		case Cue::Failure:
			Stroke(dl, turned(Pi * 0.25f, { ImVec2(-0.46f, 0.0f), ImVec2(0.46f, 0.0f) }), Col(wrong), rem(0.23f));
			Stroke(dl, turned(-Pi * 0.25f, { ImVec2(-0.46f, 0.0f), ImVec2(0.46f, 0.0f) }), Col(wrong), rem(0.23f));
			break;
		default:
		{
			const float angle = cue == Cue::Right ? 0.0f : cue == Cue::Down ? Pi * 0.5f : cue == Cue::Left ? Pi : -Pi * 0.5f;
			Stroke(dl, turned(angle, { ImVec2(-0.39f, 0.0f), ImVec2(0.4f, 0.0f) }), Col(P.ink), rem(0.2f));
			Stroke(dl, turned(angle, { ImVec2(0.15f, -0.29f), ImVec2(0.44f, 0.0f), ImVec2(0.15f, 0.29f) }), Col(P.ink), rem(0.2f), false, false);
			break;
		}
		}
	}
}

void UserInterface::RenderPicker()
{
	if (!pickerOpen_)
		return;
	if (CalCtx.lightSync.active || !vr::VRSystem())
		pickerOpen_ = false;
	bool open = pickerOpen_ || ImGui::IsPopupOpen("##picker");
	if (!BeginDialog("##picker", rem(27.0f), open))
	{
		pickerOpen_ = open;
		return;
	}
	if (!pickerOpen_)
		open = false;

	ImDrawList* dl = ImGui::GetWindowDrawList();
	const ImVec2 origin = ImGui::GetCursorScreenPos();
	const float width = ImGui::GetWindowSize().x;
	const Type title = Text(F.semibold, 0.92f, -0.02f);
	float y = origin.y + Hair() + rem(1.0f);
	Put(dl, title, ImVec2(origin.x + Hair() + rem(1.25f), y), P.mute, "Shake a device to light it up");
	y += title.line + rem(1.0f);
	dl->AddRectFilled(ImVec2(origin.x, Snap(y)), ImVec2(origin.x + width, Snap(y) + Hair()), Col(P.edge));
	y += Hair() + rem(0.45f);

	int current = 0;
	const std::vector<Candidate> entries = CollectCandidates(current);
	const Type type = Text(F.semibold, 0.98f), serial = Mono(0.8f), note = Text(F.medium, 0.86f);
	const float row = rem(3.0f);
	for (int i = 0; i < (int)entries.size(); i++)
	{
		const Candidate& e = entries[i];
		const ImVec2 a(origin.x + Hair() + rem(0.45f), y), b(origin.x + width - Hair() - rem(0.45f), y + row);
		const Touch touch = Hit(e.serial.empty() ? "##automatic" : e.serial.c_str(), a, b);
		const float radius = rem(0.55f), middle = (a.y + b.y) * 0.5f;
		if (i == current)
			dl->AddRectFilled(a, b, Col(P.candidate, 0.08f), radius);
		if (touch.hovered)
			dl->AddRectFilled(a, b, Col(P.white, 0.043f), radius);
		if (e.glow > 0.0f)
		{
			dl->AddRectFilled(a, b, Col(P.violet, 0.24f * e.glow), radius);
			dl->AddRect(a, b, Col(P.violet, e.glow), radius, 0, Hair());
		}

		float x = a.x + rem(0.85f);
		if (!e.serial.empty())
		{
			dl->AddCircleFilled(ImVec2(x + rem(0.28f), middle), rem(0.28f), Col(Mix(P.still, P.violet, e.glow)));
			x += rem(1.36f);
		}
		float right = b.x - rem(0.85f);
		if (i == current)
		{
			const float s = rem(0.3f);
			const ImVec2 c(right - rem(0.42f), middle);
			Stroke(dl, { ImVec2(c.x - s * 1.25f, c.y + s * 0.1f), ImVec2(c.x - s * 0.3f, c.y + s), ImVec2(c.x + s * 1.3f, c.y - s * 0.85f) }, Col(P.violet), std::max(1.0f, px(1.7f)), false, false);
			right -= rem(1.5f);
		}
		const char* extra = e.note ? e.note : e.serial != e.model ? e.serial.c_str() : "";
		const Type& extraType = e.note ? note : serial;
		const float extraWidth = Width(extraType, extra);
		Put(dl, extraType, ImVec2(right - extraWidth, middle - extraType.line * 0.5f), e.note ? P.warn : P.dim, extra);
		const std::string label = Shorten(type, e.model.c_str(), right - extraWidth - rem(0.6f) - x);
		Put(dl, type, ImVec2(x, middle - type.line * 0.5f), i == current ? P.violet : P.ink, label.c_str());

		if (touch.clicked)
		{
			if (i != current)
			{
				CalCtx.PickedDevice() = e.serial;
				SaveProfile(CalCtx);
			}
			open = false;
		}
		y += row;
	}
	pickerOpen_ = open;
	EndDialog(y + rem(0.45f) + Hair(), open);
}

void UserInterface::RenderWizard()
{
	bool open = wizardOpen_;
	if (!BeginDialog("##wizard", rem(35.0f), open, false))
		return;

	const CalibrationState st = CalCtx.state;
	const bool running = st == CalibrationState::Begin || st == CalibrationState::Detect || st == CalibrationState::Sampling;
	float fraction = 0.0f;
	std::string lastLine;
	CalibrationFeedback(fraction, lastLine);

	std::string counter, title;
	Cue cue = Cue::Ring;
	float fill = 0.0f;
	bool done = false, failed = false;
	if (st == CalibrationState::Begin)
	{
		counter = "Starting";
		title = "Starting calibration";
	}
	else if (st == CalibrationState::Detect)
	{
		counter = "Detecting tracker";
		title = "Move your head around";
		fill = fraction;
	}
	else if (st == CalibrationState::Sampling)
	{
		const int total = CalCtx.sequenceSteps > 0 ? CalCtx.sequenceSteps : CalCtx.SequenceStepCount();
		const int step = std::min(total - 1, std::max(0, CalCtx.sequenceStep));
		char buf[64];
		std::snprintf(buf, sizeof buf, loc::tr("Step %d of %d"), step + 1, total);
		counter = buf;
		title = kSteps[step % kStepCount].title;
		cue = kSteps[step % kStepCount].cue;
		fill = fraction;
	}
	else if (CalCtx.lastCalibrationOk)
	{
		done = true;
		counter = "Complete";
		title = "Done";
		cue = Cue::Success;
		fill = 1.0f;
	}
	else
	{
		failed = true;
		counter = "Aborted";
		title = "Calibration failed";
		cue = Cue::Failure;
	}

	ImDrawList* dl = ImGui::GetWindowDrawList();
	const ImVec2 origin = ImGui::GetCursorScreenPos(), pad = DialogPad();
	const float width = ImGui::GetWindowSize().x;
	float y = origin.y + Hair() + pad.y;
	{
		const Type heading = Heading(), side = Text(F.medium, 0.93f, 0.0f, 1.55f);
		Put(dl, heading, ImVec2(origin.x + Hair() + pad.x, y), P.ink, "Calibration");
		Put(dl, side, ImVec2(origin.x + width - Hair() - pad.x - Width(side, counter.c_str()), y + (heading.line - side.line) * 0.5f), P.mute, counter.c_str());
		y += heading.line + pad.y;
		DialogLine(y);
		y += Hair();
	}
	{
		const float middle = origin.x + width * 0.5f, edge = Hair() + rem(1.8f), size = rem(2.9f), gap = rem(1.45f);
		y += rem(2.5f);
		DrawCue(dl, cue, ImVec2(middle, y + size * 0.5f), size);
		y += size + gap;
		const Type big = Text(F.bold, 1.52f, -0.02f, 1.3f);
		const Block text = Wrap(big, title.c_str(), width - 2.0f * edge);
		PutCentered(dl, big, ImVec2(middle, y), P.ink, text);
		y += text.height + gap;
		const ImVec2 a(Snap(origin.x + edge), Snap(y)), b(Snap(origin.x + width - edge), Snap(y + rem(0.3f)));
		dl->AddRectFilled(a, b, Col(P.edge), rem(0.15f));
		if (fill > 0.0f)
			dl->AddRectFilled(a, ImVec2(a.x + (b.x - a.x) * std::min(1.0f, fill), b.y), Col(P.violet), rem(0.15f));
		y += rem(0.3f);
		if (failed || (st == CalibrationState::Sampling && lastLine.find("samples") != std::string::npos))
		{
			const Block message = Wrap(Small(), lastLine.c_str(), width - 2.0f * edge);
			y += gap;
			PutCentered(dl, Small(), ImVec2(middle, y), failed ? 0xef9395 : P.mute, message);
			y += message.height;
		}
		y += rem(2.0f);
	}
	DialogLine(y);
	y += Hair() + pad.y;
	const ImVec2 size = ButtonSize("Cancel");
	if (Button(running ? "Cancel" : "Close", ImVec2(origin.x + Hair() + pad.x, y)))
	{
		if (running)
			CancelCalibration();
		open = false;
	}
	if (done)
	{
		Look primary;
		primary.kind = Kind::Primary;
		if (Button("Done", ImVec2(origin.x + width - Hair() - pad.x - ButtonSize("Done", primary).x, y), primary))
			open = false;
	}
	wizardOpen_ = open;
	EndDialog(y + size.y + pad.y + Hair(), open);
}

namespace
{
	bool Confirm(const char* id, bool& open, const char* title, const char* text, const char* action)
	{
		if (!BeginDialog(id, rem(28.0f), open))
			return false;
		ImDrawList* dl = ImGui::GetWindowDrawList();
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		const float pad = rem(1.6f) + Hair(), inner = ImGui::GetWindowSize().x - 2.0f * pad;
		const Type heading = Text(F.bold, 1.25f, -0.02f), body = Text(F.medium, 0.96f, 0.0f, 1.6f);
		float y = origin.y + pad;
		const Block head = Wrap(heading, title, inner), message = Wrap(body, text, inner);
		Put(dl, heading, ImVec2(origin.x + pad, y), P.ink, head);
		y += head.height + rem(1.0f);
		Put(dl, body, ImVec2(origin.x + pad, y), P.mute, message);
		y += message.height + rem(1.45f);

		Look danger;
		danger.kind = Kind::Danger;
		const ImVec2 cancel = ButtonSize("Cancel"), act = ButtonSize(action, danger);
		const float right = origin.x + pad + inner;
		if (Button("Cancel", ImVec2(right - act.x - rem(0.7f) - cancel.x, y)))
			open = false;
		const bool confirmed = Button(action, ImVec2(right - act.x, y), danger);
		if (confirmed)
			open = false;
		EndDialog(y + act.y + pad, open);
		return confirmed;
	}
}

void UserInterface::RenderRemove()
{
	if (Confirm("##remove", removeOpen_, "Remove Calibration?", "All offsets will be discarded. You will need to calibrate again.", "Remove"))
	{
		CalCtx.Clear();
		SaveProfile(CalCtx);
	}
}

void UserInterface::RenderStop()
{
	if (Confirm("##stop", stopOpen_, "Stop Light Sync?", "The headset cameras will stop tracking the base stations. You can start again at any time.", "Stop Light Sync"))
	{
		CalCtx.lightSync.turnOff();
		ApplySoon();
	}
}

void UserInterface::RenderSetup()
{
	if (!BeginDialog("##setup", px(510.0f), setupOpen_))
		return;

	const LightSync& light = CalCtx.lightSync;
	const auto& st = light.status;
	setup::Look(5);
	const setup::Status now = setup::Now();
	const setup::Headset* headset = HeadsetToSetUp(now, setupTarget_);
	const bool connected = light.connected(), idle = now.doing == setup::Doing::Nothing;
	const bool pairing = light.known && st.link == LightSync::Pairing && st.code[0];
	const auto* unknown = light.known ? HeadsetToPair(st) : nullptr;

	int step = 0;
	if (headset && NeedsSetup(*headset))
		step = 1;
	else if (connected)
		step = 4;
	else if (pairing || (headset && unknown))
		step = 3;
	else if (headset)
		step = 2;

	std::string hint;
	const char* action = nullptr;
	switch (step)
	{
	case 0:
	{
		const SetupText search = DescribeSearch(now);
		if (now.found == setup::Found::Nothing)
			hint = std::string(loc::tr("Connect your headset with a USB cable and allow USB debugging.")) + "\n"
				+ loc::tr("No cable? Open Wireless debugging in the developer settings of the headset and tap Pair device with pairing code.");
		else
		{
			hint = now.found == setup::Found::NoAdb && idle ? "" : loc::tr(search.headline);
			if (*search.detail)
				hint += (hint.empty() ? "" : "\n") + std::string(loc::tr(search.detail));
		}
		if (now.found == setup::Found::NoAdb)
			action = "Find headset";
		break;
	}
	case 1:
		hint = headset->root && headset->app == setup::App::Missing && idle ? "Your headset is ready for the SpaceSync app." : DescribeApp(now, *headset).detail;
		action = headset->app == setup::App::Missing ? "Install" : "Update";
		break;
	case 2:
		hint = DescribeApp(now, *headset).detail;
		action = "Open app";
		break;
	case 3:
		hint = pairing ? std::string(loc::tr("Compare the code and confirm it on your headset")) : std::string(unknown->name) + ": " + loc::tr("open the SpaceSync app, tap Choose PC and pick this PC");
		break;
	default:
		break;
	}

	ImDrawList* dl = ImGui::GetWindowDrawList();
	const ImVec2 origin = ImGui::GetCursorScreenPos(), pad = DialogPad();
	const float x = origin.x + Hair() + pad.x, inner = ImGui::GetWindowSize().x - 2.0f * (pad.x + Hair());
	float y = DialogHead("Headset setup", setupOpen_) + pad.y;

	if (now.headsets.size() > 1)
	{
		std::vector<const char*> names;
		int active = 0;
		for (const setup::Headset& each : now.headsets)
		{
			if (&each == headset)
				active = (int)names.size();
			names.push_back(each.name);
		}
		const int clicked = Chips("##headsets", ImVec2(x, y), names.data(), (int)names.size(), active, Body());
		if (clicked >= 0)
			setupTarget_ = now.headsets[clicked].id;
		y += ChipsSize(names.data(), (int)names.size(), Body()).y;
	}
	else if (headset || (connected && st.name[0]))
	{
		Put(dl, Strong(), ImVec2(x, y), P.ink, headset ? headset->name : st.name);
		y += Strong().line;
	}
	else
		y -= rem(1.1f);

	static const char* const topics[4] = { "Find headset", "Install app", "Open app", "Pair headset" };
	for (int i = 0; i < 4; i++)
	{
		const bool current = i == step;
		if (i > 0)
		{
			dl->AddRectFilled(ImVec2(Snap(x), Snap(y)), ImVec2(Snap(x + inner), Snap(y) + Hair()), Col(P.line));
			y += Hair();
		}
		y += rem(1.1f);
		const char number[2] = { (char)('1' + i), 0 };
		const float lead = rem(1.6f);
		const Copy copy = MakeCopy(topics[i], current ? hint.c_str() : "", inner - lead);
		const unsigned color = current ? P.violet : P.ink;
		if (i < step)
		{
			const float s = rem(0.22f);
			const ImVec2 c(x + rem(0.3f), y + copy.height * 0.5f);
			Stroke(dl, { ImVec2(c.x - s * 1.25f, c.y + s * 0.1f), ImVec2(c.x - s * 0.3f, c.y + s), ImVec2(c.x + s * 1.3f, c.y - s * 0.85f) }, Col(P.violet), std::max(1.0f, px(1.7f)), false, false);
		}
		else
			Put(dl, Body(), ImVec2(x, y + (copy.height - Body().line) * 0.5f), color, number);
		Put(dl, Strong(), ImVec2(x + lead, y), color, copy.label);
		Put(dl, Small(), ImVec2(x + lead, y + copy.label.height + rem(0.25f)), P.mute, copy.hint);
		y += copy.height;

		if (current && i == 0 && !now.pairingAddress.empty())
		{
			const Type mono = Mono(1.0f);
			const float height = ButtonSize("Pair").y;
			y += rem(0.8f);
			Put(dl, Small(), ImVec2(x + lead, y), P.ink, now.doing == setup::Doing::Pairing ? "Pairing" : "Type in the code that the headset shows");
			y += Small().line + rem(0.5f);
			ImGui::PushFont(mono.font, ImGuiSize(mono));
			ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(rem(0.82f), (height - ImGui::GetFontSize()) * 0.5f));
			ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, px(8.0f));
			ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, Hair());
			ImGui::PushStyleColor(ImGuiCol_Border, ColV(P.edge));
			ImGui::SetCursorScreenPos(ImVec2(x + lead, y));
			ImGui::SetNextItemWidth(rem(7.0f));
			ImGui::InputTextWithHint("##pairingCode", "000000", pairingCode_, sizeof pairingCode_, ImGuiInputTextFlags_CharsDecimal);
			ImGui::SetCursorScreenPos(origin);
			ImGui::PopStyleColor();
			ImGui::PopStyleVar(3);
			ImGui::PopFont();
			if (Button("Pair", ImVec2(x + lead + rem(7.6f), y), {}, idle && std::strspn(pairingCode_, "0123456789") == 6))
			{
				setup::Pair(now.pairingAddress, pairingCode_);
				pairingCode_[0] = 0;
			}
			y += height;
		}
		if (current && i == 3 && pairing)
		{
			char code[16];
			std::snprintf(code, sizeof code, "%.3s %.3s", st.code, st.code + 3);
			const Type mono = Mono(2.0f);
			y += rem(1.0f);
			Put(dl, mono, ImVec2(x + (inner - Width(mono, code)) * 0.5f, y), P.ink, code);
			y += mono.line;
		}
		y += rem(1.1f);
	}

	if (now.problem != setup::Problem::None)
	{
		const SetupText problem = DescribeProblem(now);
		const Block head = Wrap(Small(), problem.headline, inner), detail = Wrap(Small(), problem.detail, inner);
		Put(dl, Small(), ImVec2(x, y), P.bad, head);
		Put(dl, Small(), ImVec2(x, y + head.height), P.mute, detail);
		y += head.height + detail.height;
	}
	y += pad.y;

	std::vector<std::pair<const char*, Kind>> buttons;
	if (step == 4)
		buttons.emplace_back("Done", Kind::Primary);
	else
		buttons.emplace_back("Cancel", Kind::Normal);
	if (action)
		buttons.emplace_back(action, Kind::Primary);
	const int clicked = DialogFoot(y, buttons, idle || step == 4);
	if (clicked == 0)
		setupOpen_ = false;
	else if (clicked == 1)
	{
		if (step == 0)
			setup::LoadAdb();
		else if (step == 1)
			setup::Install(headset->serial);
		else
			setup::Open(headset->serial);
	}
	EndDialog(y, setupOpen_);
}

void UserInterface::RenderAbout()
{
	if (!BeginDialog("##about", px(510.0f), aboutOpen_))
		return;
	ImDrawList* dl = ImGui::GetWindowDrawList();
	const ImVec2 origin = ImGui::GetCursorScreenPos(), pad = DialogPad();
	const float x = origin.x + Hair() + pad.x, inner = ImGui::GetWindowSize().x - 2.0f * (pad.x + Hair());
	float y = DialogHead("About SpaceSync", aboutOpen_) + pad.y;
	const float logo = px(56.0f), height = logo * 50.0f / 88.0f;
	Logo(dl, ImVec2(x, y), logo);
	Put(dl, Strong(), ImVec2(x + logo + rem(1.0f), y + (height - Strong().line) * 0.5f), P.ink, "SpaceSync " SPACESYNC_VERSION);
	y = Paragraph(Body(), ImVec2(x, y + height), inner, P.ink, "SpaceSync by Shinyflvres. Based on OpenVR-SpaceOverride by Nyabsi and SpaceCalibrator by tach and pushrax.");
	y = Paragraph(Small(), ImVec2(x, y), inner, P.mute, "AGPL-3.0 \xC2\xB7 Manrope and JetBrains Mono") + pad.y;
	if (DialogFoot(y, { { "Done", Kind::Primary } }) == 0)
		aboutOpen_ = false;
	EndDialog(y, aboutOpen_);
}

void UserInterface::RenderClosingOverlay()
{
	if (!closing_)
		return;

	const float W = ImGui::GetIO().DisplaySize.x;
	const float H = ImGui::GetIO().DisplaySize.y;
	ImDrawList* dl = ImGui::GetForegroundDrawList();
	dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), Col(P.page, 0.97f));

	std::string station;
	for (const auto& s : lighthouse::Stations())
	{
		if (s.busy)
		{
			station = s.name;
			break;
		}
	}
	const bool sleep = CalCtx.dynamicPowerMode == 1;
	char line[256];
	if (!station.empty())
		std::snprintf(line, sizeof line, loc::tr(sleep ? "Setting basestation \"%s\" to sleep..." : "Setting basestation \"%s\" to standby..."), station.c_str());
	else
		std::snprintf(line, sizeof line, "%s", loc::tr(sleep ? "Setting basestations to sleep..." : "Setting basestations to standby..."));

	const float middle = W * 0.5f, radius = rem(1.35f);
	const Type big = Text(F.bold, 1.52f, -0.02f, 1.3f);
	const Block title = Wrap(big, line, W - 2.0f * Gutter());
	const Block note = Wrap(Small(), sleep ? "The window closes when all basestations are asleep." : "The window closes when all basestations are in standby.", W - 2.0f * Gutter());
	float y = (H - 2.0f * radius - rem(1.45f) - title.height - rem(0.5f) - note.height) * 0.5f;
	std::vector<ImVec2> arc;
	const float turn = (float)std::fmod(ImGui::GetTime() * 5.0, 2.0 * Pi);
	for (int i = 0; i <= 32; i++)
		arc.emplace_back(middle + std::cos(turn + (float)i / 32.0f * 4.7f) * radius, y + radius + std::sin(turn + (float)i / 32.0f * 4.7f) * radius);
	Stroke(dl, arc, Col(P.violet), rem(0.21f));
	y += 2.0f * radius + rem(1.45f);
	PutCentered(dl, big, ImVec2(middle, y), P.ink, title);
	PutCentered(dl, Small(), ImVec2(middle, y + title.height + rem(0.5f)), P.mute, note);
}
