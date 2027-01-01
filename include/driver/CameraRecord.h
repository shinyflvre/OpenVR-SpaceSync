// SPDX-License-Identifier: AGPL-3.0-only
// Added by Shinyflvres, 2026-12-31. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#pragma once

#include "CameraAlignment.h"

#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#ifdef _WIN32
#include <share.h>
#else
#include <windows.h>
#endif
#include <vector>

namespace camera
{
	class Record
	{
	public:
		~Record() { close(); }

		void open(const std::filesystem::path& folder, double now)
		{
			close();
			std::error_code error;
			if (!std::filesystem::is_directory(folder, error))
				return;
#ifdef _WIN32
			wchar_t name[40];
			std::time_t clock = std::time(nullptr);
			tm local = {};
			localtime_s(&local, &clock);
			wcsftime(name, std::size(name), L"%Y%m%d_%H%M%S.txt", &local);
			file = _wfsopen((folder / name).c_str(), L"wb", _SH_DENYWR);
#else
			char name[40];
			std::time_t clock = std::time(nullptr);
			tm local = {};
			localtime_r(&clock, &local);
			std::strftime(name, sizeof name, "%Y%m%d_%H%M%S.txt", &local);
			file = std::fopen((folder / name).c_str(), "wb");
#endif
			base = now;
			lastTime = 0.0;
			clockNs = 0;
			given.clear();
			placed.clear();
			for (Vector& v : sights)
				v = {};
		}

		void close()
		{
			if (file)
				std::fclose(file);
			file = nullptr;
		}

		bool active() const { return file != nullptr; }

		void lenses(const Lens* list, int count)
		{
			for (int i = 0; file && i < count; i++)
			{
				const Lens& l = list[i];
				const Relation& r = l.headFromCamera;
				std::fprintf(file, "L %d %d %d %.12f %.12f %.12f %.12f %.9f %.9f %.9f", l.camera, l.width, l.height,
					r.rotation.w, r.rotation.x, r.rotation.y, r.rotation.z, r.translation.x, r.translation.y, r.translation.z);
				for (int k = 0; k < lensGrid * lensGrid; k++)
					std::fprintf(file, " %.8g %.8g", l.angle[k][0], l.angle[k][1]);
				std::fputc('\n', file);
			}
		}

		void stations(const std::vector<Station>& list)
		{
			if (!file)
				return;
			for (const Station& s : list)
			{
				bool same = false;
				for (const Station& g : given)
					same = same || (g.id == s.id && g.channel == s.channel && !std::memcmp(&g.pose, &s.pose, sizeof s.pose));
				if (same)
					continue;
				const Relation& r = s.pose;
				std::fprintf(file, "S %d %.7f %.7f %.7f %.12f %.12f %.12f %.12f %.3f\n", s.channel, r.translation.x, r.translation.y, r.translation.z,
					r.rotation.w, r.rotation.x, r.rotation.y, r.rotation.z, lastTime);
			}
			given = list;
		}

		void places(bool learned, const std::vector<Station>& list)
		{
			if (!file)
				return;
			if (!learned)
			{
				if (!placed.empty())
					std::fprintf(file, "G 0 %.3f\n", lastTime);
				placed.clear();
				return;
			}
			for (const Station& s : list)
			{
				bool same = false;
				for (const Station& g : placed)
					same = same || (g.id == s.id && g.channel == s.channel && g.sigma == s.sigma && !std::memcmp(&g.pose, &s.pose, sizeof s.pose));
				if (same)
					continue;
				const Relation& r = s.pose;
				std::fprintf(file, "G %d %.7f %.7f %.7f %.12f %.12f %.12f %.12f %.4f %.3f\n", s.channel, r.translation.x, r.translation.y, r.translation.z,
					r.rotation.w, r.rotation.x, r.rotation.y, r.rotation.z, s.sigma, lastTime);
			}
			placed = list;
		}

		void sight(uint8_t channel, const Vector& v)
		{
			if (!file || channel > maxStations || !std::memcmp(&sights[channel], &v, sizeof v))
				return;
			sights[channel] = v;
			std::fprintf(file, "E %d %.7f %.7f %.7f %.3f\n", channel, v.x, v.y, v.z, lastTime);
		}

