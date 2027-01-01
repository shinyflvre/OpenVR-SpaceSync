// SPDX-License-Identifier: AGPL-3.0-only
// Added by Shinyflvres, 2026-12-31. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
#include <dpapi.h>
#else
#include <windows.h>
#include <strings.h>
#include <sys/stat.h>
#include "Folders.h"
#endif

#include "CameraSource.h"
#include "Logging.h"

extern "C"
{
#include "ss_link.h"
}

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <sstream>

#pragma comment(lib, "crypt32.lib")

namespace camera
{
	namespace
	{
		static_assert(static_cast<int>(Hint::LookAround) == SSL_LOOK_AROUND && static_cast<int>(Hint::OneStation) == SSL_ONE_STATION && static_cast<int>(Hint::BrightLight) == SSL_BRIGHT_LIGHT);
		static_assert(static_cast<int>(Hint::NoDevices) == SSL_NO_DEVICES && static_cast<int>(Hint::StationsDisagree) == SSL_DISAGREE && static_cast<int>(Hint::NoPose) == SSL_NO_POSE);
		static_assert(static_cast<int>(State::Searching) == SSL_SEARCHING && static_cast<int>(State::Checking) == SSL_CHECKING && static_cast<int>(State::Aligned) == SSL_ALIGNED && static_cast<int>(State::Holding) == SSL_HOLDING);
		constexpr size_t MaxQueue = 2048;
		constexpr size_t MaxPaired = 16;
		constexpr double SaveSeconds = 60.0;
		constexpr double FrameSeconds = 10.0;
		constexpr double LeadSigma = 0.004;
		constexpr uint32_t PairMagic = 0x31505353u;

		double Now()
		{
			LARGE_INTEGER c, f;
			QueryPerformanceCounter(&c);
			QueryPerformanceFrequency(&f);
			return static_cast<double>(c.QuadPart) / static_cast<double>(f.QuadPart);
		}

		std::filesystem::path DataFolder()
		{
#ifdef _WIN32
			wchar_t text[MAX_PATH] = L"";
			DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", text, MAX_PATH);
			if (n == 0 || n >= MAX_PATH)
				return {};
			return std::filesystem::path(text) / L"SpaceSync" / L"cameras";
#else
			return folders::Data() / "cameras";
#endif
		}

		std::string KeyName(const Key& key)
		{
			std::string name;
			char part[3];
			for (int i = 0; i < 8; i++)
			{
				snprintf(part, sizeof part, "%02x", key[i]);
				name += part;
			}
			return name;
		}

		bool WriteWhole(const std::filesystem::path& path, const std::string& content)
		{
			std::error_code error;
			std::filesystem::create_directories(path.parent_path(), error);
			std::filesystem::path fresh = path;
			fresh += L".new";
			{
				std::ofstream file(fresh, std::ios::binary | std::ios::trunc);
				file.write(content.data(), static_cast<std::streamsize>(content.size()));
				if (!file.flush())
					return false;
			}
#ifdef _WIN32
			return MoveFileExW(fresh.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
			std::filesystem::rename(fresh, path, error);
			return !error;
#endif
		}

		std::string ReadWhole(const std::filesystem::path& path)
		{
			std::ifstream file(path, std::ios::binary);
			std::ostringstream text;
			if (file)
				text << file.rdbuf();
			return text.str();
		}

		const char* StateName(State s)
		{
			switch (s)
			{
			case State::Searching: return "looking for base stations";
			case State::Checking: return "checking";
			case State::Aligned: return "aligned";
			case State::Holding: return "holding the last alignment";
			}
			return "";
		}

		const char* HintName(Hint h)
		{
			switch (h)
			{
			case Hint::None: return "no problem found";
			case Hint::LookAround: return "look around";
			case Hint::OneStation: return "only one base station seen";
			case Hint::BrightLight: return "too many other lights";
			case Hint::NoDevices: return "no tracker or controller is on";
			case Hint::StationsDisagree: return "the base stations do not fit together";
			case Hint::NoPose: return "no headset position";
			}
			return "";
		}

		template <class T, class Visit>
		void EachNumber(T& l, Visit visit)
		{
			for (auto* v : { &l.turn, &l.turnSigma, &l.head, &l.headSigma })
			{
				visit(v->x);
				visit(v->y);
				visit(v->z);
			}
			for (auto* d : { &l.delay, &l.delaySigma, &l.scale, &l.scaleSigma, &l.clockRate, &l.clockRateSigma })
				visit(*d);
		}
	}

