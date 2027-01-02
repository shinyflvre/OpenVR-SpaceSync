// SPDX-License-Identifier: AGPL-3.0-only
// Modified by Shinyflvres, 2026-08-23. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#include "UserInterface.h"
#include "Calibration.h"
#include "Configuration.h"
#include "HeadsetSetup.h"
#include "Lighthouse.h"
#include "Localization.h"
#include "Theme.h"
#include "TrackingSystems.h"
#include "Version.h"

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

float UserInterface::sLangZoneMinX = 0.0f;
float UserInterface::sLangZoneMaxX = 0.0f;

static const char* kCreditLine = "SpaceSync Beta by Shinyflvres. A modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). Thanks to tach/pushrax for SpaceCalibrator.";
static const char* kVersionLabel = "v" SPACESYNC_VERSION;

namespace
{
	struct WizardStep { const char* title; Icon icon; };
	const WizardStep kSteps[] = {
		{ "Look left", Icon::ArrowLeft },
		{ "Look straight ahead", Icon::Dot },
		{ "Look right", Icon::ArrowRight },
		{ "Look straight ahead", Icon::Dot },
		{ "Look up", Icon::ArrowUp },
		{ "Look straight ahead", Icon::Dot },
		{ "Look down", Icon::ArrowDown },
		{ "Look straight ahead", Icon::Dot },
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

	// Text segments on one line with mixed fonts/colours.
	struct Segment { ImFont* font; float size; unsigned color; std::string text; };
	void InlineText(const std::vector<Segment>& segments)
	{
		ImDrawList* dl = ImGui::GetWindowDrawList();
		ImVec2 p = ImGui::GetCursorScreenPos();
		float x = p.x;
		float maxH = 0.0f;
		std::vector<ImVec2> sizes;
		for (auto& s : segments)
		{
			ImVec2 sz = TextSize(s.font, s.size, s.text.c_str());
			sizes.push_back(sz);
			maxH = std::max(maxH, sz.y);
		}
		for (size_t i = 0; i < segments.size(); i++)
		{
			const Segment& s = segments[i];
			DrawText(dl, s.font, s.size, ImVec2(x, p.y + (maxH - sizes[i].y) * 0.5f), s.color, s.text.c_str());
			x += sizes[i].x;
		}
		ImGui::Dummy(ImVec2(x - p.x, maxH));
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
			return { "Stopped", "Driver and app have different versions", "Restart SteamVR. If that does not help, reinstall SpaceSync", P.danger, false };
		if (!DriverConnected())
			return { "Stopped", "SpaceSync driver not loaded", "Restart SteamVR and enable the SpaceSync add-on", P.danger, false };
		if (st.otherAligner)
			return { "Stopped", "Another alignment program is loaded", "Turn off LHSync in the SteamVR add-ons, then restart SteamVR", P.danger, false };
		if (st.failed || light.stalled)
			return { "Stopped", "Light Sync stopped because of an error", "Restart SteamVR. The driver log shows the reason", P.danger, false };
		if (!light.known || !st.listening)
			return { "Starting", "Starting Light Sync", "", P.textMuted, false };

		switch (st.link)
		{
		case LightSync::VersionMismatch:
			return { "Stopped", "SpaceSync on the headset has a different version", "Update SpaceSync on the PC and on the headset", P.danger, false };
		case LightSync::Connecting:
			return { "Connecting", "Connecting to your headset", st.name, P.textMuted, false };
		case LightSync::Pairing:
			return { "Connecting", "Compare the code and confirm it on your headset", st.name, P.yellow, false };
		case LightSync::Connected:
			break;
		default:
			if (HeadsetsInUse(st) > 1)
				return { "Connecting", "Several headsets are in use", "Choose yours", P.yellow, false };
			if (const auto* h = HeadsetToPair(st))
				return { "Connecting", "Your headset does not know this PC yet", std::string(h->name) + ": " + loc::tr("open the SpaceSync app, tap Choose PC and pick this PC"), P.yellow, false };
			if (light.active)
				return { "Holding", "Connection to the headset lost", "The last alignment is kept until the headset is back", P.yellow, false };
			if (!light.paired && st.found > 1)
				return { "Connecting", "Several headsets found", "Choose yours", P.yellow, false };
			return { "Connecting", "Waiting for your headset", "Open the SpaceSync app on the headset and press Start", P.textMuted, false };
		}

		if (light.compare)
			return { "Comparing", "Comparing only, nothing is moved", "The driver log shows the difference", P.link, false };
		if (!light.active)
			return { "Connected", "Headset connected, not in use", "Pick Light Sync Driven to use it", P.textMuted, false };
		if (st.cameraState == LightSync::CamerasBlocked)
			return { "Stopped", "The headset cameras are not available", st.local ? "Start Pimax Play and allow desktop apps to use the camera in Windows" : "The SpaceSync app on the headset shows the reason", P.danger, false };
		if (st.cameraState != LightSync::CamerasRunning)
			return { "Starting", "Starting the headset cameras", "", P.textMuted, false };
		if (st.hint == LightSync::NoPose)
			return { "Waiting", "Waiting for the headset", "It continues on its own once you are back in SteamVR", P.textMuted, false };
		if (st.state == LightSync::Holding)
			return { "Holding", "Light Sync active", "No base station in sight, the last alignment is kept", P.green, true };
		if (st.state == LightSync::Aligned)
		{
			char line[96];
			std::snprintf(line, sizeof line, loc::tr("Estimated accuracy %.1f cm"), st.sigmaHandM * 100.0f);
			return { "Aligned", "Light Sync active", line, P.green, true };
		}

		const char* title = st.state == LightSync::Checking ? "Checking" : "Searching";
		switch (st.hint)
		{
		case LightSync::OneStation:
			return { title, "Only one base station seen", "Look towards another one", P.yellow, false };
		case LightSync::BrightLight:
			return { title, "Looking for your base stations", "A bright light may cover a base station", P.yellow, false };
		case LightSync::NoDevices:
			return { title, "Turn on a controller or tracker", "SteamVR needs one to know where your base stations are", P.yellow, false };
		case LightSync::StationsDisagree:
			return { title, "Your base stations do not fit together", "Redo SteamVR Room Setup", P.yellow, false };
		default:
			return { title, "Looking for your base stations", "Look around the room slowly", P.textMuted, false };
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
			return { "Downloading adb from Google", "SpaceSync needs it to talk to the headset", P.textMuted };
		switch (now.found)
		{
		case setup::Found::NoAdb:
			return { "App not on your headset yet?", "Connect your Quest Pro or Galaxy XR with a USB cable. This downloads adb from Google", P.textMuted };
		case setup::Found::DebuggingOff:
			return { "Headset connected, but USB debugging is off", "Turn on developer mode and USB debugging on the headset", P.yellow };
		case setup::Found::NotSupported:
			return { "This headset is not supported", "Light Sync needs a Quest Pro, a Galaxy XR or a Pimax Dream Air", P.danger };
		case setup::Found::NotAllowed:
			return { "Allow USB debugging in the headset", "Put it on and confirm the question", P.yellow };
		case setup::Found::Nothing:
			return { "App not on your headset yet?", "Turn on USB debugging on your Quest Pro or Galaxy XR and connect it with a USB cable", P.textMuted };
		default:
			return { "Looking for a connected headset", "", P.textMuted };
		}
	}

	SetupText DescribeApp(const setup::Status& now, const setup::Headset& headset)
	{
		if (now.target == headset.serial && now.doing == setup::Doing::Installing)
			return { headset.name, "Installing the SpaceSync app", P.textMuted };
		if (now.target == headset.serial && now.doing == setup::Doing::Opening)
			return { headset.name, "Opening the SpaceSync app", P.textMuted };
		if (!headset.root)
			return { headset.name, "No root found. Light Sync needs KernelSU or Magisk", P.danger };
		if (headset.app == setup::App::Missing)
			return { headset.name, "The SpaceSync app is not installed yet", P.yellow };
		if (headset.app == setup::App::Different)
			return { headset.name, "The SpaceSync app does not match this PC version", P.yellow };
		return { headset.name, "The SpaceSync app is installed. Put the headset on, open it and press Start", P.green };
	}

	SetupText DescribeProblem(const setup::Status& now)
	{
		switch (now.problem)
		{
		case setup::Problem::NoAdb:
			return { "adb could not be downloaded", "Check the internet connection, or install the Android platform tools yourself", P.danger };
		case setup::Problem::NoApp:
			return { "The headset app is missing in this installation", "Reinstall SpaceSync", P.danger };
		case setup::Problem::NotPaired:
			return { "Pairing over Wi-Fi failed", "Check the code and try again", P.danger };
		default:
			return { "The app could not be installed", now.detail.c_str(), P.danger };
		}
	}

	ButtonOpts SmallButton(bool enabled = true)
	{
		ButtonOpts small;
		small.fontSize = 12.0f;
		small.padX = 12.0f;
		small.padY = 7.0f;
		small.enabled = enabled;
		return small;
	}

	template <class Extra>
	int StatusCard(float designWidth, const SetupText& text, const std::vector<const char*>& buttons, bool enabled, Extra extra)
	{
		ImDrawList* dl = ImGui::GetWindowDrawList();
		const ImVec2 p = ImGui::GetCursorScreenPos();
		const float pad = px(16.0f);
		const float headH = TextSize(F.semibold, 13.0f, text.headline).y;
		const float detailH = TextSize(F.regular, 12.0f, "X").y;
		const float buttonH = TextSize(F.medium, 12.0f, "X").y + 2.0f * px(7.0f);
		const float h = 2.0f * px(13.0f) + std::max(headH + px(4.0f) + detailH, buttonH);
		const ImVec2 q(p.x + px(designWidth), p.y + h);
		dl->AddRectFilled(p, q, Col(P.inputBg), px(5.0f));
		dl->AddRect(p, q, Col(P.borderStrong), px(5.0f));

		const float textY = p.y + (h - headH - px(4.0f) - detailH) * 0.5f;
		dl->AddCircleFilled(ImVec2(p.x + pad + px(4.0f), textY + headH * 0.5f), px(4.0f), Col(text.color), 16);
		const float textX = p.x + pad + px(20.0f);
		DrawText(dl, F.semibold, 13.0f, ImVec2(textX, textY), P.textStrong, text.headline);
		DrawText(dl, F.regular, 12.0f, ImVec2(textX, textY + headH + px(4.0f)), P.textMuted, text.detail);

		const ButtonOpts small = SmallButton(enabled);
		float x = q.x - pad;
		int clicked = -1;
		for (int i = static_cast<int>(buttons.size()) - 1; i >= 0; i--)
		{
			x -= TextSize(F.medium, 12.0f, buttons[i]).x + 2.0f * px(small.padX);
			ImGui::SetCursorScreenPos(ImVec2(x, p.y + (h - buttonH) * 0.5f));
			if (Button(buttons[i], small))
				clicked = i;
			x -= px(8.0f);
		}
		extra(x, p.y, h);
		ImGui::SetCursorScreenPos(p);
		ImGui::Dummy(ImVec2(q.x - p.x, h));
		return clicked;
	}

	int StatusCard(float designWidth, const SetupText& text, const std::vector<const char*>& buttons, bool enabled = true)
	{
		return StatusCard(designWidth, text, buttons, enabled, [](float, float, float) {});
	}
}

// -----------------------------------------------------------------------------------------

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
		s.color = P.danger;
	}
	else if (!CalCtx.validProfile)
	{
		s.headline = "No calibration yet";
		s.detail = "Click the circle to calibrate";
		s.color = P.textMuted;
	}
	else if (!CalCtx.noHeadTracker && CalCtx.calibratedNoTracker)
	{
		s.headline = "Calibrated without a head tracker";
		s.detail = "Calibrate again with the tracker on your head";
		s.color = P.danger;
	}
	else if (!s.tracker && !CalCtx.noHeadTracker)
	{
		s.headline = "Headset tracker not connected";
		s.detail = CalCtx.trackerSerial;
		s.color = P.danger;
	}
	else if (CalCtx.noHeadTracker)
	{
		s.headline = "HMD Driven, one-time calibration";
		s.detail = "no running alignment";
		s.color = P.green;
		s.ok = true;
	}
	else if (!CalCtx.enabled)
	{
		s.headline = "Override disabled";
		s.detail = "HMD tracking system changed?";
		s.color = P.danger;
	}
	else if (CalCtx.followSlamHmd)
	{
		s.headline = "HMD Driven active";
		s.detail = s.tracker->serial;
		s.color = P.green;
		s.ok = true;
	}
	else
	{
		s.headline = "Lighthouse Driven active";
		s.detail = s.tracker->serial;
		s.color = P.green;
		s.ok = true;
	}
	return s;
}

