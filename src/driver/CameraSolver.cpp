// SPDX-License-Identifier: AGPL-3.0-only
// Added by Shinyflvres, 2026-12-31. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md
// The sweep plane formulas in planeAngles come from QuestLHSync pull request 62, src/driver/sync.cpp. MIT License, Copyright (c) 2026 CreoleVR.

#include "CameraSolver.h"
#include "HeadsetProfile.h"

#include <numeric>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <deque>
#include <limits>
#include <utility>
#include <vector>

#include <emmintrin.h>

namespace camera
{
	namespace
	{
		constexpr double pi = 3.14159265358979323846;
		constexpr double degree = pi / 180.0;
		constexpr double ppm = 1e-6;
		constexpr double ticksPerSecond = 48e6;
		constexpr int channelTicks[maxStations] = { 959000, 957000, 953000, 949000, 947000, 943000, 941000, 939000, 937000, 929000, 919000, 911000, 907000, 901000, 893000, 887000 };

		// All base stations 1.0 light up the whole room 120 times a second, at almost the same moment. The glow of their
		// lasers is visible most of the time in between, so every sight tells the place, but only the big ones the rhythm.
		constexpr int flashTicks = 400000;
		constexpr double flashSeconds = 0.0008, flashRate = 150.0, flashGrowth = 2.0, mostSteady = 0.9, flashWindow = 45.0, sureShape = 60.0;
		constexpr int leastFlashes = 4;
		constexpr double settledFor = 60.0, rivalPause = 15.0, rivalLasts = 60.0;

		constexpr int64_t latestStart = 4000000000000000000;
		constexpr int ringSize = 17, ringMiddle = 8, ringBefore = 32;
		constexpr int maxHeads = 1024, maxWaiting = 512, framesPerStep = 24;
		constexpr int maxSights = 2400, maxSearchSights = 220, maxSightsPerFrame = 8;
		constexpr int maxDevices = 16, maxDeviceSamples = 40;
		constexpr double keepEvidence = -2.0, goodEvidence = 0.3;

		constexpr int rhythmBins = 720, rhythmWindow = 11;
		constexpr double rhythmChance = 2.0 * rhythmWindow / rhythmBins, rhythmShare = 0.9;
		constexpr double widestRate = 60.0;

		constexpr double noiseTime = 0.005;
		constexpr double knownTilt = 0.5 * degree;
		constexpr double restatedPlace = 0.12, restatedTurn = 3.0 * degree;
		constexpr double nodeSpacing = 20.0, windowLength = 600.0;
		constexpr double savedYaw = 1.0 * degree, savedPlace = 0.05, enoughSights = 60.0, keptYaw = 0.4 * degree, keptPlace = 0.03;
		constexpr double driftYaw = 0.22 * degree, driftPlace = 0.008, driftTail = 6.0;

		constexpr double searchWindow = 180.0, watchWindow = 120.0, judgeWindow = 60.0;
		constexpr int pairSamples = 24000, topCandidates = 40, topHypotheses = 6000;
		constexpr long dotTestsPerStep = 1500000;
		constexpr double lockScore = 16.0, lockMargin = 9.0, lockRhythm = 5.0, lockStation = 3.5, lockSigma = 0.10, relockLead = 20.0;
		constexpr double earlySigma = 0.22, earlyScore = 22.0, earlyMargin = 15.0, settledSigma = 0.05, usualDistance = 3.0, earlyPause = 1.0, earlyTime = 20.0;
		constexpr double clearLead = 20.0, leastLead = -10.0, mislabelled = 6.0, unknownStation = 4.0;
		constexpr int lockHits = 8, patientHits = 80, patientSearches = 16;
		constexpr double stationFree = 2.0;
		constexpr double searchPause = 0.4, refreshPause = 5.0, followPause = 1.0, watchPause = 20.0, watchRetry = 1.0, holdAfter = 10.0;
		constexpr double sightingShare = 0.0144, quietLimit = 6.0;
		constexpr double fitGate = 1.5 * degree, looseMost = 3.0 * degree, exactYaw = 0.05 * degree, exactPlace = 0.002;
		constexpr double undoYaw = 1.5 * degree, undoPlace = 0.05, undoTime = 0.5;
		constexpr int maxBreaks = 6;
		constexpr double slipSpan = 10.0, slipGain = 36.0, slipMove = 0.025, slipGate = 6.0 * degree, slipLens = 0.25 * degree;
		constexpr double slipYaw = 2.0 * degree, slipPlace = 0.06;
		constexpr int slipHits = 5, slipStations = 2, slipRounds = 6;
		constexpr double trailWindow = 2.5, trailReach = 2.2 * degree, returnPause = 0.1, rotorsLast = 900.0;
		constexpr double leastVoice = 3.5, sureVoice = 5.0, levelSigma = 0.09, levelMost = 10.0;
		constexpr double returnScore = 18.0, clearScore = 40.0, takeScore = 30.0, returnMargin = 8.0, leastProof = 6.0, returnSigma = 0.25, sureSigma = 0.22, sureScore = 34.0;
		constexpr int leastMarks = 12, mostTrails = 256, voiceBins = 90, yawBins = 120, mostGlows = 300;
		constexpr double firmTime = 30.0, firmScale = 0.003, firmTilt = 0.1 * degree, firmShare = 0.3, unsteadyTime = 1.0;
		constexpr int leastSteady = 3, enoughSteady = 30;
		constexpr double roomReach = 4.05, roomStep = 0.15, handReach = 1.3, bodyReach = 1.1, heldTime = 20.0, storey = 3.7, footReach = 2.2;
		constexpr double mostForecast = 0.1, forecastStep = 0.02, leastForecastStep = 0.005, forecastGain = 6.0, forecastSigma = 2e-4;

		const Vector handLever = { 0.4, -0.35, 0.3 };
		const Vector footLever = { 0.12, -1.6, 0.0 };

		Vector operator+(const Vector& a, const Vector& b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
		Vector operator-(const Vector& a, const Vector& b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
		Vector operator*(const Vector& a, double s) { return { a.x * s, a.y * s, a.z * s }; }
		double dot(const Vector& a, const Vector& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
		Vector cross(const Vector& a, const Vector& b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
		double length(const Vector& a) { return std::sqrt(dot(a, a)); }
		double& axis(Vector& a, int i) { return i == 0 ? a.x : i == 1 ? a.y : a.z; }
		double axis(const Vector& a, int i) { return i == 0 ? a.x : i == 1 ? a.y : a.z; }
		bool finite(const Vector& a) { return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z); }
		bool plausible(const Vector& a) { return finite(a) && std::fabs(a.x) < 1000 && std::fabs(a.y) < 1000 && std::fabs(a.z) < 1000; }

		struct Matrix
		{
			double m[3][3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
			Vector column(int i) const { return { m[0][i], m[1][i], m[2][i] }; }
		};

		Vector operator*(const Matrix& a, const Vector& v)
		{
			return { a.m[0][0] * v.x + a.m[0][1] * v.y + a.m[0][2] * v.z, a.m[1][0] * v.x + a.m[1][1] * v.y + a.m[1][2] * v.z, a.m[2][0] * v.x + a.m[2][1] * v.y + a.m[2][2] * v.z };
		}

		Vector untwist(const Matrix& a, const Vector& v)
		{
			return { a.m[0][0] * v.x + a.m[1][0] * v.y + a.m[2][0] * v.z, a.m[0][1] * v.x + a.m[1][1] * v.y + a.m[2][1] * v.z, a.m[0][2] * v.x + a.m[1][2] * v.y + a.m[2][2] * v.z };
		}

		Matrix operator*(const Matrix& a, const Matrix& b)
		{
			Matrix r;
			for (int i = 0; i < 3; i++)
				for (int j = 0; j < 3; j++)
					r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j];
			return r;
		}

		Matrix transposed(const Matrix& a)
		{
			Matrix r;
			for (int i = 0; i < 3; i++)
				for (int j = 0; j < 3; j++)
					r.m[i][j] = a.m[j][i];
			return r;
		}

		Matrix yawMatrix(double yaw)
		{
			double c = std::cos(yaw), s = std::sin(yaw);
			return { { { c, 0, s }, { 0, 1, 0 }, { -s, 0, c } } };
		}

		Matrix turnBy(const Vector& turn)
		{
			double angle = length(turn);
			double a = angle > 1e-6 ? std::sin(angle) / angle : 1.0 - angle * angle / 6.0;
			double b = angle > 1e-6 ? (1.0 - std::cos(angle)) / (angle * angle) : 0.5;
			const Vector& v = turn;
			return { { { 1 - b * (v.y * v.y + v.z * v.z), b * v.x * v.y - a * v.z, b * v.x * v.z + a * v.y },
				{ b * v.x * v.y + a * v.z, 1 - b * (v.x * v.x + v.z * v.z), b * v.y * v.z - a * v.x },
				{ b * v.x * v.z - a * v.y, b * v.y * v.z + a * v.x, 1 - b * (v.x * v.x + v.y * v.y) } } };
		}

		Matrix matrixOf(const Quaternion& q)
		{
			double w = q.w, x = q.x, y = q.y, z = q.z;
			return { { { 1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w) },
				{ 2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w) },
				{ 2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y) } } };
		}

		Quaternion quaternionOf(const Matrix& r)
		{
			double w = std::sqrt(std::max(0.0, 1 + r.m[0][0] + r.m[1][1] + r.m[2][2])) / 2;
			double x = std::sqrt(std::max(0.0, 1 + r.m[0][0] - r.m[1][1] - r.m[2][2])) / 2;
			double y = std::sqrt(std::max(0.0, 1 - r.m[0][0] + r.m[1][1] - r.m[2][2])) / 2;
			double z = std::sqrt(std::max(0.0, 1 - r.m[0][0] - r.m[1][1] + r.m[2][2])) / 2;
			Quaternion q;
			if (w >= x && w >= y && w >= z)
				q = { w, (r.m[2][1] - r.m[1][2]) / (4 * w), (r.m[0][2] - r.m[2][0]) / (4 * w), (r.m[1][0] - r.m[0][1]) / (4 * w) };
			else if (x >= y && x >= z)
				q = { (r.m[2][1] - r.m[1][2]) / (4 * x), x, (r.m[0][1] + r.m[1][0]) / (4 * x), (r.m[0][2] + r.m[2][0]) / (4 * x) };
			else if (y >= z)
				q = { (r.m[0][2] - r.m[2][0]) / (4 * y), (r.m[0][1] + r.m[1][0]) / (4 * y), y, (r.m[1][2] + r.m[2][1]) / (4 * y) };
			else
				q = { (r.m[1][0] - r.m[0][1]) / (4 * z), (r.m[0][2] + r.m[2][0]) / (4 * z), (r.m[1][2] + r.m[2][1]) / (4 * z), z };
			double n = std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
			return { q.w / n, q.x / n, q.y / n, q.z / n };
		}

		bool normalise(Quaternion& q)
		{
			double n = std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
			if (!(n > 0.5 && n < 2.0))
				return false;
			q = { q.w / n, q.x / n, q.y / n, q.z / n };
			return true;
		}

		Vector turnOf(const Matrix& r)
		{
			Quaternion q = quaternionOf(r);
			double sign = q.w < 0 ? -1.0 : 1.0;
			Vector v = { q.x * sign, q.y * sign, q.z * sign };
			double s = length(v);
			return s < 1e-9 ? v * 2.0 : v * (2.0 * std::atan2(s, q.w * sign) / s);
		}

		Quaternion between(const Quaternion& a, Quaternion b, double f)
		{
			if (a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z < 0)
				b = { -b.w, -b.x, -b.y, -b.z };
			Quaternion q = { a.w + (b.w - a.w) * f, a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f, a.z + (b.z - a.z) * f };
			normalise(q);
			return q;
		}

		double wrap(double angle)
		{
			return angle - 2 * pi * std::floor((angle + pi) / (2 * pi));
		}

		void splitYaw(const Matrix& r, double& yaw, Matrix& tilt)
		{
			Quaternion q = quaternionOf(r);
			yaw = 2 * std::atan2(q.y, q.w);
			tilt = transposed(yawMatrix(yaw)) * r;
		}

		bool factorise(std::vector<double>& a, int n)
		{
			for (int j = 0; j < n; j++)
			{
				double* rowJ = &a[static_cast<size_t>(j) * n];
				double s = rowJ[j];
				for (int k = 0; k < j; k++)
					s -= rowJ[k] * rowJ[k];
				if (!(s > 1e-300) || !std::isfinite(s))
					return false;
				double pivot = std::sqrt(s);
				rowJ[j] = pivot;
				for (int i = j + 1; i < n; i++)
				{
					double* rowI = &a[static_cast<size_t>(i) * n];
					double q = rowI[j];
					for (int k = 0; k < j; k++)
						q -= rowI[k] * rowJ[k];
					rowI[j] = q / pivot;
				}
			}
			return true;
		}

		void solveLower(const std::vector<double>& a, int n, double* b)
		{
			for (int i = 0; i < n; i++)
			{
				const double* row = &a[static_cast<size_t>(i) * n];
				double s = b[i];
				for (int k = 0; k < i; k++)
					s -= row[k] * b[k];
				b[i] = s / row[i];
			}
		}

		void solveUpper(const std::vector<double>& a, int n, double* b)
		{
			for (int i = n - 1; i >= 0; i--)
			{
				const double* row = &a[static_cast<size_t>(i) * n];
				b[i] /= row[i];
				for (int k = 0; k < i; k++)
					b[k] -= row[k] * b[i];
			}
		}

		bool inverse(const Matrix& a, Matrix& out, double& determinant)
		{
			Vector x = a.column(0), y = a.column(1), z = a.column(2);
			Vector rows[3] = { cross(y, z), cross(z, x), cross(x, y) };
			determinant = dot(x, rows[0]);
			if (!(std::fabs(determinant) > 1e-300))
				return false;
			for (int i = 0; i < 3; i++)
				for (int j = 0; j < 3; j++)
					out.m[i][j] = axis(rows[i], j) / determinant;
			return true;
		}

		struct Place
		{
			uint64_t id = 0;
			int channel = 0, found = 0;
			bool flash = false;
			Matrix rotation;
			Vector position;
			double sigma = 0.015, extra = 0;
			bool trial = false, dropped = false, proven = false;
			double lastSight = -1e300, expected = 0;
			int explained = 0, unexplained = 0, doubts = 0;
			bool candidate = false;
			int ticks() const { if (flash) return flashTicks; int c = channel ? channel : found; return c ? channelTicks[c - 1] : 0; }
			bool used() const { return !trial && !dropped; }
		};

		struct Sight
		{
			uint64_t serial = 0;
			double time = 0, headset = 0, base = 0, speed = 0, evidence = 0;
			Matrix rotation;
			Vector position, turnRate, velocity, ray, lens, direction, origin;
			int cell = 0;
			float area = 0, flux = 0;
			bool twin = false;
		};

		struct Node
		{
			double yaw = 0;
			Vector place;
		};

		struct Break
		{
			double time = 0;
			Node offset;
			double sigmaYaw = 0, sigmaPlace = 0;
		};

		struct Estimate
		{
			std::vector<Node> nodes;
			std::vector<Break> breaks;
			double start = 0, spacing = nodeSpacing;
			double tiltX = 0, tiltZ = 0, logScale = 0;
			Vector turn, head;
			double delay = 0;
			std::vector<Vector> shift;
			Vector pivot;

			Matrix tilt() const { return turnBy({ tiltX, 0, tiltZ }); }
			void between(double time, int& j, double& f) const
			{
				int n = static_cast<int>(nodes.size());
				double u = (time - start) / spacing;
				j = 0;
				f = 0;
				if (n == 1 || !(u > 0))
					return;
				if (u >= n - 1)
				{
					j = n - 2;
					f = 1;
					return;
				}
				j = static_cast<int>(u);
				f = u - j;
			}
			Node steady(double time) const
			{
				int j;
				double f;
				between(time, j, f);
				if (f == 0)
					return nodes[j];
				const Node& a = nodes[j];
				const Node& b = nodes[j + 1];
				return { a.yaw + (b.yaw - a.yaw) * f, a.place + (b.place - a.place) * f };
			}
			Node at(double time) const
			{
				Node n = steady(time);
				for (const Break& b : breaks)
				{
					if (time > b.time)
						continue;
					n.yaw += b.offset.yaw;
					n.place = n.place + b.offset.place;
				}
				return n;
			}
			void ray(const Sight& s, Vector& origin, Vector& direction) const
			{
				double late = delay - s.base;
				Matrix r = turnBy(s.turnRate * -late) * s.rotation;
				direction = r * (turnBy(turn) * s.ray);
				origin = s.position - s.velocity * late + r * (s.lens - head);
			}
			Vector inHeadset(const Vector& lighthouse, double time) const
			{
				Node n = at(time);
				return n.place + yawMatrix(n.yaw) * (tilt() * (lighthouse - pivot)) * std::exp(logScale);
			}
			Vector inLighthouse(const Vector& headset, double time) const
			{
				Node n = at(time);
				return untwist(yawMatrix(n.yaw) * tilt(), headset - n.place) * std::exp(-logScale) + pivot;
			}
		};

		struct Anchor
		{
			bool active = false;
			Node node;
			double sigmaYaw = savedYaw, sigmaPlace = savedPlace;
			bool levelOnly = false;
		};

		struct Prior
		{
			Vector turn, turnSigma, head, headSigma;
			double delay = 0, delaySigma = 0.015, logScale = 0, scaleSigma = 0.035;
			double tiltX = 0, tiltZ = 0, tiltSigma = 1.0 * degree;
			double spotNoise = 0, lensNoise = 0;
		};

		struct Term
		{
			const Sight* sight;
			int station;
			double weight;
			double crowd;
		};

		struct Bearing
		{
			int station;
			Vector origin;
			double azimuth, sigma;
		};

		class Adjustment
		{
		public:
			void begin(const Estimate& start, const Prior& prior, const std::vector<Place>& places, const std::vector<double>& shiftSigmas, const Anchor& hold, double clockNoise, int count);
			bool iterate();
			bool good() const { return done && !failed; }
			double sigma(const Vector& lever) const;
			double variance(int parameter) const;
			double strain() const;
			void shiftOf(int station, Matrix& covariance) const;
			int constants() const { return static_cast<int>(estimate.nodes.size()) * 4; }

			Estimate estimate;
			std::vector<Term> terms;
			std::vector<Bearing> bearings;

		private:
			void addPrior(int i, double error, double sigma);

			Prior expected;
			Anchor anchor;
			std::vector<Vector> positions;
			std::vector<double> sigmas, a, b;
			double clockSigma = 0;
			int size = 0, left = 0;
			bool done = true, failed = true;
		};

		void Adjustment::begin(const Estimate& start, const Prior& prior, const std::vector<Place>& places, const std::vector<double>& shiftSigmas, const Anchor& hold, double clockNoise, int count)
		{
			estimate = start;
			expected = prior;
			anchor = hold;
			sigmas = shiftSigmas;
			clockSigma = clockNoise;
			positions.clear();
			for (const Place& p : places)
				positions.push_back(p.position);
			estimate.shift.resize(places.size());
			size = constants() + 10 + 3 * static_cast<int>(places.size()) + 4 * static_cast<int>(estimate.breaks.size());
			left = count;
			done = false;
			failed = false;
			std::array<double, maxCameras * 49> crowd{};
			for (const Term& t : terms)
				crowd[t.sight->cell] += t.weight;
			for (Term& t : terms)
				t.crowd = std::max(1.0, crowd[t.sight->cell]);
		}

		void Adjustment::addPrior(int i, double error, double sigma)
		{
			double w = 1 / (sigma * sigma);
			a[static_cast<size_t>(i) * size + i] += w;
			b[i] -= error * w;
		}

