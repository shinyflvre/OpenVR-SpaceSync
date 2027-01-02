// SPDX-License-Identifier: AGPL-3.0-only
// Added by Shinyflvres. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windows.h>
#include <bcrypt.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <unistd.h>
#include <windows.h>
#endif

#include "CameraLink.h"
extern "C"
{
#include "ss_link.h"
}

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "bcrypt.lib")

#ifndef _WIN32
// the names winsock uses, the sockets themselves are nearly the same
using SOCKET = int;
using BOOL = int;
constexpr int TRUE = 1, INVALID_SOCKET = -1, SOCKET_ERROR = -1;
constexpr int WSAEWOULDBLOCK = EWOULDBLOCK, WSAECONNRESET = ECONNREFUSED, WSAEMSGSIZE = EMSGSIZE;
static int WSAGetLastError() { return errno; }
static int closesocket(int s) { return close(s); }
#else
using socklen_t = int;
constexpr int MSG_NOSIGNAL = 0;
#endif

namespace camera
{
	namespace
	{
		constexpr double WindowSeconds = 2.0;
		constexpr size_t MaxWindows = 60;
		constexpr double DriftSigma = 60e-6;
		constexpr double AskSeconds = 2.0;
		constexpr double AnswerSeconds = 0.4;
		constexpr double SilenceSeconds = 5.0;
		constexpr double HandshakeSeconds = 5.0;
		constexpr double PairingSeconds = 65.0;
		constexpr double AskedSeconds = 1.5;
		constexpr double ForgetSeconds = 8.0;

		double Now()
		{
			static const double period = []
			{
				LARGE_INTEGER f;
				QueryPerformanceFrequency(&f);
				return 1.0 / static_cast<double>(f.QuadPart);
			}();
			LARGE_INTEGER c;
			QueryPerformanceCounter(&c);
			return static_cast<double>(c.QuadPart) * period;
		}

		std::string Printable(const char* text, size_t size)
		{
			std::string out;
			for (size_t i = 0; i < size && text[i]; i++)
				out += text[i] >= 32 && text[i] < 127 ? text[i] : '_';
			return out;
		}

		bool Sound(const ssl_camera& lens)
		{
			double norm = 0.0;
			for (double q : lens.q)
				norm += q * q;
			if (!(std::fabs(norm - 1.0) < 1e-3))
				return false;
			for (double t : lens.t)
				if (!(std::fabs(t) < 1.0))
					return false;
			for (const auto& cell : lens.angle)
				if (!(std::fabs(cell[0]) < 4.0f && std::fabs(cell[1]) < 4.0f))
					return false;
			return true;
		}

		std::string AddressText(const sockaddr_in& a)
		{
			char text[INET_ADDRSTRLEN] = "";
			inet_ntop(AF_INET, &a.sin_addr, text, sizeof text);
			return text;
		}

		bool ParseAddress(const std::string& text, sockaddr_in& out)
		{
			out = {};
			out.sin_family = AF_INET;
			out.sin_port = htons(SSL_PORT);
			return inet_pton(AF_INET, text.c_str(), &out.sin_addr) == 1;
		}

		struct Network
		{
			uint32_t own = 0;
			uint32_t mask = 0;
		};