// -----------------------------------------------------------------------------------------

// Content width in design px (minus the 24px padding).
static float AvailDesignWidth()
{
	return std::max(200.0f, (ImGui::GetIO().DisplaySize.x - 2.0f * px(24.0f)) / S());
}

static const float PageWidth = 900.0f;

static float PageInset()
{
	return std::max(0.0f, (AvailDesignWidth() - PageWidth) * 0.5f);
}

static float PageDesignWidth()
{
	return std::min(PageWidth, AvailDesignWidth());
}

UserInterface::WindowAction UserInterface::Render(bool runningInOverlay)
{
	ui::SetContentScale(CalCtx.uiScale);

	ImGuiIO& io = ImGui::GetIO();
	const float W = io.DisplaySize.x;
	const float H = io.DisplaySize.y;

	VRState state;
	CollectDevices(state);
	Status status = BuildStatus(state);
	if (CalCtx.lightSync.active && editView_)
	{
		LoadProfile(CalCtx);
		CalCtx.state = CalibrationState::None;
		editView_ = false;
	}

	ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
	ImGui::SetNextWindowSize(io.DisplaySize);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);

	const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
		ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBringToFrontOnFocus |
		ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings;

	WindowAction action = WindowAction::None;

	if (ImGui::Begin("SpaceSync", nullptr, flags))
	{
		ImDrawList* dl = ImGui::GetWindowDrawList();
		dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), Col(P.card));

		float y = 0.0f;
		if (!runningInOverlay)
		{
			action = RenderTitleBar();
			y = px(TitleBarHeight);
		}

		ImGui::SetCursorPos(ImVec2(0.0f, y));
		RenderTabs();
		y = ImGui::GetCursorPosY();

		const float footerH = px(9.0f) + TextSize(F.regular, 11.5f, "X").y + px(9.0f);
		contentTop_ = y;
		contentHeight_ = H - footerH - y;

		ImGui::SetCursorPos(ImVec2(0.0f, y));
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(24.0f), px(24.0f)));
		if (ImGui::BeginChild("content", ImVec2(W, contentHeight_), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollWithMouse))
		{
			const float current = ImGui::GetScrollY();

			if (scrollTab_ != (int)tab_ || std::abs(current - scrollApplied_) > 0.5f)
			{
				scrollTab_ = (int)tab_;
				scrollTarget_ = current;
			}

			const float maxScroll = ImGui::GetScrollMaxY();
			if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && io.MouseWheel != 0.0f)
				scrollTarget_ -= io.MouseWheel * px(110.0f);
			scrollTarget_ = std::min(maxScroll, std::max(0.0f, scrollTarget_));
			const float blend = 1.0f - std::exp(-io.DeltaTime / 0.055f);
			const float next = current + (scrollTarget_ - current) * blend;
			scrollApplied_ = std::abs(scrollTarget_ - next) < 0.5f ? scrollTarget_ : next;
			ImGui::SetScrollY(scrollApplied_);

			const float inset = px(PageInset());
			if (inset > 0.0f)
				ImGui::Indent(inset);

			switch (tab_)
			{
			case Tab::Calibration:
				if (editView_) RenderEdit(status); else RenderCalibration(status);
				break;
			case Tab::Preview:
				RenderPreview();
				break;
			case Tab::Smoothing:
				RenderSmoothing();
				break;
			case Tab::Lighthouse:
				RenderLighthouse();
				break;
			case Tab::Settings:
				RenderSettings();
				break;
			}

			if (inset > 0.0f)
				ImGui::Unindent(inset);
		}
		ImGui::EndChild();
		ImGui::PopStyleVar();

		ImGui::SetCursorPos(ImVec2(0.0f, H - footerH));
		RenderFooter();

		// outer border
		dl->AddRect(ImVec2(0.5f, 0.5f), ImVec2(W - 0.5f, H - 0.5f), Col(P.borderStrong));

		RenderWizard();
		RenderConfirm();
		RenderClosingOverlay();
	}
	ImGui::End();
	ImGui::PopStyleVar(3);

	if (closing_)
		action = WindowAction::None;
	return action;
}

// -----------------------------------------------------------------------------------------

UserInterface::WindowAction UserInterface::RenderTitleBar()
{
	const float W = ImGui::GetIO().DisplaySize.x;
	const float h = px(TitleBarHeight);
	ImDrawList* dl = ImGui::GetWindowDrawList();

	dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, h), Col(P.titleBar));
	dl->AddRectFilled(ImVec2(0, h - 1.0f), ImVec2(W, h), Col(P.border));

	ImVec2 ts = TextSize(F.semibold, 12.5f, "SpaceSync");
	DrawText(dl, F.semibold, 12.5f, ImVec2(px(14.0f), (h - ts.y) * 0.5f), P.textTitle, "SpaceSync");

	{
		static const char* kLangNames[4] = { "English", "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E", "\xE4\xB8\xAD\xE6\x96\x87", "\xED\x95\x9C\xEA\xB5\xAD\xEC\x96\xB4" };
		float lx = px(14.0f) + ts.x + px(10.0f);
		ImVec2 ds = TextSize(F.regular, 12.0f, "-");
		DrawText(dl, F.regular, 12.0f, ImVec2(lx, (h - ds.y) * 0.5f), P.textFooter, "-");
		lx += ds.x + px(10.0f);
		sLangZoneMinX = lx - px(4.0f);
		for (int i = 0; i < 4; i++)
		{
			ImVec2 ns = TextSize(F.medium, 12.0f, kLangNames[i]);
			char id[16];
			std::snprintf(id, sizeof id, "##lang%d", i);
			ImGui::SetCursorPos(ImVec2(lx - px(3.0f), (h - ns.y) * 0.5f - px(4.0f)));
			ImGui::InvisibleButton(id, ImVec2(ns.x + px(6.0f), ns.y + px(8.0f)));
			bool langHovered = ImGui::IsItemHovered();
			if (langHovered)
				ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
			bool active = (int)loc::Current() == i;
			if (ImGui::IsItemClicked() && !active)
			{
				loc::SetLanguage((loc::Lang)i);
				CalCtx.language = i;
				SaveProfile(CalCtx);
			}
			DrawText(dl, active ? F.semibold : F.medium, 12.0f, ImVec2(lx, (h - ns.y) * 0.5f), active ? P.textStrong : (langHovered ? P.textTitle : P.textFooter), kLangNames[i]);
			lx += ns.x + px(8.0f);
			if (i < 3)
			{
				ImVec2 ss = TextSize(F.regular, 12.0f, "|");
				DrawText(dl, F.regular, 12.0f, ImVec2(lx, (h - ss.y) * 0.5f), P.textFooter, "|");
				lx += ss.x + px(8.0f);
			}
		}
		sLangZoneMaxX = lx;
	}

	WindowAction action = WindowAction::None;
	const float bw = px(TitleBarButtonWidth), bh = px(32.0f);
	float x = W - px(4.0f) - bw * TitleBarButtonCount;
	const float by = (h - bh) * 0.5f;

	struct Btn { const char* id; Icon icon; float size; unsigned hoverBg; unsigned hoverFg; WindowAction action; };
	const Btn buttons[TitleBarButtonCount] = {
		{ "##min", Icon::Minus, 12.0f, P.button, P.textStrong, WindowAction::Minimize },
		{ "##close", Icon::Cross, 10.0f, P.danger, 0xffffff, WindowAction::Close },
	};

	for (const Btn& b : buttons)
	{
		if (overlayInput_)
			break;
		ImGui::SetCursorPos(ImVec2(x, by));
		ImGui::InvisibleButton(b.id, ImVec2(bw, bh));
		bool hovered = ImGui::IsItemHovered();
		if (ImGui::IsItemClicked())
			action = b.action;
		if (hovered)
			dl->AddRectFilled(ImVec2(x, by), ImVec2(x + bw, by + bh), Col(b.hoverBg));
		DrawIcon(dl, b.icon, ImVec2(x + bw * 0.5f, by + bh * 0.5f), b.size, Col(hovered ? b.hoverFg : P.textIcon), 1.3f);
		x += bw;
	}
	return action;
}

void UserInterface::RenderTabs()
{
	const float W = ImGui::GetIO().DisplaySize.x;
	const float y0 = ImGui::GetCursorPosY();
	const float h = TextSize(F.semibold, 13.0f, "X").y + px(22.0f);
	ImDrawList* dl = ImGui::GetWindowDrawList();
	ImVec2 wp = ImGui::GetWindowPos();

	dl->AddRectFilled(ImVec2(wp.x, wp.y + y0 + h - 1.0f), ImVec2(wp.x + W, wp.y + y0 + h), Col(P.border));

	{
		const bool vrRunning = vr::VRSystem() != nullptr;
		const char* badgeText = vrRunning ? "SteamVR Running" : "SteamVR Not Running";
		ImVec2 ts = TextSize(F.medium, 11.5f, badgeText);
		const float dotD = px(7.0f);
		const float padX = px(11.0f), padY = px(6.0f), gap = px(7.0f);
		const float bw = padX * 2.0f + dotD + gap + ts.x;
		const float bh = ts.y + 2.0f * padY;
		float bx = wp.x + W - px(24.0f + PageInset()) - bw;
		float by = wp.y + y0 + (h - 1.0f - bh) * 0.5f;
		unsigned dotCol = vrRunning ? P.green : P.danger;
		dl->AddRectFilled(ImVec2(bx, by), ImVec2(bx + bw, by + bh), Col(P.button), px(4.0f));
		dl->AddRect(ImVec2(bx, by), ImVec2(bx + bw, by + bh), Col(P.borderButton), px(4.0f));
		dl->AddCircleFilled(ImVec2(bx + padX + dotD * 0.5f, by + bh * 0.5f), dotD * 0.5f, Col(dotCol), 16);
		DrawText(dl, F.medium, 11.5f, ImVec2(bx + padX + dotD + gap, by + padY), vrRunning ? P.textStrong : P.textMuted, badgeText);
	}

	ImGui::SetCursorPos(ImVec2(px(24.0f + PageInset()), y0));
	if (TabItem("Calibration", tab_ == Tab::Calibration)) tab_ = Tab::Calibration;
	ImGui::SameLine();
	if (TabItem("Tracking Preview", tab_ == Tab::Preview)) tab_ = Tab::Preview;
	ImGui::SameLine();
	if (TabItem("Smoothing", tab_ == Tab::Smoothing)) tab_ = Tab::Smoothing;
	ImGui::SameLine();
	if (TabItem("Basestations", tab_ == Tab::Lighthouse)) tab_ = Tab::Lighthouse;
	ImGui::SameLine();
	if (TabItem("Settings", tab_ == Tab::Settings)) tab_ = Tab::Settings;

	ImGui::SetCursorPos(ImVec2(0.0f, y0 + h));
	ImGui::Dummy(ImVec2(0.0f, 0.0f));
}

void UserInterface::RenderFooter()
{
	const float W = ImGui::GetIO().DisplaySize.x;
	const float y0 = ImGui::GetCursorPosY();
	ImVec2 wp = ImGui::GetWindowPos();
	const float H = ImGui::GetIO().DisplaySize.y;
	ImDrawList* dl = ImGui::GetWindowDrawList();

	dl->AddRectFilled(ImVec2(wp.x, wp.y + y0), ImVec2(wp.x + W, wp.y + H), Col(P.titleBar));
	dl->AddRectFilled(ImVec2(wp.x, wp.y + y0), ImVec2(wp.x + W, wp.y + y0 + 1.0f), Col(P.border));
	DrawText(dl, F.regular, 11.5f, ImVec2(wp.x + px(24.0f + PageInset()), wp.y + y0 + px(9.0f)), P.textFooter, kCreditLine);
	ImVec2 vs = TextSize(F.medium, 11.5f, kVersionLabel);
	DrawText(dl, F.medium, 11.5f, ImVec2(wp.x + W - px(24.0f + PageInset()) - vs.x, wp.y + y0 + px(9.0f)), P.textMuted, kVersionLabel);
	ImGui::Dummy(ImVec2(W, H - y0));
}

