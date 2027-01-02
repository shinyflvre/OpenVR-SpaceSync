// SPDX-License-Identifier: AGPL-3.0-only
// Modified by Shinyflvres, 2026-08-23. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#include "ServerTrackedDeviceProvider.h"
#include "Logging.h"
#include "TimingLog.h"
#include "InterfaceHookInjector.h"

#include "Version.h"

#include <cmath>
#include <iterator>
#include <fstream>
#include <filesystem>
#include <cstdio>
#include <cstring>
#include <string>

#ifndef _WIN32
#include "Folders.h"
#include <link.h>
#endif

static double QpcSeconds(const LARGE_INTEGER& t)
{
	LARGE_INTEGER freq;
	QueryPerformanceFrequency(&freq);
	return t.QuadPart / (double)freq.QuadPart;
}

static double QpcSeconds()
{
	LARGE_INTEGER now;
	QueryPerformanceCounter(&now);
	return QpcSeconds(now);
}

static bool DriverLoaded(const std::string& name)
{
#ifdef _WIN32
	return GetModuleHandleA((name + ".dll").c_str()) != nullptr;
#else
	const std::string file = "/" + name + ".so";
	return dl_iterate_phdr([](dl_phdr_info* i, size_t, void* wanted)
	{
		return std::string(i->dlpi_name ? i->dlpi_name : "").ends_with(*static_cast<const std::string*>(wanted)) ? 1 : 0;
	}, const_cast<std::string*>(&file)) != 0;
#endif
}

// OpenHouse replaces the lighthouse driver of SteamVR and keeps its file name
static bool OpenHouseLoaded()
{
	std::filesystem::path path;
#ifdef _WIN32
	wchar_t name[1024];
	DWORD length = GetModuleFileNameW(GetModuleHandleA("driver_lighthouse.dll"), name, 1024);
	if (GetModuleHandleA("driver_lighthouse.dll") && length > 0 && length < 1024)
		path = name;
#else
	dl_iterate_phdr([](dl_phdr_info* i, size_t, void* found)
	{
		std::string name = i->dlpi_name ? i->dlpi_name : "";
		if (!name.ends_with("/driver_lighthouse.so"))
			return 0;
		*static_cast<std::filesystem::path*>(found) = name;
		return 1;
	}, &path);
#endif
	std::ifstream file(path, std::ios::binary);
	std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
	return content.find("driver_openhouse") != std::string::npos;
}

static double FilterStep(LARGE_INTEGER& lastUpdate, bool primed)
{
	LARGE_INTEGER now, freq;
	QueryPerformanceCounter(&now);
	QueryPerformanceFrequency(&freq);

	double dt = primed ? (now.QuadPart - lastUpdate.QuadPart) / (double)freq.QuadPart : 0.0;
	lastUpdate = now;
	if (dt <= 0.0 || std::isnan(dt)) dt = 1.0 / 90.0;
	if (dt > 0.1) dt = 0.1;
	return dt;
}

vr::EVRInitError ServerTrackedDeviceProvider::Init(vr::IVRDriverContext* pDriverContext)
{
	TRACE("ServerTrackedDeviceProvider::Init()");
	VR_INIT_SERVER_DRIVER_CONTEXT(pDriverContext);

	OpenLogFile();
#ifndef _WIN32
	universeProbe.path = (folders::Data() / "spacesync_universe.log").string();
#endif
	LOG("SpaceSync driver " SPACESYNC_VERSION " loaded");

	memset(transforms, 0, vr::k_unMaxTrackedDeviceCount * sizeof(DeviceTransform));
	memset(slamSync, 0, sizeof slamSync);

	headFilter.rotationFilter.params = { 5.0, 0.8, 1.0 };
	headFilter.translationFilter.params = { 5.0, 0.8, 1.0 };
	headVel.filter.params = { 8.0, 1.0, 1.0 };

	trackerFilter.translation.SetQ(2.5e-7);
  	trackerFilter.translation.SetR(1.0e-5);
	trackerFilter.translation.SetAdaptiveGain(4.0);

	stationLock.log = [](const std::string& s)
	{
		const size_t from = (std::min)(s.find(':'), s.size());
		const size_t to = (std::min)(s.find(" - "), s.size());
		LOG("Light Sync stations%s", s.substr(from, to > from ? to - from : std::string::npos).c_str());
	};

	timing::Start();
	InjectHooks(pDriverContext);
	server.Run();

	return vr::VRInitError_None;
}

void ServerTrackedDeviceProvider::Cleanup()
{
	TRACE("ServerTrackedDeviceProvider::Cleanup()");
	server.Stop();
	{
		std::unique_ptr<camera::Source> retired;
		std::lock_guard<std::mutex> lock(cameraSourceMutex);
		retired = std::move(cameraSource);
	}
	DisableHooks();
	timing::Stop();
	LOG("SpaceSync driver unloaded");
	CloseLogFile();
	VR_CLEANUP_SERVER_DRIVER_CONTEXT();
}

void ServerTrackedDeviceProvider::SetDeviceTransform(const protocol::SetDeviceTransform& newTransform)
{
	if (newTransform.openVRID >= vr::k_unMaxTrackedDeviceCount)
		return;

	auto& tf = transforms[newTransform.openVRID];

	// Values first, enabled last, so the pose thread never sees enabled with a half-written transform.
	if (newTransform.updateTranslation)
		tf.translation = newTransform.translation;

	if (newTransform.updateRotation)
		tf.rotation = newTransform.rotation;

	if (newTransform.updateScale)
		tf.scale = newTransform.scale;

	tf.enabled = newTransform.enabled;
}

void ServerTrackedDeviceProvider::ApplyDeviceTransform(const DeviceTransform& tf, vr::DriverPose_t& pose)
{
	pose.qWorldFromDriverRotation = tf.rotation * pose.qWorldFromDriverRotation;

	pose.vecPosition[0] *= tf.scale;
	pose.vecPosition[1] *= tf.scale;
	pose.vecPosition[2] *= tf.scale;

	vr::HmdVector3d_t rotatedTranslation = quaternionRotateVector(tf.rotation, pose.vecWorldFromDriverTranslation);
	pose.vecWorldFromDriverTranslation[0] = rotatedTranslation.v[0] + tf.translation.v[0];
	pose.vecWorldFromDriverTranslation[1] = rotatedTranslation.v[1] + tf.translation.v[1];
	pose.vecWorldFromDriverTranslation[2] = rotatedTranslation.v[2] + tf.translation.v[2];
}

bool ServerTrackedDeviceProvider::IsReferenceDevice(uint32_t openVRID)
{
	auto& known = deviceClasses[openVRID];
	int32_t deviceClass = known.load(std::memory_order_relaxed);
	if (deviceClass == vr::TrackedDeviceClass_Invalid)
	{
		vr::ETrackedPropertyError err = vr::TrackedProp_Success;
		vr::PropertyContainerHandle_t container = vr::VRProperties()->TrackedDeviceToPropertyContainer(openVRID);
		deviceClass = vr::VRProperties()->GetInt32Property(container, vr::Prop_DeviceClass_Int32, &err);
		if (err != vr::TrackedProp_Success)
			return false;
		known.store(deviceClass, std::memory_order_relaxed);
	}
	return deviceClass == vr::TrackedDeviceClass_TrackingReference;
}

void ServerTrackedDeviceProvider::TransformReferencePose(uint32_t openVRID, vr::DriverPose_t& pose)
{
	const auto& tf = transforms[openVRID];
	if (!tf.enabled)
		return;

	universe::Frame place;
	const vr::HmdQuaternion_t& own = pose.qRotation;
	if (cameraMethod.load(std::memory_order_relaxed) && own.w * own.w + own.x * own.x + own.y * own.y + own.z * own.z > 0.25 && stationLock.basePlace(openVRID, place))
	{
		const universe::Frame world = universe::FrameMul(place, universe::FrameInv({ quaternionNormalize(own), vecFromArray(pose.vecPosition) }));
		pose.qWorldFromDriverRotation = world.q;
		for (int i = 0; i < 3; i++)
			pose.vecWorldFromDriverTranslation[i] = world.t.v[i];
	}

	ApplyDeviceTransform(tf, pose);

	if (hmdTracker.enabled.load(std::memory_order_acquire) && hmdTracker.followSlam && drift.valid)
	{
		ApplyInverseDrift(pose);
		ApplyStayAligned(pose);
	}
}

uint64_t ServerTrackedDeviceProvider::BeginReferencePose(uint32_t openVRID, const vr::DriverPose_t& pose, void* host, reference::SendFn send)
{
	if (openVRID >= vr::k_unMaxTrackedDeviceCount || !IsReferenceDevice(openVRID))
		return 0;
	return referencePoses.begin(openVRID, pose, host, send);
}

void ServerTrackedDeviceProvider::EndReferencePose(uint32_t openVRID, uint64_t token, const vr::DriverPose_t& pose)
{
	referencePoses.finish(openVRID, token, pose);
}

void ServerTrackedDeviceProvider::GetReferencePositions(protocol::ReferencePositions& out)
{
	out.count = 0;
	referencePoses.eachRaw([&out](uint32_t id, const reference::Placement& placement, const reference::Placement&) {
		if (out.count >= protocol::MaxReferencePositions)
			return;
		out.openVRID[out.count] = id;
		out.position[out.count] = placement.position;
		out.count++;
	});
}

void ServerTrackedDeviceProvider::RunFrame()
{
	struct Measure
	{
		int64_t begin = timing::Now();
		~Measure() { timing::Frame(begin, timing::Now()); }
	} measure;
	LARGE_INTEGER now;
	QueryPerformanceCounter(&now);
	double seconds = QpcSeconds(now);
	if (seconds - referenceCheckTime < 0.05)
		return;
	referenceCheckTime = seconds;

	reference::Refreshed refreshed = referencePoses.refresh(seconds, [this](uint32_t id, vr::DriverPose_t& pose) { TransformReferencePose(id, pose); });
	referenceSends += refreshed.sent;
	if (refreshed.sent > 0 && (refreshed.movedM > 0.02 || refreshed.turnedRad > 0.5 * POSE_PI / 180.0) && seconds - referenceLogTime > 1.0)
	{
		referenceLogTime = seconds;
		LOG("Base station poses: alignment changed, sent %u again (moved up to %.1f cm / %.2f deg), %u sends in total",
			refreshed.sent, refreshed.movedM * 100.0, refreshed.turnedRad * 180.0 / POSE_PI, referenceSends);
	}

	if (seconds - cameraStationTime > 1.0)
	{
		cameraStationTime = seconds;
		timing::Settings(deviceSmoothing.load(), latencyTauRot.load(), latencyTauPos.load());
		FindDisplay();
		FeedCameraStations();
	}
}

void ServerTrackedDeviceProvider::DeviceAdded(const char* serial, vr::ETrackedDeviceClass deviceClass, vr::ITrackedDeviceServerDriver* device)
{
#ifdef _WIN32
	if (!serial || !device)
		return;
	// Only the Pimax driver needs this so far.
	HMODULE module = nullptr;
	wchar_t path[MAX_PATH] = L"";
	if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, *reinterpret_cast<LPCWSTR*>(device), &module) || !GetModuleFileNameW(module, path, MAX_PATH))
		return;
	_wcslwr_s(path);
	if (!wcsstr(path, L"driver_aapvr"))
		return;

	std::lock_guard<std::mutex> lock(displayMutex);
	if (deviceClass == vr::TrackedDeviceClass_HMD)
		displayDevice = device;
	else if (!IsLighthouse("aapvr", serial))
		headsetWorldSerials.insert(serial);
	for (auto& known : inHeadsetWorld)
		known.store(0, std::memory_order_relaxed);
#endif
}

// Runs on SteamVR's main thread, once the headset is there.
void ServerTrackedDeviceProvider::FindDisplay()
{
	vr::ITrackedDeviceServerDriver* device;
	{
		std::lock_guard<std::mutex> lock(displayMutex);
		device = displayDevice;
	}
	if (!device)
		return;
	{
		std::lock_guard<std::mutex> lock(cameraSourceMutex);
		if (cameraSource)
			cameraSource->useLocalCameras();
	}
	if (displayTried || !cameraExchange.correctHeadset.load())
		return;
	void* direct = device->GetComponent(vr::IVRDriverDirectModeComponent_Version);
	if (!direct && ++displayTries < 30)
		return;
	displayTried = true;
	const bool hooked = direct && HookSubmitLayer(direct);
	poseReturned.store(hooked);
	LOG("Light Sync: %s", hooked ? "the headset position is corrected, Pimax gets its own one back for every image" : "the headset position cannot be corrected with this Pimax version, only the devices follow");
}

bool ServerTrackedDeviceProvider::InHeadsetWorld(uint32_t openVRID)
{
	auto& known = inHeadsetWorld[openVRID];
	int value = known.load(std::memory_order_relaxed);
	if (value == 0)
	{
		vr::ETrackedPropertyError err = vr::TrackedProp_Success;
		const std::string serial = vr::VRProperties()->GetStringProperty(vr::VRProperties()->TrackedDeviceToPropertyContainer(openVRID), vr::Prop_SerialNumber_String, &err);
		if (err != vr::TrackedProp_Success || serial.empty())
			return false;
		std::lock_guard<std::mutex> lock(displayMutex);
		value = headsetWorldSerials.count(serial) ? 1 : 2;
		known.store(value, std::memory_order_relaxed);
	}
	return value == 1;
}

void ServerTrackedDeviceProvider::ReturnHeadsetPose(vr::HmdMatrix34_t& pose)
{
	poseReturn.original(pose, QpcSeconds());
}

static void MoveWorld(const camera::Placement& fix, vr::DriverPose_t& pose)
{
	const vr::HmdVector3d_t place = camera::Apply(fix, vecFromArray(pose.vecWorldFromDriverTranslation));
	pose.qWorldFromDriverRotation = quaternionNormalize(fix.rotation * pose.qWorldFromDriverRotation);
	for (int i = 0; i < 3; i++)
	{
		pose.vecWorldFromDriverTranslation[i] = place.v[i];
		pose.vecPosition[i] *= fix.scale;
		pose.vecDriverFromHeadTranslation[i] *= fix.scale;
		pose.vecVelocity[i] *= fix.scale;
		pose.vecAcceleration[i] *= fix.scale;
	}
}

// Everything the headset tracks itself moves with it, like its own controllers.
void ServerTrackedDeviceProvider::CorrectHeadsetWorld(vr::DriverPose_t& pose)
{
	camera::Placement fix;
	{
		std::lock_guard<std::mutex> lock(headsetFixMutex);
		if (!headsetFixed)
			return;
		fix = headsetFix;
	}
	MoveWorld(fix, pose);
}