	Source::Source(Exchange& e, std::vector<std::filesystem::path> logs) : exchange(e), link(*this), folder(DataFolder()), history(std::move(logs))
	{
	}

	Source::~Source()
	{
		stop();
	}

	bool Source::start(const std::string& computerName)
	{
		LinkConfig config;
		config.computerName = name = computerName;
		if (!loadPairs(config))
		{
			if (!CameraLink::random(config.secret.data(), config.secret.size()))
				return false;
			LOG("Light Sync: new key for this PC created");
		}
		{
			std::lock_guard<std::mutex> lock(pairMutex);
			secret = config.secret;
			own = CameraLink::publicKey(secret);
			paired = config.paired;
			lastAddress = config.lastAddress;
		}
		savePairs();
		quit = false;
		thread = std::thread([this] { solve(); });
		if (!link.start(config))
		{
			LOG("Light Sync: network could not be opened");
			stop();
			return false;
		}
		LOG("Light Sync: started, %zu paired headset(s)", config.paired.size());
		return true;
	}

	void Source::stop()
	{
		pimax.stop();
		link.stop();
		{
			std::lock_guard<std::mutex> lock(queueMutex);
			quit = true;
		}
		queueSignal.notify_all();
		if (thread.joinable())
		{
			thread.join();
			LOG("Light Sync: stopped");
		}
	}

	void Source::allowPairing(bool allow) { link.allowPairing(allow && !local); }
	void Source::wantCameras(bool want)
	{
		camerasWanted = want;
		link.wantCameras(want && !local);
		if (local)
			pimax.wantCameras(want);
	}

	void Source::useLocalCameras()
	{
		if (local.exchange(true))
			return;
		LOG("Light Sync: the headset cameras are connected to this PC, no app is needed");
		link.wantCameras(false);
		pimax.start();
		pimax.wantCameras(camerasWanted);
	}

	void Source::connectTo(const std::string& address) { link.connectTo(address); }

	void Source::useMemory(bool use)
	{
		{
			std::lock_guard<std::mutex> lock(queueMutex);
			if (memoryWanted == use)
				return;
			memoryWanted = use;
			stationsChanged = true;
		}
		queueSignal.notify_all();
	}

	void Source::realign()
	{
		{
			std::lock_guard<std::mutex> lock(queueMutex);
			restart = true;
		}
		queueSignal.notify_all();
	}

	void Source::forget()
	{
		std::vector<Key> known;
		{
			std::lock_guard<std::mutex> lock(pairMutex);
			known.swap(paired);
			lastAddress.clear();
		}
		std::error_code error;
		for (const Key& k : known)
			std::filesystem::remove(folder / (KeyName(k) + ".txt"), error);
		savePairs();
		LOG("Light Sync: %zu headset(s) forgotten", known.size());
		restartLink();
	}

	void Source::trust(const Key& headset)
	{
		{
			std::lock_guard<std::mutex> lock(pairMutex);
			std::erase(paired, headset);
			if (paired.size() >= MaxPaired)
				paired.erase(paired.begin());
			paired.push_back(headset);
		}
		savePairs();
		LOG("Light Sync: headset paired over adb");
		restartLink();
	}

	void Source::restartLink()
	{
		link.stop();
		LinkConfig config;
		config.computerName = name;
		{
			std::lock_guard<std::mutex> lock(pairMutex);
			config.secret = secret;
			config.paired = paired;
			config.lastAddress = lastAddress;
		}
		if (!link.start(config))
			LOG("Light Sync: network could not be opened");
	}

	void Source::stations(const std::vector<Station>& list)
	{
		std::lock_guard<std::mutex> lock(queueMutex);
		stationList = list;
		stationsChanged = true;
	}

