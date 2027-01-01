// SPDX-License-Identifier: AGPL-3.0-only

#include "Logging.h"
#include "TimingLog.h"
#include "Hooking.h"
#include "InterfaceHookInjector.h"
#include "ServerTrackedDeviceProvider.h"
#include "Main.h"

static Hook<void*(*)(void*, const char *, vr::EVRInitError *)>
	GetGenericInterfaceHook("IVRDriverContext::GetGenericInterface");

static Hook<void(*)(void*, uint32_t, const vr::DriverPose_t &, uint32_t)>
	TrackedDevicePoseUpdatedHook005("IVRServerDriverHost005::TrackedDevicePoseUpdated");

static Hook<void(*)(void*, uint32_t, const vr::DriverPose_t &, uint32_t)>
	TrackedDevicePoseUpdatedHook006("IVRServerDriverHost006::TrackedDevicePoseUpdated");

static Hook<bool(*)(void*, const char*, vr::ETrackedDeviceClass, vr::ITrackedDeviceServerDriver*)>
	TrackedDeviceAddedHook006("IVRServerDriverHost006::TrackedDeviceAdded");

using LayerEyes = const vr::IVRDriverDirectModeComponent::SubmitLayerPerEye_t (&)[2];

static Hook<void(*)(void*, LayerEyes)>
	SubmitLayerHook("IVRDriverDirectModeComponent009::SubmitLayer");

static bool DetourTrackedDeviceAdded006(void* _this, const char* serial, vr::ETrackedDeviceClass deviceClass, vr::ITrackedDeviceServerDriver* device)
{
	const bool added = TrackedDeviceAddedHook006.originalFunc(_this, serial, deviceClass, device);
	if (added)
		g_server.DeviceAdded(serial, deviceClass, device);
	return added;
}

static void DetourSubmitLayer(void* _this, LayerEyes eyes)
{
	vr::IVRDriverDirectModeComponent::SubmitLayerPerEye_t own[2] = { eyes[0], eyes[1] };
	g_server.ReturnHeadsetPose(own[0].mHmdPose);
	g_server.ReturnHeadsetPose(own[1].mHmdPose);
	SubmitLayerHook.originalFunc(_this, own);
}

bool HookSubmitLayer(void* directMode)
{
	if (IHook::Exists(SubmitLayerHook.name))
		return true;
	if (!SubmitLayerHook.CreateHookInObjectVTable(directMode, 4, reinterpret_cast<void*>(&DetourSubmitLayer)))
		return false;
	IHook::Register(&SubmitLayerHook);
	return true;
}

static void ForwardPose(reference::SendFn originalFunc, void* _this, uint32_t unWhichDevice, const vr::DriverPose_t &newPose, uint32_t unPoseStructSize)
{
	if (sizeof(vr::DriverPose_t) != unPoseStructSize)
	{
		originalFunc(_this, unWhichDevice, newPose, unPoseStructSize);
		return;
	}
	const int64_t begin = timing::Now();
	auto pose = newPose;
	uint64_t token = g_server.BeginReferencePose(unWhichDevice, newPose, _this, originalFunc);
	const bool forward = g_server.HandleDevicePoseUpdated(unWhichDevice, pose);
	const int64_t own = timing::Now();
	if (forward)
	{
		originalFunc(_this, unWhichDevice, pose, unPoseStructSize);
	}
	if (token != 0)
		g_server.EndReferencePose(unWhichDevice, token, pose);
	timing::Pose(unWhichDevice, newPose.poseTimeOffset, begin, own, timing::Now());
}

static void DetourTrackedDevicePoseUpdated005(void* _this, uint32_t unWhichDevice, const vr::DriverPose_t &newPose, uint32_t unPoseStructSize)
{
	ForwardPose(TrackedDevicePoseUpdatedHook005.originalFunc, _this, unWhichDevice, newPose, unPoseStructSize);
}

static void DetourTrackedDevicePoseUpdated006(void* _this, uint32_t unWhichDevice, const vr::DriverPose_t &newPose, uint32_t unPoseStructSize)
{
	ForwardPose(TrackedDevicePoseUpdatedHook006.originalFunc, _this, unWhichDevice, newPose, unPoseStructSize);
}

