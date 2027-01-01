// SPDX-License-Identifier: AGPL-3.0-only
// Added for SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#include "HeadsetSetup.h"

#ifdef _WIN32
#include <Windows.h>
#include <bcrypt.h>
#include <shlobj.h>
#include <urlmon.h>
#else
#include "Folders.h"
#include <SDL3/SDL_filesystem.h>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#include <zlib.h>
extern char** environ;
#endif

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <thread>

namespace fs = std::filesystem;

namespace setup
{
	namespace
	{
#ifdef _WIN32
		const wchar_t* const AdbUrl = L"https://dl.google.com/android/repository/platform-tools_r37.0.4-win.zip";
		const char* const AdbHash = "03970b47fa3fa4115287c1ed1a47226bbee4d7af467abf42b31ddcdbac02722a";
#else
		const char* const AdbUrl = "https://dl.google.com/android/repository/platform-tools_r37.0.4-linux.zip";
		const char* const AdbHash = "dc3b78d8707b2163a510bc6a4715315e7735df71282d5112544fceeb96ad9ec8";
#endif
		const char* const PushedZip = "/data/local/tmp/SpaceSync-QuestPro.zip";
		constexpr size_t MaxOutput = 4 << 20;

		struct State
		{
			std::mutex mutex;
			Status status;
			Key headset{};
			bool fresh = false;
		};
		// never freed, the worker may still run while the app closes
		State& state = *new State;

		struct Stop
		{
			Step step;
			std::string detail;
		};

		struct Result
		{
			bool started = false;
			int code = -1;
			std::string out;
		};

		struct Device
		{
			std::string serial, state;
			bool questPro = false;
		};

		void Show(Step step)
		{
			std::lock_guard<std::mutex> lock(state.mutex);
			state.status.step = step;
		}

		std::string Trim(const std::string& s)
		{
			size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
			return a == std::string::npos ? "" : s.substr(a, b - a + 1);
		}

		std::string LastLine(const std::string& s)
		{
			std::string t = Trim(s);
			size_t at = t.find_last_of("\r\n");
			return (at == std::string::npos ? t : t.substr(at + 1)).substr(0, 160);
		}

		std::string WithoutReturns(std::string s)
		{
			s.erase(std::remove(s.begin(), s.end(), '\r'), s.end());
			return s;
		}