void ServerTrackedDeviceProvider::StepHeadsetWorld(bool snap, const vr::HmdQuaternion_t& rotation, const vr::HmdVector3d_t& position, double time, double dt)
{
	std::lock_guard<std::mutex> lock(headsetFixMutex);
	const bool use = (cameraLevel || headsetWorld.active()) && cameraPlaced && cameraMethod.load(std::memory_order_relaxed)
		&& cameraExchange.correctHeadset.load(std::memory_order_relaxed) && poseReturned.load(std::memory_order_relaxed);
	if (!use && !headsetWorld.active())
		return;
	// The headset only moves once it is clear how its world leans.
	if (use && !cameraLevel)
		return;
	bool jumped = true;
	if (use)
		jumped = headsetWorld.step(cameraTarget, snap, position, floorHeight.load(std::memory_order_relaxed), dt);
	else
		headsetWorld.reset();
	const camera::Placement& fix = headsetWorld.fix();
	headsetFixed = headsetWorld.active();
	headsetFix = fix;
	poseReturn.set(fix, jumped, time, rotation, position);
	if (jumped && use)
		LOG("Light Sync: headset world set level and to real meters (leans %.1f deg, a meter was %.3f m)",
			quaternionAngleRad(fix.rotation) * 180.0 / POSE_PI, 1.0 / fix.scale);
}

void ServerTrackedDeviceProvider::FeedCameraStations()
{
	std::lock_guard<std::mutex> lock(cameraSourceMutex);
	if (!cameraSource)
		return;

	struct Seen
	{
		uint32_t id;
		reference::Placement placement, frame;
	};
	std::vector<Seen> raw;
	referencePoses.eachRaw([&raw](uint32_t id, const reference::Placement& placement, const reference::Placement& frame) { raw.push_back({ id, placement, frame }); });

	std::vector<camera::Station> stations;
	for (const auto& [id, placement, frame] : raw)
	{
		vr::PropertyContainerHandle_t container = vr::VRProperties()->TrackedDeviceToPropertyContainer(id);
		std::string serial = vr::VRProperties()->GetStringProperty(container, vr::Prop_SerialNumber_String);
		std::string label = vr::VRProperties()->GetStringProperty(container, vr::Prop_ModeLabel_String);

		camera::Station s;
		s.id = camera::StationId(serial);
		if (!serial.empty())
		{
			stationLock.baseSeen(id, serial, { placement.rotation, placement.position }, { frame.rotation, frame.position });
			std::lock_guard<std::mutex> names(stationNameMutex);
			stationNames[s.id] = serial;
		}
		int channel = 0;
		if (!label.empty() && label.size() <= 2 && std::all_of(label.begin(), label.end(), [](char c) { return c >= '0' && c <= '9'; }))
			channel = std::stoi(label);
		// OpenHouse numbers more than two base stations 1.0 as well, there only the model tells them from the 2.0 ones.
		// Otherwise 1.0 stations have the modes A, B and C and 2.0 stations a channel
		static const bool openHouse = OpenHouseLoaded();
		if (openHouse)
			s.flash = vr::VRProperties()->GetStringProperty(container, vr::Prop_ModelNumber_String).find("V2-X") != std::string::npos;
		else
			s.flash = label.size() == 1 && std::string("ABCabc").find(label) != std::string::npos;
		s.channel = static_cast<uint8_t>(!s.flash && channel >= 1 && channel <= camera::maxStations ? channel : 0);
		s.pose = camera::RelationOf(placement.rotation, placement.position);
		stations.push_back(s);
	}
	cameraSource->stations(stations);
}

void ServerTrackedDeviceProvider::AdoptStations(const camera::StationLayout& layout)
{
	std::map<std::string, universe::Frame> places;
	{
		std::lock_guard<std::mutex> names(stationNameMutex);
		for (const auto& [id, place] : layout.places)
		{
			auto it = stationNames.find(id);
			if (it != stationNames.end())
				places[it->second] = place;
		}
	}
	stationLock.adopt(layout.active, places, layout.into);
	if (layout.number != cameraLayout)
	{
		const universe::Frame change = universe::FrameMul(cameraInto, universe::FrameInv(layout.into));
		cameraTarget = camera::Compose(cameraTarget, { change.q, change.t, 1.0 });
		cameraShown = camera::Compose(cameraShown, { change.q, change.t, 1.0 });
		cameraLayout = layout.number;
	}
	cameraInto = layout.into;
}

void ServerTrackedDeviceProvider::SetLightSync(const protocol::SetLightSync& cmd)
{
	floorHeight.store(cmd.floorHeight);
	otherAligner.store(DriverLoaded("driver_lhsync") || DriverLoaded("driver_questlhsync"));

	std::unique_ptr<camera::Source> retired;
	{
		std::lock_guard<std::mutex> lock(cameraSourceMutex);
		if (!cmd.listen)
			retired = std::move(cameraSource);
		else if (!cameraSource)
		{
			const std::string& log = universeProbe.path;
			std::vector<std::filesystem::path> history = { log.substr(0, log.rfind('.')) + ".old.log", log };
			auto source = std::make_unique<camera::Source>(cameraExchange, std::move(history));
			std::string name(cmd.computerName, strnlen(cmd.computerName, sizeof cmd.computerName));
			if (source->start(name))
				cameraSource = std::move(source);
		}

		bool align = cameraSource && cmd.align && !otherAligner.load();
		bool compare = cameraSource && cmd.compare && !align && !otherAligner.load();
		if (align != cameraMethod.load())
		{
			protocol::SetHmdTracker off = {};
			off.hmdID = vr::k_unTrackedDeviceIndex_Hmd;
			off.trackerID = vr::k_unTrackedDeviceIndexInvalid;
			off.offsetRotation = off.calibrationRotation = { 1, 0, 0, 0 };
			SetHmdTracker(off);
			cameraMethod.store(align);
			{
				std::lock_guard<std::mutex> fix(headsetFixMutex);
				if (headsetFixed)
					poseReturn.clear(QpcSeconds());
				headsetFixed = false;
			}
			cameraGeneration.fetch_add(1);
			LOG("Light Sync: %s", align ? "the headset cameras align the lighthouse devices" : "off, devices follow the chosen method again");
		}
		cameraCompare.store(compare);
		cameraExchange.wanted.store(align || compare);

		if (cameraSource)
		{
			cameraSource->allowPairing(cmd.allowPairing);
			cameraSource->wantCameras(align || compare);
			cameraSource->useMemory(align);
			if (cmd.command == protocol::LightSyncRealign)
				cameraSource->realign();
			else if (cmd.command == protocol::LightSyncForget)
				cameraSource->forget();
			else if (cmd.command == protocol::LightSyncConnect)
				cameraSource->connectTo(std::string(cmd.address, strnlen(cmd.address, sizeof cmd.address)));
		}
	}
}

void ServerTrackedDeviceProvider::GetLightSyncStatus(protocol::LightSyncStatus& status)
{
	status = {};
	status.otherAligner = otherAligner.load();
	status.aligning = cameraMethod.load();
	status.placed = cameraPlacedShared.load();
	std::lock_guard<std::mutex> lock(cameraSourceMutex);
	status.listening = cameraSource != nullptr;
	if (cameraSource)
		cameraSource->status(status);
}

void ServerTrackedDeviceProvider::GetMotion(uint32_t openVRID, protocol::MotionSamples& out)
{
	motionTap.take(openVRID, QpcSeconds(), out);
}

void ServerTrackedDeviceProvider::ShowCameraAlignment()
{
	camera::Placement relation = camera::Inverse(headsetWorld.active() ? camera::Compose(headsetWorld.fix(), cameraShown) : cameraShown);
	vr::HmdQuaternion_t yaw = quaternionProjectYaw(relation.rotation);
	worldTilt = quaternionNormalize(relation.rotation * quaternionConjugate(yaw));
	drift.estimator.valid = true;
	drift.estimator.yaw = quaternionYawRad(yaw);
	drift.estimator.translation = quaternionRotateVector(quaternionConjugate(worldTilt), relation.translation);
	drift.rotation = relation.rotation;
	drift.translation = relation.translation;
	cameraSlamScale = relation.scale;
	drift.valid = true;
}

void ServerTrackedDeviceProvider::CameraJump(const camera::WorldJump& jump)
{
	camera::HeadEvent e;
	e.kind = camera::HeadEvent::Jump;
	e.sample.epoch = ++cameraEpoch;
	e.jump = camera::RelationOf(jump.change.rotation, jump.change.translation);
	e.sigmaYaw = jump.sigmaYaw;
	e.sigmaPlace = jump.sigmaPlace;
	e.known = jump.known;
	cameraExchange.head.push(e);
	if (!jump.known)
	{
		if (cameraPlaced)
			headsetWorld.lost(cameraTarget);
		return;
	}
	headsetWorld.moved(jump.change, cameraHead);
	cameraTarget = camera::Compose(jump.change, cameraTarget);
	cameraShown = camera::Compose(jump.change, cameraShown);
}

void ServerTrackedDeviceProvider::CameraPose(const camera::JumpWatch::Pose& pose)
{
	camera::HeadEvent e;
	camera::Relation head = camera::RelationOf(pose.rotation, pose.position);
	e.sample = { pose.time, cameraEpoch, head.rotation, head.translation };
	cameraExchange.head.push(e);
}

void ServerTrackedDeviceProvider::CameraStep(double hmdTime, const vr::HmdQuaternion_t& rotation, const vr::HmdVector3d_t& position)
{
	uint32_t generation = cameraGeneration.load();
	if (generation != cameraGenerationSeen)
	{
		cameraGenerationSeen = generation;
		cameraPlaced = false;
		cameraShown = cameraTarget = {};
		cameraSlamScale = 1.0;
		cameraPlacedShared.store(false);
		StepHeadsetWorld(false, rotation, position, hmdTime, 0.0);
	}
	if (!cameraExchange.wanted.load(std::memory_order_relaxed))
	{
		cameraWatch.reset();
		return;
	}

	// The same position sent twice is no standstill, the next one would look like a jump.
	const bool repeated = hmdTime >= cameraFresh.time && hmdTime - cameraFresh.time < 0.05
		&& std::memcmp(&rotation, &cameraFresh.rotation, sizeof(rotation)) == 0 && std::memcmp(&position, &cameraFresh.position, sizeof(position)) == 0;
	if (!repeated)
		cameraFresh = { hmdTime, rotation, position };
	if (!repeated) cameraWatch.push(cameraFresh, [&](const camera::WorldJump& jump)
	{
		if (jump.known)
			LOG("Light Sync: the headset moved its world by %.1f cm / %.1f deg, the alignment moves along",
				vecNorm(vecSub(camera::Apply(jump.change, position), position)) * 100.0, quaternionYawDeg(jump.change.rotation));
		else if (jump.gap > 0.0)
			LOG("Light Sync: no headset position for %.1f s, the alignment is measured again", jump.gap);
		else
			LOG("Light Sync: the headset position jumped, the alignment is measured again");
		CameraJump(jump);
	}, [&](const camera::JumpWatch::Pose& pose) { CameraPose(pose); });

	camera::Alignment update;
	bool snap = false;
	const bool measured = cameraExchange.alignment.take(update);
	camera::StationLayout layout;
	if (cameraExchange.layout.take(layout))
		AdoptStations(layout);
	if (measured && update.epoch == cameraEpoch && update.layout == cameraLayout)
	{
		cameraTarget = camera::PlacementOf(update.headsetFromLighthouse, update.scale);
		snap = !cameraPlaced || update.immediate;
		cameraGlide = update.swift ? camera::Glide::swift() : camera::Glide{};
		cameraPlaced = true;
		cameraLevel = update.level;
		cameraPlacedShared.store(true);
	}

	double dt = (std::min)(0.1, (std::max)(0.0, hmdTime - cameraTime));
	cameraTime = hmdTime;
	if (cameraPlaced)
		cameraShown = snap ? cameraTarget : cameraGlide.step(cameraShown, cameraTarget, position, dt);
	StepHeadsetWorld(snap, rotation, position, hmdTime, dt);
	cameraHead = position;

	const bool compare = cameraCompare.load(std::memory_order_relaxed) && drift.valid;
	camera::Placement tracker;
	if (compare)
	{
		camera::Placement calibration = { hmdTracker.calibrationRotation, hmdTracker.calibrationTranslation, hmdTracker.calibrationScale };
		tracker = camera::Compose(camera::Inverse({ drift.rotation, drift.translation, SlamToCorrectedScale() }), calibration);
	}
	if (cameraExchange.recording.load(std::memory_order_relaxed) && hmdTime - cameraPlacementTime > 0.03)
	{
		cameraPlacementTime = hmdTime;
		cameraExchange.rawPlacements.push({ hmdTime, compare, cameraPlaced, tracker, cameraShown });
	}

	if (!cameraPlaced)
		return;
	if (cameraMethod.load(std::memory_order_relaxed))
		ShowCameraAlignment();
	else if (compare && hmdTime - cameraCompareTime > 5.0)
	{
		cameraCompareTime = hmdTime;
		camera::Placement change = camera::Compose(cameraShown, camera::Inverse(tracker));
		vr::HmdVector3d_t hand = vecAdd(position, quaternionRotateVector(quaternionProjectYaw(rotation), vr::HmdVector3d_t{ 0.0, -0.35, -0.45 }));
		vr::HmdVector3d_t apart = vecSub(camera::Apply(change, hand), hand);
		LOG("Light Sync check against the head tracker: %.1f cm at the hands (%.1f, %.1f, %.1f), turned %.2f deg, scale %.4f",
			vecNorm(apart) * 100.0, apart.v[0] * 100.0, apart.v[1] * 100.0, apart.v[2] * 100.0,
			vecNorm(quaternionToRotationVector(change.rotation)) * 180.0 / POSE_PI, change.scale);
	}
}

