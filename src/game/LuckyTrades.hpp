#pragma once
// Turns single offers into lucky ones. Server thread only.
#include <cstddef>

#include "core/Treasure.hpp"

namespace livereroll::trading {

[[nodiscard]] Random& dice();

// Gives the offer at `recipe` a price of one item and strong goods. An offer that already sells an
// item of an add-on keeps it half of the time, so the add-on's own goods can be lucky too.
// False when the game does not know the drawn item; the offer is unchanged then.
bool makeLucky(std::byte* recipe);

} // namespace livereroll::trading
