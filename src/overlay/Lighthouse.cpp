// SPDX-License-Identifier: AGPL-3.0-only
// Added by Shinyflvres, 2026-09-25. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#include "Lighthouse.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Devices.Bluetooth.Advertisement.h>
#include <winrt/Windows.Devices.Bluetooth.GenericAttributeProfile.h>
#include <winrt/Windows.Storage.Streams.h>
#else
#include "Bluez.h"
#include "Folders.h"
#include <windows.h>
#endif

#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <deque>
#include <map>
#include <mutex>
#include <thread>

#ifdef _WIN32
using namespace winrt;
using namespace winrt::Windows::Devices::Bluetooth;
using namespace winrt::Windows::Devices::Bluetooth::Advertisement;
using namespace winrt::Windows::Devices::Bluetooth::GenericAttributeProfile;
using namespace winrt::Windows::Storage::Streams;
#endif

namespace lighthouse
{
	namespace
	{
#ifdef _WIN32
		const guid kControlService{ 0x00001523, 0x1212, 0xefde, { 0x15, 0x23, 0x78, 0x5f, 0xea, 0xbc, 0xd1, 0x24 } };
		const guid kPowerCharacteristic{ 0x00001525, 0x1212, 0xefde, { 0x15, 0x23, 0x78, 0x5f, 0xea, 0xbc, 0xd1, 0x24 } };

#endif

		struct Command
		{
			uint64_t address;
			int mode;
		};

		std::mutex logMutex;

		std::string LogDirectory()
		{
#ifndef _WIN32
			return folders::Data().string();
#else
			const char* localAppData = getenv("LOCALAPPDATA");
			if (localAppData)
			{
				std::string dir = std::string(localAppData) + "\\SpaceSync";
				CreateDirectoryA(dir.c_str(), NULL);
				return dir;
			}
			char path[1024] = {};
			GetModuleFileNameA(nullptr, path, sizeof path);
			std::string dir(path);
			size_t slash = dir.find_last_of("\\/");
			return slash == std::string::npos ? std::string(".") : dir.substr(0, slash);
#endif
		}

