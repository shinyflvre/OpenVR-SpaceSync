// SPDX-License-Identifier: AGPL-3.0-only
// Added for SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#ifndef _WIN32
#include "TimingLog.h"
#include "Folders.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <sys/resource.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace timing
{
	static constexpr int Devices = 64;
	static constexpr uintmax_t MaxBytes = 64ull * 1024 * 1024;

	struct Spread
	{
		uint64_t count = 0;
		double sum = 0.0, worst = 0.0;
		// powers of two of a microsecond
		std::array<uint32_t, 24> steps{};

		void add(double us)
		{
			count++;
			sum += us;
			worst = (std::max)(worst, us);
			int i = 0;
			for (double v = us; v >= 1.0 && i < 23; v *= 0.5)
				i++;
			steps[i]++;
		}
		double mean() const { return count ? sum / count / 1000.0 : 0.0; }
		double most() const { return worst / 1000.0; }
		// 99 of 100 are below this
		double p99() const
		{
			uint64_t left = count - count / 100;
			for (int i = 0; i < 24; i++)
			{
				if (steps[i] >= left)
					return (std::min)(worst, static_cast<double>(1u << i)) / 1000.0;
				left -= steps[i];
			}
			return most();
		}
	};

	struct Device
	{
		Spread own, host, gap, age;
		int64_t last = 0;
	};

	struct Numbers
	{
		std::array<Device, Devices> devices;
		Spread input, inputAge, frame, frameGap;
		int64_t lastFrame = 0;
		std::map<int, uint32_t> callers;
	};

	static std::mutex mutex;
	static Numbers numbers;
	static double smoothing = 0.0, turnLead = -1.0, moveLead = -1.0;
	static std::mutex stopMutex;
	static std::condition_variable stopSignal;
	static bool stopping = false;
	static std::thread worker;

	int64_t Now()
	{
		timespec t = {};
		clock_gettime(CLOCK_MONOTONIC, &t);
		return t.tv_sec * 1000000000ll + t.tv_nsec;
	}

	static int Me()
	{
		static thread_local const int id = gettid();
		return id;
	}

	void Pose(uint32_t id, double age, int64_t begin, int64_t own, int64_t end)
	{
		if (id >= Devices)
			return;
		std::lock_guard<std::mutex> lock(mutex);
		Device& d = numbers.devices[id];
		d.own.add((own - begin) / 1000.0);
		d.host.add((end - own) / 1000.0);
		if (d.last)
			d.gap.add((begin - d.last) / 1000.0);
		d.age.add((std::max)(0.0, -age * 1e6));
		d.last = begin;
		numbers.callers[Me()]++;
	}

	void Input(double age, int64_t begin, int64_t end)
	{
		std::lock_guard<std::mutex> lock(mutex);
		numbers.input.add((end - begin) / 1000.0);
		numbers.inputAge.add((std::max)(0.0, -age * 1e6));
		numbers.callers[Me()]++;
	}

	void Frame(int64_t begin, int64_t end)
	{
		std::lock_guard<std::mutex> lock(mutex);
		numbers.frame.add((end - begin) / 1000.0);
		if (numbers.lastFrame)
			numbers.frameGap.add((begin - numbers.lastFrame) / 1000.0);
		numbers.lastFrame = begin;
		numbers.callers[Me()]++;
	}

	void Settings(double s, double turn, double move)
	{
		std::lock_guard<std::mutex> lock(mutex);
		smoothing = s;
		turnLead = turn;
		moveLead = move;
	}

	struct Task
	{
		std::string name;
		double ran = 0.0, waited = 0.0;
		int nice = 0;
	};

	static std::string Line(const std::filesystem::path& p)
	{
		std::ifstream f(p);
		std::string s;
		std::getline(f, s);
		return s;
	}

	// seconds of CPU time and seconds spent waiting for a free CPU
	static std::map<int, Task> Threads()
	{
		std::map<int, Task> all;
		std::error_code error;
		for (std::filesystem::directory_iterator it("/proc/self/task", error), last; !error && it != last; it.increment(error))
		{
			Task t;
			unsigned long long ran = 0, waited = 0;
			if (std::sscanf(Line(it->path() / "schedstat").c_str(), "%llu %llu", &ran, &waited) != 2)
				continue;
			t.name = Line(it->path() / "comm");
			t.ran = ran * 1e-9;
			t.waited = waited * 1e-9;
			const int id = std::atoi(it->path().filename().c_str());
			t.nice = getpriority(PRIO_PROCESS, id);
			all[id] = t;
		}
		return all;
	}

	static std::map<int, Task> Programs()
	{
		std::map<int, Task> all;
		std::error_code error;
		const double tick = 1.0 / sysconf(_SC_CLK_TCK);
		for (std::filesystem::directory_iterator it("/proc", error), last; !error && it != last; it.increment(error))
		{
			const std::string id = it->path().filename();
			if (id.empty() || id[0] < '0' || id[0] > '9')
				continue;
			const std::string s = Line(it->path() / "stat");
			const size_t open = s.find('('), close = s.rfind(')');
			unsigned long long user = 0, kernel = 0;
			if (open == std::string::npos || close == std::string::npos ||
				std::sscanf(s.c_str() + close + 1, " %*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %llu %llu", &user, &kernel) != 2)
				continue;
			Task t;
			t.name = s.substr(open + 1, close - open - 1);
			t.ran = (user + kernel) * tick;
			all[std::atoi(id.c_str())] = t;
		}
		return all;
	}

	static void Machine(double& busy, double& total)
	{
		std::istringstream line(Line("/proc/stat"));
		std::string name;
		line >> name;
		double v = 0.0;
		busy = total = 0.0;
		for (int i = 0; i < 8 && line >> v; i++)
		{
			total += v;
			if (i != 3 && i != 4)
				busy += v;
		}
	}

	static void Run()
	{
		setpriority(PRIO_PROCESS, gettid(), 10);
		const std::filesystem::path path = folders::Data() / "spacesync_timing.log";
		std::error_code error;
		if (std::filesystem::file_size(path, error) > MaxBytes && !error)
			std::filesystem::rename(path, folders::Data() / "spacesync_timing.old.log", error);
		FILE* file = std::fopen(path.c_str(), "a");
		if (!file)
			return;
		std::fprintf(file, "\n=== started, %u CPU threads. All times in ms: mean / 99 of 100 / worst ===\n", std::thread::hardware_concurrency());

		std::map<int, Task> threads = Threads(), programs = Programs();
		double busy = 0.0, total = 0.0;
		Machine(busy, total);
		int64_t from = Now();

		for (;;)
		{
			bool last = false;
			{
				std::unique_lock<std::mutex> lock(stopMutex);
				last = stopSignal.wait_for(lock, std::chrono::seconds(10), [] { return stopping; });
			}
			Numbers n;
			double s = 0.0, turn = 0.0, move = 0.0;
			{
				std::lock_guard<std::mutex> lock(mutex);
				n = numbers;
				numbers = Numbers();
				for (int i = 0; i < Devices; i++)
					numbers.devices[i].last = n.devices[i].last;
				numbers.lastFrame = n.lastFrame;
				s = smoothing;
				turn = turnLead;
				move = moveLead;
			}
			const int64_t now = Now();
			const double seconds = (std::max)(0.001, (now - from) * 1e-9);
			from = now;

			const std::time_t clock = std::time(nullptr);
			tm local = {};
			localtime_r(&clock, &local);
			double busyNow = 0.0, totalNow = 0.0;
			Machine(busyNow, totalNow);
			std::fprintf(file, "[%02d:%02d:%02d] %.1f s, CPU %.0f %%, smoothing %.0f %%, lead turn %.0f move %.0f ms\n", local.tm_hour, local.tm_min, local.tm_sec,
				seconds, totalNow > total ? 100.0 * (busyNow - busy) / (totalNow - total) : 0.0, s, turn * 1000.0, move * 1000.0);
			busy = busyNow;
			total = totalNow;

			auto put = [file](const char* name, const Spread& v) { std::fprintf(file, " | %s %.3f / %.3f / %.2f", name, v.mean(), v.p99(), v.most()); };
			for (int i = 0; i < Devices; i++)
			{
				const Device& d = n.devices[i];
				if (!d.own.count)
					continue;
				std::fprintf(file, "  device %d: %.0f poses/s", i, d.own.count / seconds);
				put("in SpaceSync", d.own);
				put("in SteamVR", d.host);
				put("between poses", d.gap);
				put("age", d.age);
				std::fprintf(file, "\n");
			}
			if (n.input.count)
			{
				std::fprintf(file, "  inputs: %.0f/s", n.input.count / seconds);
				put("in SteamVR", n.input);
				put("age", n.inputAge);
				std::fprintf(file, "\n");
			}
			if (n.frame.count)
			{
				std::fprintf(file, "  main loop: %.0f/s", n.frame.count / seconds);
				put("in SpaceSync", n.frame);
				put("between", n.frameGap);
				std::fprintf(file, "\n");
			}

			// the threads that bring poses, and the busiest others
			std::map<int, Task> threadsNow = Threads();
			std::vector<std::pair<double, std::string>> lines;
			for (const auto& [id, t] : threadsNow)
			{
				auto old = threads.find(id);
				const double ran = 100.0 * (t.ran - (old == threads.end() ? 0.0 : old->second.ran)) / seconds;
				const double waited = 100.0 * (t.waited - (old == threads.end() ? 0.0 : old->second.waited)) / seconds;
				const bool caller = n.callers.count(id) > 0;
				if (!caller && ran < 1.0 && waited < 1.0)
					continue;
				char text[160];
				std::snprintf(text, sizeof text, "  thread %d %s%s: running %.1f %%, waiting for a CPU %.1f %%, nice %d\n", id, t.name.c_str(), caller ? " (poses)" : "", ran, waited, t.nice);
				lines.push_back({ (caller ? 1000.0 : 0.0) + ran + waited, text });
			}
			threads = std::move(threadsNow);
			std::sort(lines.rbegin(), lines.rend());
			for (size_t i = 0; i < lines.size() && i < 14; i++)
				std::fputs(lines[i].second.c_str(), file);

			std::map<int, Task> programsNow = Programs();
			std::vector<std::pair<double, std::string>> top;
			for (const auto& [id, t] : programsNow)
			{
				auto old = programs.find(id);
				const double ran = 100.0 * (t.ran - (old == programs.end() ? t.ran : old->second.ran)) / seconds;
				if (ran >= 3.0 || (t.name.starts_with("SpaceSync") && ran > 0.0))
					top.push_back({ ran, t.name });
			}
			programs = std::move(programsNow);
			std::sort(top.rbegin(), top.rend());
			std::fprintf(file, "  programs (100 %% is one CPU thread):");
			for (size_t i = 0; i < top.size(); i++)
				if (i < 10 || top[i].second.starts_with("SpaceSync"))
					std::fprintf(file, " %s %.0f %%,", top[i].second.c_str(), top[i].first);
			std::fprintf(file, "\n");
			std::fflush(file);
			if (last)
				break;
		}
		std::fclose(file);
	}

	void Start()
	{
		if (worker.joinable())
			return;
		stopping = false;
		worker = std::thread(Run);
	}

	void Stop()
	{
		{
			std::lock_guard<std::mutex> lock(stopMutex);
			stopping = true;
		}
		stopSignal.notify_all();
		if (worker.joinable())
			worker.join();
	}
}
#endif
