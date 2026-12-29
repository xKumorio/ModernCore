// ModernCore by Softik Inquisitor (https://github.com/xKumorio/ModernCore), modified in the xinitkey/ModernCore fork.
// SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

namespace mc::sim {

// The fork changes more of the game's code than the author's mod does: PNG checksums, stream copies, copies of hot functions,
// the script sound bank, the model removal, the loading queue, hook stubs and the collision file number. All of that was
// measured and tested on Arizona RP only. Amazing Online stops at its loading screen with "the structure of the game is damaged" when
// this fork is installed, while the author's 1.5 runs there, so on Amazing the game gets the author's set and nothing more.
[[nodiscard]] constexpr bool ForkPatchesAllowed(bool hasAmazing) noexcept { return !hasAmazing; }

} // namespace mc::sim