		bool Adjustment::iterate()
		{
			if (done)
				return true;
			Estimate& x = estimate;
			const int nodes = static_cast<int>(x.nodes.size());
			const int stations = static_cast<int>(positions.size()), breaks = static_cast<int>(x.breaks.size());
			const int tilt = 4 * nodes, scale = tilt + 2, turn = scale + 1, head = turn + 3, delay = head + 3, shift = delay + 1, offset = shift + 3 * stations;
			a.assign(static_cast<size_t>(size) * size, 0.0);
			b.assign(size, 0.0);
			addPrior(tilt, x.tiltX - expected.tiltX, expected.tiltSigma);
			addPrior(tilt + 1, x.tiltZ - expected.tiltZ, expected.tiltSigma);
			addPrior(scale, x.logScale - expected.logScale, expected.scaleSigma);
			for (int i = 0; i < 3; i++)
			{
				addPrior(turn + i, axis(x.turn, i) - axis(expected.turn, i), axis(expected.turnSigma, i));
				addPrior(head + i, axis(x.head, i) - axis(expected.head, i), axis(expected.headSigma, i));
			}
			addPrior(delay, x.delay - expected.delay, expected.delaySigma);
			for (int k = 0; k < stations; k++)
				for (int i = 0; i < 3; i++)
					addPrior(shift + 3 * k + i, axis(x.shift[k], i), sigmas[k]);
			for (int j = 0; j < nodes; j++)
			{
				addPrior(4 * j, 0, 10);
				for (int i = 0; i < 3; i++)
					addPrior(4 * j + 1 + i, 0, 100);
			}
			for (int k = 0; k < breaks; k++)
				for (int i = 0; i < 4; i++)
					addPrior(offset + 4 * k + i, i ? axis(x.breaks[k].offset.place, i - 1) : x.breaks[k].offset.yaw, i ? x.breaks[k].sigmaPlace : x.breaks[k].sigmaYaw);
			if (anchor.active)
			{
				const Node first = x.at(x.start);
				for (int i = 0; i < 4; i++)
				{
					if (anchor.levelOnly && i != 2)
						continue;
					double e = i ? axis(first.place, i - 1) - axis(anchor.node.place, i - 1) : wrap(first.yaw - anchor.node.yaw);
					double w = 1 / (i ? anchor.sigmaPlace * anchor.sigmaPlace : anchor.sigmaYaw * anchor.sigmaYaw);
					std::array<int, maxBreaks + 1> row{ i };
					int rows = 1;
					for (int k = 0; k < breaks; k++)
						if (x.start <= x.breaks[k].time)
							row[rows++] = offset + 4 * k + i;
					for (int p = 0; p < rows; p++)
					{
						b[row[p]] -= w * e;
						for (int q = 0; q <= p; q++)
							a[static_cast<size_t>(row[p]) * size + row[q]] += w;
					}
				}
			}
			const double growth = x.spacing / 60;
			for (int j = 0; j + 1 < nodes; j++)
			{
				const Vector step = x.nodes[j + 1].place - x.nodes[j].place;
				const double turned = x.nodes[j + 1].yaw - x.nodes[j].yaw;
				const double give = (driftTail + 4) / (driftTail + (turned * turned / (driftYaw * driftYaw) + dot(step, step) / (driftPlace * driftPlace)) / growth);
				for (int i = 0; i < 4; i++)
				{
					double e = i ? axis(step, i - 1) : turned;
					double w = std::min(1.0, give) / ((i ? driftPlace * driftPlace : driftYaw * driftYaw) * growth);
					int p = 4 * j + i, q = p + 4;
					a[static_cast<size_t>(p) * size + p] += w;
					a[static_cast<size_t>(q) * size + q] += w;
					a[static_cast<size_t>(q) * size + p] -= w;
					b[p] += w * e;
					b[q] -= w * e;
				}
			}
			const double s = std::exp(x.logScale);
			const Matrix tilted = x.tilt(), turned = turnBy(x.turn);
			for (const Term& t : terms)
			{
				const Sight& o = *t.sight;
				int j;
				double f;
				x.between(o.time, j, f);
				Node n = x.at(o.time);
				double late = x.delay - o.base;
				Matrix r = turnBy(o.turnRate * -late) * o.rotation;
				Vector d = r * (turned * o.ray), origin = o.position - o.velocity * late + r * (o.lens - x.head);
				Matrix yaw = yawMatrix(n.yaw);
				Vector local = tilted * (positions[t.station] + x.shift[t.station] - x.pivot), arm = yaw * local * s, q = n.place + arm - origin;
				double distance = length(q);
				if (!(distance > 0.05))
					continue;
				Vector u = q * (1 / distance);
				Vector e1 = cross(d, std::fabs(d.y) < 0.9 ? Vector{ 0, 1, 0 } : Vector{ 1, 0, 0 });
				e1 = e1 * (1 / length(e1));
				Vector e2 = cross(d, e1);
				double r1 = dot(e1, u), r2 = dot(e2, u);
				double noise = expected.spotNoise * expected.spotNoise + o.speed * o.speed * (noiseTime * noiseTime + clockSigma * clockSigma);
				double lens = expected.lensNoise * expected.lensNoise;
				double w = t.weight / (noise + t.crowd * lens) / (1 + (r1 * r1 + r2 * r2) / (noise + lens) / 6);
				Vector g1 = (e1 - u * r1) * (1 / distance), g2 = (e2 - u * r2) * (1 / distance);

				int index[24 + 4 * maxBreaks], count = 0;
				double j1[24 + 4 * maxBreaks], j2[24 + 4 * maxBreaks];
				auto moves = [&](int i, const Vector& dq) { index[count] = i; j1[count] = dot(g1, dq); j2[count++] = dot(g2, dq); };
				auto turns = [&](int i, const Vector& dq, const Vector& dd) { index[count] = i; j1[count] = dot(g1, dq) - dot(e1, dd); j2[count++] = dot(g2, dq) - dot(e2, dd); };
				Vector around = { arm.z, 0, -arm.x };
				for (int h = 0; h < 2; h++)
				{
					double part = h ? f : 1 - f;
					if (part <= 0)
						continue;
					int first = 4 * (j + h);
					moves(first, around * part);
					moves(first + 1, { part, 0, 0 });
					moves(first + 2, { 0, part, 0 });
					moves(first + 3, { 0, 0, part });
				}
				moves(tilt, yaw * cross({ 1, 0, 0 }, local) * s);
				moves(tilt + 1, yaw * cross({ 0, 0, 1 }, local) * s);
				moves(scale, arm);
				for (int i = 0; i < 3; i++)
					turns(turn + i, {}, cross(r.column(i), d));
				for (int i = 0; i < 3; i++)
					moves(head + i, r.column(i));
				turns(delay, o.velocity, cross(o.turnRate, d) * -1.0);
				Matrix place = yaw * tilted;
				for (int i = 0; i < 3; i++)
					moves(shift + 3 * t.station + i, place.column(i) * s);
				for (int k = 0; k < breaks; k++)
				{
					if (o.time > x.breaks[k].time)
						continue;
					const int first = offset + 4 * k;
					moves(first, around);
					moves(first + 1, { 1, 0, 0 });
					moves(first + 2, { 0, 1, 0 });
					moves(first + 3, { 0, 0, 1 });
				}
				for (int p = 0; p < count; p++)
				{
					double w1 = w * j1[p], w2 = w * j2[p];
					double* row = &a[static_cast<size_t>(index[p]) * size];
					b[index[p]] -= w1 * r1 + w2 * r2;
					for (int h = 0; h <= p; h++)
						row[index[h]] += w1 * j1[h] + w2 * j2[h];
				}
			}
			for (const Bearing& m : bearings)
			{
				const Node& n = x.nodes[0];
				const double c = std::cos(n.yaw), t = std::sin(n.yaw);
				const Vector o = m.origin - n.place, p = tilted * (positions[m.station] + x.shift[m.station] - x.pivot) * s;
				const double wx = c * o.x - t * o.z, wz = t * o.x + c * o.z, vx = wx - p.x, vz = wz - p.z, square = std::max(0.1, vx * vx + vz * vz);
				const double j[4] = { (-vz * wz - vx * wx) / square, (-vz * c + vx * t) / square, 0, (vz * t + vx * c) / square };
				const double e = wrap(std::atan2(vx, vz) - m.azimuth), w = 1 / (m.sigma * m.sigma) / (1 + e * e / (m.sigma * m.sigma) / 6);
				for (int i = 0; i < 4; i++)
				{
					b[i] -= w * j[i] * e;
					for (int h = 0; h <= i; h++)
						a[static_cast<size_t>(i) * size + h] += w * j[i] * j[h];
				}
			}
			if (!factorise(a, size))
			{
				done = failed = true;
				return true;
			}
			if (left <= 0)
			{
				done = true;
				return true;
			}
			left--;
			solveLower(a, size, b.data());
			solveUpper(a, size, b.data());
			double largest = 0;
			for (double v : b)
				largest = std::max(largest, std::isfinite(v) ? std::fabs(v) : 1e9);
			if (largest > 50)
			{
				done = failed = true;
				return true;
			}
			for (int j = 0; j < nodes; j++)
			{
				x.nodes[j].yaw += b[4 * j];
				for (int i = 0; i < 3; i++)
					axis(x.nodes[j].place, i) += b[4 * j + 1 + i];
			}
			x.tiltX += b[tilt];
			x.tiltZ += b[tilt + 1];
			x.logScale += b[scale];
			for (int i = 0; i < 3; i++)
			{
				axis(x.turn, i) += b[turn + i];
				axis(x.head, i) += b[head + i];
			}
			x.delay += b[delay];
			for (int k = 0; k < stations; k++)
				for (int i = 0; i < 3; i++)
					axis(x.shift[k], i) += b[shift + 3 * k + i];
			for (int k = 0; k < breaks; k++)
			{
				x.breaks[k].offset.yaw += b[offset + 4 * k];
				for (int i = 0; i < 3; i++)
					axis(x.breaks[k].offset.place, i) += b[offset + 4 * k + 1 + i];
			}
			if (largest < 1e-5)
				left = 0;
			return false;
		}

		double Adjustment::sigma(const Vector& lever) const
		{
			if (!good())
				return 1e9;
			const int last = constants() - 4, tilt = constants(), scale = tilt + 2;
			double sum = 0;
			std::vector<double> g(size);
			for (int i = 0; i < 3; i++)
			{
				std::fill(g.begin(), g.end(), 0.0);
				g[last] = axis(cross({ 0, 1, 0 }, lever), i);
				g[last + 1 + i] = 1;
				g[tilt] = axis(cross({ 1, 0, 0 }, lever), i);
				g[tilt + 1] = axis(cross({ 0, 0, 1 }, lever), i);
				g[scale] = axis(lever, i);
				solveLower(a, size, g.data());
				for (double v : g)
					sum += v * v;
			}
			return std::sqrt(sum);
		}

		double Adjustment::strain() const
		{
			const Estimate& x = estimate;
			auto part = [](double error, double sigma) { return error * error / (sigma * sigma); };
			double sum = part(x.tiltX - expected.tiltX, expected.tiltSigma) + part(x.tiltZ - expected.tiltZ, expected.tiltSigma);
			sum += part(x.logScale - expected.logScale, expected.scaleSigma) + part(x.delay - expected.delay, expected.delaySigma);
			for (int i = 0; i < 3; i++)
				sum += part(axis(x.turn, i) - axis(expected.turn, i), axis(expected.turnSigma, i)) + part(axis(x.head, i) - axis(expected.head, i), axis(expected.headSigma, i));
			for (size_t k = 0; k < x.shift.size(); k++)
				sum += dot(x.shift[k], x.shift[k]) / (sigmas[k] * sigmas[k]);
			for (const Break& k : x.breaks)
				sum += part(k.offset.yaw, k.sigmaYaw) + dot(k.offset.place, k.offset.place) / (k.sigmaPlace * k.sigmaPlace);
			if (anchor.active)
			{
				const Node first = x.at(x.start);
				Vector off = first.place - anchor.node.place;
				sum += part(wrap(first.yaw - anchor.node.yaw), anchor.sigmaYaw) + dot(off, off) / (anchor.sigmaPlace * anchor.sigmaPlace);
			}
			return sum;
		}

		double Adjustment::variance(int parameter) const
		{
			if (!good())
				return 1e18;
			std::vector<double> g(size);
			g[parameter] = 1;
			solveLower(a, size, g.data());
			double sum = 0;
			for (double v : g)
				sum += v * v;
			return sum;
		}

		void Adjustment::shiftOf(int station, Matrix& covariance) const
		{
			std::vector<double> g[3];
			for (int i = 0; i < 3; i++)
			{
				g[i].assign(size, 0.0);
				g[i][constants() + 10 + 3 * static_cast<size_t>(station) + i] = 1;
				solveLower(a, size, g[i].data());
			}
			for (int i = 0; i < 3; i++)
				for (int j = 0; j < 3; j++)
				{
					double sum = 0;
					for (int k = 0; k < size; k++)
						sum += g[i][k] * g[j][k];
					covariance.m[i][j] = sum;
				}
		}

		void planeAngles(const Vector& v, bool flip, double& first, double& second)
		{
			const double slope = 0.57735026918962576;
			double around = std::atan2(-v.z, v.x) + pi / 6;
			double lift = std::asin(std::clamp(slope * v.y / std::max(std::hypot(v.x, v.z), 1e-9), -1.0, 1.0));
			first = flip ? around - lift : around + lift;
			second = (flip ? around + lift : around - lift) + 2 * pi / 3;
		}

		struct Beat
		{
			double time = 0;
			float turn[2][2] = {};
			int source = 0;
			bool twin = false;
		};

		Beat beatOf(double time, const Vector& inStation, int source, bool twin)
		{
			Beat b;
			b.time = time;
			b.source = source;
			b.twin = twin;
			for (int flip = 0; flip < 2; flip++)
			{
				double first, second;
				planeAngles(inStation, flip != 0, first, second);
				b.turn[flip][0] = static_cast<float>(first / (2 * pi));
				b.turn[flip][1] = static_cast<float>(second / (2 * pi));
			}
			return b;
		}

		struct Peak
		{
			int count = 0, bin = 0;
			bool flip = false;
		};

		double phaseOf(double turns, float plane)
		{
			double u = turns - plane + 2.0;
			return u - static_cast<double>(static_cast<int64_t>(u));
		}

		Peak findPeak(const std::vector<Beat>& beats, double turnsPerSecond)
		{
			Peak best;
			int bins[rhythmBins + rhythmWindow];
			for (int flip = 0; flip < 2; flip++)
			{
				std::fill(std::begin(bins), std::end(bins), 0);
				for (const Beat& b : beats)
				{
					if (b.twin)
						continue;
					double turns = b.time * turnsPerSecond;
					for (int plane = 0; plane < 2; plane++)
						bins[std::clamp(static_cast<int>(phaseOf(turns, b.turn[flip][plane]) * rhythmBins), 0, rhythmBins - 1)]++;
				}
				for (int i = 0; i < rhythmWindow; i++)
					bins[rhythmBins + i] = bins[i];
				int sum = 0;
				for (int i = 0; i < rhythmWindow; i++)
					sum += bins[i];
				for (int i = 0; i < rhythmBins; i++)
				{
					if (sum > best.count)
						best = { sum, i, flip != 0 };
					sum += bins[i + rhythmWindow] - bins[i];
				}
			}
			return best;
		}

		bool inPeak(const Beat& b, double turnsPerSecond, const Peak& peak, int margin = 0)
		{
			for (int plane = 0; plane < 2; plane++)
			{
				double u = phaseOf(b.time * turnsPerSecond, b.turn[peak.flip ? 1 : 0][plane]) * rhythmBins - peak.bin;
				if (u < -margin)
					u += rhythmBins;
				if (u > rhythmBins - margin)
					u -= rhythmBins;
				if (u <= rhythmWindow + margin)
					return true;
			}
			return false;
		}

		double turnRate(int ticks, double rate)
		{
			return ticksPerSecond / ticks / (1 + rate * ppm);
		}

		// part of a turn of the flash, 0 to 1
		double flashPhase(double time, double rate)
		{
			const double turns = time * turnRate(flashTicks, rate);
			return turns - std::floor(turns);
		}

		// chance is how often a light without any rhythm would be in the window
		double flashScore(int hits, int count, double chance)
		{
			if (count < leastFlashes)
				return 0;
			if (hits < 0.6 * count)
				return -10;
			chance = std::clamp(chance, 0.01, 0.95);
			double ways = std::lgamma(count + 1.0) - std::lgamma(hits + 1.0) - std::lgamma(count - hits + 1.0);
			return -std::log(count + 1.0) - ways - hits * std::log(chance) - (count - hits) * std::log(1 - chance);
		}

		double rhythmScore(int hits, int count)
		{
			static const double hit = std::log(rhythmChance), other = std::log(1 - rhythmChance), trials = std::log(130.0);
			if (count <= 0)
				return 0;
			hits = std::min(hits, count);
			if (hits < 0.3 * count)
				return -10;
			double ways = std::lgamma(count + 1.0) - std::lgamma(hits + 1.0) - std::lgamma(count - hits + 1.0);
			return -std::log(count + 1.0) - ways - hits * hit - (count - hits) * other - trials;
		}

		double chanceScore(int hits, int count, double trials)
		{
			if (count <= 0 || hits <= count * rhythmChance)
				return 0;
			double q = std::min(static_cast<double>(hits) / count, 1.0 - 1e-9);
			return count * (q * std::log(q / rhythmChance) + (1 - q) * std::log((1 - q) / (1 - rhythmChance))) - std::log(trials);
		}

		enum class Labels { Given, Free };

		struct Rhythm
		{
			double score = 0, rate = 0, step = widestRate, origin = 0;
			std::array<Peak, maxStations> peak{};
			std::array<double, maxStations> station{};
			std::array<int, maxStations> channel{}, hits{}, count{};
			bool possible(int k) const { return station[k] > 0 || (count[k] > 0 && hits[k] > 0.6 * count[k]); }
		};

		struct Candidate
		{
			Estimate estimate;
			double quick = 0, score = -1e300, open = -1e300, bearing = 0, strain = 0;
			Rhythm rhythm;
			std::vector<int> owner;
			std::vector<char> inside;
			int seen = 0, explained = 0;
			double hand = 1e9;
			bool saved = false, current = false;
			Node origin;
		};

		struct Hypothesis
		{
			float quick, yaw;
			Vector place;
		};

		struct Verdict
		{
			int fitting = 0, misfitting = 0;
			std::array<int, maxStations> explained{}, unexplained{};
			std::array<bool, maxStations> misfit{};
			int hits() const { int n = 0; for (int e : explained) n += e; return n; }
			bool lockable() const { return fitting >= 2 && (misfitting == 0 || (fitting >= 3 && misfitting <= fitting - 2)); }
		};

		struct HeadPose
		{
			double time;
			Quaternion rotation;
			Vector position;
			Quaternion sentRotation;
			Vector sentPosition;
		};

		struct Bend
		{
			double speed = 0, both = 0, turn = 0, speedMiss = 0, turnMiss = 0, miss = 0, count = 0;
		};

		struct Undo
		{
			double time = -1e300;
			Relation jump, back;
			std::vector<Break> breaks;
			double loose = 0, sigmaHand = 0, sigmaFoot = 0;
		};

		struct WaitingFrame
		{
			int slot = 0;
			int64_t middleNs = 0;
			double exposure = 0;
			double time = 0;
			std::vector<Spot> spots;
		};

		struct Shot
		{
			double time = 0;
			std::vector<Sight> sights;
		};

		struct LensTable
		{
			bool ready = false;
			int id = -1;
			double width = 0, height = 0;
			Matrix rotation;
			Vector position;
			std::vector<float> angle;
		};

		struct Device
		{
			uint32_t id = 0;
			std::deque<std::pair<double, Vector>> samples;
			Vector rested;
			double moved = -1e300;
		};

		struct DotTable
		{
			alignas(16) float ox[maxSearchSights + 4], oy[maxSearchSights + 4], oz[maxSearchSights + 4];
			alignas(16) float dx[maxSearchSights + 4], dy[maxSearchSights + 4], dz[maxSearchSights + 4];
			int count = 0;
		};

		int supporters(const DotTable& dots, const float station[3], const float front[3])
		{
			const __m128 sx = _mm_set1_ps(station[0]), sy = _mm_set1_ps(station[1]), sz = _mm_set1_ps(station[2]);
			const __m128 fx = _mm_set1_ps(front[0]), fy = _mm_set1_ps(front[1]), fz = _mm_set1_ps(front[2]);
			const __m128 cone = _mm_set1_ps(0.99926f), facing = _mm_set1_ps(0.2f), zero = _mm_setzero_ps();
			__m128i sum = _mm_setzero_si128();
			for (int i = 0; i < dots.count; i += 4)
			{
				__m128 x = _mm_sub_ps(sx, _mm_load_ps(dots.ox + i)), y = _mm_sub_ps(sy, _mm_load_ps(dots.oy + i)), z = _mm_sub_ps(sz, _mm_load_ps(dots.oz + i));
				__m128 along = _mm_add_ps(_mm_add_ps(_mm_mul_ps(x, _mm_load_ps(dots.dx + i)), _mm_mul_ps(y, _mm_load_ps(dots.dy + i))), _mm_mul_ps(z, _mm_load_ps(dots.dz + i)));
				__m128 square = _mm_add_ps(_mm_add_ps(_mm_mul_ps(x, x), _mm_mul_ps(y, y)), _mm_mul_ps(z, z));
				__m128 ahead = _mm_add_ps(_mm_add_ps(_mm_mul_ps(x, fx), _mm_mul_ps(y, fy)), _mm_mul_ps(z, fz));
				__m128 ok = _mm_and_ps(_mm_cmpgt_ps(along, zero), _mm_cmpge_ps(_mm_mul_ps(along, along), _mm_mul_ps(cone, square)));
				ok = _mm_and_ps(ok, _mm_cmpge_ps(ahead, _mm_mul_ps(facing, _mm_sqrt_ps(square))));
				sum = _mm_sub_epi32(sum, _mm_castps_si128(ok));
			}
			alignas(16) int parts[4];
			_mm_store_si128(reinterpret_cast<__m128i*>(parts), sum);
			return parts[0] + parts[1] + parts[2] + parts[3];
		}

		Learned withFloor(Learned l)
		{
			for (int i = 0; i < 3; i++)
			{
				axis(l.turnSigma, i) = std::hypot(axis(l.turnSigma, i), 0.15 * degree);
				axis(l.headSigma, i) = std::hypot(axis(l.headSigma, i), 0.005);
			}
			l.delaySigma = std::hypot(l.delaySigma, 0.002);
			l.scaleSigma = std::hypot(l.scaleSigma, 0.01);
			l.clockRateSigma = std::hypot(l.clockRateSigma, 2 * ppm);
			return l;
		}

		struct Rotor
		{
			uint64_t id = 0;
			int channel = 0, hits = 0;
			bool flip = false;
			double phase = 0, at = 0, rate = 0;
			double turns() const { return turnRate(channelTicks[channel - 1], rate); }
		};

		struct Mark
		{
			Sight sight;
			double start = 0, exposure = 0;
			float size = 0;
		};

		struct Trail
		{
			int slot = 0, missed = 0;
			Vector direction;
			std::deque<Mark> marks;
			std::vector<char> large;
			double share = 0;
			bool pulsing = false;
		};

		struct Glow
		{
			Sight sight;
			uint64_t station;
		};

		double insideExposure(const Rotor& r, double turnsPerSecond, const Mark& m, const double planes[2])
		{
			const double begin = (m.start - r.at) * turnsPerSecond - r.phase;
			double best = -1;
			for (int i = 0; i < 2; i++)
			{
				double w = planes[i] - begin;
				double after = (w - std::floor(w)) / turnsPerSecond;
				best = std::max(best, after < m.exposure ? std::min(after, m.exposure - after) : -std::min(after - m.exposure, 1 / turnsPerSecond - after));
			}
			return best;
		}

		double pulseScore(double margin, double blur, bool large, double share)
		{
			const double p = 0.05 + 0.9 / (1 + std::exp(-margin / (0.6 * blur)));
			return large ? std::log(p / share) : std::log((1 - p) / (1 - share));
		}

		enum class Stage { Idle, Pairs, Evaluate, StationTest, Judge, Hints };
		enum class Work { Idle, Associate, Adjust, Finish };
	}

	struct Solver::Core
	{
		HeadsetProfile profile;
		Learned constants = profile.start;
		Learned settled;
		bool improved = false, forgotten = false;
		double tiltX = 0, tiltZ = 0, tiltSigma = profile.widestTilt, settledTiltX = 0, settledTiltZ = 0;
		bool settledTilt = false;

		std::array<LensTable, maxCameras> lensTables;
		std::array<std::deque<Shot>, maxCameras> rings;
		std::array<int64_t, maxCameras> lastStart{};
		std::array<bool, maxCameras> started{};
		std::vector<Place> places;
		std::deque<HeadPose> heads;
		double forecast = profile.start.forecast, forecastSeen = -1e300;
		Bend bend;
		std::deque<WaitingFrame> waiting;
		std::deque<Sight> sights;
		std::vector<Device> devices;
		Clock clock;
		bool clockReady = false;
		int64_t referenceNs = 0;
		bool referenceReady = false;
		uint64_t nextSerial = 1;
		uint32_t epoch = 0;
		bool epochReady = false;

		double now = 0;
		bool nowReady = false;
		double nextSearch = 0, nextRefresh = 0, nextWatch = 0, settlingUntil = -1e300;
		int strong = 0, weak = 0;
		double crowd = 0;