		void head(const HeadEvent& e)
		{
			if (!file)
				return;
			const HeadSample& s = e.sample;
			if (e.kind == HeadEvent::Sample)
			{
				lastTime = s.time - base;
				std::fprintf(file, "H %.6f %.8f %.8f %.8f %.8f %.6f %.6f %.6f %u\n", lastTime, s.rotation.w, s.rotation.x, s.rotation.y, s.rotation.z,
					s.position.x, s.position.y, s.position.z, s.epoch);
			}
			else
				std::fprintf(file, "J %.6f %u %.10f %.10f %.10f %.10f %.7f %.7f %.7f %.6f %.6f %d\n", lastTime, s.epoch, e.jump.rotation.w, e.jump.rotation.x, e.jump.rotation.y,
					e.jump.rotation.z, e.jump.translation.x, e.jump.translation.y, e.jump.translation.z, e.sigmaYaw, e.sigmaPlace, e.known);
		}

		void device(const DeviceSample& s)
		{
			if (file)
				std::fprintf(file, "B %u %.6f %.6f %.6f %.6f\n", s.id, s.time - base, s.position.x, s.position.y, s.position.z);
		}

		void raw(const RawDevice& d)
		{
			if (!file)
				return;
			std::fprintf(file, "D %u %.6f", d.id, d.time - base);
			turn(d.frameRotation);
			place(d.frameShift);
			turn(d.rotation);
			place(d.position);
			place(d.velocity);
			place(d.turnRate);
			std::fputc('\n', file);
		}

		void raw(const RawPlacement& p)
		{
			if (!file)
				return;
			std::fprintf(file, "T %.6f %d %d", p.time - base, p.trackerValid, p.shownValid);
			for (const Placement* x : { &p.tracker, &p.shown })
			{
				turn(x->rotation);
				place(x->translation);
				std::fprintf(file, " %.7f", x->scale);
			}
			std::fputc('\n', file);
		}

		void frame(const Frame& f, const Clock& c, double now)
		{
			if (!file)
				return;
			if (clockNs == 0 || c.headsetNs - clockNs > 500000000 || c.headsetNs < clockNs)
			{
				clockNs = c.headsetNs;
				std::fprintf(file, "K %lld %.7f %.10f %.7f\n", static_cast<long long>(c.headsetNs), c.pcSeconds - base, c.drift, c.sigma);
			}
			std::fprintf(file, "F %d %u %lld %u %.6f %d", f.camera, f.sequence, static_cast<long long>(f.startNs), f.exposureNs, now - base, f.count);
			for (int i = 0; i < f.count; i++)
			{
				const Spot& s = f.spots[i];
				std::fprintf(file, " %.2f %.2f %d %d %d %d 0", s.x, s.y, s.area, s.peak, s.background, s.flags);
			}
			std::fputc('\n', file);
		}

		void result(const Alignment& a, double now)
		{
			const Relation& r = a.headsetFromLighthouse;
			if (file)
				std::fprintf(file, "A %.4f %u %d %.9f %.9f %.9f %.9f %.6f %.6f %.6f %.6f %.4f\n", now - base, a.epoch, a.immediate, r.rotation.w, r.rotation.x, r.rotation.y,
					r.rotation.z, r.translation.x, r.translation.y, r.translation.z, a.scale, a.sigmaHand);
		}

		void again(double now)
		{
			if (file)
				std::fprintf(file, "R %.4f\n", now - base);
		}

		void flush()
		{
			if (!file)
				return;
			std::fflush(file);
			if (_ftelli64(file) > 1000000000)
				close();
		}

	private:
		void turn(const vr::HmdQuaternion_t& q) { std::fprintf(file, " %.10f %.10f %.10f %.10f", q.w, q.x, q.y, q.z); }
		void place(const vr::HmdVector3d_t& v) { std::fprintf(file, " %.6f %.6f %.6f", v.v[0], v.v[1], v.v[2]); }

		std::FILE* file = nullptr;
		double base = 0.0;
		double lastTime = 0.0;
		int64_t clockNs = 0;
		std::vector<Station> given, placed;
		Vector sights[maxStations + 1];
	};
}
