// SPDX-License-Identifier: AGPL-3.0-only
// Modified by Shinyflvres, 2026-08-23. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#pragma once

#include <cstdint>

#ifndef _OPENVR_API
#include <openvr_driver.h>
#endif

#define SPACESYNC_SOCKET_NAME "SpaceSyncCom"
#define SPACESYNC_PIPE_NAME "\\\\.\\pipe\\SpaceSyncCom"

namespace protocol
{
	const uint32_t Version = 25;
	const uint32_t MaxReferencePositions = 16;
	const uint32_t MaxMotionSamples = 14;
	const uint32_t MaxLightSyncHeadsets = 4;

	enum RequestType
	{
		RequestInvalid,
		RequestHandshake,
		RequestSetDeviceTransform,
		RequestSetHmdTracker,
		RequestSetSlamSync,
		RequestSetOneEuro,
		RequestGetStatus,
		RequestSetUniverseLock,
		RequestGetReferencePositions,
		RequestSetLightSync,
		RequestGetLightSyncStatus,
		RequestGetMotion,
	};

	enum ResponseType
	{
		ResponseInvalid,
		ResponseHandshake,
		ResponseSuccess,
		ResponseStatus,
		ResponseReferencePositions,
		ResponseLightSyncStatus,
		ResponseMotion,
	};

	struct Protocol
	{
		uint32_t version = Version;
	};

	struct SetDeviceTransform
	{
		uint32_t openVRID;
		bool enabled;
		bool updateTranslation;
		bool updateRotation;
		bool updateScale;
		vr::HmdVector3d_t translation;
		vr::HmdQuaternion_t rotation;
		double scale;

		SetDeviceTransform(uint32_t id, bool enabled) :
			openVRID(id), enabled(enabled), updateTranslation(false), updateRotation(false), updateScale(false) { }

		SetDeviceTransform(uint32_t id, bool enabled, vr::HmdVector3d_t translation) :
			openVRID(id), enabled(enabled), updateTranslation(true), updateRotation(false), updateScale(false), translation(translation) { }

		SetDeviceTransform(uint32_t id, bool enabled, vr::HmdQuaternion_t rotation) :
			openVRID(id), enabled(enabled), updateTranslation(false), updateRotation(true), updateScale(false), rotation(rotation) { }

		SetDeviceTransform(uint32_t id, bool enabled, double scale) :
			openVRID(id), enabled(enabled), updateTranslation(false), updateRotation(false), updateScale(true), scale(scale) { }

		SetDeviceTransform(uint32_t id, bool enabled, vr::HmdVector3d_t translation, vr::HmdQuaternion_t rotation) :
			openVRID(id), enabled(enabled), updateTranslation(true), updateRotation(true), updateScale(false), translation(translation), rotation(rotation) { }

		SetDeviceTransform(uint32_t id, bool enabled, vr::HmdVector3d_t translation, vr::HmdQuaternion_t rotation, double scale) :
			openVRID(id), enabled(enabled), updateTranslation(true), updateRotation(true), updateScale(true), translation(translation), rotation(rotation), scale(scale) { }
	};

	struct SetHmdTracker
	{
		uint32_t hmdID;
		uint32_t trackerID;
		bool enabled;
		bool slamFallback;
		bool enableAngularVelocity;
		float predictionTime;
		vr::HmdQuaternion_t offsetRotation;
		vr::HmdVector3d_t offsetTranslation;
		vr::HmdQuaternion_t calibrationRotation;
		vr::HmdVector3d_t calibrationTranslation;
		double calibrationScale;
		// Headset tracking space scale relative to the head tracker's lighthouse space.
		double hmdScale;
		// Follow SLAM HMD: headset keeps its SLAM pose, lighthouse devices (incl. head tracker) follow it.
		bool followSlamHmd;
		// Follow mode only.
		bool hideHeadTracker;
		bool tiltSeedValid;
		vr::HmdVector3d_t tiltSeed;
		bool stayAligned;
		uint32_t stayHipID;
		bool calibrationLatencyValid;
		double calibrationLatencyRot;
		double calibrationLatencyPos;
	};

	struct SetSlamSync
	{
		uint32_t openVRID;
		bool enabled;
	};

