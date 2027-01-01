// SPDX-License-Identifier: AGPL-3.0-only
// Added by Shinyflvres, 2027-01-01. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <initguid.h>
#include <devpkey.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <setupapi.h>
#include <wrl/client.h>

#include "PimaxCameras.h"
#include "ss_headsets.h"

extern "C"
{
#include "ss_link.h"
}
#include "ss_spots.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <thread>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mf.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "setupapi.lib")

namespace camera
{
	namespace
	{
		using Microsoft::WRL::ComPtr;

		// Four gray 640 x 480 images side by side. The row above them holds the exposure data.
		constexpr int Cameras = 4, Width = 640, Height = 480, Stride = 2560, Rows = 832;
		constexpr double Pi = 3.14159265358979323846;

		// The lens formula turns around close to 93 degrees, past this angle it is continued straight.
		constexpr double EdgeAngle = 85.0 * Pi / 180.0;

		// How the first camera sits in the headset, measured with a tracker on a Dream Air.
		// The rest is learned for every headset, see the profile.
		constexpr double FirstTurn[4] = { -0.254941384989, 0.034655255096, 0.934173587415, -0.247231899420 };
		constexpr double MiddleInHead[3] = { -0.005, -0.025, -0.053 };

		// A laser sweep leaves a flash of full brightness in the 40 us images.
		constexpr ss_cfg Flash = { 150, 250, 400, 1, 60 };

		constexpr wchar_t CameraPart[] = L"vid_34a4&pid_0014";
		constexpr DWORD SilenceMs = 2000;
		constexpr double RetrySeconds = 2.0, WindowSeconds = 1.0;
		constexpr size_t MostWindows = 600;

		// Newer Windows SDKs call it MF_DEVSOURCE_ATTRIBUTE_FRAMESERVER_SHARE_MODE.
		const GUID ShareMode = { 0x44d1a9bc, 0x2999, 0x4238, { 0xae, 0x43, 0x07, 0x30, 0xce, 0xb2, 0xab, 0x1b } };

		struct Exposure
		{
			bool bright;
			uint64_t middleUs;
			uint32_t number;
			uint16_t lengthUs[Cameras], row[Cameras];
		};

		bool Parse(const uint8_t* p, size_t size, Exposure& e)
		{
			if (size != static_cast<size_t>(Stride) * Rows || (p[32] & 0x7f) != 0x06)
				return false;
			e.bright = (p[32] & 0x80) != 0;
			memcpy(&e.middleUs, p + 33, sizeof e.middleUs);
			memcpy(&e.number, p + 41, sizeof e.number);
			memcpy(e.lengthUs, p + 45, sizeof e.lengthUs);
			memcpy(e.row, p + 61, sizeof e.row);
			for (uint16_t row : e.row)
				if (row < 1 || row + Height > Rows)
					return false;
			return true;
		}

		std::string Attribute(const std::string& text, size_t from, size_t to, const char* name)
		{
			const std::string key = std::string(" ") + name + "=\"";
			const size_t a = text.find(key, from);
			if (a == std::string::npos || a >= to)
				return {};
			const size_t begin = a + key.size(), end = text.find('"', begin);
			return end == std::string::npos || end > to ? std::string() : text.substr(begin, end - begin);
		}

		bool Numbers(const std::string& text, double* out, int count)
		{
			const char* p = text.c_str();
			for (int i = 0; i < count; i++)
			{
				char* end = nullptr;
				out[i] = std::strtod(p, &end);
				if (end == p || !std::isfinite(out[i]))
					return false;
				p = end;
			}
			return true;
		}

		double Bend(const double* k, double t)
		{
			const double q = t * t;
			return t * (1.0 + q * (k[0] + q * (k[1] + q * (k[2] + q * k[3]))));
		}

		double Radius(const double* k, double t)
		{
			if (t <= EdgeAngle)
				return Bend(k, t);
			return Bend(k, EdgeAngle) + (t - EdgeAngle) * (Bend(k, EdgeAngle) - Bend(k, EdgeAngle - 0.01)) / 0.01;
		}