void ServerTrackedDeviceProvider::SetHmdTracker(const protocol::SetHmdTracker& cmd)
{
	const bool wasEnabled = hmdTracker.enabled.load(std::memory_order_acquire);
	if (!cmd.enabled)
		hmdTracker.enabled.store(false, std::memory_order_release);

	if (!cmd.enabled && wasEnabled && hmdTracker.followSlam && hmdTracker.trackerID >= vr::k_unMaxTrackedDeviceCount && drift.valid && !cameraMethod.load())
	{
		noTrackerKeep.valid = true;
		noTrackerKeep.calRotation = driftCalRotation;
		noTrackerKeep.calTranslation = driftCalTranslation;
		noTrackerKeep.estimator = drift.estimator;
		noTrackerKeep.frame = hmdFrame;
	}

	double cmdScale = cmd.hmdScale > 0.0 ? cmd.hmdScale : 1.0;
	bool keepOffsets = false;
	if (cmd.enabled && wasEnabled)
	{
		bool sameBase = OffsetsEqual(cmd.offsetRotation, cmd.offsetTranslation, cmdScale, hmdTracker.offsetRotation, hmdTracker.offsetTranslation, hmdTracker.hmdScale);
		bool samePublished;
		{
			std::lock_guard<std::mutex> lock(effectiveMutex);
			samePublished = publishedValid && OffsetsEqual(cmd.offsetRotation, cmd.offsetTranslation, cmdScale, published.rotation, published.translation, published.hmdScale);
		}
		keepOffsets = sameBase || samePublished;
	}

	vr::HmdQuaternion_t baseRotation = hmdTracker.offsetRotation;
	vr::HmdVector3d_t baseTranslation = hmdTracker.offsetTranslation;
	double baseScale = hmdTracker.hmdScale;

	if (hmdTracker.followSlam != cmd.followSlamHmd)
		hmdFrame.reset();

	hmdTracker.followSlam = cmd.followSlamHmd;
	hmdTracker.hideHeadTracker = cmd.hideHeadTracker && cmd.followSlamHmd;
	hmdTracker.slamFallback = cmd.slamFallback;
	hmdTracker.enableAngularVelocity = cmd.enableAngularVelocity;
	hmdTracker.predictionTime = cmd.predictionTime;
	hmdTracker.hmdID = cmd.hmdID;
	hmdTracker.trackerID = cmd.trackerID;
	hmdTracker.offsetRotation = cmd.offsetRotation;
	hmdTracker.offsetTranslation = cmd.offsetTranslation;
	hmdTracker.calibrationRotation = cmd.calibrationRotation;
	hmdTracker.calibrationTranslation = cmd.calibrationTranslation;
	hmdTracker.calibrationScale = cmd.calibrationScale > 0.0 ? cmd.calibrationScale : 1.0;
	hmdTracker.hmdScale = cmdScale;
	tiltSeedValid = cmd.tiltSeedValid;
	tiltSeed = cmd.tiltSeed;

	bool wantStay = cmd.enabled && cmd.followSlamHmd && cmd.stayAligned && cmd.trackerID >= vr::k_unMaxTrackedDeviceCount;
	bool stayTurnsOn = wantStay && !stayWanted.load();
	bool stayCalChanged = !OffsetsEqual(cmd.calibrationRotation, cmd.calibrationTranslation, 1.0, stayCalRotation, stayCalTranslation, 1.0);
	bool alignmentRestored = false;
	{
		stayCalRotation = cmd.calibrationRotation;
		stayCalTranslation = cmd.calibrationTranslation;
		stayHipID.store(cmd.stayHipID);
		stayWanted.store(wantStay);
		if (!wantStay)
		{
			std::lock_guard<std::mutex> lock(stayMutex);
			stayShared.active = false;
			stayShared.correction = stay::Frame{};
		}
	}

	if (keepOffsets)
	{
		hmdTracker.offsetRotation = baseRotation;
		hmdTracker.offsetTranslation = baseTranslation;
		hmdTracker.hmdScale = baseScale;
	}

	if (!cmd.enabled)
	{
		drift.valid = false;
		drift.estimator.reset();
		headFilter.reset();
		headVel.reset();
		trackerFilter.reset();
		trackerState.reset();
		driftLog.reset();
		clock.reset();
		lastHmdTime = -1.0;
		tauRotTrim = 0.0;
		frames.reset();
		hmdFrame.reset();
		residualDiag.reset();
		yawBins.reset();
		mount.reset();
		refine.reset();
		refinePrimed = false;
		worldTilt = { 1, 0, 0, 0 };
		tiltStepsSession = 0;
		reacquire.reset();
		hmdKinematics.reset();
		lastHmdJumpTime = -1e9;
		trackerNotOKTime = -1e9;
		latencyTauPos.store(-1.0);
		latencyTauRot.store(-1.0);
		{
			std::lock_guard<std::mutex> lock(trackerSampleMutex);
			trackerSample.valid = false;
		}
		{
			std::lock_guard<std::mutex> lock(effectiveMutex);
			effectiveSharedValid = false;
			publishedValid = false;
		}
		memset(slamSync, 0, sizeof slamSync);
	}
	else
	{
		if (!wasEnabled || !keepOffsets)
		{
			refine.reset();
			mount.reset();
			refinePrimed = false;
			UpdateEffectiveOffsets();
			{
				std::lock_guard<std::mutex> lock(effectiveMutex);
				publishedValid = false;
			}
			if (wasEnabled)
				LOG("Head tracker offsets changed while running, mount refinement restarted");
			if (cmd.followSlamHmd && cmd.trackerID < vr::k_unMaxTrackedDeviceCount && !drift.valid)
			{
				worldTilt = tiltSeedValid ? quaternionFromRotationVector(tiltSeed) : vr::HmdQuaternion_t{ 1, 0, 0, 0 };
				if (tiltSeedValid)
					LOG("World tilt seeded from previous sessions: (%.3f, %.3f) deg = %.3f deg",
						tiltSeed.v[0] * 180.0 / POSE_PI, tiltSeed.v[2] * 180.0 / POSE_PI, vecNorm(tiltSeed) * 180.0 / POSE_PI);
			}
			if (cmd.followSlamHmd && cmd.trackerID >= vr::k_unMaxTrackedDeviceCount)
			{
				bool running = wasEnabled && drift.valid;
				bool sameAsKept = !wasEnabled && noTrackerKeep.valid && !cameraMethod.load() && OffsetsEqual(cmd.calibrationRotation, cmd.calibrationTranslation, 1.0, noTrackerKeep.calRotation, noTrackerKeep.calTranslation, 1.0);
				if (running)
				{
					LOG("Follow mode without head tracker: settings changed while running, alignment and carried-over recenters kept");
				}
				else if (sameAsKept)
				{
					drift.estimator = noTrackerKeep.estimator;
					worldTilt = { 1, 0, 0, 0 };
					drift.rotation = quaternionNormalize(drift.estimator.rotation());
					drift.translation = drift.estimator.translation;
					hmdFrame = noTrackerKeep.frame;
					drift.valid = true;
					alignmentRestored = true;
					LOG("Follow mode without head tracker: calibration unchanged, restored the alignment with its carried-over recenters (yaw %.1f deg)", quaternionYawDeg(drift.rotation));
				}
				else
				{
					drift.estimator.reset();
					drift.estimator.valid = true;
					drift.estimator.yaw = 0.0;
					drift.estimator.translation = { 0, 0, 0 };
					drift.rotation = { 1, 0, 0, 0 };
					drift.translation = { 0, 0, 0 };
					worldTilt = { 1, 0, 0, 0 };
					drift.valid = true;
					stayResetPending.store(true);
					LOG("Follow mode without head tracker: static alignment from calibration, headset recenters are carried over");
				}
				driftCalRotation = cmd.calibrationRotation;
				driftCalTranslation = cmd.calibrationTranslation;
				noTrackerKeep.valid = false;
			}
		}
		if (cmd.followSlamHmd && cmd.trackerID >= vr::k_unMaxTrackedDeviceCount)
		{
			double rot = cmd.calibrationLatencyValid ? (std::min)(0.12, (std::max)(0.0, cmd.calibrationLatencyRot)) : -1.0;
			double pos = cmd.calibrationLatencyValid ? (std::min)(0.12, (std::max)(0.0, cmd.calibrationLatencyPos)) : -1.0;
			double lead = cameraMethod.load() ? cameraExchange.headLead.load() : -1.0;
			if (lead >= 0.0)
			{
				rot = pos = (std::min)(0.12, lead);
				if (std::fabs(rot - latencyTauRot.load()) > 0.005)
					LOG("Latency compensation with Light Sync: lighthouse delay measured with the headset cameras, %.0f ms", rot * 1000.0);
			}
			else if (rot != latencyTauRot.load() || pos != latencyTauPos.load())
			{
				if (cmd.calibrationLatencyValid)
					LOG("Latency compensation without head tracker: lighthouse delay from calibration, rotation %.0f ms, position %.0f ms", rot * 1000.0, pos * 1000.0);
				else
					LOG("Latency compensation without head tracker: no delay measured by this calibration, compensation off until you recalibrate");
			}
			latencyTauRot.store(rot);
			latencyTauPos.store(pos);
		}
		if (wantStay && (stayCalChanged || (stayTurnsOn && !alignmentRestored)))
			stayResetPending.store(true);
		hmdTracker.enabled.store(true, std::memory_order_release);
	}
}

void ServerTrackedDeviceProvider::UpdateEffectiveOffsets()
{
	effective.rotation = refine.effectiveRotation(hmdTracker.offsetRotation);
	effective.translation = refine.effectiveTranslation(hmdTracker.offsetRotation, hmdTracker.offsetTranslation);
	effective.hmdScale = hmdTracker.hmdScale / (1.0 + refine.scale);
	std::lock_guard<std::mutex> lock(effectiveMutex);
	effectiveShared = effective;
	effectiveSharedValid = true;
}

void ServerTrackedDeviceProvider::SetSlamSync(const protocol::SetSlamSync& cmd)
{
	if (cmd.openVRID < vr::k_unMaxTrackedDeviceCount)
		slamSync[cmd.openVRID] = cmd.enabled;
}

void ServerTrackedDeviceProvider::SetOneEuro(const protocol::SetOneEuro& cmd)
{
	auto toParams = [](const protocol::OneEuroParams& p) {
		oneeuro::Params out;
		out.minCutoff = p.minCutoff < 0.01 ? 0.01 : p.minCutoff;
		out.beta = p.beta < 0.0 ? 0.0 : p.beta;
		out.dCutoff = p.dCutoff < 0.01 ? 0.01 : p.dCutoff;
		return out;
	};

	headFilter.rotationFilter.params = toParams(cmd.head);
	headFilter.translationFilter.params = toParams(cmd.head);

	if (headFilter.enabled && !cmd.headEnabled)
		headFilter.reset();
	headFilter.enabled = cmd.headEnabled;

	double ds = cmd.deviceSmoothing;
	if (ds < 0.0) ds = 0.0;
	if (ds > 100.0) ds = 100.0;
	double prev = deviceSmoothing.exchange(ds);
	if (prev != ds)
	{
		const oneeuro::Params p = oneeuro::deviceParams(ds);
		const double minCutoff = p.minCutoff;
		for (auto& f : deviceFilters)
		{
			f.rotationFilter.params = p;
			f.translationFilter.params = p;
			f.velocityFilter.params = p;
			f.angularVelocityFilter.params = p;
			f.accelerationFilter.params = p;
			f.angularAccelerationFilter.params = p;
			f.reset();
		}
		LARGE_INTEGER smoothNow;
		QueryPerformanceCounter(&smoothNow);
		LARGE_INTEGER smoothFreq;
		QueryPerformanceFrequency(&smoothFreq);
		double smoothNowSeconds = smoothNow.QuadPart / (double)smoothFreq.QuadPart;
		if (smoothNowSeconds - deviceSmoothingLogTime > 1.0)
		{
			deviceSmoothingLogTime = smoothNowSeconds;
			LOG("Lighthouse device smoothing %s: %.0f %% (cutoff %.2f Hz)", ds >= 0.5 ? "enabled" : "disabled", ds, minCutoff);
		}
	}

	double lc = cmd.latencyCompensation;
	if (!(lc >= 0.0)) lc = 0.0;
	if (lc > 100.0) lc = 100.0;
	latencyStrength.store(lc / 100.0);
	if (lc != latencyStrengthLogged)
	{
		latencyStrengthLogged = lc;
		LOG("Latency compensation strength: %.0f %%", lc);
	}
}

void ServerTrackedDeviceProvider::SetUniverseLock(const protocol::SetUniverseLock& cmd)
{
	if (!universeLock.log)
		universeLock.log = [](const std::string& s) { LOG("%s", s.c_str()); };
	universeLock.configure(cmd.enabled, cmd.calibrating, cmd.command);
}

void ServerTrackedDeviceProvider::UpdateDrift(const vr::HmdQuaternion_t& correctedRotation, const double(&correctedPosition)[3],
	const vr::HmdQuaternion_t& rawRotation, const double(&rawPosition)[3], double confidence, double quality)
{
	vr::HmdQuaternion_t invTilt = quaternionConjugate(worldTilt);
	vr::HmdQuaternion_t correctedRotationT = quaternionNormalize(invTilt * correctedRotation);
	vr::HmdVector3d_t correctedPositionT = quaternionRotateVector(invTilt, correctedPosition);

	vr::HmdQuaternion_t relation = quaternionNormalize(correctedRotationT * quaternionConjugate(rawRotation));
	vr::HmdQuaternion_t instRot = quaternionProjectYaw(relation);

	double dt = FilterStep(drift.lastUpdate, drift.valid);
	double slamScale = SlamToCorrectedScale();

	auto distance = [](const vr::HmdVector3d_t& a, const vr::HmdVector3d_t& b) {
		return vecNorm(vecSub(a, b));
	};

	auto& est = drift.estimator;
	double yawBefore = est.valid ? est.yaw : 0.0;
	bool snapped = est.update(quaternionYawRad(instRot), correctedPositionT, vecFromArray(rawPosition), rawRotation, slamScale, confidence, dt, quality);
	drift.rotation = quaternionNormalize(worldTilt * est.rotation());
	drift.translation = quaternionRotateVector(worldTilt, est.translation);
	drift.valid = true;

	if (snapped)
	{
		if (est.lastSnapReverted)
			LOG("Alignment flip-flop reverted: yaw back to %.2f deg (was heading to %.2f), measurement latched unstable",
				est.yaw * 180.0 / POSE_PI, yawBefore * 180.0 / POSE_PI);
		else
			LOG("Drift jump compensated: yaw %.2f -> %.2f deg, translation delta %.1f cm, %d frames, sigma %.2f deg / %.1f mm",
				yawBefore * 180.0 / POSE_PI, est.yaw * 180.0 / POSE_PI, vecNorm(est.lastJumpTranslation) * 100.0, est.lastJumpFrames,
				est.sigmaYaw() * 180.0 / POSE_PI, est.sigmaTranslation() * 1000.0);
		if (std::fabs(est.lastJumpYaw) > 0.05 || vecNorm(est.lastJumpTranslation) > 0.15)
			clock.noteHmdDiscontinuity();
		refine.shift(est.lastJumpYaw, est.lastJumpTranslation);
		driftLog.yawDeg = quaternionYawDeg(drift.rotation);
		driftLog.translation = drift.translation;
		return;
	}

	double yawDeg = quaternionYawDeg(drift.rotation);
	LARGE_INTEGER now, freq;
	QueryPerformanceCounter(&now);
	QueryPerformanceFrequency(&freq);
	double tauMs = clock.tauRot() * 1000.0;
	if (!driftLog.primed)
	{
		driftLog.primed = true;
		driftLog.yawDeg = yawDeg;
		driftLog.translation = drift.translation;
		driftLog.tauMs = tauMs;
		driftLog.lastLog = now;
		LOG("Drift (SLAM->tracker) initialised: yaw %.2f deg, translation (%.3f, %.3f, %.3f) m, latency offset rot %.1f ms / pos %.1f ms",
			yawDeg, drift.translation.v[0], drift.translation.v[1], drift.translation.v[2], tauMs, clock.tauPos() * 1000.0);
	}
	else
	{
		double dYaw = wrapDeg(yawDeg - driftLog.yawDeg);
		double dTrans = distance(drift.translation, driftLog.translation);
		double dTau = tauMs - driftLog.tauMs;
		double sinceLog = (now.QuadPart - driftLog.lastLog.QuadPart) / (double)freq.QuadPart;

		if ((std::fabs(dYaw) > 1.0 || dTrans > 0.05 || std::fabs(dTau) > 5.0) && sinceLog > 1.0)
		{
			LOG("Drift (SLAM->tracker) changed: yaw %.2f -> %.2f deg (delta %.2f), translation (%.3f, %.3f, %.3f) -> (%.3f, %.3f, %.3f) m (delta %.1f cm), latency offset rot %.1f -> %.1f ms, pos %.1f ms",
				driftLog.yawDeg, yawDeg, dYaw,
				driftLog.translation.v[0], driftLog.translation.v[1], driftLog.translation.v[2],
				drift.translation.v[0], drift.translation.v[1], drift.translation.v[2], dTrans * 100.0,
				driftLog.tauMs, tauMs, clock.tauPos() * 1000.0);
			driftLog.yawDeg = yawDeg;
			driftLog.translation = drift.translation;
			driftLog.tauMs = tauMs;
			driftLog.lastLog = now;
		}
	}
}