		std::string Utf8(const fs::path& p)
		{
			const std::u8string s = p.u8string();
			return std::string(s.begin(), s.end());
		}

#ifdef _WIN32
		fs::path KnownFolder(const KNOWNFOLDERID& id)
		{
			PWSTR p = nullptr;
			fs::path out;
			if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p)))
				out = p;
			CoTaskMemFree(p);
			return out;
		}

		fs::path OwnFolder()
		{
			wchar_t path[MAX_PATH] = {};
			GetModuleFileNameW(nullptr, path, MAX_PATH);
			return fs::path(path).parent_path();
		}

		Result Run(const fs::path& program, const std::vector<std::string>& arguments, int seconds)
		{
			Result r;
			std::wstring line = L"\"" + program.wstring() + L"\"";
			for (const std::string& a : arguments)
			{
				if (a.find('"') != std::string::npos || (!a.empty() && a.back() == '\\'))
					return r;
				int n = MultiByteToWideChar(CP_UTF8, 0, a.c_str(), static_cast<int>(a.size()), nullptr, 0);
				std::wstring wide(n, L'\0');
				MultiByteToWideChar(CP_UTF8, 0, a.c_str(), static_cast<int>(a.size()), wide.data(), n);
				line += L" \"" + wide + L"\"";
			}

			SECURITY_ATTRIBUTES inherit = { sizeof inherit, nullptr, TRUE };
			HANDLE readEnd = nullptr, writeEnd = nullptr;
			if (!CreatePipe(&readEnd, &writeEnd, &inherit, 0))
				return r;
			SetHandleInformation(readEnd, HANDLE_FLAG_INHERIT, 0);
			HANDLE none = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr);
			STARTUPINFOW si = {};
			si.cb = sizeof si;
			si.dwFlags = STARTF_USESTDHANDLES;
			si.hStdInput = none;
			si.hStdOutput = si.hStdError = writeEnd;
			PROCESS_INFORMATION pi = {};
			r.started = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi) != 0;
			CloseHandle(writeEnd);
			if (none != INVALID_HANDLE_VALUE)
				CloseHandle(none);
			if (r.started)
			{
				// the adb server keeps the pipe open, so the end of the program counts and not the end of the pipe
				const ULONGLONG end = GetTickCount64() + seconds * 1000ull;
				for (bool over = false;;)
				{
					DWORD waiting = 0, got = 0;
					char part[4096];
					while (PeekNamedPipe(readEnd, nullptr, 0, nullptr, &waiting, nullptr) && waiting &&
						ReadFile(readEnd, part, (std::min<DWORD>)(waiting, sizeof part), &got, nullptr) && got)
						if (r.out.size() < MaxOutput)
							r.out.append(part, got);
					if (over)
						break;
					over = WaitForSingleObject(pi.hProcess, 50) == WAIT_OBJECT_0;
					if (!over && GetTickCount64() > end)
					{
						TerminateProcess(pi.hProcess, 1);
						r.out += "\nno answer in time";
						break;
					}
					DWORD code = 1;
					if (over && GetExitCodeProcess(pi.hProcess, &code))
						r.code = static_cast<int>(code);
				}
				CloseHandle(pi.hThread);
				CloseHandle(pi.hProcess);
			}
			CloseHandle(readEnd);
			return r;
		}

		std::string Sha256(const fs::path& file)
		{
			std::ifstream in(file, std::ios::binary);
			std::stringstream all;
			all << in.rdbuf();
			std::string data = all.str();
			UCHAR hash[32] = {};
			if (!in || BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, reinterpret_cast<PUCHAR>(data.data()), static_cast<ULONG>(data.size()), hash, sizeof hash) < 0)
				return "";
			std::string hex;
			for (UCHAR b : hash)
			{
				char two[3];
				snprintf(two, sizeof two, "%02x", b);
				hex += two;
			}
			return hex;
		}

		fs::path FindAdb(bool download)
		{
			std::error_code error;
			wchar_t found[MAX_PATH] = {};
			if (SearchPathW(nullptr, L"adb.exe", nullptr, MAX_PATH, found, nullptr))
				return found;
			const fs::path local = KnownFolder(FOLDERID_LocalAppData);
			const fs::path folder = local / "SpaceSync";
			const fs::path own = folder / "platform-tools" / "adb.exe";
			for (const fs::path& p : { local / "Android" / "Sdk" / "platform-tools" / "adb.exe", own })
				if (fs::exists(p, error))
					return p;
			if (!download || local.empty())
				throw Stop{ Step::NoAdb };

			Show(Step::DownloadingAdb);
			fs::create_directories(folder, error);
			const fs::path zip = folder / "platform-tools.zip";
			const bool loaded = SUCCEEDED(URLDownloadToFileW(nullptr, AdbUrl, zip.c_str(), 0, nullptr));
			const bool genuine = loaded && Sha256(zip) == AdbHash;
			if (genuine)
			{
				wchar_t system[MAX_PATH] = {};
				GetSystemDirectoryW(system, MAX_PATH);
				Run(fs::path(system) / "tar.exe", { "-xf", Utf8(zip), "-C", Utf8(folder) }, 60);
			}
			fs::remove(zip, error);
			if (!genuine || !fs::exists(own, error))
				throw Stop{ Step::NoAdb };
			Show(Step::Searching);
			return own;
		}