		void Project(const double* k, double vx, double vy, double& x, double& y)
		{
			const double t = std::hypot(vx, vy), r = t > 1e-12 ? Radius(k, t) / t : 1.0;
			const double a = vx * r, b = vy * r, q = a * a + b * b;
			x = a + 2.0 * k[4] * a * b + k[5] * (q + 2.0 * a * a);
			y = b + k[4] * (q + 2.0 * b * b) + 2.0 * k[5] * a * b;
		}

		// Turns a pixel into its ray, written as direction times angle from the axis.
		bool Unproject(const double* k, double x, double y, double& vx, double& vy)
		{
			vx = x;
			vy = y;
			double left = 1.0;
			for (int i = 0; i < 40 && left > 1e-11; i++)
			{
				constexpr double h = 1e-6;
				double px, py, ax, ay, bx, by, cx, cy, dx, dy;
				Project(k, vx, vy, px, py);
				Project(k, vx + h, vy, ax, ay);
				Project(k, vx - h, vy, bx, by);
				Project(k, vx, vy + h, cx, cy);
				Project(k, vx, vy - h, dx, dy);
				const double a = (ax - bx) / (2 * h), b = (cx - dx) / (2 * h), c = (ay - by) / (2 * h), d = (cy - dy) / (2 * h);
				const double det = a * d - b * c, ex = x - px, ey = y - py;
				if (std::fabs(det) < 1e-9)
					return false;
				vx += std::clamp((d * ex - b * ey) / det, -0.3, 0.3);
				vy += std::clamp((a * ey - c * ex) / det, -0.3, 0.3);
				left = std::hypot(ex, ey);
			}
			return left < 1e-6;
		}

		void Rotate(const double* m, const double* v, double* out)
		{
			for (int i = 0; i < 3; i++)
				out[i] = m[3 * i] * v[0] + m[3 * i + 1] * v[1] + m[3 * i + 2] * v[2];
		}

		void RotateBack(const double* m, const double* v, double* out)
		{
			for (int i = 0; i < 3; i++)
				out[i] = m[i] * v[0] + m[3 + i] * v[1] + m[6 + i] * v[2];
		}

		void MatrixOf(const double* q, double* m)
		{
			const double w = q[0], x = q[1], y = q[2], z = q[3];
			const double r[9] = { 1 - 2 * (y * y + z * z), 2 * (x * y - w * z), 2 * (x * z + w * y), 2 * (x * y + w * z), 1 - 2 * (x * x + z * z), 2 * (y * z - w * x), 2 * (x * z - w * y), 2 * (y * z + w * x), 1 - 2 * (x * x + y * y) };
			std::copy(r, r + 9, m);
		}

		void QuaternionOf(const double* m, double* q)
		{
			const double t[4] = { m[0] + m[4] + m[8], m[0] - m[4] - m[8], m[4] - m[0] - m[8], m[8] - m[0] - m[4] };
			const int i = static_cast<int>(std::max_element(t, t + 4) - t);
			const double s = 2.0 * std::sqrt(std::max(0.0, 1.0 + t[i]));
			switch (i)
			{
			case 0: q[0] = s / 4; q[1] = (m[7] - m[5]) / s; q[2] = (m[2] - m[6]) / s; q[3] = (m[3] - m[1]) / s; break;
			case 1: q[0] = (m[7] - m[5]) / s; q[1] = s / 4; q[2] = (m[1] + m[3]) / s; q[3] = (m[2] + m[6]) / s; break;
			case 2: q[0] = (m[2] - m[6]) / s; q[1] = (m[1] + m[3]) / s; q[2] = s / 4; q[3] = (m[5] + m[7]) / s; break;
			default: q[0] = (m[3] - m[1]) / s; q[1] = (m[2] + m[6]) / s; q[2] = (m[5] + m[7]) / s; q[3] = s / 4; break;
			}
		}