void ServerTrackedDeviceProvider::GetStatus(protocol::DriverStatus& status)
{
	status.driftValid = drift.valid;
	status.mountShiftSuspected = mount.suspected;
	status.tiltDeg = mount.tiltDeg;
	status.translationDeviationM = mount.translationDeviation;
	status.latencyMs = clock.tauRot() * 1000.0;
	status.latencyPosMs = clock.tauPos() * 1000.0;
	status.jumpsCompensated = drift.estimator.jumps;
	status.sigmaYawDeg = drift.estimator.sigmaYaw() * 180.0 / POSE_PI;
	status.sigmaTranslationM = drift.estimator.sigmaTranslation();
	status.calmSeconds = refine.weight();
	status.refinementSolves = refine.applied;
	status.refinementTranslationSolves = refine.appliedTranslation;

	{
		std::lock_guard<std::mutex> stayLock(stayMutex);
		status.stayActive = stayShared.active;
		status.stayHipFound = stayShared.hipFound;
		status.stayBodyReady = stayShared.bodyReady;
		status.stayRescuing = stayShared.rescuing;
		status.stayRecenters = stayShared.recenters;
		status.stayHeld = stayShared.held;
		status.stayRescues = stayShared.rescues;
		status.stayYawDeg = stay::Deg(stayShared.correction.yaw);
		status.stayShiftM = stay::NormH(stayShared.correction.t);
	}

	{
		universe::LockStatus ls = universeLock.status();
		status.lockState = ls.state;
		status.lockBases = ls.bases;
		status.lockHeldJumps = ls.heldJumps;
		status.lockLargestHeldM = ls.largestHeldM;
		status.lockOffsetM = ls.offsetM;
		status.lockOffsetDeg = ls.offsetDeg;
		status.lockInconsistentM = ls.inconsistentM;
	}

	std::lock_guard<std::mutex> lock(effectiveMutex);
	status.refinementValid = effectiveSharedValid && hmdTracker.enabled.load(std::memory_order_acquire);
	status.offsetRotation = effectiveShared.rotation;
	status.offsetTranslation = effectiveShared.translation;
	status.hmdScale = effectiveShared.hmdScale;
	status.tiltSteps = tiltStepsSession;
	status.slamUpValid = drift.valid && tiltStepsSession > 0;
	vr::HmdVector3d_t upReference = quaternionRotateVector(worldTilt, vr::HmdVector3d_t{ 0.0, 1.0, 0.0 });
	status.slamUpInLighthouse = quaternionRotateVector(quaternionConjugate(hmdTracker.calibrationRotation), upReference);
	if (status.refinementValid)
	{
		published = effectiveShared;
		publishedValid = true;
	}
}

void ServerTrackedDeviceProvider::ApplyDrift(vr::DriverPose_t& pose) const
{
	double slamScale = SlamToCorrectedScale();

	pose.qWorldFromDriverRotation = quaternionNormalize(drift.rotation * pose.qWorldFromDriverRotation);

	pose.vecPosition[0] *= slamScale;
	pose.vecPosition[1] *= slamScale;
	pose.vecPosition[2] *= slamScale;
	for (int i = 0; i < 3; i++)
	{
		pose.vecVelocity[i] *= slamScale;
		pose.vecAcceleration[i] *= slamScale;
	}

	double scaledTranslation[3] = {
		pose.vecWorldFromDriverTranslation[0] * slamScale,
		pose.vecWorldFromDriverTranslation[1] * slamScale,
		pose.vecWorldFromDriverTranslation[2] * slamScale
	};
	vr::HmdVector3d_t rotatedTranslation = quaternionRotateVector(drift.rotation, scaledTranslation);
	pose.vecWorldFromDriverTranslation[0] = rotatedTranslation.v[0] + drift.translation.v[0];
	pose.vecWorldFromDriverTranslation[1] = rotatedTranslation.v[1] + drift.translation.v[1];
	pose.vecWorldFromDriverTranslation[2] = rotatedTranslation.v[2] + drift.translation.v[2];
}

// Follow mode: exact inverse of ApplyDrift, moves a calibrated lighthouse pose into SLAM space.
void ServerTrackedDeviceProvider::ApplyInverseDrift(vr::DriverPose_t& pose) const
{
	double slamScale = SlamToCorrectedScale();
	double invScale = slamScale > 0.0 ? 1.0 / slamScale : 1.0;

	vr::HmdQuaternion_t invRotation = quaternionConjugate(drift.rotation);

	pose.qWorldFromDriverRotation = quaternionNormalize(invRotation * pose.qWorldFromDriverRotation);

	pose.vecPosition[0] *= invScale;
	pose.vecPosition[1] *= invScale;
	pose.vecPosition[2] *= invScale;
	for (int i = 0; i < 3; i++)
	{
		pose.vecVelocity[i] *= invScale;
		pose.vecAcceleration[i] *= invScale;
	}

	double shifted[3] = {
		(pose.vecWorldFromDriverTranslation[0] - drift.translation.v[0]) * invScale,
		(pose.vecWorldFromDriverTranslation[1] - drift.translation.v[1]) * invScale,
		(pose.vecWorldFromDriverTranslation[2] - drift.translation.v[2]) * invScale
	};
	vr::HmdVector3d_t rotated = quaternionRotateVector(invRotation, shifted);
	pose.vecWorldFromDriverTranslation[0] = rotated.v[0];
	pose.vecWorldFromDriverTranslation[1] = rotated.v[1];
	pose.vecWorldFromDriverTranslation[2] = rotated.v[2];
}

void ServerTrackedDeviceProvider::RebaseDrift(const stay::Frame& J)
{
	if (!drift.valid)
		return;
	drift.estimator.rebase(J.yaw, J.t, SlamToCorrectedScale());
	drift.rotation = quaternionNormalize(worldTilt * drift.estimator.rotation());
	drift.translation = quaternionRotateVector(worldTilt, drift.estimator.translation);
	refine.clearSums();
	driftLog.yawDeg = quaternionYawDeg(drift.rotation);
	driftLog.translation = drift.translation;
}

void ServerTrackedDeviceProvider::StoreHipSample(const vr::DriverPose_t& pose)
{
	HipSample s;
	s.valid = pose.poseIsValid && pose.deviceIsConnected && pose.result == vr::TrackingResult_Running_OK;
	s.rotation = quaternionNormalize(pose.qWorldFromDriverRotation * pose.qRotation * pose.qDriverFromHeadRotation);
	vr::HmdVector3d_t headLocal = quaternionRotateVector(pose.qRotation, pose.vecDriverFromHeadTranslation);
	double driverLocal[3] = {
		pose.vecPosition[0] + headLocal.v[0],
		pose.vecPosition[1] + headLocal.v[1],
		pose.vecPosition[2] + headLocal.v[2]
	};
	vr::HmdVector3d_t world = quaternionRotateVector(pose.qWorldFromDriverRotation, driverLocal);
	s.position = vecAdd(world, vecFromArray(pose.vecWorldFromDriverTranslation));
	QueryPerformanceCounter(&s.time);
	std::lock_guard<std::mutex> lock(hipMutex);
	hipSample = s;
}

void ServerTrackedDeviceProvider::ApplyStayAligned(vr::DriverPose_t& pose)
{
	stay::Frame c;
	{
		std::lock_guard<std::mutex> lock(stayMutex);
		if (!stayShared.active)
			return;
		c = stayShared.correction;
	}
	if (c.yaw == 0.0 && c.t.v[0] == 0.0 && c.t.v[1] == 0.0 && c.t.v[2] == 0.0)
		return;
	pose.qWorldFromDriverRotation = quaternionNormalize(quaternionFromYaw(c.yaw) * pose.qWorldFromDriverRotation);
	vr::HmdVector3d_t t = stay::Apply(c, vecFromArray(pose.vecWorldFromDriverTranslation));
	pose.vecWorldFromDriverTranslation[0] = t.v[0];
	pose.vecWorldFromDriverTranslation[1] = t.v[1];
	pose.vecWorldFromDriverTranslation[2] = t.v[2];
}

void ServerTrackedDeviceProvider::StayAlignedStep(double nowSeconds, double hmdTime, const vr::HmdQuaternion_t& rawRotation, const double(&rawPosition)[3])
{
	bool reset = stayResetPending.exchange(false);
	bool wanted = stayWanted.load();
	if (reset || (!wanted && stayRunning) || (wanted && !stayRunning && drift.valid))
	{
		stayAligner.reset();
		stayHipIDUsed = vr::k_unTrackedDeviceIndexInvalid;
		if (wanted)
			LOG("Stay Aligned: started (HMD Driven + No Tracker)");
		else if (stayRunning)
			LOG("Stay Aligned: stopped");
		stayRunning = false;
	}
	if (!wanted || !drift.valid)
	{
		std::lock_guard<std::mutex> lock(stayMutex);
		stayShared.active = false;
		stayShared.correction = stay::Frame{};
		return;
	}
	stayRunning = true;

	uint32_t hid = stayHipID.load();
	if (hid != stayHipIDUsed)
	{
		stayAligner.resetBody();
		stayHipIDUsed = hid;
		{
			std::lock_guard<std::mutex> lock(hipMutex);
			hipSample.valid = false;
		}
		if (hid < vr::k_unMaxTrackedDeviceCount)
			LOG("Stay Aligned: hip tracker is device %u, learning its offset below the head (stand still for about a minute in total)", hid);
		else
			LOG("Stay Aligned: no tracker with SteamVR role Waist found, only headset recenters and hiccups are handled");
	}

	stay::Hip hip;
	if (hid < vr::k_unMaxTrackedDeviceCount)
	{
		HipSample hs;
		{
			std::lock_guard<std::mutex> lock(hipMutex);
			hs = hipSample;
		}
		LARGE_INTEGER now, freq;
		QueryPerformanceCounter(&now);
		QueryPerformanceFrequency(&freq);
		double age = (now.QuadPart - hs.time.QuadPart) / (double)freq.QuadPart;
		hip.valid = hs.valid && age < 0.1;
		hip.position = hs.position;
		hip.rotation = hs.rotation;
	}

	stay::Event ev = stayAligner.step(hmdTime, rawRotation, vecFromArray(rawPosition), hip);

	if (ev.jump)
	{
		if (ev.follow)
			RebaseDrift(ev.J);
		LOG("Stay Aligned: headset jump %.2f deg / %.1f cm (score %.0f, yaw after %.1f deg, recenter evidence %+.1f) -> %s",
			stay::Deg(ev.J.yaw), vecNorm(ev.J.t) * 100.0, ev.T, ev.yawAfterDeg, ev.lambda,
			ev.follow ? "followed (recenter)" : (ev.reverted ? "held, earlier hiccup reverted" : "held (hiccup)"));
	}
	if (ev.rescueChecked)
		LOG("Stay Aligned: alignment check after headset pause: hip mismatch %.1f cm, yaw mismatch %.1f deg, pose looked re-centred %s -> %s",
			ev.rescueTransMisM * 100.0, ev.rescueYawMisDeg, ev.rescueCanonical ? "yes" : "no",
			ev.rebase && ev.rebaseKind == 1 ? "re-aligned from the hip tracker" : "alignment kept");
	if (ev.rebase)
	{
		RebaseDrift(ev.K);
		if (ev.rebaseKind == 2)
			LOG("Stay Aligned: re-alignment settled (%.2f deg / %.1f cm folded in)", stay::Deg(ev.K.yaw), stay::NormH(ev.K.t) * 100.0);
	}

	const stay::Frame& c = stayAligner.correction();
	{
		std::lock_guard<std::mutex> lock(stayMutex);
		stayShared.active = true;
		stayShared.correction = c;
		stayShared.hipFound = hid < vr::k_unMaxTrackedDeviceCount;
		stayShared.bodyReady = stayAligner.bodyReady();
		stayShared.rescuing = stayAligner.inRescue() || stayAligner.waitingAfterGap();
		stayShared.recenters = stayAligner.recentersFollowed;
		stayShared.held = stayAligner.jumpsHeld;
		stayShared.rescues = stayAligner.rescues;
	}

	if (nowSeconds - stayLogTime > 60.0)
	{
		stayLogTime = nowSeconds;
		LOG("Stay Aligned: hip %s, body model %s, correction %.2f deg / %.1f cm (sigma %.2f deg), updates %d ok / %d rejected, recenters %u, hiccups held %u, re-alignments %u",
			hid < vr::k_unMaxTrackedDeviceCount ? (hip.valid ? "tracking" : "not tracking") : "none",
			stayAligner.bodyReady() ? "ready" : "learning", stay::Deg(c.yaw), stay::NormH(c.t) * 100.0, stayAligner.yawSigmaDeg(),
			stayAligner.accepted(), stayAligner.rejected(), stayAligner.recentersFollowed, stayAligner.jumpsHeld, stayAligner.rescues);
	}
}

bool ServerTrackedDeviceProvider::DetectHmdFrameJump(const vr::DriverPose_t& pose, double& jumpYaw, vr::HmdVector3d_t& jumpTranslation)
{
	vr::HmdQuaternion_t rotation = quaternionNormalize(pose.qWorldFromDriverRotation);
	vr::HmdVector3d_t translation = vecFromArray(pose.vecWorldFromDriverTranslation);

	auto& w = hmdFrame;
	if (!w.primed)
	{
		w.primed = true;
		w.rotation = rotation;
		w.translation = translation;
		return false;
	}

	vr::HmdQuaternion_t step = quaternionNormalize(rotation * quaternionConjugate(w.rotation));
	vr::HmdVector3d_t stepTranslation = vecSub(translation, quaternionRotateVector(step, w.translation));
	double angle = quaternionAngleRad(step);
	double distance = vecNorm(stepTranslation);

	w.rotation = rotation;
	w.translation = translation;

	if (angle < 0.25 * POSE_PI / 180.0 && distance < 0.003)
		return false;

	double tilt = quaternionAngleRad(quaternionNormalize(step * quaternionConjugate(quaternionProjectYaw(step))));
	if (tilt > 0.5 * POSE_PI / 180.0 || distance > 10.0)
		return false;

	jumpYaw = quaternionYawRad(quaternionProjectYaw(step));
	jumpTranslation = stepTranslation;
	w.jumps++;
	return true;
}

