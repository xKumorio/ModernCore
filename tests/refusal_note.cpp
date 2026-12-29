// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "core/refusal_note.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;

static void Check(bool ok, const char *what)
{
	if (!ok) {
		printf("FAIL: %s\n", what);
		++failures;
	}
}

int main()
{
	// No name: the line must end after the module, exactly as it did before this change.
	{
		const mc::RefusalNote n = mc::MakeRefusalNote(nullptr);
		Check(n.Separator()[0] == '\0', "null feature prints no separator");
		Check(n.Feature()[0] == '\0', "null feature prints no name");
	}

	// An empty string is a call site that forgot to fill the name, not a name: no dangling " - disabled: ".
	{
		const mc::RefusalNote n = mc::MakeRefusalNote("");
		Check(n.Separator()[0] == '\0', "empty feature prints no separator");
		Check(n.Feature()[0] == '\0', "empty feature prints no name");
	}

	// 0x004A2C40 from the 1.4 bug report: separator and name always travel together.
	{
		const mc::RefusalNote n = mc::MakeRefusalNote("FxPrimBP empty-emitter skip (CPU opt)");
		Check(strcmp(n.Separator(), " - disabled: ") == 0, "named feature gets the separator");
		Check(strcmp(n.Feature(), "FxPrimBP empty-emitter skip (CPU opt)") == 0, "named feature is printed verbatim");
	}

	if (failures == 0) printf("refusal_note: OK\n");
	return failures == 0 ? 0 : 1;
}
