// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

namespace mc::input {

// Remembers the camera mode / spectating pair that was already written to the log (#337 diagnostics).
// The pair used to live in function-level statics inside Camera1000Hz::PublishSimView, so it was shared
// by every camera instance and survived a config reload: after toggling the debug session off and on the
// first line could be swallowed as "already logged", and a second camera instance reset the state of the
// first. Keeping it as plain per-instance state removes both effects.
struct CameraDiagModeTracker {
	int  lastMode       = 0;
	int  lastSpectating = 0;
	bool has            = false; // no pair logged yet

	void Reset() noexcept
	{
		lastMode       = 0;
		lastSpectating = 0;
		has            = false;
	}

	// True when this pair differs from the one logged last, and records it as the new reference.
	// A "has" flag instead of sentinel values keeps the very first pair loggable even when it happens
	// to be (-1, -2), which is what a fresh debug session sees before the camera is sampled.
	bool ShouldLog(int mode, int spectating) noexcept
	{
		if (has && mode == lastMode && spectating == lastSpectating) return false;
		has            = true;
		lastMode       = mode;
		lastSpectating = spectating;
		return true;
	}
};

} // namespace mc::input