	bool Source::loadPairs(LinkConfig& config)
	{
		std::string stored = ReadWhole(folder / "headsets.dat");
		if (stored.empty())
			return false;
#ifdef _WIN32
		DATA_BLOB in{ static_cast<DWORD>(stored.size()), reinterpret_cast<BYTE*>(stored.data()) }, out{};
		if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
		{
			LOG("Light Sync: stored headsets belong to another Windows user or are damaged, pairing starts over");
			return false;
		}
		const uint8_t* p = out.pbData;
		size_t size = out.cbData;
#else
		const uint8_t* p = reinterpret_cast<const uint8_t*>(stored.data());
		size_t size = stored.size();
#endif
		uint32_t head[2] = {};
		bool good = size >= sizeof head;
		if (good)
			memcpy(head, p, sizeof head);
		good = good && head[0] == PairMagic && head[1] <= MaxPaired && size == sizeof head + 32 + 32ull * head[1] + 16;
		if (good)
		{
			p += sizeof head;
			memcpy(config.secret.data(), p, 32);
			p += 32;
			for (uint32_t i = 0; i < head[1]; i++, p += 32)
			{
				Key k;
				memcpy(k.data(), p, 32);
				config.paired.push_back(k);
			}
			char address[17] = "";
			memcpy(address, p, 16);
			config.lastAddress = address;
		}
#ifdef _WIN32
		SecureZeroMemory(out.pbData, out.cbData);
		LocalFree(out.pbData);
#else
		explicit_bzero(stored.data(), stored.size());
#endif
		return good;
	}

	void Source::savePairs()
	{
		std::string plain;
		{
			std::lock_guard<std::mutex> lock(pairMutex);
			uint32_t head[2] = { PairMagic, static_cast<uint32_t>(paired.size()) };
			plain.append(reinterpret_cast<const char*>(head), sizeof head);
			plain.append(reinterpret_cast<const char*>(secret.data()), secret.size());
			for (const Key& k : paired)
				plain.append(reinterpret_cast<const char*>(k.data()), k.size());
			char address[16] = "";
			snprintf(address, sizeof address, "%s", lastAddress.c_str());
			plain.append(address, sizeof address);
		}
#ifndef _WIN32
		// like an ssh key, only this user can read it
		std::error_code error;
		std::filesystem::create_directories(folder, error);
		mode_t before = umask(077);
		bool done = WriteWhole(folder / "headsets.dat", plain);
		umask(before);
		explicit_bzero(plain.data(), plain.size());
#else
		DATA_BLOB in{ static_cast<DWORD>(plain.size()), reinterpret_cast<BYTE*>(plain.data()) }, out{};
		bool done = CryptProtectData(&in, L"SpaceSync headsets", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out) != 0;
		SecureZeroMemory(plain.data(), plain.size());
		if (done)
		{
			done = WriteWhole(folder / "headsets.dat", std::string(reinterpret_cast<char*>(out.pbData), out.cbData));
			LocalFree(out.pbData);
		}
#endif
		if (!done)
			LOG("Light Sync: the paired headsets could not be saved");
	}

	void Source::post(Message message)
	{
		{
			std::lock_guard<std::mutex> lock(queueMutex);
			if (queue.size() >= MaxQueue)
			{
				auto oldest = std::find_if(queue.begin(), queue.end(), [](const Message& m) { return m.kind == Message::SpotFrame; });
				if (oldest != queue.end())
					queue.erase(oldest);
			}
			queue.push_back(std::move(message));
		}
		queueSignal.notify_one();
	}

	void Source::onConnected(const Key& headset, bool newlyPaired, const ssl_hello& hello)
	{
		{
			std::lock_guard<std::mutex> lock(pairMutex);
			if (newlyPaired)
			{
				if (paired.size() >= MaxPaired)
					paired.erase(paired.begin());
				paired.push_back(headset);
			}
			lastAddress = link.status().address;
		}
		savePairs();
		if (!local)
			connected(headset, hello);
	}

	void Source::connected(const Key& headset, const ssl_hello& hello)
	{
		{
			std::lock_guard<std::mutex> lock(statusMutex);
			sessions++;
		}
		Message m;
		m.kind = Message::Connected;
		m.headset = headset;
		m.frame.count = static_cast<uint8_t>((std::min<int>)(hello.cameras, maxCameras));
		m.type = hello.headset;
		post(std::move(m));
	}

	void Source::onLens(const ssl_camera& c)
	{
		if (!local)
			lens(c);
	}

