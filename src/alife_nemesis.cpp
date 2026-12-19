#include "alife_nemesis.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <set>
#include <unordered_map>
#include <utility>

#include "avatar.h"
#include "calendar.h"
#include "catacharset.h"
#include "character.h"
#include "color.h"
#include "coordinates.h"
#include "creature.h"
#include "creature_tracker.h"
#include "cursesdef.h"
#include "faction.h"
#include "field_type.h"
#include "game.h"
#include "input_context.h"
#include "item.h"
#include "json.h"
#include "line.h"
#include "map.h"
#include "map_iterator.h"
#include "mapdata.h"
#include "messages.h"
#include "monster.h"
#include "mtype.h"
#include "npc.h"
#include "npc_class.h"
#include "options.h"
#include "output.h"
#include "overmap.h"
#include "overmapbuffer.h"
#include "point.h"
#include "rng.h"
#include "string_formatter.h"
#include "translations.h"
#include "ui.h"
#include "ui_manager.h"

extern bool test_mode;

namespace alife_nemesis
{

namespace
{

const damage_type_id dt_bash( "bash" );
const damage_type_id dt_bullet( "bullet" );
const damage_type_id dt_cut( "cut" );
const damage_type_id dt_electric( "electric" );
const damage_type_id dt_heat( "heat" );
const damage_type_id dt_stab( "stab" );

struct tracked_damage {
    damage_profile dmg;
    bool hit_by_player = false;
    time_point last_hit = calendar::turn_zero;
};

struct player_mauler_record {
    bool active = false;
    bool is_human = false;
    int npc_id = 0;
    const monster *mon_ptr = nullptr;
    std::string name;
    std::string type_id;
    std::string faction_id;
    tripoint_abs_omt omt_pos;
    damage_profile dmg_taken_by_mauler;
    int dmg_dealt_to_player = 0;
    time_point timestamp = calendar::before_time_starts;
};

struct alife_state {
    int next_squad_id = 1;
    int next_nemesis_id = 1;
    std::vector<alife_squad> squads;
    std::vector<nemesis_entry> nemeses;
    std::vector<aftermath_site> aftermaths;
    std::vector<intel_entry> intel_log;
    time_point last_rumor_time = calendar::before_time_starts;