bool ServerTrackedDeviceProvider::DetectHmdKinematicJump(const vr::DriverPose_t& pose, const vr::HmdQuaternion_t& rawRotation, const double(&rawPosition)[3], double hmdTime)
{
	auto& k = hmdKinematics;
	vr::HmdVector3d_t position = vecFromArray(rawPosition);
	vr::HmdVector3d_t velocity = quaternionRotateVector(pose.qWorldFromDriverRotation, pose.vecVelocity);
	double angularSpeed = vecNorm(vecFromArray(pose.vecAngularVelocity));

	bool jump = false;
	double dt = hmdTime - k.time;
	if (k.primed && dt > 0.001 && dt < 0.05)
	{
		vr::HmdVector3d_t expected = vecAdd(k.position, vecScale(vecAdd(k.velocity, velocity), 0.5 * dt));
		double positionResidual = vecNorm(vecSub(position, expected));
		double angle = quaternionAngleRad(quaternionNormalize(rawRotation * quaternionConjugate(k.rotation)));
		double angleResidual = angle - 0.5 * (k.angularSpeed + angularSpeed) * dt;
		jump = positionResidual > 0.03 || angleResidual > 3.0 * POSE_PI / 180.0;
		if (jump && hmdTime - k.lastLog > 1.0)
		{
			k.lastLog = hmdTime;
			LOG("Headset pose jumped %.1f cm / %.1f deg beyond its own velocity (recenter or relocalization)", positionResidual * 100.0, (std::max)(0.0, angleResidual) * 180.0 / POSE_PI);
		}
	}

	k.primed = true;
	k.time = hmdTime;
	k.rotation = rawRotation;
	k.position = position;
	k.velocity = velocity;
	k.angularSpeed = angularSpeed;
	return jump;
}

void ServerTrackedDeviceProvider::CompensateLatency(uint32_t openVRID, vr::DriverPose_t& pose)
{
	auto& slot = predictors[openVRID];
	double tauPos = latencyTauPos.load();
	double tauRot = latencyTauRot.load();
	if (tauPos < 0.0 || tauRot < 0.0)
		return;
	if (!pose.poseIsValid || pose.result != vr::TrackingResult_Running_OK)
	{
		if (slot)
			slot->reset();
		return;
	}
	if (!slot)
		slot = std::make_unique<latency::Device>();

	const double hs = 0.020;
	tauPos = (std::min)(0.12, (std::max)(0.0, tauPos));
	tauRot = (std::min)(0.12, (std::max)(0.0, tauRot));

	LARGE_INTEGER now;
	QueryPerformanceCounter(&now);
	double t = QpcSeconds(now) + pose.poseTimeOffset;

	vr::HmdQuaternion_t q = quaternionNormalize(pose.qRotation);
	vr::HmdVector3d_t x = vecFromArray(pose.vecPosition);
	vr::HmdVector3d_t v = vecFromArray(pose.vecVelocity);
	if (velocityFrameDevice.load() == 1)
		v = quaternionRotateVector(q, v);

	const double strength = latencyStrength.load();
	vr::HmdVector3d_t dPos = slot->position.step(t, x, q, v, tauPos, hs);
	for (int i = 0; i < 3; i++)
		pose.vecPosition[i] += dPos.v[i] * strength;

	int angularFrame = angularFrameDevice.load();
	if (angularFrame >= 0)
	{
		vr::HmdVector3d_t w = vecFromArray(pose.vecAngularVelocity);
		if (angularFrame == 1)
			w = quaternionRotateVector(q, w);
		vr::HmdVector3d_t dRot = slot->rotation.step(t, x, q, w, tauRot, hs);
		pose.qRotation = quaternionNormalize(quaternionFromRotationVector(vecScale(dRot, strength)) * q);
	}

	auto& p = slot->position;
	auto& r = slot->rotation;
	if (t - slot->lastLog > 30.0 && p.errCount > 1000)
	{
		slot->lastLog = t;
		double pNo = std::sqrt(p.errWithout / p.errCount) * 1000.0, pWith = std::sqrt(p.errWith / p.errCount) * 1000.0;
		double rNo = r.errCount > 0 ? std::sqrt(r.errWithout / r.errCount) * 180.0 / POSE_PI : 0.0;
		double rWith = r.errCount > 0 ? std::sqrt(r.errWith / r.errCount) * 180.0 / POSE_PI : 0.0;
		LOG("Latency compensation device %u: position error %.1f -> %.1f mm (%+.0f %%), rotation error %.2f -> %.2f deg (%+.0f %%) at full strength, applied %.0f %%, tau pos %.0f / rot %.0f ms, learned lead %.0f ms",
			openVRID, pNo, pWith, pNo > 0.0 ? 100.0 * (pWith / pNo - 1.0) : 0.0,
			rNo, rWith, rNo > 0.0 ? 100.0 * (rWith / rNo - 1.0) : 0.0,
			strength * 100.0, tauPos * 1000.0, tauRot * 1000.0, p.rls.th[0] * 1000.0);
		p.errWithout = p.errWith = 0.0;
		p.errCount = 0;
		r.errWithout = r.errWith = 0.0;
		r.errCount = 0;
	}
}

void ServerTrackedDeviceProvider::StoreTrackerSample(const vr::DriverPose_t& pose)
{
	TrackerSample s;
	s.valid = true;
	s.poseIsValid = pose.poseIsValid;
	s.deviceIsConnected = pose.deviceIsConnected;
	s.result = pose.result;

	// Same math vrserver uses for mDeviceToAbsoluteTracking.
	s.rotation = quaternionNormalize(pose.qWorldFromDriverRotation * pose.qRotation * pose.qDriverFromHeadRotation);

	vr::HmdVector3d_t headLocal = quaternionRotateVector(pose.qRotation, pose.vecDriverFromHeadTranslation);
	double driverLocal[3] = {
		pose.vecPosition[0] + headLocal.v[0],
		pose.vecPosition[1] + headLocal.v[1],
		pose.vecPosition[2] + headLocal.v[2]
	};
	vr::HmdVector3d_t world = quaternionRotateVector(pose.qWorldFromDriverRotation, driverLocal);
	s.position[0] = world.v[0] + pose.vecWorldFromDriverTranslation[0];
	s.position[1] = world.v[1] + pose.vecWorldFromDriverTranslation[1];
	s.position[2] = world.v[2] + pose.vecWorldFromDriverTranslation[2];

	// Velocities come in driver space, rotate them into world space.
	vr::HmdVector3d_t vel = quaternionRotateVector(pose.qWorldFromDriverRotation, pose.vecVelocity);
	vr::HmdVector3d_t angVel = quaternionRotateVector(pose.qWorldFromDriverRotation, pose.vecAngularVelocity);
	vr::HmdVector3d_t accel = quaternionRotateVector(pose.qWorldFromDriverRotation, pose.vecAcceleration);
	vr::HmdQuaternion_t deviceToWorld = quaternionNormalize(pose.qWorldFromDriverRotation * pose.qRotation);
	vr::HmdVector3d_t velDevice = quaternionRotateVector(deviceToWorld, pose.vecVelocity);
	vr::HmdVector3d_t angVelDevice = quaternionRotateVector(deviceToWorld, pose.vecAngularVelocity);
	vr::HmdVector3d_t accelDevice = quaternionRotateVector(deviceToWorld, pose.vecAcceleration);
	s.poseTimeOffset = pose.poseTimeOffset;
	QueryPerformanceCounter(&s.time);
	double nominal = QpcSeconds(s.time) + s.poseTimeOffset;

	if (frames.primed)
	{
		double span = nominal - frames.time;
		if (span > 0.001 && span < 0.05)
		{
			vr::HmdVector3d_t omegaFd = vecScale(quaternionToRotationVector(s.rotation * quaternionConjugate(frames.rotation)), 1.0 / span);
			vr::HmdVector3d_t velFd = vecScale(vecSub(vecFromArray(s.position), frames.position), 1.0 / span);
			double on = vecDot(omegaFd, omegaFd);
			if (on > 0.25)
			{
				frames.angWorld += vecDot(omegaFd, angVel);
				frames.angDevice += vecDot(omegaFd, angVelDevice);
				frames.angNorm += on;
			}
			double vn = vecDot(velFd, velFd);
			if (vn > 0.09)
			{
				frames.velWorld += vecDot(velFd, vel);
				frames.velDevice += vecDot(velFd, velDevice);
				frames.velNorm += vn;
			}
			if (frames.angNorm > 500.0)
			{
				double w = frames.angWorld / frames.angNorm, d = frames.angDevice / frames.angNorm;
				bool device = d > w;
				if ((!frames.decidedAngular || device != frames.angularDevice) && std::fabs(d - w) > 0.2)
				{
					frames.angularDevice = device;
					frames.decidedAngular = true;
					LOG("Tracker angular velocity frame: %s (agreement world %.2f, device %.2f)", device ? "device" : "world", w, d);
				}
				frames.angWorld *= 0.5; frames.angDevice *= 0.5; frames.angNorm *= 0.5;
			}
			if (frames.velNorm > 100.0)
			{
				double w = frames.velWorld / frames.velNorm, d = frames.velDevice / frames.velNorm;
				bool device = d > w;
				if ((!frames.decidedVelocity || device != frames.velocityDevice) && std::fabs(d - w) > 0.2)
				{
					frames.velocityDevice = device;
					frames.decidedVelocity = true;
					LOG("Tracker velocity frame: %s (agreement world %.2f, device %.2f)", device ? "device" : "world", w, d);
				}
				frames.velWorld *= 0.5; frames.velDevice *= 0.5; frames.velNorm *= 0.5;
			}
		}
	}
	frames.primed = true;
	frames.time = nominal;
	frames.rotation = s.rotation;
	frames.position = vecFromArray(s.position);

	if (frames.angularDevice) angVel = angVelDevice;
	if (frames.velocityDevice) { vel = velDevice; accel = accelDevice; }
	angularFrameDevice.store(frames.decidedAngular ? (frames.angularDevice ? 1 : 0) : -1);
	velocityFrameDevice.store(frames.decidedVelocity ? (frames.velocityDevice ? 1 : 0) : -1);

	// Gain is the regression slope of a velocity difference onto the reported acceleration, so it is
	// the MSE-optimal shrinkage: 0 on drivers whose acceleration is noise, 1 where it is clean.
	auto& f = frames;
	vr::HmdVector3d_t accelUsed = { 0, 0, 0 };
	if (f.velCount >= FrameConvention::VelRing)
	{
		int oldest = f.velNext;
		double span = nominal - f.velHistoryTime[oldest];
		if (span > 0.01 && span < 0.1)
		{
			vr::HmdVector3d_t accelFd = vecScale(vecSub(vel, f.velHistory[oldest]), 1.0 / span);
			f.accNum += vecDot(accelFd, accel);
			f.accDen += vecDot(accel, accel);
			if (f.accDen > 500.0)
			{
				double gain = f.accNum / f.accDen;
				if (gain < 0.0) gain = 0.0;
				if (gain > 1.0) gain = 1.0;
				f.accGain = gain;
				f.accDecided = true;
				f.accNum *= 0.5;
				f.accDen *= 0.5;
			}
		}
	}
	if (f.accDecided)
		accelUsed = vecScale(accel, f.accGain);

	f.velHistory[f.velNext] = vel;
	f.velHistoryTime[f.velNext] = nominal;
	f.velNext = (f.velNext + 1) % FrameConvention::VelRing;
	if (f.velCount < FrameConvention::VelRing) f.velCount++;

	for (int i = 0; i < 3; i++)
	{
		s.velocity[i] = vel.v[i];
		s.angularVelocity[i] = angVel.v[i];
		s.acceleration[i] = accelUsed.v[i];
	}
	s.linSpeed = vecNorm(vel);
	s.angSpeed = vecNorm(angVel);

	vr::HmdVector3d_t headPoint = vecAdd(vecFromArray(s.position), quaternionRotateVector(s.rotation, hmdTracker.offsetTranslation));

	std::lock_guard<std::mutex> lock(trackerSampleMutex);
	trackerSample = s;
	clock.addTrackerPose(nominal, s.rotation, headPoint);
}

ServerTrackedDeviceProvider::TrackerSample ServerTrackedDeviceProvider::LoadTrackerSample()
{
	std::lock_guard<std::mutex> lock(trackerSampleMutex);
	return trackerSample;
}

void ServerTrackedDeviceProvider::NoteTrackerState(bool trackerOK, bool usingSlam, const vr::TrackedDevicePose_t& tp,
	double trackerYawDeg, bool relativeYawValid, double relativeYawDeg)
{
	auto& st = trackerState;

	LARGE_INTEGER now;
	QueryPerformanceCounter(&now);

	const char* source = hmdTracker.followSlam ? "SLAM (follow mode, lighthouse devices follow the HMD)"
		: (usingSlam ? "SLAM+drift" : (trackerOK ? "tracker" : (tp.bPoseIsValid ? "tracker (dead-reckoned, drift frozen)" : "none")));

	if (!st.primed)
	{
		st.primed = true;
		st.wasOK = trackerOK;
		st.wasFallback = usingSlam;
		st.lastResult = tp.eTrackingResult;
		st.lostAt = now;
		st.trackerYawAtLoss = trackerYawDeg;
		st.relativeYawAtLoss = relativeYawDeg;
		st.relativeYawAtLossValid = relativeYawValid;
		LOG("Head tracker: initial state result=%d poseValid=%d connected=%d source=%s", (int)tp.eTrackingResult, (int)tp.bPoseIsValid, (int)tp.bDeviceIsConnected, source);
		return;
	}

	if (trackerOK && !st.wasOK)
	{
		LARGE_INTEGER freq;
		QueryPerformanceFrequency(&freq);
		double lostFor = (now.QuadPart - st.lostAt.QuadPart) / (double)freq.QuadPart;
		double trackerDelta = wrapDeg(trackerYawDeg - st.trackerYawAtLoss);

		if (relativeYawValid && st.relativeYawAtLossValid)
		{
			// If the SLAM->tracker yaw delta stays non-zero, the lighthouse frame moved relative to the room.
			LOG("Head tracker: OK again after %.2f s (last result=%d), tracker yaw %.2f -> %.2f deg (delta %.2f), SLAM->tracker yaw %.2f -> %.2f deg (delta %.2f)",
				lostFor, (int)st.lastResult, st.trackerYawAtLoss, trackerYawDeg, trackerDelta,
				st.relativeYawAtLoss, relativeYawDeg, wrapDeg(relativeYawDeg - st.relativeYawAtLoss));
		}
		else
		{
			LOG("Head tracker: OK again after %.2f s (last result=%d), tracker yaw %.2f -> %.2f deg (delta %.2f)",
				lostFor, (int)st.lastResult, st.trackerYawAtLoss, trackerYawDeg, trackerDelta);
		}
	}
	else if (!trackerOK && st.wasOK)
	{
		st.lostAt = now;
		st.trackerYawAtLoss = trackerYawDeg;
		st.relativeYawAtLoss = relativeYawDeg;
		st.relativeYawAtLossValid = relativeYawValid;
		LOG("Head tracker: lost, result=%d poseValid=%d connected=%d, tracker yaw %.2f deg, SLAM->tracker yaw %.2f deg, head pose source now: %s",
			(int)tp.eTrackingResult, (int)tp.bPoseIsValid, (int)tp.bDeviceIsConnected, trackerYawDeg, relativeYawDeg, source);
	}
	else if (!trackerOK && (tp.eTrackingResult != st.lastResult || usingSlam != st.wasFallback))
	{
		LOG("Head tracker: still lost, result %d -> %d, poseValid=%d, head pose source: %s",
			(int)st.lastResult, (int)tp.eTrackingResult, (int)tp.bPoseIsValid, source);
	}

	st.wasOK = trackerOK;
	st.wasFallback = usingSlam;
	st.lastResult = tp.eTrackingResult;
}