		bool aligned = false, announce = false, immediate = false;
		double alignedSince = -1e300, rivalAt = -1e300;
		Estimate rival;
		Estimate current;
		double rate = 0, rateWindow = widestRate;
		double sigmaHand = -1, sigmaFoot = -1, miss = -1;
		int explained = 0, doubts = 0;
		double lastSight = -1e300, newestUsed = -1e300;
		double quiet = 0, loose = 0, expectedAll = 6, recognisedAll = 4;
		double searchFloor = -1e300;
		Undo undo;
		bool savedReady = false, trusting = false;
		Estimate saved, known;
		double knownSince = 0, wornSince = -1e300;
		Hint hint = Hint::NoDevices;

		Stage stage = Stage::Idle;
		bool watching = false;
		std::vector<Sight> snapshot;
		DotTable dots;
		std::vector<Hypothesis> hypotheses;
		std::vector<Candidate> candidates;
		std::vector<std::vector<float>> curves;
		uint64_t random = 0;
		long pairTotal = 0, pairDone = 0;
		int pairI = 0, pairJ = 1, pairA = 0, pairB = 1;
		Vector searchOrigin, centre;
		float searchStations[maxStations][3] = {}, searchFronts[maxStations][3] = {};
		int item = 0, searches = 0, contradictions = 0;
		double margin = 0, lead = 0;
		Verdict verdict;

		Work work = Work::Idle;
		int round = 0;
		double refreshEnd = 0;
		std::vector<Sight> batch;
		std::vector<int> owner;
		std::vector<double> residual;
		std::vector<char> inside;
		Rhythm rhythm;
		Adjustment adjustment;
		Anchor hold;
		Estimate working;
		double workingRate = 0, workingWindow = 0;

		std::vector<Rotor> rotors;
		std::vector<Trail> trails;
		std::deque<WaitingFrame> glowing;
		std::deque<Glow> glows;
		std::vector<Glow> glowBatch;
		Estimate former, agreed;
		std::vector<Estimate> earlier;
		std::vector<StationShift> shifts;
		bool formerReady = false, returned = false;
		double nextReturn = 0, glowUntil = -1e300, agreedMark = 0, agreedScore = 0;
		double knownYaw = savedYaw, knownPlace = savedPlace;

		void rememberRotors();
		const Rotor* rotorOf(int k) const;
		bool flashes() const;
		void flashRhythm(const Estimate& e, const std::vector<Sight>& list, const std::vector<int>& owners, double span, Rhythm& out, std::vector<char>* inPeaks) const;
		bool onlyFlashes() const;
		double flashWidth() const;
		double shortExposure = 0.0005;
		void drainGlow();
		void followGlow(const WaitingFrame& frame);
		void keepGlow(const WaitingFrame& frame);
		bool sortTrail(Trail& t) const;
		double weighTrail(const Estimate& e, const Trail& t, int k, double& angle) const;
		double weigh(const Estimate& e, std::vector<int>& owners, int& sure) const;
		std::vector<Bearing> bearingsOf(const Estimate& e, const std::vector<int>& owners) const;
		double newestMark() const;
		double fresh(const Estimate& e, double since) const;
		void returnStep();
		void takeReturn(const Estimate& e, double hand);

		void clearSights();
		void keepLearned();
		void useLearned();
		void clearAlignment();
		void restart();
		void unknownJump(uint32_t newEpoch);
		void moveHeadset(const Relation& jump, double until = std::numeric_limits<double>::infinity());
		void uncertainJump(const Relation& jump, double sigmaYaw, double sigmaPlace);
		void addBreak(double time, double sigmaYaw, double sigmaPlace);

		struct Pull
		{
			double time = 0, noise = 0, off[2] = {}, slope[2][4] = {};
			int cell = 0, station = 0;
		};

		struct Slip
		{
			double gain = 0, yaw = 0;
			Vector place;
		};

		std::vector<Pull> recentPulls() const;
		Slip slipOf(const std::vector<Pull>& pulls, size_t count) const;
		void catchSlip();
		void tidyBreaks();
		bool disagreeing() const { return std::any_of(places.begin(), places.end(), [](const Place& p) { return p.dropped; }); }
		bool doubtful() const { return aligned && quiet > quietLimit; }
		bool recognised(const Sight& s, int k) const;
		void moveLighthouse(const Matrix& rotation, const Vector& translation);

		Prior prior() const;
		double clockNoise() const { return clockReady ? clock.sigma : 0; }
		bool poseAt(double time, Quaternion& rotation, Vector& position) const;
		void undoForecast(HeadPose& h, const HeadPose* last) const;
		void setForecast(double value);
		void learnForecast();
		bool rayAt(const LensTable& lens, double x, double y, Vector& ray) const;
		void drain();
		void takeShot(const WaitingFrame& frame);
		void judgeShot(int slot);
		bool besideLaser(const std::deque<Shot>& ring, const Sight& s) const;
		void watchVisibility(const Shot& shot, int slot);

		double angleTo(const Estimate& e, const Node& node, const Matrix& turned, const Vector& origin, const Vector& direction, int k) const;
		int nearest(const Estimate& e, const Sight& s, double gate, double& angle) const;
		Vector inStation(const Estimate& e, const Sight& s, int k) const;
		std::vector<int> choices(int k, Labels labels) const;
		Rhythm rhythmOf(const Estimate& e, const std::vector<Sight>& list, const std::vector<int>& owners, double centreRate, double window, Labels labels, std::vector<char>* inPeaks) const;
		void judge(const Estimate& e, const std::vector<Sight>& list, const std::vector<int>& owners, const std::vector<char>& inPeaks, double newerThan, const Rhythm& given, Verdict& out) const;
		double coherent(const Estimate* e, const std::vector<const Sight*>& list, int k, double centreRate, double window, int yaws, int& hits) const;

		void beginSearch(bool watch);
		void searchStep();
		void pairStep();
		void pairTry(int i, int j, int a, int b, long& tests);
		void chooseCandidates();
		void evaluate(Candidate& c);
		bool far(const Estimate& a, const Estimate& b, double part = 1) const;
		bool nearDevices(const Estimate& e, double reach = handReach) const;
		bool possible(const Estimate& e) const;
		void decide();
		bool stationFits(Candidate& c, int k, double& evidence);
		bool trusted(const Candidate& c) const;
		int hitsNeeded() const;
		bool settling() const { return aligned && now < settlingUntil && sigmaHand > settledSigma; }
		double unsure() const { return std::max(loose, sigmaHand > settledSigma ? std::min(looseMost, 2 * sigmaHand / usualDistance) : 0.0); }
		void finishSearch(bool lock);
		void hintStep();
		Vector searchHead() const { return heads.empty() ? Vector{} : heads.back().position; }

		void beginRefresh();
		void refreshStep();
		void associate();
		void finishRefresh();
		void lost();

		bool step(double time, Alignment& out);
		void fill(Alignment& out) const;
		Status status() const;
	};

	bool Solver::Core::flashes() const
	{
		return std::any_of(places.begin(), places.end(), [](const Place& p) { return p.flash; });
	}

	bool Solver::Core::onlyFlashes() const
	{
		return !places.empty() && std::all_of(places.begin(), places.end(), [](const Place& p) { return p.flash; });
	}

	double Solver::Core::flashWidth() const
	{
		return std::min(0.8, (flashSeconds + shortExposure) * ticksPerSecond / flashTicks);
	}

	void Solver::Core::clearSights()
	{
		for (auto& ring : rings)
			ring.clear();
		waiting.clear();
		sights.clear();
		current.breaks.clear();
		undo.time = -1e300;
		rhythm = {};
		forgotten = true;
		stage = Stage::Idle;
		work = Work::Idle;
	}

	void Solver::Core::keepLearned()
	{
		const int first = adjustment.constants();
		auto sigma = [&](int i) { return std::sqrt(adjustment.variance(first + i)); };
		Learned l;
		l.turn = current.turn;
		l.turnSigma = { sigma(3), sigma(4), sigma(5) };
		l.head = current.head;
		l.headSigma = { sigma(6), sigma(7), sigma(8) };
		l.delay = current.delay;
		l.delaySigma = sigma(9);
		l.scale = std::exp(current.logScale);
		l.scaleSigma = sigma(2);
		l.clockRate = rate * ppm;
		l.clockRateSigma = rateWindow * ppm / 2;
		l.forecast = forecast;
		settled = l;
		settledTiltX = current.tiltX;
		settledTiltZ = current.tiltZ;
		settledTilt = true;
		improved = true;
		rememberRotors();
		bool every = places.size() >= 3 && current.shift.size() == places.size();
		for (const Place& p : places)
			every = every && p.used() && p.explained >= 6;
		if (!every)
			return;
		shifts.clear();
		for (size_t k = 0; k < places.size(); k++)
			shifts.push_back({ places[k].id, current.shift[k] });
	}

	void Solver::Core::rememberRotors()
	{
		std::vector<Rotor> next;
		for (int k = 0; k < static_cast<int>(places.size()); k++)
		{
			if (!places[k].used() || places[k].flash || !rhythm.channel[k] || rhythm.hits[k] < 8)
				continue;
			const double turns = turnRate(channelTicks[rhythm.channel[k] - 1], rhythm.rate);
			const double middle = (rhythm.peak[k].bin + 0.5 * rhythmWindow) / rhythmBins;
			double n = 0, t0 = 0, u0 = 0, tt = 0, tu = 0, last = -1e300;
			std::vector<std::pair<double, double>> hits;
			for (size_t i = 0; i < batch.size(); i++)
			{
				if (owner[i] != k || !inside[i] || batch[i].twin)
					continue;
				const double t = batch[i].headset - rhythm.origin;
				const Beat b = beatOf(t, inStation(current, batch[i], k), 0, false);
				double off = 1;
				for (int plane = 0; plane < 2; plane++)
				{
					double u = phaseOf(t * turns, b.turn[rhythm.peak[k].flip ? 1 : 0][plane]) - middle;
					u -= std::floor(u + 0.5);
					if (std::fabs(u) < std::fabs(off))
						off = u;
				}
				if (std::fabs(off) > 1.5 * rhythmWindow / rhythmBins)
					continue;
				hits.push_back({ t, off });
				last = std::max(last, t);
			}
			if (hits.size() < 8)
				continue;
			for (const auto& h : hits)
			{
				n++;
				t0 += h.first;
				u0 += h.second;
			}
			t0 /= n;
			u0 /= n;
			for (const auto& h : hits)
			{
				tt += (h.first - t0) * (h.first - t0);
				tu += (h.first - t0) * (h.second - u0);
			}
			const double loosely = 0.01 / (2 * ppm * turns);
			const double slope = tu / (tt + loosely * loosely);
			const double own = turns - slope;
			Rotor r;
			r.id = places[k].id;
			r.channel = rhythm.channel[k];
			r.flip = rhythm.peak[k].flip;
			r.hits = static_cast<int>(n);
			r.rate = (ticksPerSecond / channelTicks[r.channel - 1] / own - 1) / ppm;
			r.at = rhythm.origin + last;
			r.phase = middle + u0 - slope * t0 - last * own;
			r.phase -= std::floor(r.phase);
			next.push_back(r);
		}
		if (next.size() < 2)
			return;
		for (const Rotor& o : rotors)
			if (std::none_of(next.begin(), next.end(), [&](const Rotor& r) { return r.id == o.id; }))
				next.push_back(o);
		rotors = std::move(next);
		returned = false;
	}

	const Rotor* Solver::Core::rotorOf(int k) const
	{
		for (const Rotor& r : rotors)
			if (r.id == places[k].id && !places[k].flash && r.channel == (places[k].channel ? places[k].channel : r.channel))
				return &r;
		return nullptr;
	}

	void Solver::Core::drainGlow()
	{
		if (!clockReady || heads.empty())
			return;
		while (!glowing.empty())
		{
			WaitingFrame& f = glowing.front();
			f.time = clock.pcSeconds + static_cast<double>(f.middleNs - clock.headsetNs) * 1e-9 * (1 + clock.drift) - constants.delay + forecast;
			if (f.time > now - 10 && f.time < now + 1 && f.time + 0.02 > heads.back().time)
				return;
			if (!aligned)
				followGlow(f);
			else if (now <= glowUntil)
				keepGlow(f);
			glowing.pop_front();
		}
	}

	void Solver::Core::followGlow(const WaitingFrame& frame)
	{
		const LensTable& lens = lensTables[frame.slot];
		Quaternion q, before, after;
		Vector p, from, to;
		const double reach = 0.017;
		if (!lens.ready || !poseAt(frame.time, q, p) || !poseAt(frame.time - reach, before, from) || !poseAt(frame.time + reach, after, to))
			return;
		Sight s;
		s.time = frame.time;
		s.headset = static_cast<double>(frame.middleNs - referenceNs) * 1e-9;
		s.base = constants.delay;
		s.rotation = matrixOf(q);
		s.position = p;
		s.turnRate = turnOf(matrixOf(after) * transposed(matrixOf(before))) * (0.5 / reach);
		s.velocity = (to - from) * (0.5 / reach);
		s.speed = length(s.turnRate);
		s.lens = lens.position;
		s.origin = p + s.rotation * (s.lens - constants.head);
		const Matrix turned = turnBy(constants.turn);
		std::vector<Mark> marks;
		for (const Spot& spot : frame.spots)
		{
			if (!rayAt(lens, spot.x, spot.y, s.ray))
				continue;
			s.direction = s.rotation * (turned * s.ray);
			s.cell = frame.slot * 49 + std::clamp(static_cast<int>(spot.y * 7 / lens.height), 0, 6) * 7 + std::clamp(static_cast<int>(spot.x * 7 / lens.width), 0, 6);
			marks.push_back({ s, s.headset - 0.5 * frame.exposure, frame.exposure, static_cast<float>(std::max<int>(1, spot.area)) });
		}
		struct Link { double angle; int trail, mark; };
		std::vector<Link> links;
		const double most = trailReach + 0.006 * s.speed;
		for (size_t i = 0; i < trails.size(); i++)
		{
			if (trails[i].slot != frame.slot || trails[i].missed > 5)
				continue;
			for (size_t j = 0; j < marks.size(); j++)
			{
				const double angle = std::acos(std::clamp(dot(trails[i].direction, marks[j].sight.direction), -1.0, 1.0));
				if (angle < most)
					links.push_back({ angle, static_cast<int>(i), static_cast<int>(j) });
			}
		}
		std::sort(links.begin(), links.end(), [&](const Link& a, const Link& b)
		{
			const bool first = marks[a.mark].size >= profile.glowArea, second = marks[b.mark].size >= profile.glowArea;
			return first != second ? first : a.angle < b.angle;
		});
		std::vector<char> used(trails.size()), taken(marks.size());
		for (const Link& l : links)
		{
			if (used[l.trail] || taken[l.mark])
				continue;
			used[l.trail] = taken[l.mark] = 1;
			Trail& t = trails[l.trail];
			t.missed = 0;
			if (marks[l.mark].size >= profile.glowArea)
				t.direction = marks[l.mark].sight.direction;
			t.marks.push_back(marks[l.mark]);
		}
		const Vector optical = s.rotation * (turned * lens.rotation.column(2));
		for (size_t i = 0; i < used.size(); i++)
		{
			Trail& t = trails[i];
			if (t.slot != frame.slot || used[i] || t.missed > 5)
				continue;
			t.missed++;
			if (dot(t.direction, optical) < 0.6)
				t.missed = 9;
			else
			{
				Mark m{ s, s.headset - 0.5 * frame.exposure, frame.exposure, 0 };
				m.sight.direction = t.direction;
				t.marks.push_back(m);
			}
		}
		for (Trail& t : trails)
			while (!t.marks.empty() && t.marks.front().sight.time < frame.time - trailWindow)
				t.marks.pop_front();
		std::erase_if(trails, [](const Trail& t) { return t.marks.empty() || (t.missed > 5 && t.marks.size() < static_cast<size_t>(leastMarks)); });
		for (size_t j = 0; j < marks.size() && trails.size() < static_cast<size_t>(mostTrails); j++)
			if (!taken[j] && marks[j].size >= profile.glowArea)
			{
				Trail t;
				t.slot = frame.slot;
				t.direction = marks[j].sight.direction;
				t.marks.push_back(marks[j]);
				trails.push_back(std::move(t));
			}
	}

	void Solver::Core::keepGlow(const WaitingFrame& frame)
	{
		const LensTable& lens = lensTables[frame.slot];
		Quaternion q, before, after;
		Vector p, from, to;
		const double reach = 0.017;
		if (!lens.ready || !poseAt(frame.time, q, p) || !poseAt(frame.time - reach, before, from) || !poseAt(frame.time + reach, after, to))
			return;
		Sight s;
		s.time = frame.time;
		s.headset = static_cast<double>(frame.middleNs - referenceNs) * 1e-9;
		s.base = constants.delay;
		s.rotation = matrixOf(q);
		s.position = p;
		s.turnRate = turnOf(matrixOf(after) * transposed(matrixOf(before))) * (0.5 / reach);
		s.velocity = (to - from) * (0.5 / reach);
		s.speed = length(s.turnRate);
		s.lens = lens.position;
		s.origin = p + s.rotation * (s.lens - current.head);
		const Matrix turned = turnBy(current.turn);
		const Mark mark{ {}, s.headset - 0.5 * frame.exposure, frame.exposure, 0 };
		const Matrix world = yawMatrix(current.at(s.time).yaw) * current.tilt();
		for (int k = 0; k < static_cast<int>(places.size()); k++)
		{
			const Rotor* r = rotorOf(k);
			if (!r || !places[k].used())
				continue;
			const Vector shift = k < static_cast<int>(current.shift.size()) ? current.shift[k] : Vector{};
			Vector u = current.inHeadset(places[k].position + shift, s.time) - s.origin;
			const double d = length(u);
			if (d < 0.4 || d > 8)
				continue;
			u = u * (1 / d);
			double planes[2];
			planeAngles(untwist(places[k].rotation, untwist(world, u * -1.0)), r->flip, planes[0], planes[1]);
			planes[0] /= 2 * pi;
			planes[1] /= 2 * pi;
			if (insideExposure(*r, r->turns(), mark, planes) < 0.0004)
				continue;
			const double least = std::cos(1.5 * degree + unsure());
			double best = least;
			const Spot* chosen = nullptr;
			int near = 0;
			for (const Spot& spot : frame.spots)
			{
				Vector ray;
				if (spot.area < profile.clearGlowArea || !rayAt(lens, spot.x, spot.y, ray))
					continue;
				const double along = dot(s.rotation * (turned * ray), u);
				near += along > least;
				if (along <= best)
					continue;
				best = along;
				chosen = &spot;
				s.ray = ray;
			}
			if (!chosen || near > 1)
				continue;
			s.direction = s.rotation * (turned * s.ray);
			s.cell = frame.slot * 49 + std::clamp(static_cast<int>(chosen->y * 7 / lens.height), 0, 6) * 7 + std::clamp(static_cast<int>(chosen->x * 7 / lens.width), 0, 6);
			glows.push_back({ s, places[k].id });
			if (glows.size() > static_cast<size_t>(mostGlows))
				glows.pop_front();
		}
	}

	bool Solver::Core::sortTrail(Trail& t) const
	{
		t.pulsing = false;
		while (t.missed > 5 && !t.marks.empty() && t.marks.back().size == 0)
			t.marks.pop_back();
		if (t.marks.size() < static_cast<size_t>(leastMarks))
			return false;
		std::vector<float> sizes;
		for (const Mark& m : t.marks)
			sizes.push_back(m.size);
		std::sort(sizes.begin(), sizes.end());
		const float most = sizes[sizes.size() * 9 / 10];
		if (most < profile.glowArea)
			return false;
		t.large.clear();
		int large = 0;
		for (const Mark& m : t.marks)
		{
			t.large.push_back(m.size > 0.4f * most);
			large += t.large.back();
		}
		const int n = static_cast<int>(t.marks.size());
		if (n - large < 2 || large < 3)
			return false;
		t.share = (large + 1.0) / (n + 2.0);
		return t.pulsing = true;
	}

	double Solver::Core::weighTrail(const Estimate& e, const Trail& t, int k, double& angle) const
	{
		const Rotor* r = rotorOf(k);
		angle = 9;
		if (!r)
			return -1e9;
		const double turns = r->turns(), scale = std::exp(e.logScale);
		const Matrix world = yawMatrix(e.nodes[0].yaw) * e.tilt();
		const Vector station = e.nodes[0].place + world * (places[k].position + e.shift[k] - e.pivot) * scale;
		double sum = 0, square = 0;
		int n = 0;
		for (size_t i = 0; i < t.marks.size(); i++)
		{
			const Mark& m = t.marks[i];
			Vector u = station - m.sight.origin;
			const double d = length(u);
			if (d < 0.3 || d > 9)
				return -1e9;
			u = u * (1 / d);
			if (dot(world * places[k].rotation.column(2), u) < 0.15)
				return -1e9;
			if (t.large[i])
			{
				const double off = std::acos(std::clamp(dot(u, m.sight.direction), -1.0, 1.0));
				square += off * off;
				n++;
			}
			double planes[2];
			planeAngles(untwist(places[k].rotation, untwist(world, u * -1.0)), r->flip, planes[0], planes[1]);
			planes[0] /= 2 * pi;
			planes[1] /= 2 * pi;
			sum += pulseScore(insideExposure(*r, turns, m, planes), 0.0003 + std::fabs(m.start - r->at) * ppm, t.large[i] != 0, t.share);
		}
		angle = n ? std::sqrt(square / n) : 9;
		return sum;
	}

	double Solver::Core::weigh(const Estimate& e, std::vector<int>& owners, int& sure) const
	{
		owners.assign(trails.size(), -1);
		std::vector<double> best(places.size(), 0.0);
		double misfit = 0;
		for (size_t i = 0; i < trails.size(); i++)
		{
			if (!trails[i].pulsing)
				continue;
			double most = 0;
			for (int k = 0; k < static_cast<int>(places.size()); k++)
			{
				double angle;
				double score = weighTrail(e, trails[i], k, angle);
				if (angle > 3 * degree)
					continue;
				score -= 0.5 * angle * angle / (0.8 * degree * 0.8 * degree);
				if (score > most)
				{
					most = score;
					owners[i] = k;
				}
				else if (score < 0 && angle < 1.5 * degree && owners[i] < 0)
					misfit += std::max(-4.0, score);
			}
			if (owners[i] >= 0)
				best[owners[i]] += best[owners[i]] > 0 ? 0.5 * most : most;
		}
		sure = 0;
		double sum = 0;
		for (double b : best)
		{
			sure += b > sureVoice;
			sum += std::min(b, 25.0);
		}
		Vector middle;
		for (const Place& p : places)
			middle = middle + p.position * (1.0 / static_cast<double>(places.size()));
		const double rise = (e.inHeadset(middle, now).y - former.inHeadset(middle, former.start).y) / levelSigma;
		sum -= std::min(0.5 * rise * rise, levelMost);
		if (!nearDevices(e))
			sum -= 8;
		return sum + misfit;
	}

