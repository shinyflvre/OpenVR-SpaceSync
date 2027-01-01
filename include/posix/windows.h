// SPDX-License-Identifier: AGPL-3.0-only
// Added for SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#pragma once

// Only in the include path on Linux. The few Windows calls the shared files use for time, so those files stay the same
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <math.h>
#include <sys/resource.h>
#include <unistd.h>

union LARGE_INTEGER
{
	int64_t QuadPart;
};

inline int QueryPerformanceFrequency(LARGE_INTEGER* f)
{
	f->QuadPart = 1000000000;
	return 1;
}

inline int QueryPerformanceCounter(LARGE_INTEGER* c)
{
	timespec t = {};
	clock_gettime(CLOCK_MONOTONIC, &t);
	c->QuadPart = t.tv_sec * 1000000000ll + t.tv_nsec;
	return 1;
}

inline int localtime_s(tm* out, const time_t* clock)
{
	return localtime_r(clock, out) ? 0 : 1;
}

struct SYSTEMTIME
{
	int wYear, wMonth, wDay, wHour, wMinute, wSecond, wMilliseconds;
};

inline void GetLocalTime(SYSTEMTIME* out)
{
	timespec t = {};
	clock_gettime(CLOCK_REALTIME, &t);
	tm l = {};
	localtime_r(&t.tv_sec, &l);
	*out = { l.tm_year + 1900, l.tm_mon + 1, l.tm_mday, l.tm_hour, l.tm_min, l.tm_sec, static_cast<int>(t.tv_nsec / 1000000) };
}

inline int _fseeki64(FILE* f, int64_t at, int from) { return fseeko(f, at, from); }
inline int64_t _ftelli64(FILE* f) { return ftello(f); }

// each thread has its own nice value
constexpr int THREAD_PRIORITY_BELOW_NORMAL = 5;
inline int GetCurrentThread() { return gettid(); }
inline int SetThreadPriority(int thread, int nice) { return setpriority(PRIO_PROCESS, thread, nice) == 0; }