		std::vector<Network> Networks()
		{
			std::vector<Network> out;
#ifndef _WIN32
			ifaddrs* all = nullptr;
			if (getifaddrs(&all))
				return out;
			for (ifaddrs* a = all; a; a = a->ifa_next)
			{
				if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET || !a->ifa_netmask || !(a->ifa_flags & IFF_UP) || (a->ifa_flags & IFF_LOOPBACK))
					continue;
				const uint32_t mask = reinterpret_cast<sockaddr_in*>(a->ifa_netmask)->sin_addr.s_addr;
				if (mask && ntohl(mask) <= 0xfffffffcu)
					out.push_back({ reinterpret_cast<sockaddr_in*>(a->ifa_addr)->sin_addr.s_addr, mask });
			}
			freeifaddrs(all);
#else
			std::vector<uint8_t> memory(32768);
			ULONG size = static_cast<ULONG>(memory.size());
			const ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_SKIP_FRIENDLY_NAME;
			auto* list = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(memory.data());
			ULONG result = GetAdaptersAddresses(AF_INET, flags, nullptr, list, &size);
			if (result == ERROR_BUFFER_OVERFLOW)
			{
				memory.resize(size);
				list = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(memory.data());
				result = GetAdaptersAddresses(AF_INET, flags, nullptr, list, &size);
			}
			if (result != NO_ERROR)
				return out;
			for (auto* a = list; a; a = a->Next)
			{
				if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK)
					continue;
				for (auto* u = a->FirstUnicastAddress; u; u = u->Next)
				{
					if (u->Address.lpSockaddr->sa_family != AF_INET || u->OnLinkPrefixLength == 0 || u->OnLinkPrefixLength > 30)
						continue;
					uint32_t own = reinterpret_cast<sockaddr_in*>(u->Address.lpSockaddr)->sin_addr.s_addr;
					out.push_back({ own, htonl(~(0xffffffffu >> u->OnLinkPrefixLength)) });
				}
			}
#endif
			return out;
		}

		uint32_t OwnAddressNear(const std::vector<Network>& networks, uint32_t other)
		{
			for (const Network& n : networks)
				if ((n.own & n.mask) == (other & n.mask) && other != (n.own & n.mask))
					return n.own;
			return 0;
		}

		bool StreamsTo(uint32_t address)
		{
#ifdef _WIN32
			std::vector<uint8_t> memory(32768);
			ULONG size = static_cast<ULONG>(memory.size());
			DWORD result = GetExtendedTcpTable(memory.data(), &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_CONNECTIONS, 0);
			for (int i = 0; i < 3 && result == ERROR_INSUFFICIENT_BUFFER; i++)
			{
				memory.resize(size + 4096);
				size = static_cast<ULONG>(memory.size());
				result = GetExtendedTcpTable(memory.data(), &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_CONNECTIONS, 0);
			}
			if (result != NO_ERROR)
				return false;
			const auto* table = reinterpret_cast<const MIB_TCPTABLE_OWNER_PID*>(memory.data());
			for (DWORD i = 0; i < table->dwNumEntries; i++)
			{
				const MIB_TCPROW_OWNER_PID& row = table->table[i];
				if (row.dwRemoteAddr != address || row.dwState != MIB_TCP_STATE_ESTAB || ntohs(static_cast<uint16_t>(row.dwRemotePort)) == SSL_PORT || row.dwOwningPid <= 4)
					continue;
				wchar_t path[MAX_PATH] = L"";
				DWORD length = MAX_PATH;
				if (HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, row.dwOwningPid))
				{
					QueryFullProcessImageNameW(process, 0, path, &length);
					CloseHandle(process);
				}
				const wchar_t* name = wcsrchr(path, L'\\');
				if (!name || _wcsicmp(name + 1, L"adb.exe"))
					return true;
			}
#else
			std::ifstream file("/proc/net/tcp");
			std::string line;
			while (std::getline(file, line))
			{
				unsigned remote, port, state;
				if (sscanf(line.c_str(), " %*d: %*x:%*x %x:%x %x", &remote, &port, &state) == 3 && remote == address && state == 1 && port != SSL_PORT)
					return true;
			}