	std::vector<Bearing> Solver::Core::bearingsOf(const Estimate& e, const std::vector<int>& owners) const
	{
		std::vector<Bearing> list;
		std::vector<int> voices(places.size());
		for (int k : owners)
			if (k >= 0)
				voices[k]++;
		const Matrix tilt = e.tilt();
		const double scale = std::exp(e.logScale), yaw = e.nodes[0].yaw;
		for (size_t i = 0; i < trails.size(); i++)
		{
			const int k = owners[i];
			const Rotor* r = k < 0 ? nullptr : rotorOf(k);
			if (!r)
				continue;
			const Trail& t = trails[i];
			const double turns = r->turns(), blur = 0.0004 + std::fabs(t.marks.back().start - r->at) * 1.5 * ppm;
			const Vector station = tilt * (places[k].position + e.shift[k] - e.pivot) * scale;
			constexpr int reach = 12;
			std::array<double, 2 * reach + 1> score{};
			double most = -1e300;
			for (int o = -reach; o <= reach; o++)
			{
				const Matrix around = yawMatrix(2 * o * degree);
				double& sum = score[o + reach];
				for (size_t j = 0; j < t.marks.size(); j++)
				{
					const Mark& m = t.marks[j];
					const Vector v = around * (untwist(yawMatrix(yaw), m.sight.origin - e.nodes[0].place) - station);
					double planes[2];
					planeAngles(untwist(places[k].rotation, untwist(tilt, v)), r->flip, planes[0], planes[1]);
					planes[0] /= 2 * pi;
					planes[1] /= 2 * pi;
					sum += pulseScore(insideExposure(*r, turns, m, planes), blur, t.large[j] != 0, t.share);
				}
				most = std::max(most, sum);
			}
			double total = 0, mean = 0, spread = 0;
			for (int o = -reach; o <= reach; o++)
			{
				const double p = std::exp(score[o + reach] - most);
				total += p;
				mean += p * o;
				spread += p * o * o;
			}
			mean /= total;
			spread = spread / total - mean * mean + 1;
			const Vector v = untwist(yawMatrix(yaw), t.marks.back().sight.origin - e.nodes[0].place) - station;
			list.push_back({ k, t.marks.back().sight.origin, wrap(std::atan2(v.x, v.z) + 2 * degree * mean), std::hypot(2 * degree * std::sqrt(spread), 3 * degree * std::sqrt(static_cast<double>(voices[k]))) });
		}
		return list;
	}

	double Solver::Core::newestMark() const
	{
		double newest = -1e300;
		for (const Trail& t : trails)
			if (!t.marks.empty())
				newest = std::max(newest, t.marks.back().start);
		return newest;
	}

	double Solver::Core::fresh(const Estimate& e, double since) const
	{
		std::vector<std::vector<double>> voices(places.size());
		for (const Trail& t : trails)
		{
			if (!t.pulsing)
				continue;
			Trail part[2];
			for (Trail& p : part)
			{
				p.share = t.share;
				p.pulsing = true;
			}
			for (size_t i = 0; i < t.marks.size(); i++)
			{
				Trail& p = part[t.marks[i].start > since ? 1 : 0];
				p.marks.push_back(t.marks[i]);
				p.large.push_back(t.large[i]);
			}
			if (part[0].marks.empty() || part[1].marks.empty())
				continue;
			double most = 1.5, angle;
			int chosen = -1;
			for (int k = 0; k < static_cast<int>(places.size()); k++)
			{
				const double score = weighTrail(e, part[0], k, angle);
				if (angle > 3 * degree || score <= most)
					continue;
				most = score;
				chosen = k;
			}
			if (chosen < 0)
				continue;
			const double score = weighTrail(e, part[1], chosen, angle);
			if (angle < 3 * degree)
				voices[chosen].push_back(std::max(-20.0, score));
		}
		double sum = 0;
		for (std::vector<double>& v : voices)
		{
			std::sort(v.begin(), v.end(), [](double a, double b) { return std::fabs(a) > std::fabs(b); });
			for (size_t i = 0; i < v.size(); i++)
				sum += i ? 0.5 * v[i] : v[i];
		}
		return sum;
	}

	void Solver::Core::returnStep()
	{
		nextReturn = now + returnPause;
		if (!formerReady || rotors.size() < 2 || trails.empty() || heads.empty() || places.size() < 2)
			return;
		const int stations = static_cast<int>(places.size());
		const double scale = constants.scale;
		Vector middle;
		for (const Place& p : places)
			middle = middle + p.position * (1.0 / stations);
		Estimate base;
		base.start = now;
		base.turn = constants.turn;
		base.head = constants.head;
		base.delay = constants.delay;
		base.logScale = std::log(scale);
		base.tiltX = tiltX;
		base.tiltZ = tiltZ;
		base.pivot = middle;
		base.shift.resize(places.size());
		const Matrix tilt = base.tilt();
		const double level = former.inHeadset(middle, former.start).y;
		const Vector head = heads.back().position;

		struct Voice
		{
			int station;
			double bearing, lift;
			Vector arm;
			std::array<float, voiceBins> score;
		};
		std::vector<Voice> voices;
		for (Trail& t : trails)
		{
			if (!sortTrail(t))
				continue;
			Vector origin, d;
			double large = 0;
			for (size_t j = 0; j < t.marks.size(); j++)
				if (t.large[j])
				{
					origin = origin + t.marks[j].sight.origin;
					d = d + t.marks[j].sight.direction;
					large++;
				}
			origin = origin * (1 / large);
			d = d * (1 / length(d));
			const double flat = std::hypot(d.x, d.z);
			if (flat < 0.3)
				continue;
			for (int k = 0; k < stations; k++)
			{
				const Rotor* r = rotorOf(k);
				if (!r || std::fabs(t.marks.back().start - r->at) > rotorsLast)
					continue;
				Voice v;
				v.station = k;
				v.bearing = std::atan2(d.x, d.z);
				v.lift = std::atan2(d.y, flat);
				v.arm = origin - head;
				const double turns = r->turns(), blur = 0.0006 + std::fabs(t.marks.back().start - r->at) * 1.5 * ppm;
				float most = -1e9f;
				for (int b = 0; b < voiceBins; b++)
				{
					const double at = 2 * pi * b / voiceBins;
					const Vector in = untwist(places[k].rotation, untwist(tilt, { -std::sin(at) * flat, -d.y, -std::cos(at) * flat }));
					v.score[b] = -99;
					if (in.z > -0.15)
						continue;
					double planes[2], sum = 0;
					planeAngles(in, r->flip, planes[0], planes[1]);
					planes[0] /= 2 * pi;
					planes[1] /= 2 * pi;
					for (size_t j = 0; j < t.marks.size(); j++)
						sum += pulseScore(insideExposure(*r, turns, t.marks[j], planes), blur, t.large[j] != 0, t.share);
					v.score[b] = static_cast<float>(sum);
					most = std::max(most, v.score[b]);
				}
				if (most > leastVoice)
					voices.push_back(v);
			}
		}

		struct Guess { double score, x, z, yaw; };
		std::vector<Guess> guesses;
		std::vector<Vector> spots;
		for (const Place& p : places)
			spots.push_back(tilt * (p.position - middle) * scale);
		std::array<std::array<float, maxStations>, yawBins> votes;
		const double yawStep = 2 * pi / yawBins;
		for (double x = -roomReach; x <= roomReach; x += roomStep)
			for (double z = -roomReach; z <= roomReach; z += roomStep)
			{
				for (auto& v : votes)
					v.fill(0);
				bool any = false;
				for (const Voice& v : voices)
				{
					double ux = spots[v.station].x - x, uz = spots[v.station].z - z;
					const double yaw = v.bearing - std::atan2(ux, uz), c = std::cos(yaw), s = std::sin(yaw);
					ux -= c * v.arm.x - s * v.arm.z;
					uz -= s * v.arm.x + c * v.arm.z;
					const double away = std::hypot(ux, uz);
					if (away < 0.4 || away > 8)
						continue;
					const double at = std::atan2(ux, uz);
					const int b = (static_cast<int>(std::floor(at / (2 * pi) * voiceBins + 0.5)) + voiceBins) % voiceBins;
					const double lift = std::atan2(spots[v.station].y + level - head.y - v.arm.y, away) - v.lift;
					const double loosely = std::hypot(1.5 * degree, levelSigma / away);
					const double score = v.score[b] - 0.5 * lift * lift / (loosely * loosely);
					if (score < 1)
						continue;
					any = true;
					const int bin = static_cast<int>(std::floor(wrap(v.bearing - at) / yawStep + 0.5)) + yawBins;
					for (int o = -1; o <= 1; o++)
					{
						float& most = votes[(bin + o) % yawBins][v.station];
						most = std::max(most, static_cast<float>(score - (o ? 0.5 : 0.0)));
					}
				}
				if (!any)
					continue;
				for (int b = 0; b < yawBins; b++)
				{
					double sum = 0;
					int count = 0;
					for (int k = 0; k < stations; k++)
					{
						sum += std::min(votes[b][k], 25.0f);
						count += votes[b][k] > 2;
					}
					if (count >= 2 && sum > 8)
						guesses.push_back({ sum, x, z, wrap(b * yawStep) });
				}
			}
		std::sort(guesses.begin(), guesses.end(), [](const Guess& a, const Guess& b) { return a.score > b.score; });

		struct Found
		{
			Estimate estimate;
			double score = 0, hand = 1e9;
			int sure = 0;
			std::vector<int> owners;
		};
		std::vector<Found> found;
		if (!agreed.nodes.empty())
			earlier.push_back(agreed);
		for (const Estimate& e : earlier)
		{
			if (std::any_of(found.begin(), found.end(), [&](const Found& f) { return !far(e, f.estimate, 0.3); }))
				continue;
			Found f;
			f.estimate = e;
			f.estimate.start = now;
			f.score = weigh(f.estimate, f.owners, f.sure);
			found.push_back(std::move(f));
		}
		std::vector<Guess> chosen;
		for (const Guess& g : guesses)
		{
			if (chosen.size() >= 8)
				break;
			if (std::any_of(chosen.begin(), chosen.end(), [&](const Guess& o) { return std::fabs(wrap(o.yaw - g.yaw)) < 9 * degree && std::hypot(o.x - g.x, o.z - g.z) < 0.6; }))
				continue;
			chosen.push_back(g);
			Found f;
			f.estimate = base;
			const Vector at = yawMatrix(g.yaw) * Vector{ g.x, 0, g.z };
			std::array<double, maxStations> loudest{}, height{}, loosely{};
			for (const Voice& v : voices)
			{
				const Vector arm = untwist(yawMatrix(g.yaw), v.arm);
				const double ux = spots[v.station].x - g.x - arm.x, uz = spots[v.station].z - g.z - arm.z;
				const double away = std::hypot(ux, uz), towards = std::atan2(ux, uz);
				if (away < 0.4 || away > 8 || std::fabs(wrap(v.bearing - towards - g.yaw)) > 6 * degree)
					continue;
				const int b = (static_cast<int>(std::floor(towards / (2 * pi) * voiceBins + 0.5)) + voiceBins) % voiceBins;
				const double wanted = away * std::tan(v.lift) + head.y + v.arm.y - spots[v.station].y - level;
				if (v.score[b] <= loudest[v.station] || std::fabs(wanted) > 0.3)
					continue;
				loudest[v.station] = v.score[b];
				height[v.station] = wanted;
				loosely[v.station] = away * 1.5 * degree;
			}
			double rise = 0, sure = 1 / (levelSigma * levelSigma);
			for (int k = 0; k < stations; k++)
				if (loudest[k] > 1)
				{
					const double weight = 1 / (loosely[k] * loosely[k]);
					rise += weight * height[k];
					sure += weight;
				}
			f.estimate.nodes = { { g.yaw, { head.x - at.x, level + rise / sure, head.z - at.z } } };
			f.score = weigh(f.estimate, f.owners, f.sure);
			found.push_back(std::move(f));
		}
		if (found.empty())
			return;
		std::vector<double> sigmas;
		for (const Place& p : places)
			sigmas.push_back(p.sigma + 0.01);
		for (Found& f : found)
		{
			Adjustment fit;
			for (int pass = 0; pass < 2; pass++)
			{
				fit.terms.clear();
				for (size_t j = 0; j < trails.size(); j++)
				{
					if (f.owners[j] < 0)
						continue;
					const Trail& t = trails[j];
					int large = 0;
					for (char l : t.large)
						large += l;
					for (size_t m = 0; m < t.marks.size(); m++)
						if (t.large[m])
							fit.terms.push_back({ &t.marks[m].sight, f.owners[j], std::min(1.0, 2.0 / large), 1.0 });
				}
				if (fit.terms.size() < 4)
					break;
				Anchor floor;
				floor.active = floor.levelOnly = true;
				floor.sigmaPlace = levelSigma;
				floor.node = f.estimate.nodes[0];
				floor.node.place.y = level;
				fit.bearings = bearingsOf(f.estimate, f.owners);
				fit.begin(f.estimate, prior(), places, sigmas, floor, clockNoise(), 5);
				while (!fit.iterate())
					;
				if (!fit.good())
					break;
				std::vector<int> owners;
				int sure;
				const double score = weigh(fit.estimate, owners, sure);
				if (pass && score < f.score - 2)
					break;
				f.estimate = fit.estimate;
				f.score = score;
				f.owners = owners;
				f.sure = sure;
				f.hand = fit.sigma(handLever);
			}
		}
		std::sort(found.begin(), found.end(), [](const Found& a, const Found& b) { return a.score > b.score; });
		earlier.clear();
		for (const Found& f : found)
			if (earlier.size() < 3 && f.score > 8 && f.sure && std::none_of(earlier.begin(), earlier.end(), [&](const Estimate& e) { return !far(e, f.estimate, 0.3); }))
				earlier.push_back(f.estimate);
		const Found& best = found.front();
		double second = 0;
		for (const Found& f : found)
			if (far(best.estimate, f.estimate))
				second = std::max(second, f.score);
		const double ahead = best.score - second;
		const bool firm = best.sure >= 2 && best.hand < returnSigma;
		const bool good = firm && best.score >= returnScore && ahead >= returnMargin;
		bool pending = !agreed.nodes.empty();
		const bool same = pending && !far(agreed, best.estimate, 0.7);
		const double proof = pending ? fresh(agreed, agreedMark) : 0;
		if (pending && (proof < -4 || now - agreed.start > 2.5 || (good && !same && best.score > agreedScore + 4)))
			pending = false;
		if (!pending)
		{
			agreed = good ? best.estimate : Estimate{};
			agreedScore = best.score;
			agreedMark = newestMark();
			return;
		}
		const bool proven = proof >= leastProof || (proof >= 1.5 && best.score >= clearScore);
		const bool within = nearDevices(best.estimate, footReach) || (best.score >= sureScore && ahead >= 2 * returnMargin);
		if (proven && same && firm && within && best.score >= takeScore && ahead >= returnMargin && (best.hand < sureSigma || best.score >= sureScore))
			takeReturn(best.estimate, best.hand);
	}

	void Solver::Core::takeReturn(const Estimate& e, double hand)
	{
		current = known = e;
		knownSince = now;
		knownYaw = 2.5 * degree;
		knownPlace = std::max(savedPlace, hand);
		trusting = true;
		forgotten = false;
		undo.time = -1e300;
		quiet = loose = 0;
		explained = doubts = 0;
		sigmaHand = sigmaFoot = hand;
		rhythm = {};
		rhythm.origin = newestMark() - 5;
		if (!sights.empty())
			rhythm.origin = std::min(rhythm.origin, sights.front().headset - 1);
		rhythm.rate = rate = rotors[0].rate;
		rateWindow = 6;
		for (int k = 0; k < static_cast<int>(places.size()); k++)
		{
			places[k].trial = places[k].dropped = false;
			const Rotor* r = rotorOf(k);
			if (!r)
				continue;
			const double turned = r->phase - (rhythm.origin - r->at) * r->turns();
			rhythm.channel[k] = r->channel;
			rhythm.hits[k] = rhythm.count[k] = 3;
			rhythm.peak[k].flip = r->flip;
			rhythm.peak[k].count = 3;
			const double at = (turned - std::floor(turned)) * rhythmBins - 0.5 * rhythmWindow;
			rhythm.peak[k].bin = (static_cast<int>(std::floor(at + 0.5)) + rhythmBins) % rhythmBins;
		}
		aligned = immediate = announce = returned = true;
		alignedSince = now;
		rivalAt = -1e300;
		savedReady = false;
		stage = Stage::Idle;
		work = Work::Idle;
		lastSight = refreshEnd = now;
		newestUsed = -1e300;
		nextRefresh = now + 0.5;
		nextWatch = now + 3;
		settlingUntil = glowUntil = now + earlyTime;
		agreed = {};
		earlier.clear();
		trails.clear();
		glows.clear();
	}

	void Solver::Core::useLearned()
	{
		if (!improved)
			return;
		constants = withFloor(settled);
		tiltX = settledTiltX;
		tiltZ = settledTiltZ;
		tiltSigma = settledTilt ? knownTilt : profile.widestTilt;
	}

	void Solver::Core::clearAlignment()
	{
		aligned = false;
		forgotten = trusting = false;
		announce = false;
		stage = Stage::Idle;
		work = Work::Idle;
		sigmaHand = sigmaFoot = miss = -1;
		explained = doubts = 0;
		quiet = loose = 0;
		rhythm = {};
		glows.clear();
		trails.clear();
		glowUntil = -1e300;
		agreed = {};
		earlier.clear();
		lastSight = newestUsed = -1e300;
		for (Place& p : places)
		{
			p.trial = p.dropped = p.candidate = false;
			p.found = p.doubts = 0;
			p.lastSight = -1e300;
			p.expected = 0;
			p.explained = p.unexplained = 0;
		}
		nextSearch = now;
	}

	void Solver::Core::restart()
	{
		clearSights();
		clearAlignment();
		heads.clear();
		devices.clear();
		rotors.clear();
		glowing.clear();
		formerReady = returned = false;
		savedReady = false;
		epochReady = false;
		started.fill(false);
		tiltX = tiltZ = 0;
		tiltSigma = profile.widestTilt;
	}

	void Solver::Core::unknownJump(uint32_t newEpoch)
	{
		if (aligned && !(returned && formerReady))
		{
			former = current;
			former.breaks.clear();
			formerReady = true;
		}
		glowing.clear();
		returned = false;
		useLearned();
		clearSights();
		clearAlignment();
		heads.clear();
		savedReady = false;
		epoch = newEpoch;
		epochReady = true;
	}

	void Solver::Core::moveHeadset(const Relation& jump, double until)
	{
		Matrix r = matrixOf(jump.rotation);
		for (HeadPose& h : heads)
		{
			if (h.time > until)
				break;
			h.rotation = quaternionOf(r * matrixOf(h.rotation));
			h.position = r * h.position + jump.translation;
			h.sentRotation = quaternionOf(r * matrixOf(h.sentRotation));
			h.sentPosition = r * h.sentPosition + jump.translation;
		}
		auto moveSight = [&](Sight& s)
		{
			if (s.time > until)
				return;
			s.rotation = r * s.rotation;
			s.position = r * s.position + jump.translation;
			s.turnRate = r * s.turnRate;
			s.velocity = r * s.velocity;
			s.direction = r * s.direction;
			s.origin = r * s.origin + jump.translation;
		};
		for (Sight& s : sights)
			moveSight(s);
		for (auto& ring : rings)
			for (Shot& shot : ring)
				for (Sight& s : shot.sights)
					moveSight(s);
		for (Glow& g : glows)
			moveSight(g.sight);
		for (Trail& t : trails)
		{
			t.direction = r * t.direction;
			for (Mark& m : t.marks)
				moveSight(m.sight);
		}
		double yaw = turnOf(r).y;
		auto moveEstimate = [&](Estimate& e)
		{
			for (Node& n : e.nodes)
			{
				n.yaw += yaw;
				n.place = r * n.place + jump.translation;
			}
		};
		moveEstimate(current);
		moveEstimate(saved);
		moveEstimate(known);
		moveEstimate(former);
		moveEstimate(agreed);
		for (Estimate& e : earlier)
			moveEstimate(e);
		for (Break& b : current.breaks)
			b.offset.place = r * b.offset.place;
		stage = Stage::Idle;
		work = Work::Idle;
		if (until < now)
			return;
		nextRefresh = std::min(nextRefresh, now);
		if (aligned)
			announce = immediate = true;
	}

	void Solver::Core::addBreak(double time, double sigmaYaw, double sigmaPlace)
	{
		current.breaks.push_back({ time, {}, sigmaYaw, sigmaPlace });
		if (current.breaks.size() <= static_cast<size_t>(maxBreaks))
			return;
		while (!sights.empty() && sights.front().time <= current.breaks.front().time)
			sights.pop_front();
		forgotten = true;
		current.breaks.erase(current.breaks.begin());
	}

	std::vector<Solver::Core::Pull> Solver::Core::recentPulls() const
	{
		std::vector<Pull> pulls;
		const double since = std::max(sights.back().time - slipSpan, current.breaks.empty() ? -1e300 : current.breaks.back().time);
		const Vector head = searchHead();
		for (auto s = sights.rbegin(); s != sights.rend() && s->time > since; ++s)
		{
			double angle;
			const int k = s->twin ? -1 : nearest(current, *s, slipGate, angle);
			if (k < 0 || !places[k].used() || !recognised(*s, k))
				continue;
			Vector origin, ray;
			current.ray(*s, origin, ray);
			const Vector station = current.inHeadset(places[k].position + current.shift[k], s->time), path = station - origin;
			const double distance = length(path);
			if (!(distance > 0.05))
				continue;
			const Vector towards = path * (1 / distance), arm = station - head;
			Vector axes[2];
			axes[0] = cross(ray, std::fabs(ray.y) < 0.9 ? Vector{ 0, 1, 0 } : Vector{ 1, 0, 0 });
			axes[0] = axes[0] * (1 / length(axes[0]));
			axes[1] = cross(ray, axes[0]);
			Pull p;
			p.time = s->time;
			p.cell = s->cell;
			p.station = k;
			p.noise = profile.spotNoise * profile.spotNoise + s->speed * s->speed * (noiseTime * noiseTime + clockNoise() * clockNoise());
			for (int i = 0; i < 2; i++)
			{
				p.off[i] = dot(axes[i], towards);
				const Vector slope = (axes[i] - towards * p.off[i]) * (1 / distance);
				p.slope[i][0] = dot(slope, { arm.z, 0, -arm.x });
				p.slope[i][1] = slope.x;
				p.slope[i][2] = slope.y;
				p.slope[i][3] = slope.z;
			}
			pulls.push_back(p);
		}
		std::stable_sort(pulls.begin(), pulls.end(), [](const Pull& a, const Pull& b) { return a.time > b.time; });
		return pulls;
	}

