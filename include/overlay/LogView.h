// SPDX-License-Identifier: AGPL-3.0-only
// Added for SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <imgui.h>

struct LogLine
{
	uint64_t number = 0;
	std::string text;
};

class LogReader
{
public:
	static constexpr size_t Most = 5000;
	static constexpr size_t Longest = 2000;

	struct News
	{
		bool fresh = false;
		bool found = false;
		uint64_t total = 0;
		uint64_t matches = 0;
		std::deque<LogLine> lines;
	};

	~LogReader() { Stop(); }
	void Start(const std::filesystem::path& path, const std::string& search);
	void Stop();
	bool Take(News& news);

private:
	void Run(const std::filesystem::path& path, const std::string& search);

	std::thread worker_;
	std::mutex mutex_;
	std::condition_variable wake_;
	std::atomic<bool> stop_{ false };
	News news_;
	bool changed_ = false;
};

class LogView
{
public:
	void Render(ImVec2 pos, ImVec2 size);
	void Close();

private:
	void Restart();
	void Collect();
	void Layout(int columns);
	void RenderLines(ImVec2 a, ImVec2 b);
	void Copy() const;

	LogReader reader_;
	std::deque<LogLine> lines_;
	std::vector<uint32_t> rows_;
	int columns_ = 0;
	int file_ = 0;
	char search_[128] = {};
	std::string needle_;
	std::string status_;
	bool open_ = false;
	bool known_ = false;
	bool found_ = false;
	bool dirty_ = false;
	bool follow_ = true;
	uint64_t total_ = 0;
	uint64_t matches_ = 0;
	float line_ = 1.0f;
	float target_ = 0.0f;
	float applied_ = 0.0f;
	double startedAt_ = 0.0;
	double copiedAt_ = -1e9;
};
