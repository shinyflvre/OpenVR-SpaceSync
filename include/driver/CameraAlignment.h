// SPDX-License-Identifier: AGPL-3.0-only
// Added by Shinyflvres, 2026-12-31. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#pragma once

#include "CameraSolver.h"
#include "PoseMath.h"
#include "UniverseLock.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <mutex>

namespace camera
{
	struct Placement
	{
		vr::HmdQuaternion_t rotation = { 1, 0, 0, 0 };
		vr::HmdVector3d_t translation = { 0, 0, 0 };
		double scale = 1.0;
	};

	inline vr::HmdVector3d_t Apply(const Placement& p, const vr::HmdVector3d_t& point)
	{
		return vecAdd(vecScale(quaternionRotateVector(p.rotation, point), p.scale), p.translation);
	}

	inline Placement Compose(const Placement& a, const Placement& b)
	{
		return { quaternionNormalize(a.rotation * b.rotation), Apply(a, b.translation), a.scale * b.scale };
	}

	inline Placement Inverse(const Placement& p)
	{
		vr::HmdQuaternion_t inverse = quaternionConjugate(p.rotation);
		return { inverse, vecScale(quaternionRotateVector(inverse, p.translation), -1.0 / p.scale), 1.0 / p.scale };
	}

	inline Relation RelationOf(const vr::HmdQuaternion_t& q, const vr::HmdVector3d_t& t)
	{
		return { { q.w, q.x, q.y, q.z }, { t.v[0], t.v[1], t.v[2] } };
	}

	inline Placement PlacementOf(const Relation& r, double scale)
	{
		return { quaternionNormalize({ r.rotation.w, r.rotation.x, r.rotation.y, r.rotation.z }), { r.translation.x, r.translation.y, r.translation.z }, scale };
	}

	struct HeadEvent
	{
		enum Kind : uint8_t { Sample, Jump };

		Kind kind = Sample;
		HeadSample sample;
		Relation jump;
		double sigmaYaw = 0.0;
		double sigmaPlace = 0.0;
		bool known = true;
	};

	struct WorldJump
	{
		Placement change;
		double sigmaYaw = 0.0;
		double sigmaPlace = 0.0;
		bool known = true;
		double gap = 0.0;
	};

	class JumpWatch
	{
	public:
		struct Pose
		{
			double time = 0.0;
			vr::HmdQuaternion_t rotation = { 1, 0, 0, 0 };
			vr::HmdVector3d_t position = { 0, 0, 0 };
		};

		double restTurn = 5.0 * POSE_PI / 180.0;
		double restShift = 0.05;
		double timing = 0.04;
		double turnRate = 3000.0 * POSE_PI / 180.0;
		double shiftRate = 10.0;
		double longGap = 0.25;
		double awayGap = 1.5;
		double speedChange = 2.0;
		double turnChange = 600.0 * POSE_PI / 180.0;
		double lostTilt = 10.0 * POSE_PI / 180.0;
		double lostPlace = 0.25;
		double sureTurn = 0.3 * POSE_PI / 180.0;
		double surePlace = 0.005;
		double sureTiming = 0.008;

		void reset()
		{
			count = 0;
			held = false;
		}

		template <class OnJump, class OnPose>
		void push(const Pose& fresh, OnJump onJump, OnPose onPose)
		{
			double gap = count > 0 ? fresh.time - poses[count - 1].time : 0.0;
			if (gap > longGap)
			{
				Pose before = poses[count - 1];
				if (held)
					onPose(before);
				reset();
				double turned = quaternionAngleRad(quaternionNormalize(fresh.rotation * quaternionConjugate(before.rotation)));
				if (gap > awayGap || vecNorm(vecSub(fresh.position, before.position)) > 0.15 + gap || turned > POSE_PI / 6.0 + 2.6 * gap)
				{
					WorldJump jump;
					jump.known = false;
					jump.gap = gap;
					onJump(jump);
				}
			}
			if (held)
			{
				WorldJump jump;
				bool late = false;
				if (count >= 3 && jumped(fresh, jump, late))
				{
					for (int i = 0; i < 2; i++)
					{
						if (jump.known)
							move(poses[i], jump.change);
						else
							poses[i] = { poses[i].time, poses[2].rotation, poses[2].position };
					}
					onJump(jump);
				}
				else if (late)
				{
					double part = (poses[2].time - poses[1].time) / (fresh.time - poses[1].time);
					poses[2].rotation = quaternionNormalize(quaternionFromRotationVector(vecScale(turnBetween(poses[1], fresh), part)) * poses[1].rotation);
					poses[2].position = vecAdd(poses[1].position, vecScale(vecSub(fresh.position, poses[1].position), part));
				}
				onPose(poses[count - 1]);
			}
			if (count == 3)
			{
				poses[0] = poses[1];
				poses[1] = poses[2];
				count = 2;
			}
			poses[count++] = fresh;
			held = true;
		}