	Solver::Core::Slip Solver::Core::slipOf(const std::vector<Pull>& pulls, size_t count) const
	{
		std::array<int, maxCameras * 49> crowd{};
		uint32_t seen = 0;
		for (size_t i = 0; i < count; i++)
		{
			crowd[pulls[i].cell]++;
			seen |= 1u << pulls[i].station;
		}
		if (std::popcount(seen) < slipStations)
			return {};
		const double hold[4] = { 1 / (slipYaw * slipYaw), 1 / (slipPlace * slipPlace), 1 / (slipPlace * slipPlace), 1 / (slipPlace * slipPlace) };
		double x[4] = {}, before = 0, after = 0;
		for (int round = 0; round < slipRounds; round++)
		{
			double a[4][5] = {}, cost = 0;
			for (int i = 0; i < 4; i++)
			{
				a[i][i] = hold[i];
				a[i][4] = -hold[i] * x[i];
				cost += hold[i] * x[i] * x[i];
			}
			for (size_t i = 0; i < count; i++)
			{
				const Pull& p = pulls[i];
				double off[2];
				for (int k = 0; k < 2; k++)
					off[k] = p.off[k] + p.slope[k][0] * x[0] + p.slope[k][1] * x[1] + p.slope[k][2] * x[2] + p.slope[k][3] * x[3];
				const double single = p.noise + slipLens * slipLens, shared = p.noise + crowd[p.cell] * slipLens * slipLens;
				const double strain = 1 + (off[0] * off[0] + off[1] * off[1]) / single / 6, weight = 1 / (strain * shared);
				cost += 6 * std::log(strain) * single / shared;
				for (int k = 0; k < 2; k++)
					for (int m = 0; m < 4; m++)
					{
						for (int n = 0; n < 4; n++)
							a[m][n] += weight * p.slope[k][m] * p.slope[k][n];
						a[m][4] -= weight * p.slope[k][m] * off[k];
					}
			}
			if (round == 0)
				before = cost;
			after = cost;
			if (round + 1 == slipRounds)
				break;
			for (int m = 0; m < 4; m++)
				for (int n = m + 1; n < 4; n++)
				{
					const double f = a[n][m] / a[m][m];
					for (int i = m; i < 5; i++)
						a[n][i] -= f * a[m][i];
				}
			for (int m = 3; m >= 0; m--)
			{
				for (int n = m + 1; n < 4; n++)
					a[m][4] -= a[m][n] * a[n][4];
				a[m][4] /= a[m][m];
				x[m] += a[m][4];
			}
		}
		return { before - after, x[0], { x[1], x[2], x[3] } };
	}

	void Solver::Core::catchSlip()
	{
		if (!profile.followSlips || !aligned || sights.empty() || heads.empty() || current.nodes.empty())
			return;
		const std::vector<Pull> pulls = recentPulls();
		Slip best;
		best.gain = slipGain;
		double since = 0;
		bool slipped = false;
		for (size_t n = slipHits; n <= pulls.size(); n++)
		{
			if (n < pulls.size() && pulls[n].time > pulls[n - 1].time - 0.05)
				continue;
			const Slip s = slipOf(pulls, n);
			if (!(s.gain > best.gain) || (length(s.place) < slipMove && std::fabs(s.yaw) < slipMove / 2))
				continue;
			best = s;
			since = pulls[n - 1].time - 0.02;
			slipped = true;
		}
		if (!slipped)
			return;
		const Matrix turn = yawMatrix(best.yaw);
		const Vector head = searchHead();
		moveHeadset({ quaternionOf(turn), head + best.place - turn * head }, since);
		addBreak(since, slipYaw, slipPlace);
		undo.time = -1e300;
	}

	void Solver::Core::uncertainJump(const Relation& jump, double sigmaYaw, double sigmaPlace)
	{
		const double time = heads.empty() ? now : heads.back().time;
		const Vector head = searchHead();
		if (time - undo.time < undoTime)
		{
			const Matrix again = matrixOf(jump.rotation) * matrixOf(undo.jump.rotation);
			const Vector before = matrixOf(undo.back.rotation) * head + undo.back.translation;
			const Vector away = matrixOf(jump.rotation) * head + jump.translation - before;
			if (length(turnOf(again)) < undoYaw && length(away) < undoPlace)
			{
				moveHeadset(undo.back);
				current.breaks = undo.breaks;
				loose = undo.loose;
				sigmaHand = undo.sigmaHand;
				sigmaFoot = undo.sigmaFoot;
				undo.time = -1e300;
				return;
			}
		}
		const Matrix back = transposed(matrixOf(jump.rotation));
		undo = { time, jump, { quaternionOf(back), back * jump.translation * -1.0 }, current.breaks, loose, sigmaHand, sigmaFoot };
		moveHeadset(jump);
		if (sights.empty())
			return;
		if (!current.breaks.empty() && std::none_of(sights.begin(), sights.end(), [&](const Sight& s) { return s.time > current.breaks.back().time; }))
		{
			Break& last = current.breaks.back();
			last.time = time;
			last.sigmaYaw = std::hypot(last.sigmaYaw, sigmaYaw);
			last.sigmaPlace = std::hypot(last.sigmaPlace, sigmaPlace);
		}
		else
			addBreak(time, sigmaYaw, sigmaPlace);
		loose =std::min(looseMost, loose + 2 * (sigmaYaw + 0.5 * sigmaPlace));
		sigmaHand = std::sqrt(sigmaHand * sigmaHand + sigmaPlace * sigmaPlace + 0.36 * sigmaYaw * sigmaYaw);
		sigmaFoot = std::hypot(sigmaFoot, sigmaPlace);
		quiet = 0;
		nextRefresh = now + 1;
	}

	void Solver::Core::tidyBreaks()
	{
		std::erase_if(current.breaks, [&](const Break& b) { return sights.empty() || sights.front().time > b.time; });
	}

	bool Solver::Core::recognised(const Sight& s, int k) const
	{
		if (places[k].flash)
			return true;
		if (!rhythm.channel[k] || rhythm.hits[k] < 3)
			return !rhythm.channel[k] && rhythm.count[k] == 0;
		return inPeak(beatOf(s.headset - rhythm.origin, inStation(current, s, k), 0, false), turnRate(channelTicks[rhythm.channel[k] - 1], rhythm.rate), rhythm.peak[k], 3);
	}

	void Solver::Core::moveLighthouse(const Matrix& rotation, const Vector& translation)
	{
		auto moveTilt = [&](double& x, double& z)
		{
			double turn;
			Matrix tilt;
			splitYaw(turnBy({ x, 0, z }) * transposed(rotation), turn, tilt);
			Vector v = turnOf(tilt);
			x = v.x;
			z = v.z;
			return turn;
		};
		moveTilt(tiltX, tiltZ);
		moveTilt(settledTiltX, settledTiltZ);
		double leanX = 0, leanZ = 0;
		moveTilt(leanX, leanZ);
		const bool strange = std::hypot(leanX, leanZ) > profile.strangeTilt;
		if (strange || std::hypot(tiltX, tiltZ) > profile.strangeTilt || std::hypot(settledTiltX, settledTiltZ) > profile.strangeTilt)
		{
			tiltX = tiltZ = settledTiltX = settledTiltZ = 0;
			tiltSigma = profile.widestTilt;
			settledTilt = false;
		}
		auto moveEstimate = [&](Estimate& e)
		{
			if (e.nodes.empty())
				return;
			double turn = moveTilt(e.tiltX, e.tiltZ);
			for (Node& n : e.nodes)
				n.yaw += turn;
			e.pivot = rotation * e.pivot + translation;
			for (Vector& s : e.shift)
				s = rotation * s;
		};
		moveEstimate(current);
		moveEstimate(former);
		agreed = {};
		earlier.clear();
		if (!strange)
		{
			moveEstimate(saved);
			moveEstimate(known);
		}
		devices.clear();
		if (aligned)
			announce = immediate = true;
	}

	Prior Solver::Core::prior() const
	{
		Prior p;
		p.turn = constants.turn;
		p.turnSigma = constants.turnSigma;
		p.head = constants.head;
		p.headSigma = constants.headSigma;
		p.delay = constants.delay;
		p.delaySigma = constants.delaySigma;
		p.logScale = std::log(constants.scale);
		p.scaleSigma = constants.scaleSigma;
		p.spotNoise = profile.spotNoise;
		p.lensNoise = profile.lensNoise;
		p.tiltX = tiltX;
		p.tiltZ = tiltZ;
		p.tiltSigma = tiltSigma;
		if (returned && now - knownSince < firmTime)
		{
			p.scaleSigma = std::min(p.scaleSigma, firmScale);
			p.tiltSigma = std::min(p.tiltSigma, firmTilt);
			p.turnSigma = p.turnSigma * firmShare;
			p.headSigma = p.headSigma * firmShare;
			p.delaySigma *= firmShare;
		}
		return p;
	}

	bool Solver::Core::poseAt(double time, Quaternion& rotation, Vector& position) const
	{
		if (heads.size() < 2 || !(time >= heads.front().time) || time > heads.back().time)
			return false;
		auto next = std::upper_bound(heads.begin(), heads.end(), time, [](double t, const HeadPose& h) { return t < h.time; });
		if (next == heads.end())
			--next;
		if (next == heads.begin())
			++next;
		const HeadPose& a = *(next - 1);
		const HeadPose& b = *next;
		if (b.time - a.time > 0.1)
			return false;
		double f = (time - a.time) / (b.time - a.time);
		rotation = between(a.rotation, b.rotation, f);
		position = a.position + (b.position - a.position) * f;
		return true;
	}

	void Solver::Core::undoForecast(HeadPose& h, const HeadPose* last) const
	{
		h.rotation = h.sentRotation;
		h.position = h.sentPosition;
		if (!last || forecast < 0.001)
			return;
		const double since = h.time - last->time;
		if (!(since > 0 && since <= 0.1))
			return;
		const double keep = std::exp(-since / forecast), ahead = forecast / since;
		auto steady = [&](double sent, double before, double was)
		{
			const double step = (sent - before) * ahead;
			return sent - step + (was - before + step) * keep;
		};
		const Quaternion& a = last->sentRotation;
		const Quaternion& b = h.sentRotation;
		const Quaternion& c = last->rotation;
		auto sign = [&](const Quaternion& q) { return q.w * b.w + q.x * b.x + q.y * b.y + q.z * b.z < 0 ? -1.0 : 1.0; };
		const double sa = sign(a), sc = sign(c);
		Quaternion q = { steady(b.w, sa * a.w, sc * c.w), steady(b.x, sa * a.x, sc * c.x), steady(b.y, sa * a.y, sc * c.y), steady(b.z, sa * a.z, sc * c.z) };
		if (!normalise(q))
			return;
		h.rotation = q;
		h.position = { steady(h.sentPosition.x, last->sentPosition.x, last->position.x), steady(h.sentPosition.y, last->sentPosition.y, last->position.y), steady(h.sentPosition.z, last->sentPosition.z, last->position.z) };
	}

	void Solver::Core::setForecast(double value)
	{
		forecast = value;
		bend = {};
		for (size_t i = 0; i < heads.size(); i++)
			undoForecast(heads[i], i ? &heads[i - 1] : nullptr);
	}

	void Solver::Core::learnForecast()
	{
		for (double* v : { &bend.speed, &bend.both, &bend.turn, &bend.speedMiss, &bend.turnMiss, &bend.miss, &bend.count })
			*v *= 0.97;
		const double reach = 0.034;
		for (size_t i = 0; i < batch.size(); i++)
		{
			const Sight& s = batch[i];
			Quaternion q, before, after;
			Vector p, from, to, origin, direction;
			if (s.time <= forecastSeen || owner[i] < 0 || !inside[i] || !places[owner[i]].used() || !poseAt(s.time, q, p) || !poseAt(s.time - reach, before, from) || !poseAt(s.time + reach, after, to))
				continue;
			const Matrix middle = matrixOf(q);
			const Vector turning = (turnOf(matrixOf(after) * transposed(middle)) - turnOf(middle * transposed(matrixOf(before)))) * (1 / (reach * reach));
			const Vector pushing = (to + from - p * 2.0) * (1 / (reach * reach));
			current.ray(s, origin, direction);
			const size_t k = static_cast<size_t>(owner[i]);
			Vector u = current.inHeadset(places[k].position + (k < current.shift.size() ? current.shift[k] : Vector{}), s.time) - origin;
			const double d = length(u);
			if (d < 0.4 || d > 8)
				continue;
			u = u * (1 / d);
			auto side = [&](const Vector& v) { return v - u * dot(v, u); };
			const Vector off = side(direction), speed = side(cross(s.turnRate, direction) + s.velocity * (1 / d)), turn = side(cross(turning, direction) + pushing * (1 / d));
			const double weight = 1 / (0.09 * degree * degree + dot(off, off));
			bend.speed += weight * dot(speed, speed);
			bend.both += weight * dot(speed, turn);
			bend.turn += weight * dot(turn, turn);
			bend.speedMiss -= weight * dot(speed, off);
			bend.turnMiss -= weight * dot(turn, off);
			bend.miss += weight * dot(off, off);
			bend.count++;
		}
		forecastSeen = refreshEnd;
		const double determinant = bend.speed * bend.turn - bend.both * bend.both;
		if (bend.count < 100 || !(determinant > 1e-9 * bend.speed * bend.turn))
			return;
		const double change = (bend.speed * bend.turnMiss - bend.both * bend.speedMiss) / determinant;
		const double sigma = 2 * std::sqrt(0.5 * bend.miss / bend.count * bend.speed / determinant);
		if (sigma > forecastSigma || std::fabs(change) < 3 * sigma)
			return;
		const double wanted = std::sqrt(std::clamp(forecast * forecast + forecastGain * change, 0.0, mostForecast * mostForecast));
		if (std::fabs(wanted - forecast) < leastForecastStep)
			return;
		setForecast(std::clamp(wanted, forecast - forecastStep, forecast + forecastStep));
	}

	bool Solver::Core::rayAt(const LensTable& lens, double x, double y, Vector& ray) const
	{
		if (!(x >= 0 && y >= 0 && x <= lens.width - 1 && y <= lens.height - 1))
			return false;
		double gx = x * (lensGrid - 1) / (lens.width - 1), gy = y * (lensGrid - 1) / (lens.height - 1);
		int ix = std::min(lensGrid - 2, static_cast<int>(gx)), iy = std::min(lensGrid - 2, static_cast<int>(gy));
		double fx = gx - ix, fy = gy - iy, angle[2];
		const float* corner = &lens.angle[2 * (static_cast<size_t>(iy) * lensGrid + ix)];
		for (int i = 0; i < 2; i++)
			angle[i] = (corner[i] * (1 - fx) + corner[2 + i] * fx) * (1 - fy) + (corner[2 * lensGrid + i] * (1 - fx) + corner[2 * lensGrid + 2 + i] * fx) * fy;
		double off = std::hypot(angle[0], angle[1]), side = off > 1e-9 ? std::sin(off) / off : 1.0;
		if (!(off < 1.6))
			return false;
		ray = lens.rotation * Vector{ angle[0] * side, angle[1] * side, std::cos(off) };
		return true;
	}

	void Solver::Core::drain()
	{
		if (!clockReady || heads.empty())
			return;
		int taken = 0;
		for (size_t i = 0; i < waiting.size() && taken < framesPerStep;)
		{
			WaitingFrame& f = waiting[i];
			f.time = clock.pcSeconds + static_cast<double>(f.middleNs - clock.headsetNs) * 1e-9 * (1 + clock.drift) - (aligned ? current.delay : constants.delay) + forecast;
			bool lateFrame = !(f.time > now - 10 && f.time < now + 1);
			if (!lateFrame && f.time + 0.02 > heads.back().time)
			{
				i++;
				continue;
			}
			if (!lateFrame)
				takeShot(f);
			taken++;
			waiting.erase(waiting.begin() + static_cast<std::ptrdiff_t>(i));
		}
	}

	void Solver::Core::takeShot(const WaitingFrame& frame)
	{
		const LensTable& lens = lensTables[frame.slot];
		if (!lens.ready)
			return;
		Shot shot;
		shot.time = frame.time;
		Quaternion q, before, after;
		Vector p, from, to;
		const double reach = 0.017;
		if (poseAt(frame.time, q, p) && poseAt(frame.time - reach, before, from) && poseAt(frame.time + reach, after, to))
		{
			Sight s;
			s.time = frame.time;
			s.headset = static_cast<double>(frame.middleNs - referenceNs) * 1e-9;
			s.base = aligned ? current.delay : constants.delay;
			s.rotation = matrixOf(q);
			s.position = p;
			s.turnRate = turnOf(matrixOf(after) * transposed(matrixOf(before))) * (0.5 / reach);
			s.velocity = (to - from) * (0.5 / reach);
			s.speed = length(s.turnRate);
			s.lens = lens.position;
			Matrix turned = turnBy(aligned ? current.turn : constants.turn);
			for (const Spot& spot : frame.spots)
			{
				if (!rayAt(lens, spot.x, spot.y, s.ray))
					continue;
				s.direction = s.rotation * (turned * s.ray);
				s.origin = p + s.rotation * (s.lens - (aligned ? current.head : constants.head));
				s.evidence = spot.area > profile.sweepArea && !flashes() ? -2.5 : 0.5;
				s.area = spot.area;
				s.flux = static_cast<float>(spot.flux);
				s.cell = frame.slot * 49 + std::clamp(static_cast<int>(spot.y * 7 / lens.height), 0, 6) * 7 + std::clamp(static_cast<int>(spot.x * 7 / lens.width), 0, 6);
				shot.sights.push_back(s);
			}
		}
		if (aligned)
			watchVisibility(shot, frame.slot);
		crowd += 0.004 * (static_cast<double>(frame.spots.size()) - crowd);
		std::deque<Shot>& ring = rings[frame.slot];
		ring.push_back(std::move(shot));
		if (ring.size() > static_cast<size_t>(ringSize + (profile.glowBeside > 0 ? ringBefore : 0)))
			ring.pop_front();
		judgeShot(frame.slot);
	}

	void Solver::Core::watchVisibility(const Shot& shot, int slot)
	{
		Quaternion q;
		Vector p;
		if (!poseAt(shot.time, q, p))
			return;
		Matrix r = matrixOf(q) * turnBy(current.turn);
		Vector optical = r * lensTables[slot].rotation.column(2);
		Node n = current.at(shot.time);
		Matrix turned = yawMatrix(n.yaw) * current.tilt();
		double s = std::exp(current.logScale);
		for (size_t k = 0; k < places.size(); k++)
		{
			Vector u = n.place + turned * (places[k].position - current.pivot) * s - p;
			double d = length(u);
			if (d < 0.5 || d > 7 || dot(u, optical) < 0.5 * d || dot(turned * places[k].rotation.column(2), u) < 0.35 * d)
				continue;
			places[k].expected += sightingShare;
			if (!places[k].used())
				continue;
			expectedAll += sightingShare;
			quiet += sightingShare * std::clamp(recognisedAll / expectedAll, 0.15, 1.2);
		}
	}

	bool Solver::Core::besideLaser(const std::deque<Shot>& ring, const Sight& s) const
	{
		for (const Shot& other : ring)
			for (const Sight& o : other.sights)
				if (o.flux > profile.glowBeside * s.flux && dot(o.direction, s.direction) > std::cos(std::min(4.0 * degree, 0.7 * degree + length(o.position - s.position) / 1.2)))
					return true;
		return false;
	}

	void Solver::Core::judgeShot(int slot)
	{
		std::deque<Shot>& ring = rings[slot];
		if (ring.size() < static_cast<size_t>(ringMiddle) + 1)
			return;
		const size_t middle = ring.size() - 1 - ringMiddle, first = ring.size() - std::min(ring.size(), static_cast<size_t>(ringSize));
		const bool halo = profile.glowBeside > 0 && !flashes();
		Shot& shot = ring[middle];
		std::vector<const Sight*> fresh;
		for (Sight& s : shot.sights)
		{
			if (halo && besideLaser(ring, s))
				continue;
			int looked = 0, seen = 0;
			double moved = length(s.velocity);
			for (size_t j = first; j < ring.size(); j++)
			{
				if (j == middle)
					continue;
				double tolerance = std::min(4.0 * degree, 0.7 * degree + moved * std::fabs(ring[j].time - shot.time) / 1.2);
				double least = std::cos(tolerance);
				looked++;
				for (const Sight& o : ring[j].sights)
				{
					if (dot(o.direction, s.direction) > least && !(halo && s.flux > profile.glowBeside * o.flux))
					{
						seen++;
						break;
					}
				}
			}
			double steady = std::lgamma(looked + 1.0) - std::lgamma(seen + 1.0) - std::lgamma(looked - seen + 1.0) + seen * std::log(0.03) + (looked - seen) * std::log(0.97);
			if (flashes())
				s.evidence -= seen > mostSteady * looked ? 5.0 : 0.0;
			else if (seen > profile.steadyShare * looked || steady + std::log(looked + 1.0) > 0)
				s.evidence += steady + std::log(looked + 1.0);
			if (s.evidence > keepEvidence)
				fresh.push_back(&s);
		}
		if (fresh.empty() || fresh.size() > static_cast<size_t>(maxSightsPerFrame))
			return;
		for (const Sight* f : fresh)
		{
			Sight s = *f;
			s.serial = nextSerial++;
			for (auto it = sights.rbegin(); it != sights.rend() && it - sights.rbegin() < 16; ++it)
				if (it->cell / 49 != slot && std::fabs(it->headset - s.headset) < 0.002 && dot(it->direction, s.direction) > 0.9986)
					s.twin = true;
			if (aligned && s.evidence > goodEvidence)
			{
				double angle;
				int k = nearest(current, s, fitGate + loose, angle);
				if (k >= 0 && recognised(s, k))
				{
					places[k].lastSight = std::max(places[k].lastSight, s.time);
					places[k].expected = 0;
					if (places[k].used())
					{
						lastSight = std::max(lastSight, s.time);
						recognisedAll += !s.twin;
						quiet = 0;
					}
				}
			}
			sights.push_back(s);
		}
		while (sights.size() > static_cast<size_t>(maxSights) || sights.front().time < sights.back().time - windowLength)
		{
			sights.pop_front();
			forgotten = true;
		}
	}

