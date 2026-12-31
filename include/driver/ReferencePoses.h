// SPDX-License-Identifier: AGPL-3.0-only
// Added by Shinyflvres, 2026-12-30. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#pragma once

#include "PoseMath.h"

#include <openvr_driver.h>

#include <algorithm>
#include <cstdint>
#include <mutex>
#include <vector>

namespace reference
{
	using SendFn = void (*)(void*, uint32_t, const vr::DriverPose_t&, uint32_t);

	struct Placement
	{
		vr::HmdVector3d_t position = { 0, 0, 0 };
		vr::HmdQuaternion_t rotation = { 1, 0, 0, 0 };
	};

	inline Placement PlacementOf(const vr::DriverPose_t& pose)
	{
		vr::HmdQuaternion_t world = quaternionNormalize(pose.qWorldFromDriverRotation);
		Placement p;
		p.position = vecAdd(quaternionRotateVector(world, pose.vecPosition), vecFromArray(pose.vecWorldFromDriverTranslation));
		p.rotation = quaternionNormalize(world * pose.qRotation);
		return p;
	}

	inline Placement FrameOf(const vr::DriverPose_t& pose)
	{
		return { vecFromArray(pose.vecWorldFromDriverTranslation), quaternionNormalize(pose.qWorldFromDriverRotation) };
	}

	inline bool Usable(const vr::DriverPose_t& pose)
	{
		return pose.poseIsValid && pose.deviceIsConnected;
	}

	struct Refreshed
	{
		uint32_t sent = 0;
		double movedM = 0.0;
		double turnedRad = 0.0;
	};

	class Keeper
	{
	public:
		uint64_t begin(uint32_t id, const vr::DriverPose_t& raw, void* host, SendFn send)
		{
			if (id >= vr::k_unMaxTrackedDeviceCount)
				return 0;
			std::lock_guard<std::mutex> lock(mutex);
			Slot& s = slots[id];
			s.used = true;
			s.raw = raw;
			s.host = host;
			s.send = send;
			s.pending++;
			return ++s.sequence;
		}

		void finish(uint32_t id, uint64_t token, const vr::DriverPose_t& sent)
		{
			if (id >= vr::k_unMaxTrackedDeviceCount || token == 0)
				return;
			std::lock_guard<std::mutex> lock(mutex);
			Slot& s = slots[id];
			s.pending--;
			if (s.sequence != token)
				s.dirty = true;
			s.shownValid = Usable(sent);
			if (s.shownValid)
				s.shown = PlacementOf(sent);
		}

		template <class Transform>
		Refreshed refresh(double now, Transform transform)
		{
			Refreshed result;
			std::vector<Job> jobs;
			{
				std::lock_guard<std::mutex> lock(mutex);
				bool dirty = false;
				double moved = 0.0, turned = 0.0;
				for (uint32_t id = 0; id < vr::k_unMaxTrackedDeviceCount; id++)
				{
					Slot& s = slots[id];
					if (!s.used || s.pending > 0 || !Usable(s.raw))
						continue;
					Job job;
					job.id = id;
					job.pose = s.raw;
					transform(id, job.pose);
					Placement wanted = PlacementOf(job.pose);
					bool stale = s.dirty || !s.shownValid;
					double distance = stale ? 0.0 : vecNorm(vecSub(wanted.position, s.shown.position));
					double angle = stale ? 0.0 : quaternionAngleRad(quaternionNormalize(wanted.rotation * quaternionConjugate(s.shown.rotation)));
					if (!stale && distance < sameDistance && angle < sameAngle)
						continue;
					dirty = dirty || stale;
					moved = (std::max)(moved, distance);
					turned = (std::max)(turned, angle);
					job.host = s.host;
					job.send = s.send;
					jobs.push_back(job);
				}

				if (!dirty && moved <= smallDistance && turned <= smallAngle)
					return result;
				bool large = dirty || moved > largeDistance || turned > largeAngle;
				if (now - lastRefresh < (large ? largeInterval : smallInterval))
					return result;

				lastRefresh = now;
				for (Job& job : jobs)
				{
					Slot& s = slots[job.id];
					s.dirty = false;
					s.pending++;
					job.token = ++s.sequence;
				}
				result.sent = (uint32_t)jobs.size();
				result.movedM = moved;
				result.turnedRad = turned;
			}

			for (const Job& job : jobs)
			{
				job.send(job.host, job.id, job.pose, sizeof job.pose);
				finish(job.id, job.token, job.pose);
			}
			return result;
		}

		template <class Visit>
		void eachRaw(Visit visit)
		{
			std::lock_guard<std::mutex> lock(mutex);
			for (uint32_t id = 0; id < vr::k_unMaxTrackedDeviceCount; id++)
				if (slots[id].used && Usable(slots[id].raw))
					visit(id, PlacementOf(slots[id].raw), FrameOf(slots[id].raw));
		}

	private:
		struct Slot
		{
			bool used = false;
			bool dirty = false;
			bool shownValid = false;
			int pending = 0;
			uint64_t sequence = 0;
			vr::DriverPose_t raw = {};
			Placement shown;
			void* host = nullptr;
			SendFn send = nullptr;
		};

		struct Job
		{
			uint32_t id = 0;
			uint64_t token = 0;
			vr::DriverPose_t pose = {};
			void* host = nullptr;
			SendFn send = nullptr;
		};

		std::mutex mutex;
		Slot slots[vr::k_unMaxTrackedDeviceCount];
		double lastRefresh = -1e9;

		const double sameDistance = 1e-5;
		const double sameAngle = 1e-5;
		const double smallDistance = 0.001;
		const double smallAngle = 0.05 * POSE_PI / 180.0;
		const double largeDistance = 0.02;
		const double largeAngle = 0.5 * POSE_PI / 180.0;
		const double smallInterval = 1.0;
		const double largeInterval = 0.1;
	};
}
