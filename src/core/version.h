// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

// Every player-visible surface reports this label: the overlay header, the "loaded" chat line, the command list,
// the three log banners, the forensic session line and the two WinHTTP user agents. It used to be a copy-pasted
// literal in seven files, which is how main kept shipping "1.4 beta" while the v1.5 tag was being prepared: the
// commit that renamed them (2d4e18e) never reached main.
//
// Keep it in sync with the tag that carries the build. The release workflow stamps MC_BUILD_VERSION from
// `git describe` and refuses to publish when the two disagree ('Build does not identify the requested release').
#define MC_VERSION_LABEL  "1.5 beta"
#define MC_VERSION_TITLE  "ModernCore " MC_VERSION_LABEL
#define MC_VERSION_SLUG   "1.5-beta"
#define MC_VERSION_SLUG_W L"1.5-beta"