		void Log(const char* fmt, ...)
		{
			std::lock_guard<std::mutex> lock(logMutex);
			static std::string dir = LogDirectory();
			FILE* f = fopen((dir + "/lighthouse.log").c_str(), "a");
			if (!f)
				return;
			SYSTEMTIME st;
			GetLocalTime(&st);
			fprintf(f, "[%02d:%02d:%02d.%03d] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
			va_list args;
			va_start(args, fmt);
			vfprintf(f, fmt, args);
			va_end(args);
			fprintf(f, "\n");
			fclose(f);
		}

		std::mutex mutex;
		std::condition_variable wake;
		std::deque<Command> queue;
		std::map<uint64_t, Station> stations;
		std::thread worker;
		bool running = false;
		bool scanning = false;
		bool autoWake = false;
		bool managed = true;
		bool available = true;
		std::string availabilityError;
#ifdef _WIN32
		BluetoothLEAdvertisementWatcher watcher{ nullptr };
#else
		bluez::Scanner& scanner = *new bluez::Scanner;
		std::condition_variable over;
		bool finished = false;
#endif

		struct PassiveInfo
		{
			std::chrono::steady_clock::time_point discovered;
			std::chrono::steady_clock::time_point commanded;
			Power commandedState = Power::Unknown;
			bool refreshRequested = false;
			int advertised = -1;
		};
		std::map<uint64_t, PassiveInfo> passive;

		void SetBusy(uint64_t address, bool busy, const char* error)
		{
			std::lock_guard<std::mutex> lock(mutex);
			auto it = stations.find(address);
			if (it == stations.end())
				return;
			it->second.busy = busy;
			it->second.error = error ? error : "";
		}

		void SetState(uint64_t address, Power state)
		{
			std::lock_guard<std::mutex> lock(mutex);
			auto it = stations.find(address);
			if (it != stations.end())
				it->second.state = state;
		}

#ifdef _WIN32
		template <typename TAsync>
		static auto AwaitTimeout(TAsync const& op, int seconds)
		{
			if (op.wait_for(std::chrono::seconds(seconds)) != winrt::Windows::Foundation::AsyncStatus::Completed)
			{
				op.Cancel();
				throw hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
			}
			return op.GetResults();
		}
#endif

		Power DecodePower(uint8_t raw)
		{
			if (raw == 0x00)
				return Power::Sleep;
			if (raw == 0x02)
				return Power::Standby;
			return Power::Awake;
		}

#ifdef _WIN32
		GattCharacteristic FindPowerCharacteristic(BluetoothLEDevice& device)
		{
			auto services = AwaitTimeout(device.GetGattServicesForUuidAsync(kControlService, BluetoothCacheMode::Uncached), 6);
			if (services.Status() != GattCommunicationStatus::Success || services.Services().Size() == 0)
				return nullptr;
			for (auto const& service : services.Services())
			{
				auto chars = AwaitTimeout(service.GetCharacteristicsForUuidAsync(kPowerCharacteristic, BluetoothCacheMode::Uncached), 6);
				if (chars.Status() == GattCommunicationStatus::Success && chars.Characteristics().Size() > 0)
					return chars.Characteristics().GetAt(0);
			}
			return nullptr;
		}

		const char* Attempt(const Command& cmd)
		{
			const char* failure = nullptr;
			try
			{
				BluetoothLEDevice device = AwaitTimeout(BluetoothLEDevice::FromBluetoothAddressAsync(cmd.address), 6);
				if (!device)
					failure = "not reachable";
				else
				{
					GattCharacteristic ch = FindPowerCharacteristic(device);
					if (!ch)
						failure = "no power control found";
					else if (cmd.mode < 0)
					{
						auto read = AwaitTimeout(ch.ReadValueAsync(BluetoothCacheMode::Uncached), 6);
						if (read.Status() != GattCommunicationStatus::Success)
							failure = "state read failed";
						else
						{
							auto buffer = read.Value();
							if (buffer && buffer.Length() > 0)
							{
								DataReader reader = DataReader::FromBuffer(buffer);
								uint8_t raw = reader.ReadByte();
								Power state = DecodePower(raw);
								SetState(cmd.address, state);
								Log("%012llx reports state 0x%02x (%s)", (unsigned long long)cmd.address, raw,
									state == Power::Sleep ? "sleeping" : (state == Power::Standby ? "standby" : "awake"));
							}
						}
					}
					else
					{
						uint8_t value = cmd.mode == (int)Power::Awake ? 0x01 : (cmd.mode == (int)Power::Standby ? 0x02 : 0x00);
						DataWriter writer;
						writer.WriteByte(value);
						auto status = AwaitTimeout(ch.WriteValueAsync(writer.DetachBuffer(), GattWriteOption::WriteWithResponse), 6);
						if (status != GattCommunicationStatus::Success)
							failure = "write rejected (old firmware?)";
						else
						{
							SetState(cmd.address, (Power)cmd.mode);
							std::lock_guard<std::mutex> lock(mutex);
							auto& info = passive[cmd.address];
							info.commanded = std::chrono::steady_clock::now();
							info.commandedState = (Power)cmd.mode;
						}
					}
				}
				if (device)
					device.Close();
			}
			catch (...)
			{
				failure = "bluetooth error";
			}
			return failure;
		}
#else
		const char* Attempt(const Command& cmd)
		{
			int raw = -1;
			const char* failure = bluez::Power(cmd.address, cmd.mode, raw);
			if (failure)
				return failure;
			if (cmd.mode >= 0)
			{
				SetState(cmd.address, (Power)cmd.mode);
				std::lock_guard<std::mutex> lock(mutex);
				auto& info = passive[cmd.address];
				info.commanded = std::chrono::steady_clock::now();
				info.commandedState = (Power)cmd.mode;
			}
			else if (raw >= 0)
			{
				Power state = DecodePower((uint8_t)raw);
				SetState(cmd.address, state);
				Log("%012llx reports state 0x%02x (%s)", (unsigned long long)cmd.address, raw,
					state == Power::Sleep ? "sleeping" : (state == Power::Standby ? "standby" : "awake"));
			}
			return nullptr;
		}
#endif

		void Process(const Command& cmd)
		{
			SetBusy(cmd.address, true, nullptr);
			const char* what = cmd.mode < 0 ? "refresh" : (cmd.mode == (int)Power::Awake ? "wake" : (cmd.mode == (int)Power::Standby ? "standby" : "sleep"));
			const char* failure = nullptr;
			for (int attempt = 0; attempt < 3; attempt++)
			{
				failure = Attempt(cmd);
				if (!failure)
					break;
				Log("%012llx %s attempt %d failed: %s", (unsigned long long)cmd.address, what, attempt + 1, failure);
				{
					std::lock_guard<std::mutex> lock(mutex);
					if (!running)
						break;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(400));
			}
			Log("%012llx %s -> %s", (unsigned long long)cmd.address, what, failure ? failure : "ok");
			SetBusy(cmd.address, false, failure);
		}

		void WorkerLoop()
		{
#ifdef _WIN32
			init_apartment(apartment_type::multi_threaded);
#endif
			for (;;)
			{
				Command cmd{};
				{
					std::unique_lock<std::mutex> lock(mutex);
					wake.wait(lock, [] { return !running || !queue.empty(); });
					if (!running)
						break;
					cmd = queue.front();
					queue.pop_front();
				}
				Process(cmd);
			}
#ifdef _WIN32
			uninit_apartment();
#else
			std::lock_guard<std::mutex> lock(mutex);
			finished = true;
			over.notify_all();
#endif
		}

#ifdef _WIN32
		int AdvertisedPower(BluetoothLEAdvertisementReceivedEventArgs const& args)
		{
			for (auto const& data : args.Advertisement().ManufacturerData())
			{
				if (data.CompanyId() != 0x055D || data.Data().Length() < 7)
					continue;
				DataReader reader = DataReader::FromBuffer(data.Data());
				uint8_t bytes[7];
				for (auto& b : bytes)
					b = reader.ReadByte();
				return bytes[4];
			}
			return -1;
		}
#endif

		void ApplyAdvertisedPower(uint64_t address, int raw)
		{
			bool changed = false;
			Power state = DecodePower((uint8_t)raw);
			{
				std::lock_guard<std::mutex> lock(mutex);
				auto it = stations.find(address);
				if (it == stations.end())
					return;
				auto& info = passive[address];
				auto now = std::chrono::steady_clock::now();
				bool recentCommand = info.commandedState != Power::Unknown && now - info.commanded < std::chrono::seconds(8);
				if (it->second.busy || (recentCommand && state != info.commandedState))
					return;
				changed = info.advertised != raw;
				info.advertised = raw;
				it->second.state = state;
			}
			if (changed)
				Log("%012llx advertises state 0x%02x (%s)", (unsigned long long)address, raw,
					state == Power::Sleep ? "sleeping" : (state == Power::Standby ? "standby" : "awake"));
		}

		void OnStation(uint64_t address, const std::string& name, int rssi, int advertised)
		{
			bool named = name.size() >= 5 && name.compare(0, 4, "LHB-") == 0 && name != "LHB-00000000";

			bool fresh = false;
			bool wake = false;
			bool refresh = false;
			{
				std::lock_guard<std::mutex> lock(mutex);
				if (!managed)
					return;
				auto it = stations.find(address);
				if (it == stations.end())
				{
					if (!named)
						return;
					Station s;
					s.address = address;
					s.name = name;
					s.rssi = rssi;
					stations[address] = s;
					passive[address].discovered = std::chrono::steady_clock::now();
					fresh = true;
					wake = autoWake;
				}
				else
				{
					it->second.rssi = rssi;
					auto& info = passive[address];
					if (it->second.state == Power::Unknown && advertised < 0 && !info.refreshRequested && !it->second.busy
						&& std::chrono::steady_clock::now() - info.discovered > std::chrono::seconds(3))
					{
						info.refreshRequested = true;
						refresh = true;
					}
				}
			}
			if (advertised >= 0)
				ApplyAdvertisedPower(address, advertised);
			if (fresh)
			{
				Log("found %s (%012llx, %d dBm)%s", name.c_str(), (unsigned long long)address, rssi, wake ? ", auto-wake" : "");
				if (wake)
					RequestPower(address, Power::Awake);
			}
			if (refresh)
			{
				Log("%012llx sends no power state in its advertisement, reading it over GATT", (unsigned long long)address);
				RequestRefresh(address);
			}
		}

#ifdef _WIN32
		void OnAdvertisement(BluetoothLEAdvertisementWatcher const&, BluetoothLEAdvertisementReceivedEventArgs const& args)
		{
			std::wstring w(args.Advertisement().LocalName().c_str());
			OnStation(args.BluetoothAddress(), std::string(w.begin(), w.end()), args.RawSignalStrengthInDBm(), AdvertisedPower(args));
		}
#endif
	}