#else
		fs::path OwnFolder() { return folders::Program(); }

		Result Run(const fs::path& program, const std::vector<std::string>& arguments, int seconds)
		{
			Result r;
			std::vector<std::string> words = { program.string() };
			words.insert(words.end(), arguments.begin(), arguments.end());
			std::vector<char*> line;
			for (std::string& w : words)
				line.push_back(w.data());
			line.push_back(nullptr);

			int ends[2];
			if (pipe2(ends, O_CLOEXEC))
				return r;
			posix_spawn_file_actions_t files;
			posix_spawn_file_actions_init(&files);
			posix_spawn_file_actions_addopen(&files, 0, "/dev/null", O_RDONLY, 0);
			posix_spawn_file_actions_adddup2(&files, ends[1], 1);
			posix_spawn_file_actions_adddup2(&files, ends[1], 2);
			pid_t pid = 0;
			r.started = posix_spawnp(&pid, line[0], &files, nullptr, line.data(), environ) == 0;
			posix_spawn_file_actions_destroy(&files);
			close(ends[1]);
			fcntl(ends[0], F_SETFL, O_NONBLOCK);
			const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
			// the adb server keeps the pipe open, so the end of the program counts and not the end of the pipe
			for (bool over = !r.started;;)
			{
				char part[4096];
				for (ssize_t got; (got = read(ends[0], part, sizeof part)) > 0;)
					if (r.out.size() < MaxOutput)
						r.out.append(part, got);
				if (over)
					break;
				int status = 0;
				over = waitpid(pid, &status, WNOHANG) == pid;
				if (over)
					r.code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
				else if (std::chrono::steady_clock::now() > end)
				{
					kill(pid, SIGKILL);
					waitpid(pid, &status, 0);
					r.out += "\nno answer in time";
					break;
				}
				else
				{
					pollfd wait = { ends[0], POLLIN, 0 };
					poll(&wait, 1, 50);
					if (wait.revents & POLLHUP)
						std::this_thread::sleep_for(std::chrono::milliseconds(10));
				}
			}
			close(ends[0]);
			return r;
		}

		// takes one file out of a zip, there is no program for that everywhere
		bool Unzip(const fs::path& zip, const std::string& name, const fs::path& to)
		{
			std::ifstream in(zip, std::ios::binary);
			std::stringstream all;
			all << in.rdbuf();
			const std::string data = all.str();
			auto number = [&](size_t at, int bytes)
			{
				size_t out = 0;
				for (int i = bytes; i-- > 0;)
					out = out << 8 | (at + i < data.size() ? static_cast<uint8_t>(data[at + i]) : 0);
				return out;
			};
			const size_t tail = data.rfind("PK\5\6");
			if (tail == std::string::npos)
				return false;
			size_t at = number(tail + 16, 4);
			for (size_t left = number(tail + 10, 2); left && data.compare(at, 4, "PK\1\2") == 0; left--)
			{
				const size_t packed = number(at + 20, 4), size = number(at + 24, 4), length = number(at + 28, 2), local = number(at + 42, 4);
				if (at + 46 + length <= data.size() && data.compare(at + 46, length, name) == 0)
				{
					const size_t start = local + 30 + number(local + 26, 2) + number(local + 28, 2);
					if (number(at + 10, 2) != 8 || start + packed > data.size() || size > (64u << 20))
						return false;
					std::string out(size, '\0');
					z_stream z = {};
					z.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.data() + start));
					z.avail_in = static_cast<uInt>(packed);
					z.next_out = reinterpret_cast<Bytef*>(out.data());
					z.avail_out = static_cast<uInt>(size);
					if (inflateInit2(&z, -MAX_WBITS) != Z_OK)
						return false;
					const bool whole = inflate(&z, Z_FINISH) == Z_STREAM_END && z.total_out == size;
					inflateEnd(&z);
					std::ofstream file(to, std::ios::binary | std::ios::trunc);
					file << out;
					file.close();
					return whole && file;
				}
				at += 46 + length + number(at + 30, 2) + number(at + 32, 2);
			}
			return false;
		}

		fs::path FindAdb(bool download)
		{
			std::error_code error;
			if (Run("adb", { "version" }, 10).code == 0)
				return "adb";
			const char* home = std::getenv("HOME");
			const fs::path folder = folders::Data();
			const fs::path own = folder / "platform-tools" / "adb";
			for (const fs::path& p : { fs::path(home ? home : "") / "Android/Sdk/platform-tools/adb", own })
				if (Run(p, { "version" }, 10).code == 0)
					return p;
			if (!download)
				throw Stop{ Step::NoAdb };

			Show(Step::DownloadingAdb);
			fs::create_directories(own.parent_path(), error);
			const fs::path zip = folder / "platform-tools.zip";
			bool good = Run("curl", { "-fsSL", "--proto", "=https", "--proto-redir", "=https", "--max-time", "280", "-o", zip.string(), AdbUrl }, 300).code == 0;
			good = good && Run("sha256sum", { zip.string() }, 30).out.rfind(AdbHash, 0) == 0;
			good = good && Unzip(zip, "platform-tools/adb", own);
			fs::remove(zip, error);
			if (good)
				fs::permissions(own, fs::perms::owner_all, error);
			else
				fs::remove(own, error);
			if (!good || Run(own, { "version" }, 10).code)
				throw Stop{ Step::NoAdb };
			Show(Step::Searching);
			return own;
		}