	double Solver::Core::angleTo(const Estimate& e, const Node& node, const Matrix& turned, const Vector& origin, const Vector& direction, int k) const
	{
		Vector shift = k < static_cast<int>(e.shift.size()) ? e.shift[k] : Vector{};
		Vector u = node.place + turned * (places[k].position + shift - e.pivot) * std::exp(e.logScale) - origin;
		double d = length(u);
		if (!(d > 0.05) || d > 8 || dot(u, direction) < 0.9 * d || dot(turned * places[k].rotation.column(2), u) < 0.2 * d)
			return 9;
		return length(cross(u, direction)) / d;
	}

	int Solver::Core::nearest(const Estimate& e, const Sight& s, double gate, double& angle) const
	{
		Vector origin, direction;
		e.ray(s, origin, direction);
		Node node = e.at(s.time);
		Matrix turned = yawMatrix(node.yaw) * e.tilt();
		int best = -1;
		angle = gate;
		for (int k = 0; k < static_cast<int>(places.size()); k++)
		{
			double a = angleTo(e, node, turned, origin, direction, k);
			if (a < angle)
			{
				angle = a;
				best = k;
			}
		}
		return best;
	}

	Vector Solver::Core::inStation(const Estimate& e, const Sight& s, int k) const
	{
		Vector origin, direction;
		e.ray(s, origin, direction);
		return untwist(places[k].rotation, untwist(yawMatrix(e.at(s.time).yaw) * e.tilt(), direction * -1.0));
	}

	std::vector<int> Solver::Core::choices(int k, Labels labels) const
	{
		const int own = places[k].channel ? places[k].channel : places[k].found;
		if (own && labels == Labels::Given)
			return { own };
		std::array<bool, maxStations + 1> taken{};
		for (const Place& p : places)
			taken[p.channel ? p.channel : p.found] = true;
		std::vector<int> list;
		for (int c = 1; c <= maxStations; c++)
			if (taken[c] == (own != 0))
				list.push_back(c);
		return list;
	}

	Rhythm Solver::Core::rhythmOf(const Estimate& e, const std::vector<Sight>& list, const std::vector<int>& owners, double centreRate, double window, Labels labels, std::vector<char>* inPeaks) const
	{
		Rhythm out;
		const int stations = static_cast<int>(places.size());
		if (inPeaks)
			inPeaks->assign(list.size(), 0);
		double first = 1e300, last = -1e300;
		for (size_t i = 0; i < list.size(); i++)
		{
			if (owners[i] < 0)
				continue;
			first = std::min(first, list[i].headset);
			last = std::max(last, list[i].headset);
		}
		if (last < first)
			return out;
		out.origin = first;
		std::vector<std::vector<Beat>> beats(stations);
		std::vector<int> count(stations);
		for (size_t i = 0; i < list.size(); i++)
		{
			const int k = owners[i];
			if (k < 0)
				continue;
			beats[k].push_back(beatOf(list[i].headset - first, inStation(e, list[i], k), static_cast<int>(i), list[i].twin));
			count[k] += !list[i].twin;
		}
		std::vector<std::vector<int>> options(stations);
		int unknown = 0;
		for (int k = 0; k < stations; k++)
		{
			out.count[k] = count[k];
			if (count[k] > 0 && !places[k].flash && (places[k].ticks() || unknown++ < 4))
				options[k] = choices(k, labels);
		}
		out.step = 0.0076 / (std::max(1.0, last - first) / 0.0195) / ppm;
		const int half = std::min(600, static_cast<int>(window / out.step));
		double best = -1e300;
		for (int i = -half; i <= half; i++)
		{
			const double r = centreRate + out.step * i, away = out.step * i / (0.5 * window);
			double total = -0.5 * away * away;
			std::array<double, maxStations> station{};
			std::array<int, maxStations> channel{};
			for (int k = 0; k < stations; k++)
			{
				station[k] = options[k].empty() ? 0 : -1e300;
				for (int c : options[k])
				{
					double score = rhythmScore(findPeak(beats[k], turnRate(channelTicks[c - 1], r)).count, count[k]) - std::log(static_cast<double>(options[k].size()));
					if (score <= station[k])
						continue;
					station[k] = score;
					channel[k] = c;
				}
				total += std::max(0.0, station[k]);
			}
			if (total <= best)
				continue;
			best = total;
			out.rate = r;
			out.station = station;
			out.channel = channel;
		}
		const bool rotors = std::any_of(options.begin(), options.end(), [](const std::vector<int>& o) { return !o.empty(); });
		out.score = rotors ? best - std::log(std::max(1.0, half * 0.5)) : 0;
		if (flashes())
		{
			flashRhythm(e, list, owners, std::max(1.0, last - first), out, inPeaks);
			if (inPeaks)
				for (size_t i = 0; i < list.size(); i++)
					if (owners[i] >= 0 && places[owners[i]].flash)
						(*inPeaks)[i] = 1;
		}
		for (int k = 0; k < stations; k++)
		{
			if (!out.channel[k])
				continue;
			double turns = turnRate(channelTicks[out.channel[k] - 1], out.rate);
			Peak peak = findPeak(beats[k], turns);
			out.hits[k] = std::min(peak.count, count[k]);
			out.peak[k] = peak;
			if (inPeaks)
				for (const Beat& b : beats[k])
					(*inPeaks)[b.source] = inPeak(b, turns, peak);
		}
		return out;
	}

	void Solver::Core::flashRhythm(const Estimate& e, const std::vector<Sight>& list, const std::vector<int>& owners, double span, Rhythm& out, std::vector<char>* inPeaks) const
	{
		struct Light
		{
			int station;
			std::vector<double> all, big;
		};
		if (&list == &snapshot && sights.size() > snapshot.size())
		{
			// the search only looks at a part of the sights, there are not enough flashes in it
			std::vector<Sight> every;
			for (const Sight& s : sights)
				if (s.time >= snapshot.front().time && s.time <= snapshot.back().time && s.evidence > goodEvidence)
					every.push_back(s);
			std::vector<int> whose(every.size());
			double angle;
			for (size_t i = 0; i < every.size(); i++)
				whose[i] = nearest(e, every[i], 1.2 * degree, angle);
			return flashRhythm(e, every, whose, span, out, nullptr);
		}
		std::vector<Light> lights;
		for (int k = 0; k < static_cast<int>(places.size()); k++)
		{
			if (!places[k].flash || !out.count[k])
				continue;
			// how big it is depends on the camera and on the distance
			Light light{ k, {}, {} };
			for (int slot = 0; slot < maxCameras; slot++)
			{
				std::vector<float> areas;
				for (size_t i = 0; i < list.size(); i++)
					if (owners[i] == k && list[i].cell / 49 == slot)
						areas.push_back(list[i].area);
				if (areas.empty())
					continue;
				std::nth_element(areas.begin(), areas.begin() + static_cast<std::ptrdiff_t>(areas.size() / 2), areas.end());
				const double usual = std::max(6.0f, areas[areas.size() / 2]);
				for (size_t i = 0; i < list.size(); i++)
				{
					if (owners[i] != k || list[i].cell / 49 != slot || list[i].twin)
						continue;
					light.all.push_back(list[i].headset - out.origin);
					if (list[i].area > flashGrowth * usual)
						light.big.push_back(list[i].headset - out.origin);
				}
			}
			lights.push_back(std::move(light));
		}
		const double width = flashWidth(), step = std::max(0.25 * width / (120.0 * span) / ppm, 0.05);
		const int half = static_cast<int>(flashRate / step);
		constexpr int bins = 60;
		const int wide = std::max(1, static_cast<int>(std::ceil(width * bins)));
		double best = 0;
		for (int i = -half; i <= half; i++)
		{
			const double r = step * i;
			// the flashes of all stations are less than a tenth of a turn apart, so one window is enough
			std::vector<std::array<int, 2 * bins>> all(lights.size()), big(lights.size());
			for (size_t l = 0; l < lights.size(); l++)
			{
				all[l].fill(0);
				big[l].fill(0);
				for (double t : lights[l].big)
					big[l][std::min(bins - 1, static_cast<int>(flashPhase(t, r) * bins))]++;
				for (double t : lights[l].all)
					all[l][std::min(bins - 1, static_cast<int>(flashPhase(t, r) * bins))]++;
				std::copy_n(all[l].begin(), bins, all[l].begin() + bins);
				std::copy_n(big[l].begin(), bins, big[l].begin() + bins);
			}
			for (int b = 0; b < bins; b++)
			{
				double total = 0;
				std::array<double, maxStations> score{};
				std::array<int, maxStations> hits{};
				for (size_t l = 0; l < lights.size(); l++)
				{
					const int in = std::accumulate(big[l].begin() + b, big[l].begin() + b + wide, 0);
					const int usual = std::accumulate(all[l].begin() + b, all[l].begin() + b + wide, 0);
					hits[l] = in;
					// the pictures come at a few phases only, so the window may hold more of them than its width says
					score[l] = flashScore(in, static_cast<int>(lights[l].big.size()), std::max(width, static_cast<double>(usual) / static_cast<double>(lights[l].all.size())));
					total += std::max(0.0, score[l]);
				}
				if (total <= best)
					continue;
				best = total;
				for (size_t l = 0; l < lights.size(); l++)
				{
					out.station[lights[l].station] = score[l];
					out.hits[lights[l].station] = hits[l];
				}
			}
		}
		// what was tried, at every phase and rate
		out.score += std::max(0.0, best - std::log(std::max(1.0, 0.5 * half) / width));
	}

	double Solver::Core::coherent(const Estimate* e, const std::vector<const Sight*>& list, int k, double centreRate, double window, int yaws, int& hits) const
	{
		hits = 0;
		const int ticks = places[k].flash ? 0 : places[k].ticks();
		if (!ticks || list.size() < 4)
			return 0;
		double first = 1e300, last = -1e300;
		for (const Sight* s : list)
		{
			first = std::min(first, s->headset);
			last = std::max(last, s->headset);
		}
		const double step = 0.0076 / (std::max(1.0, last - first) / 0.0195) / ppm;
		const int half = std::max(1, std::min(600, static_cast<int>(window / step)));
		std::vector<Beat> beats(list.size());
		int echo = 0;
		for (int y = 0; y < yaws; y++)
		{
			Matrix face = yawMatrix(2 * pi * y / yaws) * (e ? e->tilt() : Matrix{}) * places[k].rotation;
			for (size_t i = 0; i < list.size(); i++)
				beats[i] = beatOf(list[i]->headset - first, untwist(face, list[i]->direction * -1.0), static_cast<int>(i), false);
			for (int i = -half; i <= half; i++)
			{
				const double r = centreRate + step * i;
				hits = std::max(hits, findPeak(beats, turnRate(ticks, r)).count);
				echo = std::max({ echo, findPeak(beats, turnRate(ticks - 1000, r)).count, findPeak(beats, turnRate(ticks + 1000, r)).count });
			}
		}
		const double trials = 130.0 * yaws * (2 * half + 1);
		const int count = static_cast<int>(list.size());
		return chanceScore(hits, count, trials) - std::max(0.0, chanceScore(echo, count, trials));
	}

	void Solver::Core::judge(const Estimate& e, const std::vector<Sight>& list, const std::vector<int>& owners, const std::vector<char>& inPeaks, double newerThan, const Rhythm& given, Verdict& out) const
	{
		out = {};
		std::vector<const Sight*> strangers;
		for (size_t i = 0; i < list.size(); i++)
		{
			const Sight& s = list[i];
			if (s.time < newerThan || s.twin)
				continue;
			if (owners[i] >= 0)
				out.explained[owners[i]] += inPeaks[i] != 0;
			else if (owners[i] == -1 && s.evidence > goodEvidence)
				strangers.push_back(&s);
		}
		if (strangers.size() > static_cast<size_t>(maxSearchSights))
			strangers.erase(strangers.begin(), strangers.end() - maxSearchSights);
		const Rhythm free = rhythmOf(e, list, owners, given.rate, 1.5 * given.step, Labels::Free, nullptr);
		for (int k = 0; k < static_cast<int>(places.size()); k++)
		{
			int hits;
			double score = coherent(&e, strangers, k, given.rate, 0, 12, hits);
			out.unexplained[k] = score > 6 && hits >= 5 ? hits : 0;
			out.misfit[k] = out.unexplained[k] > out.explained[k] || (places[k].ticks() && free.station[k] > std::max(0.0, given.station[k]) + mislabelled);
			out.misfitting += out.misfit[k];
			out.fitting += !out.misfit[k] && out.explained[k] >= 2 && given.station[k] > (places[k].flash ? -1.0 : places[k].ticks() ? 0.0 : unknownStation);
		}
	}

	void Solver::Core::beginSearch(bool watch)
	{
		watching = watch;
		searches++;
		snapshot.clear();
		const double since = std::max(now - (watch ? watchWindow : searchWindow), doubtful() ? lastSight : searchFloor);
		size_t first = sights.size(), wanted = 0;
		while (first > 0 && sights[first - 1].time > since && wanted < static_cast<size_t>(maxSearchSights))
			wanted += sights[--first].evidence > goodEvidence;
		for (size_t i = first; i < sights.size(); i++)
			if (sights[i].evidence > goodEvidence)
				snapshot.push_back(sights[i]);
		if (flashes())
		{
			// 1.0 stations are in most pictures, the last few seconds would fill it all
			snapshot.clear();
			std::vector<size_t> usable;
			for (size_t i = 0; i < sights.size(); i++)
				if (sights[i].time > std::max(since, now - flashWindow) && sights[i].evidence > goodEvidence)
					usable.push_back(i);
			const size_t take = std::min(usable.size(), static_cast<size_t>(maxSearchSights));
			for (size_t i = 0; i < take; i++)
				snapshot.push_back(sights[usable[i * usable.size() / take]]);
		}
		hypotheses.clear();
		candidates.clear();
		item = 0;
		const int n = static_cast<int>(snapshot.size()), stations = static_cast<int>(places.size());
		if (n < 6 || stations < 2 || heads.empty())
		{
			stage = Stage::Hints;
			return;
		}
		searchOrigin = searchHead();
		centre = {};
		for (const Place& p : places)
			centre = centre + p.position * (1.0 / stations);
		for (int k = 0; k < stations; k++)
		{
			Vector p = (places[k].position - centre) * constants.scale, f = places[k].rotation.column(2);
			for (int i = 0; i < 3; i++)
			{
				searchStations[k][i] = static_cast<float>(axis(p, i));
				searchFronts[k][i] = static_cast<float>(axis(f, i));
			}
		}
		dots.count = n;
		for (int i = 0; i < maxSearchSights + 4; i++)
		{
			Vector o, d;
			if (i < n)
			{
				o = snapshot[i].origin - searchOrigin;
				d = snapshot[i].direction;
			}
			dots.ox[i] = static_cast<float>(o.x);
			dots.oy[i] = static_cast<float>(o.y);
			dots.oz[i] = static_cast<float>(o.z);
			dots.dx[i] = static_cast<float>(d.x);
			dots.dy[i] = static_cast<float>(d.y);
			dots.dz[i] = static_cast<float>(d.z);
		}
		const int ordered = stations * (stations - 1);
		const long samples = static_cast<long>(pairSamples) * std::clamp(ordered / 12, 1, 3);
		pairTotal = static_cast<long>(n) * (n - 1) / 2 * ordered;
		pairDone = 0;
		pairI = 0;
		pairJ = 1;
		pairA = 0;
		pairB = 1;
		random = 88172645463325252ull + static_cast<uint64_t>(searches) * 2654435761ull;
		if (pairTotal > samples)
			pairTotal = -samples;
		stage = Stage::Pairs;
	}

	void Solver::Core::pairTry(int i, int j, int a, int b, long& tests)
	{
		const Sight& first = snapshot[i];
		const Sight& second = snapshot[j];
		if (dot(first.direction, second.direction) > 0.97)
			return;
		const bool swapped = std::fabs(first.direction.y) > std::fabs(second.direction.y);
		const Sight& p = swapped ? second : first;
		const Sight& q = swapped ? first : second;
		if (swapped)
			std::swap(a, b);
		const Vector &d1 = p.direction, &d2 = q.direction;
		if (std::fabs(d2.y) < 0.03)
			return;
		const double scale = constants.scale;
		Vector apart = (places[a].position - places[b].position) * scale, step = p.origin - q.origin;
		double k0 = (step.y - apart.y) / d2.y, k1 = d1.y / d2.y;
		double ax = step.x - k0 * d2.x, az = step.z - k0 * d2.z, bx = d1.x - k1 * d2.x, bz = d1.z - k1 * d2.z;
		double qa = bx * bx + bz * bz, qb = ax * bx + az * bz, qc = ax * ax + az * az - apart.x * apart.x - apart.z * apart.z;
		if (qa < 1e-9)
			return;
		double inner = qb * qb - qa * qc;
		if (inner < -0.05 * qa)
			return;
		double root = std::sqrt(std::max(0.0, inner));
		const int stations = static_cast<int>(places.size());
		for (int sign = -1; sign <= 1; sign += 2)
		{
			double l1 = (-qb + sign * root) / qa, l2 = k0 + k1 * l1;
			if (!(l1 > 0.4 && l2 > 0.4 && l1 < 8 && l2 < 8))
				continue;
			double yaw = wrap(std::atan2(ax + bx * l1, az + bz * l1) - std::atan2(apart.x, apart.z));
			double c = std::cos(yaw), s = std::sin(yaw);
			Vector arm = (places[a].position - centre) * scale;
			Vector place = p.origin + d1 * l1 - Vector{ c * arm.x + s * arm.z, arm.y, -s * arm.x + c * arm.z } - searchOrigin;
			const float cf = static_cast<float>(c), sf = static_cast<float>(s);
			double sum = 0, most = 0;
			for (int k = 0; k < stations; k++)
			{
				const float* v = searchStations[k];
				const float* f = searchFronts[k];
				const float at[3] = { cf * v[0] + sf * v[2] + static_cast<float>(place.x), v[1] + static_cast<float>(place.y), -sf * v[0] + cf * v[2] + static_cast<float>(place.z) };
				const float front[3] = { cf * f[0] + sf * f[2], f[1], -sf * f[0] + cf * f[2] };
				double r = std::sqrt(static_cast<double>(supporters(dots, at, front)));
				sum += r;
				most = std::max(most, r);
			}
			tests += static_cast<long>(stations) * dots.count;
			hypotheses.push_back({ static_cast<float>(1.5 * sum - 0.5 * most), static_cast<float>(yaw), place });
		}
	}

	void Solver::Core::pairStep()
	{
		const int n = static_cast<int>(snapshot.size()), stations = static_cast<int>(places.size());
		auto draw = [&](int limit)
		{
			random ^= random << 13;
			random ^= random >> 7;
			random ^= random << 17;
			return static_cast<int>(random % static_cast<uint64_t>(limit));
		};
		const bool sampled = pairTotal < 0;
		const long total = sampled ? -pairTotal : pairTotal;
		long tests = 0;
		while (pairDone < total && tests < dotTestsPerStep)
		{
			pairDone++;
			tests += 40;
			if (sampled)
			{
				int i = draw(n), j = draw(n), a = draw(stations), b = draw(stations - 1);
				if (i != j)
					pairTry(i, j, a, b >= a ? b + 1 : b, tests);
				continue;
			}
			pairTry(pairI, pairJ, pairA, pairB, tests);
			do
				pairB++;
			while (pairB == pairA);
			if (pairB < stations)
				continue;
			pairB = 0;
			if (++pairA >= stations)
			{
				pairA = 0;
				pairB = 1;
				if (++pairJ >= n)
				{
					pairI++;
					pairJ = pairI + 1;
				}
			}
		}
		if (pairDone < total)
			return;
		chooseCandidates();
		item = 0;
		stage = candidates.empty() ? Stage::Hints : Stage::Evaluate;
	}

	void Solver::Core::chooseCandidates()
	{
		auto better = [](const Hypothesis& a, const Hypothesis& b) { return a.quick > b.quick; };
		size_t kept = std::min(hypotheses.size(), static_cast<size_t>(topHypotheses));
		std::nth_element(hypotheses.begin(), hypotheses.begin() + static_cast<std::ptrdiff_t>(kept ? kept - 1 : 0), hypotheses.end(), better);
		std::sort(hypotheses.begin(), hypotheses.begin() + static_cast<std::ptrdiff_t>(kept), better);
		const Vector head = searchHead();
		std::vector<std::pair<double, Vector>> chosen;
		auto base = [&]()
		{
			Candidate c;
			c.estimate.start = snapshot.back().time;
			c.estimate.breaks = current.breaks;
			for (Break& b : c.estimate.breaks)
				b.offset = {};
			c.estimate.turn = constants.turn;
			c.estimate.head = constants.head;
			c.estimate.delay = constants.delay;
			c.estimate.logScale = std::log(constants.scale);
			c.estimate.tiltX = tiltX;
			c.estimate.tiltZ = tiltZ;
			return c;
		};
		for (size_t i = 0; i < kept && chosen.size() < static_cast<size_t>(topCandidates); i++)
		{
			const Hypothesis& h = hypotheses[i];
			Vector within = untwist(yawMatrix(h.yaw), head - searchOrigin - h.place) * (1 / constants.scale) + centre;
			bool fresh = true;
			for (const auto& c : chosen)
			{
				if (std::fabs(wrap(c.first - h.yaw)) <= 4 * degree && length(c.second - within) <= 0.3)
				{
					fresh = false;
					break;
				}
			}
			if (!fresh)
				continue;
			chosen.push_back({ h.yaw, within });
			Candidate c = base();
			c.quick = h.quick;
			c.estimate.pivot = within;
			c.estimate.nodes = { { h.yaw, head } };
			candidates.push_back(std::move(c));
		}
		auto alone = [&](const Estimate& e)
		{
			Estimate one = e;
			one.pivot = e.inLighthouse(head, now);
			one.nodes = { { e.steady(now).yaw, head } };
			one.start = snapshot.back().time;
			return one;
		};
		if (savedReady && !aligned)
		{
			Candidate c = base();
			Estimate e = alone(saved);
			c.estimate.pivot = e.pivot;
			c.estimate.nodes = e.nodes;
			c.estimate.tiltX = e.tiltX;
			c.estimate.tiltZ = e.tiltZ;
			c.origin = e.nodes[0];
			c.saved = true;
			candidates.push_back(std::move(c));
		}
		if (watching && aligned)
		{
			Candidate c;
			c.estimate = alone(current);
			c.current = true;
			candidates.push_back(std::move(c));
		}
	}

	bool Solver::Core::far(const Estimate& a, const Estimate& b, double part) const
	{
		const Vector head = searchHead();
		return std::fabs(wrap(a.at(now).yaw - b.at(now).yaw)) > 4 * degree * part || length(a.inLighthouse(head, now) - b.inLighthouse(head, now)) > 0.3 * part;
	}