		template <class OnJump, class OnPose>
		void shift(const Placement& jump, OnJump onJump, OnPose onPose)
		{
			if (held)
				onPose(poses[count - 1]);
			held = false;
			for (int i = 0; i < count; i++)
				move(poses[i], jump);
			onJump(WorldJump{ jump });
		}

	private:
		static void move(Pose& p, const Placement& jump)
		{
			p.rotation = quaternionNormalize(jump.rotation * p.rotation);
			p.position = Apply(jump, p.position);
		}

		static vr::HmdVector3d_t turnBetween(const Pose& a, const Pose& b)
		{
			return quaternionToRotationVector(quaternionNormalize(b.rotation * quaternionConjugate(a.rotation)));
		}

		bool jumped(const Pose& next, WorldJump& jump, bool& late) const
		{
			const Pose& a = poses[0];
			const Pose& b = poses[1];
			const Pose& c = poses[2];
			double before = b.time - a.time, step = c.time - b.time, after = next.time - c.time;
			if (before <= 0.0 || step <= 0.0 || after <= 0.0 || before > longGap || step > longGap || after > longGap)
				return false;

			vr::HmdVector3d_t turnBefore = vecScale(turnBetween(a, b), 1.0 / before), turnAfter = vecScale(turnBetween(c, next), 1.0 / after);
			vr::HmdVector3d_t speedBefore = vecScale(vecSub(b.position, a.position), 1.0 / before), speedAfter = vecScale(vecSub(next.position, c.position), 1.0 / after);
			vr::HmdQuaternion_t yaw = { 1, 0, 0, 0 }, change = { 1, 0, 0, 0 };
			change = quaternionNormalize(c.rotation * quaternionConjugate(quaternionNormalize(quaternionFromRotationVector(vecScale(turnBefore, step)) * b.rotation)));
			yaw = quaternionProjectYaw(change);
			const bool rushed = vecNorm(turnAfter) > vecNorm(turnBefore) + turnChange || vecNorm(speedAfter) > vecNorm(speedBefore) + speedChange;
			if (vecNorm(vecSub(speedAfter, quaternionRotateVector(yaw, speedBefore))) > speedChange)
				speedAfter = quaternionRotateVector(yaw, speedBefore);
			if (vecNorm(vecSub(turnAfter, quaternionRotateVector(yaw, turnBefore))) > turnChange)
				turnAfter = quaternionRotateVector(yaw, turnBefore);
			for (int i = 0; i < 3; i++)
			{
				vr::HmdVector3d_t turn = vecScale(vecAdd(turnBefore, quaternionRotateVector(quaternionConjugate(yaw), turnAfter)), 0.5 * step);
				change = quaternionNormalize(c.rotation * quaternionConjugate(quaternionNormalize(quaternionFromRotationVector(turn) * b.rotation)));
				yaw = quaternionProjectYaw(change);
			}
			vr::HmdVector3d_t speed = vecScale(vecAdd(speedBefore, quaternionRotateVector(quaternionConjugate(yaw), speedAfter)), 0.5);
			vr::HmdVector3d_t expected = vecAdd(b.position, vecScale(speed, step));

			double turning = (std::max)(vecNorm(turnBefore), vecNorm(turnAfter)), moving = (std::max)(vecNorm(speedBefore), vecNorm(speedAfter));
			const double whole = next.time - b.time;
			double turnLeft = quaternionAngleRad(quaternionNormalize(next.rotation * quaternionConjugate(quaternionNormalize(quaternionFromRotationVector(vecScale(turnBefore, whole)) * b.rotation))));
			double shiftLeft = vecNorm(vecSub(next.position, vecAdd(b.position, vecScale(speedBefore, whole))));
			if (rushed && turnLeft < restTurn + timing * turning + turnRate * whole * whole && shiftLeft < restShift + timing * moving + shiftRate * whole * whole)
			{
				late = true;
				return false;
			}
			double turnLimit = restTurn + timing * turning + turnRate * step * step;
			double shiftLimit = restShift + timing * moving + shiftRate * step * step;
			double tilt = quaternionAngleRad(quaternionNormalize(change * quaternionConjugate(yaw)));
			double miss = vecNorm(vecSub(c.position, expected));
			if (tilt > turnLimit)
			{
				jump.known = false;
				return tilt > turnLimit + lostTilt || miss > shiftLimit + lostPlace;
			}
			if (quaternionAngleRad(yaw) < turnLimit && miss < shiftLimit)
				return false;
			jump.change = { yaw, vecSub(c.position, quaternionRotateVector(yaw, expected)), 1.0 };
			jump.sigmaYaw = sureTurn + sureTiming * turning + 0.3 * turnRate * step * step;
			jump.sigmaPlace = surePlace + sureTiming * moving + 0.3 * shiftRate * step * step;
			return true;
		}

		Pose poses[3];
		int count = 0;
		bool held = false;
	};

	template <class T, uint32_t Size>
	class Ring
	{
	public:
		void push(const T& value)
		{
			std::lock_guard<std::mutex> lock(mutex);
			values[count++ % Size] = value;
		}

