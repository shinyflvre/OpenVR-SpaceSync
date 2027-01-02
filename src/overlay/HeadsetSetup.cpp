// SPDX-License-Identifier: AGPL-3.0-only
// Added for SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#include "HeadsetSetup.h"

#ifdef _WIN32
#include <Windows.h>
#include <bcrypt.h>
#include <cfgmgr32.h>
#include <shlobj.h>
#include <urlmon.h>
#else
#include "Folders.h"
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
#include <map>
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
		const std::string Package = "app.spacesync.headset";
		const std::string TestPackage = "app.spacesync.headset.test";
		constexpr size_t MaxOutput = 4 << 20;

		using Clock = std::chrono::steady_clock;

		struct State
		{
			std::mutex mutex, turn;
			Status status;
			bool looking = false, looked = false;
			Clock::time_point lastLook;
		};
		// never freed, the worker may still run while the app closes
		State& state = *new State;

		struct Stop
		{
			Problem problem = Problem::None;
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
			const char* name = nullptr;
			bool otherQuest = false;
			bool wireless = false;
		};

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
			r.started = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, program.parent_path().c_str(), &si, &pi) != 0;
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
				return {};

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
			return genuine && fs::exists(own, error) ? own : fs::path();
		}

		bool PluggedIn()
		{
			ULONG size = 0;
			const ULONG present = CM_GETIDLIST_FILTER_ENUMERATOR | CM_GETIDLIST_FILTER_PRESENT;
			if (CM_Get_Device_ID_List_SizeW(&size, L"USB", present) != CR_SUCCESS || !size)
				return false;
			std::vector<wchar_t> ids(size);
			if (CM_Get_Device_ID_ListW(L"USB", ids.data(), size, present) != CR_SUCCESS)
				return false;
			for (wchar_t* id = ids.data(); *id; id += wcslen(id) + 1)
			{
				if (wcsstr(id, L"VID_2833&PID_018") || wcsstr(id, L"VID_2833&PID_50"))
					return true;
				if (!wcsstr(id, L"VID_04E8"))
					continue;
				DEVINST device = 0;
				wchar_t text[128] = {};
				ULONG bytes = sizeof text - sizeof *text;
				if (CM_Locate_DevNodeW(&device, id, CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS &&
					CM_Get_DevNode_Registry_PropertyW(device, CM_DRP_DEVICEDESC, nullptr, text, &bytes, 0) == CR_SUCCESS && wcsstr(text, L"SM-I610"))
					return true;
			}
			return false;
		}

#else
		fs::path OwnFolder() { return folders::Program(); }

		bool PluggedIn() { return false; }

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

		std::string Sha256(const fs::path& file) { return Run("sha256sum", { file.string() }, 30).out.substr(0, 64); }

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
				return {};

			fs::create_directories(own.parent_path(), error);
			const fs::path zip = folder / "platform-tools.zip";
			bool good = Run("curl", { "-fsSL", "--proto", "=https", "--proto-redir", "=https", "--max-time", "280", "-o", zip.string(), AdbUrl }, 300).code == 0;
			good = good && Sha256(zip) == AdbHash;
			good = good && Unzip(zip, "platform-tools/adb", own);
			fs::remove(zip, error);
			if (good)
				fs::permissions(own, fs::perms::owner_all, error);
			else
				fs::remove(own, error);
			return good && Run(own, { "version" }, 10).code == 0 ? own : fs::path();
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
				if (line.find(" device:seacliff") != std::string::npos)
					d.name = "Quest Pro";
				else if (line.find(" model:SM_I610") != std::string::npos)
					d.name = "Galaxy XR";
				d.otherQuest = !d.name && line.find(" model:Quest") != std::string::npos;
				d.wireless = d.serial.find(':') != std::string::npos || d.serial.find("._adb") != std::string::npos;
				out.push_back(d);
			}
			std::stable_sort(out.begin(), out.end(), [](const Device& a, const Device& b) { return a.wireless < b.wireless; });
			return out;
		}

		std::vector<std::string> Nearby(const fs::path& adb, const std::string& service)
		{
			std::vector<std::string> out;
			std::istringstream lines(WithoutReturns(Run(adb, { "mdns", "services" }, 10).out));
			for (std::string line; std::getline(lines, line);)
			{
				std::istringstream words(line);
				std::string name, type, at;
				if (words >> name >> type >> at && type.rfind(service, 0) == 0 && at.find(':') != std::string::npos)
					out.push_back(at);
			}
			return out;
		}

		struct Shell
		{
			fs::path adb;
			std::string serial;

			Result run(std::vector<std::string> arguments, int seconds) const
			{
				arguments.insert(arguments.begin(), { "-s", serial });
				return Run(adb, arguments, seconds);
			}
			std::string ask(const std::string& command) const { return WithoutReturns(run({ "shell", command }, 20).out); }
			std::string path(const std::string& package) const
			{
				std::istringstream words(ask("pm path " + package));
				std::string first;
				words >> first;
				return first.rfind("package:", 0) == 0 ? first.substr(8) : "";
			}
			void open() const { ask("am start -n " + Package + "/.MainActivity"); }
		};

		fs::path AppFile() { return OwnFolder() / "headset" / "SpaceSync.apk"; }

		bool IsHash(const std::string& s) { return s.size() == 64 && s.find_first_not_of("0123456789abcdef") == std::string::npos; }

		App Compare(const Shell& headset, const std::string& path)
		{
			static const std::string own = Sha256(AppFile());
			static std::map<std::string, std::string> known;
			if (!IsHash(own))
				return App::Current;
			std::string& hash = known[path];
			if (!IsHash(hash))
				hash = headset.ask("sha256sum '" + path + "'").substr(0, 64);
			return !IsHash(hash) || hash == own ? App::Current : App::Different;
		}

		Headset Examine(const fs::path& adb, const Device& device)
		{
			const Shell shell{ adb, device.serial };
			Headset h;
			h.serial = device.serial;
			h.name = device.name;
			h.id = Trim(shell.ask("getprop ro.serialno"));
			h.root = !Trim(shell.ask("command -v su || pm list packages | grep -iE 'magisk|kernelsu|ksunext|sukisu|apatch'")).empty();
			const std::string path = shell.path(Package);
			if (!path.empty())
				h.app = Compare(shell, path);
			else if (!shell.path(TestPackage).empty())
				h.app = App::Different;
			return h;
		}

		void Search()
		{
			const fs::path adb = FindAdb(false);
			std::vector<Headset> headsets;
			std::string pairing;
			Found found = Found::NoAdb;
			if (!adb.empty())
			{
				bool waiting = false, other = false;
				for (const Device& d : Devices(adb))
				{
					waiting |= d.state == "unauthorized" || d.state == "authorizing";
					other |= d.state == "device" && d.otherQuest;
					if (d.state != "device" || !d.name)
						continue;
					Headset h = Examine(adb, d);
					if (!h.id.empty() && std::none_of(headsets.begin(), headsets.end(), [&](const Headset& o) { return o.id == h.id; }))
						headsets.push_back(h);
				}
				found = !headsets.empty() ? Found::Headsets : waiting ? Found::NotAllowed : other ? Found::NotSupported : PluggedIn() ? Found::DebuggingOff : Found::Nothing;
				for (const std::string& at : Nearby(adb, "_adb-tls-pairing._tcp"))
					pairing = at;
			}
			std::lock_guard<std::mutex> lock(state.mutex);
			state.status.found = found;
			state.status.headsets = headsets;
			state.status.pairingAddress = pairing;
			state.looked = true;
			state.lastLook = Clock::now();
		}

		void InstallOn(const std::string& serial)
		{
			const Shell headset{ FindAdb(false), serial };
			const fs::path file = AppFile();
			std::error_code error;
			if (!fs::exists(file, error))
				throw Stop{ Problem::NoApp };

			bool fresh = headset.path(Package).empty();
			auto install = [&] { return headset.run({ "install", "-r", Utf8(file) }, 240); };
			auto says = [](const Result& r, const char* text) { return r.out.find(text) != std::string::npos; };
			Result r = install();
			if (says(r, "INSTALL_FAILED_UPDATE_INCOMPATIBLE") || says(r, "INSTALL_FAILED_VERSION_DOWNGRADE"))
			{
				headset.run({ "uninstall", Package }, 60);
				fresh = true;
				r = install();
			}
			if (!says(r, "Success"))
			{
				const size_t at = r.out.find("INSTALL_");
				throw Stop{ Problem::NotInstalled, at == std::string::npos ? LastLine(r.out) : r.out.substr(at, r.out.find_first_of(":] \r\n", at) - at) };
			}
			if (!headset.path(TestPackage).empty())
				headset.run({ "uninstall", TestPackage }, 60);
			if (fresh)
				headset.open();
		}

		void PairWith(const std::string& address, const std::string& code)
		{
			const fs::path adb = FindAdb(false);
			auto connected = [&]
			{
				const std::vector<Device> all = Devices(adb);
				return std::count_if(all.begin(), all.end(), [](const Device& d) { return d.state == "device"; });
			};
			const auto before = connected();
			const Result r = Run(adb, { "pair", address, code }, 30);
			if (r.out.find("Successfully paired") == std::string::npos)
				throw Stop{ Problem::NotPaired };
			const std::string host = address.substr(0, address.rfind(':') + 1);
			for (int i = 0; i < 8; i++)
			{
				std::this_thread::sleep_for(std::chrono::seconds(1));
				if (connected() > before)
					return;
				for (const std::string& at : Nearby(adb, "_adb-tls-connect._tcp"))
					if (at.rfind(host, 0) == 0 && Run(adb, { "connect", at }, 10).out.find("connected to") != std::string::npos)
						return;
			}
		}

		void SearchQuietly()
		{
			try
			{
				Search();
			}
			catch (const std::exception&)
			{
			}
		}

		template <class Job> void Begin(Doing doing, const std::string& target, Job job)
		{
			{
				std::lock_guard<std::mutex> lock(state.mutex);
				if (state.status.doing != Doing::Nothing)
					return;
				state.status.doing = doing;
				state.status.target = target;
				state.status.problem = Problem::None;
				state.status.detail.clear();
			}
			std::thread([job]
			{
				std::lock_guard<std::mutex> turn(state.turn);
				Stop stop;
				try
				{
					job();
				}
				catch (const Stop& s)
				{
					stop = s;
				}
				catch (const std::exception& e)
				{
					stop = { Problem::NotInstalled, e.what() };
				}
				SearchQuietly();
				std::lock_guard<std::mutex> lock(state.mutex);
				state.status.doing = Doing::Nothing;
				state.status.problem = stop.problem;
				state.status.detail = stop.detail;
			}).detach();
		}
	}

	void Look(int seconds)
	{
		{
			std::lock_guard<std::mutex> lock(state.mutex);
			if (state.looking || state.status.doing != Doing::Nothing || (state.looked && Clock::now() - state.lastLook < std::chrono::seconds(seconds)))
				return;
			state.looking = true;
		}
		std::thread([]
		{
			std::lock_guard<std::mutex> turn(state.turn);
			SearchQuietly();
			std::lock_guard<std::mutex> lock(state.mutex);
			state.looking = false;
			state.looked = true;
			state.lastLook = Clock::now();
		}).detach();
	}

	void LoadAdb()
	{
		Begin(Doing::LoadingAdb, "", []
		{
			if (FindAdb(true).empty())
				throw Stop{ Problem::NoAdb };
		});
	}

	void Install(const std::string& serial)
	{
		Begin(Doing::Installing, serial, [serial] { InstallOn(serial); });
	}

	void Open(const std::string& serial)
	{
		Begin(Doing::Opening, serial, [serial] { Shell{ FindAdb(false), serial }.open(); });
	}

	void Pair(const std::string& address, const std::string& code)
	{
		Begin(Doing::Pairing, "", [address, code] { PairWith(address, code); });
	}

	Status Now()
	{
		std::lock_guard<std::mutex> lock(state.mutex);
		return state.status;
	}
}
