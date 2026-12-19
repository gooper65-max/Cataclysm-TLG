#pragma once
#ifndef CATA_SRC_LOOT_RARITY_H
#define CATA_SRC_LOOT_RARITY_H

#include <string>

class item;

namespace loot_rarity
{

enum class tier : int {
    COMMON = 0,
    UNCOMMON = 1,
    RARE = 2,
    EPIC = 3,
    MYTHIC = 4
};

// Returns true if dynamic rarity is active (always true in Battle Royale, or via option)
bool is_enabled();

// Returns true if heavy ranged/ammo scarcity is active (always true in Battle Royale, or via option)
bool is_ranged_scarcity_active();

// Returns true if this item is eligible for rarity tiers (melee weapon, ranged gun, or armor)
bool is_eligible( const item &it );

// Roll a dynamic rarity tier (and Epic/Mythic perks) onto an item if not already rolled.
// min_tier: 0=Common .. 4=Mythic (e.g., 2 for Supply Drops)
void roll_item( item &it, int min_tier = 0 );

// Query an item's current rarity tier (0 if none/common)
tier get_tier( const item &it );
std::string get_perk( const item &it );

// Stat multipliers (+0% / +12% / +25% / +40% / +60%)
float damage_multiplier( const item &it );
int extra_armor_pen( const item &it );

// Color-coded rarity prefix for item::tname() (empty string for Common / unrolled)
std::string name_prefix( const item &it );

// World-spawn scarcity filter: returns true if a world-spawned gun should be culled (~85%),
// and trims world-spawned ammo stacks down to 3-12 rounds when scarcity is active.
bool filter_world_spawn( item &it );

} // namespace loot_rarity

#endif // CATA_SRC_LOOT_RARITY_H