	void Init()
	{
		std::lock_guard<std::mutex> lock(mutex);
		if (running)
			return;
		running = true;
		worker = std::thread(WorkerLoop);
	}

	void Shutdown()
	{
		{
			std::lock_guard<std::mutex> lock(mutex);
			if (!running)
				return;
			running = false;
			queue.clear();
		}
		wake.notify_all();
		if (worker.joinable())
		{
#ifdef _WIN32
			HANDLE h = (HANDLE)worker.native_handle();
			DWORD rc = WaitForSingleObject(h, 10000);
			const bool ended = rc == WAIT_OBJECT_0;
#else
			std::unique_lock<std::mutex> lock(mutex);
			const bool ended = over.wait_for(lock, std::chrono::seconds(10), [] { return finished; });
			lock.unlock();
#endif
			if (ended)
				worker.join();
			else
			{
				Log("shutdown: worker still blocked in bluetooth, detaching");
				worker.detach();
			}
		}
#ifdef _WIN32
		try
		{
			if (scanning && watcher)
				watcher.Stop();
		}
		catch (...) {}
		watcher = nullptr;
#else
		scanner.stop();
#endif
		scanning = false;
	}

	void EnsureScanning()
	{
		{
			std::lock_guard<std::mutex> lock(mutex);
			if (scanning || !available || !managed)
				return;
		}
		bool ok = true;
#ifdef _WIN32
		BluetoothLEAdvertisementWatcher created{ nullptr };
		try
		{
			created = BluetoothLEAdvertisementWatcher();
			created.ScanningMode(BluetoothLEScanningMode::Active);
			created.Received(&OnAdvertisement);
			created.Start();
		}
		catch (...)
		{
			ok = false;
		}
#else
		ok = scanner.start([](const bluez::Heard& h) { OnStation(h.address, h.name, h.rssi, h.power); });
#endif
		std::lock_guard<std::mutex> lock(mutex);
		if (ok)
		{
#ifdef _WIN32
			watcher = created;
#endif
			scanning = true;
			Log("scanning started");
		}
		else
		{
			available = false;
			availabilityError = "Bluetooth LE is not available on this system";
			Log("bluetooth LE unavailable");
		}
	}