void ServerTrackedDeviceProvider::KeepSmoothingOverBaseSwitch(uint32_t openVRID, const universe::Frame& frame, const vr::HmdVector3d_t& position, const vr::DriverPose_t& shown)
{
	auto& df = deviceFilters[openVRID];
	if (df.valid && universe::FrameDistance(frame, df.frame) > 1e-4)
	{
		double inDriver = vecNorm(vecSub(position, df.position));
		double inRoom = vecNorm(vecSub(universe::FrameApply(frame, position), universe::FrameApply(df.frame, df.position)));
		if (inDriver > inRoom)
		{
			vr::DriverPose_t before = {};
			before.qWorldFromDriverRotation = df.frame.q;
			for (int i = 0; i < 3; i++)
				before.vecWorldFromDriverTranslation[i] = df.frame.t.v[i];
			TransformReferencePose(openVRID, before);

			const universe::Frame shownBefore = { quaternionNormalize(before.qWorldFromDriverRotation), vecFromArray(before.vecWorldFromDriverTranslation) };
			const universe::Frame shownNow = { quaternionNormalize(shown.qWorldFromDriverRotation), vecFromArray(shown.vecWorldFromDriverTranslation) };
			const universe::Frame carry = universe::FrameMul(universe::FrameInv(shownNow), shownBefore);

			df.rotationFilter.carry(carry.q);
			df.translationFilter.carry(carry.q, carry.t);
			if (velocityFrameDevice.load() != 1)
			{
				df.velocityFilter.carry(carry.q);
				df.accelerationFilter.carry(carry.q);
			}
			if (angularFrameDevice.load() == 0)
			{
				df.angularVelocityFilter.carry(carry.q);
				df.angularAccelerationFilter.carry(carry.q);
			}
		}
	}
	df.frame = frame;
	df.position = position;
}