	bool Solver::Core::nearDevices(const Estimate& e, double reach) const
	{
		bool any = false;
		for (const Device& d : devices)
		{
			int looked = 0, close = 0;
			for (const auto& s : d.samples)
			{
				Quaternion q;
				Vector p;
				if (!poseAt(s.first, q, p))
					continue;
				looked++;
				close += length(e.inHeadset(s.second, s.first) - p) < reach;
			}
			if (looked <= 5)
				continue;
			any = true;
			if (close > 0.8 * looked)
				return true;
		}
		return !any;
	}

	// Seen from above, a device that moves is near the head, and no device is more than a storey away. The height itself may
	// be off: Standable moves the poses of controllers by the height of the floor
	bool Solver::Core::possible(const Estimate& e) const
	{
		bool any = false, near = false;
		for (const Device& d : devices)
		{
			int looked = 0, close = 0, away = 0;
			for (const auto& s : d.samples)
			{
				Quaternion q;
				Vector p;
				if (!poseAt(s.first, q, p))
					continue;
				const Vector u = e.inHeadset(s.second, s.first) - p;
				looked++;
				close += std::hypot(u.x, u.z) < bodyReach;
				away += std::fabs(u.y) > storey;
			}
			if (looked <= 5)
				continue;
			if (2 * away > looked)
				return false;
			// one that lies on a table says nothing about where the head is
			if (now - d.moved > heldTime)
				continue;
			any = true;
			near = near || close > 0.8 * looked;
		}
		return near || !any;
	}

	void Solver::Core::evaluate(Candidate& c)
	{
		const int stations = static_cast<int>(places.size());
		std::vector<double> sigmas, misses(snapshot.size());
		for (const Place& p : places)
			sigmas.push_back(p.sigma + 0.01);
		Anchor anchor;
		anchor.active = c.saved;
		anchor.node = c.estimate.nodes[0];
		const Prior expected = prior();
		const double centreRate = constants.clockRate / ppm, window = std::clamp(2 * constants.clockRateSigma / ppm, 4.0, widestRate);
		Adjustment fit;
		auto assign = [&](double gate)
		{
			c.owner.assign(snapshot.size(), -1);
			int count = 0;
			for (size_t i = 0; i < snapshot.size(); i++)
			{
				c.owner[i] = nearest(c.estimate, snapshot[i], gate * degree, misses[i]);
				count += c.owner[i] >= 0;
			}
			return count;
		};
		auto adjust = [&](const std::vector<char>* only, const Rhythm* rhythm)
		{
			fit.terms.clear();
			for (size_t i = 0; i < snapshot.size(); i++)
				if (c.owner[i] >= 0 && (!only || ((*only)[i] && (places[c.owner[i]].flash || rhythm->possible(c.owner[i])))))
					fit.terms.push_back({ &snapshot[i], c.owner[i], 1.0, 1.0 });
			if (fit.terms.size() < 3)
				return false;
			fit.begin(c.estimate, expected, places, sigmas, anchor, clockNoise(), 5);
			while (!fit.iterate())
				;
			if (fit.good())
				c.estimate = fit.estimate;
			return fit.good();
		};
		for (double gate : { 2.0, 1.4 })
			if (assign(gate) < 3 || !adjust(nullptr, nullptr))
				return;
		std::vector<char> insideFree;
		assign(1.2);
		c.rhythm = rhythmOf(c.estimate, snapshot, c.owner, centreRate, window, Labels::Given, &c.inside);
		Rhythm free = rhythmOf(c.estimate, snapshot, c.owner, centreRate, window, Labels::Free, &insideFree);
		const bool relabelled = free.score > c.rhythm.score;
		if (!adjust(relabelled ? &insideFree : &c.inside, relabelled ? &free : &c.rhythm))
			return;
		c.hand = fit.sigma(handLever);
		c.strain = fit.strain();
		assign(1.2);
		c.rhythm = rhythmOf(c.estimate, snapshot, c.owner, centreRate, window, Labels::Given, &c.inside);
		free = rhythmOf(c.estimate, snapshot, c.owner, centreRate, window, Labels::Free, &insideFree);

		const double spread = 0.4 * degree * 0.4 * degree, unit = std::log(1 / spread);
		auto votes = [&](const Rhythm& rhythm, const std::vector<char>& inside, int& seen, int& explainedSights)
		{
			struct Cell { int key[4]; double sum; int count; };
			std::vector<Cell> cells;
			std::array<bool, maxStations> heard{};
			seen = explainedSights = 0;
			for (size_t i = 0; i < snapshot.size(); i++)
			{
				const int k = c.owner[i];
				if (k < 0 || !inside[i] || !(places[k].flash ? rhythm.station[k] > -1 : rhythm.station[k] > 0))
					continue;
				const Vector& p = snapshot[i].position;
				int key[4] = { k, static_cast<int>(std::floor(p.x / 0.2)), static_cast<int>(std::floor(p.y / 0.2)), static_cast<int>(std::floor(p.z / 0.2)) };
				auto cell = std::find_if(cells.begin(), cells.end(), [&](const Cell& o) { return std::equal(key, key + 4, o.key); });
				if (cell == cells.end())
					cell = cells.insert(cells.end(), { { key[0], key[1], key[2], key[3] }, 0.0, 0 });
				cell->sum += unit - 0.5 * misses[i] * misses[i] / spread;
				cell->count++;
				heard[k] = true;
				explainedSights += !snapshot[i].twin;
			}
			double sum = 0;
			for (const Cell& cell : cells)
				sum += cell.sum / cell.count;
			for (int k = 0; k < stations; k++)
				seen += heard[k];
			return sum;
		};
		double fixed = c.saved ? -std::log(4.0) : -2 * unit;
		fixed -= 0.5 * c.strain;
		// The flash of a 1.0 station does not say which station it is, and mirrors reflect it. What is worn or held tells them apart
		// The alignment in use still gets its score: whoever puts the headset down and walks away with a controller has not
		// made it wrong, and without a score any other place would win against it
		if (flashes() && !possible(c.estimate))
		{
			if (!c.current)
				return;
			fixed -= 8;
		}
		if (!flashes() && !nearDevices(c.estimate))
			fixed -= 8;
		int seenFree, explainedFree;
		c.bearing = votes(c.rhythm, c.inside, c.seen, c.explained);
		c.score = c.bearing + c.rhythm.score + fixed;
		c.open = votes(free, insideFree, seenFree, explainedFree) + free.score + fixed;
	}