	void Source::lens(const ssl_camera& c)
	{
		static_assert(SSL_GRID == lensGrid);
		Message m;
		m.kind = Message::LensGrid;
		m.lens = std::make_unique<LensData>();
		m.lens->angle.assign(&c.angle[0][0], &c.angle[0][0] + SSL_GRID * SSL_GRID * 2);
		Lens& l = m.lens->lens;
		l.camera = c.id;
		l.width = c.width;
		l.height = c.height;
		l.headFromCamera = { { c.q[0], c.q[1], c.q[2], c.q[3] }, { c.t[0], c.t[1], c.t[2] } };
		post(std::move(m));
	}

	void Source::onSpots(const ssl_spots& frame, const ssl_spot* list, const ClockFit& clock)
	{
		if (!local)
			spots(frame, list, clock);
	}

	void Source::spots(const ssl_spots& frame, const ssl_spot* spots, const ClockFit& clock)
	{
		static_assert(sizeof(Spot) == sizeof(ssl_spot) && SSL_MAX_SPOTS == maxSpots);
		Message m;
		m.kind = Message::SpotFrame;
		m.frame.camera = frame.camera;
		m.frame.count = frame.count;
		m.frame.sequence = frame.sequence;
		m.frame.exposureNs = frame.exposure_ns;
		m.frame.startNs = frame.start_ns;
		m.spots.resize(frame.count);
		if (frame.count)
			memcpy(m.spots.data(), spots, frame.count * sizeof(Spot));
		m.clock.headsetNs = frame.start_ns;
		m.clock.pcSeconds = clock.toPc(static_cast<double>(frame.start_ns) * 1e-9);
		m.clock.drift = clock.drift;
		m.clock.sigma = clock.sigma;
		post(std::move(m));
	}

	void Source::onRealign()
	{
		LOG("Light Sync: align again, asked for in the headset");
		realign();
	}

	void Source::onLost()
	{
		if (!local)
			lost();
	}

	void Source::lost()
	{
		Message m;
		m.kind = Message::Lost;
		post(std::move(m));
	}

	void Source::onLog(const char* text) { LOG("Light Sync: %s", text); }

	void Source::feedHead()
	{
		exchange.head.since(headCursor, [this](const HeadEvent& e)
		{
			record.head(e);
			if (e.kind == HeadEvent::Sample)
			{
				solver->head(e.sample);
				lastHead = Now();
			}
			else if (e.known)
			{
				solver->headJump(e.sample.epoch, &e.jump, e.sigmaYaw, e.sigmaPlace);
				Placement moved = Compose(PlacementOf(e.jump, 1.0), PlacementOf(last.headsetFromLighthouse, last.scale));
				last.headsetFromLighthouse = RelationOf(moved.rotation, moved.translation);
			}
			else
			{
				renew = true;
				placeStations();
				solver->headJump(e.sample.epoch, nullptr);
				if (lastValid)
					solver->seed(last);
			}
		});
		exchange.devices.since(deviceCursor, [this](const DeviceSample& s)
		{
			record.device(s);
			solver->device(s);
		});
		if (record.active())
		{
			exchange.rawDevices.since(rawDeviceCursor, [this](const RawDevice& d) { record.raw(d); });
			exchange.rawPlacements.since(rawPlacementCursor, [this](const RawPlacement& p) { record.raw(p); });
		}
	}

	void Source::giveLenses()
	{
		Lens list[maxCameras];
		for (size_t i = 0; i < lenses.size(); i++)
		{
			list[i] = lenses[i]->lens;
			list[i].angle = reinterpret_cast<const float(*)[2]>(lenses[i]->angle.data());
		}
		solver->lenses(list, static_cast<int>(lenses.size()));
		if (lenses.size() == lensesExpected)
			record.lenses(list, static_cast<int>(lenses.size()));
	}

