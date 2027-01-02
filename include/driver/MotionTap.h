// SPDX-License-Identifier: AGPL-3.0-only
// Added for SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#pragma once

#include "PoseMath.h"
#include "Protocol.h"

#include <atomic>
#include <cstdint>
#include <mutex>

namespace motion
{
	class Tap
	{
	public:
		static constexpr uint32_t nobody = 0xffffffff;
		static constexpr uint32_t capacity = 128;
		static constexpr double spacing = 0.004;
		static constexpr double patience = 1.0;

		bool wants(uint32_t id) const { return wanted.load(std::memory_order_relaxed) == id; }

		void push(uint32_t id, double time, const vr::HmdVector3d_t& before, const vr::HmdVector3d_t& after)
		{
			std::unique_lock<std::mutex> lock(mutex, std::try_to_lock);
			if (!lock.owns_lock() || !wants(id))
				return;
			if (time - asked > patience)
			{
				wanted.store(nobody, std::memory_order_relaxed);
				count = 0;
				return;
			}
			if (time - newest < spacing)
				return;
			newest = time;
			if (count == capacity)
			{
				first = (first + 1) % capacity;
				count--;
			}
			protocol::MotionSample& s = samples[(first + count) % capacity];
			s.time = time;
			for (int i = 0; i < 3; i++)
			{
				s.before[i] = static_cast<float>(before.v[i]);
				s.after[i] = static_cast<float>(after.v[i]);
			}
			count++;
		}

		void take(uint32_t id, double now, protocol::MotionSamples& out)
		{
			std::lock_guard<std::mutex> lock(mutex);
			asked = now;
			out.openVRID = id;
			out.count = 0;
			if (!wants(id))
			{
				wanted.store(id, std::memory_order_relaxed);
				count = 0;
				newest = 0.0;
				return;
			}
			while (count > 0 && out.count < protocol::MaxMotionSamples)
			{
				out.sample[out.count++] = samples[first];
				first = (first + 1) % capacity;
				count--;
			}
		}

	private:
		std::atomic<uint32_t> wanted{ nobody };
		std::mutex mutex;
		protocol::MotionSample samples[capacity] = {};
		uint32_t first = 0;
		uint32_t count = 0;
		double newest = 0.0;
		double asked = 0.0;
	};
}
