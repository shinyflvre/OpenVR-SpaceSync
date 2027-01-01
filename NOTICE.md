# Notice of modification

OpenVR-SpaceSync is a modified version of OpenVR-SpaceOverride by Nyabsi
(https://github.com/Nyabsi/OpenVR-SpaceOverride). Modifications to the original work were made
beginning on 2026-08-23 by Shinyflvres. The original project is licensed under the GNU Affero
General Public License v3.0 (AGPL-3.0-only), and so is this one. Nothing about the license changed.

- Original work: OpenVR-SpaceOverride, Copyright (C) 2026 Nyabsi
- Modified by: Shinyflvres (https://github.com/shinyflvre/OpenVR-SpaceSync)
- First modified release: 2026-08-23, work continues since then
- License: AGPL-3.0-only, see LICENSE

OpenVR-SpaceOverride itself is based on OpenVR-SpaceCalibrator by pushrax (MIT, see LICENSE.MIT).

## What I changed

Starting point was OpenVR-SpaceOverride commit `6604e42`. Since then:

- Driver: the head tracker only counts while it reports `TrackingResult_Running_OK`, the drift
  estimate only learns from clean frames and keeps its rotation and translation consistent,
  head motion is weighted down while measuring, a leftover latency between headset and tracker
  is learned on the fly, a couple of races and missing bounds checks got fixed, and the driver
  now logs tracker state changes and drift jumps.
- New "Follow SLAM HMD" mode: the headset keeps its own SLAM pose and the lighthouse devices
  (head tracker included) get re-aligned to it every frame.
- Overlay: one transform message per device instead of disable/enable, a new UI (Theme.cpp and
  UserInterface.cpp, with Manrope and JetBrains Mono embedded), a UI scale setting, a calibration
  wizard, descriptions under every setting, and cancel/result handling for the calibration.
- Rebrand to SpaceSync: exe, driver, IPC pipe, registry key (old OpenVR-SpaceOverride profiles are
  still picked up), installer (removes an old OpenVR-SpaceOverride install), build.bat, icon, README.
- New "Light Sync Driven" mode: the SpaceSync app on the headset sends the positions of the base
  station lights seen by the tracking cameras, and the driver works out the alignment from them.
  No head tracker needed. The encrypted link uses Monocypher by Loup Vaillant (BSD-2-Clause or
  CC0). The sweep plane formulas come from QuestLHSync by CreoleVR (MIT). Both license texts are
  in resources/LICENSES.
- App Module/GalaxyXR: the headset app and its camera reader. How to reach the Galaxy XR tracking
  cameras was learned from koshisan's QuestLHSync pull request #62 (MIT). The code here is our own.
- App Module/Shared: the part of the headset program that is the same for all headsets.
- App Module/Meta Quest Pro: the module and the camera reader for the Quest Pro. Which buffers the
  side cameras use, the meaning of the calibration file and the infrared lens factor were learned
  from LHSync by CreoleVR (https://github.com/LHSync/LHSync, MIT).

Every source file I touched or added in src and include has a "Modified by" or "Added by" line under
its SPDX header. Everything in App Module is new and AGPL-3.0 as well.
The full history is in this repo's git log.
