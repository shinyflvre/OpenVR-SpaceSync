// SPDX-License-Identifier: AGPL-3.0-only
// Added by Shinyflvres, 2027-01-01. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#include "WorldSolver.h"

#include <algorithm>
#include <cmath>

namespace camera
{
	namespace
	{
		// A solver finds its way from up to 4 degrees off, so no lean is further than 2 from a start.
		constexpr double leanStep = 3.5 * degrees, sameLean = 1.0 * degrees, nearLean = 2.0 * degrees;
		constexpr double searchBeat = 0.1;
		constexpr double settleTime = 60.0, blindTime = 15.0;
		// Measured: a wrong lean never had this many sightings and this much lead over the others.
		constexpr int sureSightings = 65, fewSightings = 40, fewStations = 3;
		constexpr double sureLead = 1.3, overturn = 1.5, sureHand = 0.05, fewHand = 0.04;

		Quaternion times(const Quaternion& a, const Quaternion& b)
		{
			return { a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z, a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
				a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w };
		}

		Quaternion back(const Quaternion& q) { return { q.w, -q.x, -q.y, -q.z }; }

		Vector turned(const Quaternion& q, const Vector& v)
		{
			const Vector a = { 2 * (q.y * v.z - q.z * v.y), 2 * (q.z * v.x - q.x * v.z), 2 * (q.x * v.y - q.y * v.x) };
			return { v.x + q.w * a.x + q.y * a.z - q.z * a.y, v.y + q.w * a.y + q.z * a.x - q.x * a.z, v.z + q.w * a.z + q.x * a.y - q.y * a.x };
		}

		Relation turned(const Quaternion& q, const Relation& r) { return { times(q, r.rotation), turned(q, r.translation) }; }

		Quaternion leaning(double x, double z)
		{
			const double all = std::hypot(x, z), f = all > 1e-12 ? std::sin(all / 2) / all : 0.5;
			return { std::cos(all / 2), x * f, 0, z * f };
		}

		// The shortest turn that puts this direction upright.
		Quaternion upright(const Vector& up)
		{
			Quaternion q = { 1.0 + up.y, -up.z, 0, up.x };
			const double n = std::sqrt(q.w * q.w + q.x * q.x + q.z * q.z);
			if (n < 1e-6)
				return {};
			return { q.w / n, q.x / n, 0, q.z / n };
		}

		double leanOf(const Quaternion& q) { return 2.0 * std::acos(std::clamp(std::fabs(q.w), 0.0, 1.0)); }

		const Vector vertical = { 0, 1, 0 };

		double between(const Vector& a, const Vector& b) { return std::acos(std::clamp(a.x * b.x + a.y * b.y + a.z * b.z, -1.0, 1.0)); }
	}

	WorldSolver::WorldSolver()
	{
		worlds.push_back(made({}));
	}

	WorldSolver::World WorldSolver::made(const Quaternion& level) const
	{
		World w;
		w.level = level;
		w.flat = leanOf(level) < 1e-9;
		w.solver = std::make_unique<Solver>();
		if (haveProfile)
			w.solver->useProfile(profile);
		if (haveLearned)
			w.solver->useLearned(constants);
		if (!lensList.empty())
			w.solver->lenses(lensList.data(), static_cast<int>(lensList.size()));
		if (!stationList.empty())
			w.solver->stations(stationList.data(), static_cast<int>(stationList.size()));
		if (haveClock)
			w.solver->clock(lastClock);
		return w;
	}

	// Every lean the profile allows, next to the one in use.
	void WorldSolver::search()
	{
		wanted = false;
		if (profile.widestLean <= 0.0)
			return;
		searching = true;
		blindSince = -1;
		World kept = std::move(worlds[leader]);
		kept.most = std::min(kept.most, sureSightings);
		kept.next = 0;
		leader = 0;
		worlds.clear();
		worlds.push_back(std::move(kept));
		Learned now;
		if (worlds[0].solver->learned(now))
		{
			constants = now;
			haveLearned = true;
		}
		const int reach = static_cast<int>(profile.widestLean / leanStep) + 2;
		for (int i = -reach; i <= reach; i++)
			for (int j = -reach; j <= reach; j++)
			{
				const double x = leanStep * (i + 0.5 * j), z = leanStep * 0.8660254 * j;
				if (std::hypot(x, z) > profile.widestLean + 1e-6)
					continue;
				const Quaternion level = leaning(x, z);
				if (leanOf(times(level, back(worlds[0].level))) < sameLean)
					continue;
				worlds.push_back(made(level));
				worlds.back().next = searchBeat * static_cast<double>(worlds.size()) / 40.0;
			}
	}