#ifndef _WIN32
// only measured and passed on
static Hook<vr::EVRInputError(*)(void*, vr::VRInputComponentHandle_t, bool, double)>
	UpdateBooleanHook("IVRDriverInput004::UpdateBooleanComponent");

static Hook<vr::EVRInputError(*)(void*, vr::VRInputComponentHandle_t, float, double)>
	UpdateScalarHook("IVRDriverInput004::UpdateScalarComponent");

static vr::EVRInputError DetourUpdateBoolean(void* _this, vr::VRInputComponentHandle_t component, bool value, double offset)
{
	const int64_t begin = timing::Now();
	const vr::EVRInputError result = UpdateBooleanHook.originalFunc(_this, component, value, offset);
	timing::Input(offset, begin, timing::Now());
	return result;
}

static vr::EVRInputError DetourUpdateScalar(void* _this, vr::VRInputComponentHandle_t component, float value, double offset)
{
	const int64_t begin = timing::Now();
	const vr::EVRInputError result = UpdateScalarHook.originalFunc(_this, component, value, offset);
	timing::Input(offset, begin, timing::Now());
	return result;
}
#endif

static void *DetourGetGenericInterface(void* _this, const char *pchInterfaceVersion, vr::EVRInitError *peError)
{
	TRACE("ServerTrackedDeviceProvider::DetourGetGenericInterface(%s)", pchInterfaceVersion);
	auto originalInterface = GetGenericInterfaceHook.originalFunc(_this, pchInterfaceVersion, peError);

	std::string iface(pchInterfaceVersion);
	if (iface == "IVRServerDriverHost_005")
	{
		if (!IHook::Exists(TrackedDevicePoseUpdatedHook005.name))
		{
			TrackedDevicePoseUpdatedHook005.CreateHookInObjectVTable(originalInterface, 1, reinterpret_cast<void*>(&DetourTrackedDevicePoseUpdated005));
			IHook::Register(&TrackedDevicePoseUpdatedHook005);
		}
	}
	else if (iface == "IVRServerDriverHost_006")
	{
		if (!IHook::Exists(TrackedDevicePoseUpdatedHook006.name))
		{
			TrackedDevicePoseUpdatedHook006.CreateHookInObjectVTable(originalInterface, 1, reinterpret_cast<void*>(&DetourTrackedDevicePoseUpdated006));
			IHook::Register(&TrackedDevicePoseUpdatedHook006);
		}
#ifdef _WIN32
		if (!IHook::Exists(TrackedDeviceAddedHook006.name) && TrackedDeviceAddedHook006.CreateHookInObjectVTable(originalInterface, 0, reinterpret_cast<void*>(&DetourTrackedDeviceAdded006)))
			IHook::Register(&TrackedDeviceAddedHook006);
#endif
	}
#ifndef _WIN32
	else if (iface == "IVRDriverInput_004" && originalInterface && !IHook::Exists(UpdateBooleanHook.name))
	{
		UpdateBooleanHook.CreateHookInObjectVTable(originalInterface, 1, reinterpret_cast<void*>(&DetourUpdateBoolean));
		IHook::Register(&UpdateBooleanHook);
		UpdateScalarHook.CreateHookInObjectVTable(originalInterface, 3, reinterpret_cast<void*>(&DetourUpdateScalar));
		IHook::Register(&UpdateScalarHook);
	}
#endif

	return originalInterface;
}

void InjectHooks(vr::IVRDriverContext *pDriverContext)
{
#ifdef _WIN32
	auto err = MH_Initialize();
	if (err != MH_OK)
	{
		LOG("MH_Initialize error: %s", MH_StatusToString(err));
		return;
	}
#endif
	GetGenericInterfaceHook.CreateHookInObjectVTable(pDriverContext, 0, reinterpret_cast<void*>(&DetourGetGenericInterface));
	IHook::Register(&GetGenericInterfaceHook);
}

void DisableHooks()
{
	IHook::DestroyAll();
#ifdef _WIN32
	MH_Uninitialize();
#endif
}