		std::filesystem::path CalibrationFile()
		{
			wchar_t text[MAX_PATH] = L"";
			const DWORD n = GetEnvironmentVariableW(L"ProgramData", text, MAX_PATH);
			if (n == 0 || n >= MAX_PATH)
				return {};
			std::filesystem::path newest;
			std::filesystem::file_time_type time{};
			std::error_code error;
			for (std::filesystem::directory_iterator it(std::filesystem::path(text) / L"pimax" / L"slam", error), end; !error && it != end; it.increment(error))
			{
				const std::wstring name = it->path().filename().wstring();
				if (name.rfind(L"device_calibration_", 0) != 0 || it->path().extension() != L".xml")
					continue;
				std::error_code wrong;
				const auto written = it->last_write_time(wrong);
				if (!wrong && (newest.empty() || written > time))
				{
					newest = it->path();
					time = written;
				}
			}
			return newest;
		}

		// The USB name, like "Pimax Dream Air".
		std::string ModelName()
		{
			std::string found;
			HDEVINFO list = SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT);
			if (list == INVALID_HANDLE_VALUE)
				return found;
			SP_DEVINFO_DATA part{ sizeof part };
			for (DWORD i = 0; SetupDiEnumDeviceInfo(list, i, &part); i++)
			{
				wchar_t id[MAX_PATH] = L"", name[128] = L"";
				DEVPROPTYPE type = 0;
				if (!SetupDiGetDeviceInstanceIdW(list, &part, id, MAX_PATH, nullptr) || !wcsstr(id, L"VID_34A4"))
					continue;
				if (!SetupDiGetDevicePropertyW(list, &part, &DEVPKEY_Device_BusReportedDeviceDesc, &type, reinterpret_cast<BYTE*>(name), sizeof name - sizeof(wchar_t), nullptr, 0))
					continue;
				if (!wcsstr(name, L"Dream Air"))
					continue;
				found.clear();
				for (const wchar_t* c = name; *c; c++)
					found += *c < 128 ? static_cast<char>(*c) : '?';
				break;
			}
			SetupDiDestroyDeviceInfoList(list);
			return found;
		}

		Key KeyOf(const std::string& serial)
		{
			Key key{};
			uint64_t h = 1469598103934665603ull;
			for (size_t i = 0; i < key.size(); i++)
			{
				for (char c : serial)
					h = (h ^ static_cast<uint8_t>(c)) * 1099511628211ull;
				h = (h ^ i) * 1099511628211ull;
				key[i] = static_cast<uint8_t>(h >> 32);
			}
			return key;
		}

		class Arrival : public IMFSourceReaderCallback
		{
		public:
			Arrival() : ready(CreateEventW(nullptr, FALSE, FALSE, nullptr)) {}

			STDMETHODIMP QueryInterface(REFIID id, void** out) override
			{
				if (id != __uuidof(IUnknown) && id != __uuidof(IMFSourceReaderCallback))
				{
					*out = nullptr;
					return E_NOINTERFACE;
				}
				*out = static_cast<IMFSourceReaderCallback*>(this);
				AddRef();
				return S_OK;
			}
			STDMETHODIMP_(ULONG) AddRef() override { return ++users; }
			STDMETHODIMP_(ULONG) Release() override
			{
				const ULONG left = --users;
				if (left == 0)
					delete this;
				return left;
			}
			STDMETHODIMP OnReadSample(HRESULT result, DWORD, DWORD flags, LONGLONG when, IMFSample* image) override
			{
				{
					std::lock_guard<std::mutex> lock(mutex);
					broken = FAILED(result) || (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM)) != 0;
					sample = image;
					time = when;
				}
				SetEvent(ready);
				return S_OK;
			}
			STDMETHODIMP OnEvent(DWORD, IMFMediaEvent*) override { return S_OK; }
			STDMETHODIMP OnFlush(DWORD) override { return S_OK; }

			bool take(DWORD waitMs, ComPtr<IMFSample>& image, double& seconds)
			{
				if (WaitForSingleObject(ready, waitMs) != WAIT_OBJECT_0)
					return false;
				std::lock_guard<std::mutex> lock(mutex);
				image = std::move(sample);
				sample.Reset();
				seconds = static_cast<double>(time) * 1e-7;
				return !broken;
			}

		private:
			virtual ~Arrival() { CloseHandle(ready); }