	void WorldSolver::lenses(const Lens* list, int count)
	{
		lensList.assign(list, list + count);
		for (World& w : worlds)
			w.solver->lenses(list, count);
	}

	void WorldSolver::stations(const Station* list, int count)
	{
		stationList.assign(list, list + count);
		for (World& w : worlds)
			w.solver->stations(list, count);
	}

	void WorldSolver::clock(const Clock& value)
	{
		lastClock = value;
		haveClock = true;
		for (World& w : worlds)
			w.solver->clock(value);
	}

	void WorldSolver::head(const HeadSample& sample)
	{
		for (World& w : worlds)
		{
			if (w.flat)
			{
				w.solver->head(sample);
				continue;
			}
			HeadSample s = sample;
			s.rotation = times(w.level, sample.rotation);
			s.position = turned(w.level, sample.position);
			w.solver->head(s);
		}
	}

	void WorldSolver::headJump(uint32_t epoch, const Relation* newFromOld, double sigmaYaw, double sigmaPlace)
	{
		for (World& w : worlds)
		{
			if (!newFromOld || w.flat)
			{
				w.solver->headJump(epoch, newFromOld, sigmaYaw, sigmaPlace);
				continue;
			}
			// A turned world leans towards another side.
			const Quaternion old = w.level;
			w.level = upright(turned(newFromOld->rotation, turned(back(old), vertical)));
			const Relation jump = { times(w.level, times(newFromOld->rotation, back(old))), turned(w.level, newFromOld->translation) };
			w.solver->headJump(epoch, &jump, sigmaYaw, sigmaPlace);
		}
		if (!newFromOld)
		{
			for (World& w : worlds)
				w.placed = false;
			wanted = true;
			sure = false;
			return;
		}
		for (World& w : worlds)
		{
			Relation& r = w.last.headsetFromLighthouse;
			const Vector place = turned(newFromOld->rotation, r.translation);
			r = { times(newFromOld->rotation, r.rotation), { place.x + newFromOld->translation.x, place.y + newFromOld->translation.y, place.z + newFromOld->translation.z } };
			w.last.epoch = epoch;
		}
		known = turned(newFromOld->rotation, known);
	}

	void WorldSolver::device(const DeviceSample& sample)
	{
		for (World& w : worlds)
			w.solver->device(sample);
	}

	void WorldSolver::frame(const Frame& value)
	{
		for (World& w : worlds)
			w.solver->frame(value);
	}

	void WorldSolver::useProfile(const HeadsetProfile& value)
	{
		profile = value;
		haveProfile = true;
		haveLearned = haveKnown = sure = false;
		if (profile.widestLean <= 0.0 && (worlds.size() > 1 || !worlds[0].flat))
		{
			worlds.clear();
			leader = 0;
			searching = false;
			worlds.push_back(made({}));
			return;
		}
		for (World& w : worlds)
			w.solver->useProfile(value);
		wanted = profile.widestLean > 0.0;
	}

	void WorldSolver::useLearned(const Learned& value)
	{
		constants = value;
		haveLearned = true;
		for (World& w : worlds)
			w.solver->useLearned(value);
	}

	bool WorldSolver::learned(Learned& out) const { return worlds[leader].solver->learned(out); }
	int WorldSolver::shifts(StationShift* list, int count) const { return worlds[leader].solver->shifts(list, count); }

	void WorldSolver::seed(const Alignment& saved)
	{
		if (profile.widestLean <= 0.0)
		{
			worlds[0].solver->seed(saved);
			return;
		}
		// The saved alignment knows its own lean.
		const Quaternion level = upright(turned(saved.headsetFromLighthouse.rotation, vertical));
		if (leanOf(level) > profile.widestLean + leanStep)
			return;
		if (leanOf(times(level, back(worlds[leader].level))) > sameLean)
		{
			worlds.push_back(made(level));
			leader = worlds.size() - 1;
		}
		Alignment a = saved;
		a.headsetFromLighthouse = turned(worlds[leader].level, saved.headsetFromLighthouse);
		worlds[leader].solver->seed(a);
		known = turned(saved.headsetFromLighthouse.rotation, vertical);
		haveKnown = wanted = true;
		sure = false;
	}

	bool WorldSolver::aligned(const World& w) const
	{
		const State s = w.solver->status().state;
		return w.placed && (s == State::Aligned || s == State::Holding);
	}