// -----------------------------------------------------------------------------------------

static std::vector<std::string> BreakLines(ImFont* font, float designSize, const char* text, const std::vector<float>& widths)
{
	std::vector<std::string> pieces;
	for (const char* p = text; *p;)
	{
		unsigned int c = 0;
		const int n = std::max(1, ImTextCharFromUtf8(&c, p, nullptr));
		const bool ideograph = c >= 0x2E80 && !(c >= 0xAC00 && c <= 0xD7AF);
		const bool sticks = c == 0x3001 || c == 0x3002 || c == 0x30FC || c == 0xFF0C || c == 0xFF01 || c == 0xFF09 || c == 0x300D;
		const unsigned char lead = pieces.empty() ? 0 : (unsigned char)pieces.back()[0];
		const bool afterBreak = !pieces.empty() && (pieces.back().back() == ' ' || (lead >= 0xE2 && !(lead >= 0xEA && lead <= 0xED)));
		if (pieces.empty() || (!sticks && (ideograph || afterBreak)))
			pieces.emplace_back();
		pieces.back().append(p, n);
		p += n;
	}

	std::vector<std::string> lines(1);
	for (const std::string& piece : pieces)
	{
		const float width = widths[std::min(lines.size(), widths.size()) - 1];
		if (!lines.back().empty() && TextSize(font, designSize, (lines.back() + piece).c_str()).x > width)
			lines.emplace_back();
		lines.back() += piece;
	}
	return lines;
}

void UserInterface::RenderCalibration(const Status& status)
{
	ImDrawList* dl = ImGui::GetWindowDrawList();
	LightSync& light = CalCtx.lightSync;
	const bool calibrated = light.active ? status.ok : CalCtx.validProfile;
	const float W = ImGui::GetIO().DisplaySize.x;
	// 400px circle, shrunk if the content area is smaller.
	const float buttonH = TextSize(F.medium, 13.0f, "X").y + px(18.0f);
	const float maxD = contentHeight_ - 2.0f * px(24.0f) - px(16.0f + 28.0f + 16.0f) - buttonH;
	const float d = std::max(px(260.0f), std::min(px(400.0f), maxD));

	// Big circle
	ImVec2 origin = ImGui::GetCursorScreenPos();
	ImVec2 c(ImGui::GetWindowPos().x + W * 0.5f, origin.y + px(16.0f) + d * 0.5f);

	const bool vrReady = vr::VRSystem() != nullptr;
	ImGui::SetCursorScreenPos(ImVec2(c.x - d * 0.5f, c.y - d * 0.5f));
	ImGui::InvisibleButton("##circle", ImVec2(d, d));
	bool hovered = false;
	if (vrReady && !light.active && ImGui::IsItemHovered())
	{
		ImVec2 m = ImGui::GetIO().MousePos;
		float dx = m.x - c.x, dy = m.y - c.y;
		hovered = dx * dx + dy * dy <= (d * 0.5f) * (d * 0.5f);
		if (hovered)
			ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
	}
	if (hovered && ImGui::IsItemClicked() && CalCtx.state == CalibrationState::None && !wizardOpen_)
	{
		StartCalibration();
		wizardOpen_ = true;
	}

	const float ringWidth = px(3.0f);
	dl->AddCircleFilled(c, d * 0.5f - ringWidth * 0.5f, Col(hovered ? 0x131316 : P.inputBg), 128);
	DrawGradientRing(dl, c, d * 0.5f, ringWidth);

	// Text stack inside the circle
	const float lineH = px(18.0f);  // 12px text with line-height 1.5
	const float stackH = px(28 + 14 + 19 + 6 + 12.5f + 20 + 1 + 16) + 3.0f * lineH + px(12.0f) + 2.0f * lineH;
	ImFont* detailFont = status.detail == CalCtx.trackerSerial ? F.mono : F.regular;
	std::vector<std::string> detail;
	int extraLines = 0;
	for (; extraLines <= 3; extraLines++)
	{
		const float inner = d * 0.5f - px(16.0f);
		const float top = c.y + (stackH + extraLines * lineH) * 0.5f - (extraLines + 1) * lineH;
		std::vector<float> widths;
		for (int i = 0; i <= extraLines; i++)
		{
			const float edge = top + (i + 1) * lineH - c.y;
			widths.push_back(2.0f * std::sqrt(std::max(0.0f, inner * inner - edge * edge)));
		}
		detail = BreakLines(detailFont, 12.0f, loc::tr(status.detail.c_str()), widths);
		if ((int)detail.size() > extraLines + 1)
			continue;
		for (int step = 0; step < 12 && detail.size() > 1; step++)
		{
			for (float& width : widths)
				width *= 0.95f;
			std::vector<std::string> tighter = BreakLines(detailFont, 12.0f, loc::tr(status.detail.c_str()), widths);
			if (tighter.size() > detail.size())
				break;
			detail = tighter;
		}
		break;
	}
	extraLines = std::min(extraLines, 3);
	float y = c.y - (stackH + extraLines * lineH) * 0.5f;

	DrawIcon(dl, calibrated ? Icon::Check : Icon::Ring, ImVec2(c.x, y + px(14.0f)), 26.0f, Col(calibrated ? P.green : P.link), 2.2f);
	y += px(28.0f + 14.0f);
	DrawTextCentered(dl, F.semibold, 19.0f, ImVec2(c.x, y + px(9.5f)), P.textBright,
		light.active ? DescribeLightSync().title : (calibrated ? "Calibrated" : "Calibrate"));
	y += px(19.0f + 6.0f);
	DrawTextCentered(dl, F.regular, 12.5f, ImVec2(c.x, y + px(6.25f)), P.textMuted,
		light.active ? "Aligns by itself" : (!vrReady ? "Start SteamVR to calibrate" : (calibrated ? "Click to calibrate again" : "Click to start")));
	y += px(12.5f + 20.0f);
	dl->AddRectFilled(ImVec2(c.x - px(75.0f), y), ImVec2(c.x + px(75.0f), y + 1.0f), Col(P.border));
	y += 1.0f + px(16.0f);

	DrawTextCentered(dl, F.regular, 12.0f, ImVec2(c.x, y + lineH * 0.5f), P.textMuted, "HMD");
	y += lineH;
	DrawTextCentered(dl, F.mono, 12.0f, ImVec2(c.x, y + lineH * 0.5f), P.text, status.hmd ? status.hmd->serial.c_str() : "not detected");
	y += lineH;
	DrawTextCentered(dl, F.regular, 12.0f, ImVec2(c.x, y + lineH * 0.5f), P.textMuted, status.hmd ? status.hmd->trackingSystem.c_str() : "");
	y += lineH + px(12.0f);

	DrawTextCentered(dl, F.regular, 12.0f, ImVec2(c.x, y + lineH * 0.5f), status.color, status.headline.c_str());
	y += lineH;
	for (const std::string& line : detail)
	{
		DrawTextCentered(dl, detailFont, 12.0f, ImVec2(c.x, y + lineH * 0.5f), status.color, line.c_str());
		y += lineH;
	}

	// Buttons below the circle
	ImGui::SetCursorScreenPos(ImVec2(c.x, c.y + d * 0.5f + px(28.0f)));
	if (light.active)
	{
		const float offW = TextSize(F.medium, 13.0f, "Turn off Light Sync").x + px(36.0f);
		ImGui::SetCursorScreenPos(ImVec2(c.x - offW * 0.5f, ImGui::GetCursorScreenPos().y));
		if (Button("Turn off Light Sync"))
		{
			light.turnOff();
			ApplySoon();
		}
		VSpace(16.0f);
		return;
	}
	ButtonOpts edit;
	edit.enabled = calibrated;
	ButtonOpts remove;
	remove.enabled = calibrated;
	remove.hoverBorder = P.dangerBorder;
	const float pickerW = 310.0f;
	float editW = TextSize(F.medium, 13.0f, "Edit Calibration").x + px(36.0f);
	float removeW = TextSize(F.medium, 13.0f, "Remove Calibration").x + px(36.0f);
	float total = editW + px(8.0f) + px(pickerW) + px(8.0f) + removeW;
	ImGui::SetCursorScreenPos(ImVec2(c.x - total * 0.5f, ImGui::GetCursorScreenPos().y));
	if (Button("Edit Calibration", edit))
	{
		editView_ = true;
		CalCtx.state = CalibrationState::Editing;
	}
	ImGui::SameLine(0.0f, px(8.0f));
	RenderDevicePicker(pickerW);
	ImGui::SameLine(0.0f, px(8.0f));
	if (Button("Remove Calibration", remove))
		confirmRemove_ = true;

	if (calibrated && CalCtx.driverStatus.mountShiftSuspected)
	{
		VSpace(18.0f);
		char warn[192];
		std::snprintf(warn, sizeof warn, loc::tr("The head tracker seems to have moved on the headset. The driver corrected %.1f deg / %.1f cm so far, a fresh calibration is the clean fix."),
			CalCtx.driverStatus.tiltDeg, CalCtx.driverStatus.translationDeviationM * 100.0);
		ImVec2 ws = TextSize(F.regular, 13.0f, warn);
		ImGui::SetCursorScreenPos(ImVec2(c.x - ws.x * 0.5f, ImGui::GetCursorScreenPos().y));
		Text(F.regular, 13.0f, P.yellow, warn);
	}

	VSpace(16.0f);
}

