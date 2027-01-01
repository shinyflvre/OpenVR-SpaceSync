// SPDX-License-Identifier: AGPL-3.0-only
// Added by Shinyflvres, 2026-12-31. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#pragma once

#include "CameraAlignment.h"
#include "CameraLink.h"
#include "CameraRecord.h"
#include "HeadsetProfile.h"
#include "PimaxCameras.h"
#include "Protocol.h"
#include "StationMemory.h"
#include "StationSight.h"
#include "WorldSolver.h"

#include <condition_variable>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace camera
{
	class Source : private LinkListener
	{
	public:
		explicit Source(Exchange& exchange, std::vector<std::filesystem::path> history = {});
		~Source();

		bool start(const std::string& computerName);
		void stop();

		void allowPairing(bool allow);
		void wantCameras(bool want);
		void useMemory(bool use);
		void connectTo(const std::string& address);
		void realign();
		void forget();
		void trust(const Key& headset);
		void stations(const std::vector<Station>& list);
		void useLocalCameras();
		void status(protocol::LightSyncStatus& out) const;

	private:
		// Cameras on this PC go the same way as the ones from the headset app.
		struct LocalEars : LinkListener
		{
			explicit LocalEars(Source& s) : source(s) {}
			void onConnected(const Key& headset, bool, const ssl_hello& hello) override { source.connected(headset, hello); }
			void onLens(const ssl_camera& lens) override { source.lens(lens); }
			void onSpots(const ssl_spots& frame, const ssl_spot* spots, const ClockFit& clock) override { source.spots(frame, spots, clock); }
			void onRealign() override {}
			void onLost() override { source.lost(); }
			void onLog(const char* text) override { source.onLog(text); }
			Source& source;
		};

		struct LensData
		{
			Lens lens;
			std::vector<float> angle;
		};

		struct Message
		{
			enum Kind : uint8_t { Connected, LensGrid, SpotFrame, Lost } kind = SpotFrame;
			Key headset{};
			uint16_t type = 0;
			std::unique_ptr<LensData> lens;
			Frame frame;
			std::vector<Spot> spots;
			Clock clock;
		};

		struct FrameCount
		{
			int brief = 0, spotted = 0, full = 0;
			uint32_t briefNs = 0, fullNs = 0;
		};

		void onConnected(const Key& headset, bool newlyPaired, const ssl_hello& hello) override;
		void onLens(const ssl_camera& lens) override;
		void onSpots(const ssl_spots& frame, const ssl_spot* spots, const ClockFit& clock) override;
		void onRealign() override;
		void onLost() override;
		void onLog(const char* text) override;

		void connected(const Key& headset, const ssl_hello& hello);
		void lens(const ssl_camera& lens);
		void spots(const ssl_spots& frame, const ssl_spot* spots, const ClockFit& clock);
		void lost();
		LinkStatus linkStatus() const { return local.load() ? pimax.status() : link.status(); }

		void post(Message message);
		void solve();
		void take(Message& message);
		void feedHead();
		void giveLenses();
		void report(double now);
		void reportFrames(const Status& s);
		void loadLearned();
		void saveLearned();
		void saveSight();
		void saveChannels(const Status& s);
		void loadMemory();
		void placeStations();
		void startOver(const universe::Frame& change);

		bool loadPairs(LinkConfig& config);
		void savePairs();
		void restartLink();

		Exchange& exchange;
		CameraLink link;
		LocalEars ears{ *this };
		PimaxCameras pimax{ ears };
		std::atomic<bool> local{ false };
		std::atomic<bool> camerasWanted{ false };
		std::filesystem::path folder;
		std::string name;

		std::thread thread;
		std::mutex queueMutex;
		std::condition_variable queueSignal;
		std::deque<Message> queue;
		std::vector<Station> stationList;
		bool stationsChanged = false;
		bool memoryWanted = false;
		bool restart = false;
		bool quit = false;

		std::unique_ptr<WorldSolver> solver;
		Key current{};
		const HeadsetProfile* profile = nullptr;
		bool headsetKnown = false;
		std::vector<std::unique_ptr<LensData>> lenses;
		size_t lensesExpected = 0;
		uint64_t headCursor = 0;
		uint64_t deviceCursor = 0;
		uint64_t rawDeviceCursor = 0;
		uint64_t rawPlacementCursor = 0;
		Alignment last;
		bool lastValid = false;
		bool unsaved = false;
		double lastHead = -1e300;
		double nextReport = 0.0;
		double nextSave = 0.0;
		double nextFrames = 0.0;
		std::map<int, FrameCount> frameCounts;
		bool noFrames = false;
		Record record;
		const std::vector<std::filesystem::path> history;
		StationMemory memory;
		StationSight sight;
		StationSight::Offsets sighted;
		bool memoryRead = false;
		bool memoryOn = false;
		bool renew = true;
		std::vector<Station> rawStations;
		StationMemory::Layout held;
		uint64_t heldFrame = 0;
		StationLayout given;
		State loggedState = State::Searching;
		double loggedForecast = -1.0;
		int loggedFlashing = 0, loggedTurning = 0;

		std::mutex pairMutex;
		Key secret{};
		Key own{};
		std::vector<Key> paired;
		std::string lastAddress;

		mutable std::mutex statusMutex;
		Status shared;
		uint32_t sessions = 0;
		uint32_t failures = 0;
	};
}