	void Source::take(Message& m)
	{
		switch (m.kind)
		{
		case Message::Connected:
			if (!headsetKnown || m.headset != current || profile != &profileOf(m.type))
			{
				if (headsetKnown)
				{
					saveLearned();
					solver->reset();
					lastValid = false;
				}
				current = m.headset;
				headsetKnown = true;
				profile = &profileOf(m.type);
				LOG("Light Sync: headset type %u, profile \"%s\"", static_cast<unsigned>(m.type), profile->name);
				exchange.correctHeadset.store(profile->correctHeadset);
				loadLearned();
			}
			nextFrames = Now() + FrameSeconds;
			frameCounts.clear();
			noFrames = false;
			lenses.clear();
			lenses.reserve(m.frame.count);
			lensesExpected = m.frame.count;
			break;

		case Message::LensGrid:
		{
			auto same = std::find_if(lenses.begin(), lenses.end(), [&](const auto& l) { return l->lens.camera == m.lens->lens.camera; });
			if (same != lenses.end())
				*same = std::move(m.lens);
			else if (lenses.size() < maxCameras)
				lenses.push_back(std::move(m.lens));
			giveLenses();
			break;
		}

		case Message::SpotFrame:
			if (profile)
			{
				FrameCount& c = frameCounts[m.frame.camera];
				const bool brief = m.frame.exposureNs < profile->shortNs;
				(brief ? c.brief : c.full)++;
				(brief ? c.briefNs : c.fullNs) = m.frame.exposureNs;
				c.spotted += brief && m.frame.count;
			}
			solver->clock(m.clock);
			m.frame.spots = m.spots.data();
			record.frame(m.frame, m.clock, Now());
			solver->frame(m.frame);
			break;

		case Message::Lost:
			break;
		}
	}

	void Source::loadLearned()
	{
		solver->useProfile(*profile);
		std::istringstream text(ReadWhole(folder / (KeyName(current) + ".txt")));
		std::string name;
		int version = 0;
		Learned l = profile->start;
		Alignment a;
		uint64_t frame = 0;
		text >> name >> version;
		if (name == "SpaceSyncCameras" && version >= 2 && version <= 4)
		{
			EachNumber(l, [&](double& v) { text >> v; });
			auto& r = a.headsetFromLighthouse;
			text >> r.rotation.w >> r.rotation.x >> r.rotation.y >> r.rotation.z >> r.translation.x >> r.translation.y >> r.translation.z >> a.scale;
			if (version >= 3)
				text >> frame;
			if (version >= 4)
				text >> l.forecast;
			if (text)
			{
				solver->useLearned(l);
				if (frame == heldFrame)
					solver->seed(a);
				LOG("Light Sync: values learned in earlier sessions loaded");
			}
		}
	}

	void Source::saveLearned()
	{
		Learned l;
		if (!unsaved || !headsetKnown || !lastValid || !solver->learned(l))
			return;
		std::ostringstream text;
		text << "SpaceSyncCameras 4\n" << std::setprecision(17);
		EachNumber(l, [&](double& v) { text << v << ' '; });
		const auto& r = last.headsetFromLighthouse;
		text << '\n' << r.rotation.w << ' ' << r.rotation.x << ' ' << r.rotation.y << ' ' << r.rotation.z << ' '
			<< r.translation.x << ' ' << r.translation.y << ' ' << r.translation.z << ' ' << last.scale << '\n' << heldFrame << '\n' << l.forecast << '\n';
		if (WriteWhole(folder / (KeyName(current) + ".txt"), text.str()))
			unsaved = false;
	}

	void Source::saveSight()
	{
		if (!heldFrame)
			return;
		StationShift list[maxStations];
		const int n = solver->shifts(list, maxStations);
		if (n <= 0 || !sight.learn(heldFrame, held, sighted, std::vector<StationShift>(list, list + n)))
			return;
		if (WriteWhole(folder / "sight.txt", sight.text()))
			sight.saved();
		else
			LOG("Light Sync: the base station positions seen by the cameras could not be saved");
	}

	void Source::saveChannels(const Status& s)
	{
		if (!heldFrame || s.state != State::Aligned)
			return;
		bool fresh = false;
		for (const Station& t : rawStations)
		{
			if (t.channel < 1 || t.channel > maxStations)
				continue;
			const ChannelStatus& c = s.channels[t.channel - 1];
			fresh = (c.proven && c.confirmed && memory.confirm(t.id, t.channel)) || fresh;
		}
		if (fresh && !WriteWhole(folder / "stations.txt", memory.text()))
			LOG("Light Sync: the base station channels could not be saved");
	}