void UserInterface::RenderDevicePicker(float designWidth)
{
	struct Entry
	{
		std::string serial;
		std::string model;
		const char* note = nullptr;
		float glow = 0.0f;
	};

	std::string& picked = CalCtx.PickedDevice();
	const bool vrReady = vr::VRSystem() != nullptr;

	std::vector<Entry> entries(1);
	entries[0].model = "Automatic (move your head)";
	int current = 0;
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
			Entry e;
			buffer[0] = '\0';
			vr::VRSystem()->GetStringTrackedDeviceProperty(id, vr::Prop_SerialNumber_String, buffer, sizeof buffer);
			e.serial = buffer;
			if (e.serial.empty())
				continue;
			buffer[0] = '\0';
			vr::VRSystem()->GetStringTrackedDeviceProperty(id, vr::Prop_ModelNumber_String, buffer, sizeof buffer);
			e.model = buffer;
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
		Entry e;
		e.serial = picked;
		e.model = picked;
		e.note = vrReady ? "not connected" : nullptr;
		current = (int)entries.size();
		entries.push_back(e);
	}

	const float r = px(4.0f);
	const float w = px(designWidth);
	const float textH = TextSize(F.medium, 13.0f, "Ag").y;
	const float frameH = textH + 2.0f * px(9.0f);
	const float rowH = textH + 2.0f * px(9.0f);
	const float listPad = px(4.0f);

	auto drawEntry = [&](ImDrawList* dl, const Entry& e, ImVec2 p, float height, float right, bool bright)
	{
		const float cy = p.y + height * 0.5f;
		float x = p.x + px(12.0f);
		if (!e.serial.empty())
		{
			const ImVec2 dot(x + px(4.0f), cy);
			if (e.glow > 0.0f)
				dl->AddCircleFilled(dot, px(4.0f + 4.0f * e.glow), Col(P.green, 0.35f * e.glow), 20);
			dl->AddCircleFilled(dot, px(3.5f), Col(P.checkBorder), 16);
			if (e.glow > 0.0f)
				dl->AddCircleFilled(dot, px(3.5f), Col(P.green, e.glow), 16);
			x += px(18.0f);
		}
		const char* side = e.note ? e.note : (e.serial != e.model ? e.serial.c_str() : "");
		ImFont* sideFont = e.note ? F.regular : F.mono;
		const ImVec2 ss = TextSize(sideFont, 11.5f, side);
		DrawText(dl, sideFont, 11.5f, ImVec2(right - ss.x, cy - ss.y * 0.5f), e.note ? P.yellow : (e.glow > 0.3f ? P.textStrong : P.textDim), side);
		dl->PushClipRect(ImVec2(x, p.y), ImVec2(right - ss.x - px(8.0f), p.y + height), true);
		DrawText(dl, F.medium, 13.0f, ImVec2(x, cy - textH * 0.5f), bright || e.glow > 0.3f ? P.textBright : P.text, e.model.c_str());
		dl->PopClipRect();
	};

	ImGui::PushID("device_picker");
	const bool wasOpen = ImGui::IsPopupOpen("##list");
	const ImVec2 f0 = ImGui::GetCursorScreenPos();
	const ImVec2 f1(f0.x + w, f0.y + frameH);
	ImGui::InvisibleButton("##frame", ImVec2(w, frameH));
	const bool hovered = vrReady && HoverHand();
	if (vrReady && ImGui::IsItemClicked() && !wasOpen)
		ImGui::OpenPopup("##list");
	const bool active = hovered || wasOpen;
	ImDrawList* dl = ImGui::GetWindowDrawList();
	dl->AddRectFilled(f0, f1, Col(active ? P.buttonHover : P.button), r);
	dl->AddRect(f0, f1, Col(vrReady ? P.borderButton : P.borderStrong), r);
	drawEntry(dl, entries[current], f0, frameH, f1.x - px(30.0f), active);
	{
		const ImVec2 c(f1.x - px(16.0f), f0.y + frameH * 0.5f);
		const float s = px(4.0f), dir = wasOpen ? 1.0f : -1.0f;
		const ImU32 col = Col(active ? P.textBright : (vrReady ? P.textButton : P.textDisabled));
		dl->AddLine(ImVec2(c.x - s, c.y - dir * s * 0.5f), ImVec2(c.x, c.y + dir * s * 0.5f), col, px(1.5f));
		dl->AddLine(ImVec2(c.x, c.y + dir * s * 0.5f), ImVec2(c.x + s, c.y - dir * s * 0.5f), col, px(1.5f));
	}

	const int count = (int)entries.size();
	const int visible = std::min(count, 9);
	const float hintH = TextSize(F.regular, 11.5f, "Ag").y + px(14.0f);
	const float listH = hintH + rowH * visible + 2.0f * listPad;
	ImGui::SetNextWindowPos(ImVec2(f0.x, f0.y - px(4.0f) - listH));
	ImGui::SetNextWindowSize(ImVec2(w, listH));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, r);
	ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1.0f);
	ImGui::PushStyleColor(ImGuiCol_PopupBg, ColV(P.button));
	ImGui::PushStyleColor(ImGuiCol_Border, ColV(P.borderButton));
	if (ImGui::BeginPopup("##list", ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
	{
		ImDrawList* pl = ImGui::GetWindowDrawList();
		const ImVec2 w0 = ImGui::GetWindowPos();
		DrawText(pl, F.regular, 11.5f, ImVec2(w0.x + px(12.0f), w0.y + px(8.0f)), P.textMuted, "Shake a device to light it up");
		pl->AddRectFilled(ImVec2(w0.x + 1.0f, w0.y + hintH - 1.0f), ImVec2(w0.x + w - 1.0f, w0.y + hintH), Col(P.borderButton));

		ImGui::SetCursorScreenPos(ImVec2(w0.x, w0.y + hintH + listPad));
		if (ImGui::BeginChild("##rows", ImVec2(w, rowH * visible)))
		{
			ImDrawList* rl = ImGui::GetWindowDrawList();
			const float rowW = ImGui::GetContentRegionAvail().x;
			for (int i = 0; i < count; i++)
			{
				const Entry& e = entries[i];
				const ImVec2 r0 = ImGui::GetCursorScreenPos();
				ImGui::PushID(e.serial.c_str());
				ImGui::InvisibleButton("##item", ImVec2(rowW, rowH));
				ImGui::PopID();
				const bool rowHovered = HoverHand();
				const ImVec2 a(r0.x + listPad, r0.y + px(1.0f)), b(r0.x + rowW - listPad, r0.y + rowH - px(1.0f));
				if (rowHovered)
					rl->AddRectFilled(a, b, Col(P.stepHover), r);
				if (e.glow > 0.0f)
				{
					rl->AddRectFilled(a, b, Col(P.green, 0.30f * e.glow), r);
					rl->AddRect(a, b, Col(P.green, e.glow), r, 0, px(1.2f));
				}
				drawEntry(rl, e, r0, rowH, r0.x + rowW - px(30.0f), rowHovered || i == current);
				if (i == current)
					DrawIcon(rl, Icon::Check, ImVec2(r0.x + rowW - px(16.0f), r0.y + rowH * 0.5f), 11.0f, Col(P.textBright), 1.6f);
				if (ImGui::IsItemClicked())
				{
					if (i != current)
					{
						picked = e.serial;
						SaveProfile(CalCtx);
					}
					ImGui::CloseCurrentPopup();
				}
			}
		}
		ImGui::EndChild();
		ImGui::EndPopup();
	}
	ImGui::PopStyleColor(2);
	ImGui::PopStyleVar(4);
	ImGui::PopID();

	ImGui::SetCursorScreenPos(f0);
	ImGui::Dummy(ImVec2(w, frameH));
}

void UserInterface::RenderEdit(const Status& status)
{
	// Header lines
	{
		std::vector<Segment> line1 = {
			{ F.regular, 13.0f, P.textMuted, "HMD: " },
			{ F.mono, 12.5f, P.text, status.hmd ? status.hmd->serial : std::string("not detected") },
			{ F.regular, 13.0f, P.textMuted, status.hmd ? " (" + status.hmd->trackingSystem + ")" : std::string() },
		};
		InlineText(line1);
		VSpace(5.0f);
		std::vector<Segment> line2 = {
			{ F.regular, 13.0f, status.color, std::string(loc::tr(status.headline.c_str())) + (status.detail.empty() ? "" : loc::tr(" via ")) },
			{ F.mono, 12.5f, status.color, status.detail },
		};
		InlineText(line2);
		VSpace(22.0f);
	}

	const float maxW = std::min(760.0f, PageDesignWidth());
	const float x0 = ImGui::GetCursorPosX();

	// Back link + step size pills
	{
		float y0 = ImGui::GetCursorPosY();
		if (Link("Back"))
		{
			LoadProfile(CalCtx);
			CalCtx.state = CalibrationState::None;
			editView_ = false;
			return;
		}
		float rowH = ImGui::GetItemRectSize().y;

		const char* labels[3] = { "0.01", "0.1", "1.0" };
		const double steps[3] = { 0.01, 0.1, 1.0 };
		float pillW[3], totalW = 0.0f;
		for (int i = 0; i < 3; i++)
		{
			pillW[i] = TextSize(F.mono, 12.0f, labels[i]).x + px(20.0f);
			totalW += pillW[i] + (i ? px(6.0f) : 0.0f);
		}
		float x = x0 + px(maxW) - totalW;
		float pillH = TextSize(F.mono, 12.0f, "0").y + px(10.0f);
		for (int i = 0; i < 3; i++)
		{
			ImGui::SetCursorPos(ImVec2(x, y0 + (rowH - pillH) * 0.5f));
			if (Pill(labels[i], editStep_ == steps[i]))
				editStep_ = steps[i];
			x += pillW[i] + px(6.0f);
		}
		ImGui::SetCursorPos(ImVec2(x0, y0 + std::max(rowH, pillH)));
		VSpace(18.0f);
	}

	struct Field { const char* label; double* value; double stepMul; bool worksInHmdDriven; };
	Field rows[3][3] = {
		{ { "Yaw", &CalCtx.calibratedRotation(1), 1.0, false }, { "Pitch", &CalCtx.calibratedRotation(2), 1.0, true }, { "Roll", &CalCtx.calibratedRotation(0), 1.0, true } },
		{ { "X", &CalCtx.calibratedTranslation(0), 1.0, false }, { "Y", &CalCtx.calibratedTranslation(1), 1.0, false }, { "Z", &CalCtx.calibratedTranslation(2), 1.0, false } },
		{ { "Scale", &CalCtx.calibratedScale, 0.01, false }, { "HMD Scale", &CalCtx.hmdScale, 0.01, true }, { nullptr, nullptr, 0.0, false } },
	};

	const bool runtimeAlignment = CalCtx.followSlamHmd && !CalCtx.noHeadTracker;
	if (runtimeAlignment)
	{
		TextWrapped(F.regular, 12.0f, P.textDim, maxW,
			"Greyed out fields do nothing in HMD Driven mode: the runtime alignment measures yaw and position against your head every frame and undoes those edits within a few seconds. Switch to Lighthouse Driven to use them.");
		VSpace(14.0f);
	}

	const Eigen::Vector3d rotationBefore = CalCtx.calibratedRotation;
	const float colW = (maxW - 2.0f * 14.0f) / 3.0f;
	for (int r = 0; r < 3; r++)
	{
		float yRow = ImGui::GetCursorPosY();
		float labelH = TextSize(F.regular, 12.5f, "X").y;
		for (int col = 0; col < 3; col++)
		{
			const Field& f = rows[r][col];
			if (!f.label)
				continue;
			const bool live = f.worksInHmdDriven || !runtimeAlignment;
			float x = x0 + col * px(colW + 14.0f);
			ImGui::SetCursorPos(ImVec2(x, yRow));
			Text(F.regular, 12.5f, live ? P.textMuted : P.textDisabled, f.label);
			ImGui::SetCursorPos(ImVec2(x, yRow + labelH + px(6.0f)));
			char id[32];
			std::snprintf(id, sizeof id, "##field%d%d", r, col);
			Stepper(id, f.value, editStep_ * f.stepMul, 8, colW, live);
		}
		ImGui::SetCursorPos(ImVec2(x0, yRow + labelH + px(6.0f + 34.0f)));
		ImGui::Dummy(ImVec2(0.0f, 0.0f));
		if (r < 2)
			VSpace(18.0f);
	}
	if (CalCtx.calibratedRotation != rotationBefore)
		KeepCalibrationSpotAfterRotationEdit(rotationBefore);

	VSpace(20.0f);
	ButtonOpts save;
	save.kind = ButtonKind::Primary;
	save.width = maxW;
	save.padY = 10.0f;
	ImGui::SetCursorPosX(x0);
	if (Button("Save Profile", save))
	{
		SaveProfile(CalCtx);
		CalCtx.state = CalibrationState::None;
		editView_ = false;
	}
	VSpace(8.0f);
}

// -----------------------------------------------------------------------------------------

namespace
{
	// label | track | value, optional hint below
	bool SliderRow(const char* label, const char* hint, double* value, double minV, double maxV, const char* fmt, float totalW, float labelW, float valueW)
	{
		const float x0 = ImGui::GetCursorPosX();
		const float y0 = ImGui::GetCursorPosY();
		const float rowH = px(20.0f) + 2.0f * px(7.0f);
		const float sliderW = totalW - labelW - 16.0f - 16.0f - valueW;

		float th = TextSize(F.regular, 13.0f, label).y;
		ImGui::SetCursorPos(ImVec2(x0, y0 + (rowH - th) * 0.5f));
		Text(F.regular, 13.0f, P.text, label);

		ImGui::SetCursorPos(ImVec2(x0 + px(labelW + 16.0f), y0 + px(7.0f)));
		char id[64];
		std::snprintf(id, sizeof id, "##slider_%s_%p", label, (void*)value);
		bool changed = Slider(id, value, minV, maxV, sliderW);

		char buf[48];
		std::snprintf(buf, sizeof buf, fmt, *value);
		ImVec2 vs = TextSize(F.mono, 12.5f, buf);
		ImDrawList* dl = ImGui::GetWindowDrawList();
		ImVec2 wp = ImGui::GetWindowPos();
		float sx = ImGui::GetScrollX(), sy = ImGui::GetScrollY();
		DrawText(dl, F.mono, 12.5f, ImVec2(wp.x - sx + x0 + px(totalW) - vs.x, wp.y - sy + y0 + (rowH - vs.y) * 0.5f), P.textStrong, buf);

		ImGui::SetCursorPos(ImVec2(x0, y0 + rowH));
		ImGui::Dummy(ImVec2(0.0f, 0.0f));
		if (hint && *hint)
		{
			ImGui::SetCursorPosX(x0 + px(labelW + 16.0f));
			Hint(hint, totalW - labelW - 16.0f);
			VSpace(6.0f);
		}
		return changed;
	}

	void ParamSliders(protocol::OneEuroParams& p, bool& changed, float totalW)
	{
		changed |= SliderRow("minCutoff", "How steady things look when you are not moving. Lower = calmer image, higher = more responsive (drag right if things feel laggy or floaty).", &p.minCutoff, 0.1, 10.0, "%.3f Hz", totalW, 90.0f, 76.0f);
		changed |= SliderRow("beta", "How quickly the smoothing keeps up when you move fast. Drag right if fast movements feel delayed; drag left if they look shaky.", &p.beta, 0.0, 2.0, "%.3f", totalW, 90.0f, 76.0f);
		changed |= SliderRow("dCutoff", "Fine-tunes how the smoothing reacts as your movement speed changes. Most people can leave this alone.", &p.dCutoff, 0.1, 4.0, "%.3f Hz", totalW, 90.0f, 76.0f);
	}
}

void UserInterface::RenderPreview()
{
	ImVec2 avail = ImGui::GetContentRegionAvail();
	float h = std::max(px(220.0f), avail.y);
	preview_.Render(ImVec2(avail.x, h));
}

static ImTextureData* LoadImageTexture(const char* file)
{
	const char* base = SDL_GetBasePath();
	std::string path = std::string(base ? base : "") + "images/" + file;
	SDL_Surface* loaded = SDL_LoadPNG(path.c_str());
	if (!loaded)
		return nullptr;
	SDL_Surface* rgba = SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_RGBA32);
	SDL_DestroySurface(loaded);
	if (!rgba)
		return nullptr;

	const int target = 160;
	while (rgba->h / 2 >= target)
	{
		SDL_Surface* half = SDL_ScaleSurface(rgba, rgba->w / 2, rgba->h / 2, SDL_SCALEMODE_LINEAR);
		SDL_DestroySurface(rgba);
		if (!half)
			return nullptr;
		rgba = half;
	}
	if (rgba->h != target)
	{
		int w = (int)std::lround((double)rgba->w * target / rgba->h);
		SDL_Surface* sized = SDL_ScaleSurface(rgba, w, target, SDL_SCALEMODE_LINEAR);
		SDL_DestroySurface(rgba);
		if (!sized)
			return nullptr;
		rgba = sized;
	}

	ImTextureData* tex = IM_NEW(ImTextureData)();
	tex->Create(ImTextureFormat_RGBA32, rgba->w, rgba->h);
	for (int y = 0; y < rgba->h; y++)
		std::memcpy(tex->GetPixelsAt(0, y), (const unsigned char*)rgba->pixels + (size_t)y * rgba->pitch, (size_t)rgba->w * 4);
	SDL_DestroySurface(rgba);
	ImGui::RegisterUserTexture(tex);
	return tex;
}