	void Solver::Core::decide()
	{
		std::stable_sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) { return a.score > b.score; });
		Candidate& best = candidates.front();
		margin = lead = 1e9;
		if (best.score < -1e200)
			return finishSearch(false);
		bool found = false;
		for (size_t i = 1; i < candidates.size(); i++)
		{
			const Candidate& c = candidates[i];
			if (c.score < -1e200 || !far(best.estimate, c.estimate))
				continue;
			if (!found)
				margin = best.score - std::max(0.0, c.score);
			found = true;
			lead = std::min(lead, best.score - c.open);
		}
		if (best.current && lead > clearLead)
			for (int k = 0; k < static_cast<int>(places.size()); k++)
				places[k].proven = places[k].proven || (places[k].ticks() && best.rhythm.station[k] > 0);
		const double scale = std::exp(best.estimate.logScale);
		bool pass = !best.current && best.score > lockScore && margin > lockMargin && best.seen >= 2 && (best.rhythm.score > lockRhythm || (onlyFlashes() && best.seen >= 3 && std::min(margin, lead) > sureShape));
		pass = pass && scale > profile.leastScale && scale < profile.mostScale && (best.hand < lockSigma || (!aligned && best.hand < earlySigma && best.score > earlyScore && std::min(margin, lead) > earlyMargin));
		if (watching && pass)
		{
			double held = 0;
			for (const Candidate& c : candidates)
				if (c.current && c.score > -1e200)
					held = c.score;
			const double part = disagreeing() ? 0.5 : 1.0;
			pass = (doubtful() || far(best.estimate, current, part)) && best.score > held + relockLead * part;
			// All 1.0 stations look the same. With little light a wrong place wins now and then, so it has to win twice, with
			// new sights in between, against an alignment that was good for a while
			if (pass && onlyFlashes() && now - alignedSince > settledFor)
			{
				const bool again = now - rivalAt < rivalLasts && !far(best.estimate, rival);
				if (!again)
				{
					rival = best.estimate;
					rivalAt = now;
				}
				if (!again || now - rivalAt < rivalPause)
				{
					finishSearch(false);
					nextWatch = std::max(now + 1, rivalAt + rivalPause);
					return;
				}
			}
		}
		if (!pass)
			return finishSearch(false);
		item = strong = weak = 0;
		stage = best.saved ? Stage::Judge : Stage::StationTest;
	}

	bool Solver::Core::trusted(const Candidate& c) const
	{
		if (lead > clearLead)
			return true;
		if (flashes())
			return false;
		if (lead < leastLead)
			return false;
		bool proven = true;
		for (size_t k = 0; k < places.size(); k++)
			proven = proven && (places[k].proven || !(c.rhythm.station[k] > 0));
		return proven || places.size() < 3 || verdict.hits() >= patientHits;
	}

	int Solver::Core::hitsNeeded() const
	{
		const bool unknown = std::any_of(places.begin(), places.end(), [](const Place& p) { return !p.ticks(); });
		return std::max(lockHits, static_cast<int>(places.size())) * (unknown ? 3 : 1);
	}

	bool Solver::Core::stationFits(Candidate& c, int k, double& evidence)
	{
		Adjustment fit;
		std::vector<double> sigmas;
		for (const Place& p : places)
			sigmas.push_back(p.sigma);
		sigmas[k] = stationFree;
		for (size_t i = 0; i < snapshot.size(); i++)
			if (c.owner[i] >= 0)
				fit.terms.push_back({ &snapshot[i], c.owner[i], 1.0, 1.0 });
		fit.begin(c.estimate, prior(), places, sigmas, {}, clockNoise(), 8);
		while (!fit.iterate())
			;
		if (!fit.good())
			return false;
		Matrix spread, information;
		double determinant;
		fit.shiftOf(k, spread);
		double least = std::max(0.03, 1.5 * places[k].sigma);
		for (int i = 0; i < 3; i++)
			spread.m[i][i] += least * least;
		if (!inverse(spread, information, determinant) || !(determinant > 0))
			return false;
		const Vector& e = fit.estimate.shift[k];
		evidence = -0.5 * std::log(determinant) - 0.5 * dot(e, information * e) + 3 * std::log(stationFree);
		return true;
	}

	void Solver::Core::searchStep()
	{
		switch (stage)
		{
		case Stage::Pairs:
			pairStep();
			break;
		case Stage::Evaluate:
			evaluate(candidates[item]);
			if (++item >= static_cast<int>(candidates.size()))
				decide();
			break;
		case Stage::StationTest:
		{
			Candidate& best = candidates.front();
			while (item < static_cast<int>(places.size()) && std::find(best.owner.begin(), best.owner.end(), item) == best.owner.end())
				item++;
			if (item >= static_cast<int>(places.size()))
			{
				if (weak > 0 && (strong < 2 || lead < clearLead))
					return finishSearch(false);
				stage = Stage::Judge;
				break;
			}
			double evidence = -1e9;
			if (!stationFits(best, item, evidence) || evidence < 0)
				return finishSearch(false);
			if (evidence < lockStation)
				weak++;
			else
				strong++;
			if (weak > 1)
				return finishSearch(false);
			item++;
			break;
		}
		case Stage::Judge:
		{
			const Candidate& best = candidates.front();
			judge(best.estimate, snapshot, best.owner, best.inside, -1e300, best.rhythm, verdict);
			const bool agrees = verdict.lockable() && trusted(best);
			contradictions = agrees ? 0 : contradictions + 1;
			finishSearch(agrees && verdict.hits() >= hitsNeeded());
			break;
		}
		case Stage::Hints:
			hintStep();
			break;
		default:
			stage = Stage::Idle;
			break;
		}
	}

	void Solver::Core::finishSearch(bool lock)
	{
		if (!lock)
		{
			item = 0;
			stage = aligned ? Stage::Idle : Stage::Hints;
			nextWatch = now + (returned ? 3.0 : (disagreeing() ? 0.5 : 1.0) * watchPause);
			nextSearch = now + searchPause;
			return;
		}
		const Candidate& best = candidates.front();
		if (aligned)
		{
			while (!sights.empty() && sights.front().time < snapshot.front().time)
				sights.pop_front();
		}
		if (best.saved || aligned)
			forgotten = false;
		trusting = best.saved;
		if (trusting)
		{
			known = best.estimate;
			known.nodes = { best.origin };
			known.breaks.clear();
			knownSince = now;
			knownYaw = savedYaw;
			knownPlace = savedPlace;
		}
		returned = false;
		trails.clear();
		glows.clear();
		glowUntil = -1e300;
		agreed = {};
		earlier.clear();
		current = best.estimate;
		tidyBreaks();
		undo.time = -1e300;
		rhythm = best.rhythm;
		quiet = loose = 0;
		rate = best.rhythm.rate;
		rateWindow = onlyFlashes() ? widestRate : std::min(widestRate, 3 + 2 * best.rhythm.step);
		sigmaHand = best.hand;
		aligned = immediate = true;
		alignedSince = now;
		rivalAt = -1e300;
		savedReady = false;
		doubts = 0;
		lastSight = snapshot.back().time;
		for (size_t k = 0; k < places.size(); k++)
		{
			places[k].dropped = verdict.misfit[k];
			places[k].trial = false;
			places[k].explained = verdict.explained[k];
			places[k].unexplained = verdict.unexplained[k];
			places[k].expected = 0;
			places[k].proven = places[k].proven || (lead > clearLead && !verdict.misfit[k] && best.rhythm.station[k] > 0);
			if (!places[k].channel && !places[k].flash && best.rhythm.station[k] > 6)
				places[k].found = best.rhythm.channel[k];
		}
		for (size_t i = 0; i < snapshot.size(); i++)
			if (best.owner[i] >= 0)
				places[best.owner[i]].lastSight = snapshot[i].time;
		stage = Stage::Idle;
		nextRefresh = now;
		settlingUntil = now + earlyTime;
		nextWatch = now + (settling() ? 3 : 15);
		newestUsed = -1e300;
	}

	void Solver::Core::hintStep()
	{
		if (item < static_cast<int>(places.size()))
		{
			std::vector<const Sight*> list;
			for (const Sight& s : snapshot)
				if (!s.twin)
					list.push_back(&s);
			int hits;
			double score = coherent(nullptr, list, item, constants.clockRate / ppm, std::clamp(2 * constants.clockRateSigma / ppm, 4.0, widestRate), 4, hits);
			places[item].candidate = score > 6 && hits >= 5;
			if (places[item].candidate && !aligned)
				places[item].lastSight = snapshot.back().time;
			item++;
			return;
		}
		int candidatesSeen = 0;
		for (const Place& p : places)
			candidatesSeen += p.candidate;
		if (places.empty())
			hint = Hint::NoDevices;
		else if (crowd > 12)
			hint = Hint::BrightLight;
		else if (contradictions >= patientSearches)
			hint = Hint::StationsDisagree;
		else if (candidatesSeen == 1)
			hint = Hint::OneStation;
		else
			hint = Hint::LookAround;
		stage = Stage::Idle;
		nextSearch = now + searchPause;
		if (aligned)
			nextWatch = std::max(nextWatch, now + watchRetry);
	}

	void Solver::Core::beginRefresh()
	{
		nextRefresh = now + (settling() ? earlyPause : profile.followSlips ? followPause : refreshPause);
		if (explained >= 60 || now > glowUntil)
		{
			glows.clear();
			glowUntil = -1e300;
		}
		const double newest = std::max(sights.empty() ? -1e300 : sights.back().time, glows.empty() ? -1e300 : glows.back().sight.time);
		if ((sights.empty() && glows.empty()) || newest <= newestUsed)
			return;
		refreshEnd = newest;
		catchSlip();
		tidyBreaks();
		batch.assign(sights.begin(), sights.end());
		const double steady = wornSince + unsteadyTime;
		if (std::count_if(batch.begin(), batch.end(), [&](const Sight& s) { return s.time >= steady; }) >= (returned ? leastSteady : enoughSteady))
			batch.erase(std::remove_if(batch.begin(), batch.end(), [&](const Sight& s) { return s.time < steady; }), batch.end());
		glowBatch.assign(glows.begin(), glows.end());
		double first = batch.empty() ? glowBatch.front().sight.time : batch.front().time;
		int nodes = std::clamp(static_cast<int>(std::ceil((refreshEnd - first) / nodeSpacing)), 1, static_cast<int>(windowLength / nodeSpacing)) + 1;
		working = current;
		working.start = refreshEnd - (nodes - 1) * nodeSpacing;
		working.spacing = nodeSpacing;
		working.nodes.clear();
		for (int j = 0; j < nodes; j++)
			working.nodes.push_back(current.steady(working.start + j * nodeSpacing));
		working.shift.resize(places.size());
		for (size_t k = 0; k < places.size(); k++)
			if (!places[k].used())
				working.shift[k] = {};
		if (forgotten || now - knownSince > windowLength)
			trusting = false;
		hold.active = forgotten || trusting;
		hold.node = trusting ? known.nodes[0] : working.at(working.start);
		const double own = std::max(1.0, static_cast<double>(explained) / enoughSights), fading = own * own;
		hold.sigmaYaw = trusting ? knownYaw * fading : keptYaw;
		hold.sigmaPlace = trusting ? knownPlace * fading : keptPlace;
		workingRate = rate;
		workingWindow = rateWindow;
		round = 0;
		work = Work::Associate;
	}

	void Solver::Core::associate()
	{
		const double gate = fitGate + (round == 0 ? unsure() : 0), ring = gate + 2.5 * degree;
		const int stations = static_cast<int>(places.size());
		owner.assign(batch.size(), -1);
		residual.assign(batch.size(), 9.0);
		std::vector<int> around(stations), count(stations);
		int owned = 0;
		for (size_t i = 0; i < batch.size(); i++)
		{
			double angle;
			int k = nearest(working, batch[i], ring, angle);
			if (k < 0)
				continue;
			residual[i] = angle;
			if (angle > gate)
			{
				owner[i] = -2;
				around[k]++;
				continue;
			}
			owner[i] = k;
			count[k]++;
			owned += places[k].used();
		}
		if (owned < 4 && glowBatch.size() < 6)
		{
			work = Work::Idle;
			if (immediate)
				announce = true;
			nextRefresh = std::min(nextRefresh, now + 1);
			return;
		}
		if (owned < 4 || (!glowBatch.empty() && owned < 12))
		{
			inside.assign(batch.size(), 0);
			for (size_t i = 0; i < batch.size(); i++)
				inside[i] = owner[i] >= 0 && recognised(batch[i], owner[i]);
		}
		else
			rhythm = rhythmOf(working, batch, owner, workingRate, workingWindow, Labels::Given, &inside);
		workingRate = std::clamp(rhythm.rate, -widestRate, widestRate);
		if (round == 1 && !onlyFlashes())
			workingWindow = std::min(widestRate, 3 + 2 * rhythm.step);
		adjustment.terms.clear();
		std::vector<double> sigmas;
		for (const Place& p : places)
			sigmas.push_back(p.sigma);
		for (size_t i = 0; i < batch.size(); i++)
		{
			const int k = owner[i];
			if (k < 0 || !places[k].used())
				continue;
			const Sight& s = batch[i];
			double background = (around[k] + 0.3) / (pi * (ring * ring - gate * gate));
			double spread = 0.25 * degree * 0.25 * degree + s.speed * s.speed * 0.004 * 0.004;
			double fair = std::max(1.0, count[k] - background * pi * gate * gate);
			double likely = fair * std::exp(-0.5 * residual[i] * residual[i] / spread) / (2 * pi * spread);
			if (places[k].ticks())
			{
				if (!places[k].flash)
					likely *= inside[i] ? rhythmShare / rhythmChance : (1 - rhythmShare) / (1 - rhythmChance);
			}
			likely *= std::exp(s.evidence - 2.0);
			double weight = likely / (likely + background);
			if (weight > 0.01)
				adjustment.terms.push_back({ &batch[i], k, weight, 1.0 });
		}
		for (const Glow& g : glowBatch)
			for (int k = 0; k < stations; k++)
				if (places[k].id == g.station && places[k].used())
					adjustment.terms.push_back({ &g.sight, k, 0.12, 1.0 });
		adjustment.begin(working, prior(), places, sigmas, hold, clockNoise(), 5);
		work = Work::Adjust;
	}

	void Solver::Core::finishRefresh()
	{
		work = Work::Idle;
		if (!adjustment.good())
		{
			if (++doubts >= 3)
				lost();
			return;
		}
		newestUsed = refreshEnd;
		undo.time = -1e300;
		const double settledAfter = working.breaks.empty() ? -1e300 : working.breaks.back().time;
		int fresh = 0;
		for (size_t i = 0; i < batch.size(); i++)
		{
			if (owner[i] < 0 || !inside[i] || !places[owner[i]].used())
				continue;
			fresh += batch[i].time > settledAfter && !batch[i].twin;
			if (batch[i].time <= lastSight)
				continue;
			lastSight = batch[i].time;
			quiet = 0;
		}
		if (doubtful())
			return;
		if (fresh >= 4)
			loose = 0;
		const bool settlingBefore = settling();
		current = adjustment.estimate;
		if (trusting)
		{
			const Node first = current.at(current.start);
			trusting = std::fabs(wrap(first.yaw - known.nodes[0].yaw)) < 2.5 * knownYaw && length(first.place - known.nodes[0].place) < 2.5 * knownPlace;
		}
		rate = workingRate;
		rateWindow = workingWindow;
		sigmaHand = adjustment.sigma(handLever);
		sigmaFoot = adjustment.sigma(footLever);
		explained = 0;
		for (const Term& t : adjustment.terms)
			explained += t.weight > 0.5;

		std::vector<double> misses;
		std::vector<std::vector<double>> recent(places.size());
		for (size_t i = 0; i < batch.size(); i++)
		{
			double angle;
			int k = nearest(current, batch[i], 4.0 * degree, angle);
			owner[i] = k < 0 ? -1 : angle > 1.5 * degree ? -2 : k;
			if (owner[i] < 0)
				continue;
			if (inside[i])
			{
				if (places[k].used())
					misses.push_back(angle);
				if (batch[i].time > refreshEnd - judgeWindow)
					recent[k].push_back(angle);
			}
		}
		auto middle = [](std::vector<double>& v)
		{
			if (v.empty())
				return -1.0;
			std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2), v.end());
			return v[v.size() / 2];
		};
		miss = middle(misses) / degree;
		judge(current, batch, owner, inside, refreshEnd - judgeWindow, rhythm, verdict);
		int fitting = 0, misfitting = 0;
		for (int k = 0; k < static_cast<int>(places.size()); k++)
		{
			Place& p = places[k];
			p.explained = verdict.explained[k];
			p.unexplained = verdict.unexplained[k];
			if (p.used())
			{
				bool displaced = false;
				Matrix spread, information, data, own;
				double determinant;
				adjustment.shiftOf(k, spread);
				if (inverse(spread, information, determinant))
				{
					Vector pull = information * current.shift[k];
					for (int i = 0; i < 3; i++)
						information.m[i][i] += 0.01 - 1 / (p.sigma * p.sigma);
					if (inverse(information, data, determinant) && determinant > 0)
					{
						Vector offset = data * pull;
						double least = std::max(0.03, 1.5 * p.sigma);
						for (int i = 0; i < 3; i++)
							data.m[i][i] += least * least;
						if (inverse(data, own, determinant))
							displaced = length(offset) > 0.1 && dot(offset, own * offset) > 25;
					}
				}
				p.doubts = verdict.misfit[k] || displaced ? p.doubts + 1 : 0;
				if (p.doubts >= 2)
				{
					p.dropped = true;
					p.doubts = 0;
					nextRefresh = now;
				}
			}
			else if (p.explained >= 5 && p.unexplained <= p.explained / 2 && middle(recent[k]) < 0.8 * degree)
				p.trial = p.dropped = false;
			misfitting += !p.used() && (verdict.misfit[k] || p.dropped);
			fitting += p.used() && p.explained >= 2;
		}
		learnForecast();
		const double scale = std::exp(current.logScale);
		if ((misfitting > 0 && misfitting >= std::max(1, fitting) && verdict.misfitting > 0) || scale < profile.leastScale - 0.02 || scale > profile.mostScale + 0.02)
			doubts++;
		else
			doubts = 0;
		if (doubts >= 2 || (returned && std::none_of(places.begin(), places.end(), [](const Place& p) { return p.used(); })))
			return lost();
		if (doubts == 0 && fitting >= 2 && explained >= 60)
			keepLearned();
		announce = true;
		if (settlingBefore)
			immediate = true;
	}

	void Solver::Core::refreshStep()
	{
		if (work == Work::Associate)
			return associate();
		if (work == Work::Finish)
			return finishRefresh();
		const double size = adjustment.constants() + 10.0 + 3.0 * static_cast<double>(places.size());
		const double cost = static_cast<double>(adjustment.terms.size()) * 700 + size * size * size / 6;
		double spent = 0;
		while (!adjustment.iterate())
		{
			spent += cost;
			if (spent + cost > 1.5e6)
				return;
		}
		working = adjustment.estimate;
		if (round++ < (unsure() > 0 ? 2 : 1) && adjustment.good())
			work = Work::Associate;
		else
			work = Work::Finish;
	}

	void Solver::Core::lost()
	{
		searchFloor = std::clamp(lastSight, now - 60, now - 20);
		if (returned)
			rotors.clear();
		returned = false;
		clearAlignment();
		hint = Hint::StationsDisagree;
	}

	void Solver::Core::fill(Alignment& out) const
	{
		Node n = current.at(now);
		Matrix r = yawMatrix(n.yaw) * current.tilt();
		out.epoch = epoch;
		out.immediate = immediate;
		out.swift = profile.followSlips;
		out.scale = std::exp(current.logScale);
		out.headsetFromLighthouse.rotation = quaternionOf(r);
		out.headsetFromLighthouse.translation = n.place - r * current.pivot * out.scale;
		const double minutes = std::max(0.0, now - refreshEnd) / 60;
		out.sigmaHand = std::sqrt(sigmaHand * sigmaHand + minutes * (driftPlace * driftPlace + 0.36 * driftYaw * driftYaw));
		out.sigmaFoot = std::sqrt(sigmaFoot * sigmaFoot + minutes * driftPlace * driftPlace);
	}

	bool Solver::Core::step(double time, Alignment& out)
	{
		if (!std::isfinite(time) || std::fabs(time) > 1e12)
			return false;
		if (nowReady && time < now - 1)
			nextSearch = nextRefresh = nextWatch = time;
		now = time;
		nowReady = true;
		drain();
		drainGlow();
		if (!aligned && now >= nextReturn)
			returnStep();
		if (work != Work::Idle)
			refreshStep();
		else if (stage != Stage::Idle)
			searchStep();
		else if (aligned && now >= nextRefresh)
			beginRefresh();
		else if (doubtful() && now >= nextSearch && places.size() >= 2)
			beginSearch(true);
		else if (aligned && now >= nextWatch && places.size() >= 2)
			beginSearch(true);
		else if (!aligned && now >= nextSearch)
			beginSearch(false);
		if (!aligned || !announce)
			return false;
		fill(out);
		announce = immediate = false;
		return true;
	}

	Status Solver::Core::status() const
	{
		Status s;
		const bool shown = aligned && !immediate;
		if (shown)
			s.state = doubtful() || now - lastSight > holdAfter ? State::Holding : State::Aligned;
		else
			s.state = savedReady ? State::Checking : State::Searching;
		s.hint = shown && s.state == State::Aligned ? (disagreeing() ? Hint::StationsDisagree : Hint::None) : places.empty() ? Hint::NoDevices : hint;
		for (const Place& p : places)
		{
			int channel = p.channel ? p.channel : p.found;
			s.stationsKnown++;
			bool confirmed = shown && p.used() && p.lastSight > -1e200;
			s.stationsConfirmed += confirmed;
			if (p.flash)
				for (int i = maxStations; i > 0 && !channel; i--)
					channel = s.channels[i - 1].known || std::any_of(places.begin(), places.end(), [&](const Place& o) { return !o.flash && (o.channel ? o.channel : o.found) == i; }) ? 0 : i;
			if (!channel)
				continue;
			ChannelStatus& c = s.channels[channel - 1];
			c.known = true;
			c.candidate = p.candidate || (shown && p.trial);
			c.confirmed = confirmed;
			c.proven = p.proven;
			c.dropped = p.dropped;
			c.missing = shown && p.expected > 12;
			c.age = p.lastSight > -1e200 ? std::max(0.0, now - p.lastSight) : -1;
		}
		s.sightings = explained;
		s.missDegrees = shown ? miss : -1;
		s.sigmaHand = shown ? sigmaHand : -1;
		s.tiltDegrees = shown ? std::hypot(current.tiltX, current.tiltZ) / degree : 0;
		return s;
	}

	Solver::Solver() : core(std::make_unique<Core>()) {}
	Solver::~Solver() = default;

	void Solver::lenses(const Lens* list, int count)
	{
		for (LensTable& t : core->lensTables)
			t = {};
		core->clearSights();
		core->started.fill(false);
		if (!list)
			return;
		for (int i = 0, slot = 0; i < count && slot < maxCameras; i++)
		{
			const Lens& l = list[i];
			LensTable t;
			Quaternion q = l.headFromCamera.rotation;
			if (!l.angle || l.width < 2 || l.height < 2 || !normalise(q) || !plausible(l.headFromCamera.translation))
				continue;
			t.angle.assign(&l.angle[0][0], &l.angle[0][0] + 2 * lensGrid * lensGrid);
			if (!std::all_of(t.angle.begin(), t.angle.end(), [](float v) { return std::isfinite(v); }))
				continue;
			t.id = l.camera;
			t.width = l.width;
			t.height = l.height;
			t.rotation = matrixOf(q);
			t.position = l.headFromCamera.translation;
			t.ready = true;
			core->lensTables[slot++] = std::move(t);
		}
	}

	void Solver::stations(const Station* list, int count)
	{
		Core& c = *core;
		std::vector<Place> next;
		for (int i = 0; list && i < count && next.size() < static_cast<size_t>(maxStations); i++)
		{
			Quaternion q = list[i].pose.rotation;
			if (!normalise(q) || !plausible(list[i].pose.translation))
				continue;
			if (std::any_of(next.begin(), next.end(), [&](const Place& p) { return p.id == list[i].id; }))
				continue;
			Place p;
			p.id = list[i].id;
			p.channel = list[i].channel <= maxStations ? list[i].channel : 0;
			p.flash = list[i].flash;
			if (p.flash)
				p.channel = 0;
			p.rotation = matrixOf(q);
			p.position = list[i].pose.translation;
			p.proven = list[i].proven;
			p.sigma = std::isfinite(list[i].sigma) ? std::clamp(list[i].sigma, 0.001, 0.1) : 0.015;
			next.push_back(p);
		}

		std::vector<int> old(next.size(), -1);
		int common = 0, moved = 0;
		for (size_t i = 0; i < next.size(); i++)
		{
			for (size_t j = 0; j < c.places.size(); j++)
				if (c.places[j].id == next[i].id && c.places[j].channel == next[i].channel && c.places[j].flash == next[i].flash)
					old[i] = static_cast<int>(j);
			if (old[i] < 0)
				continue;
			common++;
			const Place& o = c.places[old[i]];
			moved += length(next[i].position - o.position) > 0.0005 || length(turnOf(next[i].rotation * transposed(o.rotation))) > 0.02 * degree;
		}
		if (next.size() == c.places.size() && common == static_cast<int>(next.size()) && moved == 0)
		{
			for (size_t i = 0; i < next.size(); i++)
				c.places[old[i]].sigma = std::hypot(next[i].sigma, c.places[old[i]].extra);
			return;
		}
		c.stage = Stage::Idle;
		c.work = Work::Idle;
		c.agreed = {};
		c.earlier.clear();
		c.shifts.clear();

		bool rigid = false;
		Matrix turn;
		Vector shift;
		auto off = [&](size_t i, const Matrix& byTurn, const Vector& byShift, double place, double angle)
		{
			const Place& o = c.places[old[i]];
			return length(byTurn * o.position + byShift - next[i].position) > place || length(turnOf(next[i].rotation * transposed(byTurn * o.rotation))) > angle;
		};
		if (common >= 2 && moved > 0)
		{
			auto together = [&](const Matrix& byTurn, const Vector& byShift, double place, double angle)
			{
				int same = 0;
				for (size_t i = 0; i < next.size(); i++)
					same += old[i] >= 0 && !off(i, byTurn, byShift, place, angle);
				return same;
			};
			int most = std::max(1, together(turn, shift, 0.0005, 0.02 * degree));
			for (size_t i = 0; i < next.size(); i++)
			{
				if (old[i] < 0)
					continue;
				const Place& o = c.places[old[i]];
				Matrix byTurn = next[i].rotation * transposed(o.rotation);
				Vector byShift = next[i].position - byTurn * o.position;
				int same = together(byTurn, byShift, 0.01, 0.1 * degree);
				if (same <= most || 2 * same <= common)
					continue;
				most = same;
				turn = byTurn;
				shift = byShift;
				rigid = true;
			}
			auto strain = [&](const Matrix& byTurn, const Vector& byShift)
			{
				double sum = 0;
				for (size_t i = 0; i < next.size(); i++)
				{
					if (old[i] < 0)
						continue;
					Vector d = byTurn * c.places[old[i]].position + byShift - next[i].position;
					sum += std::log(1 + dot(d, d) / (0.02 * 0.02));
				}
				return sum;
			};
			Matrix first;
			Vector lean, from, to;
			bool begun = false;
			for (size_t i = 0; i < next.size(); i++)
			{
				if (old[i] < 0)
					continue;
				const Place& o = c.places[old[i]];
				Matrix own = next[i].rotation * transposed(o.rotation);
				if (!begun)
					first = own;
				begun = true;
				lean = lean + turnOf(own * transposed(first)) * (1.0 / common);
				from = from + o.position * (1.0 / common);
				to = to + next[i].position * (1.0 / common);
			}
			Matrix middleTurn = turnBy(lean) * first;
			Vector middleShift = to - middleTurn * from;
			if (strain(middleTurn, middleShift) < strain(turn, shift) - 0.5)
			{
				turn = middleTurn;
				shift = middleShift;
				rigid = true;
			}
		}
		std::vector<int> changed;
		std::vector<Vector> restated(next.size());
		int steady = 0;
		for (size_t i = 0; i < next.size(); i++)
		{
			Place& n = next[i];
			if (old[i] < 0)
			{
				n.trial = c.aligned;
				continue;
			}
			const Place& o = c.places[old[i]];
			Place kept = o;
			kept.rotation = n.rotation;
			kept.position = n.position;
			restated[i] = turn * o.position + shift - n.position;
			const double moves = length(restated[i]);
			kept.extra = c.aligned ? (moves > 0.02 ? moves : std::max(o.extra, moves)) : 0.0;
			kept.sigma = std::hypot(n.sigma, kept.extra);
			if (off(i, turn, shift, restatedPlace, restatedTurn))
			{
				kept.extra = 0;
				kept.sigma = n.sigma;
				changed.push_back(old[i]);
				std::erase_if(c.rotors, [&](const Rotor& r) { return r.id == n.id; });
				kept.trial = c.aligned;
				kept.dropped = false;
				kept.found = 0;
				kept.proven = false;
				kept.lastSight = -1e300;
				kept.explained = kept.unexplained = 0;
				kept.expected = 0;
			}
			else
				steady += kept.used();
			n = kept;
		}
		if (!c.aligned)
		{
			c.places = std::move(next);
			if (rigid)
				c.moveLighthouse(turn, shift);
			c.nextSearch = c.now;
			return;
		}
		Estimate before = c.current;
		if (rigid)
			c.moveLighthouse(turn, shift);
		if (!changed.empty())
		{
			std::erase_if(c.sights, [&](const Sight& s)
			{
				double angle;
				int k = c.nearest(before, s, 4.0 * degree, angle);
				return std::find(changed.begin(), changed.end(), k) != changed.end();
			});
		}
		std::vector<Vector> shifts(next.size());
		for (size_t i = 0; i < next.size(); i++)
			if (old[i] >= 0 && old[i] < static_cast<int>(c.current.shift.size()) && next[i].used())
				shifts[i] = c.current.shift[old[i]] + restated[i];
		c.current.shift = std::move(shifts);
		c.rhythm = {};
		c.places = std::move(next);
		c.nextRefresh = c.now;
		c.newestUsed = -1e300;
		if (steady < 2)
			c.clearAlignment();
	}

	void Solver::clock(const Clock& value)
	{
		if (!std::isfinite(value.pcSeconds) || !std::isfinite(value.drift) || std::fabs(value.drift) > 0.01 || std::fabs(value.pcSeconds) > 1e12 || value.headsetNs < -latestStart || value.headsetNs > latestStart)
			return;
		core->clock = value;
		core->clock.sigma = std::isfinite(value.sigma) ? std::clamp(value.sigma, 0.0, 0.05) : 0.0;
		core->clockReady = true;
	}

	void Solver::head(const HeadSample& sample)
	{
		Core& c = *core;
		HeadPose h{ sample.time, sample.rotation, sample.position, sample.rotation, sample.position };
		if (!std::isfinite(h.time) || !normalise(h.sentRotation) || !plausible(h.position))
			return;
		if (c.nowReady && !(std::fabs(h.time - c.now) < 5))
			return;
		if (!c.epochReady)
		{
			c.epoch = sample.epoch;
			c.epochReady = true;
		}
		if (sample.epoch != c.epoch)
		{
			if (static_cast<int32_t>(sample.epoch - c.epoch) < 0)
				return;
			c.unknownJump(sample.epoch);
		}
		if (!c.heads.empty())
		{
			double since = h.time - c.heads.back().time;
			if (since < -1)
				c.heads.clear();
			else if (since < 0.004)
				return;
		}
		if (c.heads.empty())
			c.wornSince = h.time;
		c.undoForecast(h, c.heads.empty() ? nullptr : &c.heads.back());
		c.heads.push_back(h);
		if (c.heads.size() > static_cast<size_t>(maxHeads))
			c.heads.pop_front();
	}

	void Solver::headJump(uint32_t epoch, const Relation* newFromOld, double sigmaYaw, double sigmaPlace)
	{
		Core& c = *core;
		Relation jump;
		bool known = newFromOld && c.epochReady;
		if (known && epoch == c.epoch)
			return;
		if (known)
		{
			jump = *newFromOld;
			known = normalise(jump.rotation) && plausible(jump.translation);
		}
		if (known)
		{
			Vector turn = turnOf(matrixOf(jump.rotation));
			known = std::hypot(turn.x, turn.z) < 0.3 * degree;
		}
		if (!known)
			return c.unknownJump(epoch);
		sigmaYaw = std::isfinite(sigmaYaw) ? std::clamp(sigmaYaw, 0.0, 10 * degree) : 1.5 * degree;
		sigmaPlace = std::isfinite(sigmaPlace) ? std::clamp(sigmaPlace, 0.0, 0.5) : 0.03;
		if (sigmaYaw > exactYaw || sigmaPlace > exactPlace)
			c.uncertainJump(jump, std::max(sigmaYaw, exactYaw), std::max(sigmaPlace, exactPlace));
		else
			c.moveHeadset(jump);
		c.epoch = epoch;
	}

	void Solver::device(const DeviceSample& sample)
	{
		Core& c = *core;
		if (!std::isfinite(sample.time) || !plausible(sample.position))
			return;
		auto d = std::find_if(c.devices.begin(), c.devices.end(), [&](const Device& o) { return o.id == sample.id; });
		if (d == c.devices.end())
		{
			if (c.devices.size() >= static_cast<size_t>(maxDevices))
				c.devices.erase(std::min_element(c.devices.begin(), c.devices.end(), [](const Device& a, const Device& b) { return a.samples.back().first < b.samples.back().first; }));
			d = c.devices.insert(c.devices.end(), { sample.id, {} });
		}
		if (!d->samples.empty())
		{
			double since = sample.time - d->samples.back().first;
			if (since < -1)
				d->samples.clear();
			else if (since < 0.1)
				return;
		}
		if (length(sample.position - d->rested) > 0.05)
		{
			d->moved = d->samples.empty() ? -1e300 : sample.time;
			d->rested = sample.position;
		}
		d->samples.push_back({ sample.time, sample.position });
		if (d->samples.size() > static_cast<size_t>(maxDeviceSamples))
			d->samples.pop_front();
	}

	void Solver::frame(const Frame& value)
	{
		Core& c = *core;
		int slot = -1;
		for (int i = 0; i < maxCameras; i++)
			if (c.lensTables[i].ready && c.lensTables[i].id == value.camera)
				slot = i;
		if (slot < 0 || value.count > maxSpots || (value.count && !value.spots) || value.exposureNs == 0 || value.startNs <= 0 || value.startNs > latestStart)
			return;
		if (value.exposureNs >= c.profile.shortNs)
		{
			if ((c.aligned && c.now > c.glowUntil) || c.rotors.size() < 2 || !c.referenceReady || value.exposureNs > c.profile.longNs)
				return;
			WaitingFrame g;
			g.slot = slot;
			g.middleNs = value.startNs + value.exposureNs / 2;
			g.exposure = value.exposureNs * 1e-9;
			g.spots.assign(value.spots, value.spots + value.count);
			c.glowing.push_back(std::move(g));
			if (c.glowing.size() > static_cast<size_t>(maxWaiting))
				c.glowing.pop_front();
			return;
		}
		if (c.started[slot] && value.startNs <= c.lastStart[slot])
		{
			if (c.lastStart[slot] - value.startNs < 1000000000)
				return;
			c.useLearned();
			c.clearSights();
			c.started.fill(false);
			c.referenceReady = false;
			c.rotors.clear();
			c.trails.clear();
			c.glowing.clear();
			c.glows.clear();
		}
		c.shortExposure = value.exposureNs * 1e-9;
		c.started[slot] = true;
		c.lastStart[slot] = value.startNs;
		WaitingFrame f;
		f.slot = slot;
		f.middleNs = value.startNs + value.exposureNs / 2;
		f.spots.assign(value.spots, value.spots + value.count);
		if (!c.referenceReady)
		{
			c.referenceNs = f.middleNs;
			c.referenceReady = true;
		}
		c.waiting.push_back(std::move(f));
		if (c.waiting.size() > static_cast<size_t>(maxWaiting))
			c.waiting.pop_front();
	}

	void Solver::useProfile(const HeadsetProfile& value)
	{
		if (core->tiltSigma == core->profile.widestTilt)
			core->tiltSigma = value.widestTilt;
		core->profile = value;
		core->constants = withFloor(HeadsetProfile{}.start);
		useLearned(value.start);
	}

	void Solver::useLearned(const Learned& value)
	{
		const Learned& l = value;
		auto sound = [](double v, double most) { return std::isfinite(v) && std::fabs(v) < most; };
		for (int i = 0; i < 3; i++)
			if (!sound(axis(l.turn, i), 0.3) || !sound(axis(l.head, i), 0.5) || !sound(axis(l.turnSigma, i), 1) || !sound(axis(l.headSigma, i), 1))
				return;
		if (!sound(l.delay, 0.5) || !sound(l.delaySigma, 0.5) || !sound(l.scale - 1, 0.2) || !sound(l.scaleSigma, 0.2) || !sound(l.clockRate, 1e-3) || !sound(l.clockRateSigma, 1e-3))
			return;
		core->setForecast(l.forecast >= 0 && l.forecast <= mostForecast ? l.forecast : std::clamp(core->profile.start.forecast, 0.0, mostForecast));
		core->constants = withFloor(l);
		core->improved = false;
	}

	bool Solver::learned(Learned& out) const
	{
		if (!core->improved)
			return false;
		out = core->settled;
		return true;
	}

	int Solver::shifts(StationShift* list, int count) const
	{
		const int n = std::min(count, static_cast<int>(core->shifts.size()));
		for (int i = 0; i < n; i++)
			list[i] = core->shifts[i];
		return n;
	}

	void Solver::seed(const Alignment& saved)
	{
		Core& c = *core;
		Quaternion q = saved.headsetFromLighthouse.rotation;
		if (!normalise(q) || !plausible(saved.headsetFromLighthouse.translation) || !std::isfinite(saved.scale) || std::fabs(saved.scale - 1) > 0.2)
			return;
		double yaw;
		Matrix tilt;
		splitYaw(matrixOf(q), yaw, tilt);
		Vector v = turnOf(tilt);
		if (std::hypot(v.x, v.z) > 5 * degree)
			return;
		c.saved = {};
		c.saved.nodes = { { yaw, saved.headsetFromLighthouse.translation } };
		c.saved.tiltX = v.x;
		c.saved.tiltZ = v.z;
		c.saved.logScale = std::log(saved.scale);
		c.savedReady = true;
	}

	bool Solver::step(double now, Alignment& out) { return core->step(now, out); }
	bool Solver::busy() const { return core->work != Work::Idle || core->stage != Stage::Idle; }
	Status Solver::status() const { return core->status(); }
	void Solver::reset() { core->restart(); }
}
