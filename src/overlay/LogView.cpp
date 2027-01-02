// SPDX-License-Identifier: AGPL-3.0-only
// Added for SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#include "LogView.h"
#include "Folders.h"
#include "Lighthouse.h"
#include "Localization.h"
#include "Widgets.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>

#include <openvr.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#else
#include <SDL3/SDL.h>
#endif

using namespace ui;

namespace
{
	std::string Lower(std::string text)
	{
		for (char& c : text)
			if (c >= 'A' && c <= 'Z')
				c += 'a' - 'A';
		return text;
	}

	std::filesystem::path PathOf(int file)
	{
		if (file == 1)
			return lighthouse::LogPath();
#ifdef _WIN32
		char runtime[4096] = {};
		uint32_t needed = 0;
		if (!vr::VR_GetRuntimePath(runtime, sizeof runtime, &needed) || !runtime[0])
			return {};
		return std::filesystem::path(reinterpret_cast<const char8_t*>(runtime)) / "spacesync_driver.log";
#else
		return folders::Data() / "spacesync_driver.log";
#endif
	}

	void OpenFolder(std::filesystem::path file)
	{
		std::error_code error;
		file.make_preferred();
#ifdef _WIN32
		if (std::filesystem::exists(file, error))
			ShellExecuteW(nullptr, L"open", L"explorer.exe", (L"/select,\"" + file.wstring() + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
		else
			ShellExecuteW(nullptr, L"open", file.parent_path().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
		SDL_OpenURL(("file://" + file.parent_path().string()).c_str());
#endif
	}

	std::string Grouped(uint64_t value)
	{
		std::string text = std::to_string(value);
		for (int at = (int)text.size() - 3; at > 0; at -= 3)
			text.insert((size_t)at, ",");
		return text;
	}

	bool Starts(char c) { return (c & 0xC0) != 0x80; }
	int Cells(char c) { return !Starts(c) ? 0 : (unsigned char)c >= 0xE0 ? 2 : 1; }

	int Columns(const std::string& text, size_t from, size_t to)
	{
		int columns = 0;
		for (size_t i = from; i < to; i++)
			columns += Cells(text[i]);
		return columns;
	}

	size_t Stamp(const std::string& text)
	{
		if (text.empty() || text[0] != '[')
			return 0;
		const size_t end = text.find("] ");
		return end == std::string::npos || end > 16 ? 0 : end + 2;
	}

	size_t RowEnd(const std::string& text, size_t from, int columns)
	{
		size_t at = from, space = from;
		int used = 0;
		while (at < text.size())
		{
			const int cells = Cells(text[at]);
			if (used + cells > columns && at > from)
				break;
			used += cells;
			if (text[at] == ' ')
				space = at;
			at++;
		}
		if (at >= text.size() || text[at] == ' ')
			return at;
		return space > from ? space : at;
	}

	template <typename Each>
	void Rows(const std::string& text, int columns, Each each)
	{
		const size_t stamp = Stamp(text);
		const int indent = (int)stamp < columns / 2 ? (int)stamp : 0;
		size_t from = 0;
		int row = 0;
		do
		{
			const size_t end = RowEnd(text, from, row == 0 ? columns : columns - indent);
			each(row, from, end, row == 0 ? 0 : indent);
			from = end < text.size() && text[end] == ' ' ? end + 1 : end;
			row++;
		} while (from < text.size());
	}
}

void LogReader::Start(const std::filesystem::path& path, const std::string& search)
{
	Stop();
	stop_ = false;
	news_ = {};
	changed_ = false;
	worker_ = std::thread([this, path, search] { Run(path, Lower(search)); });
}

void LogReader::Stop()
{
	{
		std::lock_guard<std::mutex> lock(mutex_);
		stop_ = true;
	}
	wake_.notify_all();
	if (worker_.joinable())
		worker_.join();
}

bool LogReader::Take(News& news)
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (!changed_)
		return false;
	news = std::move(news_);
	news_.fresh = false;
	news_.lines.clear();
	changed_ = false;
	return true;
}

void LogReader::Run(const std::filesystem::path& path, const std::string& search)
{
	std::vector<char> buffer(256 * 1024);
	std::string rest;
	uint64_t offset = 0, total = 0, matches = 0;
	bool fresh = true;
	while (!stop_)
	{
		std::deque<LogLine> lines;
		bool found = false;
		{
			std::ifstream file(path, std::ios::binary);
			found = file.is_open();
			file.seekg(0, std::ios::end);
			const uint64_t size = found ? (uint64_t)std::max<std::streamoff>(0, file.tellg()) : 0;
			if (size < offset)
			{
				offset = total = matches = 0;
				rest.clear();
				fresh = true;
			}
			file.seekg((std::streamoff)offset);
			while (!stop_ && offset < size)
			{
				file.read(buffer.data(), (std::streamsize)std::min<uint64_t>(buffer.size(), size - offset));
				const size_t got = (size_t)file.gcount();
				if (got == 0)
					break;
				offset += got;
				const char* at = buffer.data();
				const char* const end = at + got;
				while (at < end)
				{
					const char* const stop = static_cast<const char*>(std::memchr(at, '\n', (size_t)(end - at)));
					const char* const until = stop ? stop : end;
					if (rest.size() < Longest)
						rest.append(at, std::min((size_t)(until - at), Longest - rest.size()));
					if (!stop)
						break;
					at = stop + 1;
					total++;
					if (search.empty() || Lower(rest).find(search) != std::string::npos)
					{
						matches++;
						for (char& c : rest)
							if ((unsigned char)c < 32)
								c = ' ';
						rest.erase(rest.find_last_not_of(' ') + 1);
						lines.push_back({ total, std::move(rest) });
						if (lines.size() > Most)
							lines.pop_front();
					}
					rest.clear();
				}
			}
		}

		std::unique_lock<std::mutex> lock(mutex_);
		if (stop_)
			return;
		if (fresh)
			news_.lines.clear();
		news_.fresh |= fresh;
		changed_ |= fresh || news_.total != total || news_.found != found;
		news_.found = found;
		news_.total = total;
		news_.matches = matches;
		for (LogLine& line : lines)
			news_.lines.push_back(std::move(line));
		while (news_.lines.size() > Most)
			news_.lines.pop_front();
		fresh = false;
		wake_.wait_for(lock, std::chrono::milliseconds(500), [this] { return stop_.load(); });
	}
}

void LogView::Close()
{
	if (!open_)
		return;
	open_ = false;
	columns_ = 0;
	status_.clear();
	reader_.Stop();
	std::deque<LogLine>().swap(lines_);
	std::vector<uint32_t>().swap(rows_);
}

void LogView::Restart()
{
	open_ = true;
	known_ = false;
	follow_ = true;
	needle_ = Lower(search_);
	startedAt_ = ImGui::GetTime();
	reader_.Start(PathOf(file_), search_);
}

void LogView::Collect()
{
	LogReader::News news;
	if (!reader_.Take(news))
		return;
	if (news.fresh)
	{
		lines_.clear();
		follow_ = true;
	}
	known_ = true;
	found_ = news.found;
	total_ = news.total;
	matches_ = news.matches;
	for (LogLine& line : news.lines)
		lines_.push_back(std::move(line));
	dirty_ = true;
}

void LogView::Layout(int columns)
{
	if (!dirty_ && columns == columns_)
		return;
	uint64_t anchor = 0;
	float inside = 0.0f;
	if (!follow_ && rows_.size() > 1)
	{
		const size_t top = (size_t)(std::upper_bound(rows_.begin(), rows_.end() - 1, (uint32_t)(applied_ / line_)) - rows_.begin()) - 1;
		const size_t gone = lines_.size() > LogReader::Most ? lines_.size() - LogReader::Most : 0;
		anchor = lines_[std::max(top, gone)].number;
		inside = top < gone ? 0.0f : applied_ - rows_[top] * line_;
	}
	while (lines_.size() > LogReader::Most)
		lines_.pop_front();

	columns_ = columns;
	dirty_ = false;
	rows_.clear();
	rows_.reserve(lines_.size() + 1);
	uint32_t sum = 0;
	for (const LogLine& line : lines_)
	{
		rows_.push_back(sum);
		Rows(line.text, columns, [&](int, size_t, size_t, int) { sum++; });
	}
	rows_.push_back(sum);

	if (anchor)
	{
		const auto at = std::lower_bound(lines_.begin(), lines_.end(), anchor, [](const LogLine& line, uint64_t number) { return line.number < number; });
		const float moved = rows_[(size_t)(at - lines_.begin())] * line_ + inside - applied_;
		applied_ += moved;
		target_ += moved;
	}
}

void LogView::Copy() const
{
	size_t length = 1;
	for (const LogLine& line : lines_)
		length += line.text.size() + 1;
	std::string all;
	all.reserve(length);
	for (const LogLine& line : lines_)
		all.append(line.text).push_back('\n');
	ImGui::SetClipboardText(all.c_str());
}

void LogView::RenderLines(ImVec2 a, ImVec2 b)
{
	ImDrawList* dl = ImGui::GetWindowDrawList();
	const Type mono = Sized(F.mono, rem(0.84f), 0.0f, 1.55f);
	const float cell = Width(mono, "0000000000") / 10.0f, pad = rem(0.8f), bar = px(10.0f);
	const bool numbered = Container() > 640.0f;
	const float gutter = numbered ? cell * (float)(std::to_string(total_).size() + 2) : 0.0f;
	const float x = a.x + pad + gutter, height = b.y - a.y;
	applied_ *= mono.line / line_;
	target_ *= mono.line / line_;
	line_ = mono.line;
	Layout(std::max(20, (int)((b.x - pad - bar - x) / cell)));

	const float full = std::ceil(rows_.back() * line_ + 2.0f * pad), most = std::max(0.0f, full - height);
	const float current = ImGui::GetScrollY();
	if (std::abs(current - applied_) > 1.5f && ImGui::IsMouseDown(ImGuiMouseButton_Left))
	{
		target_ = applied_ = current;
		follow_ = current >= most - 2.0f;
	}
	const float wheel = ImGui::IsWindowHovered() ? ImGui::GetIO().MouseWheel : 0.0f;
	if (wheel != 0.0f)
	{
		target_ = (follow_ ? most : target_) - wheel * px(84.0f);
		follow_ = target_ >= most - 1.0f;
	}
	target_ = follow_ ? most : std::min(most, std::max(0.0f, target_));
	const float next = applied_ + (target_ - applied_) * (1.0f - std::exp(-ImGui::GetIO().DeltaTime / 0.055f));
	applied_ = (follow_ && wheel == 0.0f) || std::abs(target_ - next) < 0.5f ? target_ : next;
	applied_ = std::min(most, std::max(0.0f, applied_));
	ImGui::SetScrollY(applied_);
	ImGui::SetCursorPos(ImVec2(0.0f, full));
	ImGui::Dummy(ImVec2(1.0f, 0.0f));

	const float first = std::max(0.0f, applied_ - pad) / line_;
	size_t i = (size_t)(std::upper_bound(rows_.begin(), rows_.end() - 1, (uint32_t)first) - rows_.begin());
	for (i = i > 0 ? i - 1 : 0; i < lines_.size(); i++)
	{
		const float top = a.y + pad - Snap(applied_) + rows_[i] * line_;
		if (top > b.y)
			break;
		const std::string& text = lines_[i].text;
		if (numbered)
		{
			const std::string number = std::to_string(lines_[i].number);
			Put(dl, mono, ImVec2(x - cell * (float)(number.size() + 2), top), P.radio, Block{ { number } });
		}
		const std::string lower = needle_.empty() ? std::string() : Lower(text);
		const size_t stamp = Stamp(text);
		Rows(text, columns_, [&](int row, size_t from, size_t end, int indent)
		{
			const float y = top + row * line_, left = x + indent * cell;
			if (y + line_ < a.y || y > b.y)
				return;
			for (size_t at = needle_.empty() ? std::string::npos : lower.find(needle_); at != std::string::npos && at < end; at = lower.find(needle_, at + needle_.size()))
			{
				const size_t until = std::min(end, at + needle_.size()), since = std::max(from, at);
				if (until <= since)
					continue;
				const float start = left + Columns(text, from, since) * cell;
				dl->AddRectFilled(ImVec2(start, y), ImVec2(start + Columns(text, since, until) * cell, y + line_), Col(P.violet, 0.3f), px(2.0f));
			}
			const size_t split = row == 0 ? std::min(stamp, end) : from;
			if (split > from)
				Put(dl, mono, ImVec2(left, y), P.dim, Block{ { text.substr(from, split - from) } });
			if (end > split)
				Put(dl, mono, ImVec2(left + Columns(text, from, split) * cell, y), P.ink, Block{ { text.substr(split, end - split) } });
		});
	}

	if (!follow_)
	{
		Look look;
		look.size = 0.88f;
		look.padX = 0.9f;
		look.padY = 0.4f;
		const ImVec2 size = ButtonSize("Newest", look);
		if (Button("Newest", ImVec2(b.x - bar - rem(0.8f) - size.x, b.y - rem(0.8f) - size.y), look))
			follow_ = true;
	}
}

void LogView::Render(ImVec2 pos, ImVec2 size)
{
	static const char* const files[2] = { "Driver", "Basestations" };
	if (!open_)
		Restart();
	Collect();

	ImDrawList* dl = ImGui::GetWindowDrawList();
	const ImVec2 end(pos.x + size.x, pos.y + size.y);
	const float pad = Container() <= 525.0f ? px(10.0f) : rem(1.35f), gap = rem(0.7f);
	const float left = pos.x + pad, right = end.x - pad;
	Box(dl, pos, end, P.tile, None, Radius());

	const double now = ImGui::GetTime();
	const bool copied = now - copiedAt_ < 1.6;
	const ImVec2 chips = ChipsSize(files, 2, Body()), folder = ButtonSize("Open folder");
	const float copy = std::max(ButtonSize("Copy").x, ButtonSize("Copied").x), row = std::max(chips.y, folder.y);
	const bool wide = right - left >= chips.x + copy + folder.x + rem(14.0f) + 3.0f * gap;
	const bool stacked = right - left < chips.x + copy + folder.x + 2.0f * gap;
	float y = pos.y + pad;

	const int chosen = Chips("##files", ImVec2(left, y + (row - chips.y) * 0.5f), files, 2, file_, Body());
	if (chosen >= 0 && chosen != file_)
	{
		file_ = chosen;
		Restart();
	}
	if (stacked)
		y += row + gap;
	const float buttons = stacked ? left : right - folder.x - gap - copy;
	if (Button(copied ? "Copied" : "Copy", ImVec2(buttons, y + (row - folder.y) * 0.5f), {}, !lines_.empty(), copy))
	{
		Copy();
		copiedAt_ = now;
	}
	if (Button("Open folder", ImVec2(buttons + copy + gap, y + (row - folder.y) * 0.5f)))
		OpenFolder(PathOf(file_));

	const float from = wide ? left + chips.x + gap : left, until = wide ? buttons - gap : right;
	if (!wide)
		y += row + gap;
	{
		const Type type = Body();
		const ImVec2 a(from, y + (row - folder.y) * 0.5f), b(until, a.y + folder.y);
		const float cross = folder.y;
		Box(dl, a, b, P.field, P.buttonEdge, px(6.0f));
		ImGui::PushFont(type.font, ImGuiSize(type));
		ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(rem(0.9f), (folder.y - ImGui::GetFontSize()) * 0.5f));
		ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0, 0, 0, 0));
		ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0, 0, 0, 0));
		ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0, 0, 0, 0));
		ImGui::SetCursorScreenPos(a);
		ImGui::SetNextItemWidth(b.x - a.x - (search_[0] ? cross : 0.0f));
		bool changed = ImGui::InputTextWithHint("##search", loc::tr("Search the whole log"), search_, sizeof search_, ImGuiInputTextFlags_EscapeClearsAll);
		ImGui::PopStyleColor(3);
		ImGui::PopStyleVar();
		ImGui::PopFont();
		if (search_[0])
		{
			const Touch touch = Hit("##clear", ImVec2(b.x - cross, a.y), b);
			const ImVec2 c(b.x - cross * 0.5f, (a.y + b.y) * 0.5f);
			const float s = rem(0.28f);
			const ImU32 color = Col(touch.hovered ? P.white : P.mute);
			dl->AddLine(ImVec2(c.x - s, c.y - s), ImVec2(c.x + s, c.y + s), color, px(1.4f));
			dl->AddLine(ImVec2(c.x - s, c.y + s), ImVec2(c.x + s, c.y - s), color, px(1.4f));
			if (touch.clicked)
			{
				search_[0] = 0;
				changed = true;
			}
		}
		if (changed)
			Restart();
	}
	y += row + gap;

	char status[256] = {};
	const std::string total = Grouped(total_), matches = Grouped(matches_), shown = Grouped(std::min<size_t>(lines_.size(), LogReader::Most));
	if (!known_)
		std::snprintf(status, sizeof status, "%s", now - startedAt_ > 0.25 ? loc::tr("Reading the log") : status_.c_str());
	else if (found_ && needle_.empty() && total_ > LogReader::Most)
		std::snprintf(status, sizeof status, loc::tr("Newest %s of %s lines"), shown.c_str(), total.c_str());
	else if (found_ && needle_.empty())
		std::snprintf(status, sizeof status, loc::tr("%s lines"), total.c_str());
	else if (found_ && matches_ > LogReader::Most)
		std::snprintf(status, sizeof status, loc::tr("%s of %s lines match, newest %s shown"), matches.c_str(), total.c_str(), shown.c_str());
	else if (found_)
		std::snprintf(status, sizeof status, loc::tr("%s of %s lines match"), matches.c_str(), total.c_str());
	status_ = status;
	Put(dl, Small(), ImVec2(left, y), P.mute, Shorten(Small(), status, right - left).c_str());
	y += Small().line + rem(0.5f);

	const ImVec2 a(Snap(left), Snap(y)), b(Snap(right), std::max(Snap(y) + px(40.0f), Snap(end.y - pad)));
	Box(dl, a, b, P.viewport, P.edge, px(7.5f));
	if (known_ && (!found_ || lines_.empty()))
	{
		const Block message = Wrap(Body(), !needle_.empty() && found_ ? "No line contains this text."
			: file_ == 1 ? "There is no log yet. It appears once SpaceSync has looked for base stations."
			: "There is no log yet. It appears once SteamVR has been running with SpaceSync.", b.x - a.x - rem(3.0f));
		PutCentered(dl, Body(), ImVec2((a.x + b.x) * 0.5f, (a.y + b.y - message.height) * 0.5f), P.mute, message);
		return;
	}

	const float edge = Hair();
	ImGui::SetCursorScreenPos(ImVec2(a.x + edge, a.y + edge));
	if (ImGui::BeginChild("##log", ImVec2(b.x - a.x - 2.0f * edge, b.y - a.y - 2.0f * edge), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollWithMouse))
		RenderLines(ImVec2(a.x + edge, a.y + edge), ImVec2(b.x - edge, b.y - edge));
	ImGui::EndChild();
}
