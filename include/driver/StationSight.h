// SPDX-License-Identifier: AGPL-3.0-only
// Added by Shinyflvres, 2026-12-31. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#pragma once

#include "StationMemory.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace camera
{
	class StationSight
	{
	public:
		using Layout = StationMemory::Layout;
		using Offsets = std::map<uint64_t, Vector>;

		static constexpr double mostSessions = 8.0;
		static constexpr double mostMetres = 0.05;
		static constexpr double sameMetres = 0.03;
		static constexpr double worthMetres = 0.0005;

		double sessions() const { return count; }

		Offsets offsets(uint64_t frame, const Layout& places, const Layout& whole = {}) const
		{
			Offsets out;
			if (!belongs(frame, places))
				return out;
			Layout all = places;
			for (const auto& [id, f] : whole)
				if (stays(id, f))
					all.emplace(id, f);
			Offsets change;
			for (const auto& [id, f] : all)
			{
				const Vector& at = known.at(id).at;
				change[id] = { at.x - f.t.v[0], at.y - f.t.v[1], at.z - f.t.v[2] };
			}
			const bool follow = shapeOnly(all, change);
			for (const auto& [id, f] : places)
			{
				const Vector& was = known.at(id).offset;
				const Vector& v = change.at(id);
				out[id] = follow ? Vector{ was.x + v.x, was.y + v.y, was.z + v.z } : was;
				if (!(size(out[id]) <= mostMetres))
					return {};
			}
			return out;
		}

		bool learn(uint64_t frame, const Layout& places, const Offsets& given, const std::vector<StationShift>& seen)
		{
			if (!frame || places.size() < 3 || seen.size() != places.size())
				return false;
			if (known.size() > places.size() && belongs(frame, places))
				return false;
			if (latest.size() > places.size() && latestFrame == frame && std::all_of(places.begin(), places.end(), [&](const auto& p) { return latest.count(p.first) > 0; }))
				return pending;

			Offsets total;
			for (const StationShift& s : seen)
			{
				if (!places.count(s.id))
					return false;
				auto it = given.find(s.id);
				const Vector g = it == given.end() ? Vector{} : it->second;
				total[s.id] = { g.x + s.shift.x, g.y + s.shift.y, g.z + s.shift.z };
			}
			if (total.size() != places.size() || !shapeOnly(places, total))
				return false;
			for (const auto& [id, v] : total)
				if (!(size(v) <= mostMetres))
					return false;

			const Offsets prior = known.size() == places.size() ? offsets(frame, places) : Offsets{};
			const bool more = !prior.empty();
			const double before = more ? count : 0.0;
			std::map<uint64_t, Place> next;
			double change = 0.0;
			for (const auto& [id, f] : places)
			{
				const Vector old = more ? prior.at(id) : Vector{}, now = total.at(id);
				const double part = 1.0 / (before + 1.0);
				Place p;
				p.offset = { old.x + part * (now.x - old.x), old.y + part * (now.y - old.y), old.z + part * (now.z - old.z) };
				p.at = { f.t.v[0], f.t.v[1], f.t.v[2] };
				auto was = latest.find(id);
				change = (std::max)(change, was == latest.end() ? 1.0 : size({ p.offset.x - was->second.offset.x, p.offset.y - was->second.offset.y, p.offset.z - was->second.offset.z }));
				next[id] = p;
			}
			if (next.size() == latest.size() && latestFrame == frame && change < worthMetres)
				return pending;
			latest = std::move(next);
			latestFrame = frame;
			latestCount = (std::min)(before + 1.0, mostSessions);
			pending = true;
			return true;
		}

		void saved() { pending = false; }

		std::string text() const
		{
			std::ostringstream out;
			out << "SpaceSyncSight 1\n" << std::setprecision(17) << latestFrame << ' ' << latest.size() << ' ' << latestCount << '\n';
			for (const auto& [id, p] : latest)
				out << id << ' ' << p.offset.x << ' ' << p.offset.y << ' ' << p.offset.z << ' ' << p.at.x << ' ' << p.at.y << ' ' << p.at.z << '\n';
			return out.str();
		}

		bool read(const std::string& content)
		{
			std::istringstream in(content);
			std::string title;
			int version = 0;
			size_t stations = 0;
			StationSight fresh;
			in >> title >> version >> fresh.knownFrame >> stations >> fresh.count;
			if (!in || title != "SpaceSyncSight" || version != 1 || stations < 3 || stations > 64 || !(fresh.count >= 1.0) || fresh.count > mostSessions)
				return false;
			for (size_t i = 0; i < stations; i++)
			{
				uint64_t id = 0;
				Place p;
				in >> id >> p.offset.x >> p.offset.y >> p.offset.z >> p.at.x >> p.at.y >> p.at.z;
				if (!in || !(size(p.offset) <= mostMetres) || !(size(p.at) < 1000.0))
					return false;
				fresh.known[id] = p;
			}
			if (fresh.known.size() != stations)
				return false;
			*this = fresh;
			return true;
		}

	private:
		struct Place
		{
			Vector offset, at;
		};

		static double size(const Vector& v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }

		bool belongs(uint64_t frame, const Layout& places) const
		{
			if (known.empty() || frame != knownFrame)
				return false;
			return std::all_of(places.begin(), places.end(), [&](const auto& p) { return stays(p.first, p.second); });
		}

		bool stays(uint64_t id, const universe::Frame& f) const
		{
			auto it = known.find(id);
			return it != known.end() && size({ f.t.v[0] - it->second.at.x, f.t.v[1] - it->second.at.y, f.t.v[2] - it->second.at.z }) < sameMetres;
		}

		static bool shapeOnly(const Layout& places, Offsets& total)
		{
			const double part = 1.0 / static_cast<double>(places.size());
			Vector middle, mean;
			for (const auto& [id, f] : places)
			{
				const Vector& v = total.at(id);
				middle = { middle.x + part * f.t.v[0], middle.y + part * f.t.v[1], middle.z + part * f.t.v[2] };
				mean = { mean.x + part * v.x, mean.y + part * v.y, mean.z + part * v.z };
			}
			double xx = 0, yy = 0, zz = 0, xy = 0, xz = 0, yz = 0;
			Vector spin;
			for (const auto& [id, f] : places)
			{
				const Vector d = { f.t.v[0] - middle.x, f.t.v[1] - middle.y, f.t.v[2] - middle.z };
				const Vector& v = total.at(id);
				const Vector e = { v.x - mean.x, v.y - mean.y, v.z - mean.z };
				xx += d.y * d.y + d.z * d.z;
				yy += d.x * d.x + d.z * d.z;
				zz += d.x * d.x + d.y * d.y;
				xy -= d.x * d.y;
				xz -= d.x * d.z;
				yz -= d.y * d.z;
				spin = { spin.x + d.y * e.z - d.z * e.y, spin.y + d.z * e.x - d.x * e.z, spin.z + d.x * e.y - d.y * e.x };
			}
			const double a = yy * zz - yz * yz, b = xz * yz - xy * zz, c = xy * yz - xz * yy;
			const double det = xx * a + xy * b + xz * c;
			if (!(det > 0.01))
				return false;
			const double d = xx * zz - xz * xz, e = xy * xz - xx * yz, g = xx * yy - xy * xy;
			const Vector turn = { (a * spin.x + b * spin.y + c * spin.z) / det, (b * spin.x + d * spin.y + e * spin.z) / det, (c * spin.x + e * spin.y + g * spin.z) / det };
			for (const auto& [id, f] : places)
			{
				const Vector at = { f.t.v[0] - middle.x, f.t.v[1] - middle.y, f.t.v[2] - middle.z };
				Vector& v = total.at(id);
				v = { v.x - mean.x - (turn.y * at.z - turn.z * at.y), v.y - mean.y - (turn.z * at.x - turn.x * at.z), v.z - mean.z - (turn.x * at.y - turn.y * at.x) };
			}
			return true;
		}

		std::map<uint64_t, Place> known, latest;
		uint64_t knownFrame = 0, latestFrame = 0;
		double count = 0.0, latestCount = 0.0;
		bool pending = false;
	};
}
