// SPDX-License-Identifier: AGPL-3.0-only
// Added by Shinyflvres, 2027-01-01. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#pragma once

#include "CameraAlignment.h"

#include <algorithm>
#include <cmath>
#include <mutex>

namespace camera
{
	// Some headsets track in a world that leans and has short meters. This puts the headset into a level one with
	// real meters, measured against the base stations. Lighthouse devices then only have to be turned and moved.
	class HeadsetWorld
	{
	public:
		double startTilt = 0.2 * POSE_PI / 180.0, doneTilt = 0.02 * POSE_PI / 180.0;
		double startStretch = 0.004, doneStretch = 0.0005;
		double tiltSpeed = 0.1 * POSE_PI / 180.0, stretchSpeed = 0.002;
		double snapTilt = 2.0 * POSE_PI / 180.0, snapStretch = 0.03;
		double sameShift = 0.06, sameTurn = 2.0 * POSE_PI / 180.0;

		bool active() const { return on; }
		const Placement& fix() const { return shown; }

		void reset()
		{
			on = gliding = waiting = false;
			shown = {};
		}

		// measured: headset from lighthouse, as the solver has it. head: where the headset says it is. True when the world was moved at once.
		bool step(const Placement& measured, bool fresh, const vr::HmdVector3d_t& head, double floor, double dt)
		{
			if (!on)
			{
				on = true;
				gliding = waiting = false;
				shown = {};
				straighten(measured, head, floor, 1e9, 1e9);
				return true;
			}
			if (waiting && fresh)
			{
				waiting = false;
				const Placement back = Compose(kept, Inverse(measured));
				const double turn = quaternionAngleRad(quaternionNormalize(back.rotation * quaternionConjugate(shown.rotation)));
				if (vecNorm(vecSub(Apply(back, head), Apply(shown, head))) > sameShift || turn > sameTurn)
				{
					shown = back;
					gliding = false;
					return true;
				}
			}
			if (waiting)
				return false;

			const Placement rest = Compose(shown, measured);
			const double tilt = vecNorm(quaternionToRotationVector(upright(rest.rotation))), stretch = std::fabs(std::log(rest.scale));
			if (fresh && (tilt > snapTilt || stretch > snapStretch))
			{
				straighten(measured, head, floor, 1e9, 1e9);
				gliding = false;
				return true;
			}
			if (tilt > startTilt || stretch > startStretch)
				gliding = true;
			if (tilt < doneTilt && stretch < doneStretch)
				gliding = false;
			if (gliding)
				straighten(measured, head, floor, tiltSpeed * dt, stretchSpeed * dt);
			return false;
		}

		// The headset moved its world and we know how: the shown world goes along, like without this correction.
		void moved(const Placement& jump, const vr::HmdVector3d_t& head)
		{
			if (!on)
				return;
			const vr::HmdVector3d_t up = quaternionRotateVector(quaternionConjugate(shown.rotation), vr::HmdVector3d_t{ 0, 1, 0 });
			const vr::HmdVector3d_t before = Apply(shown, head), after = Apply(jump, head);
			Placement next;
			next.rotation = upright(quaternionRotateVector(jump.rotation, up));
			next.scale = shown.scale;
			const vr::HmdVector3d_t place = vecAdd(before, vecScale(quaternionRotateVector(next.rotation, vecSub(after, head)), next.scale));
			next.translation = vecSub(place, vecScale(quaternionRotateVector(next.rotation, after), next.scale));
			shown = next;
			if (waiting)
				return;
			gliding = false;
		}

		// The headset lost its world. Once the base stations are found again everything goes back to where it was.
		void lost(const Placement& measured)
		{
			if (!on || waiting)
				return;
			kept = Compose(shown, measured);
			kept.rotation = quaternionProjectYaw(kept.rotation);
			kept.scale = 1.0;
			waiting = true;
		}

	private:
		static vr::HmdQuaternion_t upright(const vr::HmdVector3d_t& up)
		{
			const double w = 1.0 + up.v[1];
			return w < 1e-6 ? vr::HmdQuaternion_t{ 1, 0, 0, 0 } : quaternionNormalize({ w, -up.v[2], 0.0, up.v[0] });
		}

