// SPDX-License-Identifier: AGPL-3.0-only
// Added for SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#pragma once

#ifndef _WIN32
#include <cstdlib>
#include <filesystem>
#include <string>
#include <unistd.h>

// where SpaceSync keeps its files on Linux
namespace folders
{
	inline std::filesystem::path Below(const char* variable, const char* fallback)
	{
		const char* set = std::getenv(variable);
		const char* home = std::getenv("HOME");
		if (set && set[0] == '/')
			return set;
		return std::filesystem::path(home && home[0] ? home : "/tmp") / fallback;
	}

	inline std::filesystem::path Made(std::filesystem::path p)
	{
		std::error_code error;
		std::filesystem::create_directories(p, error);
		return p;
	}

	// logs, calibration of the cameras, paired headsets
	inline std::filesystem::path Data() { return Made(Below("XDG_DATA_HOME", ".local/share") / "SpaceSync"); }
	// settings and the calibration profile
	inline std::filesystem::path Config() { return Made(Below("XDG_CONFIG_HOME", ".config") / "SpaceSync"); }

	inline std::filesystem::path Program()
	{
		std::error_code error;
		std::filesystem::path p = std::filesystem::read_symlink("/proc/self/exe", error);
		return error ? std::filesystem::path(".") : p.parent_path();
	}

	// an abstract socket is gone as soon as its owner is, so there are no left over files
	inline std::string SocketName(const char* name)
	{
		return std::string(1, '\0') + name + "-" + std::to_string(getuid());
	}
}
#endif
