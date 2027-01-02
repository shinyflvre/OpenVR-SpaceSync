// SPDX-License-Identifier: AGPL-3.0-only
// Added by Shinyflvres, 2026-12-31. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#include "HeadsetProfile.h"

#include <deque>

namespace camera
{
	namespace
	{
		std::deque<HeadsetProfile>& Profiles()
		{
			static std::deque<HeadsetProfile> list;
			return list;
		}
	}

	AddProfile::AddProfile(const HeadsetProfile& profile) { Profiles().push_back(profile); }

	const HeadsetProfile& profileOf(uint16_t id)
	{
		static const HeadsetProfile generic;
		for (const HeadsetProfile& p : Profiles())
			if (p.id == id)
				return p;
		return generic;
	}
}
