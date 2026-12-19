#include "loot_rarity.h"

#include <algorithm>
#include <array>

#include "battle_royale.h"
#include "damage.h"
#include "item.h"
#include "options.h"
#include "rng.h"
#include "skill.h"
#include "translations.h"

extern bool test_mode;

namespace loot_rarity
{

namespace
{

constexpr const char *VAR_TIER = "loot_rarity_tier";
constexpr const char *VAR_PERK = "loot_rarity_perk";

constexpr std::array<const char *, 5> PERK_POOL = {{
    "Armor-Piercing",
    "Featherweight",
    "Thermal",
    "Shock-Infused",
    "Reinforced"
}};

} // namespace

bool is_enabled()
{
    if( test_mode ) {
        return false;
    }
    if( battle_royale::is_active() ) {
        return true;
    }
    return get_option<bool>( "DYNAMIC_LOOT_RARITY" );
}

bool is_ranged_scarcity_active()
{
    if( test_mode ) {
        return false;
    }
    if( battle_royale::is_active() ) {
        return true;
    }
    return get_option<bool>( "RARE_RANGED_LOOT" );
}

bool is_eligible( const item &it )
{
    if( it.is_null() ) {
        return false;
    }
    if( it.is_gun() || it.is_armor() ) {
        return true;
    }
    // Eligible melee weapon if it has meaningful base melee damage
    return it.base_damage_melee().total_damage() >= 8;
}

void roll_item( item &it, const int min_tier )
{
    if( !is_enabled() || !is_eligible( it ) ) {
        return;
    }
    if( !it.get_var( VAR_TIER ).empty() ) {
        return;
    }

    // Weighted roll: Common 50%, Uncommon 25%, Rare 14%, Epic 8%, Mythic 3%
    const int r = rng( 1, 100 );
    int rolled = 0;
    if( r > 97 ) {
        rolled = 4; // Mythic
    } else if( r > 89 ) {
        rolled = 3; // Epic
    } else if( r > 75 ) {
        rolled = 2; // Rare
    } else if( r > 50 ) {
        rolled = 1; // Uncommon
    } else {
        rolled = 0; // Common
    }

    const int final_tier = std::clamp( std::max( rolled, min_tier ), 0, 4 );
    it.set_var( VAR_TIER, std::to_string( final_tier ) );

    if( final_tier == 3 ) {
        it.set_var( VAR_PERK, std::string( PERK_POOL[rng( 0, static_cast<int>( PERK_POOL.size() ) - 1 )] ) );
    } else if( final_tier == 4 ) {
        const int idx1 = rng( 0, static_cast<int>( PERK_POOL.size() ) - 1 );
        const int idx2 = ( idx1 + rng( 1, static_cast<int>( PERK_POOL.size() ) - 1 ) ) %
                         static_cast<int>( PERK_POOL.size() );
        it.set_var( VAR_PERK, std::string( PERK_POOL[idx1] ) + "+" + PERK_POOL[idx2] );
    }
}

tier get_tier( const item &it )
{
    const std::string v = it.get_var( VAR_TIER );
    if( v.empty() ) {
        return tier::COMMON;
    }
    const int n = std::clamp( std::atoi( v.c_str() ), 0, 4 );
    return static_cast<tier>( n );
}

std::string get_perk( const item &it )
{
    return it.get_var( VAR_PERK );
}

float damage_multiplier( const item &it )
{
    switch( get_tier( it ) ) {
        case tier::UNCOMMON:
            return 1.12f;
        case tier::RARE:
            return 1.25f;
        case tier::EPIC:
            return 1.40f;
        case tier::MYTHIC:
            return 1.60f;
        case tier::COMMON:
        default:
            return 1.0f;
    }
}

int extra_armor_pen( const item &it )
{
    const std::string p = get_perk( it );
    if( p.find( "Armor-Piercing" ) != std::string::npos ) {
        return get_tier( it ) == tier::MYTHIC ? 10 : 6;
    }
    return 0;
}

std::string name_prefix( const item &it )
{
    const tier t = get_tier( it );
    if( t == tier::COMMON ) {
        return std::string();
    }
    const std::string perk = get_perk( it );
    const std::string perk_str = perk.empty() ? std::string() : ( " {" + perk + "}" );
    switch( t ) {
        case tier::UNCOMMON:
            return "<color_light_green>[Uncommon]</color> ";
        case tier::RARE:
            return "<color_light_blue>[Rare]</color> ";
        case tier::EPIC:
            return "<color_magenta>[Epic" + perk_str + "]</color> ";
        case tier::MYTHIC:
            return "<color_yellow>[Mythic" + perk_str + "]</color> ";
        case tier::COMMON:
        default:
            return std::string();
    }
}

bool filter_world_spawn( item &it )
{
    if( is_ranged_scarcity_active() ) {
        // ~85% of world-spawned firearms/guns are culled so melee & bows dominate early/mid game
        if( it.is_gun() && it.gun_skill().str() != "archery" && rng( 1, 100 ) <= 85 ) {
            return true;
        }
        // Trim world-spawned ammo stacks down to scarce 3-12 rounds
        if( it.is_ammo() && it.count() > 12 ) {
            it.charges = rng( 3, 12 );
        }
    }
    if( is_enabled() && is_eligible( it ) ) {
        roll_item( it, 0 );
    }
    return false;
}

} // namespace loot_rarity