		template <class Visit>
		void since(uint64_t& cursor, Visit visit)
		{
			T copy[Size];
			uint32_t n = 0;
			{
				std::lock_guard<std::mutex> lock(mutex);
				if (count - cursor > Size)
					cursor = count - Size;
				for (; cursor < count; cursor++)
					copy[n++] = values[cursor % Size];
			}
			for (uint32_t i = 0; i < n; i++)
				visit(copy[i]);
		}

		uint64_t end()
		{
			std::lock_guard<std::mutex> lock(mutex);
			return count;
		}

	private:
		std::mutex mutex;
		T values[Size];
		uint64_t count = 0;
	};

	class Mailbox
	{
	public:
		void publish(const Alignment& a)
		{
			std::lock_guard<std::mutex> lock(mutex);
			bool pending = serial.load(std::memory_order_relaxed) != taken && value.immediate && value.epoch == a.epoch;
			value = a;
			value.immediate = a.immediate || pending;
			serial.fetch_add(1, std::memory_order_release);
		}

		bool take(Alignment& out)
		{
			if (serial.load(std::memory_order_acquire) == seen)
				return false;
			std::lock_guard<std::mutex> lock(mutex);
			seen = taken = serial.load(std::memory_order_relaxed);
			out = value;
			return true;
		}

	private:
		std::mutex mutex;
		Alignment value;
		std::atomic<uint32_t> serial{ 0 };
		uint32_t taken = 0;
		uint32_t seen = 0;
	};

	struct RawDevice
	{
		uint32_t id = 0;
		double time = 0.0;
		vr::HmdQuaternion_t frameRotation = { 1, 0, 0, 0 }, rotation = { 1, 0, 0, 0 };
		vr::HmdVector3d_t frameShift = {}, position = {}, velocity = {}, turnRate = {};
	};

	struct RawPlacement
	{
		double time = 0.0;
		bool trackerValid = false, shownValid = false;
		Placement tracker, shown;
	};

	struct StationLayout
	{
		uint32_t number = 0;
		bool active = false;
		universe::Frame into;
		std::map<uint64_t, universe::Frame> places;
	};

	class LayoutBox
	{
	public:
		void publish(const StationLayout& layout)
		{
			std::lock_guard<std::mutex> lock(mutex);
			value = layout;
			serial.fetch_add(1, std::memory_order_release);
		}

		bool take(StationLayout& out)
		{
			if (serial.load(std::memory_order_acquire) == seen)
				return false;
			std::lock_guard<std::mutex> lock(mutex);
			seen = serial.load(std::memory_order_relaxed);
			out = value;
			return true;
		}

	private:
		std::mutex mutex;
		StationLayout value;
		std::atomic<uint32_t> serial{ 0 };
		uint32_t seen = 0;
	};

	struct Exchange
	{
		LayoutBox layout;
		std::atomic<uint32_t> layouts{ 0 };
		std::atomic<bool> recording{ false };
		std::atomic<bool> correctHeadset{ false };
		Ring<RawDevice, 1024> rawDevices;
		Ring<RawPlacement, 256> rawPlacements;
		Ring<HeadEvent, 512> head;
		Ring<DeviceSample, 256> devices;
		Mailbox alignment;
		std::atomic<bool> wanted{ false };
		std::atomic<double> headLead{ -1.0 };
	};

	struct Glide
	{
		double seconds = 1.0;
		double maxSpeed = 0.02;
		double maxTurn = 0.5 * POSE_PI / 180.0;
		double maxStretch = 0.01;
		double nearby = std::numeric_limits<double>::infinity();
		double nearbyTurn = std::numeric_limits<double>::infinity();

		static Glide swift()
		{
			return { 1.0, 0.3, 6.0 * POSE_PI / 180.0, 0.05, 0.01, 0.5 * POSE_PI / 180.0 };
		}

		Placement step(const Placement& shown, const Placement& target, const vr::HmdVector3d_t& head, double dt) const
		{
			Placement change = Compose(target, Inverse(shown));
			vr::HmdVector3d_t shift = vecSub(Apply(change, head), head);
			vr::HmdVector3d_t turn = quaternionToRotationVector(change.rotation);
			double distance = vecNorm(shift), angle = vecNorm(turn), stretch = std::log(change.scale);
			double hurry = 1.0 + (std::max)(distance / nearby, angle / nearbyTurn);
			double part = 1.0 - std::exp(-dt * hurry / seconds);
			if (distance * part > maxSpeed * dt)
				part = maxSpeed * dt / distance;
			if (angle * part > maxTurn * dt)
				part = maxTurn * dt / angle;
			if (std::fabs(stretch) * part > maxStretch * dt)
				part = maxStretch * dt / std::fabs(stretch);
			Placement step;
			step.rotation = quaternionFromRotationVector(vecScale(turn, part));
			step.scale = std::exp(stretch * part);
			step.translation = vecAdd(vecSub(head, vecScale(quaternionRotateVector(step.rotation, head), step.scale)), vecScale(shift, part));
			return Compose(step, shown);
		}
	};
}
