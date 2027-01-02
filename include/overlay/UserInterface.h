// SPDX-License-Identifier: AGPL-3.0-only
// Modified by Shinyflvres, 2026-08-23. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#pragma once

#include <string>
#include <vector>

#include <openvr.h>

#include "LogView.h"
#include "MotionMeter.h"
#include "MotionPreview.h"
#include "TrackingPreview.h"

struct VRDevice
{
	int id = -1;
	vr::TrackedDeviceClass deviceClass;
	std::string model = "";
	std::string serial = "";
	std::string trackingSystem = "";
	vr::ETrackedControllerRole controllerRole = vr::TrackedControllerRole_Invalid;
};

struct VRState
{
	std::vector<std::string> trackingSystems;
	std::vector<VRDevice> devices;
};

class UserInterface
{
public:
	enum class WindowAction { None, Minimize, Close };

	static float sHeaderHeight;
	static float sLangZoneMinX;
	static float sLangZoneMaxX;
	static float sButtonZoneMinX;

	WindowAction Render();
	void SetClosing(bool closing) { closing_ = closing; }
	void SetOverlayInput(bool overlayInput) { overlayInput_ = overlayInput; }

private:
	enum class Tab { Calibration, Preview, Smoothing, Lighthouse, Settings, Logs };

	struct Status
	{
		const VRDevice* hmd = nullptr;
		const VRDevice* tracker = nullptr;
		std::string headline;
		std::string detail;
		unsigned color = 0;
		bool ok = false;
	};

	struct Candidate
	{
		std::string serial;
		std::string model;
		const char* note = nullptr;
		float glow = 0.0f;
	};

	void CollectDevices(VRState& state) const;
	Status BuildStatus(const VRState& state) const;
	std::vector<Candidate> CollectCandidates(int& current);

	WindowAction RenderHeader();
	float RenderTabs(float y);
	void RenderFooter(float y, float height);
	float RenderCalibration(ImVec2 pos, float width, const Status& status);
	float RenderEdit(ImVec2 pos, float width, const Status& status);
	float RenderSmoothing(ImVec2 pos, float width);
	float RenderLighthouse(ImVec2 pos, float width);
	float RenderSettings(ImVec2 pos, float width);
	float RenderMethods(ImVec2 pos, float width);
	float RenderLightSync(ImVec2 pos, float width);
	float RenderLightSyncNotice(ImVec2 pos, float width);
	void OfferSetup();
	void OpenSetup();
	void LeaveEdit(bool save);

	void RenderPicker();
	void RenderWizard();
	void RenderRemove();
	void RenderStop();
	void RenderSetup();
	void RenderAbout();
	void RenderClosingOverlay();

	Tab tab_ = Tab::Calibration;
	TrackingPreview preview_;
	MotionPreview motionPreview_;
	LogView logs_;
	MotionMeter motion_[vr::k_unMaxTrackedDeviceCount];
	bool closing_ = false;
	bool overlayInput_ = false;
	bool smoothingDirty_ = false;
	bool editView_ = false;
	double editStep_ = 0.1;
	bool pickerOpen_ = false;
	bool removeOpen_ = false;
	bool stopOpen_ = false;
	bool setupOpen_ = false;
	bool aboutOpen_ = false;
	bool wizardOpen_ = false;
	std::string setupTarget_;
	bool setupOffered_ = false;
	bool setupPimax_ = false;
	bool setupInstalled_ = false;
	double setupSince_ = 0.0;
	char pairingCode_[7] = {};
	float scrollTarget_ = 0.0f;
	float scrollApplied_ = 0.0f;
	int scrollTab_ = -1;
	float contentHeight_ = 0.0f;
};