	struct OneEuroParams
	{
		double minCutoff;
		double beta;
		double dCutoff;
	};

	struct SetOneEuro
	{
		bool headEnabled;
		OneEuroParams head;
		OneEuroParams drift;
		double deviceSmoothing;
		double latencyCompensation;
	};

	struct SetUniverseLock
	{
		bool enabled;
		bool calibrating;
		uint32_t command;
	};

	struct DriverStatus
	{
		bool driftValid;
		bool mountShiftSuspected;
		double tiltDeg;
		double translationDeviationM;
		double latencyMs;
		double latencyPosMs;
		uint32_t jumpsCompensated;
		double sigmaYawDeg;
		double sigmaTranslationM;
		double calmSeconds;
		uint32_t refinementSolves;
		uint32_t refinementTranslationSolves;
		bool refinementValid;
		vr::HmdQuaternion_t offsetRotation;
		vr::HmdVector3d_t offsetTranslation;
		double hmdScale;
		bool slamUpValid;
		vr::HmdVector3d_t slamUpInLighthouse;
		uint32_t tiltSteps;
		bool stayActive;
		bool stayHipFound;
		bool stayBodyReady;
		bool stayRescuing;
		uint32_t stayRecenters;
		uint32_t stayHeld;
		uint32_t stayRescues;
		double stayYawDeg;
		double stayShiftM;
		int32_t lockState;
		uint32_t lockBases;
		uint32_t lockHeldJumps;
		double lockLargestHeldM;
		double lockOffsetM;
		double lockOffsetDeg;
		double lockInconsistentM;
	};

	struct ReferencePositions
	{
		uint32_t count;
		uint32_t openVRID[MaxReferencePositions];
		vr::HmdVector3d_t position[MaxReferencePositions];
	};

	enum LightSyncCommand : uint32_t
	{
		LightSyncNothing,
		LightSyncRealign,
		LightSyncForget,
		LightSyncConnect,
	};

	struct SetLightSync
	{
		bool listen;
		bool align;
		// only logs, doesn't move anything
		bool compare;
		bool allowPairing;
		uint32_t command;
		// Height of the SteamVR floor in raw tracking coordinates.
		double floorHeight;
		char address[16];
		char computerName[32];
	};

	struct LightSyncHeadset
	{
		char name[32];
		char address[16];
		bool paired;
		bool open;
		bool inUse;
	};

	struct LightSyncStatus
	{
		bool listening;
		bool aligning;
		bool placed;
		bool failed;
		bool otherAligner;
		// The cameras hang on this PC, there is nothing to pair.
		bool local;
		int32_t link;
		int32_t state;
		int32_t hint;
		int32_t cameraState;
		int32_t cameraReason;
		int32_t battery;
		uint32_t sessions;
		uint32_t known;
		uint32_t confirmed;
		float frameRate;
		float clockMs;
		float sigmaHandM;
		float missDeg;
		char name[32];
		char address[16];
		char code[8];
		char firmware[32];
		uint32_t found;
		LightSyncHeadset headsets[MaxLightSyncHeadsets];
	};

	struct GetMotion
	{
		uint32_t openVRID;
	};

	struct MotionSample
	{
		double time;
		float before[3];
		float after[3];
	};

	struct MotionSamples
	{
		uint32_t openVRID;
		uint32_t count;
		MotionSample sample[MaxMotionSamples];
	};

	struct Request
	{
		RequestType type;

		union {
			SetDeviceTransform setDeviceTransform;
			SetHmdTracker setHmdTracker;
			SetSlamSync setSlamSync;
			SetOneEuro setOneEuro;
			SetUniverseLock setUniverseLock;
			SetLightSync setLightSync;
			GetMotion getMotion;
		};

		Request() : type(RequestInvalid) { }
		Request(RequestType type) : type(type) { }
	};

	struct Response
	{
		ResponseType type;

		union {
			Protocol protocol;
			DriverStatus status;
			ReferencePositions referencePositions;
			LightSyncStatus lightSyncStatus;
			MotionSamples motion;
		};

		Response() : type(ResponseInvalid) { }
		Response(ResponseType type) : type(type) { }
	};
}