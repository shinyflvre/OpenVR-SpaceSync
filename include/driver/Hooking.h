// SPDX-License-Identifier: AGPL-3.0-only

#pragma once

#include "Logging.h"
#ifdef _WIN32
#include <MinHook.h>
#else
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <set>
#include <sys/mman.h>
#include <unistd.h>
#endif
#include <map>
#include <string>

class IHook
{
public:
	const std::string name;

	IHook(const std::string &name) : name(name) { }
	virtual ~IHook() { }

	virtual void Destroy() = 0;

	static bool Exists(const std::string &name);
	static void Register(IHook *hook);
	static void Unregister(IHook *hook);
	static void DestroyAll();

private:
	static std::map<std::string, IHook *> hooks;
};

template<class FuncType> class Hook : public IHook
{
public:
	FuncType originalFunc = nullptr;
	Hook(const std::string &name) : IHook(name) { }

	bool CreateHookInObjectVTable(void *object, int vtableOffset, void *detourFunction)
	{
		// For virtual objects, VC++ adds a pointer to the vtable as the first member.
		// To access the vtable, we simply dereference the object.
		void **vtable = *((void ***)object);

		// The vtable itself is an array of pointers to member functions,
		// in the order they were declared in.
		targetFunc = vtable[vtableOffset];

#ifndef _WIN32
		// The entry in the table is replaced here and not the function itself, every caller goes through the table
		if (Detours().count(targetFunc))
		{
			LOG("%s is hooked already", name.c_str());
			return false;
		}
		slot = &vtable[vtableOffset];
		originalFunc = reinterpret_cast<FuncType>(targetFunc);
		ourFunc = detourFunction;
		if (!Exchange(targetFunc, ourFunc))
		{
			LOG("Failed to create hook for %s", name.c_str());
			return false;
		}
		Detours().insert(ourFunc);
#else
		auto err = MH_CreateHook(targetFunc, detourFunction, (LPVOID *)&originalFunc);
		if (err != MH_OK)
		{
			LOG("Failed to create hook for %s, error: %s", name.c_str(), MH_StatusToString(err));
			return false;
		}

		err = MH_EnableHook(targetFunc);
		if (err != MH_OK)
		{
			LOG("Failed to enable hook for %s, error: %s", name.c_str(), MH_StatusToString(err));
			MH_RemoveHook(targetFunc);
			return false;
		}
#endif

		LOG("Enabled hook for %s", name.c_str());
		enabled = true;
		return true;
	}

	void Destroy()
	{
		if (enabled)
		{
#ifdef _WIN32
			MH_RemoveHook(targetFunc);
#else
			Exchange(ourFunc, targetFunc);
			Detours().erase(ourFunc);
#endif
			enabled = false;
		}
	}

private:
	bool enabled = false;
	void* targetFunc = nullptr;

#ifndef _WIN32
	void** slot = nullptr;
	void* ourFunc = nullptr;

	static std::set<void*>& Detours()
	{
		static std::set<void*> all;
		return all;
	}

	static int Protection(uintptr_t address)
	{
		int found = PROT_READ;
		FILE* maps = fopen("/proc/self/maps", "r");
		char line[512], mode[5];
		unsigned long from = 0, to = 0;
		while (maps && fgets(line, sizeof line, maps))
			if (sscanf(line, "%lx-%lx %4s", &from, &to, mode) == 3 && address >= from && address < to)
				found = (mode[0] == 'r' ? PROT_READ : 0) | (mode[1] == 'w' ? PROT_WRITE : 0) | (mode[2] == 'x' ? PROT_EXEC : 0);
		if (maps)
			fclose(maps);
		return found;
	}

	// the tables are usually read only
	bool Exchange(void* from, void* to)
	{
		const uintptr_t page = static_cast<uintptr_t>(sysconf(_SC_PAGESIZE));
		void* start = reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(slot) & ~(page - 1));
		const int before = Protection(reinterpret_cast<uintptr_t>(slot));
		if (mprotect(start, page, before | PROT_WRITE))
			return false;
		bool done = std::atomic_ref<void*>(*slot).compare_exchange_strong(from, to);
		mprotect(start, page, before);
		return done;
	}
#endif
};
