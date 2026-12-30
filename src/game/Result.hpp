#pragma once
#include <cstdint>

namespace livereroll {

// Why a reroll did or did not happen. The texts are in Status.cpp.
enum class Outcome : std::uint8_t {
    None,
    Done,
    NoItem,          // nothing that can be enchanted lies in the table
    AllLocked,       // every offer was used or belongs to a reached villager level
    NoLevels,        // the chosen cost cannot be paid
    TraderOff,       // wandering traders are switched off
    WrongWindow,     // the window closed or belongs to something else now
    OldTrader,       // merchant without the current trading component
    NoTable,         // the merchant's trade table gave no offers
    OtherShape,      // the table gave another number of offers; the open window cannot show that
    GameError,       // the game reported an error; everything was put back
    NotLocal,        // not the player's own offline world
};

} // namespace livereroll