#endif

		std::vector<Device> Devices(const fs::path& adb)
		{
			std::vector<Device> out;
			std::istringstream lines(WithoutReturns(Run(adb, { "devices", "-l" }, 30).out));
			for (std::string line; std::getline(lines, line);)
			{
				std::istringstream words(line);
				Device d;
				if (line.rfind("List of", 0) == 0 || line.rfind("*", 0) == 0 || !(words >> d.serial >> d.state))
					continue;
				d.questPro = d.state == "device" && line.find(" device:seacliff") != std::string::npos;
				out.push_back(d);
			}
			return out;
		}

		std::string FindHeadset(const fs::path& adb, const std::string& address)
		{
			if (!address.empty())
				Run(adb, { "connect", address }, 20);
			// a server that just started or a headset that just woke up needs a few seconds
			const auto start = std::chrono::steady_clock::now();
			for (;;)
			{
				std::string wireless;
				bool asked = false;
				for (const Device& d : Devices(adb))
				{
					asked |= d.state == "unauthorized" || d.state == "authorizing";
					if (!d.questPro)
						continue;
					if (d.serial.find(':') == std::string::npos && d.serial.find("._adb") == std::string::npos)
						return d.serial;
					wireless = d.serial;
				}
				if (!wireless.empty())
					return wireless;
				if (std::chrono::steady_clock::now() - start > std::chrono::seconds(asked ? 90 : 6))
					break;
				Show(asked ? Step::Authorize : Step::Searching);
				std::this_thread::sleep_for(std::chrono::seconds(1));
			}

			// the adb server needs a moment after its start until it knows the network
			std::vector<std::string> nearby;
			for (int i = 0; i < 4 && nearby.empty(); i++)
			{
				if (i)
					std::this_thread::sleep_for(std::chrono::seconds(1));
				std::istringstream lines(WithoutReturns(Run(adb, { "mdns", "services" }, 10).out));
				for (std::string line; std::getline(lines, line);)
				{
					std::istringstream words(line);
					std::string name, type, at;
					if (words >> name >> type >> at && type.rfind("_adb._tcp", 0) == 0 && at.find(':') != std::string::npos && nearby.size() < 4)
						nearby.push_back(at);
				}
			}
			{
				std::lock_guard<std::mutex> lock(state.mutex);
				state.status.nearby = nearby;
			}
			throw Stop{ Step::NoHeadset };
		}

		struct Headset
		{
			fs::path adb;
			std::string serial;

			Result shell(const std::string& command, int seconds = 30) const
			{
				return Run(adb, { "-s", serial, "shell", command }, seconds);
			}
			Result root(const std::string& command, int seconds = 30) const
			{
				return shell("su -c '" + command + "'", seconds);
			}
			void needRoot() const
			{
				Show(Step::AllowRoot);
				if (Trim(root("id -u", 90).out) != "0")
					throw Stop{ Step::NoRoot };
			}
			// a new module waits in modules_update until the next restart, but already runs from there
			std::string installed(std::string& folder) const
			{
				std::string text = WithoutReturns(root("for d in modules_update modules; do m=/data/adb/$d/spacesync; "
					"if [ -f $m/module.prop ] && [ -f $m/spacesyncd ] && [ ! -e $m/disable ] && [ ! -e $m/remove ]; then echo $m; cat $m/module.prop; break; fi; done").out);
				size_t end = text.find('\n');
				folder = end == std::string::npos ? "" : text.substr(0, end);
				if (folder.rfind("/data/adb/", 0) != 0)
				{
					folder.clear();
					return "";
				}
				return Trim(text.substr(end + 1));
			}
		};

		Headset Connect(const std::string& address, bool download)
		{
			Headset h;
			h.adb = FindAdb(download);
			h.serial = FindHeadset(h.adb, address);
			return h;
		}

		void Install(const Headset& h, const fs::path& zip)
		{
			Show(Step::Installing);
			Result pushed = Run(h.adb, { "-s", h.serial, "push", Utf8(zip), PushedZip }, 120);
			if (pushed.code)
				throw Stop{ Step::InstallFailed, LastLine(pushed.out) };
			Result done = h.root(std::string("magisk --install-module ") + PushedZip, 120);
			h.shell(std::string("rm -f ") + PushedZip);
			if (done.code)
				throw Stop{ Step::InstallFailed, LastLine(done.out) };
		}

		void Setup(const Key& computer, const std::string& address)
		{
			const fs::path module = OwnFolder() / "headset";
			std::ifstream in(module / "module.prop", std::ios::binary);
			std::stringstream prop;
			prop << in.rdbuf();
			const std::string wanted = Trim(WithoutReturns(prop.str()));
			std::error_code error;
			if (wanted.empty() || !fs::exists(module / "SpaceSync-QuestPro.zip", error))
				throw Stop{ Step::NoModule };

			const Headset h = Connect(address, true);
			h.needRoot();
			std::string folder;
			bool renewed = false;
			if (h.installed(folder) != wanted)
			{
				Install(h, module / "SpaceSync-QuestPro.zip");
				if (h.installed(folder) != wanted)
					throw Stop{ Step::InstallFailed };
				renewed = true;
			}

			Show(Step::Pairing);
			const std::string program = folder + "/spacesyncd";
			if (renewed)
				h.root(program + " --quit");
			if (renewed || h.root("pidof spacesyncd").code)
				h.root("setsid sh " + folder + "/service.sh </dev/null >/dev/null 2>&1 &");

			std::string hex;
			for (uint8_t b : computer)
			{
				char two[3];
				snprintf(two, sizeof two, "%02x", b);
				hex += two;
			}
			const Result pair = h.root(program + " --pair " + hex, 40);
			const std::string answer = Trim(pair.out);
			if (pair.code || answer.size() != 64 || answer.find_first_not_of("0123456789abcdef") != std::string::npos)
				throw Stop{ Step::StartFailed, LastLine(pair.out) };
			std::lock_guard<std::mutex> lock(state.mutex);
			for (size_t i = 0; i < state.headset.size(); i++)
				state.headset[i] = static_cast<uint8_t>(std::strtoul(answer.substr(2 * i, 2).c_str(), nullptr, 16));
			state.fresh = true;
			state.status.step = Step::Paired;
		}

		void Log()
		{
			const Headset h = Connect("", false);
			h.needRoot();
			Show(Step::ReadingLog);
			std::string folder;
			h.installed(folder);
			const Result log = folder.empty() ? Result{} : h.root(folder + "/spacesyncd --log");
#ifdef _WIN32
			const fs::path downloads = KnownFolder(FOLDERID_Downloads);
#else
			const char* known = SDL_GetUserFolder(SDL_FOLDER_DOWNLOADS);
			const fs::path downloads = known ? fs::path(known) : folders::Data();
#endif
			const fs::path file = downloads / "SpaceSync-headset-log.txt";
			std::ofstream out(file, std::ios::binary);
			out << log.out;
			out.close();
			if (log.code || log.out.empty() || !out)
				throw Stop{ Step::LogFailed, LastLine(log.out) };
			Show(Step::LogSaved);
		}

		template <class Work> void Begin(Work work)
		{
			{
				std::lock_guard<std::mutex> lock(state.mutex);
				if (state.status.busy)
					return;
				state.status = {};
				state.status.busy = true;
				state.status.step = Step::Searching;
			}
			std::thread([work]
			{
				Stop stop{ Step::Idle };
				try
				{
					work();
				}
				catch (const Stop& s)
				{
					stop = s;
				}
				catch (const std::exception& e)
				{
					stop = { Step::StartFailed, e.what() };
				}
				std::lock_guard<std::mutex> lock(state.mutex);
				state.status.busy = false;
				if (stop.step != Step::Idle)
				{
					state.status.step = stop.step;
					state.status.detail = stop.detail;
				}
			}).detach();
		}
	}

	void Start(const Key& computer, const std::string& address)
	{
		Begin([computer, address] { Setup(computer, address); });
	}

	void SaveLog()
	{
		Begin([] { Log(); });
	}

	Status Now()
	{
		std::lock_guard<std::mutex> lock(state.mutex);
		return state.status;
	}

	bool TakeHeadset(Key& headset)
	{
		std::lock_guard<std::mutex> lock(state.mutex);
		if (!state.fresh)
			return false;
		headset = state.headset;
		state.fresh = false;
		return true;
	}
}