	bool Scanning()
	{
		std::lock_guard<std::mutex> lock(mutex);
		return scanning;
	}

	bool Available()
	{
		std::lock_guard<std::mutex> lock(mutex);
		return available;
	}

	std::string AvailabilityError()
	{
		std::lock_guard<std::mutex> lock(mutex);
		return availabilityError;
	}

	std::vector<Station> Stations()
	{
		std::lock_guard<std::mutex> lock(mutex);
		std::vector<Station> out;
		for (auto const& kv : stations)
			out.push_back(kv.second);
		return out;
	}

	void RequestPower(uint64_t address, Power mode)
	{
		{
			std::lock_guard<std::mutex> lock(mutex);
			if (!running || !managed)
				return;
			queue.push_back({ address, (int)mode });
		}
		wake.notify_one();
	}

	void RequestPowerAll(Power mode)
	{
		{
			std::lock_guard<std::mutex> lock(mutex);
			if (!running || !managed)
				return;
			for (auto const& kv : stations)
				queue.push_back({ kv.first, (int)mode });
		}
		wake.notify_one();
	}

	void RequestRefresh(uint64_t address)
	{
		{
			std::lock_guard<std::mutex> lock(mutex);
			if (!running || !managed)
				return;
			queue.push_back({ address, -1 });
		}
		wake.notify_one();
	}