	void Source::loadMemory()
	{
		if (memoryRead)
			return;
		memoryRead = true;
		if (sight.read(ReadWhole(folder / "sight.txt")))
			LOG("Light Sync: base station positions seen by the cameras in %.0f session(s) loaded", sight.sessions());
		const std::filesystem::path path = folder / "stations.txt";
		if (memory.read(ReadWhole(path)))
		{
			LOG("Light Sync: base station positions averaged over %.0f measurement(s) loaded", memory.leastCount());
			return;
		}
		SYSTEMTIME clock;
		GetLocalTime(&clock);
		const double timeOfDay = clock.wHour * 3600.0 + clock.wMinute * 60.0 + clock.wSecond;
		for (size_t i = 0; i < history.size(); i++)
		{
			std::ifstream log(history[i], std::ios::binary);
			if (log)
				memory.learnFrom(log, i + 1 < history.size() ? -1.0 : timeOfDay);
		}
		if (memory.empty())
			return;
		LOG("Light Sync: base station positions averaged over %.0f earlier measurement(s) from SteamVR", memory.leastCount());
		if (!WriteWhole(path, memory.text()))
			LOG("Light Sync: the base station positions could not be saved");
	}

	void Source::startOver(const universe::Frame& change)
	{
		Learned kept;
		const bool have = solver->learned(kept);
		solver->reset();
		solver->stations(nullptr, 0);
		if (headsetKnown)
			loadLearned();
		if (have)
			solver->useLearned(kept);
		if (!lastValid)
			return;
		const Placement moved = Compose(PlacementOf(last.headsetFromLighthouse, last.scale), { change.q, change.t, 1.0 });
		last.headsetFromLighthouse = RelationOf(moved.rotation, moved.translation);
		solver->seed(last);
	}

	void Source::placeStations()
	{
		if (memory.observe(rawStations, Now()))
		{
			LOG("Light Sync: base station positions averaged over %.0f measurement(s)", memory.leastCount());
			if (!WriteWhole(folder / "stations.txt", memory.text()))
				LOG("Light Sync: the base station positions could not be saved");
		}

		const StationMemory::Layout seen = StationMemory::layoutOf(rawStations);
		if (seen.empty())
		{
			solver->stations(nullptr, 0);
			return;
		}

		StationMemory::Placed placed;
		const bool on = memoryOn && memory.place(rawStations, renew || heldFrame != memory.frame() ? StationMemory::Layout{} : held, Now(), placed);
		const uint64_t frame = on ? memory.frame() : 0;
		renew = false;

		StationLayout next;
		next.number = given.number;
		next.active = on;
		if (on)
		{
			next.into = placed.into;
			next.places = placed.places;
		}
		if (frame != heldFrame || next.number == 0)
		{
			bool same = heldFrame == 0 && next.number != 0;
			for (const auto& [id, f] : seen)
				same = same && on && universe::FrameDistance(f, next.places.at(id)) < 1e-4;
			heldFrame = frame;
			if (!same)
			{
				next.number = ++exchange.layouts;
				startOver(universe::FrameMul(given.into, universe::FrameInv(next.into)));
			}
		}
		held = next.places;

		bool changed = next.number != given.number || next.active != given.active || next.places.size() != given.places.size();
		for (const auto& [id, f] : next.places)
		{
			auto it = given.places.find(id);
			changed = changed || it == given.places.end() || universe::FrameDistance(f, it->second) > 1e-6;
		}
		if (changed || universe::FrameDistance(next.into, given.into) > 1e-4)
		{
			given = next;
			exchange.layout.publish(given);
			if (on && changed)
				LOG("Light Sync: %zu base stations at their averaged positions, SteamVR's own are up to %.1f cm off%s", seen.size(), placed.furthest * 100.0,
					placed.moved ? ", a moved one is used where SteamVR sees it" : "");
		}

		std::vector<Station> list = on ? memory.stations(rawStations, held) : rawStations;
		record.places(on, list);
		const StationSight::Offsets offsets = on ? sight.offsets(frame, held, memory.layout()) : StationSight::Offsets{};
		if (offsets.empty() != sighted.empty())
			LOG("Light Sync: base station positions seen by the cameras are %s", offsets.empty() ? "not used" : "used");
		sighted = offsets;
		for (Station& s : list)
		{
			auto it = sighted.find(s.id);
			const Vector v = it == sighted.end() ? Vector{} : it->second;
			s.pose.translation = { s.pose.translation.x + v.x, s.pose.translation.y + v.y, s.pose.translation.z + v.z };
			s.proven = s.channel && memory.channel(s.id) == s.channel && placed.agreed.count(s.id);
			record.sight(s.channel, v);
		}
		const int flashing = static_cast<int>(std::count_if(list.begin(), list.end(), [](const Station& s) { return s.flash; }));
		const int turning = static_cast<int>(list.size()) - flashing;
		if (flashing != loggedFlashing || turning != loggedTurning)
			LOG("Light Sync: %d base stations 1.0 and %d base stations 2.0", flashing, turning);
		loggedFlashing = flashing;
		loggedTurning = turning;
		solver->stations(list.data(), static_cast<int>((std::min)(list.size(), static_cast<size_t>(maxStations))));
	}