#endif
			return false;
		}
	}

	void ClockTracker::reset()
	{
		windows.clear();
		windowEnd = 0.0;
		trip = 0.0;
		current = {};
	}

	void ClockTracker::add(double sent, double received, double headsetGot, double headsetSent)
	{
		double roundTrip = (received - sent) - (headsetSent - headsetGot);
		double headset = 0.5 * (headsetGot + headsetSent);
		if (!(roundTrip >= 0.0 && roundTrip < 1.0) || !std::isfinite(headset))
			return;
		Sample s{ headset, 0.5 * (sent + received) - headset, roundTrip };
		if (!windows.empty() && std::fabs(s.offset - current.offset) > 0.5 && current.valid)
			reset();
		if (windows.empty() || headset >= windowEnd)
		{
			windows.push_back(s);
			windowEnd = headset + (windows.size() < 4 ? 0.4 : WindowSeconds);
			if (windows.size() > MaxWindows)
				windows.pop_front();
		}
		else if (roundTrip < windows.back().trip)
			windows.back() = s;
		solve();
	}

	void ClockTracker::solve()
	{
		trip = windows.front().trip;
		for (const Sample& s : windows)
			trip = std::min(trip, s.trip);
		double reference = windows.back().headset;
		double w0 = 0.0, wx = 0.0, wy = 0.0, wxx = 1.0 / (DriftSigma * DriftSigma), wxy = 0.0;
		double base = windows.back().offset;
		for (const Sample& s : windows)
		{
			double sigma = 0.0001 + 0.5 * (s.trip - trip);
			double w = 1.0 / (sigma * sigma), x = s.headset - reference, y = s.offset - base;
			w0 += w;
			wx += w * x;
			wy += w * y;
			wxx += w * x * x;
			wxy += w * x * y;
		}
		double det = w0 * wxx - wx * wx;
		if (!(det > 0.0))
			return;
		current.reference = reference;
		current.offset = base + (wxx * wy - wx * wxy) / det;
		current.drift = (w0 * wxy - wx * wy) / det;
		current.sigma = std::sqrt(wxx / det) + 0.25 * trip;
		current.valid = true;
	}

	struct CameraLink::Impl
	{
		struct Seen
		{
			FoundHeadset info;
			sockaddr_in address{};
			double since = 0.0;
			double time = 0.0;
			bool mismatch = false;
		};

		LinkListener& listener;
		std::thread thread;
		std::atomic<bool> quit{ false };
		std::atomic<bool> want{ false };
		std::atomic<bool> flashing{ false };
		std::atomic<bool> pairing{ false };
#ifdef _WIN32
		WSAEVENT wake = WSA_INVALID_EVENT;
		bool winsock = false;
#else
		int wake = -1;
#endif

		mutable std::mutex mutex;
		LinkStatus shared;
		std::string requested;
		std::vector<uint8_t> result;

		LinkConfig config;
		SOCKET knocks = INVALID_SOCKET;
		SOCKET udp = INVALID_SOCKET;
		SOCKET tcp = INVALID_SOCKET;
#ifdef _WIN32
		WSAEVENT udpEvent = WSA_INVALID_EVENT;
		WSAEVENT tcpEvent = WSA_INVALID_EVENT;
#endif
		uint8_t nonce[16]{};
		uint8_t ownTag[16]{};
		std::vector<Seen> seen;
		std::vector<Network> networks;
		uint16_t udpPort = 0;
		sockaddr_in peer{};
		bool opening = false;
		bool ready = false;
		bool live = false;
		bool known = false;
		bool chosen = false;
		bool worn = false;
		double connectedAt = 0.0;
		double heardAt = 0.0;
		double nextAsk = 0.0;
		double nextTry = 0.0;
		double nextPing = 0.0;
		double nextResult = 0.0;
		double liveAt = 0.0;
		int wantSent = -1;
		uint64_t token = 0;
		std::array<double, 256> pingSent{};
		ssx_session session{};
		std::vector<uint8_t> input;
		std::vector<uint8_t> output;
		std::vector<uint8_t> plain;
		uint32_t received = 0;
		ClockTracker clock;

		explicit Impl(LinkListener& l) : listener(l) {}

		template <class Change>
		void publish(Change change)
		{
			std::lock_guard<std::mutex> lock(mutex);
			change(shared);
		}

		void log(const char* format, const std::string& value = {})
		{
			char text[200];
			snprintf(text, sizeof text, format, value.c_str());
			listener.onLog(text);
		}

		void closeTcp(const char* why)
		{
			if (tcp == INVALID_SOCKET)
				return;
			closesocket(tcp);
			tcp = INVALID_SOCKET;
#ifdef _WIN32
			WSAResetEvent(tcpEvent);
#endif
			if (why)
				log("Headset connection closed: %s", why);
			bool was = live;
			opening = ready = live = false;
			received = 0;
			output.clear();
			crypto_wipe(&session, sizeof session);
			clock.reset();
			nextTry = Now() + config.retrySeconds;
			nextAsk = 0.0;
			publish([](LinkStatus& s)
			{
				s.phase = LinkPhase::Searching;
				s.code.clear();
				s.cameraState = s.cameraReason = 0;
				s.framesPerSecond = 0.0;
			});
			if (was)
				listener.onLost();
		}

		void flush()
		{
			size_t at = 0;
			while (at < output.size())
			{
				int n = send(tcp, reinterpret_cast<const char*>(output.data() + at), static_cast<int>(output.size() - at), MSG_NOSIGNAL);
				if (n > 0)
				{
					at += n;
					continue;
				}
				if (WSAGetLastError() == WSAEWOULDBLOCK)
					break;
				output.clear();
				closeTcp("sending failed");
				return;
			}
			output.erase(output.begin(), output.begin() + at);
		}

		void tell(uint16_t type, const void* data, uint32_t size)
		{
			uint8_t message[sizeof(ssl_head) + 512];
			uint8_t frame[sizeof message + 20];
			ssl_head head{ type, 0 };
			if (size > sizeof message - sizeof head || output.size() > 65536)
				return;
			memcpy(message, &head, sizeof head);
			if (size)
				memcpy(message + sizeof head, data, size);
			uint32_t n = ssx_seal(&session, frame, sizeof frame, message, static_cast<uint32_t>(sizeof head) + size);
			output.insert(output.end(), frame, frame + n);
		}

		void ask(double now)
		{
			nextAsk = now + AskSeconds;
			if (!random(nonce, sizeof nonce))
				return;
			networks = Networks();
			std::vector<sockaddr_in> targets;
			sockaddr_in a{};
			a.sin_family = AF_INET;
			a.sin_port = htons(SSL_PORT);
			for (const Network& n : networks)
			{
				a.sin_addr.s_addr = n.own | ~n.mask;
				targets.push_back(a);
			}
			std::string manual;
			{
				std::lock_guard<std::mutex> lock(mutex);
				manual = requested;
			}
			for (const std::string& text : { config.lastAddress, manual })
				if (!text.empty() && ParseAddress(text, a))
					targets.push_back(a);
			for (const sockaddr_in& t : targets)
				askOne(t);
		}

		void askOne(const sockaddr_in& to)
		{
			ssl_datagram d{};
			d.magic = SSL_MAGIC;
			d.proto = SSL_PROTO;
			d.kind = SSL_ASK;
			memcpy(d.nonce, nonce, sizeof d.nonce);
			memcpy(d.tag, ownTag, sizeof d.tag);
			snprintf(d.name, sizeof d.name, "%s", config.computerName.c_str());
			uint32_t own = OwnAddressNear(networks, to.sin_addr.s_addr);
			memcpy(d.ip, &own, sizeof d.ip);
			d.port = udpPort;
			sendto(udp, reinterpret_cast<const char*>(&d), sizeof d, 0, reinterpret_cast<const sockaddr*>(&to), sizeof to);
		}

		void hearDatagrams(SOCKET source, double now)
		{
			ssl_datagram d;
			sockaddr_in from{};
			socklen_t size = sizeof from;
			for (int i = 0; i < 64; i++)
			{
				size = sizeof from;
				int n = recvfrom(source, reinterpret_cast<char*>(&d), sizeof d, 0, reinterpret_cast<sockaddr*>(&from), &size);
				if (n == SOCKET_ERROR)
				{
					int error = WSAGetLastError();
					if (error == WSAECONNRESET || error == WSAEMSGSIZE)
						continue;
					return;
				}
				if (n != sizeof d || d.magic != SSL_MAGIC)
					continue;
				uint32_t claimed;
				memcpy(&claimed, d.ip, sizeof claimed);
				uint32_t own = OwnAddressNear(networks, claimed);
				if (claimed && own && own != claimed)
					from.sin_addr.s_addr = claimed;
				if (d.kind == SSL_KNOCK)
				{
					from.sin_port = htons(SSL_PORT);
					if (tcp == INVALID_SOCKET)
						askOne(from);
					continue;
				}
				if (d.kind != SSL_ANSWER || memcmp(d.nonce, nonce, sizeof nonce))
					continue;
				Seen s;
				s.address = from;
				s.address.sin_port = htons(SSL_PORT);
				s.since = s.time = now;
				s.mismatch = d.proto != SSL_PROTO;
				s.info.inUse = StreamsTo(from.sin_addr.s_addr);
				s.info.name = Printable(d.name, sizeof d.name);
				s.info.address = AddressText(from);
				s.info.open = d.open == 1;
				for (const Key& k : config.paired)
				{
					uint8_t tag[16];
					ssx_tag(tag, k.data(), nonce);
					s.info.paired |= !crypto_verify16(tag, d.tag);
				}
				auto same = std::find_if(seen.begin(), seen.end(), [&](const Seen& o) { return o.address.sin_addr.s_addr == from.sin_addr.s_addr; });
				if (same != seen.end())
				{
					s.since = same->since;
					*same = s;
				}
				else if (seen.size() < 16)
					seen.push_back(s);
			}
		}

		void pick(double now)
		{
			std::erase_if(seen, [&](const Seen& s) { return now - s.time > ForgetSeconds; });
			publish([&](LinkStatus& s)
			{
				s.found.clear();
				for (const Seen& o : seen)
					s.found.push_back(o.info);
			});
			std::string manual;
			{
				std::lock_guard<std::mutex> lock(mutex);
				manual = requested;
			}
			const Seen* target = nullptr;
			for (const Seen& s : seen)
				if (!manual.empty() && s.info.address == manual)
					target = &s;

			auto rank = [&](const Seen& s) { return (s.info.paired ? 2 : 0) + (s.info.address == config.lastAddress ? 1 : 0); };
			const Seen* used = nullptr;
			int equal = 0;
			bool connectedIsUsed = false;
			for (const Seen& s : seen)
			{
				if (!s.info.inUse)
					continue;
				connectedIsUsed |= s.address.sin_addr.s_addr == peer.sin_addr.s_addr;
				if (!used || rank(s) > rank(*used))
				{
					used = &s;
					equal = 1;
				}
				else if (rank(s) == rank(*used))
					equal++;
			}

			if (tcp != INVALID_SOCKET)
			{
				const bool other = target ? target->address.sin_addr.s_addr != peer.sin_addr.s_addr : used && !connectedIsUsed && !chosen;
				if (!other)
					return;
				closeTcp(target ? "another headset was chosen" : "another headset is in use");
				nextTry = now;
			}
			if (now < nextTry)
				return;

			if (!target && used)
			{
				if (equal > 1 || (!used->info.paired && !used->info.open))
					return;
				target = used;
			}
			if (!target)
			{
				int open = 0;
				for (const Seen& s : seen)
				{
					if (now - s.since < AnswerSeconds)
						return;
					if (s.info.paired && (!target || rank(s) > rank(*target)))
						target = &s;
				}
				if (!target && pairing)
					for (const Seen& s : seen)
						if (s.info.open)
						{
							open++;
							target = &s;
						}
				if (open > 1)
					target = nullptr;
			}
			if (!target)
				return;
			if (target->mismatch)
			{
				publish([](LinkStatus& s) { s.phase = LinkPhase::VersionMismatch; });
				return;
			}
			chosen = !manual.empty() && target->info.address == manual;
			worn = target->info.inUse;
			connectPeer(*target, now);
		}

		void connectPeer(const Seen& target, double now)
		{
			tcp = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
			if (tcp == INVALID_SOCKET)
				return;
			BOOL on = TRUE;
			setsockopt(tcp, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&on), sizeof on);
#ifdef _WIN32
			WSAEventSelect(tcp, tcpEvent, FD_CONNECT | FD_READ | FD_WRITE | FD_CLOSE);
			const int waiting = WSAEWOULDBLOCK;
#else
			fcntl(tcp, F_SETFL, fcntl(tcp, F_GETFL) | O_NONBLOCK);
			fcntl(tcp, F_SETFD, FD_CLOEXEC);
			const int waiting = EINPROGRESS;
#endif
			peer = target.address;
			opening = true;
			ready = live = false;
			connectedAt = heardAt = now;
			received = 0;
			output.clear();
			std::string name = target.info.name;
			publish([&](LinkStatus& s)
			{
				s.phase = LinkPhase::Connecting;
				s.name = name;
				s.address = AddressText(peer);
				s.code.clear();
			});
			if (connect(tcp, reinterpret_cast<const sockaddr*>(&peer), sizeof peer) == SOCKET_ERROR && WSAGetLastError() != waiting)
				closeTcp("connection refused");
		}

		void begin()
		{
			uint8_t seed[32], first[64];
			opening = false;
			if (!random(seed, sizeof seed))
			{
				closeTcp("no random numbers");
				return;
			}
			ssx_begin(&session, 1, config.secret.data(), seed, config.computerName.c_str());
			crypto_wipe(seed, sizeof seed);
			uint32_t n = ssx_first(&session, first);
			output.insert(output.end(), first, first + n);
			flush();
		}

		void handshakeDone()
		{
			Key k;
			memcpy(k.data(), session.peer, k.size());
			known = std::find(config.paired.begin(), config.paired.end(), k) != config.paired.end();
			ready = true;
			if (!known && !pairing && !chosen && !worn)
			{
				closeTcp("unknown headset");
				return;
			}
			std::string code = known ? "" : session.code;
			publish([&](LinkStatus& s)
			{
				s.headset = k;
				s.code = code;
				if (!code.empty())
					s.phase = LinkPhase::Pairing;
			});
		}

		void message(const uint8_t* m, uint32_t size, double now)
		{
			ssl_head head;
			if (size < sizeof head)
			{
				closeTcp("broken message");
				return;
			}
			memcpy(&head, m, sizeof head);
			m += sizeof head;
			size -= sizeof head;
			if (head.type > SSL_REALIGN || head.type < SSL_HELLO)
				return;
			if (!ssl_valid(head.type, m, size) || live == (head.type == SSL_HELLO))
			{
				closeTcp("broken message");
				return;
			}
			if (head.type == SSL_HELLO)
				hello(m, now);
			else if (head.type == SSL_CAMERA)
			{
				auto lens = std::make_unique<ssl_camera>();
				memcpy(lens.get(), m, sizeof *lens);
				if (!Sound(*lens))
				{
					closeTcp("broken lens data");
					return;
				}
				listener.onLens(*lens);
			}
			else if (head.type == SSL_SPOTS)
			{
				ssl_spots frame;
				ssl_spot spots[SSL_MAX_SPOTS];
				memcpy(&frame, m, sizeof frame);
				memcpy(spots, m + sizeof frame, frame.count * sizeof(ssl_spot));
				for (int i = 0; i < frame.count; i++)
					if (!(spots[i].x >= 0.0f && spots[i].x < 4096.0f && spots[i].y >= 0.0f && spots[i].y < 4096.0f))
					{
						closeTcp("broken message");
						return;
					}
				if (clock.fit().valid)
					listener.onSpots(frame, spots, clock.fit());
			}
			else if (head.type == SSL_PONG)
			{
				ssl_pong p;
				memcpy(&p, m, sizeof p);
				if (p.token > token || token - p.token >= pingSent.size() || p.token == 0)
					return;
				clock.add(pingSent[p.token % pingSent.size()], now, static_cast<double>(p.got_ns) * 1e-9, static_cast<double>(p.sent_ns) * 1e-9);
				publish([&](LinkStatus& s)
				{
					s.clockSigma = clock.fit().sigma;
					s.tripMs = clock.bestTrip() * 1000.0;
				});
			}
			else if (head.type == SSL_STATE)
			{
				ssl_state v;
				memcpy(&v, m, sizeof v);
				publish([&](LinkStatus& s)
				{
					s.cameraState = v.cameras;
					s.cameraReason = v.reason;
					s.battery = v.battery;
					double sum = 0.0;
					int count = 0;
					for (uint16_t f : v.fps_x10)
						if (f)
						{
							sum += f * 0.1;
							count++;
						}
					s.framesPerSecond = count ? sum / count : 0.0;
				});
			}
			else if (head.type == SSL_REALIGN)
				listener.onRealign();
		}

		void hello(const uint8_t* m, double now)
		{
			ssl_hello h;
			memcpy(&h, m, sizeof h);
			Key k;
			memcpy(k.data(), session.peer, k.size());
			bool added = !known;
			if (added)
				config.paired.push_back(k);
			known = true;
			live = true;
			liveAt = now;
			wantSent = -1;
			nextPing = nextResult = 0.0;
			config.lastAddress = AddressText(peer);
			{
				std::lock_guard<std::mutex> lock(mutex);
				requested.clear();
				shared.phase = LinkPhase::Connected;
				shared.code.clear();
				shared.headset = k;
				shared.name = Printable(h.model, sizeof h.model);
				shared.firmware = Printable(h.firmware, sizeof h.firmware);
				shared.app = Printable(h.build, sizeof h.build);
				shared.cameras = h.cameras;
				shared.clockSigma = 0.0;
			}
			log("Headset %s connected", Printable(h.model, sizeof h.model));
			listener.onConnected(k, added, h);
		}

		void hearTcp(double now)
		{
			for (int round = 0; round < 32 && tcp != INVALID_SOCKET; round++)
			{
				int n = recv(tcp, reinterpret_cast<char*>(input.data() + received), static_cast<int>(input.size() - received), 0);
				if (n == 0)
				{
					closeTcp(ready || live ? "headset left" : "headset refused");
					return;
				}
				if (n < 0)
				{
					if (WSAGetLastError() != WSAEWOULDBLOCK)
						closeTcp("receiving failed");
					return;
				}
				received += static_cast<uint32_t>(n);
				uint32_t at = 0;
				while (received - at >= 4)
				{
					uint32_t length;
					memcpy(&length, input.data() + at, 4);
					if (length > SSL_MAX_FRAME || (!ready && length > 200))
					{
						closeTcp("bad length");
						return;
					}
					if (received - at < 4 + length)
						break;
					if (!ready)
					{
						uint8_t answer[256];
						uint32_t made = 0;
						int step = ssx_step(&session, input.data() + at, length, answer, &made);
						output.insert(output.end(), answer, answer + made);
						if (step == SSX_FAIL)
							closeTcp("handshake failed");
						else if (step == SSX_READY)
							handshakeDone();
					}
					else
					{
						int size = ssx_open(&session, plain.data(), input.data() + at, length);
						if (size < 0)
							closeTcp("message could not be verified");
						else
						{
							heardAt = now;
							message(plain.data(), static_cast<uint32_t>(size), now);
						}
					}
					if (tcp == INVALID_SOCKET)
						return;
					at += 4 + length;
				}
				if (at)
				{
					memmove(input.data(), input.data() + at, received - at);
					received -= at;
				}
			}
		}

		void upkeep(double now)
		{
			if (tcp == INVALID_SOCKET)
				return;
			if (!ready && now - connectedAt > HandshakeSeconds)
			{
				closeTcp("no answer");
				return;
			}
			if (ready && !live && now - connectedAt > PairingSeconds)
			{
				closeTcp("pairing timed out");
				return;
			}
			if (!live)
			{
				if (ready && known && now - connectedAt > AskedSeconds)
				{
					std::string code = session.code;
					publish([&](LinkStatus& s)
					{
						s.code = code;
						s.phase = LinkPhase::Pairing;
					});
				}
				flush();
				return;
			}
			if (now - heardAt > SilenceSeconds)
			{
				closeTcp("headset is silent");
				return;
			}
			if (now >= nextPing)
			{
				nextPing = now + (now - liveAt < 1.5 ? 0.04 : 0.25);
				ssl_ping p{ ++token };
				pingSent[token % pingSent.size()] = Now();
				tell(SSL_PING, &p, sizeof p);
			}
			const int run = (want ? 1 : 0) | (flashing ? 2 : 0);
			if (run != wantSent)
			{
				ssl_want w{};
				w.run = static_cast<uint8_t>(run & 1);
				w.flashes = static_cast<uint8_t>(run >> 1);
				tell(SSL_WANT, &w, sizeof w);
				wantSent = run;
			}
			if (now >= nextResult)
			{
				std::lock_guard<std::mutex> lock(mutex);
				if (!result.empty())
					tell(SSL_RESULT, result.data(), static_cast<uint32_t>(result.size()));
				nextResult = now + 1.0;
			}
			flush();
		}

		void run()
		{
			publish([](LinkStatus& s) { s.phase = LinkPhase::Searching; });
			while (!quit)
			{
				const int wait = tcp != INVALID_SOCKET && live && Now() - liveAt < 1.5 ? 10 : 50;
#ifndef _WIN32
				pollfd events[] = { { wake, POLLIN, 0 }, { udp, POLLIN, 0 }, { knocks, POLLIN, 0 },
					{ tcp, static_cast<short>(opening ? POLLOUT : output.empty() ? POLLIN : POLLIN | POLLOUT), 0 } };
				poll(events, 4, wait);
				eventfd_t count;
				eventfd_read(wake, &count);
				double now = Now();
				for (SOCKET s : { udp, knocks })
					if (s != INVALID_SOCKET)
						hearDatagrams(s, now);
				if (tcp != INVALID_SOCKET)
				{
					if (opening && events[3].revents)
					{
						int error = 0;
						socklen_t size = sizeof error;
						if (getsockopt(tcp, SOL_SOCKET, SO_ERROR, &error, &size) || error)
							closeTcp("connection refused");
						else
							begin();
					}
#else
				HANDLE events[] = { wake, udpEvent, tcpEvent };
				WSAWaitForMultipleEvents(3, events, FALSE, wait, FALSE);
				WSAResetEvent(wake);
				double now = Now();
				WSANETWORKEVENTS e{};
				WSAResetEvent(udpEvent);
				for (SOCKET s : { udp, knocks })
				{
					if (s == INVALID_SOCKET)
						continue;
					WSAEnumNetworkEvents(s, nullptr, &e);
					hearDatagrams(s, now);
				}
				if (tcp != INVALID_SOCKET)
				{
					e = {};
					WSAEnumNetworkEvents(tcp, tcpEvent, &e);
					if (e.lNetworkEvents & FD_CONNECT)
					{
						if (e.iErrorCode[FD_CONNECT_BIT])
							closeTcp("connection refused");
						else
							begin();
					}
#endif
					if (tcp != INVALID_SOCKET && !opening)
						hearTcp(now);
				}
				if (now >= nextAsk)
					ask(now);
				pick(now);
				upkeep(now);
			}
			closeTcp(nullptr);
			publish([](LinkStatus& s) { s = {}; });
		}
	};

	bool CameraLink::random(uint8_t* data, size_t size)
	{
#ifdef _WIN32
		return BCryptGenRandom(nullptr, data, static_cast<ULONG>(size), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
#else
		return getrandom(data, size, 0) == static_cast<ssize_t>(size);
#endif
	}

	Key CameraLink::publicKey(const Key& secret)
	{
		Key k;
		crypto_x25519_public_key(k.data(), secret.data());
		return k;
	}

	CameraLink::CameraLink(LinkListener& listener) : impl(std::make_unique<Impl>(listener))
	{
	}

	CameraLink::~CameraLink()
	{
		stop();
	}

	bool CameraLink::start(const LinkConfig& config)
	{
		stop();
		Impl& o = *impl;
#ifdef _WIN32
		WSADATA data;
		o.winsock = WSAStartup(MAKEWORD(2, 2), &data) == 0;
		if (!o.winsock)
			return false;
#endif
		o.config = config;
		if (o.config.computerName.empty())
			o.config.computerName = "PC";
		o.config.computerName = Printable(o.config.computerName.c_str(), 31);
		o.pairing = config.allowPairing;
		uint8_t own[32], hash[32];
		crypto_x25519_public_key(own, o.config.secret.data());
		crypto_blake2b(hash, sizeof hash, own, sizeof own);
		memcpy(o.ownTag, hash, sizeof o.ownTag);
		o.input.resize(4 + SSL_MAX_FRAME);
		o.plain.resize(SSL_MAX_PLAIN);
#ifdef _WIN32
		o.wake = WSACreateEvent();
		o.udpEvent = WSACreateEvent();
		o.tcpEvent = WSACreateEvent();
		auto listen = [&](SOCKET s) { return WSAEventSelect(s, o.udpEvent, FD_READ) != SOCKET_ERROR; };
#else
		o.wake = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
		auto listen = [&](SOCKET s) { return !fcntl(s, F_SETFD, FD_CLOEXEC) && !fcntl(s, F_SETFL, fcntl(s, F_GETFL) | O_NONBLOCK); };
#endif
		BOOL on = TRUE;
		sockaddr_in any{};
		any.sin_family = AF_INET;
		o.udp = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		setsockopt(o.udp, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&on), sizeof on);
		socklen_t length = sizeof any;
		if (bind(o.udp, reinterpret_cast<const sockaddr*>(&any), sizeof any) == SOCKET_ERROR || getsockname(o.udp, reinterpret_cast<sockaddr*>(&any), &length) == SOCKET_ERROR || !listen(o.udp))
		{
			stop();
			return false;
		}
		o.udpPort = ntohs(any.sin_port);
		o.knocks = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		any.sin_port = htons(SSL_PORT);
		if (bind(o.knocks, reinterpret_cast<const sockaddr*>(&any), sizeof any) == SOCKET_ERROR || !listen(o.knocks))
		{
			closesocket(o.knocks);
			o.knocks = INVALID_SOCKET;
		}
		o.seen.clear();
		o.nextAsk = o.nextTry = 0.0;
		o.quit = false;
		o.thread = std::thread([this]
		{
			try
			{
				impl->run();
			}
			catch (const std::exception& e)
			{
				impl->log("Headset link stopped: %s", e.what());
			}
		});
		return true;
	}

	void CameraLink::stop()
	{
		Impl& o = *impl;
		o.quit = true;
		wakeUp();
		if (o.thread.joinable())
			o.thread.join();
		for (SOCKET* s : { &o.udp, &o.knocks, &o.tcp })
		{
			if (*s != INVALID_SOCKET)
				closesocket(*s);
			*s = INVALID_SOCKET;
		}
#ifdef _WIN32
		for (WSAEVENT* e : { &o.wake, &o.udpEvent, &o.tcpEvent })
		{
			if (*e != WSA_INVALID_EVENT)
				WSACloseEvent(*e);
			*e = WSA_INVALID_EVENT;
		}
		if (o.winsock)
			WSACleanup();
		o.winsock = false;
#else
		if (o.wake >= 0)
			close(o.wake);
		o.wake = -1;
#endif
		crypto_wipe(o.config.secret.data(), o.config.secret.size());
	}

	void CameraLink::connectTo(const std::string& address)
	{
		{
			std::lock_guard<std::mutex> lock(impl->mutex);
			impl->requested = address;
		}
		wakeUp();
	}

	void CameraLink::wakeUp()
	{
#ifdef _WIN32
		if (impl->wake != WSA_INVALID_EVENT)
			WSASetEvent(impl->wake);
#else
		if (impl->wake >= 0)
			eventfd_write(impl->wake, 1);
#endif
	}

	void CameraLink::allowPairing(bool allow)
	{
		impl->pairing = allow;
	}

	void CameraLink::wantCameras(bool want)
	{
		impl->want = want;
	}

	void CameraLink::haveFlashing(bool flashing)
	{
		impl->flashing = flashing;
	}

	void CameraLink::setResult(const ssl_result& result)
	{
		std::lock_guard<std::mutex> lock(impl->mutex);
		const uint8_t* p = reinterpret_cast<const uint8_t*>(&result);
		impl->result.assign(p, p + sizeof result);
	}

	LinkStatus CameraLink::status() const
	{
		std::lock_guard<std::mutex> lock(impl->mutex);
		return impl->shared;
	}
}
