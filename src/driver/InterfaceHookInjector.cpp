// SPDX-License-Identifier: AGPL-3.0-only

#include "Logging.h"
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
	if (!SubmitLayerHook.CreateHookInObjectVTable(directMode, 4, &DetourSubmitLayer))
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
	auto pose = newPose;
	uint64_t token = g_server.BeginReferencePose(unWhichDevice, newPose, _this, originalFunc);
	if (g_server.HandleDevicePoseUpdated(unWhichDevice, pose))
	{
		originalFunc(_this, unWhichDevice, pose, unPoseStructSize);
	}
	if (token != 0)
		g_server.EndReferencePose(unWhichDevice, token, pose);
}

static void DetourTrackedDevicePoseUpdated005(void* _this, uint32_t unWhichDevice, const vr::DriverPose_t &newPose, uint32_t unPoseStructSize)
{
	ForwardPose(TrackedDevicePoseUpdatedHook005.originalFunc, _this, unWhichDevice, newPose, unPoseStructSize);
}

static void DetourTrackedDevicePoseUpdated006(void* _this, uint32_t unWhichDevice, const vr::DriverPose_t &newPose, uint32_t unPoseStructSize)
{
	ForwardPose(TrackedDevicePoseUpdatedHook006.originalFunc, _this, unWhichDevice, newPose, unPoseStructSize);
}

static void *DetourGetGenericInterface(void* _this, const char *pchInterfaceVersion, vr::EVRInitError *peError)
{
	TRACE("ServerTrackedDeviceProvider::DetourGetGenericInterface(%s)", pchInterfaceVersion);
	auto originalInterface = GetGenericInterfaceHook.originalFunc(_this, pchInterfaceVersion, peError);

	std::string iface(pchInterfaceVersion);
	if (iface == "IVRServerDriverHost_005")
	{
		if (!IHook::Exists(TrackedDevicePoseUpdatedHook005.name))
		{
			TrackedDevicePoseUpdatedHook005.CreateHookInObjectVTable(originalInterface, 1, &DetourTrackedDevicePoseUpdated005);
			IHook::Register(&TrackedDevicePoseUpdatedHook005);
		}
	}
	else if (iface == "IVRServerDriverHost_006")
	{
		if (!IHook::Exists(TrackedDevicePoseUpdatedHook006.name))
		{
			TrackedDevicePoseUpdatedHook006.CreateHookInObjectVTable(originalInterface, 1, &DetourTrackedDevicePoseUpdated006);
			IHook::Register(&TrackedDevicePoseUpdatedHook006);
		}
		if (!IHook::Exists(TrackedDeviceAddedHook006.name) && TrackedDeviceAddedHook006.CreateHookInObjectVTable(originalInterface, 0, &DetourTrackedDeviceAdded006))
			IHook::Register(&TrackedDeviceAddedHook006);
	}

	return originalInterface;
}

void InjectHooks(vr::IVRDriverContext *pDriverContext)
{
	auto err = MH_Initialize();
	if (err == MH_OK)
	{
		GetGenericInterfaceHook.CreateHookInObjectVTable(pDriverContext, 0, &DetourGetGenericInterface);
		IHook::Register(&GetGenericInterfaceHook);
	}
	else
	{
		LOG("MH_Initialize error: %s", MH_StatusToString(err));
	}
}

void DisableHooks()
{
	IHook::DestroyAll();
	MH_Uninitialize();
}