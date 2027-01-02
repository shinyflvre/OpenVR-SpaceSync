// SPDX-License-Identifier: AGPL-3.0-only
// Added by Shinyflvres. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct ssl_hello;
struct ssl_camera;
struct ssl_spots;
struct ssl_spot;
struct ssl_state;
struct ssl_result;

namespace camera
{
	using Key = std::array<uint8_t, 32>;

	struct ClockFit
	{
		bool valid = false;
		double reference = 0.0;
		double offset = 0.0;
		double drift = 0.0;
		double sigma = 1.0;

		double toPc(double headset) const
		{
			double x = headset - reference;
			return reference + offset + x * (1.0 + drift);
		}
	};

	class ClockTracker
	{
	public:
		void reset();
		void add(double sent, double received, double headsetGot, double headsetSent);
		const ClockFit& fit() const { return current; }
		double bestTrip() const { return trip; }

	private:
		struct Sample { double headset, offset, trip; };
		void solve();

		std::deque<Sample> windows;
		double windowEnd = 0.0;
		double trip = 0.0;
		ClockFit current;
	};

	enum class LinkPhase
	{
		Off,
		Searching,
		Connecting,
		Pairing,
		Connected,
		VersionMismatch
	};

	struct FoundHeadset
	{
		std::string name;
		std::string address;
		bool paired = false;
		bool open = false;
		bool inUse = false;
	};

	struct LinkStatus
	{
		LinkPhase phase = LinkPhase::Off;
		std::string code;
		std::string name;
		std::string address;
		std::string firmware;
		std::string app;
		Key headset{};
		int cameras = 0;
		int cameraState = 0;
		int cameraReason = 0;
		double framesPerSecond = 0.0;
		double clockSigma = 0.0;
		double tripMs = 0.0;
		int battery = 0;
		std::vector<FoundHeadset> found;
	};

	class LinkListener
	{
	public:
		virtual ~LinkListener() = default;
		virtual void onConnected(const Key& headset, bool newlyPaired, const ssl_hello& hello) = 0;
		virtual void onLens(const ssl_camera& lens) = 0;
		virtual void onSpots(const ssl_spots& frame, const ssl_spot* spots, const ClockFit& clock) = 0;
		virtual void onRealign() = 0;
		virtual void onLost() = 0;
		virtual void onLog(const char* text) = 0;
	};

	struct LinkConfig
	{
		Key secret{};
		std::vector<Key> paired;
		std::string computerName;
		std::string lastAddress;
		bool allowPairing = false;
		double retrySeconds = 2.0;
	};

	class CameraLink
	{
	public:
		explicit CameraLink(LinkListener& listener);
		~CameraLink();

		bool start(const LinkConfig& config);
		void stop();
		void connectTo(const std::string& address);
		void allowPairing(bool allow);
		void wantCameras(bool want);
		void haveFlashing(bool flashing);
		void setResult(const ssl_result& result);
		LinkStatus status() const;

		static bool random(uint8_t* data, size_t size);
		static Key publicKey(const Key& secret);

	private:
		void wakeUp();

		struct Impl;
		std::unique_ptr<Impl> impl;
	};
}