struct StationImages
{
	ImTextureData* body = nullptr;
	ImTextureData* on = nullptr;
	ImTextureData* standby = nullptr;
};

static const StationImages& GetStationImages()
{
	static bool loaded = false;
	static StationImages images;
	if (!loaded)
	{
		loaded = true;
		images.body = LoadImageTexture("Basestation 2.0.png");
		images.on = LoadImageTexture("Basestation 2.0 On Layer.png");
		images.standby = LoadImageTexture("Basestation 2.0 Standby Layer.png");
	}
	return images;
}

void UserInterface::RenderLighthouse()
{
	const float maxW = std::min(820.0f, PageDesignWidth());

	TextWrapped(F.regular, 13.0f, P.textMuted, maxW,
		"Turn your basestations on, into standby, or to sleep without a Lighthouse headset. "
		"Works with V2 basestations over Bluetooth LE.");
	VSpace(18.0f);

	if (CheckboxRow("Basestation Management",
		"SpaceSync connects to your basestations over Bluetooth LE to show and switch their power state. Turn this off if another tool (for example Oyasumi) already controls your basestations, or if the Bluetooth scanning interferes with other BLE devices such as a heart rate monitor used by HRtoOSC.",
		&CalCtx.basestationManagement, maxW))
	{
		lighthouse::SetManaged(CalCtx.basestationManagement);
		if (!CalCtx.basestationManagement)
			lighthouse::SetAutoWake(false);
		SaveProfile(CalCtx);
	}

	if (!CalCtx.basestationManagement)
	{
		VSpace(12.0f);
		TextWrapped(F.regular, 12.5f, P.textDim, maxW, "Basestation management is off. SpaceSync does not scan for or connect to any Bluetooth LE devices, so it will not conflict with tools like Oyasumi or HRtoOSC.");
		return;
	}

	lighthouse::EnsureScanning();
	if (!lighthouse::Available())
	{
		VSpace(12.0f);
		Text(F.regular, 13.0f, P.yellow, "Bluetooth LE is not available on this PC.");
		VSpace(8.0f);
		TextWrapped(F.regular, 12.5f, P.textDim, maxW, "A Bluetooth 4.0+ adapter is required to control basestations.");
		return;
	}

	if (CheckboxRow("Dynamic Power",
		"When enabled, SpaceSync wakes up all basestations as soon as it runs. When SpaceSync gets closed, it puts all basestations into standby or sleep (see Dynamic Power Mode).",
		&CalCtx.dynamicBasestationPower, maxW))
	{
		lighthouse::SetAutoWake(CalCtx.dynamicBasestationPower);
		if (CalCtx.dynamicBasestationPower)
			lighthouse::RequestPowerAll(lighthouse::Power::Awake);
		SaveProfile(CalCtx);
	}
	if (CalCtx.dynamicBasestationPower)
	{
		static const char* const powerModes[] = { "Standby", "Sleep" };
		if (DropdownRow("Dynamic Power Mode",
			"What the basestations do when SpaceSync closes. Standby wakes up faster, sleep uses less power.",
			&CalCtx.dynamicPowerMode, powerModes, 2, maxW))
			SaveProfile(CalCtx);
	}
	VSpace(18.0f);

	auto stations = lighthouse::Stations();

	SectionHeader("Basestations", maxW);
	VSpace(10.0f);

	if (stations.empty())
	{
		Text(F.regular, 12.5f, P.textDim, "Scanning for basestations...");
		VSpace(8.0f);
		TextWrapped(F.regular, 12.5f, P.textDim, maxW, "Make sure the stations have power and are within Bluetooth range.");
		return;
	}

	char buf[64];
	const StationImages& images = GetStationImages();
	ImTextureData* image = images.body;
	for (const auto& s : stations)
	{
		ImGui::PushID((void*)(uintptr_t)s.address);

		const ImVec2 rowStart = ImGui::GetCursorPos();
		const float imageH = px(62.0f);
		if (image)
		{
			const float imageW = imageH * (float)image->Width / (float)image->Height;
			ImGui::Image(image->GetTexRef(), ImVec2(imageW, imageH));
			ImTextureData* led = s.state == lighthouse::Power::Awake ? images.on : (s.state == lighthouse::Power::Standby ? images.standby : nullptr);
			if (led)
				ImGui::GetWindowDrawList()->AddImage(led->GetTexRef(), ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
			ImGui::SetCursorPos(ImVec2(rowStart.x + imageW + px(18.0f), rowStart.y));
		}
		ImGui::BeginGroup();

		Text(F.semibold, 13.5f, P.textStrong, s.name.c_str());
		ImGui::SameLine(0.0f, px(14.0f));
		const char* stateText = "Unknown";
		unsigned stateColor = P.textDim;
		switch (s.state)
		{
		case lighthouse::Power::Awake: stateText = "Awake"; stateColor = P.green; break;
		case lighthouse::Power::Standby: stateText = "Standby"; stateColor = P.yellow; break;
		case lighthouse::Power::Sleep: stateText = "Sleeping"; stateColor = P.textMuted; break;
		default: break;
		}
		Text(F.medium, 12.0f, stateColor, stateText);
		ImGui::SameLine(0.0f, px(14.0f));
		std::snprintf(buf, sizeof buf, "%d dBm", s.rssi);
		Text(F.regular, 11.5f, P.textFooter, buf);
		VSpace(10.0f);

		ButtonOpts small;
		small.fontSize = 12.5f;
		small.padX = 16.0f;
		small.padY = 7.0f;
		small.enabled = !s.busy;

		ButtonOpts primary = small;
		primary.kind = ButtonKind::Primary;

		if (Button("Wake", small))
			lighthouse::RequestPower(s.address, lighthouse::Power::Awake);
		ImGui::SameLine(0.0f, px(10.0f));
		if (Button("Standby", small))
			lighthouse::RequestPower(s.address, lighthouse::Power::Standby);
		ImGui::SameLine(0.0f, px(10.0f));
		if (Button("Sleep", small))
			lighthouse::RequestPower(s.address, lighthouse::Power::Sleep);
		ImGui::SameLine(0.0f, px(18.0f));
		if (Button("Refresh", primary))
			lighthouse::RequestRefresh(s.address);
		if (s.busy)
		{
			ImGui::SameLine(0.0f, px(12.0f));
			Text(F.regular, 12.0f, P.textDim, "working...");
		}
		if (!s.error.empty())
		{
			VSpace(6.0f);
			Text(F.regular, 12.0f, P.danger, s.error.c_str());
		}

		ImGui::EndGroup();
		if (image)
		{
			float missing = rowStart.y + imageH - ImGui::GetCursorPosY();
			if (missing > 0.0f)
				ImGui::Dummy(ImVec2(0.0f, missing));
		}

		ImGui::PopID();

		VSpace(16.0f);
		HLine(maxW);
		VSpace(16.0f);
	}

	SectionHeader("All Basestations", maxW);
	VSpace(10.0f);
	{
		if (Button("Wake all"))
			lighthouse::RequestPowerAll(lighthouse::Power::Awake);
		ImGui::SameLine(0.0f, px(10.0f));
		if (Button("Standby all"))
			lighthouse::RequestPowerAll(lighthouse::Power::Standby);
		ImGui::SameLine(0.0f, px(10.0f));
		if (Button("Sleep all"))
			lighthouse::RequestPowerAll(lighthouse::Power::Sleep);
	}
	VSpace(10.0f);
	TextWrapped(F.regular, 12.0f, P.textDim, maxW,
		"Sleeping or standby stations stop tracking immediately. Standby wakes up faster than sleep; older station firmware only supports sleep.");
}

void UserInterface::RenderClosingOverlay()
{
	if (!closing_)
		return;

	const float W = ImGui::GetIO().DisplaySize.x;
	const float H = ImGui::GetIO().DisplaySize.y;
	ImDrawList* dl = ImGui::GetForegroundDrawList();

	dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), Col(P.overlay, 0.97f));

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

	const float cx = W * 0.5f;
	const float cy = H * 0.5f;
	const float r = px(16.0f);
	const float spinnerY = cy - px(36.0f);
	float a0 = (float)(ImGui::GetTime() * 5.0);
	const int segments = 24;
	dl->PathClear();
	for (int i = 0; i <= segments; i++)
	{
		float a = a0 + (float)i / segments * 4.7f;
		dl->PathLineTo(ImVec2(cx + std::cos(a) * r, spinnerY + std::sin(a) * r));
	}
	dl->PathStroke(Col(P.link), 0, px(3.0f));

	DrawTextCentered(dl, F.semibold, 15.0f, ImVec2(cx, cy + px(6.0f)), P.textBright, line);
	DrawTextCentered(dl, F.regular, 12.0f, ImVec2(cx, cy + px(30.0f)), P.textMuted,
		sleep ? "The window closes when all basestations are asleep." : "The window closes when all basestations are in standby.");
}