			std::atomic<ULONG> users{ 1 };
			HANDLE ready;
			std::mutex mutex;
			ComPtr<IMFSample> sample;
			LONGLONG time = 0;
			bool broken = false;
		};
	}

	PimaxRig::PimaxRig() = default;
	PimaxRig::~PimaxRig() = default;

	bool PimaxRig::read(const std::string& xml)
	{
		name.clear();
		eyes.clear();
		grids.clear();
		name = Attribute(xml, 0, xml.size(), "deviceUID");
		for (size_t at = xml.find("<Camera "); at != std::string::npos && eyes.size() < Cameras; at = xml.find("<Camera ", at + 1))
		{
			const size_t end = xml.find("</Camera>", at);
			if (end == std::string::npos)
				break;
			Eye e;
			if (!Numbers(Attribute(xml, at, end, "principal_point"), e.center, 2) || !Numbers(Attribute(xml, at, end, "focal_length"), e.focal, 2)
				|| !Numbers(Attribute(xml, at, end, "radial_distortion"), e.lens, 6) || !Numbers(Attribute(xml, at, end, "rowMajorRotationMat"), e.turn, 9)
				|| !Numbers(Attribute(xml, at, end, "translation"), e.shift, 3) || e.focal[0] < 1.0 || e.focal[1] < 1.0)
				return false;
			eyes.push_back(e);
		}
		if (eyes.size() != Cameras)
			return false;

		// Camera = turn * rig + shift, the rig is the first camera. The headset position is measured from the middle of the upper two.
		double place[Cameras][3], first[9];
		for (int i = 0; i < Cameras; i++)
		{
			const double back[3] = { -eyes[i].shift[0], -eyes[i].shift[1], -eyes[i].shift[2] };
			RotateBack(eyes[i].turn, back, place[i]);
		}
		MatrixOf(FirstTurn, first);

		for (int i = 0; i < Cameras; i++)
		{
			const Eye& e = eyes[i];
			ssl_camera c{};
			c.id = static_cast<uint8_t>(i);
			c.grid = SSL_GRID;
			c.width = Width;
			c.height = Height;
			double turn[9];
			for (int a = 0; a < 3; a++)
				for (int b = 0; b < 3; b++)
					turn[3 * a + b] = first[3 * a] * e.turn[3 * b] + first[3 * a + 1] * e.turn[3 * b + 1] + first[3 * a + 2] * e.turn[3 * b + 2];
			QuaternionOf(turn, c.q);
			double lever[3], moved[3];
			for (int k = 0; k < 3; k++)
				lever[k] = place[i][k] - 0.5 * (place[0][k] + place[1][k]);
			Rotate(first, lever, moved);
			for (int k = 0; k < 3; k++)
				c.t[k] = moved[k] + MiddleInHead[k];
			for (int y = 0; y < SSL_GRID; y++)
				for (int x = 0; x < SSL_GRID; x++)
				{
					const double px = x * (Width - 1.0) / (SSL_GRID - 1), py = y * (Height - 1.0) / (SSL_GRID - 1);
					double vx, vy;
					if (!Unproject(e.lens, (px - e.center[0]) / e.focal[0], (py - e.center[1]) / e.focal[1], vx, vy))
						return false;
					c.angle[y * SSL_GRID + x][0] = static_cast<float>(vx);
					c.angle[y * SSL_GRID + x][1] = static_cast<float>(vy);
				}
			grids.push_back(c);
		}
		return true;
	}

	bool PimaxRig::inside(int camera, double x, double y) const
	{
		const Eye& e = eyes[static_cast<size_t>(camera)];
		return std::hypot((x - e.center[0]) / e.focal[0], (y - e.center[1]) / e.focal[1]) < Bend(e.lens, EdgeAngle);
	}

	void ArrivalClock::reset()
	{
		windows.clear();
		current = {};
	}

	void ArrivalClock::add(double headset, double pc)
	{
		const double offset = pc - headset;
		if (windows.empty() || headset < windows.back().headset - WindowSeconds || std::fabs(offset - windows.back().offset) > 1.0)
		{
			windows.assign(1, { headset, offset });
			first = headset;
			windowEnd = headset + WindowSeconds;
			current = {};
			current.reference = headset;
			current.offset = offset;
			current.sigma = 0.01;
			current.valid = true;
			return;
		}
		if (headset >= windowEnd)
		{
			solve();
			windowEnd = headset + WindowSeconds;
			windows.push_back({ headset, offset });
			if (windows.size() > MostWindows)
				windows.pop_front();
		}
		else if (offset < windows.back().offset)
			windows.back() = { headset, offset };
		if (headset - first < 2.0 && offset < current.offset)
			current.offset = offset;
	}

	void ArrivalClock::solve()
	{
		const size_t n = windows.size();
		const double middle = windows[n / 2].headset;
		double slope = 0.0;
		std::vector<double> left(n);
		if (n >= 20)
		{
			// Twice, the second time without the windows that caught no early image.
			double most = 1e9;
			for (int pass = 0; pass < 2; pass++)
			{
				double s = 0, x = 0, y = 0, xx = 0, xy = 0;
				for (size_t i = 0; i < n; i++)
				{
					if (pass && left[i] > most)
						continue;
					const double a = windows[i].headset - middle, b = windows[i].offset - windows[n / 2].offset;
					s += 1; x += a; y += b; xx += a * a; xy += a * b;
				}
				// Without much time behind it the slope stays close to zero, real ones are below 50 ppm.
				const double spread = xx - x * x / s;
				slope = (xy - x * y / s) / (spread + 1e4);
				for (size_t i = 0; i < n; i++)
					left[i] = windows[i].offset - slope * (windows[i].headset - middle);
				std::vector<double> sorted = left;
				std::nth_element(sorted.begin(), sorted.begin() + n / 2, sorted.end());
				most = sorted[n / 2];
			}
		}
		for (size_t i = 0; i < n; i++)
			left[i] = windows[i].offset - slope * (windows[i].headset - middle);
		std::nth_element(left.begin(), left.begin() + n / 20, left.end());
		current.reference = middle;
		current.offset = left[n / 20];
		current.drift = slope;
		current.sigma = n >= 10 ? 0.0015 : 0.004;
		current.valid = true;
	}

	struct PimaxCameras::Impl
	{
		explicit Impl(LinkListener& l) : listener(l) {}

		LinkListener& listener;
		std::thread thread;
		std::mutex mutex;
		std::condition_variable signal;
		bool quit = false, want = false;

		mutable std::mutex statusMutex;
		LinkStatus shared;

		PimaxRig rig;
		ArrivalClock clock;
		ss_work work;
		std::string trouble;

		void say(const char* text)
		{
			if (trouble == text)
				return;
			trouble = text;
			if (*text)
				listener.onLog(text);
		}

		void show(LinkPhase phase, int cameras)
		{
			std::lock_guard<std::mutex> lock(statusMutex);
			shared.phase = phase;
			shared.cameraState = cameras;
			if (cameras != SSL_CAMS_RUNNING)
				shared.framesPerSecond = 0.0;
		}

		bool pause(double seconds)
		{
			std::unique_lock<std::mutex> lock(mutex);
			signal.wait_for(lock, std::chrono::duration<double>(seconds), [this] { return quit; });
			return !quit;
		}

		bool running()
		{
			std::lock_guard<std::mutex> lock(mutex);
			return want && !quit;
		}

		bool loadRig()
		{
			const std::filesystem::path path = CalibrationFile();
			if (path.empty())
				return false;
			std::ifstream file(path, std::ios::binary);
			const std::string text{ std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
			return rig.read(text);
		}

		HRESULT open(Arrival* arrival, ComPtr<IMFSourceReader>& reader)
		{
			ComPtr<IMFAttributes> kind, options;
			ComPtr<IMFActivate> found;
			ComPtr<IMFMediaSource> source;
			HRESULT hr = MFCreateAttributes(&kind, 1);
			if (FAILED(hr))
				return hr;
			kind->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
			IMFActivate** list = nullptr;
			UINT32 count = 0;
			if (FAILED(hr = MFEnumDeviceSources(kind.Get(), &list, &count)))
				return hr;
			for (UINT32 i = 0; i < count; i++)
			{
				WCHAR* name = nullptr;
				UINT32 length = 0;
				if (SUCCEEDED(list[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, &name, &length)))
				{
					_wcslwr_s(name, length + 1);
					if (wcsstr(name, CameraPart))
						found = list[i];
				}
				CoTaskMemFree(name);
				list[i]->Release();
			}
			CoTaskMemFree(list);
			if (!found)
				return MF_E_NOT_FOUND;
			found->SetUINT32(ShareMode, 1);
			if (FAILED(hr = found->ActivateObject(IID_PPV_ARGS(&source))))
				return hr;
			if (FAILED(hr = MFCreateAttributes(&options, 2)))
				return hr;
			options->SetUINT32(MF_READWRITE_DISABLE_CONVERTERS, TRUE);
			options->SetUnknown(MF_SOURCE_READER_ASYNC_CALLBACK, arrival);
			hr = MFCreateSourceReaderFromMediaSource(source.Get(), options.Get(), &reader);
			if (FAILED(hr))
				source->Shutdown();
			return hr;
		}

		void look(const uint8_t* image, const Exposure& e)
		{
			ssl_spot found[SSL_MAX_SPOTS];
			ss_spot raw[SSL_MAX_SPOTS];
			static_assert(sizeof(ss_spot) == sizeof(ssl_spot));
			for (int c = 0; c < Cameras; c++)
			{
				const int n = ss_find(image + static_cast<size_t>(e.row[c]) * Stride + c * Width, Width, Height, Stride, &Flash, &work, raw, SSL_MAX_SPOTS);
				ssl_spots frame{};
				for (int i = 0; i < n; i++)
					if (rig.inside(c, raw[i].x, raw[i].y))
						memcpy(&found[frame.count++], &raw[i], sizeof raw[i]);
				frame.camera = static_cast<uint8_t>(c);
				frame.overflow = static_cast<uint16_t>(work.overflow);
				frame.sequence = e.number;
				frame.exposure_ns = e.lengthUs[c] * 1000u;
				frame.start_ns = static_cast<int64_t>(e.middleUs) * 1000 - frame.exposure_ns / 2;
				listener.onSpots(frame, found, clock.fit());
			}
		}

		void greet()
		{
			const std::string model = ModelName();
			ssl_hello hello{};
			hello.headset = model.find("Dream Air SE") != std::string::npos ? SSL_PIMAX_DREAM_AIR_SE : SSL_PIMAX_DREAM_AIR;
			hello.cameras = Cameras;
			snprintf(hello.model, sizeof hello.model, "%s", model.empty() ? "Pimax Dream Air" : model.c_str());
			const Key key = KeyOf(rig.serial());
			{
				std::lock_guard<std::mutex> lock(statusMutex);
				shared.name = hello.model;
				shared.headset = key;
				shared.cameras = Cameras;
			}
			listener.onConnected(key, false, hello);
			for (const ssl_camera& lens : rig.lenses())
				listener.onLens(lens);
		}

		void session()
		{
			if (!loadRig())
			{
				say("the lens data of the Pimax cameras was not found, start Pimax Play");
				show(LinkPhase::Connected, SSL_CAMS_BLOCKED);
				return;
			}
			ComPtr<Arrival> arrival;
			arrival.Attach(new Arrival);
			ComPtr<IMFSourceReader> reader;
			const HRESULT hr = open(arrival.Get(), reader);
			if (FAILED(hr))
			{
				char text[128];
				snprintf(text, sizeof text, hr == MF_E_NOT_FOUND ? "the Pimax cameras are not connected" : "the Pimax cameras cannot be read (%08lx)", static_cast<unsigned long>(hr));
				say(text);
				show(LinkPhase::Connected, hr == MF_E_NOT_FOUND ? SSL_CAMS_STARTING : SSL_CAMS_BLOCKED);
				return;
			}

			clock.reset();
			bool greeted = false;
			int frames = 0;
			double second = 0.0;
			while (running())
			{
				ComPtr<IMFSample> sample;
				ComPtr<IMFMediaBuffer> buffer;
				double arrived = 0.0;
				if (FAILED(reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, nullptr, nullptr, nullptr, nullptr)) || !arrival->take(SilenceMs, sample, arrived))
					break;
				if (!sample || FAILED(sample->ConvertToContiguousBuffer(&buffer)))
					continue;
				BYTE* image = nullptr;
				DWORD size = 0;
				if (FAILED(buffer->Lock(&image, nullptr, &size)))
					continue;
				Exposure e;
				if (Parse(image, size, e))
				{
					if (!greeted)
					{
						greeted = true;
						greet();
						say("");
						show(LinkPhase::Connected, SSL_CAMS_RUNNING);
						second = arrived;
					}
					clock.add(static_cast<double>(e.middleUs) * 1e-6, arrived);
					if (!e.bright)
						look(image, e);
					frames++;
				}
				buffer->Unlock();
				if (arrived - second >= 1.0)
				{
					std::lock_guard<std::mutex> lock(statusMutex);
					shared.framesPerSecond = frames / (arrived - second);
					shared.clockSigma = clock.fit().sigma;
					second = arrived;
					frames = 0;
				}
			}
			reader->Flush(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS));
			reader.Reset();
			if (greeted)
				listener.onLost();
			if (running())
			{
				say(greeted ? "the Pimax cameras stopped, waiting for them" : "the Pimax cameras send no images yet");
				show(LinkPhase::Connected, SSL_CAMS_STARTING);
			}
		}

		void run()
		{
			SetThreadDescription(GetCurrentThread(), L"SpaceSync Pimax cameras");
			// Windows N has no media functions, and the driver must not fail because of that.
			const bool able = LoadLibraryW(L"mfplat.dll") && LoadLibraryW(L"mfreadwrite.dll") && LoadLibraryW(L"mf.dll");
			const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
			if (!able || FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE)))
			{
				say("Windows has no camera support installed (Media Feature Pack)");
				show(LinkPhase::Connected, SSL_CAMS_BLOCKED);
				if (com)
					CoUninitialize();
				return;
			}
			for (;;)
			{
				{
					std::unique_lock<std::mutex> lock(mutex);
					if (!want && !quit)
						show(LinkPhase::Connected, SSL_CAMS_OFF);
					signal.wait(lock, [this] { return want || quit; });
					if (quit)
						break;
				}
				try
				{
					session();
				}
				catch (const std::exception& e)
				{
					listener.onLog(e.what());
				}
				if (running())
					pause(RetrySeconds);
			}
			MFShutdown();
			if (com)
				CoUninitialize();
			show(LinkPhase::Off, SSL_CAMS_OFF);
		}
	};

	PimaxCameras::PimaxCameras(LinkListener& listener) : impl(std::make_unique<Impl>(listener)) {}

	PimaxCameras::~PimaxCameras()
	{
		stop();
	}

	void PimaxCameras::start()
	{
		if (impl->thread.joinable())
			return;
		impl->quit = false;
		impl->show(LinkPhase::Connected, SSL_CAMS_OFF);
		impl->thread = std::thread([this] { impl->run(); });
	}

	void PimaxCameras::stop()
	{
		{
			std::lock_guard<std::mutex> lock(impl->mutex);
			impl->quit = true;
		}
		impl->signal.notify_all();
		if (impl->thread.joinable())
			impl->thread.join();
	}

	void PimaxCameras::wantCameras(bool want)
	{
		{
			std::lock_guard<std::mutex> lock(impl->mutex);
			impl->want = want;
		}
		impl->signal.notify_all();
	}

	LinkStatus PimaxCameras::status() const
	{
		std::lock_guard<std::mutex> lock(impl->statusMutex);
		return impl->shared;
	}
}
#else
// Pimax Play only runs on Windows
#include "PimaxCameras.h"

namespace camera
{
	struct PimaxCameras::Impl {};
	PimaxCameras::PimaxCameras(LinkListener&) {}
	PimaxCameras::~PimaxCameras() = default;
	void PimaxCameras::start() {}
	void PimaxCameras::stop() {}
	void PimaxCameras::wantCameras(bool) {}
	LinkStatus PimaxCameras::status() const { return {}; }
}
#endif
