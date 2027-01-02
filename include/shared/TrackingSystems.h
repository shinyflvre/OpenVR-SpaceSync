// SPDX-License-Identifier: AGPL-3.0-only
// Added by Shinyflvres, 2027-01-01. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#pragma once

#include <string>

// The Pimax driver passes lighthouse devices on under its own name, their serial number still tells what they are.
inline bool IsLighthouse(const std::string& system, const std::string& serial)
{
	return system == "lighthouse" || (system == "aapvr" && (serial.rfind("LHR-", 0) == 0 || serial.rfind("LHB-", 0) == 0));
}