void UserInterface::RenderSmoothing()
{
	const float maxW = std::min(820.0f, PageDesignWidth());
	bool changed = false;

	Text(F.regular, 13.0f, P.green, "NOTE: Changes here take effect instantly, no need to re-calibrate.");
	VSpace(18.0f);

	SectionHeader("Lighthouse Trackers & Controllers", maxW);
	VSpace(10.0f);
	TextWrapped(F.regular, 12.5f, P.textMuted, maxW,
		"Smooths all lighthouse devices (Vive/Tundra trackers, Index controllers) so they show less jittery movement, "
		"for example for dancing or full body recordings. Recommended: 25% - smooth movement while keeping latency minimal. "
		"The higher the percentage, the more latency you get on fast movement. 0% turns it off.");
	VSpace(12.0f);
	changed |= SliderRow("Smoothing", "", &CalCtx.lighthouseSmoothing, 0.0, 100.0, "%.0f %%", maxW, 90.0f, 76.0f);
	VSpace(24.0f);

	SectionHeader("Latency Compensation", maxW);
	VSpace(10.0f);
	TextWrapped(F.regular, 12.5f, P.textMuted, maxW,
		"Lighthouse devices reach the headset about 40-60 ms late. SpaceSync predicts where they are right now and learns your movement while you play. "
		"100% removes the delay, 0% turns the prediction off. Lower it if devices overshoot when you stop quickly.");
	VSpace(12.0f);
	changed |= SliderRow("Strength", "", &CalCtx.latencyCompensation, 0.0, 100.0, "%.0f %%", maxW, 90.0f, 76.0f);
	if (CalCtx.lightSync.active)
	{
		if (!CalCtx.calibrationLatencyValid)
		{
			VSpace(8.0f);
			TextWrapped(F.regular, 12.5f, P.textDim, maxW, "With Light Sync the headset cameras measure the delay while you play. The prediction starts on its own once that is done.");
		}
	}
	else if (CalCtx.noHeadTracker && CalCtx.validProfile && !CalCtx.calibrationLatencyValid)
	{
		VSpace(8.0f);
		TextWrapped(F.regular, 12.5f, P.textDim, maxW, "Not active yet without a head tracker. Calibrate once so SpaceSync can measure the delay.");
	}
	VSpace(24.0f);

	SectionHeader("Headset Tracker", maxW);
	VSpace(10.0f);
	changed |= CheckboxRow("Smooth headset tracker",
		"Steadies what you see through the headset to reduce shaking (HMD Driven mode only). Adds a tiny bit of delay - if the view feels laggy when you move quickly, adjust the sliders below.",
		&CalCtx.headFilterEnabled, maxW);
	VSpace(10.0f);
	ParamSliders(CalCtx.headFilterParams, changed, maxW);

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
}

void UserInterface::RenderLightSync(float designWidth)
{
	LightSync& light = CalCtx.lightSync;
	const auto& st = light.status;
	const LightText text = DescribeLightSync();
	const bool pairing = light.known && st.link == LightSync::Pairing && st.code[0];
	const bool looking = light.connected() && st.state == LightSync::LookingForStations;
	const bool choose = light.known && st.found > 1 && (st.link == LightSync::Searching || looking);

	std::vector<const char*> buttons;
	const bool canTurnOff = light.active || !light.paired;
	if (canTurnOff)
		buttons.push_back(light.active ? "Turn off" : "Cancel");
	if (light.paired)
		buttons.push_back("Forget headset");

	VSpace(12.0f);
	const float left = ImGui::GetCursorPosX();
	const int clicked = StatusCard(designWidth, { text.headline, text.detail.c_str(), text.color }, buttons, true, [&](float x, float y, float h)
	{
		if (!pairing)
			return;
		char code[16];
		std::snprintf(code, sizeof code, "%.3s %.3s", st.code, st.code + 3);
		const ImVec2 size = TextSize(F.monoMedium, 22.0f, code);
		DrawText(ImGui::GetWindowDrawList(), F.monoMedium, 22.0f, ImVec2(x - px(12.0f) - size.x, y + (h - size.y) * 0.5f), P.textBright, code);
	});

	if (choose)
	{
		VSpace(8.0f);
		ImGui::SetCursorPosX(left);
		bool first = true;
		for (uint32_t i = 0; i < st.found && i < protocol::MaxLightSyncHeadsets; i++)
		{
			const auto& found = st.headsets[i];
			if (looking && !std::strcmp(found.address, st.address))
				continue;
			char label[96];
			std::snprintf(label, sizeof label, loc::tr(looking ? "Use %s (%s) instead" : "%s (%s)"), found.name, found.address);
			if (!first)
				ImGui::SameLine(0.0f, px(8.0f));
			first = false;
			if (Button(label, SmallButton()))
			{
				light.address = found.address;
				light.command = protocol::LightSyncConnect;
				ApplySoon();
			}
		}
	}

	if (clicked < 0)
		return;
	if (canTurnOff && clicked == 0)
		light.turnOff();
	else
		light.forget();
	ApplySoon();
}

void UserInterface::RenderHeadsetSetup(float designWidth)
{
	const LightSync& light = CalCtx.lightSync;
	if (light.known && light.status.local)
		return;
	const bool connected = light.connected();
	const bool outdated = light.known && light.status.link == LightSync::VersionMismatch;
	setup::Look(connected ? 60 : 5);
	const setup::Status now = setup::Now();
	const bool idle = now.doing == setup::Doing::Nothing;

	for (const setup::Headset& headset : now.headsets)
	{
		const bool current = headset.app == setup::App::Current;
		if (connected && current)
			continue;
		VSpace(8.0f);
		ImGui::PushID(headset.id.c_str());
		const char* button = current ? "Open app" : headset.app == setup::App::Missing ? "Install" : "Update";
		if (StatusCard(designWidth, DescribeApp(now, headset), { button }, idle) == 0)
			current ? setup::Open(headset.serial) : setup::Install(headset.serial);
		ImGui::PopID();
	}

	const bool pairable = !connected && !now.pairingAddress.empty();
	if (!connected && !pairable && now.headsets.empty() && (!light.paired || outdated))
	{
		VSpace(8.0f);
		std::vector<const char*> buttons;
		if (now.found == setup::Found::NoAdb)
			buttons.push_back("Find headset");
		if (StatusCard(designWidth, DescribeSearch(now), buttons, idle) == 0)
			setup::LoadAdb();
		if (now.found == setup::Found::Nothing)
		{
			VSpace(6.0f);
			TextWrapped(F.regular, 12.0f, P.textDim, designWidth, "No cable? Open Wireless debugging in the developer settings of the headset and tap Pair device with pairing code.");
		}
	}

	if (pairable)
	{
		VSpace(8.0f);
		const bool pairing = now.doing == setup::Doing::Pairing;
		const bool whole = std::strspn(pairingCode_, "0123456789") == 6;
		const int clicked = StatusCard(designWidth, { "Pair over Wi-Fi", pairing ? "Pairing" : "Type in the code that the headset shows", P.yellow }, { "Pair" }, idle && whole, [&](float x, float y, float h)
		{
			PushFont(F.monoMedium, 14.0f);
			ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(px(12.0f), px(6.0f)));
			ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, px(4.0f));
			ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
			ImGui::PushStyleColor(ImGuiCol_FrameBg, Col(P.button));
			ImGui::PushStyleColor(ImGuiCol_Border, Col(P.borderButton));
			ImGui::SetCursorScreenPos(ImVec2(x - px(88.0f), y + (h - ImGui::GetFrameHeight()) * 0.5f));
			ImGui::SetNextItemWidth(px(88.0f));
			ImGui::InputTextWithHint("##pairingCode", "000000", pairingCode_, sizeof pairingCode_, ImGuiInputTextFlags_CharsDecimal);
			ImGui::PopStyleColor(2);
			ImGui::PopStyleVar(3);
			PopFont();
		});
		if (clicked == 0)
		{
			setup::Pair(now.pairingAddress, pairingCode_);
			pairingCode_[0] = 0;
		}
	}

	if (now.problem != setup::Problem::None)
	{
		VSpace(8.0f);
		StatusCard(designWidth, DescribeProblem(now), {});
	}
}