		static vr::HmdQuaternion_t upright(const vr::HmdQuaternion_t& rotation)
		{
			return upright(quaternionRotateVector(rotation, vr::HmdVector3d_t{ 0, 1, 0 }));
		}

		void straighten(const Placement& measured, const vr::HmdVector3d_t& head, double floor, double mostTilt, double mostStretch)
		{
			const Placement rest = Compose(shown, measured);
			vr::HmdVector3d_t turn = quaternionToRotationVector(upright(rest.rotation));
			const double tilt = vecNorm(turn);
			if (tilt > mostTilt)
				turn = vecScale(turn, mostTilt / tilt);

			Placement change;
			change.rotation = quaternionFromRotationVector(turn);
			change.scale = std::exp(std::clamp(-std::log(rest.scale), -mostStretch, mostStretch));

			// Turn and stretch around the head. Its height counts from the floor, if that one is set up.
			const vr::HmdVector3d_t at = Apply(shown, head);
			vr::HmdVector3d_t to = at;
			const double height = at.v[1] - floor;
			if (height > 0.4 && height < 2.3)
				to.v[1] = floor + height * change.scale;
			change.translation = vecSub(to, vecScale(quaternionRotateVector(change.rotation, at), change.scale));
			shown = Compose(change, shown);
		}

		bool on = false, gliding = false, waiting = false;
		Placement shown, kept;
	};

	// The headset's own software corrects every image from the position it was drawn for. It only knows its own world,
	// so it has to get that position back the way it reported it.
	class PoseReturn
	{
	public:
		void set(const Placement& fix, bool jumped, double now, const vr::HmdQuaternion_t& rotation, const vr::HmdVector3d_t& position)
		{
			std::lock_guard<std::mutex> lock(mutex);
			if (jumped)
			{
				before = current;
				changed = now;
			}
			current = fix;
			lastRotation = rotation;
			lastPosition = position;
			used = true;
		}

		void clear(double now)
		{
			std::lock_guard<std::mutex> lock(mutex);
			before = current;
			changed = now;
			current = {};
		}

		void original(vr::HmdMatrix34_t& m, double now)
		{
			std::lock_guard<std::mutex> lock(mutex);
			if (!used)
				return;
			const vr::HmdMatrix34_t a = undone(m, current);
			if (now - changed > 0.25)
			{
				m = a;
				return;
			}
			const vr::HmdMatrix34_t b = undone(m, before);
			m = distance(a) <= distance(b) ? a : b;
		}

	private:
		static vr::HmdMatrix34_t undone(const vr::HmdMatrix34_t& m, const Placement& fix)
		{
			const Placement back = Inverse(fix);
			vr::HmdMatrix34_t out = {};
			for (int c = 0; c < 3; c++)
			{
				const vr::HmdVector3d_t axis = quaternionRotateVector(back.rotation, vr::HmdVector3d_t{ m.m[0][c], m.m[1][c], m.m[2][c] });
				for (int r = 0; r < 3; r++)
					out.m[r][c] = static_cast<float>(axis.v[r]);
			}
			const vr::HmdVector3d_t place = Apply(back, vr::HmdVector3d_t{ m.m[0][3], m.m[1][3], m.m[2][3] });
			for (int r = 0; r < 3; r++)
				out.m[r][3] = static_cast<float>(place.v[r]);
			return out;
		}

		double distance(const vr::HmdMatrix34_t& m) const
		{
			const vr::HmdVector3d_t place = { m.m[0][3], m.m[1][3], m.m[2][3] };
			const vr::HmdVector3d_t ahead = quaternionRotateVector(lastRotation, vr::HmdVector3d_t{ 0, 0, 1 }), up = quaternionRotateVector(lastRotation, vr::HmdVector3d_t{ 0, 1, 0 });
			double turn = 0.0;
			for (int r = 0; r < 3; r++)
				turn += std::fabs(m.m[r][2] - ahead.v[r]) + std::fabs(m.m[r][1] - up.v[r]);
			return vecNorm(vecSub(place, lastPosition)) + turn;
		}

		std::mutex mutex;
		Placement current, before;
		double changed = -1e9;
		vr::HmdQuaternion_t lastRotation = { 1, 0, 0, 0 };
		vr::HmdVector3d_t lastPosition = { 0, 0, 0 };
		bool used = false;
	};
}
