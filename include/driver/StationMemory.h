// SPDX-License-Identifier: AGPL-3.0-only
// Added by Shinyflvres, 2026-12-31. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#pragma once

#include "CameraAlignment.h"
#include "UniverseLock.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iomanip>
#include <istream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace camera
{
	inline uint64_t StationId(const std::string& serial)
	{
		uint64_t id = 14695981039346656037ull;
		for (unsigned char c : serial)
			id = (id ^ c) * 1099511628211ull;
		return id;
	}

	class StationMemory
	{
	public:
		using Layout = std::map<uint64_t, universe::Frame>;

		struct Placed
		{
			Layout places;
			universe::Frame into;
			double furthest = 0.0;
			int moved = 0;
			std::set<uint64_t> agreed;
		};

		static constexpr double settleSeconds = 20.0;
		static constexpr double mostCount = 25.0;
		static constexpr double movedMetres = 0.12;
		static constexpr double movedDegrees = 2.5;
		static constexpr double doubtSeconds = 5.0;

		bool empty() const { return known.empty(); }
		uint64_t frame() const { return known.empty() ? 0 : name; }

		double count(uint64_t id) const
		{
			auto it = known.find(id);
			return it == known.end() ? 0.0 : it->second.count;
		}

		// the channel the cameras have confirmed for this station, 0 if none yet
		int channel(uint64_t id) const
		{
			auto it = known.find(id);
			return it == known.end() ? 0 : it->second.channel;
		}

		bool confirm(uint64_t id, int channel)
		{
			auto it = known.find(id);
			if (it == known.end() || channel < 1 || channel > maxStations || it->second.channel == channel)
				return false;
			it->second.channel = channel;
			return true;
		}

		double leastCount() const
		{
			double least = known.empty() ? 0.0 : mostCount;
			for (const auto& [id, k] : known)
				least = (std::min)(least, k.count);
			return least;
		}

		static Layout layoutOf(const std::vector<Station>& raw)
		{
			Layout out;
			for (const Station& s : raw)
			{
				const Quaternion& q = s.pose.rotation;
				const double size = std::fabs(q.w) + std::fabs(q.x) + std::fabs(q.y) + std::fabs(q.z);
				const Placement p = PlacementOf(s.pose, 1.0);
				if (size > 0.5 && std::isfinite(size) && std::isfinite(vecNorm(p.translation)))
					out[s.id] = { quaternionNormalize(p.rotation), p.translation };
			}
			return out;
		}

		bool place(const std::vector<Station>& raw, const Layout& held, double now, Placed& out)
		{
			const Layout seen = layoutOf(raw);
			Layout target = layout();
			for (const auto& [id, f] : held)
				if (known.count(id))
					target[id] = f;
			out = {};
			out.places = held;
			if (!align(seen, target, { 0, 1, 0 }, out.into))
				return false;

			auto strange = [&](uint64_t id, const Layout& where)
			{
				auto it = where.find(id);
				return it != where.end() && apart(universe::FrameMul(out.into, seen.at(id)), it->second, movedMetres, movedDegrees);
			};
			Layout trusted = target;
			for (const auto& [id, f] : seen)
				if (strange(id, target))
					trusted.erase(id);
			if (trusted.size() < target.size())
			{
				universe::Frame again;
				if (align(seen, trusted, { 0, 1, 0 }, again))
					out.into = again;
			}

			for (const auto& [id, f] : seen)
			{
				const universe::Frame arrived = universe::FrameMul(out.into, f);
				auto it = target.find(id);
				if (it == target.end())
				{
					out.places[id] = arrived;
					continue;
				}
				out.furthest = (std::max)(out.furthest, vecNorm(vecSub(arrived.t, it->second.t)));
				if (!strange(id, target))
				{
					out.places[id] = it->second;
					out.agreed.insert(id);
					doubts.erase(id);
					continue;
				}
				auto k = known.find(id);
				if (k != known.end() && !apart(arrived, k->second.pose, movedMetres, movedDegrees))
				{
					out.places[id] = k->second.pose;
					doubts.erase(id);
					continue;
				}
				auto d = doubts.find(id);
				if (d == doubts.end() || apart(arrived, d->second.pose, 0.15, 3.0))
				{
					doubts[id] = { arrived, now };
					d = doubts.find(id);
				}
				const bool sure = now - d->second.since >= doubtSeconds;
				out.moved += sure;
				out.places[id] = sure ? arrived : it->second;
			}
			return true;
		}

		std::vector<Station> stations(const std::vector<Station>& raw, const Layout& places) const
		{
			std::vector<Station> out;
			for (const Station& s : raw)
			{
				auto it = places.find(s.id);
				if (it == places.end())
					continue;
				Station t = s;
				t.pose = RelationOf(it->second.q, it->second.t);
				auto k = known.find(s.id);
				if (k != known.end() && !apart(k->second.pose, it->second, movedMetres, movedDegrees))
					t.sigma = std::clamp(0.045 / std::sqrt(k->second.count), 0.015, 0.04);
				out.push_back(t);
			}
			return out;
		}

		Layout layout() const
		{
			Layout out;
			for (const auto& [id, k] : known)
				out[id] = k.pose;
			return out;
		}

		bool observe(const std::vector<Station>& raw, double now)
		{
			const Layout seen = layoutOf(raw);
			if (!same(seen, watched))
			{
				watched = seen;
				since = now;
				counted = false;
				return false;
			}
			if (counted || now - since < settleSeconds)
				return false;
			counted = true;
			return learn(seen);
		}

		bool learn(const Layout& seen)
		{
			if (seen.size() < 2 || alike(seen))
				return false;
			last = seen;

			size_t common = 0;
			for (const auto& [id, f] : seen)
				common += known.count(id);
			if (common == 0)
			{
				known.clear();
				for (const auto& [id, f] : seen)
					known[id].pose = f;
				up = { 0, 1, 0 };
				upCount = 1.0;
				name = StationId("frame") ^ 1;
				for (const auto& [id, f] : seen)
					name = (name ^ id ^ static_cast<uint64_t>(std::llround(1e6 * (f.t.v[0] + 3.0 * f.t.v[1] + 7.0 * f.t.v[2] + 11.0 * f.q.x + 13.0 * f.q.y)))) * 1099511628211ull;
				return true;
			}

			universe::Frame into;
			if (!align(seen, layout(), up, into))
				return false;

			for (const auto& [id, f] : seen)
			{
				const universe::Frame arrived = universe::FrameMul(into, f);
				auto it = known.find(id);
				if (it == known.end())
				{
					known[id].pose = arrived;
					continue;
				}
				Known& k = it->second;
				k.recent[k.recentCount++ % k.recent.size()] = arrived;
				const bool strange = apart(arrived, k.pose, 0.35, 6.0);
				if (moved(k) || strange)
					continue;
				k.pose = universe::FrameBlend(k.pose, arrived, 1.0 / (k.count + 1.0));
				k.count = (std::min)(k.count + 1.0, mostCount);
			}

			const vr::HmdVector3d_t lean = quaternionRotateVector(into.q, vr::HmdVector3d_t{ 0, 1, 0 });
			up = vecAdd(vecScale(up, upCount / (upCount + 1.0)), vecScale(lean, 1.0 / (upCount + 1.0)));
			upCount = (std::min)(upCount + 1.0, mostCount);
			level();
			return true;
		}

		int learnFrom(std::istream& log, double timeOfDay = -1.0)
		{
			int learned = 0;
			Layout now;
			double lastTime = -1.0;
			std::string line;
			while (std::getline(log, line))
			{
				int h = 0, m = 0;
				double s = 0.0;
				if (line.size() > 21 && line.compare(12, 9, " SESSION ") == 0)
				{
					if (std::sscanf(line.c_str(), "%d:%d:%lf", &h, &m, &s) == 3 && lastTime >= 0.0 && std::fmod(h * 3600.0 + m * 60.0 + s - lastTime + 86400.0, 86400.0) >= settleSeconds && learn(now))
						learned++;
					now.clear();
					lastTime = -1.0;
					continue;
				}
				if (line.size() < 60 || line.compare(12, 6, " BASE ") != 0)
					continue;
				char serial[64] = "";
				const char* pos = std::strstr(line.c_str(), " pos ");
				universe::Frame f;
				if (!pos || std::sscanf(line.c_str(), "%d:%d:%lf BASE id %*d serial %63s", &h, &m, &s, serial) != 4
					|| std::sscanf(pos, " pos %lf %lf %lf rot %lf %lf %lf %lf", &f.t.v[0], &f.t.v[1], &f.t.v[2], &f.q.w, &f.q.x, &f.q.y, &f.q.z) != 7)
					continue;
				const double time = h * 3600.0 + m * 60.0 + s;
				double stayed = time - lastTime;
				if (stayed < 0.0)
					stayed += 86400.0;
				const uint64_t id = StationId(serial);
				const bool first = line.find(" first pose ") != std::string::npos;
				if (lastTime >= 0.0 && stayed >= settleSeconds && learn(now))
					learned++;
				if (first && now.count(id))
					now.clear();
				lastTime = time;
				if (std::fabs(f.q.w) + std::fabs(f.q.x) + std::fabs(f.q.y) + std::fabs(f.q.z) < 0.5)
					continue;
				f.q = quaternionNormalize(f.q);
				now[id] = f;
			}
			double since = timeOfDay - lastTime;
			if (since < 0.0)
				since += 86400.0;
			if (lastTime >= 0.0 && (timeOfDay < 0.0 || since >= settleSeconds) && learn(now))
				learned++;
			return learned;
		}

		std::string text() const
		{
			std::ostringstream out;
			out << "SpaceSyncStations 1\n" << std::setprecision(17) << name << ' ' << known.size() << ' ' << last.size() << ' ' << upCount << ' ' << up.v[0] << ' ' << up.v[1] << ' ' << up.v[2] << '\n';
			for (const auto& [id, k] : known)
			{
				out << id << ' ' << k.count << ' ' << k.recentCount;
				write(out, k.pose);
				for (const universe::Frame& f : k.recent)
					write(out, f);
				out << '\n';
			}
			for (const auto& [id, f] : last)
			{
				out << id;
				write(out, f);
				out << '\n';
			}
			out << "channels";
			for (const auto& [id, k] : known)
				if (k.channel)
					out << ' ' << id << ' ' << k.channel;
			out << '\n';
			return out.str();
		}

		bool read(const std::string& content)
		{
			std::istringstream in(content);
			std::string title;
			int version = 0;
			size_t count = 0, seen = 0;
			StationMemory fresh;
			in >> title >> version >> fresh.name >> count >> seen >> fresh.upCount >> fresh.up.v[0] >> fresh.up.v[1] >> fresh.up.v[2];
			if (!in || title != "SpaceSyncStations" || version != 1 || count > 64 || seen > 64 || !(fresh.upCount >= 1.0) || !(vecNorm(fresh.up) > 0.5))
				return false;
			for (size_t i = 0; i < count; i++)
			{
				uint64_t id = 0;
				Known k;
				in >> id >> k.count >> k.recentCount;
				bool good = take(in, k.pose);
				for (universe::Frame& f : k.recent)
					good = take(in, f) && good;
				if (!good || !(k.count >= 1.0) || k.count > mostCount)
					return false;
				fresh.known[id] = k;
			}
			for (size_t i = 0; i < seen; i++)
			{
				uint64_t id = 0;
				universe::Frame f;
				in >> id;
				if (!take(in, f))
					return false;
				fresh.last[id] = f;
			}
			uint64_t id = 0;
			int channel = 0;
			if (in >> title && title == "channels")
				while (in >> id >> channel)
					fresh.confirm(id, channel);
			*this = fresh;
			return true;
		}

	private:
		struct Known
		{
			universe::Frame pose;
			double count = 1.0;
			uint32_t recentCount = 0;
			int channel = 0;
			std::array<universe::Frame, 3> recent;
		};

		struct Doubt
		{
			universe::Frame pose;
			double since = 0.0;
		};

		std::map<uint64_t, Known> known;
		std::map<uint64_t, Doubt> doubts;
		Layout last, watched;
		vr::HmdVector3d_t up = { 0, 1, 0 };
		double upCount = 1.0;
		double since = -1.0e9;
		bool counted = false;
		uint64_t name = 0;

		static void write(std::ostream& out, const universe::Frame& f)
		{
			out << ' ' << f.q.w << ' ' << f.q.x << ' ' << f.q.y << ' ' << f.q.z << ' ' << f.t.v[0] << ' ' << f.t.v[1] << ' ' << f.t.v[2];
		}

		static bool take(std::istream& in, universe::Frame& f)
		{
			in >> f.q.w >> f.q.x >> f.q.y >> f.q.z >> f.t.v[0] >> f.t.v[1] >> f.t.v[2];
			const double size = std::fabs(f.q.w) + std::fabs(f.q.x) + std::fabs(f.q.y) + std::fabs(f.q.z);
			if (!in || !std::isfinite(size) || size < 0.5 || !std::isfinite(vecNorm(f.t)) || vecNorm(f.t) > 1000.0)
				return false;
			f.q = quaternionNormalize(f.q);
			return true;
		}

		static bool apart(const universe::Frame& a, const universe::Frame& b, double metres, double degrees)
		{
			return vecNorm(vecSub(a.t, b.t)) > metres || universe::FrameAngle(a, b) > degrees * POSE_PI / 180.0;
		}

		static bool same(const Layout& a, const Layout& b)
		{
			if (a.size() != b.size())
				return false;
			for (const auto& [id, f] : a)
			{
				auto it = b.find(id);
				if (it == b.end() || apart(f, it->second, 0.0005, 0.02))
					return false;
			}
			return true;
		}

		bool alike(const Layout& seen) const
		{
			if (seen.size() != last.size())
				return false;
			for (const auto& [id, f] : seen)
				if (!last.count(id))
					return false;
			const uint64_t first = seen.begin()->first;
			const universe::Frame change = universe::FrameMul(last.at(first), universe::FrameInv(seen.at(first)));
			for (const auto& [id, f] : seen)
				if (apart(universe::FrameMul(change, f), last.at(id), 0.002, 0.03))
					return false;
			return true;
		}

		bool moved(Known& k)
		{
			const size_t have = (std::min)(static_cast<size_t>(k.recentCount), k.recent.size());
			if (have >= 2)
			{
				const universe::Frame& a = k.recent[(k.recentCount - 1) % k.recent.size()];
				const universe::Frame& b = k.recent[(k.recentCount - 2) % k.recent.size()];
				if (apart(a, k.pose, 0.35, 6.0) && apart(b, k.pose, 0.35, 6.0) && !apart(a, b, 0.15, 3.0))
				{
					k.pose = universe::FrameBlend(a, b, 0.5);
					k.count = 2.0;
					return true;
				}
			}
			if (have == k.recent.size() && k.count > 3.0)
			{
				universe::Frame middle = universe::FrameBlend(universe::FrameBlend(k.recent[0], k.recent[1], 0.5), k.recent[2], 1.0 / 3.0);
				const bool close = !apart(k.recent[0], middle, 0.12, 1.8) && !apart(k.recent[1], middle, 0.12, 1.8) && !apart(k.recent[2], middle, 0.12, 1.8);
				if (close && apart(middle, k.pose, 0.15, 2.0))
				{
					k.pose = middle;
					k.count = 3.0;
					return true;
				}
			}
			return false;
		}

		void level()
		{
			const vr::HmdVector3d_t lean = vecScale(up, 1.0 / vecNorm(up));
			const vr::HmdVector3d_t axis = { -lean.v[2], 0.0, lean.v[0] };
			const double size = std::hypot(axis.v[0], axis.v[2]);
			if (size < 1e-9)
				return;
			universe::Frame turn;
			turn.q = quaternionFromRotationVector(vecScale(axis, std::asin((std::min)(1.0, size)) / size));
			vr::HmdVector3d_t middle = { 0, 0, 0 };
			for (const auto& [id, k] : known)
				middle = vecAdd(middle, vecScale(k.pose.t, 1.0 / static_cast<double>(known.size())));
			turn.t = vecSub(middle, quaternionRotateVector(turn.q, middle));
			for (auto& [id, k] : known)
			{
				k.pose = universe::FrameMul(turn, k.pose);
				for (universe::Frame& f : k.recent)
					f = universe::FrameMul(turn, f);
			}
			up = { 0, 1, 0 };
		}

		static bool solveSix(double a[6][7])
		{
			for (int c = 0; c < 6; c++)
			{
				int best = c;
				for (int r = c + 1; r < 6; r++)
					if (std::fabs(a[r][c]) > std::fabs(a[best][c]))
						best = r;
				if (!(std::fabs(a[best][c]) > 1e-9))
					return false;
				for (int k = 0; k < 7; k++)
					std::swap(a[c][k], a[best][k]);
				for (int r = 0; r < 6; r++)
				{
					if (r == c)
						continue;
					const double f = a[r][c] / a[c][c];
					for (int k = c; k < 7; k++)
						a[r][k] -= f * a[c][k];
				}
			}
			for (int c = 0; c < 6; c++)
				a[c][6] /= a[c][c];
			return true;
		}

		static bool align(const Layout& seen, const Layout& targets, const vr::HmdVector3d_t& upright, universe::Frame& into)
		{
			constexpr double place = 0.05, turn = 0.6 * POSE_PI / 180.0, lean = 0.5 * POSE_PI / 180.0;
			auto strain = [&](const universe::Frame& by, uint64_t id, const universe::Frame& f)
			{
				const universe::Frame arrived = universe::FrameMul(by, f);
				const universe::Frame& target = targets.at(id);
				const double p = vecNorm(vecSub(arrived.t, target.t)) / place, r = universe::FrameAngle(arrived, target) / turn;
				return p * p + r * r;
			};
			double least = 1e300;
			for (const auto& [id, f] : seen)
			{
				if (!targets.count(id))
					continue;
				const universe::Frame by = universe::FrameMul(targets.at(id), universe::FrameInv(f));
				double sum = 0.0;
				for (const auto& [other, g] : seen)
					if (targets.count(other))
						sum += std::log(1.0 + strain(by, other, g) / 12.0);
				if (sum < least)
				{
					least = sum;
					into = by;
				}
			}
			if (least > 1e299)
				return false;

			for (int round = 0; round < 15; round++)
			{
				double a[6][7] = {};
				auto add = [&](const double (&j)[6], double error, double weight)
				{
					for (int r = 0; r < 6; r++)
					{
						for (int c = 0; c < 6; c++)
							a[r][c] += weight * j[r] * j[c];
						a[r][6] -= weight * j[r] * error;
					}
				};
				auto turned = [](const vr::HmdVector3d_t& v, int axis, double (&j)[6])
				{
					const double cross[3][3] = { { 0, v.v[2], -v.v[1] }, { -v.v[2], 0, v.v[0] }, { v.v[1], -v.v[0], 0 } };
					for (int c = 0; c < 3; c++)
						j[c] = cross[axis][c];
				};
				for (const auto& [id, f] : seen)
				{
					if (!targets.count(id))
						continue;
					const universe::Frame& target = targets.at(id);
					const vr::HmdVector3d_t arm = quaternionRotateVector(into.q, f.t);
					const vr::HmdVector3d_t miss = vecSub(vecAdd(arm, into.t), target.t);
					const vr::HmdVector3d_t twist = quaternionToRotationVector(quaternionNormalize(into.q * f.q * quaternionConjugate(target.q)));
					const double w = 1.0 / (1.0 + strain(into, id, f) / 12.0);
					for (int i = 0; i < 3; i++)
					{
						double j[6] = {};
						turned(arm, i, j);
						j[3 + i] = 1.0;
						add(j, miss.v[i], w / (place * place));
						double k[6] = {};
						k[i] = 1.0;
						add(k, twist.v[i], w / (turn * turn));
					}
				}
				const vr::HmdVector3d_t high = quaternionRotateVector(into.q, vr::HmdVector3d_t{ 0, 1, 0 });
				for (int i = 0; i < 3; i++)
				{
					double j[6] = {};
					turned(high, i, j);
					add(j, high.v[i] - upright.v[i], 1.0 / (lean * lean));
				}
				if (!solveSix(a))
					return false;
				const vr::HmdVector3d_t w = { a[0][6], a[1][6], a[2][6] };
				into.q = quaternionNormalize(quaternionFromRotationVector(w) * into.q);
				into.t = vecAdd(into.t, vr::HmdVector3d_t{ a[3][6], a[4][6], a[5][6] });
				if (vecNorm(w) < 1e-8)
					break;
			}
			return std::isfinite(vecNorm(into.t)) && std::isfinite(into.q.w);
		}
	};
}