    // Transient combat trackers (cleared on load / new game)
    std::unordered_map<const monster *, tracked_damage> mon_track;
    std::unordered_map<int, tracked_damage> npc_track;
    player_mauler_record recent_mauler;
};

alife_state &state()
{
    static alife_state instance;
    return instance;
}

// --- Name & ID Helpers ---

const char *archetype_label( squad_archetype arch )
{
    switch( arch ) {
        case squad_archetype::RAIDER_BAND:
            return _( "Raider Band" );
        case squad_archetype::SCAVENGER_TEAM:
            return _( "Scavenger Team" );
        case squad_archetype::FACTION_PATROL:
            return _( "Faction Patrol" );
        case squad_archetype::APEX_PACK:
            return _( "Apex Pack" );
    }
    return _( "Squad" );
}

std::string scar_epithet( damage_scar_type scar )
{
    switch( scar ) {
        case damage_scar_type::FIRE:
            return _( "The Scorched" );
        case damage_scar_type::BULLET:
            return _( "Bullet-Eater" );
        case damage_scar_type::CUT_STAB:
            return _( "Ironhide" );
        case damage_scar_type::BASH:
            return _( "Juggernaut" );
        case damage_scar_type::ELECTRIC:
            return _( "Stormborn" );
        case damage_scar_type::NONE:
            return _( "The Relentless" );
    }
    return _( "The Relentless" );
}

std::string scar_label( damage_scar_type scar )
{
    switch( scar ) {
        case damage_scar_type::FIRE:
            return _( "Fire-Hardened (Heat Resist)" );
        case damage_scar_type::BULLET:
            return _( "Ballistic Scarring (Bullet Resist)" );
        case damage_scar_type::CUT_STAB:
            return _( "Ironhide Plates (Cut/Stab Resist)" );
        case damage_scar_type::BASH:
            return _( "Juggernaut Frame (Bash Resist + Might)" );
        case damage_scar_type::ELECTRIC:
            return _( "Stormborn Sinew (Electric Resist)" );
        case damage_scar_type::NONE:
            return _( "Battle-Hardened" );
    }
    return _( "Battle-Hardened" );
}

int scar_resist_amount( nemesis_rank rank, bool is_electric )
{
    switch( rank ) {
        case nemesis_rank::HUNTER:
            return is_electric ? 10 : 8;
        case nemesis_rank::CAPTAIN:
            return is_electric ? 18 : 14;
        case nemesis_rank::WARLORD:
            return is_electric ? 28 : 22;
    }
    return 8;
}

bool are_archetypes_hostile( squad_archetype a, squad_archetype b )
{
    if( a == b ) {
        return false;
    }
    // Apex packs attack all living human squads
    if( a == squad_archetype::APEX_PACK || b == squad_archetype::APEX_PACK ) {
        return true;
    }
    // Raiders attack Scavengers and Faction Patrols
    if( a == squad_archetype::RAIDER_BAND || b == squad_archetype::RAIDER_BAND ) {
        return true;
    }
    // Scavenger Teams and Faction Patrols are neutral/cooperative
    return false;
}

bool is_apex_monster_type( const mtype_id &id )
{
    static const std::set<std::string> apex_ids = {
        "mon_zombie_brute",
        "mon_zombie_hulk",
        "mon_zombie_predator",
        "mon_zombie_master",
        "mon_zombie_tough",
        "mon_mi_go",
        "mon_feral_human_axe",
        "mon_feral_human_pipe",
        "mon_feral_human_crowbar",
        "mon_feral_sapien_spear",
        "mon_feral_pyromaniac"
    };
    return apex_ids.count( id.str() ) > 0;
}

std::string pick_valid_mtype( const std::vector<std::string> &candidates,
                              const std::string &fallback )
{
    std::vector<std::string> valid;
    for( const std::string &cid : candidates ) {
        if( mtype_id( cid ).is_valid() ) {
            valid.push_back( cid );
        }
    }
    if( !valid.empty() ) {
        return random_entry( valid );
    }
    if( mtype_id( fallback ).is_valid() ) {
        return fallback;
    }
    return "mon_zombie";
}

std::string pick_valid_npc_class( const std::vector<std::string> &candidates )
{
    std::vector<std::string> valid;
    for( const std::string &cid : candidates ) {
        if( npc_class_id( cid ).is_valid() ) {
            valid.push_back( cid );
        }
    }
    if( !valid.empty() ) {
        return random_entry( valid );
    }
    return "NC_NONE";
}

std::string pick_valid_faction( const std::vector<std::string> &candidates )
{
    std::vector<std::string> valid;
    for( const std::string &fid : candidates ) {
        if( g && g->faction_manager_ptr &&
            g->faction_manager_ptr->get( faction_id( fid ), /*complain=*/false ) != nullptr ) {
            valid.push_back( fid );
        }
    }
    if( !valid.empty() ) {
        return random_entry( valid );
    }
    return "no_faction";
}

std::string generate_human_raider_name()
{
    static const std::array<const char *, 16> names = {{
        "Vance", "Krag", "Reyes", "Marrow", "Sable", "Dusk", "Vex", "Garrett",
        "Kestrel", "Bram", "Crow", "Nora", "Holt", "Rook", "Mercer", "Talon"
    }};
    return names[rng( 0, static_cast<int>( names.size() ) - 1 )];
}

std::string generate_squad_name( squad_archetype arch, int id )
{
    static const std::array<const char *, 6> raider_names = {{
        "Bloodhound Raiders", "Ash-Road Marauders", "Red-Iron Gang",
        "Scrapjack Cutthroats", "Hell's Outriders", "Black-Flag Crew"
    }};
    static const std::array<const char *, 6> scav_names = {{
        "Rustbelt Foragers", "Wayfarer Salvagers", "Tin-Can Runners",
        "Crossroad Scavengers", "Lantern Crew", "Outpost Pickers"
    }};
    static const std::array<const char *, 6> patrol_names = {{
        "Old Guard Recon", "Marshal Strike Team", "Vanguard Patrol",
        "Perimeter Watch", "Free-Road Wardens", "Auxiliaries Squad"
    }};
    static const std::array<const char *, 6> apex_names = {{
        "Apex Hunting Pack", "Feral Stalker Pack", "Blighted Pack",
        "Bone-Breaker Swarm", "Howling Abominations", "Crimson Stalkers"
    }};
    const int idx = ( id + rng( 0, 5 ) ) % 6;
    switch( arch ) {
        case squad_archetype::RAIDER_BAND:
            return string_format( "%s #%d", raider_names[idx], id );
        case squad_archetype::SCAVENGER_TEAM:
            return string_format( "%s #%d", scav_names[idx], id );
        case squad_archetype::FACTION_PATROL:
            return string_format( "%s #%d", patrol_names[idx], id );
        case squad_archetype::APEX_PACK:
            return string_format( "%s #%d", apex_names[idx], id );
    }
    return string_format( "Squad #%d", id );
}

bool is_omt_passable_surface( const tripoint_abs_omt &p )
{
    const oter_id &ot = overmap_buffer.ter( p );
    const std::string &id_str = ot.id().str();
    if( id_str.find( "river" ) != std::string::npos ||
        id_str.find( "lake" ) != std::string::npos ||
        id_str.find( "ocean" ) != std::string::npos ) {
        return false;
    }
    return true;
}

bool player_has_radio()
{
    const avatar &u = get_avatar();
    static const std::array<const char *, 4> radio_ids = {{
        "radio_on", "two_way_radio", "radio", "radiocontrol"
    }};
    for( const char *rid : radio_ids ) {
        const itype_id it( rid );
        if( item::type_is_defined( it ) &&
            ( u.has_active_item( it ) || u.has_amount( it, 1 ) ) ) {
            return true;
        }
    }
    return false;
}

void push_intel( const std::string &category, const std::string &text,
                 const tripoint_abs_omt &pos, bool print_to_log, game_message_type msg_type = m_info )
{
    alife_state &st = state();
    intel_entry entry;
    entry.timestamp = calendar::turn;
    entry.category = category;
    entry.text = text;
    entry.pos = pos;
    st.intel_log.insert( st.intel_log.begin(), std::move( entry ) );
    if( static_cast<int>( st.intel_log.size() ) > MAX_INTEL_LOG ) {
        st.intel_log.resize( MAX_INTEL_LOG );
    }
    if( print_to_log ) {
        add_msg( msg_type, "[%s] %s", category, text );
    }
}

std::string format_bearing_dist( const tripoint_abs_omt &from, const tripoint_abs_omt &to )
{
    const int dist = rl_dist( from.xy(), to.xy() );
    if( dist <= 1 ) {
        return _( "nearby" );
    }
    const direction dir = direction_from( from.xy().raw(), to.xy().raw() );
    return string_format( _( "%d OMTs %s" ), dist, direction_name_short( dir ) );
}

std::string format_age( const time_point &t )
{
    if( t <= calendar::before_time_starts ) {
        return _( "never" );
    }
    const time_duration age = std::max( 0_turns, calendar::turn - t );
    const int days = to_days<int>( age );
    if( days >= 1 ) {
        return string_format( _( "%dd ago" ), days );
    }
    const int hours = to_hours<int>( age );
    if( hours >= 1 ) {
        return string_format( _( "%dh ago" ), hours );
    }
    const int mins = to_minutes<int>( age );
    return string_format( _( "%dm ago" ), std::max( 1, mins ) );
}

nemesis_entry *find_nemesis_mut( int nem_id )
{
    if( nem_id <= 0 ) {
        return nullptr;
    }
    for( nemesis_entry &n : state().nemeses ) {
        if( n.id == nem_id ) {
            return &n;
        }
    }
    return nullptr;
}

const nemesis_entry *find_nemesis( int nem_id )
{
    if( nem_id <= 0 ) {
        return nullptr;
    }
    for( const nemesis_entry &n : state().nemeses ) {
        if( n.id == nem_id ) {
            return &n;
        }
    }
    return nullptr;
}

alife_squad *find_squad_mut( int sq_id )
{
    if( sq_id <= 0 ) {
        return nullptr;
    }
    for( alife_squad &s : state().squads ) {
        if( s.id == sq_id ) {
            return &s;
        }
    }
    return nullptr;
}

int count_active_nemeses()
{
    int cnt = 0;
    for( const nemesis_entry &n : state().nemeses ) {
        if( n.alive ) {
            ++cnt;
        }
    }
    return cnt;
}

void prune_defeated_nemeses()
{
    alife_state &st = state();
    int defeated_count = 0;
    for( const nemesis_entry &n : st.nemeses ) {
        if( !n.alive ) {
            ++defeated_count;
        }
    }
    if( defeated_count <= MAX_DEFEATED_HISTORY ) {
        return;
    }
    // Remove oldest defeated entries beyond cap
    int to_remove = defeated_count - MAX_DEFEATED_HISTORY;
    for( auto it = st.nemeses.begin(); it != st.nemeses.end() && to_remove > 0; ) {
        if( !it->alive ) {
            it = st.nemeses.erase( it );
            --to_remove;
        } else {
            ++it;
        }
    }
}

void add_scar_to_nemesis( nemesis_entry &nem, damage_scar_type scar )
{
    if( scar == damage_scar_type::NONE ) {
        return;
    }
    if( std::find( nem.scars.begin(), nem.scars.end(), scar ) == nem.scars.end() ) {
        if( nem.scars.size() < 3 ) {
            nem.scars.push_back( scar );
        }
    }
    if( nem.epithet.empty() || nem.epithet == _( "The Relentless" ) || nem.scars.size() == 1 ) {
        nem.epithet = scar_epithet( scar );
    }
}

void assign_trophy_loot( nemesis_entry &nem )
{
    nem.trophy_items.clear();
    auto try_push = [&]( const std::string &id ) {
        if( item::type_is_defined( itype_id( id ) ) ) {
            nem.trophy_items.push_back( id );
        }
    };

    if( nem.is_human ) {
        try_push( "dog_tag" );
        try_push( "cash_card" );
        if( nem.rank >= nemesis_rank::CAPTAIN ) {
            try_push( "gold_watch" );
            try_push( "bandages" );
        }
        if( nem.rank >= nemesis_rank::WARLORD ) {
            try_push( "badge_marshal" );
            try_push( "grenade" );
        }
    } else {
        try_push( "mutagen" );
        if( nem.rank >= nemesis_rank::CAPTAIN ) {
            try_push( "silver_necklace" );
        }
        if( nem.rank >= nemesis_rank::WARLORD ) {
            try_push( "mutagen_alpha" );
        }
    }

    for( damage_scar_type scar : nem.scars ) {
        switch( scar ) {
            case damage_scar_type::BULLET:
                try_push( "556" );
                try_push( "9mm" );
                break;
            case damage_scar_type::FIRE:
                try_push( "molotov" );
                break;
            case damage_scar_type::CUT_STAB:
                try_push( "knife_combat" );
                break;
            case damage_scar_type::BASH:
                try_push( "crowbar" );
                break;
            case damage_scar_type::ELECTRIC:
                try_push( "radio" );
                break;
            case damage_scar_type::NONE:
                break;
        }
    }
}

void advance_nemesis_rank( nemesis_entry &nem )
{
    if( nem.rank == nemesis_rank::HUNTER && ( nem.encounters >= 2 || nem.kills >= 2 ) ) {
        nem.rank = nemesis_rank::CAPTAIN;
        nem.retinue_size = std::max( nem.retinue_size, 2 );
    }
    if( nem.rank == nemesis_rank::CAPTAIN && ( nem.encounters >= 3 || nem.kills >= 4 ) ) {
        nem.rank = nemesis_rank::WARLORD;
        nem.retinue_size = std::max( nem.retinue_size, 3 );
    }
    assign_trophy_loot( nem );
}

bool is_grace_period_over( const nemesis_entry &nem )
{
    if( nem.provoked_early ) {
        return true;
    }
    const int grace_days = get_grace_period_days();
    if( grace_days <= 0 ) {
        return true;
    }
    const time_duration since_start = calendar::turn - calendar::start_of_game;
    const time_duration since_born = calendar::turn - nem.created_time;
    return since_start >= time_duration::from_days( grace_days ) &&
           since_born >= time_duration::from_days( std::min( 1, grace_days ) );
}

tripoint_abs_omt pick_random_land_omt( const tripoint_abs_omt &center, int min_dist, int max_dist )
{
    for( int attempt = 0; attempt < 16; ++attempt ) {
        const int dx = rng( -max_dist, max_dist );
        const int dy = rng( -max_dist, max_dist );
        if( std::max( std::abs( dx ), std::abs( dy ) ) < min_dist ) {
            continue;
        }
        const tripoint_abs_omt cand( center.xy() + point( dx, dy ), center.z() );
        if( is_omt_passable_surface( cand ) ) {
            return cand;
        }
    }
    return tripoint_abs_omt( center.xy() + point( min_dist, 0 ), center.z() );
}

alife_squad create_squad( squad_archetype arch, const tripoint_abs_omt &pos )
{
    alife_state &st = state();
    alife_squad sq;
    sq.id = st.next_squad_id++;
    sq.archetype = arch;
    sq.name = generate_squad_name( arch, sq.id );
    sq.pos = pos;
    sq.home_pos = pos;
    sq.target_pos = pick_random_land_omt( pos, 4, 16 );
    sq.last_seen_pos = pos;

    switch( arch ) {
        case squad_archetype::RAIDER_BAND:
            sq.faction_id = pick_valid_faction( { "hells_raiders", "no_faction" } );
            sq.leader_type_id = pick_valid_npc_class( { "NC_THUG", "NC_BOUNTY_HUNTER", "NC_DESERTER" } );
            sq.member_count = rng( 2, 4 );
            sq.strength = sq.member_count * rng( 14, 19 );
            sq.loot_tier = rng( 1, 2 );
            for( int i = 0; i < sq.member_count; ++i ) {
                sq.member_type_ids.push_back( pick_valid_npc_class( { "NC_THUG", "NC_SCAVENGER" } ) );
            }
            break;

        case squad_archetype::SCAVENGER_TEAM:
            sq.faction_id = pick_valid_faction( { "wasteland_scavengers", "free_merchants" } );
            sq.leader_type_id = pick_valid_npc_class( { "NC_SCAVENGER", "NC_HUNTER", "NC_SCAVENGER_PREPPER" } );
            sq.member_count = rng( 2, 3 );
            sq.strength = sq.member_count * rng( 11, 16 );
            sq.loot_tier = rng( 1, 3 );
            for( int i = 0; i < sq.member_count; ++i ) {
                sq.member_type_ids.push_back( pick_valid_npc_class( { "NC_SCAVENGER", "NC_HUNTER" } ) );
            }
            break;

        case squad_archetype::FACTION_PATROL:
            sq.faction_id = pick_valid_faction( { "old_guard", "robofac_auxiliaries", "free_merchants" } );
            sq.leader_type_id = pick_valid_npc_class( { "NC_SOLDIER", "NC_OPS", "NC_CITY_COP" } );
            sq.member_count = rng( 2, 4 );
            sq.strength = sq.member_count * rng( 16, 22 );
            sq.loot_tier = rng( 2, 3 );
            for( int i = 0; i < sq.member_count; ++i ) {
                sq.member_type_ids.push_back( pick_valid_npc_class( { "NC_SOLDIER", "NC_CITY_COP" } ) );
            }
            break;

        case squad_archetype::APEX_PACK:
            sq.faction_id.clear();
            sq.leader_type_id = pick_valid_mtype( {
                "mon_zombie_brute", "mon_zombie_predator", "mon_feral_human_axe",
                "mon_zombie_hulk", "mon_mi_go"
            }, "mon_zombie_tough" );
            sq.member_count = rng( 2, 4 );
            sq.strength = sq.member_count * rng( 15, 22 );
            sq.loot_tier = rng( 0, 1 );
            for( int i = 0; i < sq.member_count; ++i ) {
                sq.member_type_ids.push_back( pick_valid_mtype( {
                    "mon_zombie_tough", "mon_feral_human_pipe", "mon_zombie_predator",
                    "mon_zombie_brute"
                }, "mon_zombie" ) );
            }
            break;
    }
    sq.max_strength = sq.strength;
    return sq;
}

int promote_nemesis( bool is_human,
                     const std::string &base_name,
                     const std::string &type_id,
                     const std::string &faction_id,
                     const tripoint_abs_omt &pos,
                     const damage_profile &dmg,
                     damage_scar_type forced_scar,
                     const std::string &origin_reason,
                     bool provoked_early,
                     int existing_squad_id )
{
    if( !is_nemesis_enabled() || count_active_nemeses() >= MAX_ACTIVE_NEMESES ) {
        return 0;
    }

    alife_state &st = state();
    nemesis_entry nem;
    nem.id = st.next_nemesis_id++;
    nem.is_human = is_human;
    nem.base_name = base_name.empty() ? ( is_human ? generate_human_raider_name() : std::string( "Stalker" ) ) : base_name;
    nem.type_id = type_id;
    nem.faction_id = faction_id;
    nem.rank = nemesis_rank::HUNTER;
    nem.dmg_history = dmg;
    nem.origin_reason = origin_reason;
    nem.provoked_early = provoked_early;
    nem.hunting_player = is_grace_period_over( nem );
    nem.pos = pos;
    nem.last_seen_pos = pos;
    nem.last_seen_time = calendar::turn;
    nem.created_time = calendar::turn;
    nem.has_sighting = true;
    nem.hp_pct = 100;
    nem.alive = true;

    damage_scar_type scar = dmg.dominant_scar( 8 );
    if( scar == damage_scar_type::NONE ) {
        scar = forced_scar;
    }
    add_scar_to_nemesis( nem, scar );
    assign_trophy_loot( nem );

    if( existing_squad_id > 0 ) {
        if( alife_squad *sq = find_squad_mut( existing_squad_id ) ) {
            sq->nemesis_id = nem.id;
            sq->name = string_format( _( "%s's Retinue" ), nem.full_name() );
            sq->strength = std::max( sq->strength, 55 );
            sq->max_strength = std::max( sq->max_strength, sq->strength );
            nem.squad_id = sq->id;
            nem.retinue_size = std::max( 1, sq->member_count - 1 );
        }
    }

    if( nem.squad_id == 0 && static_cast<int>( st.squads.size() ) < MAX_ACTIVE_SQUADS ) {
        squad_archetype arch = is_human ? squad_archetype::RAIDER_BAND : squad_archetype::APEX_PACK;
        alife_squad sq = create_squad( arch, pos );
        sq.nemesis_id = nem.id;
        sq.leader_type_id = type_id;
        sq.faction_id = faction_id;
        sq.name = string_format( _( "%s's Retinue" ), nem.full_name() );
        sq.member_count = 2;
        sq.strength = 55;
        sq.max_strength = 55;
        nem.squad_id = sq.id;
        nem.retinue_size = 1;
        st.squads.push_back( std::move( sq ) );
    }

    const std::string log_msg = string_format(
        _( "%s has risen as a Nemesis (%s) — %s." ),
        nem.full_name(), nem.rank_title(), nem.origin_reason );
    push_intel( "NEMESIS", log_msg, nem.pos, true, m_warning );

    const int new_id = nem.id;
    st.nemeses.push_back( std::move( nem ) );
    return new_id;
}

void step_squad_toward( alife_squad &sq, const tripoint_abs_omt &dest )
{
    const point diff = dest.xy() - sq.pos.xy();
    if( diff == point::zero ) {
        return;
    }
    const point step( ( diff.x > 0 ) ? 1 : ( ( diff.x < 0 ) ? -1 : 0 ),
                      ( diff.y > 0 ) ? 1 : ( ( diff.y < 0 ) ? -1 : 0 ) );
    const tripoint_abs_omt cand( sq.pos.xy() + step, sq.pos.z() );
    if( is_omt_passable_surface( cand ) ) {
        sq.pos = cand;
        return;
    }
    // Try cardinal components if diagonal hit water
    if( step.x != 0 ) {
        const tripoint_abs_omt cx( sq.pos.xy() + point( step.x, 0 ), sq.pos.z() );
        if( is_omt_passable_surface( cx ) ) {
            sq.pos = cx;
            return;
        }
    }
    if( step.y != 0 ) {
        const tripoint_abs_omt cy( sq.pos.xy() + point( 0, step.y ), sq.pos.z() );
        if( is_omt_passable_surface( cy ) ) {
            sq.pos = cy;
            return;
        }
    }
    // Retarget around obstacle
    sq.target_pos = pick_random_land_omt( sq.pos, 4, 14 );
}

void record_aftermath( const tripoint_abs_omt &pos, const std::string &summary,
                     int casualties, bool had_gunfire )
{
    alife_state &st = state();
    aftermath_site site;
    site.pos = pos;
    site.summary = summary;
    site.casualties = std::max( 1, casualties );
    site.had_gunfire = had_gunfire;
    site.spawned_debris = false;
    site.timestamp = calendar::turn;
    site.expires_at = calendar::turn + 2_days;
    st.aftermaths.insert( st.aftermaths.begin(), std::move( site ) );
    if( static_cast<int>( st.aftermaths.size() ) > MAX_AFTERMATH_SITES ) {
        st.aftermaths.resize( MAX_AFTERMATH_SITES );
    }
}

void resolve_offline_skirmish( alife_squad &a, alife_squad &b )
{
    const nemesis_entry *nem_a = find_nemesis( a.nemesis_id );
    const nemesis_entry *nem_b = find_nemesis( b.nemesis_id );
    const int bonus_a = ( nem_a && nem_a->alive ) ? ( 15 + static_cast<int>( nem_a->rank ) * 15 ) : 0;
    const int bonus_b = ( nem_b && nem_b->alive ) ? ( 15 + static_cast<int>( nem_b->rank ) * 15 ) : 0;

    const int score_a = a.strength + a.loot_tier * 6 + bonus_a + rng( -12, 12 );
    const int score_b = b.strength + b.loot_tier * 6 + bonus_b + rng( -12, 12 );

    alife_squad &winner = ( score_a >= score_b ) ? a : b;
    alife_squad &loser = ( score_a >= score_b ) ? b : a;

    const int winner_loss_members = one_in( 3 ) ? 1 : 0;
    const int loser_loss_members = rng( 1, std::max( 1, loser.member_count ) );

    winner.member_count = std::max( 1, winner.member_count - winner_loss_members );
    winner.strength = std::max( 12, winner.strength - rng( 6, 14 ) );
    winner.kills += 1;
    winner.loot_tier = std::min( 5, winner.loot_tier + std::max( 1, loser.loot_tier / 2 ) );
    winner.skirmish_cooldown_until = calendar::turn + 2_hours;

    loser.member_count = std::max( 0, loser.member_count - loser_loss_members );
    loser.strength = std::max( 0, loser.strength - rng( 20, 42 ) );
    loser.skirmish_cooldown_until = calendar::turn + 3_hours;

    if( nemesis_entry *wnem = find_nemesis_mut( winner.nemesis_id ) ) {
        wnem->kills += 1;
        advance_nemesis_rank( *wnem );
    }

    const int total_casualties = winner_loss_members + loser_loss_members;
    const bool gunfire = ( a.archetype != squad_archetype::APEX_PACK ||
                           b.archetype != squad_archetype::APEX_PACK );
    const std::string clash_summary = string_format(
        _( "%s clashed with %s (%d down)" ),
        winner.name, loser.name, total_casualties );
    record_aftermath( a.pos, clash_summary, total_casualties, gunfire );

    // Diegetic radio/rumor notification if reasonably close or player carries radio
    const avatar &u = get_avatar();
    const int dist = rl_dist( u.pos_abs_omt().xy(), a.pos.xy() );
    const bool has_radio = player_has_radio();
    const bool can_hear_report = ( dist <= 18 ) || ( has_radio && dist <= 48 );
    if( can_hear_report && ( calendar::turn - state().last_rumor_time ) >= 90_minutes ) {
        state().last_rumor_time = calendar::turn;
        const std::string bear = format_bearing_dist( u.pos_abs_omt(), a.pos );
        if( has_radio ) {
            push_intel( "RADIO", string_format(
                _( "Static breaks on the band: %s near %s." ), clash_summary, bear ),
                a.pos, true, m_info );
        } else {
            push_intel( "RUMOR", string_format(
                _( "Distant %s echoes from %s — %s." ),
                gunfire ? _( "gunfire" ) : _( "roars and shrieks" ),
                bear, clash_summary ),
                a.pos, true, m_info );
        }
    } else {
        push_intel( "CLASH", clash_summary, a.pos, false );
    }

    // Path 3: Offline squad leader rises as Nemesis after 2+ clashes
    if( is_nemesis_enabled() && winner.nemesis_id == 0 && winner.kills >= 2 &&
        ( winner.archetype == squad_archetype::RAIDER_BAND ||
          winner.archetype == squad_archetype::APEX_PACK ) &&
        count_active_nemeses() < MAX_ACTIVE_NEMESES ) {
        const bool is_human = ( winner.archetype != squad_archetype::APEX_PACK );
        damage_profile clash_dmg;
        damage_scar_type scar = damage_scar_type::CUT_STAB;
        if( loser.archetype == squad_archetype::FACTION_PATROL ||
            loser.archetype == squad_archetype::RAIDER_BAND ) {
            clash_dmg.bullet = 25;
            scar = damage_scar_type::BULLET;
        } else {
            clash_dmg.cut_stab = 25;
            scar = damage_scar_type::CUT_STAB;
        }
        std::string base_name;
        if( is_human ) {
            base_name = generate_human_raider_name();
        } else if( mtype_id( winner.leader_type_id ).is_valid() ) {
            base_name = mtype_id( winner.leader_type_id ).obj().nname();
        } else {
            base_name = _( "Wasteland Alpha" );
        }
        promote_nemesis( is_human, base_name, winner.leader_type_id, winner.faction_id,
                         winner.pos, clash_dmg, scar,
                         string_format( _( "Rose after %d wasteland victories" ), winner.kills ),
                         /*provoked_early=*/false, winner.id );
    }

    // If a Nemesis's squad was wiped out in an offline clash, handle Nemesis survival or death
    if( loser.member_count <= 0 && loser.nemesis_id > 0 ) {
        if( nemesis_entry *lnem = find_nemesis_mut( loser.nemesis_id ) ) {
            if( one_in( 2 ) ) {
                // Barely escaped to fight another day
                loser.member_count = 1;
                loser.strength = 25;
                lnem->hp_pct = 35;
                lnem->encounters += 1;
                advance_nemesis_rank( *lnem );
            } else {
                lnem->alive = false;
                lnem->defeated_time = calendar::turn;
                push_intel( "NEMESIS", string_format(
                    _( "Word spreads that %s fell in a wasteland clash near %s." ),
                    lnem->full_name(), format_bearing_dist( u.pos_abs_omt(), loser.pos ) ),
                    loser.pos, dist <= 35, m_info );
            }
        }
    }
}

std::optional<tripoint_bub_ms> find_spawn_tile_in_omt( const tripoint_abs_omt &omt_pos )
{
    map &here = get_map();
    const avatar &u = get_avatar();
    const tripoint_abs_ms omt_origin = project_to<coords::ms>( omt_pos );
    const tripoint_bub_ms base_bub = here.get_bub( omt_origin );

    // Sample points inside the OMT (24x24) avoiding immediate player adjacency
    for( int attempt = 0; attempt < 24; ++attempt ) {
        const tripoint_bub_ms cand( base_bub.x() + rng( 2, SEEX * 2 - 3 ),
                                    base_bub.y() + rng( 2, SEEY * 2 - 3 ),
                                    omt_pos.z() );
        if( !here.inbounds( cand ) ) {
            continue;
        }
        if( rl_dist( cand, u.pos_bub() ) < 14 ) {
            continue;
        }
        if( here.passable( cand ) && g->is_empty( cand ) ) {
            return cand;
        }
    }
    return std::nullopt;
}

void spawn_aftermath_debris( aftermath_site &site )
{
    if( site.spawned_debris ) {
        return;
    }
    map &here = get_map();
    if( !here.inbounds( site.pos ) ) {
        return;
    }
    site.spawned_debris = true;
    const tripoint_abs_ms omt_origin = project_to<coords::ms>( site.pos );
    const tripoint_bub_ms base_bub = here.get_bub( omt_origin );

    const int num_corpses = std::clamp( site.casualties, 1, 4 );
    for( int i = 0; i < num_corpses; ++i ) {
        for( int tries = 0; tries < 8; ++tries ) {
            const tripoint_bub_ms p( base_bub.x() + rng( 3, SEEX * 2 - 4 ),
                                     base_bub.y() + rng( 3, SEEY * 2 - 4 ),
                                     site.pos.z() );
            if( !here.inbounds( p ) || !here.passable( p ) ) {
                continue;
            }
            here.add_corpse( p );
            here.add_field( p, fd_blood, rng( 1, 3 ) );
            if( site.had_gunfire ) {
                static const std::array<const char *, 3> casings = {{
                    "223_casing", "9mm_casing", "308_casing"
                }};
                const itype_id cid( casings[rng( 0, 2 )] );
                if( item::type_is_defined( cid ) ) {
                    here.spawn_item( p, cid, rng( 1, 4 ) );
                }
            }
            break;
        }
    }
}

void configure_nemesis_monster( monster &mon, const nemesis_entry &nem )
{
    mon.alife_nemesis_id = nem.id;
    mon.unique_name = nem.full_name();
    mon.aggro_character = true;
    mon.anger = 100;
    mon.morale = 100;

    // Give trophy items inside monster inventory so they drop cleanly on death
    for( const std::string &tid : nem.trophy_items ) {
        const itype_id it( tid );
        if( item::type_is_defined( it ) ) {
            mon.add_item( item( it, calendar::turn_zero ) );
        }
    }
    apply_monster_bonuses( mon );
    const int target_hp = std::max( 1, mon.get_hp_max() * std::clamp( nem.hp_pct, 15, 100 ) / 100 );
    mon.set_hp( target_hp );
}

void configure_nemesis_npc( npc &guy, const nemesis_entry &nem )
{
    guy.alife_nemesis_id = nem.id;
    guy.name = nem.full_name();
    guy.str_max += 2 + static_cast<int>( nem.rank ) * 2;
    guy.dex_max += 1 + static_cast<int>( nem.rank );
    guy.per_max += 1 + static_cast<int>( nem.rank );
    guy.recalc_hp();
    guy.healall( 200 );
    for( const std::string &tid : nem.trophy_items ) {
        const itype_id it( tid );
        if( item::type_is_defined( it ) ) {
            guy.i_add( item( it, calendar::turn_zero ) );
        }
    }
    apply_npc_bonuses( guy );
}

void materialize_squad( alife_squad &sq )
{
    if( sq.materialized || sq.member_count <= 0 ) {
        return;
    }
    const std::optional<tripoint_bub_ms> center_bub = find_spawn_tile_in_omt( sq.pos );
    if( !center_bub ) {
        return;
    }

    map &here = get_map();
    nemesis_entry *nem = find_nemesis_mut( sq.nemesis_id );
    if( nem && !nem->alive ) {
        nem = nullptr;
    }

    if( sq.archetype == squad_archetype::APEX_PACK ) {
        // Spawn monster leader + packmates
        const mtype_id lead_mt( mtype_id( sq.leader_type_id ).is_valid()
                                ? sq.leader_type_id
                                : std::string( "mon_zombie_brute" ) );
        if( monster *lead = g->place_critter_around( lead_mt, *center_bub, 2 ) ) {
            lead->alife_squad_id = sq.id;
            if( nem ) {
                configure_nemesis_monster( *lead, *nem );
            }
        }
        const int followers = std::max( 0, sq.member_count - 1 );
        for( int i = 0; i < followers; ++i ) {
            const std::string &mstr = i < static_cast<int>( sq.member_type_ids.size() )
                                      ? sq.member_type_ids[i]
                                      : std::string( "mon_zombie_tough" );
            const mtype_id mt( mtype_id( mstr ).is_valid() ? mstr : std::string( "mon_zombie" ) );
            if( monster *m = g->place_critter_around( mt, *center_bub, 4 ) ) {
                m->alife_squad_id = sq.id;
            }
        }
    } else {
        // Spawn human NPC squad
        sq.spawned_npc_ids.clear();
        for( int i = 0; i < sq.member_count; ++i ) {
            const bool is_leader = ( i == 0 );
            const std::string cls_str = is_leader
                                        ? sq.leader_type_id
                                        : ( i < static_cast<int>( sq.member_type_ids.size() )
                                            ? sq.member_type_ids[i]
                                            : sq.leader_type_id );
            const npc_class_id cls_id = npc_class_id( cls_str ).is_valid()
                                        ? npc_class_id( cls_str )
                                        : npc_class_id( "NC_NONE" );

            shared_ptr_fast<npc> guy = make_shared_fast<npc>();
            guy->randomize( cls_id );
            if( !sq.faction_id.empty() && g->faction_manager_ptr &&
                g->faction_manager_ptr->get( faction_id( sq.faction_id ), false ) != nullptr ) {
                guy->set_fac( faction_id( sq.faction_id ) );
            }
            guy->alife_squad_id = sq.id;
            if( sq.archetype == squad_archetype::RAIDER_BAND || ( nem && nem->hunting_player ) ) {
                guy->set_attitude( NPCATT_KILL );
            } else {
                guy->set_attitude( NPCATT_NULL );
            }
            if( is_leader && nem ) {
                configure_nemesis_npc( *guy, *nem );
            }

            const tripoint_bub_ms spawn_bub(
                std::clamp( center_bub->x() + rng( -3, 3 ), 2, MAPSIZE_X - 3 ),
                std::clamp( center_bub->y() + rng( -3, 3 ), 2, MAPSIZE_Y - 3 ),
                center_bub->z() );
            guy->spawn_at_precise( here.get_abs( spawn_bub ) );
            overmap_buffer.insert_npc( guy );
            sq.spawned_npc_ids.push_back( guy->getID().get_value() );
        }
        g->load_npcs();
    }

    sq.materialized = true;
    sq.has_sighting = true;
    sq.last_seen_pos = sq.pos;
    sq.last_seen_time = calendar::turn;

    if( nem ) {
        nem->has_sighting = true;
        nem->last_seen_pos = sq.pos;
        nem->last_seen_time = calendar::turn;
        const std::string alert = string_format(
            _( "You sense danger nearby — %s and their retinue are in the area!" ),
            nem->full_name() );
        push_intel( "NEMESIS", alert, sq.pos, true, m_warning );
    }
}

void materialize_nearby_entities()
{
    if( !is_alife_enabled() || !g ) {
        return;
    }
    const map &here = get_map();
    const avatar &u = get_avatar();
    const tripoint_abs_omt player_omt = u.pos_abs_omt();

    for( aftermath_site &site : state().aftermaths ) {
        if( !site.spawned_debris && site.pos.z() == player_omt.z() && here.inbounds( site.pos ) ) {
            spawn_aftermath_debris( site );
        }
    }

    for( alife_squad &sq : state().squads ) {
        if( sq.materialized || sq.member_count <= 0 ) {
            continue;
        }
        if( sq.pos.z() != player_omt.z() ) {
            continue;
        }
        if( rl_dist( sq.pos.xy(), player_omt.xy() ) <= 2 && here.inbounds( sq.pos ) ) {
            materialize_squad( sq );
        }
    }
}

void reclaim_out_of_bubble_entities()
{
    if( !g || !g->critter_tracker ) {
        return;
    }
    const map &here = get_map();

    for( alife_squad &sq : state().squads ) {
        if( !sq.materialized ) {
            continue;
        }
        // Check if any monster belonging to this squad is still active
        bool any_active_mon = false;
        for( const monster &m : g->all_monsters() ) {
            if( m.alife_squad_id == sq.id && !m.is_dead() ) {
                any_active_mon = true;
                break;
            }
        }
        // Check if any NPC belonging to this squad is still in active_npc
        bool any_active_npc = false;
        for( auto it = sq.spawned_npc_ids.begin(); it != sq.spawned_npc_ids.end(); ) {
            const int nid = *it;
            bool is_active = false;
            for( const npc &guy : g->all_npcs() ) {
                if( guy.getID().get_value() == nid && !guy.is_dead() ) {
                    is_active = true;
                    break;
                }
            }
            if( is_active ) {
                any_active_npc = true;
                ++it;
            } else {
                // If NPC unloaded out of bubble (not dead), remove transient copy from overmap_buffer
                overmap_buffer.remove_npc( character_id( nid ) );
                it = sq.spawned_npc_ids.erase( it );
            }
        }

        if( !any_active_mon && !any_active_npc && !here.inbounds( sq.pos ) ) {
            sq.materialized = false;
        } else if( !any_active_mon && !any_active_npc && sq.spawned_npc_ids.empty() ) {
            sq.materialized = false;
        }
    }
}

void check_player_escape_from_mauler()
{
    alife_state &st = state();
    player_mauler_record &rec = st.recent_mauler;
    if( !rec.active ) {
        return;
    }
    const avatar &u = get_avatar();
    if( ( calendar::turn - rec.timestamp ) > 3_hours ) {
        rec.active = false;
        return;
    }

    const int omt_dist = rl_dist( u.pos_abs_omt().xy(), rec.omt_pos.xy() );
    bool still_close = false;
    if( rec.is_human ) {
        for( const npc &guy : g->all_npcs() ) {
            if( guy.getID().get_value() == rec.npc_id && !guy.is_dead() ) {
                rec.omt_pos = guy.pos_abs_omt();
                if( rl_dist( guy.pos_bub(), u.pos_bub() ) <= 26 ) {
                    still_close = true;
                }
                break;
            }
        }
    } else if( rec.mon_ptr != nullptr ) {
        for( const monster &m : g->all_monsters() ) {
            if( &m == rec.mon_ptr && !m.is_dead() ) {
                rec.omt_pos = m.pos_abs_omt();
                if( rl_dist( m.pos_bub(), u.pos_bub() ) <= 26 ) {
                    still_close = true;
                }
                break;
            }
        }
    }

    // Path 2: Enemy badly wounded / chased the player off and survived
    if( !still_close && omt_dist >= 2 ) {
        if( is_nemesis_enabled() && count_active_nemeses() < MAX_ACTIVE_NEMESES ) {
            promote_nemesis(
                rec.is_human,
                rec.name,
                rec.type_id,
                rec.faction_id,
                rec.omt_pos,
                rec.dmg_taken_by_mauler,
                damage_scar_type::BASH,
                _( "Left you battered and forced your retreat" ),
                /*provoked_early=*/false,
                0 );
        }
        rec.active = false;
    }
}

void sync_survivor_nemesis_encounter( int nem_id, const damage_profile &dmg,
                                      int hp_pct, const tripoint_abs_omt &pos )
{
    nemesis_entry *nem = find_nemesis_mut( nem_id );
    if( !nem || !nem->alive ) {
        return;
    }
    nem->dmg_history.fire += dmg.fire;
    nem->dmg_history.bullet += dmg.bullet;
    nem->dmg_history.cut_stab += dmg.cut_stab;
    nem->dmg_history.bash += dmg.bash;
    nem->dmg_history.electric += dmg.electric;
    nem->hp_pct = std::clamp( hp_pct, 15, 100 );
    nem->pos = pos;
    nem->last_seen_pos = pos;
    nem->last_seen_time = calendar::turn;
    nem->has_sighting = true;
    nem->provoked_early = true;
    nem->hunting_player = true;

    if( dmg.total() >= 10 ) {
        nem->encounters += 1;
        const damage_scar_type new_scar = dmg.dominant_scar( 8 );
        add_scar_to_nemesis( *nem, new_scar );
        advance_nemesis_rank( *nem );
        push_intel( "NEMESIS", string_format(
            _( "%s survived your clash and adapted (%s)." ),
            nem->full_name(), scar_label( new_scar ) ),
            pos, true, m_warning );
    }
}

} // namespace

// --- Public Struct Methods ---

void damage_profile::add( const damage_type_id &dt, int amount )
{
    if( amount <= 0 ) {
        return;
    }
    if( dt == dt_heat ) {
        fire += amount;
    } else if( dt == dt_bullet ) {
        bullet += amount;
    } else if( dt == dt_cut || dt == dt_stab ) {
        cut_stab += amount;
    } else if( dt == dt_bash ) {
        bash += amount;
    } else if( dt == dt_electric ) {
        electric += amount;
    }
}

damage_scar_type damage_profile::dominant_scar( int min_threshold ) const
{
    struct candidate {
        damage_scar_type type;
        int val;
    };
    const std::array<candidate, 5> list = {{
        { damage_scar_type::FIRE, fire },
        { damage_scar_type::BULLET, bullet },
        { damage_scar_type::CUT_STAB, cut_stab },
        { damage_scar_type::BASH, bash },
        { damage_scar_type::ELECTRIC, electric }
    }};
    damage_scar_type best = damage_scar_type::NONE;
    int best_val = min_threshold - 1;
    for( const candidate &c : list ) {
        if( c.val > best_val ) {
            best_val = c.val;
            best = c.type;
        }
    }
    return best;
}

std::string nemesis_entry::full_name() const
{
    if( epithet.empty() ) {
        return base_name;
    }
    return string_format( "%s '%s'", base_name, epithet );
}

std::string nemesis_entry::rank_title() const
{
    switch( rank ) {
        case nemesis_rank::HUNTER:
            return _( "Hunter" );
        case nemesis_rank::CAPTAIN:
            return is_human ? _( "Captain" ) : _( "Alpha" );
        case nemesis_rank::WARLORD:
            return is_human ? _( "Warlord" ) : _( "Apex" );
    }
    return _( "Hunter" );
}

// --- Options ---

bool is_alife_enabled()
{
    if( test_mode ) {
        return false;
    }
    return ::get_option<bool>( "ALIFE_WORLD_SIM" );
}

bool is_nemesis_enabled()
{
    if( test_mode ) {
        return false;
    }
    return ::get_option<bool>( "NEMESIS_SYSTEM" );
}

int get_grace_period_days()
{
    return std::clamp( ::get_option<int>( "NEMESIS_GRACE_DAYS" ), 0, 14 );
}

// --- Lifecycle & Simulation ---

void clear()
{
    alife_state &st = state();
    st.next_squad_id = 1;
    st.next_nemesis_id = 1;
    st.squads.clear();
    st.nemeses.clear();
    st.aftermaths.clear();
    st.intel_log.clear();
    st.last_rumor_time = calendar::before_time_starts;
    st.mon_track.clear();
    st.npc_track.clear();
    st.recent_mauler = player_mauler_record{};
}

void on_new_game()
{
    clear();
    if( !is_alife_enabled() ) {
        return;
    }
    const avatar &u = get_avatar();
    const tripoint_abs_omt center = u.pos_abs_omt();
    alife_state &st = state();

    // Seed initial regional roaming squads across all 4 archetypes outside reality bubble
    static const std::array<squad_archetype, 4> init_arches = {{
        squad_archetype::RAIDER_BAND,
        squad_archetype::SCAVENGER_TEAM,
        squad_archetype::FACTION_PATROL,
        squad_archetype::APEX_PACK
    }};
    for( int i = 0; i < 12; ++i ) {
        const squad_archetype arch = init_arches[i % 4];
        const tripoint_abs_omt pos = pick_random_land_omt( center, 8, 45 );
        st.squads.push_back( create_squad( arch, pos ) );
    }
    push_intel( "RUMOR",
        _( "Your survival instincts prickle — armed bands and apex predators roam the region." ),
        center, false );
}

void tick_15_minutes()
{
    if( !g || ( !is_alife_enabled() && !is_nemesis_enabled() ) ) {
        return;
    }

    alife_state &st = state();
    const avatar &u = get_avatar();
    const tripoint_abs_omt player_omt = u.pos_abs_omt();

    // 1. Prune expired aftermath sites
    for( auto it = st.aftermaths.begin(); it != st.aftermaths.end(); ) {
        if( calendar::turn >= it->expires_at ) {
            it = st.aftermaths.erase( it );
        } else {
            ++it;
        }
    }

    // 2. Heal offline Nemeses and update grace/hunting state
    for( nemesis_entry &nem : st.nemeses ) {
        if( !nem.alive ) {
            continue;
        }
        if( !nem.hunting_player && is_grace_period_over( nem ) ) {
            nem.hunting_player = true;
            push_intel( "NEMESIS", string_format(
                _( "%s has picked up your trail and begun hunting you!" ),
                nem.full_name() ),
                nem.pos, true, m_warning );
        }
        if( alife_squad *sq = find_squad_mut( nem.squad_id ) ) {
            if( !sq->materialized ) {
                nem.hp_pct = std::min( 100, nem.hp_pct + 5 );
                nem.pos = sq->pos;
            }
        }
    }

    if( !is_alife_enabled() ) {
        return;
    }

    // 3. Replenish squads up to ~16 (capped at MAX_ACTIVE_SQUADS = 20)
    const int target_squads = 16;
    if( static_cast<int>( st.squads.size() ) < target_squads ) {
        const squad_archetype arch = static_cast<squad_archetype>( rng( 0, 3 ) );
        const tripoint_abs_omt spawn_pos = pick_random_land_omt( player_omt, 10, 50 );
        st.squads.push_back( create_squad( arch, spawn_pos ) );
    }

    // 4. Move non-materialized squads & update sightings
    for( alife_squad &sq : st.squads ) {
        if( sq.materialized || sq.member_count <= 0 ) {
            continue;
        }

        // Despawn squads that wandered extremely far (> 90 OMTs) unless linked to an active Nemesis
        if( sq.nemesis_id == 0 && rl_dist( sq.pos.xy(), player_omt.xy() ) > 90 ) {
            sq.member_count = 0;
            continue;
        }

        const nemesis_entry *nem = find_nemesis( sq.nemesis_id );
        if( nem && nem->alive && nem->hunting_player ) {
            sq.target_pos = player_omt;
        } else if( rl_dist( sq.pos.xy(), sq.target_pos.xy() ) <= 1 ) {
            sq.target_pos = pick_random_land_omt( sq.home_pos, 4, 22 );
        }

        step_squad_toward( sq, sq.target_pos );

        if( nemesis_entry *nem_mut = find_nemesis_mut( sq.nemesis_id ) ) {
            nem_mut->pos = sq.pos;
        }

        // Update sightings if within player overmap vision / close recon range
        const int dist_p = rl_dist( sq.pos.xy(), player_omt.xy() );
        if( dist_p <= 8 ||
            ( dist_p <= 24 && overmap_buffer.seen_more_than( sq.pos, om_vision_level::outlines ) &&
              one_in( 4 ) ) ) {
            sq.has_sighting = true;
            sq.last_seen_pos = sq.pos;
            sq.last_seen_time = calendar::turn;
            if( nemesis_entry *nem_mut = find_nemesis_mut( sq.nemesis_id ) ) {
                nem_mut->has_sighting = true;
                nem_mut->last_seen_pos = sq.pos;
                nem_mut->last_seen_time = calendar::turn;
            }
        }
    }

    // 5. Resolve up to 2 offline skirmishes between nearby hostile squads
    int skirmishes_this_tick = 0;
    const size_t n = st.squads.size();
    for( size_t i = 0; i < n && skirmishes_this_tick < 2; ++i ) {
        alife_squad &a = st.squads[i];
        if( a.materialized || a.member_count <= 0 || calendar::turn < a.skirmish_cooldown_until ) {
            continue;
        }
        for( size_t j = i + 1; j < n; ++j ) {
            alife_squad &b = st.squads[j];
            if( b.materialized || b.member_count <= 0 || calendar::turn < b.skirmish_cooldown_until ) {
                continue;
            }
            if( a.pos.z() != b.pos.z() || rl_dist( a.pos.xy(), b.pos.xy() ) > 1 ) {
                continue;
            }
            if( !are_archetypes_hostile( a.archetype, b.archetype ) ) {
                continue;
            }
            resolve_offline_skirmish( a, b );
            ++skirmishes_this_tick;
            break;
        }
    }

    // 6. Remove wiped-out squads
    st.squads.erase(
        std::remove_if( st.squads.begin(), st.squads.end(),
                        []( const alife_squad &s ) { return s.member_count <= 0 || s.strength <= 0; } ),
        st.squads.end() );

    // 7. Ambient radio chatter / wasteland rumors if quiet for > 4 hours
    if( ( calendar::turn - st.last_rumor_time ) >= 4_hours && !st.squads.empty() && one_in( 3 ) ) {
        const alife_squad &sample = st.squads[rng( 0, static_cast<int>( st.squads.size() ) - 1 )];
        const int dist = rl_dist( player_omt.xy(), sample.pos.xy() );
        if( player_has_radio() || dist <= 20 ) {
            st.last_rumor_time = calendar::turn;
            const std::string bear = format_bearing_dist( player_omt, sample.pos );
            if( player_has_radio() ) {
                push_intel( "RADIO", string_format(
                    _( "Intercepted chatter: %s spotted moving %s." ),
                    archetype_label( sample.archetype ), bear ),
                    sample.pos, true, m_info );
            } else {
                push_intel( "RUMOR", string_format(
                    _( "Fresh tracks and smoke trails hint at a %s %s." ),
                    archetype_label( sample.archetype ), bear ),
                    sample.pos, true, m_info );
            }
        }
    }

    materialize_nearby_entities();
}

void tick_1_minute()
{
    if( !g || ( !is_alife_enabled() && !is_nemesis_enabled() ) ) {
        return;
    }
    check_player_escape_from_mauler();
    reclaim_out_of_bubble_entities();
    materialize_nearby_entities();
}

void on_reality_bubble_shift()
{
    if( !g || ( !is_alife_enabled() && !is_nemesis_enabled() ) ) {
        return;
    }
    reclaim_out_of_bubble_entities();
    materialize_nearby_entities();
}

// --- Combat & Nemesis Tracking Hooks ---

void record_monster_damage( monster &mon, Creature *source, const damage_type_id &dt, int amount )
{
    if( !is_nemesis_enabled() || amount <= 0 || mon.is_hallucination() || mon.friendly != 0 ) {
        return;
    }
    const bool from_player_side = source && ( source->is_avatar() ||
                                              ( source->as_character() && source->as_character()->is_player_ally() ) );
    if( !from_player_side && mon.alife_nemesis_id == 0 ) {
        return;
    }
    if( mon.alife_nemesis_id == 0 && !is_apex_monster_type( mon.type->id ) ) {
        return;
    }
    tracked_damage &tr = state().mon_track[&mon];
    tr.dmg.add( dt, amount );
    if( from_player_side ) {
        tr.hit_by_player = true;
    }
    tr.last_hit = calendar::turn;
}

void record_npc_damage( npc &guy, Creature *source, const damage_type_id &dt, int amount )
{
    if( !is_nemesis_enabled() || amount <= 0 || guy.is_hallucination() || guy.is_player_ally() ) {
        return;
    }
    const bool from_player_side = source && ( source->is_avatar() ||
                                              ( source->as_character() && source->as_character()->is_player_ally() ) );
    if( !from_player_side && guy.alife_nemesis_id == 0 ) {
        return;
    }
    tracked_damage &tr = state().npc_track[guy.getID().get_value()];
    tr.dmg.add( dt, amount );
    if( from_player_side ) {
        tr.hit_by_player = true;
    }
    tr.last_hit = calendar::turn;
}

void record_player_wounded_by( Creature *source, const damage_type_id &dt, int amount )
{
    if( !is_nemesis_enabled() || !source || amount <= 0 ) {
        return;
    }
    const avatar &u = get_avatar();
    // Trigger mauler tracking when player takes heavy hit or drops below 50% HP
    if( amount < 15 && u.hp_percentage() > 50 ) {
        return;
    }

    alife_state &st = state();
    player_mauler_record &rec = st.recent_mauler;
    if( monster *m = source->as_monster() ) {
        if( m->is_hallucination() || m->friendly != 0 || m->alife_nemesis_id > 0 ||
            !is_apex_monster_type( m->type->id ) ) {
            return;
        }
        rec.active = true;
        rec.is_human = false;
        rec.mon_ptr = m;
        rec.npc_id = 0;
        rec.name = m->type->nname();
        rec.type_id = m->type->id.str();
        rec.faction_id.clear();
        rec.omt_pos = m->pos_abs_omt();
        rec.dmg_taken_by_mauler.add( dt, amount );
        rec.dmg_dealt_to_player += amount;
        rec.timestamp = calendar::turn;
    } else if( npc *guy = source->as_npc() ) {
        if( guy->is_hallucination() || guy->is_player_ally() || guy->alife_nemesis_id > 0 ) {
            return;
        }
        rec.active = true;
        rec.is_human = true;
        rec.mon_ptr = nullptr;
        rec.npc_id = guy->getID().get_value();
        rec.name = guy->get_name();
        rec.type_id = guy->myclass.str();
        rec.faction_id = guy->get_fac_id().str();
        rec.omt_pos = guy->pos_abs_omt();
        rec.dmg_taken_by_mauler.add( dt, amount );
        rec.dmg_dealt_to_player += amount;
        rec.timestamp = calendar::turn;
    }
}

void on_monster_death( monster &mon, map *here, Creature *killer )
{
    alife_state &st = state();
    st.mon_track.erase( &mon );
    if( st.recent_mauler.active && st.recent_mauler.mon_ptr == &mon ) {
        st.recent_mauler.active = false;
    }

    if( mon.alife_squad_id > 0 ) {
        if( alife_squad *sq = find_squad_mut( mon.alife_squad_id ) ) {
            sq->member_count = std::max( 0, sq->member_count - 1 );
            sq->strength = std::max( 0, sq->strength - 18 );
        }
    }

    if( mon.alife_nemesis_id > 0 ) {
        if( nemesis_entry *nem = find_nemesis_mut( mon.alife_nemesis_id ) ) {
            nem->alive = false;
            nem->hp_pct = 0;
            nem->defeated_time = calendar::turn;
            if( here != nullptr ) {
                // Ensure guaranteed bonus faction/trophy loot on the tile if not already in inv
                for( const std::string &tid : nem->trophy_items ) {
                    const itype_id it( tid );
                    if( item::type_is_defined( it ) && one_in( 2 ) ) {
                        here->spawn_item( mon.pos_bub( *here ), it );
                    }
                }
            }
            const bool player_kill = killer && ( killer->is_avatar() ||
                                                 ( killer->as_character() && killer->as_character()->is_player_ally() ) );
            const std::string msg = player_kill
                ? string_format( _( "NEMESIS SLAIN! You have brought down %s (%s)!" ),
                                 nem->full_name(), nem->rank_title() )
                : string_format( _( "Nemesis %s was slain in combat!" ), nem->full_name() );
            push_intel( "NEMESIS", msg, mon.pos_abs_omt(), true, m_good );
            prune_defeated_nemeses();
        }
    }
}

void on_npc_death( npc &guy, map *here, Creature *killer )
{
    alife_state &st = state();
    const int nid = guy.getID().get_value();
    st.npc_track.erase( nid );
    if( st.recent_mauler.active && st.recent_mauler.is_human && st.recent_mauler.npc_id == nid ) {
        st.recent_mauler.active = false;
    }

    if( guy.alife_squad_id > 0 ) {
        if( alife_squad *sq = find_squad_mut( guy.alife_squad_id ) ) {
            sq->member_count = std::max( 0, sq->member_count - 1 );
            sq->strength = std::max( 0, sq->strength - 18 );
            sq->spawned_npc_ids.erase(
                std::remove( sq->spawned_npc_ids.begin(), sq->spawned_npc_ids.end(), nid ),
                sq->spawned_npc_ids.end() );
        }
    }

    if( guy.alife_nemesis_id > 0 ) {
        if( nemesis_entry *nem = find_nemesis_mut( guy.alife_nemesis_id ) ) {
            nem->alive = false;
            nem->hp_pct = 0;
            nem->defeated_time = calendar::turn;
            if( here != nullptr ) {
                for( const std::string &tid : nem->trophy_items ) {
                    const itype_id it( tid );
                    if( item::type_is_defined( it ) ) {
                        here->spawn_item( guy.pos_bub( *here ), it );
                    }
                }
            }
            const bool player_kill = killer && ( killer->is_avatar() ||
                                                 ( killer->as_character() && killer->as_character()->is_player_ally() ) );
            const std::string msg = player_kill
                ? string_format( _( "NEMESIS SLAIN! You defeated %s (%s)!" ),
                                 nem->full_name(), nem->rank_title() )
                : string_format( _( "Nemesis %s has been killed!" ), nem->full_name() );
            push_intel( "NEMESIS", msg, guy.pos_abs_omt(), true, m_good );
            prune_defeated_nemeses();
        }
    }
}

void on_monster_despawn( monster &mon )
{
    alife_state &st = state();
    auto tr_it = st.mon_track.find( &mon );
    const bool was_tracked = ( tr_it != st.mon_track.end() );
    tracked_damage tr;
    if( was_tracked ) {
        tr = tr_it->second;
        st.mon_track.erase( tr_it );
    }
    if( st.recent_mauler.active && st.recent_mauler.mon_ptr == &mon ) {
        st.recent_mauler.mon_ptr = nullptr;
    }

    if( mon.is_dead() || mon.is_hallucination() ) {
        return;
    }

    const int hp_max = std::max( 1, mon.get_hp_max() );
    const int hp_pct = std::clamp( mon.get_hp() * 100 / hp_max, 1, 100 );
    const tripoint_abs_omt omt = mon.pos_abs_omt();

    if( mon.alife_squad_id > 0 ) {
        if( alife_squad *sq = find_squad_mut( mon.alife_squad_id ) ) {
            sq->pos = omt;
            sq->materialized = false;
        }
    }

    if( mon.alife_nemesis_id > 0 ) {
        if( was_tracked && tr.hit_by_player ) {
            sync_survivor_nemesis_encounter( mon.alife_nemesis_id, tr.dmg, hp_pct, omt );
        } else if( nemesis_entry *nem = find_nemesis_mut( mon.alife_nemesis_id ) ) {
            nem->hp_pct = hp_pct;
            nem->pos = omt;
        }
        return;
    }

    // Path 1: Player wounded an apex monster who survived and disengaged
    if( is_nemesis_enabled() && was_tracked && tr.hit_by_player &&
        ( tr.dmg.total() >= 25 || hp_pct <= 75 ) &&
        is_apex_monster_type( mon.type->id ) &&
        count_active_nemeses() < MAX_ACTIVE_NEMESES ) {
        const int new_id = promote_nemesis(
            /*is_human=*/false,
            mon.type->nname(),
            mon.type->id.str(),
            std::string(),
            omt,
            tr.dmg,
            damage_scar_type::CUT_STAB,
            _( "Survived your battle and adapted to your tactics" ),
            /*provoked_early=*/true,
            mon.alife_squad_id );
        if( new_id > 0 ) {
            if( nemesis_entry *nem = find_nemesis_mut( new_id ) ) {
                nem->hp_pct = hp_pct;
            }
            st.recent_mauler.active = false;
        }
    }
}

void on_npc_unload( npc &guy )
{
    alife_state &st = state();
    const int nid = guy.getID().get_value();
    auto tr_it = st.npc_track.find( nid );
    const bool was_tracked = ( tr_it != st.npc_track.end() );
    tracked_damage tr;
    if( was_tracked ) {
        tr = tr_it->second;
        st.npc_track.erase( tr_it );
    }

    if( guy.is_dead() || guy.is_hallucination() ) {
        return;
    }

    const int hp_pct = std::clamp( guy.hp_percentage(), 1, 100 );
    const tripoint_abs_omt omt = guy.pos_abs_omt();

    if( guy.alife_squad_id > 0 ) {
        if( alife_squad *sq = find_squad_mut( guy.alife_squad_id ) ) {
            sq->pos = omt;
        }
    }

    if( guy.alife_nemesis_id > 0 ) {
        if( was_tracked && tr.hit_by_player ) {
            sync_survivor_nemesis_encounter( guy.alife_nemesis_id, tr.dmg, hp_pct, omt );
        } else if( nemesis_entry *nem = find_nemesis_mut( guy.alife_nemesis_id ) ) {
            nem->hp_pct = hp_pct;
            nem->pos = omt;
        }
        return;
    }

    // Path 1: Player wounded a hostile/neutral human survivor who survived & disengaged
    if( is_nemesis_enabled() && was_tracked && tr.hit_by_player && !guy.is_player_ally() &&
        ( tr.dmg.total() >= 20 || hp_pct <= 75 ) &&
        count_active_nemeses() < MAX_ACTIVE_NEMESES ) {
        const int new_id = promote_nemesis(
            /*is_human=*/true,
            guy.get_name(),
            guy.myclass.str(),
            guy.get_fac_id().str(),
            omt,
            tr.dmg,
            damage_scar_type::BULLET,
            _( "Survived your ambush and swore vengeance" ),
            /*provoked_early=*/true,
            guy.alife_squad_id );
        if( new_id > 0 ) {
            if( nemesis_entry *nem = find_nemesis_mut( new_id ) ) {
                nem->hp_pct = hp_pct;
                if( guy.alife_squad_id == 0 ) {
                    if( alife_squad *nsq = find_squad_mut( nem->squad_id ) ) {
                        nsq->materialized = true;
                        nsq->spawned_npc_ids.push_back( nid );
                    }
                }
            }
            guy.alife_nemesis_id = new_id;
            st.recent_mauler.active = false;
        }
    }
}

// --- Stat & Armor Integration ---

static void apply_scar_resistances( Creature &c, const nemesis_entry &nem )
{
    for( damage_scar_type scar : nem.scars ) {
        const int res = scar_resist_amount( nem.rank, scar == damage_scar_type::ELECTRIC );
        switch( scar ) {
            case damage_scar_type::FIRE:
                c.set_armor_res_bonus( c.get_armor_res_bonus( dt_heat ) + res, dt_heat );
                break;
            case damage_scar_type::BULLET:
                c.set_armor_res_bonus( c.get_armor_res_bonus( dt_bullet ) + res, dt_bullet );
                break;
            case damage_scar_type::CUT_STAB:
                c.set_armor_res_bonus( c.get_armor_res_bonus( dt_cut ) + res, dt_cut );
                c.set_armor_res_bonus( c.get_armor_res_bonus( dt_stab ) + res, dt_stab );
                break;
            case damage_scar_type::BASH:
                c.set_armor_res_bonus( c.get_armor_res_bonus( dt_bash ) + res, dt_bash );
                break;
            case damage_scar_type::ELECTRIC:
                c.set_armor_res_bonus( c.get_armor_res_bonus( dt_electric ) + res, dt_electric );
                break;
            case damage_scar_type::NONE:
                break;
        }
    }
    const int rank_idx = static_cast<int>( nem.rank );
    c.set_speed_bonus( c.get_speed_bonus() + 12 + rank_idx * 10 );
    c.set_bash_bonus( c.get_bash_bonus() + 3 + rank_idx * 3 );
    c.set_cut_bonus( c.get_cut_bonus() + 2 + rank_idx * 2 );
    c.set_dodge_bonus( c.get_dodge_bonus() + 1.0f + rank_idx * 1.0f );
}

void apply_monster_bonuses( monster &mon )
{
    if( mon.alife_nemesis_id <= 0 ) {
        return;
    }
    const nemesis_entry *nem = find_nemesis( mon.alife_nemesis_id );
    if( !nem || !nem->alive ) {
        return;
    }
    apply_scar_resistances( mon, *nem );
}

void apply_npc_bonuses( npc &guy )
{
    if( guy.alife_nemesis_id <= 0 ) {
        return;
    }
    const nemesis_entry *nem = find_nemesis( guy.alife_nemesis_id );
    if( !nem || !nem->alive ) {
        return;
    }
    apply_scar_resistances( guy, *nem );
}

int get_nemesis_hp_bonus( const monster &mon )
{
    if( mon.alife_nemesis_id <= 0 || !mon.type ) {
        return 0;
    }
    const nemesis_entry *nem = find_nemesis( mon.alife_nemesis_id );
    if( !nem ) {
        return 0;
    }
    const int base_hp = mon.type->hp;
    switch( nem->rank ) {
        case nemesis_rank::HUNTER:
            return std::max( 25, base_hp * 35 / 100 );
        case nemesis_rank::CAPTAIN:
            return std::max( 55, base_hp * 75 / 100 );
        case nemesis_rank::WARLORD:
            return std::max( 95, base_hp * 130 / 100 );
    }
    return 0;
}

// --- Overmap & UI Integration ---

bool get_overmap_marker( const tripoint_abs_omt &omp, std::string &sym, nc_color &col )
{
    if( !is_alife_enabled() && !is_nemesis_enabled() ) {
        return false;
    }
    const alife_state &st = state();
    for( const nemesis_entry &nem : st.nemeses ) {
        if( nem.alive && nem.has_sighting && nem.last_seen_pos.xy() == omp.xy() &&
            nem.last_seen_pos.z() == omp.z() ) {
            sym = "!";
            col = nem.hunting_player ? c_red : c_magenta;
            return true;
        }
    }
    for( const aftermath_site &site : st.aftermaths ) {
        if( site.pos.xy() == omp.xy() && site.pos.z() == omp.z() ) {
            sym = "X";
            col = c_yellow;
            return true;
        }
    }
    for( const alife_squad &sq : st.squads ) {
        if( sq.has_sighting && sq.last_seen_pos.xy() == omp.xy() && sq.last_seen_pos.z() == omp.z() ) {
            switch( sq.archetype ) {
                case squad_archetype::RAIDER_BAND:
                    sym = "R";
                    col = c_light_red;
                    break;
                case squad_archetype::SCAVENGER_TEAM:
                    sym = "S";
                    col = c_light_cyan;
                    break;
                case squad_archetype::FACTION_PATROL:
                    sym = "P";
                    col = c_light_blue;
                    break;
                case squad_archetype::APEX_PACK:
                    sym = "M";
                    col = c_light_green;
                    break;
            }
            return true;
        }
    }
    return false;
}

void get_overmap_hover_info( const tripoint_abs_omt &omp,
                             std::vector<std::pair<nc_color, std::string>> &out_lines )
{
    if( !is_alife_enabled() && !is_nemesis_enabled() ) {
        return;
    }
    const alife_state &st = state();
    for( const nemesis_entry &nem : st.nemeses ) {
        if( nem.alive && nem.has_sighting && nem.last_seen_pos.xy() == omp.xy() &&
            nem.last_seen_pos.z() == omp.z() ) {
            out_lines.emplace_back(
                c_red,
                string_format( _( "Nemesis Sighting: %s (%s, %s)" ),
                               nem.full_name(), nem.rank_title(), format_age( nem.last_seen_time ) ) );
        }
    }
    for( const aftermath_site &site : st.aftermaths ) {
        if( site.pos.xy() == omp.xy() && site.pos.z() == omp.z() ) {
            out_lines.emplace_back(
                c_yellow,
                string_format( _( "Skirmish Aftermath: %s (%s)" ),
                               site.summary, format_age( site.timestamp ) ) );
        }
    }
    for( const alife_squad &sq : st.squads ) {
        if( sq.has_sighting && sq.last_seen_pos.xy() == omp.xy() && sq.last_seen_pos.z() == omp.z() ) {
            out_lines.emplace_back(
                c_light_cyan,
                string_format( _( "Sighting: %s (~%d, %s)" ),
                               sq.name, sq.member_count, format_age( sq.last_seen_time ) ) );
        }
    }
}

void show_dossier_ui()
{
    const alife_state &st = state();
    const avatar &u = get_avatar();
    const tripoint_abs_omt player_omt = u.pos_abs_omt();

    int active_tab = 0; // 0 = Nemesis Rivals, 1 = A-Life World Activity
    int selected_idx = 0;
    int start_pos = 0;

    catacurses::window w;
    ui_adaptor ui;

    int win_w = FULL_SCREEN_WIDTH;
    int win_h = FULL_SCREEN_HEIGHT;

    ui.on_screen_resize( [&]( ui_adaptor & ui_ad ) {
        win_w = std::min( TERMX, 96 );
        win_h = std::min( TERMY, 32 );
        const point offset( std::max( 0, ( TERMX - win_w ) / 2 ),
                            std::max( 0, ( TERMY - win_h ) / 2 ) );
        w = catacurses::newwin( win_h, win_w, offset );
        ui_ad.position_from_window( w );
    } );
    ui.mark_resize();

    input_context ctxt( "ALIFE_DOSSIER" );
    ctxt.register_action( "QUIT" );
    ctxt.register_action( "NEXT_TAB" );
    ctxt.register_action( "PREV_TAB" );
    ctxt.register_action( "HELP_KEYBINDINGS" );
    ctxt.register_leftright();
    ctxt.register_navigate_ui_list();

    ui.on_redraw( [&]( const ui_adaptor & ) {
        werase( w );
        draw_border( w, BORDER_COLOR, _( "A-Life & Nemesis Dossier" ) );

        // Header tabs & toggles status
        const std::string tab0 = active_tab == 0 ? _( "[1: Nemesis Rivals]" ) : _( " 1: Nemesis Rivals " );
        const std::string tab1 = active_tab == 1 ? _( "[2: A-Life Activity]" ) : _( " 2: A-Life Activity " );
        mvwprintz( w, point( 2, 1 ), active_tab == 0 ? c_yellow : c_light_gray, "%s", tab0 );
        mvwprintz( w, point( 24, 1 ), active_tab == 1 ? c_yellow : c_light_gray, "%s", tab1 );

        const std::string sim_status = string_format(
            _( "A-Life: %s | Nemesis: %s (%d/%d) | Squads: %d/%d" ),
            is_alife_enabled() ? _( "ON" ) : _( "OFF" ),
            is_nemesis_enabled() ? _( "ON" ) : _( "OFF" ),
            count_active_nemeses(), MAX_ACTIVE_NEMESES,
            static_cast<int>( st.squads.size() ), MAX_ACTIVE_SQUADS );
        mvwprintz( w, point( 2, 2 ), c_light_cyan, "%s", trim_by_length( sim_status, win_w - 4 ) );
        mvwhline( w, point( 1, 3 ), LINE_OXOX, win_w - 2 );

        const int body_top = 4;
        const int footer_y = win_h - 2;
        const int body_h = std::max( 6, footer_y - body_top );

        if( active_tab == 0 ) {
            const int list_h = std::max( 4, body_h / 2 );
            const int detail_top = body_top + list_h + 1;
            mvwhline( w, point( 1, detail_top - 1 ), LINE_OXOX, win_w - 2 );

            const int total = static_cast<int>( st.nemeses.size() );
            if( total == 0 ) {
                mvwprintz( w, point( 3, body_top + 1 ), c_dark_gray,
                           _( "No Nemesis rivals recorded yet. Survivors who escape your wrath," ) );
                mvwprintz( w, point( 3, body_top + 2 ), c_dark_gray,
                           _( "foes who drive you off, or victorious squad leaders will rise here." ) );
            } else {
                selected_idx = std::clamp( selected_idx, 0, total - 1 );
                calcStartPos( start_pos, selected_idx, list_h, total );
                for( int i = start_pos; i < std::min( total, start_pos + list_h ); ++i ) {
                    const nemesis_entry &nem = st.nemeses[i];
                    const bool sel = ( i == selected_idx );
                    const nc_color row_col = sel ? hilite( nem.alive ? c_white : c_dark_gray )
                                                 : ( nem.alive ? c_white : c_dark_gray );
                    const std::string status_str = !nem.alive
                                                   ? _( "SLAIN" )
                                                   : ( nem.hunting_player
                                                       ? _( "HUNTING" )
                                                       : _( "ROAMING" ) );
                    const std::string line = string_format(
                        "%-28s %-8s %-8s %s",
                        trim_by_length( nem.full_name(), 28 ),
                        nem.rank_title(),
                        status_str,
                        nem.alive ? format_bearing_dist( player_omt, nem.last_seen_pos ) : format_age( nem.defeated_time ) );
                    mvwprintz( w, point( 2, body_top + ( i - start_pos ) ), row_col, "%s",
                               trim_by_length( line, win_w - 4 ) );
                }

                // Detail pane for selected Nemesis
                const nemesis_entry &sel_nem = st.nemeses[selected_idx];
                int y = detail_top;
                const std::string det_hdr = string_format(
                    "%s (%s %s) — HP %d%% | Retinue: %d | Clashes Won: %d",
                    sel_nem.full_name(),
                    sel_nem.is_human ? _( "Human" ) : _( "Apex" ),
                    sel_nem.rank_title(),
                    sel_nem.hp_pct, sel_nem.retinue_size, sel_nem.kills );
                mvwprintz( w, point( 2, y++ ), sel_nem.alive ? c_light_red : c_light_green, "%s",
                           trim_by_length( det_hdr, win_w - 4 ) );
                if( y < footer_y ) {
                    mvwprintz( w, point( 2, y++ ), c_light_gray, _( "Origin: %s" ),
                               trim_by_length( sel_nem.origin_reason, win_w - 12 ) );
                }
                if( y < footer_y ) {
                    std::string scars_str;
                    for( size_t s = 0; s < sel_nem.scars.size(); ++s ) {
                        if( s > 0 ) {
                            scars_str += ", ";
                        }
                        scars_str += scar_label( sel_nem.scars[s] );
                    }
                    if( scars_str.empty() ) {
                        scars_str = _( "None yet" );
                    }
                    y += fold_and_print( w, point( 2, y ), win_w - 4, c_yellow,
                                         _( "Scars & Adaptations: %s" ), scars_str );
                }
                if( y < footer_y && sel_nem.alive ) {
                    const std::string grace_info = sel_nem.hunting_player
                        ? _( "Actively tracking your trail" )
                        : string_format( _( "Grace period active (%d day setting)" ), get_grace_period_days() );
                    mvwprintz( w, point( 2, y++ ), c_light_cyan,
                               _( "Last Sighting: %s (%s) | %s" ),
                               format_bearing_dist( player_omt, sel_nem.last_seen_pos ),
                               format_age( sel_nem.last_seen_time ), grace_info );
                }
            }
        } else {
            // Tab 1: A-Life Squads + Aftermath + Intel Feed
            const int list_h = std::max( 4, body_h / 2 );
            const int feed_top = body_top + list_h + 1;
            mvwhline( w, point( 1, feed_top - 1 ), LINE_OXOX, win_w - 2 );

            const int total = static_cast<int>( st.squads.size() );
            if( total == 0 ) {
                mvwprintz( w, point( 3, body_top + 1 ), c_dark_gray,
                           _( "No active overmap squads currently tracked." ) );
            } else {
                selected_idx = std::clamp( selected_idx, 0, total - 1 );
                calcStartPos( start_pos, selected_idx, list_h, total );
                for( int i = start_pos; i < std::min( total, start_pos + list_h ); ++i ) {
                    const alife_squad &sq = st.squads[i];
                    const bool sel = ( i == selected_idx );
                    const nc_color row_col = sel ? hilite( c_white ) : c_light_gray;
                    const std::string loc_str = sq.has_sighting
                        ? format_bearing_dist( player_omt, sq.last_seen_pos )
                        : _( "Unconfirmed" );
                    const std::string line = string_format(
                        "%-24s | %-14s | Size:%d Str:%3d | %s",
                        trim_by_length( sq.name, 24 ),
                        archetype_label( sq.archetype ),
                        sq.member_count, sq.strength, loc_str );
                    mvwprintz( w, point( 2, body_top + ( i - start_pos ) ), row_col, "%s",
                               trim_by_length( line, win_w - 4 ) );
                }
            }

            // Bottom pane: Recent Intel & Rumors
            int y = feed_top;
            mvwprintz( w, point( 2, y++ ), c_yellow, _( "Recent Intel, Radio Chatter & Skirmishes:" ) );
            for( size_t i = 0; i < st.intel_log.size() && y < footer_y; ++i ) {
                const intel_entry &ie = st.intel_log[i];
                const std::string entry_line = string_format(
                    "[%s %s] %s", ie.category, format_age( ie.timestamp ), ie.text );
                mvwprintz( w, point( 2, y++ ), c_white, "%s",
                           trim_by_length( entry_line, win_w - 4 ) );
            }
        }

        mvwhline( w, point( 1, footer_y - 1 ), LINE_OXOX, win_w - 2 );
        mvwprintz( w, point( 2, footer_y ), c_light_gray,
                   _( "[LEFT/RIGHT/TAB] Switch Tab   [UP/DOWN] Scroll   [ESC/q] Close" ) );
        wnoutrefresh( w );
    } );

    while( true ) {
        ui_manager::redraw();
        const std::string action = ctxt.handle_input();
        if( action == "QUIT" ) {
            break;
        }
        const int list_count = ( active_tab == 0 )
                               ? static_cast<int>( st.nemeses.size() )
                               : static_cast<int>( st.squads.size() );
        if( action == "LEFT" || action == "RIGHT" || action == "NEXT_TAB" || action == "PREV_TAB" ) {
            active_tab = 1 - active_tab;
            selected_idx = 0;
            start_pos = 0;
        } else if( list_count > 0 ) {
            navigate_ui_list( action, selected_idx, 5, list_count, true );
        }
    }
}

// --- JSON Persistence ---

static void serialize_damage_profile( JsonOut &json, const damage_profile &dp )
{
    json.start_object();
    json.member( "fire", dp.fire );
    json.member( "bullet", dp.bullet );
    json.member( "cut_stab", dp.cut_stab );
    json.member( "bash", dp.bash );
    json.member( "electric", dp.electric );
    json.end_object();
}

static void deserialize_damage_profile( const JsonObject &jo, damage_profile &dp )
{
    jo.read( "fire", dp.fire );
    jo.read( "bullet", dp.bullet );
    jo.read( "cut_stab", dp.cut_stab );
    jo.read( "bash", dp.bash );
    jo.read( "electric", dp.electric );
}

void serialize( JsonOut &json )
{
    const alife_state &st = state();
    json.member( "alife_nemesis" );
    json.start_object();
    json.member( "next_squad_id", st.next_squad_id );
    json.member( "next_nemesis_id", st.next_nemesis_id );
    json.member( "last_rumor_time", st.last_rumor_time );

    json.member( "squads" );
    json.start_array();
    for( const alife_squad &sq : st.squads ) {
        json.start_object();
        json.member( "id", sq.id );
        json.member( "archetype", static_cast<int>( sq.archetype ) );
        json.member( "name", sq.name );
        json.member( "faction_id", sq.faction_id );
        json.member( "leader_type_id", sq.leader_type_id );
        json.member( "member_type_ids", sq.member_type_ids );
        json.member( "pos", sq.pos );
        json.member( "home_pos", sq.home_pos );
        json.member( "target_pos", sq.target_pos );
        json.member( "strength", sq.strength );
        json.member( "max_strength", sq.max_strength );
        json.member( "member_count", sq.member_count );
        json.member( "loot_tier", sq.loot_tier );
        json.member( "kills", sq.kills );
        json.member( "nemesis_id", sq.nemesis_id );
        json.member( "materialized", sq.materialized );
        json.member( "spawned_npc_ids", sq.spawned_npc_ids );
        json.member( "has_sighting", sq.has_sighting );
        json.member( "last_seen_pos", sq.last_seen_pos );
        json.member( "last_seen_time", sq.last_seen_time );
        json.member( "skirmish_cooldown_until", sq.skirmish_cooldown_until );
        json.end_object();
    }
    json.end_array();

    json.member( "nemeses" );
    json.start_array();
    for( const nemesis_entry &nem : st.nemeses ) {
        json.start_object();
        json.member( "id", nem.id );
        json.member( "is_human", nem.is_human );
        json.member( "base_name", nem.base_name );
        json.member( "epithet", nem.epithet );
        json.member( "type_id", nem.type_id );
        json.member( "faction_id", nem.faction_id );
        json.member( "rank", static_cast<int>( nem.rank ) );
        json.member( "scars" );
        json.start_array();
        for( damage_scar_type s : nem.scars ) {
            json.write( static_cast<int>( s ) );
        }
        json.end_array();
        json.member( "dmg_history" );
        serialize_damage_profile( json, nem.dmg_history );
        json.member( "origin_reason", nem.origin_reason );
        json.member( "squad_id", nem.squad_id );
        json.member( "retinue_size", nem.retinue_size );
        json.member( "encounters", nem.encounters );
        json.member( "kills", nem.kills );
        json.member( "hp_pct", nem.hp_pct );
        json.member( "alive", nem.alive );
        json.member( "provoked_early", nem.provoked_early );
        json.member( "hunting_player", nem.hunting_player );
        json.member( "pos", nem.pos );
        json.member( "last_seen_pos", nem.last_seen_pos );
        json.member( "last_seen_time", nem.last_seen_time );
        json.member( "created_time", nem.created_time );
        json.member( "defeated_time", nem.defeated_time );
        json.member( "has_sighting", nem.has_sighting );
        json.member( "trophy_items", nem.trophy_items );
        json.end_object();
    }
    json.end_array();

    json.member( "aftermaths" );
    json.start_array();
    for( const aftermath_site &site : st.aftermaths ) {
        json.start_object();
        json.member( "pos", site.pos );
        json.member( "summary", site.summary );
        json.member( "casualties", site.casualties );
        json.member( "had_gunfire", site.had_gunfire );
        json.member( "spawned_debris", site.spawned_debris );
        json.member( "timestamp", site.timestamp );
        json.member( "expires_at", site.expires_at );
        json.end_object();
    }
    json.end_array();

    json.member( "intel_log" );
    json.start_array();
    for( const intel_entry &ie : st.intel_log ) {
        json.start_object();
        json.member( "timestamp", ie.timestamp );
        json.member( "category", ie.category );
        json.member( "text", ie.text );
        json.member( "pos", ie.pos );
        json.end_object();
    }
    json.end_array();

    json.end_object();
}

void deserialize( const JsonObject &data )
{
    clear();
    if( !data.has_object( "alife_nemesis" ) ) {
        // Legacy save migration: seed regional A-Life smoothly on load
        on_new_game();
        return;
    }

    alife_state &st = state();
    JsonObject root = data.get_object( "alife_nemesis" );
    root.read( "next_squad_id", st.next_squad_id );
    root.read( "next_nemesis_id", st.next_nemesis_id );
    root.read( "last_rumor_time", st.last_rumor_time );

    for( JsonObject jo : root.get_array( "squads" ) ) {
        alife_squad sq;
        int arch_int = 0;
        jo.read( "id", sq.id );
        jo.read( "archetype", arch_int );
        sq.archetype = static_cast<squad_archetype>( std::clamp( arch_int, 0, 3 ) );
        jo.read( "name", sq.name );
        jo.read( "faction_id", sq.faction_id );
        jo.read( "leader_type_id", sq.leader_type_id );
        jo.read( "member_type_ids", sq.member_type_ids );
        jo.read( "pos", sq.pos );
        jo.read( "home_pos", sq.home_pos );
        jo.read( "target_pos", sq.target_pos );
        jo.read( "strength", sq.strength );
        jo.read( "max_strength", sq.max_strength );
        jo.read( "member_count", sq.member_count );
        jo.read( "loot_tier", sq.loot_tier );
        jo.read( "kills", sq.kills );
        jo.read( "nemesis_id", sq.nemesis_id );
        jo.read( "materialized", sq.materialized );
        jo.read( "spawned_npc_ids", sq.spawned_npc_ids );
        jo.read( "has_sighting", sq.has_sighting );
        jo.read( "last_seen_pos", sq.last_seen_pos );
        jo.read( "last_seen_time", sq.last_seen_time );
        jo.read( "skirmish_cooldown_until", sq.skirmish_cooldown_until );
        st.squads.push_back( std::move( sq ) );
    }

    for( JsonObject jo : root.get_array( "nemeses" ) ) {
        nemesis_entry nem;
        int rank_int = 0;
        jo.read( "id", nem.id );
        jo.read( "is_human", nem.is_human );
        jo.read( "base_name", nem.base_name );
        jo.read( "epithet", nem.epithet );
        jo.read( "type_id", nem.type_id );
        jo.read( "faction_id", nem.faction_id );
        jo.read( "rank", rank_int );
        nem.rank = static_cast<nemesis_rank>( std::clamp( rank_int, 0, 2 ) );
        std::vector<int> scar_ints;
        jo.read( "scars", scar_ints );
        for( int s : scar_ints ) {
            nem.scars.push_back( static_cast<damage_scar_type>( std::clamp( s, 0, 5 ) ) );
        }
        if( jo.has_object( "dmg_history" ) ) {
            JsonObject djo = jo.get_object( "dmg_history" );
            deserialize_damage_profile( djo, nem.dmg_history );
        }
        jo.read( "origin_reason", nem.origin_reason );
        jo.read( "squad_id", nem.squad_id );
        jo.read( "retinue_size", nem.retinue_size );
        jo.read( "encounters", nem.encounters );
        jo.read( "kills", nem.kills );
        jo.read( "hp_pct", nem.hp_pct );
        jo.read( "alive", nem.alive );
        jo.read( "provoked_early", nem.provoked_early );
        jo.read( "hunting_player", nem.hunting_player );
        jo.read( "pos", nem.pos );
        jo.read( "last_seen_pos", nem.last_seen_pos );
        jo.read( "last_seen_time", nem.last_seen_time );
        jo.read( "created_time", nem.created_time );
        jo.read( "defeated_time", nem.defeated_time );
        jo.read( "has_sighting", nem.has_sighting );
        jo.read( "trophy_items", nem.trophy_items );
        st.nemeses.push_back( std::move( nem ) );
    }

    for( JsonObject jo : root.get_array( "aftermaths" ) ) {
        aftermath_site site;
        jo.read( "pos", site.pos );
        jo.read( "summary", site.summary );
        jo.read( "casualties", site.casualties );
        jo.read( "had_gunfire", site.had_gunfire );
        jo.read( "spawned_debris", site.spawned_debris );
        jo.read( "timestamp", site.timestamp );
        jo.read( "expires_at", site.expires_at );
        st.aftermaths.push_back( std::move( site ) );
    }

    for( JsonObject jo : root.get_array( "intel_log" ) ) {
        intel_entry ie;
        jo.read( "timestamp", ie.timestamp );
        jo.read( "category", ie.category );
        jo.read( "text", ie.text );
        jo.read( "pos", ie.pos );
        st.intel_log.push_back( std::move( ie ) );
    }
}

} // namespace alife_nemesis