	void Note(const char* message)
	{
		Log("app: %s", message);
	}

	std::string LogPath()
	{
		return LogDirectory() + "/lighthouse.log";
	}

	void BeginPowerDownAll(Power mode)
	{
		size_t known = 0;
		{
			std::lock_guard<std::mutex> lock(mutex);
			known = stations.size();
		}
		Log("exit: %s initiated for %d station(s), window stays until done", mode == Power::Sleep ? "sleep" : "standby", (int)known);
		RequestPowerAll(mode);
	}

	bool Idle()
	{
		std::lock_guard<std::mutex> lock(mutex);
		if (!queue.empty())
			return false;
		for (auto const& kv : stations)
			if (kv.second.busy)
				return false;
		return true;
	}

	void SetAutoWake(bool enabled)
	{
		std::lock_guard<std::mutex> lock(mutex);
		autoWake = enabled;
		Log("auto-wake %s", enabled ? "enabled" : "disabled");
	}

	void SetManaged(bool enabled)
	{
#ifdef _WIN32
		BluetoothLEAdvertisementWatcher stopping{ nullptr };
#endif
		{
			std::lock_guard<std::mutex> lock(mutex);
			if (managed == enabled)
				return;
			managed = enabled;
			if (!enabled)
			{
				queue.clear();
				stations.clear();
				passive.clear();
#ifdef _WIN32
				if (scanning)
					stopping = watcher;
				watcher = nullptr;
#endif
				scanning = false;
			}
		}
#ifdef _WIN32
		try
		{
			if (stopping)
				stopping.Stop();
		}
		catch (...) {}
#else
		if (!enabled)
			scanner.stop();
#endif
		Log("basestation management %s", enabled ? "enabled" : "disabled, bluetooth scanning stopped");
	}

	bool Managed()
	{
		std::lock_guard<std::mutex> lock(mutex);
		return managed;
	}

	void PowerDownAllAndWait(Power mode, int timeoutMs)
	{
		size_t known = 0;
		{
			std::lock_guard<std::mutex> lock(mutex);
			known = stations.size();
		}
		int budget = (int)known * 6000;
		if (budget < timeoutMs) budget = timeoutMs;
		timeoutMs = budget;
		const char* what = mode == Power::Sleep ? "sleep" : "standby";
		Log("exit: sending %s to %d known station(s), budget %d ms", what, (int)known, timeoutMs);
		RequestPowerAll(mode);
		auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
		for (;;)
		{
			{
				std::lock_guard<std::mutex> lock(mutex);
				if (!running)
					return;
				bool pending = !queue.empty();
				for (auto const& kv : stations)
					pending = pending || kv.second.busy;
				if (!pending)
					break;
			}
			if (std::chrono::steady_clock::now() > deadline)
			{
				Log("exit: %s wait timed out", what);
				return;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
		}
		Log("exit: %s commands completed, verifying states", what);

		{
			std::lock_guard<std::mutex> lock(mutex);
			if (!running)
				return;
			for (auto const& kv : stations)
				queue.push_back({ kv.first, -1 });
		}
		wake.notify_one();
		auto verifyDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
		for (;;)
		{
			{
				std::lock_guard<std::mutex> lock(mutex);
				if (!running)
					return;
				bool pending = !queue.empty();
				for (auto const& kv : stations)
					pending = pending || kv.second.busy;
				if (!pending)
				{
					Log("exit: state verification done");
					return;
				}
			}
			if (std::chrono::steady_clock::now() > verifyDeadline)
			{
				Log("exit: state verification timed out");
				return;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
		}
	}
}