bool ServerTrackedDeviceProvider::HandleDevicePoseUpdated(uint32_t openVRID, vr::DriverPose_t& pose)
{
	if (openVRID >= vr::k_unMaxTrackedDeviceCount)
		return true;

	{
		LARGE_INTEGER probeNow;
		QueryPerformanceCounter(&probeNow);
		double probeSeconds = QpcSeconds(probeNow);
		universeProbe.onPose(openVRID, pose, probeSeconds, hmdTracker.hmdID);
		universe::Summary sum;
		if (openVRID == hmdTracker.hmdID && universeProbe.takeSummary(sum, probeSeconds))
			LOG("Universe probe (last minute): base station updates %u, base moves %u, device frame changes %u (universe jumps %u, reference switches %u of which inconsistent %u, unmatched %u), capture windows %u",
				sum.baseUpdates, sum.baseChanges, sum.frameChanges, sum.frameJumps, sum.referenceSwitches, sum.inconsistentSwitches, sum.unmatched, sum.events);
		if (openVRID != hmdTracker.hmdID && cameraExchange.recording.load(std::memory_order_relaxed) && cameraExchange.wanted.load(std::memory_order_relaxed)
			&& pose.poseIsValid && pose.deviceIsConnected && pose.result == vr::TrackingResult_Running_OK && probeSeconds - rawDeviceTime[openVRID] > 0.009)
		{
			rawDeviceTime[openVRID] = probeSeconds;
			camera::RawDevice d;
			d.id = openVRID;
			d.time = probeSeconds + pose.poseTimeOffset;
			d.frameRotation = pose.qWorldFromDriverRotation;
			d.frameShift = vecFromArray(pose.vecWorldFromDriverTranslation);
			d.rotation = pose.qRotation;
			d.position = vecFromArray(pose.vecPosition);
			d.velocity = vecFromArray(pose.vecVelocity);
			d.turnRate = vecFromArray(pose.vecAngularVelocity);
			cameraExchange.rawDevices.push(d);
		}
		universeLock.apply(openVRID, pose, probeSeconds, hmdTracker.hmdID);
		if (cameraMethod.load(std::memory_order_relaxed))
			stationLock.apply(openVRID, pose, probeSeconds, hmdTracker.hmdID);
	}

	const bool overrideEnabled = hmdTracker.enabled.load(std::memory_order_acquire);
	const bool followSlam = overrideEnabled && hmdTracker.followSlam;

	// Follow mode: stash the raw head tracker pose before any transform touches it.
	if (followSlam && openVRID == hmdTracker.trackerID)
		StoreTrackerSample(pose);

	if (IsReferenceDevice(openVRID))
	{
		TransformReferencePose(openVRID, pose);
		return true;
	}

	auto& tf = transforms[openVRID];
	if (tf.enabled)
	{
		const universe::Frame arrivedFrame = { quaternionNormalize(pose.qWorldFromDriverRotation), vecFromArray(pose.vecWorldFromDriverTranslation) };
		const vr::HmdVector3d_t arrivedPosition = vecFromArray(pose.vecPosition);

		if (cameraExchange.wanted.load(std::memory_order_relaxed) && pose.poseIsValid && pose.deviceIsConnected && pose.result == vr::TrackingResult_Running_OK)
		{
			LARGE_INTEGER now;
			QueryPerformanceCounter(&now);
			double seconds = QpcSeconds(now);
			if (seconds - cameraDeviceTime[openVRID] > 0.05)
			{
				cameraDeviceTime[openVRID] = seconds;
				vr::HmdVector3d_t world = vecAdd(quaternionRotateVector(arrivedFrame.q, arrivedPosition), arrivedFrame.t);
				cameraExchange.devices.push({ openVRID, seconds + pose.poseTimeOffset, { world.v[0], world.v[1], world.v[2] } });
			}
		}

		if (followSlam && openVRID != hmdTracker.trackerID && openVRID != hmdTracker.hmdID)
			CompensateLatency(openVRID, pose);
		const vr::HmdVector3d_t lead = vecSub(vecFromArray(pose.vecPosition), arrivedPosition);

		ApplyDeviceTransform(tf, pose);

		// Follow mode: move the calibrated lighthouse device into the headset's SLAM space.
		if (followSlam && drift.valid)
		{
			ApplyInverseDrift(pose);
			if (openVRID == stayHipID.load(std::memory_order_relaxed) && stayWanted.load(std::memory_order_relaxed))
				StoreHipSample(pose);
			ApplyStayAligned(pose);
		}
		const vr::HmdVector3d_t unsmoothed = vecFromArray(pose.vecPosition);

		if (deviceSmoothing.load(std::memory_order_relaxed) >= 0.5 && !(followSlam && openVRID == hmdTracker.trackerID))
		{
			auto& df = deviceFilters[openVRID];
			if (!pose.poseIsValid || pose.result != vr::TrackingResult_Running_OK)
				df.reset();
			else
			{
				KeepSmoothingOverBaseSwitch(openVRID, arrivedFrame, arrivedPosition, pose);
				double fdt = FilterStep(df.lastUpdate, df.valid);
				df.valid = true;
				pose.qRotation = df.rotationFilter.filter(pose.qRotation, fdt);
				vr::HmdVector3d_t smoothed = df.translationFilter.filter(vecFromArray(pose.vecPosition), fdt);
				vr::HmdVector3d_t vel = df.velocityFilter.filter(vecFromArray(pose.vecVelocity), fdt);
				vr::HmdVector3d_t angVel = df.angularVelocityFilter.filter(vecFromArray(pose.vecAngularVelocity), fdt);
				vr::HmdVector3d_t acc = df.accelerationFilter.filter(vecFromArray(pose.vecAcceleration), fdt);
				vr::HmdVector3d_t angAcc = df.angularAccelerationFilter.filter(vecFromArray(pose.vecAngularAcceleration), fdt);
				for (int i = 0; i < 3; i++)
				{
					pose.vecPosition[i] = smoothed.v[i];
					pose.vecVelocity[i] = vel.v[i];
					pose.vecAngularVelocity[i] = angVel.v[i];
					pose.vecAcceleration[i] = acc.v[i];
					pose.vecAngularAcceleration[i] = angAcc.v[i];
				}
			}
		}

		if (motionTap.wants(openVRID) && pose.poseIsValid && pose.deviceIsConnected && pose.result == vr::TrackingResult_Running_OK)
		{
			const vr::HmdVector3d_t origin = vecFromArray(pose.vecWorldFromDriverTranslation);
			motionTap.push(openVRID, QpcSeconds(),
				vecAdd(quaternionRotateVector(pose.qWorldFromDriverRotation, vecSub(unsmoothed, lead)), origin),
				vecAdd(quaternionRotateVector(pose.qWorldFromDriverRotation, vecFromArray(pose.vecPosition)), origin));
		}
	}

	// Alignment is unaffected, it reads the raw sample stashed above.
	if (followSlam && hmdTracker.hideHeadTracker && openVRID == hmdTracker.trackerID)
	{
		const vr::HmdVector3d_t parked = { 0.0, 9001.0, 0.0 };
		vr::HmdVector3d_t local = quaternionRotateVector(
			quaternionConjugate(quaternionNormalize(pose.qWorldFromDriverRotation)),
			vecSub(parked, vecFromArray(pose.vecWorldFromDriverTranslation)));
		local = vecSub(local, quaternionRotateVector(pose.qRotation, pose.vecDriverFromHeadTranslation));

		for (int i = 0; i < 3; i++)
		{
			pose.vecPosition[i] = local.v[i];
			pose.vecVelocity[i] = 0.0;
			pose.vecAcceleration[i] = 0.0;
			pose.vecAngularVelocity[i] = 0.0;
			pose.vecAngularAcceleration[i] = 0.0;
		}
	}

	if (overrideEnabled)
	{
		if (openVRID == hmdTracker.hmdID)
		{
			bool rawValid = pose.poseIsValid && pose.deviceIsConnected && pose.result == vr::TrackingResult_Running_OK;
			vr::HmdQuaternion_t rawRotation = { 1, 0, 0, 0 };
			double rawPosition[3] = { 0, 0, 0 };
			if (rawValid)
			{
				rawRotation = quaternionNormalize(pose.qWorldFromDriverRotation * pose.qRotation * pose.qDriverFromHeadRotation);

				vr::HmdVector3d_t headLocal = quaternionRotateVector(pose.qRotation, pose.vecDriverFromHeadTranslation);
				double driverLocal[3] = {
					pose.vecPosition[0] + headLocal.v[0],
					pose.vecPosition[1] + headLocal.v[1],
					pose.vecPosition[2] + headLocal.v[2]
				};
				vr::HmdVector3d_t world = quaternionRotateVector(pose.qWorldFromDriverRotation, driverLocal);
				rawPosition[0] = world.v[0] + pose.vecWorldFromDriverTranslation[0];
				rawPosition[1] = world.v[1] + pose.vecWorldFromDriverTranslation[1];
				rawPosition[2] = world.v[2] + pose.vecWorldFromDriverTranslation[2];
			}

			if (followSlam)
			{
				// Follow mode: headset pose stays untouched, we only measure the drift here.
				TrackerSample ts = LoadTrackerSample();

				LARGE_INTEGER now, freq;
				QueryPerformanceCounter(&now);
				QueryPerformanceFrequency(&freq);
				double age = ts.valid ? (now.QuadPart - ts.time.QuadPart) / (double)freq.QuadPart : 1e9;
				double nowSeconds = now.QuadPart / (double)freq.QuadPart;
				double hmdTime = nowSeconds + pose.poseTimeOffset;
				bool freshPose = !rawValid || lastHmdTime < 0.0 || hmdTime - lastHmdTime > 0.001;
				if (rawValid)
				{
					// Before the pose enters the clock series, a step there reads as a velocity spike.
					double jumpYaw = 0.0;
					vr::HmdVector3d_t jumpTranslation = { 0, 0, 0 };
					const bool kinematicJump = freshPose && DetectHmdKinematicJump(pose, rawRotation, rawPosition, hmdTime);
					const bool frameJump = DetectHmdFrameJump(pose, jumpYaw, jumpTranslation);
					if (kinematicJump)
						lastHmdJumpTime = nowSeconds;
					if (frameJump && cameraExchange.wanted.load(std::memory_order_relaxed))
						cameraWatch.shift({ quaternionFromYaw(jumpYaw), jumpTranslation, 1.0 },
							[&](const camera::WorldJump& jump) { CameraJump(jump); },
							[&](const camera::JumpWatch::Pose& last) { CameraPose(last); });
					if (frameJump)
					{
						lastHmdJumpTime = nowSeconds;
						clock.noteHmdDiscontinuity();

						if (drift.valid)
						{
							drift.estimator.rebase(jumpYaw, jumpTranslation, SlamToCorrectedScale());
							drift.rotation = quaternionNormalize(worldTilt * drift.estimator.rotation());
							drift.translation = quaternionRotateVector(worldTilt, drift.estimator.translation);

							// Its sums are built from raw poses, which are now in a different frame.
							refine.clearSums();

							driftLog.yawDeg = quaternionYawDeg(drift.rotation);
							driftLog.translation = drift.translation;
						}
						if (stayRunning)
							stayAligner.externalShift(hmdTime, stay::Frame{ jumpYaw, jumpTranslation });
					}

					if (freshPose)
						CameraStep(hmdTime, rawRotation, vecFromArray(rawPosition));
					if (freshPose && hmdTracker.trackerID >= vr::k_unMaxTrackedDeviceCount && !cameraMethod.load(std::memory_order_relaxed))
						StayAlignedStep(nowSeconds, hmdTime, rawRotation, rawPosition);

					clock.addHmdPose(hmdTime, rawRotation, vecFromArray(rawPosition));
					lastHmdTime = hmdTime;
				}
				CorrectHeadsetWorld(pose);

				const bool trackerHasPose = ts.valid && age < 0.25 && ts.deviceIsConnected && ts.poseIsValid;
				const bool trackerOK = trackerHasPose && ts.result == vr::TrackingResult_Running_OK;

				vr::TrackedDevicePose_t tpLog = {};
				tpLog.bPoseIsValid = trackerHasPose;
				tpLog.bDeviceIsConnected = ts.valid && ts.deviceIsConnected;
				tpLog.eTrackingResult = ts.valid ? ts.result : vr::TrackingResult_Uninitialized;

				double relativeYaw = drift.valid ? quaternionYawDeg(drift.rotation) : 0.0;
				bool relativeYawValid = drift.valid;

				if (!trackerOK)
				{
					if (!reacquire.lost)
					{
						reacquire.lost = true;
						reacquire.lossStart = nowSeconds;
					}
					trackerNotOKTime = nowSeconds;
				}
				else if (reacquire.lost)
				{
					reacquire.lost = false;
					double loss = nowSeconds - reacquire.lossStart;
					reacquire.hold = (std::min)(2.0, (std::max)(0.45, 1.5 * loss));
					reacquire.waived = lastHmdJumpTime >= reacquire.lossStart - 0.5;
				}

				if (trackerOK && rawValid && freshPose)
				{
					// Predict the tracker sample to the headset pose's time (reported offsets + learned tau),
					// otherwise head motion leaks into the drift as speed x time gap.
					double dtBase = (pose.poseTimeOffset) - (ts.poseTimeOffset - age);
					auto clampAlign = [](double v) { return v > 0.30 ? 0.30 : (v < -0.10 ? -0.10 : v); };
					double tauRotNow = clock.tauRot() + tauRotTrim;
					double tauPosNow = clock.pos.primed ? clock.tauPos() : tauRotNow;
					double dtAlignRot = clampAlign(dtBase + tauRotNow);
					double dtAlignPos = clampAlign(dtBase + tauPosNow);

					vr::HmdQuaternion_t sampleRotation = quaternionNormalize(quaternionFromAngularVelocity(ts.angularVelocity, dtAlignRot) * ts.rotation);

					// s = u*t + a*t^2/2, already shrunk by the measured gain.
					vr::HmdVector3d_t secondOrder = vecScale(vecFromArray(ts.acceleration), 0.5 * dtAlignPos * dtAlignPos);
					double secondOrderNorm = vecNorm(secondOrder);
					if (secondOrderNorm > 0.05)
						secondOrder = vecScale(secondOrder, 0.05 / secondOrderNorm);

					double samplePosition[3] = {
						ts.position[0] + ts.velocity[0] * dtAlignPos + secondOrder.v[0],
						ts.position[1] + ts.velocity[1] * dtAlignPos + secondOrder.v[1],
						ts.position[2] + ts.velocity[2] * dtAlignPos + secondOrder.v[2]
					};

					vr::HmdQuaternion_t trackerRefRotation = quaternionNormalize(hmdTracker.calibrationRotation * sampleRotation);
					vr::HmdVector3d_t trackerRefPosition = quaternionRotateVector(hmdTracker.calibrationRotation, samplePosition);
					trackerRefPosition.v[0] += hmdTracker.calibrationTranslation.v[0];
					trackerRefPosition.v[1] += hmdTracker.calibrationTranslation.v[1];
					trackerRefPosition.v[2] += hmdTracker.calibrationTranslation.v[2];

					vr::HmdQuaternion_t headRotationBase = quaternionNormalize(trackerRefRotation * hmdTracker.offsetRotation);
					vr::HmdVector3d_t headPositionBase = vecAdd(trackerRefPosition, quaternionRotateVector(trackerRefRotation, hmdTracker.offsetTranslation));
					vr::HmdQuaternion_t headRotation = quaternionNormalize(trackerRefRotation * effective.rotation);
					vr::HmdVector3d_t headPositionVec = vecAdd(trackerRefPosition, quaternionRotateVector(trackerRefRotation, effective.translation));
					double headPosition[3] = { headPositionVec.v[0], headPositionVec.v[1], headPositionVec.v[2] };

					vr::HmdQuaternion_t instRot = quaternionProjectYaw(quaternionNormalize(headRotation * quaternionConjugate(rawRotation)));
					relativeYaw = quaternionYawDeg(instRot);
					relativeYawValid = true;

					if (clock.due(nowSeconds))
					{
						bool updated;
						{
							std::lock_guard<std::mutex> lock(trackerSampleMutex);
							updated = clock.solve(nowSeconds);
						}
						latencyTauRot.store(clock.rot.primed ? clock.tauRot() + tauRotTrim : -1.0);
						latencyTauPos.store(clock.pos.primed ? clock.tauPos() : -1.0);
						if (updated && nowSeconds - clockLogTime > 10.0)
						{
							clockLogTime = nowSeconds;
							LOG("Clock alignment: rot %.1f ms (found %.1f, corr %.2f), pos %.1f ms (found %.1f, corr %.2f)",
								clock.tauRot() * 1000.0, clock.rot.lastFound * 1000.0, clock.rot.lastCorrelation,
								clock.tauPos() * 1000.0, clock.pos.lastFound * 1000.0, clock.pos.lastCorrelation);
						}
					}

					double sinceNotOK = nowSeconds - trackerNotOKTime;
					double fReacquire = 1.0;
					if (!reacquire.waived && lastHmdJumpTime < trackerNotOKTime - 0.5 && reacquire.hold > 0.0)
						fReacquire = sinceNotOK < reacquire.hold ? 0.0 : (std::min)(1.0, (sinceNotOK - reacquire.hold) / reacquire.hold);

					vr::HmdVector3d_t headFwd = quaternionRotateVector(rawRotation, { 0.0, 0.0, -1.0 });
					double horizontal = std::sqrt(headFwd.v[0] * headFwd.v[0] + headFwd.v[2] * headFwd.v[2]);
					double fPitch = (horizontal - 0.26) / (0.70 - 0.26);
					if (fPitch < 0.15) fPitch = 0.15;
					if (fPitch > 1.0) fPitch = 1.0;

					double fStable = drift.estimator.unstable() ? 0.1 : 1.0;
					double quality = fPitch * fReacquire * fStable;

					int trust = quality >= 0.5 ? 0 : (drift.estimator.unstable() ? 2 : 1);
					if (trust != measurementTrustState && nowSeconds - trustLogTime > 2.0)
					{
						trustLogTime = nowSeconds;
						measurementTrustState = trust;
						double pitchDeg = std::atan2(headFwd.v[1], horizontal) * 180.0 / POSE_PI;
						if (trust == 0)
							LOG("Measurement trust restored (head pitch %+.0f deg)", pitchDeg);
						else
							LOG("Measurement trust reduced: %s (head pitch %+.0f deg, tracker reacquired %.1f s ago, quality %.2f) - alignment holds instead of following",
								trust == 2 ? "measurement unstable" : "weak geometry", pitchDeg, sinceNotOK, quality);
					}

					double confidence = drift.valid ? DriftSampleConfidence(ts.linSpeed, ts.angSpeed) * quality : 1.0;
					const double maxLinSpeed = 2.75;
					const double maxAngSpeed = 3.5;
					const bool usable = age <= 0.05 && (!drift.valid || (ts.linSpeed < maxLinSpeed && ts.angSpeed < maxAngSpeed));
					if (usable)
						UpdateDrift(headRotation, headPosition, rawRotation, rawPosition, confidence, quality);

					if (usable && drift.valid && drift.estimator.weightSum >= 1.0)
					{
						vr::HmdVector3d_t angVelCal = quaternionRotateVector(hmdTracker.calibrationRotation, ts.angularVelocity);
						double omegaYaw = angVelCal.v[1];
						if (quality > 0.5 && std::fabs(omegaYaw) > 1.0)
						{
							double r = wrapRad(quaternionYawRad(instRot) - drift.estimator.yaw);
							if (std::fabs(r) < 0.35)
							{
								residualDiag.yawNum += omegaYaw * r;
								residualDiag.yawDen += omegaYaw * omegaYaw;
								residualDiag.yawFrames++;
							}
						}
						vr::HmdVector3d_t headVel = quaternionRotateVector(hmdTracker.calibrationRotation, ts.velocity);
						double speed = vecNorm(headVel);
						if (quality > 0.5 && speed > 0.5)
						{
							vr::HmdVector3d_t predicted = vecAdd(quaternionRotateVector(drift.rotation, vecScale(vecFromArray(rawPosition), SlamToCorrectedScale())), drift.translation);
							vr::HmdVector3d_t e = vecSub(headPositionVec, predicted);
							if (vecNorm(e) < 0.3)
							{
								residualDiag.posNum += vecDot(e, headVel);
								residualDiag.posDen += speed * speed;
								residualDiag.posFrames++;
							}
						}
						if (nowSeconds - residualDiag.lastLog > 10.0 && (residualDiag.yawFrames > 30 || residualDiag.posFrames > 30))
						{
							double yawSlope = residualDiag.yawDen > 0.0 ? residualDiag.yawNum / residualDiag.yawDen : 0.0;
							if (residualDiag.yawFrames >= 50)
							{
								tauRotTrim -= 0.3 * yawSlope;
								if (tauRotTrim > 0.025) tauRotTrim = 0.025;
								if (tauRotTrim < -0.025) tauRotTrim = -0.025;
							}
							LOG("Alignment residual: yaw slope %+.1f ms (%d frames), position slope %+.1f ms (%d frames), tau rot %.1f / pos %.1f ms, trim %+.1f ms",
								yawSlope * 1000.0, residualDiag.yawFrames,
								residualDiag.posDen > 0.0 ? residualDiag.posNum / residualDiag.posDen * 1000.0 : 0.0, residualDiag.posFrames,
								clock.tauRot() * 1000.0, clock.tauPos() * 1000.0, tauRotTrim * 1000.0);
							residualDiag.reset();
							residualDiag.lastLog = nowSeconds;
						}

						if (confidence > 0.5)
						{
							vr::HmdVector3d_t predictedHead = vecAdd(quaternionRotateVector(drift.rotation, vecScale(vecFromArray(rawPosition), SlamToCorrectedScale())), drift.translation);
							vr::HmdVector3d_t residualWorld = vecSub(headPositionVec, predictedHead);
							if (vecNorm(residualWorld) < 0.2)
							{
								vr::HmdVector3d_t residualHead = quaternionRotateVector(quaternionConjugate(rawRotation), quaternionRotateVector(quaternionConjugate(drift.rotation), residualWorld));
								double headYaw = quaternionYawRad(rawRotation);
								int bin = (int)std::floor((headYaw + POSE_PI) / (2.0 * POSE_PI) * YawBins::Count);
								if (bin < 0) bin = 0;
								if (bin >= YawBins::Count) bin = YawBins::Count - 1;
								for (int k = 0; k < 3; k++)
								{
									yawBins.sumWorld[bin][k] += residualWorld.v[k];
									yawBins.sumHead[bin][k] += residualHead.v[k];
									yawBins.sumMeas[bin][k] += residualWorld.v[k] + drift.translation.v[k];
								}
								yawBins.frames[bin]++;
							}
							if (nowSeconds - yawBins.lastLog > 60.0)
							{
								yawBins.lastLog = nowSeconds;
								char line[1024];
								int used = std::snprintf(line, sizeof line, "Head residual by yaw (world mm / head mm, n):");
								for (int i = 0; i < YawBins::Count && used < (int)sizeof line - 1; i++)
								{
									int n = yawBins.frames[i];
									if (n < 30)
										used += std::snprintf(line + used, sizeof line - used, " [%d: -]", i * 45 - 180);
									else
										used += std::snprintf(line + used, sizeof line - used, " [%d: %.0f,%.0f,%.0f / %.0f,%.0f,%.0f n%d]", i * 45 - 180,
											yawBins.sumWorld[i][0] / n * 1000.0, yawBins.sumWorld[i][1] / n * 1000.0, yawBins.sumWorld[i][2] / n * 1000.0,
											yawBins.sumHead[i][0] / n * 1000.0, yawBins.sumHead[i][1] / n * 1000.0, yawBins.sumHead[i][2] / n * 1000.0, n);
								}
								LOG("%s", line);
								double totalMeas[3] = { 0.0, 0.0, 0.0 };
								long totalFrames = 0;
								for (int i = 0; i < YawBins::Count; i++)
								{
									if (yawBins.frames[i] < 30) continue;
									totalFrames += yawBins.frames[i];
									for (int k = 0; k < 3; k++) totalMeas[k] += yawBins.sumMeas[i][k];
								}
								if (totalFrames > 0)
								{
									double meanMeas[3] = { totalMeas[0] / totalFrames, totalMeas[1] / totalFrames, totalMeas[2] / totalFrames };
									used = std::snprintf(line, sizeof line, "Head measurement offset by yaw (mm vs mean):");
									for (int i = 0; i < YawBins::Count && used < (int)sizeof line - 1; i++)
									{
										int n = yawBins.frames[i];
										if (n < 30)
											used += std::snprintf(line + used, sizeof line - used, " [%d: -]", i * 45 - 180);
										else
											used += std::snprintf(line + used, sizeof line - used, " [%d: %.0f,%.0f,%.0f]", i * 45 - 180,
												(yawBins.sumMeas[i][0] / n - meanMeas[0]) * 1000.0,
												(yawBins.sumMeas[i][1] / n - meanMeas[1]) * 1000.0,
												(yawBins.sumMeas[i][2] / n - meanMeas[2]) * 1000.0);
									}
									LOG("%s", line);
								}
								yawBins.reset();
							}
						}
					}

					double dtRefine = FilterStep(refineLast, refinePrimed);
					refinePrimed = true;
					bool refineTauMoved = std::fabs(tauRotNow - refineTauRot) > 0.015 || std::fabs(tauPosNow - refineTauPos) > 0.015;
					if (refine.weight() > 0.0 && refineTauMoved)
					{
						if (refineTauMovedSince < 0.0)
							refineTauMovedSince = nowSeconds;
						else if (nowSeconds - refineTauMovedSince > 10.0)
						{
							LOG("Mount refinement restarted, time alignment moved (rot %.1f -> %.1f ms, pos %.1f -> %.1f ms)",
								refineTauRot * 1000.0, tauRotNow * 1000.0, refineTauPos * 1000.0, tauPosNow * 1000.0);
							refine.clearSums();
							refineTauMovedSince = -1.0;
						}
					}
					else
						refineTauMovedSince = -1.0;
					if (refine.weight() <= 0.0)
					{
						refineTauRot = tauRotNow;
						refineTauPos = tauPosNow;
					}
					if (usable && drift.valid && confidence > 0.5 && clock.rot.primed && clock.pos.primed)
					{
						vr::HmdQuaternion_t invTiltRef = quaternionConjugate(worldTilt);
						refine.add(quaternionNormalize(invTiltRef * headRotationBase), quaternionRotateVector(invTiltRef, headPositionBase), rawRotation, vecFromArray(rawPosition), drift.estimator.yaw, SlamToCorrectedScaleBase(), confidence * dtRefine);
						align::MountRefiner::Delta applied;
						if (refine.evaluate(applied))
						{
							double scaleBefore = SlamToCorrectedScale();
							bool changed = vecNorm(applied.rotation) > 0.0 || vecNorm(applied.translation) > 0.0 || applied.scale != 0.0;
							if (vecNorm(applied.tilt) > 0.0)
							{
								vr::HmdQuaternion_t stepQ = quaternionFromRotationVector(applied.tilt);
								worldTilt = quaternionNormalize(worldTilt * stepQ);
								tiltStepsSession++;
								drift.estimator.absorbTiltStep(stepQ);
								drift.rotation = quaternionNormalize(worldTilt * drift.estimator.rotation());
								drift.translation = quaternionRotateVector(worldTilt, drift.estimator.translation);
								refine.clearSums();
								vr::HmdVector3d_t tiltTotal = quaternionToRotationVector(worldTilt);
								LOG("World tilt refined: step (%.3f, %.3f) deg, total (%.3f, %.3f) deg = %.3f deg, holdout rms %.3f -> %.3f deg, obs (%.2f, %.2f)",
									applied.tilt.v[0] * 180.0 / POSE_PI, applied.tilt.v[2] * 180.0 / POSE_PI,
									tiltTotal.v[0] * 180.0 / POSE_PI, tiltTotal.v[2] * 180.0 / POSE_PI,
									quaternionAngleRad(worldTilt) * 180.0 / POSE_PI,
									refine.lastTiltBefore * 180.0 / POSE_PI, refine.lastTiltAfter * 180.0 / POSE_PI,
									refine.obsTilt[0], refine.obsTilt[1]);
							}
							if (changed)
							{
								drift.estimator.absorbRefinement(applied.rotation, applied.translation, applied.scale, rawRotation, vecFromArray(rawPosition), headRotationBase, SlamToCorrectedScaleBase(), scaleBefore);
								UpdateEffectiveOffsets();
							}

							bool was = mount.suspected;
							mount.suspected = refine.suspected;
							mount.tiltDeg = refine.rotationAngle() * 180.0 / POSE_PI;
							mount.translationDeviation = refine.translationDistance();
							if (was != mount.suspected)
								LOG("Mount check: %s (solution wants %.2f deg, %.1f cm)", mount.suspected ? "tracker may have moved on the headset" : "back to normal",
									vecNorm(refine.solvedRotation) * 180.0 / POSE_PI, vecNorm(refine.solvedTranslation) * 100.0);

							if (refine.lastHadReference)
								LOG("Mount refinement block %u: translation rms %.1f -> %.1f mm (%s), rotation %.2f -> %.2f deg (%s), solved (%.1f, %.1f, %.1f) mm / (%.2f, %.2f, %.2f) deg / %+.3f %%, applied total (%.1f, %.1f, %.1f) mm / (%.2f, %.2f, %.2f) deg / scale %+.3f %%, obs (%.2f, %.2f, %.2f | %.2f, %.2f, %.2f | %.2f m2), tilt cand (%.2f, %.2f) deg %s obs (%.2f, %.2f)",
									refine.solves, refine.lastRmsBefore * 1000.0, refine.lastRmsAfter * 1000.0, refine.lastAcceptedTranslation ? "accepted" : "rejected",
									refine.lastRotBefore * 180.0 / POSE_PI, refine.lastRotAfter * 180.0 / POSE_PI, refine.lastAcceptedRotation ? "accepted" : "rejected",
									refine.solvedTranslation.v[0] * 1000.0, refine.solvedTranslation.v[1] * 1000.0, refine.solvedTranslation.v[2] * 1000.0,
									refine.solvedRotation.v[0] * 180.0 / POSE_PI, refine.solvedRotation.v[1] * 180.0 / POSE_PI, refine.solvedRotation.v[2] * 180.0 / POSE_PI,
									refine.solvedScale * 100.0,
									refine.translation.v[0] * 1000.0, refine.translation.v[1] * 1000.0, refine.translation.v[2] * 1000.0,
									refine.rotation.v[0] * 180.0 / POSE_PI, refine.rotation.v[1] * 180.0 / POSE_PI, refine.rotation.v[2] * 180.0 / POSE_PI,
									refine.scale * 100.0,
									refine.obsTranslation[0], refine.obsTranslation[1], refine.obsTranslation[2],
									refine.obsRotation[0], refine.obsRotation[1], refine.obsRotation[2], refine.obsScale,
									refine.solvedTilt.v[0] * 180.0 / POSE_PI, refine.solvedTilt.v[2] * 180.0 / POSE_PI,
									refine.lastAcceptedTilt ? "applied" : "held",
									refine.obsTilt[0], refine.obsTilt[1]);
							else
								LOG("Mount refinement block %u: reference block collected, obs (%.2f, %.2f, %.2f | %.2f, %.2f, %.2f | %.2f m2), tilt obs (%.2f, %.2f)", refine.solves,
									refine.obsTranslation[0], refine.obsTranslation[1], refine.obsTranslation[2],
									refine.obsRotation[0], refine.obsRotation[1], refine.obsRotation[2], refine.obsScale,
									refine.obsTilt[0], refine.obsTilt[1]);
						}
					}
				}

				NoteTrackerState(trackerOK, true, tpLog, quaternionYawDeg(ts.rotation), relativeYawValid, relativeYaw);
				return true;
			}

			vr::PropertyContainerHandle_t container = vr::VRProperties()->TrackedDeviceToPropertyContainer(openVRID);

			float displayFrequency = vr::VRProperties()->GetFloatProperty(container, vr::Prop_DisplayFrequency_Float);
			if (!(displayFrequency > 0.0f))
				displayFrequency = 90.0f;

			vr::TrackedDevicePose_t poses[vr::k_unMaxTrackedDeviceCount];
			vr::VRServerDriverHost()->GetRawTrackedDevicePoses((float)((1.0 / displayFrequency) * hmdTracker.predictionTime), poses, vr::k_unMaxTrackedDeviceCount);

			vr::TrackedDevicePose_t tp = {};
			if (hmdTracker.trackerID < vr::k_unMaxTrackedDeviceCount)
				tp = poses[hmdTracker.trackerID];

			// Lighthouse keeps bPoseIsValid true while dead-reckoning on the IMU (OutOfRange),
			// only Running_OK is a real optical pose.
			const bool trackerHasPose = tp.bDeviceIsConnected && tp.bPoseIsValid;
			const bool trackerOK = trackerHasPose && tp.eTrackingResult == vr::TrackingResult_Running_OK;
			const bool slamAvailable = hmdTracker.slamFallback && drift.valid && rawValid;
			// Dead-reckoned poses only when there's no SLAM fallback.
			const bool useTracker = trackerOK || (trackerHasPose && !slamAvailable);

			vr::HmdQuaternion_t trackerQuat = HmdQuaternion_FromMatrix(tp.mDeviceToAbsoluteTracking);

			if (useTracker)
			{
				vr::HmdQuaternion_t trackerRefRotation = quaternionNormalize(hmdTracker.calibrationRotation * trackerQuat);

				vr::HmdVector3d_t filteredTrackerPos = trackerFilter.translation.update({
					tp.mDeviceToAbsoluteTracking.m[0][3],
					tp.mDeviceToAbsoluteTracking.m[1][3],
					tp.mDeviceToAbsoluteTracking.m[2][3]
				});
				double trackerPos[3] = {
					filteredTrackerPos.v[0],
					filteredTrackerPos.v[1],
					filteredTrackerPos.v[2]
				};

				vr::HmdVector3d_t trackerRefPosition = quaternionRotateVector(hmdTracker.calibrationRotation, trackerPos);

				trackerRefPosition.v[0] += hmdTracker.calibrationTranslation.v[0];
				trackerRefPosition.v[1] += hmdTracker.calibrationTranslation.v[1];
				trackerRefPosition.v[2] += hmdTracker.calibrationTranslation.v[2];

				vr::HmdQuaternion_t hmdRotation = quaternionNormalize(trackerRefRotation * hmdTracker.offsetRotation);
				vr::HmdVector3d_t offset = quaternionRotateVector(trackerRefRotation, hmdTracker.offsetTranslation.v);

				pose.qWorldFromDriverRotation = { 1, 0, 0, 0 };
				pose.vecWorldFromDriverTranslation[0] = 0;
				pose.vecWorldFromDriverTranslation[1] = 0;
				pose.vecWorldFromDriverTranslation[2] = 0;

				pose.qDriverFromHeadRotation = { 1, 0, 0, 0 };
				pose.vecDriverFromHeadTranslation[0] = 0;
				pose.vecDriverFromHeadTranslation[1] = 0;
				pose.vecDriverFromHeadTranslation[2] = 0;

				pose.qRotation = hmdRotation;
				pose.vecPosition[0] = trackerRefPosition.v[0] + offset.v[0];
				pose.vecPosition[1] = trackerRefPosition.v[1] + offset.v[1];
				pose.vecPosition[2] = trackerRefPosition.v[2] + offset.v[2];

				if (headFilter.enabled)
				{
					double dt = FilterStep(headFilter.lastUpdate, headFilter.valid);
					headFilter.valid = true;

					pose.qRotation = headFilter.rotationFilter.filter(pose.qRotation, dt);

					vr::HmdVector3d_t headPos = headFilter.translationFilter.filter(
						{ pose.vecPosition[0], pose.vecPosition[1], pose.vecPosition[2] }, dt);
					pose.vecPosition[0] = headPos.v[0];
					pose.vecPosition[1] = headPos.v[1];
					pose.vecPosition[2] = headPos.v[2];
				}

				double trackerVel[3] = {
					tp.vVelocity.v[0],
					tp.vVelocity.v[1],
					tp.vVelocity.v[2]
				};

				double trackerAngVel[3] = {
					tp.vAngularVelocity.v[0],
					tp.vAngularVelocity.v[1],
					tp.vAngularVelocity.v[2]
				};

				vr::HmdVector3d_t vel = quaternionRotateVector(hmdTracker.calibrationRotation, trackerVel);
				vel.v[0] *= hmdTracker.calibrationScale;
				vel.v[1] *= hmdTracker.calibrationScale;
				vel.v[2] *= hmdTracker.calibrationScale;

				double dtAng = FilterStep(headVel.lastUpdate, headVel.valid);
				vr::HmdVector3d_t headAngVel = { 0, 0, 0 };
				if (headVel.valid)
					headAngVel = headVel.filter.filter(quaternionAngularVelocity(pose.qRotation, headVel.prevRotation, dtAng), dtAng);
				headVel.prevRotation = pose.qRotation;
				headVel.valid = true;

				vr::HmdVector3d_t tangential = {
					headAngVel.v[1] * offset.v[2] - headAngVel.v[2] * offset.v[1],
					headAngVel.v[2] * offset.v[0] - headAngVel.v[0] * offset.v[2],
					headAngVel.v[0] * offset.v[1] - headAngVel.v[1] * offset.v[0]
				};

				for (int i = 0; i < 3; i++)
				{
					pose.vecVelocity[i] = vel.v[i] + tangential.v[i];
					pose.vecAngularVelocity[i] = hmdTracker.enableAngularVelocity ? headAngVel.v[i] : 0.0;
				}

				pose.poseIsValid = true;
				pose.deviceIsConnected = true;
				// Report the real tracking state.
				pose.result = trackerOK ? vr::TrackingResult_Running_OK : tp.eTrackingResult;
				pose.shouldApplyHeadModel = false;
				pose.poseTimeOffset = 0;

				// Log state transitions with the current SLAM->tracker yaw.
				double relativeYaw = drift.valid ? quaternionYawDeg(drift.rotation) : 0.0;
				bool relativeYawValid = drift.valid;
				if (trackerOK && rawValid)
				{
					relativeYaw = quaternionYawDeg(quaternionProjectYaw(quaternionNormalize(pose.qRotation * quaternionConjugate(rawRotation))));
					relativeYawValid = true;
				}
				NoteTrackerState(trackerOK, false, tp, quaternionYawDeg(trackerQuat), relativeYawValid, relativeYaw);

				// Drift only learns from Running_OK poses, so a bad frame can never become the new reference.
				if (trackerOK && rawValid)
				{
					double linSpeed = sqrt(
						trackerVel[0] * trackerVel[0] +
						trackerVel[1] * trackerVel[1] +
						trackerVel[2] * trackerVel[2]);

					double angSpeed = sqrt(
						trackerAngVel[0] * trackerAngVel[0] +
						trackerAngVel[1] * trackerAngVel[1] +
						trackerAngVel[2] * trackerAngVel[2]);

					const double maxLinSpeed = 2.75;
					const double maxAngSpeed = 3.5;

					if (!drift.valid || (linSpeed < maxLinSpeed && angSpeed < maxAngSpeed))
						UpdateDrift(pose.qRotation, pose.vecPosition, rawRotation, rawPosition,
							drift.valid ? DriftSampleConfidence(linSpeed, angSpeed) : 1.0);
				}
			}
			else {
				headVel.reset();
				trackerFilter.reset();

				NoteTrackerState(false, hmdTracker.slamFallback && drift.valid, tp, quaternionYawDeg(trackerQuat), drift.valid, drift.valid ? quaternionYawDeg(drift.rotation) : 0.0);

				if (!hmdTracker.slamFallback) {
					pose.qWorldFromDriverRotation = hmdTracker.calibrationRotation;
					pose.vecWorldFromDriverTranslation[0] = hmdTracker.calibrationTranslation.v[0];
					pose.vecWorldFromDriverTranslation[1] = hmdTracker.calibrationTranslation.v[1];
					pose.vecWorldFromDriverTranslation[2] = hmdTracker.calibrationTranslation.v[2];

					pose.qDriverFromHeadRotation = { 1, 0, 0, 0 };
					pose.vecDriverFromHeadTranslation[0] = 0;
					pose.vecDriverFromHeadTranslation[1] = 0;
					pose.vecDriverFromHeadTranslation[2] = 0;

					pose.qRotation = { 1, 0, 0, 0 };
					pose.vecPosition[0] = 0;
					pose.vecPosition[1] = 0;
					pose.vecPosition[2] = 0;

					for (int i = 0; i < 3; i++)
					{
						pose.vecVelocity[i] = 0;
						pose.vecAngularVelocity[i] = 0;
					}

					pose.poseIsValid = false;
					pose.deviceIsConnected = true;
					pose.result = vr::TrackingResult_Running_OutOfRange;
					pose.shouldApplyHeadModel = false;
					pose.poseTimeOffset = 0;
				}
				else if (drift.valid) {
					// SLAM fallback with the last good drift.
					ApplyDrift(pose);
				}
			}
		}
		else if (slamSync[openVRID] && drift.valid && !followSlam)
		{
			ApplyDrift(pose);
		}
		else if (followSlam && !tf.enabled && cameraMethod.load(std::memory_order_relaxed) && InHeadsetWorld(openVRID))
			CorrectHeadsetWorld(pose);
	}

	return true;
}