	void Source::reportFrames(const Status& s)
	{
		if (frameCounts.empty())
		{
			const LinkStatus l = linkStatus();
			if (l.phase == LinkPhase::Connected && !noFrames)
				LOG("Light Sync: connected, but no frames arrive (%s, camera state %d)", l.clockSigma > 0.0 && l.clockSigma < 1.0 ? "clock is fine" : "the headset does not answer the pings", l.cameraState);
			noFrames = l.phase == LinkPhase::Connected;
			return;
		}
		noFrames = false;
		if (s.state == State::Aligned)
			return;
		std::string text;
		for (const auto& [id, c] : frameCounts)
		{
			const bool lens = std::any_of(lenses.begin(), lenses.end(), [&](const auto& l) { return l->lens.camera == id; });
			char part[160];
			snprintf(part, sizeof part, "%scamera %d%s: %d short (%.0f us, %d with spots), %d long (%.0f us)", text.empty() ? "" : " | ", id, lens ? "" : " without lens data",
				c.brief, c.briefNs * 1e-3, c.spotted, c.full, c.fullNs * 1e-3);
			text += part;
		}
		LOG("Light Sync: frames in %.0f s, %s, %s", FrameSeconds, text.c_str(), HintName(s.hint));
	}

	void Source::report(double now)
	{
		Status s = solver->status();
		if (now - lastHead > 2.0)
			s.hint = Hint::NoPose;
		ssl_result r{};
		r.state = static_cast<uint8_t>(s.state);
		r.hint = static_cast<uint8_t>(s.hint);
		for (int i = 0; i < maxStations; i++)
		{
			const ChannelStatus& c = s.channels[i];
			uint16_t bit = static_cast<uint16_t>(1u << i);
			r.known |= c.known ? bit : 0;
			r.confirmed |= c.confirmed ? bit : 0;
			r.candidate |= c.candidate ? bit : 0;
			r.age_ms[i] = c.age >= 0.0 && c.age < 4.0e6 ? static_cast<uint32_t>(c.age * 1000.0) : UINT32_MAX;
		}
		link.setResult(r);
		if (s.state != loggedState)
		{
			LOG("Light Sync: %s (%d of %d base stations confirmed, %d sightings, expected error at the hands %.1f cm)",
				StateName(s.state), s.stationsConfirmed, s.stationsKnown, s.sightings, s.sigmaHand * 100.0);
			if (profile && profile->widestLean > 0.0 && s.state == State::Aligned)
				LOG("Light Sync: the headset's own world leans by about %.1f degrees", solver->leanDegrees());
			loggedState = s.state;
		}
		if (now >= nextFrames)
		{
			nextFrames = now + FrameSeconds;
			reportFrames(s);
			frameCounts.clear();
		}
		Learned l;
		if (s.state == State::Aligned && solver->learned(l) && l.delaySigma > 0.0 && l.delaySigma < LeadSigma)
			exchange.headLead.store(l.delay);
		saveChannels(s);
		{
			std::lock_guard<std::mutex> lock(statusMutex);
			shared = s;
		}
		if (now >= nextSave)
		{
			nextSave = now + SaveSeconds;
			if (s.state == State::Aligned)
			{
				if (solver->learned(l) && std::fabs(l.forecast - loggedForecast) > 0.004)
				{
					LOG("Light Sync: headset poses are predicted by %.0f ms", l.forecast * 1000.0);
					loggedForecast = l.forecast;
				}
				saveLearned();
				saveSight();
			}
		}
	}