void UserInterface::RenderSettings()
{
	Text(F.regular, 13.0f, P.yellow, "NOTE: Most settings below require re-calibration to be applied");
	VSpace(16.0f);

	const float fullW = PageDesignWidth();
	const float colW = (fullW - 40.0f) * 0.5f;
	const float cardW = (fullW - 12.0f) * 0.5f;
	LightSync& light = CalCtx.lightSync;

	SectionHeader("Tracking Method", fullW);
	VSpace(12.0f);

	{
		ImDrawList* dl = ImGui::GetWindowDrawList();

		const float padX = 16.0f, padY = 15.0f, dotD = 15.0f, gap = 10.0f;

		auto cardHeight = [&](float cardW, const char* label, const char* hint, const char* req) -> float
		{
			const float innerW = cardW - padX * 2.0f;
			const float headH = std::max(TextSize(F.semibold, 13.5f, label).y, px(dotD));
			return px(padY) + headH + px(9.0f)
				+ TextSize(F.regular, 12.0f, hint, innerW).y + px(7.0f)
				+ TextSize(F.regular, 12.0f, req, innerW).y + px(padY);
		};

		auto methodCard = [&](float cardW, float h, const char* label, const char* tag, unsigned tagColor,
			const char* hint, const char* req, bool active, bool enabled = true) -> bool
		{
			const float innerW = cardW - padX * 2.0f;
			if (!enabled)
			{
				tag = "Using Light Sync";
				tagColor = P.textMuted;
			}

			ImVec2 labelSize = TextSize(F.semibold, 13.5f, label);
			ImVec2 tagSize = TextSize(F.semibold, 11.0f, tag);
			ImVec2 hintSize = TextSize(F.regular, 12.0f, hint, innerW);

			const float headH = std::max(labelSize.y, px(dotD));

			ImVec2 p = ImGui::GetCursorScreenPos();
			ImGui::PushID(label);
			ImGui::InvisibleButton("##method", ImVec2(px(cardW), h));
			ImGui::PopID();
			if (enabled)
				HoverHand();
			const bool clicked = enabled && ImGui::IsItemClicked();

			ImVec2 p1(p.x + px(cardW), p.y + h);
			dl->AddRectFilled(p, p1, Col(active ? P.cardActive : P.inputBg), px(5.0f));
			dl->AddRect(p, p1, Col(active ? P.accent : P.borderStrong), px(5.0f), 0, px(1.0f));

			float cy = p.y + px(padY) + headH * 0.5f;
			ImVec2 c(p.x + px(padX) + px(dotD) * 0.5f, cy);
			dl->AddCircleFilled(c, px(dotD) * 0.5f, Col(active ? P.accent : P.inputBg));
			dl->AddCircle(c, px(dotD) * 0.5f, Col(active ? P.accent : P.checkBorder), 0, px(1.0f));
			if (active)
				dl->AddCircleFilled(c, px(dotD) * 0.5f - px(3.0f), Col(P.cardActive));

			float tx = p.x + px(padX + dotD + gap);
			DrawText(dl, F.semibold, 13.5f, ImVec2(tx, cy - labelSize.y * 0.5f), enabled ? P.textStrong : P.textDisabled, label);

			float bx = tx + labelSize.x + px(gap);
			ImVec2 b0(bx, cy - tagSize.y * 0.5f - px(2.0f));
			ImVec2 b1(bx + tagSize.x + px(14.0f), cy + tagSize.y * 0.5f + px(2.0f));
			dl->AddRectFilled(b0, b1, Col(tagColor, 0.12f), px(3.0f));
			DrawText(dl, F.semibold, 11.0f, ImVec2(bx + px(7.0f), b0.y + px(2.0f)), tagColor, tag);

			float ty = p.y + px(padY) + headH + px(9.0f);
			ImGui::SetCursorScreenPos(ImVec2(p.x + px(padX), ty));
			TextWrapped(F.regular, 12.0f, enabled ? P.textMuted : P.textDisabled, innerW, hint);
			ImGui::SetCursorScreenPos(ImVec2(p.x + px(padX), ty + hintSize.y + px(7.0f)));
			TextWrapped(F.regular, 12.0f, enabled ? P.textDim : P.textDisabled, innerW, req);

			ImGui::SetCursorScreenPos(ImVec2(p.x, p1.y));
			return clicked;
		};

		const float cardsX = ImGui::GetCursorPosX();
		const float rowY = ImGui::GetCursorPosY();

		const char* hintHmd = "The headset owns the tracking space and your lighthouse devices follow it. A tracker on your head keeps them lined up continuously, even when the headset silently re-centres.";
		const char* hintLighthouse = "The tracker on your head owns the tracking space and the headset follows it. Not recommended on Galaxy XR, Vive Pro or Pico 4, where it can cause jitter.";
		const char* hintNoTracker = "The headset owns the tracking space and your lighthouse devices follow it, but there is no running alignment. You calibrate once by holding a controller or a tracker against your head, then put it back.";
		const char* reqTracker = "Requires a tracker on top of your head.";
		const char* reqNone = "No permanent tracker needed. Drifts over time.";
		const char* hintLight = "The cameras of your headset watch your base stations and keep your lighthouse devices lined up. No tracker on your head and no calibration.";
		const char* reqLight = "A Pimax Dream Air works right away. A rooted Galaxy XR or Quest Pro needs the SpaceSync app.";

		const float cardH = std::max(cardHeight(cardW, "HMD Driven", hintHmd, reqTracker),
			cardHeight(cardW, "Lighthouse Driven", hintLighthouse, reqTracker));
		const float cardH2 = std::max(cardHeight(cardW, "HMD Driven + No Tracker", hintNoTracker, reqNone),
			cardHeight(cardW, "Light Sync Driven", hintLight, reqLight));

		const bool others = !light.active;
		const bool isHmd = others && CalCtx.followSlamHmd && !CalCtx.noHeadTracker;
		const bool isNoTracker = others && CalCtx.followSlamHmd && CalCtx.noHeadTracker;

		bool pickHmd = methodCard(cardW, cardH, "HMD Driven", "Highly Recommended", P.green,
			hintHmd, reqTracker, isHmd, others);

		ImGui::SetCursorPos(ImVec2(cardsX + px(cardW + 12.0f), rowY));
		bool pickLighthouse = methodCard(cardW, cardH, "Lighthouse Driven", "Recommended", P.yellow,
			hintLighthouse, reqTracker, others && !CalCtx.followSlamHmd, others);

		const float rowY2 = rowY + cardH + px(12.0f);
		ImGui::SetCursorPos(ImVec2(cardsX, rowY2));
		bool pickNoTracker = methodCard(cardW, cardH2, "HMD Driven + No Tracker", "Not Recommended", P.danger,
			hintNoTracker, reqNone, isNoTracker, others);

		ImGui::SetCursorPos(ImVec2(cardsX + px(cardW + 12.0f), rowY2));
		if (methodCard(cardW, cardH2, "Light Sync Driven", "Beta", P.link, hintLight, reqLight, light.active) && !light.active)
		{
			light.turnOn();
			ApplySoon();
		}

		ImGui::SetCursorPos(ImVec2(cardsX, rowY2 + cardH2));
		if (light.enabled || light.active)
		{
			RenderLightSync(fullW);
			RenderHeadsetSetup(fullW);
		}

		if ((pickHmd && !isHmd) || (pickNoTracker && !isNoTracker) || (pickLighthouse && CalCtx.followSlamHmd))
		{
			CalCtx.followSlamHmd = pickHmd || pickNoTracker;
			CalCtx.noHeadTracker = pickNoTracker;
			if (CalCtx.validProfile)
				SaveProfile(CalCtx);
		}
	}

	VSpace(28.0f);

	const float x0 = ImGui::GetCursorPosX();
	const float y0 = ImGui::GetCursorPosY();

	// Left column
	CheckboxRow("Fallback to SLAM",
		"Temporarily uses the headset's own (SLAM) tracking if the head tracker loses line of sight.",
		&CalCtx.fallbackToSlam, colW);
	CheckboxRow("Enable Angular Velocity",
		"Passes the tracker's angular velocity through to SteamVR. Off by default, it can cause issues with some devices.",
		&CalCtx.enableAngularVelocity, colW);
	if (CheckboxRow("Allow Same Tracking Space",
		"Normally calibration requires the head tracker to come from a different tracking system than the headset. Turn this on if you want to use a lighthouse tracker as the head tracker for a lighthouse headset (e.g. Vive Tracker + Valve Index). Only enable this if you know what you are doing.",
		&CalCtx.allowSameSpaceCalibration, colW))
		SaveProfile(CalCtx);
	CheckboxRow("Relative Calibration",
		"Continuously re-aligns SLAM-tracked devices (controllers etc.) to the calibrated space by comparing the headset's SLAM pose with the tracker-driven pose.",
		&CalCtx.continuousSync, colW);
	if (CheckboxRow("Hide Head Tracker",
		"Parks the tracker mounted on your headset far out of the way so games and SteamVR stop treating it as a device in your play space. Alignment is unaffected. Needs HMD Driven with a tracker, and pauses itself while you calibrate.",
		&CalCtx.hideHeadTracker, colW) && CalCtx.validProfile)
		SaveProfile(CalCtx);
	if (CheckboxRow("Stay Aligned",
		"Only for HMD Driven + No Tracker, and it still requires at least one Vive/Tundra hip tracker (SteamVR role \"Waist\"). It reduces drift over time when hiccups occur. It will not completely eliminate drift, but it reduces it drastically.",
		&CalCtx.stayAligned, colW) && CalCtx.validProfile)
		SaveProfile(CalCtx);
	if (CalCtx.stayAligned)
	{
		const auto& st = CalCtx.driverStatus;
		VSpace(6.0f);
		if (light.active)
			Hint("Not used with Light Sync.", colW);
		else if (!(CalCtx.followSlamHmd && CalCtx.noHeadTracker))
			Hint("Inactive: needs HMD Driven + No Tracker.", colW);
		else if (!st.stayActive)
			Hint("Waiting for calibration.", colW);
		else if (!st.stayHipFound)
			Hint("No tracker with SteamVR role Waist found. Only headset recenters and hiccups are handled.", colW);
		else if (!st.stayBodyReady)
			Hint("Learning the hip tracker. Stand normally for about a minute in total.", colW);
		else if (st.stayRescuing)
			Hint("Re-aligning after a headset pause.", colW);
		else
		{
			char line[160];
			std::snprintf(line, sizeof line, "%s %.1f deg / %.1f cm, %s %u, %s %u", loc::tr("Correction"), st.stayYawDeg, st.stayShiftM * 100.0,
				loc::tr("recenters"), st.stayRecenters, loc::tr("hiccups held"), st.stayHeld);
			Hint(line, colW);
		}
		VSpace(6.0f);
	}
	const char* lockHint = "Keeps your base stations where they were when you calibrated. SteamVR sometimes moves base stations by mistake (for example after a tracker loses tracking or the headset wakes from standby), which makes your hands, feet or the whole view jump. Works in all modes. If you really move a base station, just calibrate again.";
	if (light.active)
	{
		bool lockOff = false;
		CheckboxRow("Lock Base Stations", lockHint, &lockOff, colW, false);
		VSpace(6.0f);
		Hint("Not needed with Light Sync and stays off while it is active.", colW);
		VSpace(6.0f);
	}
	else if (CalCtx.openHouse)
	{
		bool lockOff = false;
		CheckboxRow("Lock Base Stations", lockHint, &lockOff, colW, false);
		VSpace(6.0f);
		Hint("OpenHouse is installed and takes care of your base stations itself, so Lock Base Stations is not needed and stays off.", colW);
		VSpace(6.0f);
	}
	else if (CheckboxRow("Lock Base Stations", lockHint, &CalCtx.lockBaseStations, colW))
	{
		SendUniverseLock();
		if (CalCtx.validProfile)
			SaveProfile(CalCtx);
	}
	if (CalCtx.lockBaseStations && !CalCtx.openHouse && !light.active)
	{
		const auto& st = CalCtx.driverStatus;
		VSpace(6.0f);
		if (st.lockState == 1)
			Hint("Calibrate once to activate the lock.", colW);
		else if (st.lockState == 3)
			Hint("Paused while calibrating.", colW);
		else if (st.lockState == 2)
		{
			char line[200];
			std::snprintf(line, sizeof line, "%s: %u. %s: %u, %s %.0f cm.", loc::tr("Locked base stations"), st.lockBases,
				loc::tr("SteamVR moves held this session"), st.lockHeldJumps, loc::tr("largest"), st.lockLargestHeldM * 100.0);
			Hint(line, colW);
			if (st.lockOffsetM > 0.02)
			{
				std::snprintf(line, sizeof line, "%s %.0f cm / %.1f deg. %s", loc::tr("SteamVR currently places your devices away from the calibration by"),
					st.lockOffsetM * 100.0, st.lockOffsetDeg, loc::tr("This is held. If you really moved a base station, calibrate again."));
				Hint(line, colW);
			}
			if (st.lockInconsistentM > 0.1)
			{
				std::snprintf(line, sizeof line, "%s (%.0f cm). %s", loc::tr("Your SteamVR base station layout is inconsistent"),
					st.lockInconsistentM * 100.0, loc::tr("Redo SteamVR Room Setup, then calibrate again."));
				Hint(line, colW);
			}
		}
		VSpace(6.0f);
	}
	if (CheckboxRow("Disable Voice Help",
		"Disables the voice that tells you how to calibrate during the calibration.",
		&CalCtx.disableVoiceHelp, colW))
		SaveProfile(CalCtx);

	float leftBottom = ImGui::GetCursorPosY();

	// Right column
	const float rx = x0 + px(colW + 40.0f);
	ImGui::SetCursorPos(ImVec2(rx, y0));
	{
		const float labelW = 110.0f, valueW = 26.0f;
		const float rowH = px(20.0f);
		ImDrawList* dl = ImGui::GetWindowDrawList();
		ImVec2 wp = ImGui::GetWindowPos();

		auto valueSlider = [&](const char* id, const char* label, const char* hint, double* v, double minV, double maxV, const char* fmt, bool* deactivated) -> bool
		{
			float y = ImGui::GetCursorPosY();
			float th = TextSize(F.regular, 13.0f, label).y;
			ImGui::SetCursorPos(ImVec2(rx, y + (rowH - th) * 0.5f));
			Text(F.regular, 13.0f, P.text, label);
			ImGui::SetCursorPos(ImVec2(rx + px(labelW + 14.0f), y));
			bool changed = Slider(id, v, minV, maxV, colW - labelW - 14.0f - 14.0f - valueW);
			if (deactivated)
				*deactivated = ImGui::IsItemDeactivated();
			char buf[16];
			std::snprintf(buf, sizeof buf, fmt, *v);
			ImVec2 vs = TextSize(F.mono, 12.5f, buf);
			DrawText(dl, F.mono, 12.5f, ImVec2(wp.x - ImGui::GetScrollX() + rx + px(colW) - vs.x, wp.y - ImGui::GetScrollY() + y + (rowH - vs.y) * 0.5f), P.textStrong, buf);
			ImGui::SetCursorPos(ImVec2(rx, y + rowH));
			VSpace(8.0f);
			ImGui::SetCursorPosX(rx);
			Hint(hint, colW);
			VSpace(24.0f);
			return changed;
		};

		double pred = CalCtx.predictionTime;
		if (valueSlider("##prediction", "Prediction Time", "How many frames of prediction SteamVR applies to the tracker. Some wireless solutions may need more prediction to feel smooth.", &pred, 0.0, 10.0, "%.1f", nullptr))
			CalCtx.predictionTime = (float)pred;

		{
			const float scales[4] = { 1.0f, 1.25f, 1.5f, 2.0f };
			const float y = ImGui::GetCursorPosY();
			const float pillH = TextSize(F.mono, 12.0f, "0").y + px(10.0f);
			const float th = TextSize(F.regular, 13.0f, "UI Scale").y;

			ImGui::SetCursorPos(ImVec2(rx, y + (pillH - th) * 0.5f));
			Text(F.regular, 13.0f, P.text, "UI Scale");

			float x = rx + px(labelW + 14.0f);
			for (int i = 0; i < 4; i++)
			{
				char buf[8];
				std::snprintf(buf, sizeof buf, "%.2f", scales[i]);
				const bool active = CalCtx.uiScale > scales[i] - 0.001f && CalCtx.uiScale < scales[i] + 0.001f;

				ImGui::SetCursorPos(ImVec2(x, y));
				if (Pill(buf, active) && !active)
				{
					CalCtx.uiScale = scales[i];
					if (CalCtx.validProfile)
						SaveProfile(CalCtx);
				}
				x += TextSize(F.mono, 12.0f, buf).x + 2.0f * px(10.0f) + px(6.0f);
			}

			ImGui::SetCursorPos(ImVec2(rx, y + pillH));
			VSpace(8.0f);
			ImGui::SetCursorPosX(rx);
			Hint("Size of text and controls in this window and in the SteamVR dashboard overlay.", colW);
			VSpace(24.0f);
		}

		ImGui::SetCursorPosX(rx);
		Text(F.regular, 13.0f, P.textMuted, "Calibration Speed");
		VSpace(10.0f);

		struct SpeedOpt { const char* label; const char* hint; CalibrationContext::Speed speed; };
		const SpeedOpt speeds[3] = {
			{ "Fast", "One pass through the look-around sequence. Quickest option, but small mistakes during calibration show up as inaccuracy.", CalibrationContext::FAST },
			{ "Slow", "Recommended. Two passes through the look-around sequence, so the same samples cover more directions.", CalibrationContext::SLOW },
			{ "Very Slow", "Three passes and the most samples. Use this when you want the most precise result.", CalibrationContext::VERY_SLOW },
		};
		for (int i = 0; i < 3; i++)
		{
			ImGui::SetCursorPosX(rx);
			if (RadioRow(speeds[i].label, speeds[i].hint, CalCtx.calibrationSpeed == speeds[i].speed, colW))
				CalCtx.calibrationSpeed = speeds[i].speed;
		}
	}

	float rightBottom = ImGui::GetCursorPosY();
	ImGui::SetCursorPos(ImVec2(x0, std::max(leftBottom, rightBottom)));
	VSpace(8.0f);
}