	// Picks the lean that explains the most sightings. True when the alignment in use changed by that.
	bool WorldSolver::follow(double now)
	{
		auto up = [](const World& w) { return turned(w.last.headsetFromLighthouse.rotation, vertical); };
		for (World& w : worlds)
		{
			w.seen = aligned(w) ? w.solver->status().sightings : 0;
			w.most = std::max(w.most, w.seen);
		}

		const World& lead = worlds[leader];
		const bool good = lead.seen > 0;
		size_t best = leader;
		for (size_t i = 0; i < worlds.size(); i++)
		{
			const World& w = worlds[i];
			if (i == leader || !w.seen || w.seen <= (best == leader ? 0 : worlds[best].seen))
				continue;
			const bool same = lead.placed && between(up(w), up(lead)) < nearLean;
			const int ahead = lead.seen + 3 + lead.seen / 7;
			const bool straighter = same && good && w.seen >= 60 && w.seen >= 0.6 * lead.seen
				&& w.solver->status().tiltDegrees + 1.0 < lead.solver->status().tiltDegrees;
			const bool better = !lead.placed || (same ? w.seen > ahead : sure ? w.seen > overturn * lead.most : good ? w.seen > ahead : w.seen >= lead.most);
			if (better || straighter)
				best = i;
		}

		bool changed = false;
		if (best != leader)
		{
			const bool same = worlds[leader].placed && between(up(worlds[best]), up(worlds[leader])) < nearLean;
			leader = best;
			changed = true;
			sure = sure && same;
			worlds[leader].last.immediate = !same;
		}

		if (!sure && worlds[leader].seen)
		{
			int rival = 0;
			for (const World& w : worlds)
				if (w.seen && between(up(w), up(worlds[leader])) > nearLean)
					rival = std::max(rival, w.seen);
			const int seen = worlds[leader].seen;
			const bool again = haveKnown && between(up(worlds[leader]), known) < nearLean && seen >= rival;
			const Status s = worlds[leader].solver->status();
			const bool enough = seen >= sureSightings ? s.sigmaHand < sureHand : seen >= fewSightings && s.stationsConfirmed >= fewStations && s.sigmaHand < fewHand;
			if (again || (enough && seen >= sureLead * rival))
			{
				sure = changed = haveKnown = true;
				sureSince = now;
				worlds[leader].last.immediate = true;
				// A solver that starts with the lean found does not have to pull against its own expectation.
				if (s.tiltDegrees > 1.0)
				{
					Learned l;
					const bool fresh = worlds[leader].solver->learned(l);
					World straight = made(upright(up(worlds[leader])));
					if (fresh)
						straight.solver->useLearned(l);
					straight.next = now;
					worlds.push_back(std::move(straight));
				}
			}
		}
		if (sure && worlds[leader].placed)
			known = up(worlds[leader]);

		if (sure && good && now - sureSince > settleTime)
		{
			World kept = std::move(worlds[leader]);
			worlds.clear();
			worlds.push_back(std::move(kept));
			leader = 0;
			searching = false;
		}
		return changed;
	}

	bool WorldSolver::step(double now, Alignment& out)
	{
		if (profile.widestLean <= 0.0)
			return worlds[0].solver->step(now, out);
		if (wanted)
		{
			search();
			for (World& w : worlds)
				w.next += now;
		}

		bool fresh = false;
		for (size_t i = 0; i < worlds.size(); i++)
		{
			World& w = worlds[i];
			if (i != leader && now < w.next)
				continue;
			w.next = std::max(w.next + searchBeat, now);
			Alignment a;
			if (!w.solver->step(now, a))
				continue;
			a.headsetFromLighthouse = turned(back(w.level), a.headsetFromLighthouse);
			w.last = a;
			w.placed = true;
			fresh = fresh || i == leader;
		}

		if (searching)
			fresh = follow(now) || fresh;
		else if (aligned(worlds[leader]))
			blindSince = -1;
		else if (blindSince < 0)
			blindSince = now;
		else if (now - blindSince > blindTime)
			wanted = true;

		if (fresh)
		{
			out = worlds[leader].last;
			out.level = sure;
			worlds[leader].last.immediate = false;
		}
		return fresh;
	}

	bool WorldSolver::busy() const { return worlds[leader].solver->busy(); }

	Status WorldSolver::status() const
	{
		if (worlds.size() == 1 || aligned(worlds[leader]))
		{
			Status s = worlds[leader].solver->status();
			if (profile.widestLean > 0.0 && !sure && s.state != State::Searching)
				s.state = State::Checking;
			return s;
		}
		Status best = worlds[leader].solver->status();
		for (const World& w : worlds)
		{
			const Status s = w.solver->status();
			if (s.state == State::Checking && (best.state != State::Checking || s.sightings > best.sightings))
				best = s;
		}
		return best;
	}

	void WorldSolver::reset()
	{
		for (World& w : worlds)
		{
			w.solver->reset();
			w.placed = false;
		}
		sure = false;
		wanted = profile.widestLean > 0.0;
	}

	double WorldSolver::leanDegrees() const { return between(turned(worlds[leader].last.headsetFromLighthouse.rotation, vertical), vertical) / degrees; }
}