	void Source::solve()
	{
		SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
		for (;;)
		{
			try
			{
				loadMemory();
				solver = std::make_unique<WorldSolver>();
				lastValid = false;
				record.open(folder / "record", Now());
				if (headsetKnown)
				{
					loadLearned();
					giveLenses();
				}
				headCursor = exchange.head.end();
				deviceCursor = exchange.devices.end();
				nextReport = 0.0;
				nextSave = Now() + SaveSeconds;
				rawDeviceCursor = exchange.rawDevices.end();
				rawPlacementCursor = exchange.rawPlacements.end();
				exchange.recording.store(record.active());
				std::deque<Message> work;
				for (;;)
				{
					bool again = false, fresh = false;
					{
						std::unique_lock<std::mutex> lock(queueMutex);
						if (!solver->busy())
							queueSignal.wait_for(lock, std::chrono::milliseconds(headsetKnown ? 50 : 500), [this] { return quit || restart || stationsChanged || !queue.empty(); });
						if (quit)
							break;
						work.swap(queue);
						again = restart;
						fresh = stationsChanged;
						restart = stationsChanged = false;
						if (fresh)
						{
							rawStations = stationList;
							memoryOn = memoryWanted;
						}
					}
					if (again)
					{
						record.again(Now());
						Learned kept;
						if (solver->learned(kept))
							solver->useLearned(kept);
						solver->reset();
						renew = true;
					}
					if (fresh)
						record.stations(rawStations);
					if (fresh || again)
						placeStations();
					feedHead();
					for (Message& m : work)
						take(m);
					work.clear();

					double now = Now();
					Alignment a;
					if (solver->step(now, a))
					{
						if (a.immediate)
							LOG("Light Sync: %s, expected error at the hands %.1f cm, scale %.4f", a.level ? "new alignment taken at once" : "alignment for now, the lean of the headset's world is still open", a.sigmaHand * 100.0, a.scale);
						a.layout = given.number;
						record.result(a, now);
						if (a.level)
						{
							last = a;
							lastValid = unsaved = true;
						}
						exchange.alignment.publish(a);
					}
					if (now >= nextReport)
					{
						nextReport = now + 1.0;
						report(now);
						record.flush();
					}
				}
				saveLearned();
				saveSight();
				return;
			}
			catch (const std::exception& e)
			{
				LOG("Light Sync: the alignment stopped with an error (%s)", e.what());
			}
			std::unique_lock<std::mutex> lock(queueMutex);
			queue.clear();
			stationsChanged = true;
			{
				std::lock_guard<std::mutex> inner(statusMutex);
				failures++;
				shared = {};
				if (failures > 3)
					return;
			}
			queueSignal.wait_for(lock, std::chrono::seconds(2), [this] { return quit; });
			if (quit)
				return;
		}
	}

	void Source::status(protocol::LightSyncStatus& out) const
	{
		LinkStatus l = linkStatus();
		out.local = local;
		out.link = static_cast<int32_t>(l.phase);
		out.cameraState = l.cameraState;
		out.cameraReason = l.cameraReason;
		out.frameRate = static_cast<float>(l.framesPerSecond);
		out.clockMs = static_cast<float>(l.clockSigma * 1000.0);
		out.battery = l.battery;
		snprintf(out.name, sizeof out.name, "%s", l.name.c_str());
		snprintf(out.address, sizeof out.address, "%s", l.address.c_str());
		snprintf(out.code, sizeof out.code, "%s", l.code.c_str());
		snprintf(out.firmware, sizeof out.firmware, "%s", l.firmware.c_str());
		memcpy(out.ownKey, own.data(), sizeof out.ownKey);
		out.found = 0;
		for (const FoundHeadset& f : l.found)
		{
			if (out.found >= protocol::MaxLightSyncHeadsets)
				break;
			auto& h = out.headsets[out.found++];
			snprintf(h.name, sizeof h.name, "%s", f.name.c_str());
			snprintf(h.address, sizeof h.address, "%s", f.address.c_str());
			h.paired = f.paired;
			h.open = f.open;
		}

		std::lock_guard<std::mutex> lock(statusMutex);
		out.sessions = sessions;
		out.failed = failures > 3;
		out.state = static_cast<int32_t>(shared.state);
		out.hint = static_cast<int32_t>(shared.hint);
		out.known = out.confirmed = 0;
		for (int i = 0; i < maxStations; i++)
		{
			out.known |= shared.channels[i].known ? 1u << i : 0u;
			out.confirmed |= shared.channels[i].confirmed ? 1u << i : 0u;
		}
		out.sigmaHandM = static_cast<float>(shared.sigmaHand);
		out.missDeg = static_cast<float>(shared.missDegrees);
	}
}