// -----------------------------------------------------------------------------------------

void UserInterface::RenderWizard()
{
	const char* popupId = "##calibration_wizard";
	if (wizardOpen_ && !ImGui::IsPopupOpen(popupId))
		ImGui::OpenPopup(popupId);
	if (!wizardOpen_)
		return;

	const float w = 460.0f;
	ImGuiIO& io = ImGui::GetIO();
	ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
	ImGui::SetNextWindowSize(ImVec2(px(w), 0.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, px(6.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
	ImGui::PushStyleColor(ImGuiCol_Border, ColV(P.borderButton));
	ImGui::PushStyleColor(ImGuiCol_PopupBg, ColV(P.card));

	const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
		ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar;

	if (ImGui::BeginPopupModal(popupId, nullptr, flags))
	{
		ImDrawList* dl = ImGui::GetWindowDrawList();
		const ImVec2 wp = ImGui::GetWindowPos();
		const float ww = px(w);

		// --- state ---
		const CalibrationState st = CalCtx.state;
		const bool running = st == CalibrationState::Begin || st == CalibrationState::Detect || st == CalibrationState::Sampling;
		float fraction = 0.0f;
		std::string lastLine;
		CalibrationFeedback(fraction, lastLine);

		std::string counter, title;
		Icon icon = Icon::Dot;
		unsigned iconColor = P.link, fillColor = P.accent;
		float fill = 0.0f;
		bool done = false, failed = false;

		if (st == CalibrationState::Begin)
		{
			counter = "Starting";
			title = "Starting calibration";
			icon = Icon::Ring;
		}
		else if (st == CalibrationState::Detect)
		{
			counter = "Detecting tracker";
			title = "Move your head around";
			icon = Icon::Ring;
			fill = fraction;
		}
		else if (st == CalibrationState::Sampling)
		{
			const int total = CalCtx.sequenceSteps > 0 ? CalCtx.sequenceSteps : CalCtx.SequenceStepCount();
			const int step = std::min(total - 1, std::max(0, CalCtx.sequenceStep));
			char buf[32];
			std::snprintf(buf, sizeof buf, loc::tr("Step %d of %d"), step + 1, total);
			counter = buf;
			title = kSteps[step % kStepCount].title;
			icon = kSteps[step % kStepCount].icon;
			fill = fraction;
		}
		else
		{
			if (CalCtx.lastCalibrationOk)
			{
				done = true;
				counter = "Complete";
				title = "Done";
				icon = Icon::Check;
				iconColor = P.green;
				fillColor = P.green;
				fill = 1.0f;
			}
			else
			{
				failed = true;
				counter = "Aborted";
				title = "Calibration failed";
				icon = Icon::Cross;
				iconColor = P.danger;
				fillColor = P.danger;
				fill = 0.0f;
			}
		}

		// --- header ---
		{
			float h = px(14.0f) + TextSize(F.semibold, 13.0f, "X").y + px(14.0f);
			ImVec2 p = ImGui::GetCursorScreenPos();
			ImGui::Dummy(ImVec2(ww, h));
			DrawText(dl, F.semibold, 13.0f, ImVec2(p.x + px(18.0f), p.y + px(14.0f)), P.textStrong, "Calibration");
			ImVec2 cs = TextSize(F.regular, 12.0f, counter.c_str());
			DrawText(dl, F.regular, 12.0f, ImVec2(p.x + ww - px(18.0f) - cs.x, p.y + px(14.0f) + (TextSize(F.semibold, 13.0f, "X").y - cs.y) * 0.5f), P.textDim, counter.c_str());
			dl->AddRectFilled(ImVec2(p.x, p.y + h - 1.0f), ImVec2(p.x + ww, p.y + h), Col(P.border));
		}

		// --- body ---
		{
			const bool hasMessage = (failed || (running && st == CalibrationState::Sampling && !lastLine.empty() && lastLine.find("samples") != std::string::npos));

			// Wrap the status/error line to the progress-bar band so long messages
			// (e.g. "Calibration quality is too low, ...") stay on-screen.
			const float wrapW = px(w - 48.0f);
			ImFont* msgFont = F.regular;
			const float msgFs = FontPx(12.0f);
			float msgH = 0.0f;
			if (hasMessage)
				msgH = msgFont->CalcTextSizeA(msgFs, FLT_MAX, wrapW, loc::tr(lastLine.c_str())).y;

			float bodyH = px(34.0f + 44.0f + 20.0f + 19.0f + 26.0f + 3.0f + 30.0f)
				+ (hasMessage ? (px(10.0f) + msgH + px(12.0f)) : 0.0f);
			ImVec2 p = ImGui::GetCursorScreenPos();
			ImGui::Dummy(ImVec2(ww, bodyH));
			float cx = p.x + ww * 0.5f;
			float y = p.y + px(34.0f);
			DrawIcon(dl, icon, ImVec2(cx, y + px(22.0f)), 40.0f, Col(iconColor), 3.0f);
			y += px(44.0f + 20.0f);
			DrawTextCentered(dl, F.semibold, 19.0f, ImVec2(cx, y + px(9.5f)), P.textBright, title.c_str());
			y += px(19.0f + 26.0f);
			float bx0 = p.x + px(24.0f), bx1 = p.x + ww - px(24.0f);
			dl->AddRectFilled(ImVec2(bx0, y), ImVec2(bx1, y + px(3.0f)), Col(P.borderStrong), px(2.0f));
			if (fill > 0.0f)
				dl->AddRectFilled(ImVec2(bx0, y), ImVec2(bx0 + (bx1 - bx0) * std::min(1.0f, fill), y + px(3.0f)), Col(fillColor), px(2.0f));
			y += px(3.0f);
			if (hasMessage)
			{
				y += px(10.0f);
				dl->AddText(msgFont, msgFs, ImVec2(bx0, std::floor(y + px(6.0f) + 0.5f)),
					Col(failed ? P.danger : P.textDim), loc::tr(lastLine.c_str()),
					nullptr, bx1 - bx0);
			}
		}

		// --- footer ---
		{
			ButtonOpts secondary;
			secondary.padX = 16.0f;
			secondary.padY = 8.0f;
			float bh = TextSize(F.medium, 13.0f, "X").y + px(16.0f);
			float h = px(14.0f) + bh + px(14.0f);
			ImVec2 p = ImGui::GetCursorScreenPos();
			dl->AddRectFilled(ImVec2(p.x, p.y), ImVec2(p.x + ww, p.y + 1.0f), Col(P.border));

			ImGui::SetCursorScreenPos(ImVec2(p.x + px(18.0f), p.y + px(14.0f)));
			if (Button(running ? "Cancel" : "Close", secondary))
			{
				if (running)
					CancelCalibration();
				wizardOpen_ = false;
				ImGui::CloseCurrentPopup();
			}
			if (done)
			{
				ButtonOpts primary;
				primary.kind = ButtonKind::Primary;
				primary.padX = 18.0f;
				primary.padY = 8.0f;
				float dw = TextSize(F.semibold, 13.0f, "Done").x + px(36.0f);
				ImGui::SetCursorScreenPos(ImVec2(p.x + ww - px(18.0f) - dw, p.y + px(14.0f)));
				if (Button("Done", primary))
				{
					wizardOpen_ = false;
					ImGui::CloseCurrentPopup();
				}
			}
			ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + h));
			ImGui::Dummy(ImVec2(ww, 0.0f));
		}

		ImGui::EndPopup();
	}

	ImGui::PopStyleColor(2);
	ImGui::PopStyleVar(3);
}

void UserInterface::RenderConfirm()
{
	const char* popupId = "##confirm_remove";
	if (confirmRemove_ && !ImGui::IsPopupOpen(popupId))
		ImGui::OpenPopup(popupId);
	if (!confirmRemove_)
		return;

	const float w = 380.0f;
	ImGuiIO& io = ImGui::GetIO();
	ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
	ImGui::SetNextWindowSize(ImVec2(px(w), 0.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(20.0f), px(20.0f)));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, px(6.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
	ImGui::PushStyleColor(ImGuiCol_Border, ColV(P.borderButton));
	ImGui::PushStyleColor(ImGuiCol_PopupBg, ColV(P.card));

	const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
		ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar;

	if (ImGui::BeginPopupModal(popupId, nullptr, flags))
	{
		const float inner = w - 40.0f;
		Text(F.semibold, 14.0f, P.textBright, "Remove Calibration?");
		VSpace(8.0f);
		TextWrapped(F.regular, 13.0f, P.textMuted, inner, "All offsets will be discarded. You will need to calibrate again.");
		VSpace(20.0f);

		ButtonOpts cancel;
		cancel.padX = 16.0f;
		cancel.padY = 8.0f;
		ButtonOpts remove;
		remove.kind = ButtonKind::Danger;
		remove.padX = 16.0f;
		remove.padY = 8.0f;
		float cw = TextSize(F.medium, 13.0f, "Cancel").x + px(32.0f);
		float rw = TextSize(F.semibold, 13.0f, "Remove").x + px(32.0f);
		float x0 = ImGui::GetCursorPosX();
		ImGui::SetCursorPosX(x0 + px(inner) - cw - px(8.0f) - rw);
		if (Button("Cancel", cancel))
		{
			confirmRemove_ = false;
			ImGui::CloseCurrentPopup();
		}
		ImGui::SameLine(0.0f, px(8.0f));
		if (Button("Remove", remove))
		{
			CalCtx.Clear();
			SaveProfile(CalCtx);
			confirmRemove_ = false;
			ImGui::CloseCurrentPopup();
		}
		ImGui::Dummy(ImVec2(px(inner), 0.0f));
		ImGui::EndPopup();
	}

	ImGui::PopStyleColor(2);
	ImGui::PopStyleVar(3);
}
