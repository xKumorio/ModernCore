// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

namespace mc {

// A refused hook has to say what the user just lost. The separator and the name are produced together:
// printing " - disabled: " with nothing after it is worse than printing nothing, and a call site that
// passes "" by accident must not produce it. Kept here so the pairing is testable without the Windows
// patching code.
struct RefusalNote {
	const char *separator;
	const char *feature;

	const char *Separator() const { return separator; }
	const char *Feature() const { return feature; }
};

inline RefusalNote MakeRefusalNote(const char *feature)
{
	if (!feature || !feature[0]) return { "", "" };
	return { " - disabled: ", feature };
}

} // namespace mc
