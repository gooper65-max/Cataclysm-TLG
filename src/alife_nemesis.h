#pragma once
#ifndef CATA_SRC_ALIFE_NEMESIS_H
#define CATA_SRC_ALIFE_NEMESIS_H

#include <string>
#include <vector>

#include "calendar.h"
#include "color.h"
#include "coordinates.h"
#include "type_id.h"

class Creature;
class JsonObject;
class JsonOut;
class map;
class monster;
class npc;

namespace alife_nemesis
{

static constexpr int MAX_ACTIVE_SQUADS = 20;
static constexpr int MAX_ACTIVE_NEMESES = 6;
static constexpr int MAX_AFTERMATH_SITES = 24;
static constexpr int MAX_INTEL_LOG = 36;
static constexpr int MAX_DEFEATED_HISTORY = 12;

enum class squad_archetype : int {
    RAIDER_BAND = 0,
    SCAVENGER_TEAM = 1,
    FACTION_PATROL = 2,
    APEX_PACK = 3
};

enum class damage_scar_type : int {
    NONE = 0,
    FIRE = 1,
    BULLET = 2,
    CUT_STAB = 3,
    BASH = 4,
    ELECTRIC = 5
};

enum class nemesis_rank : int {
    HUNTER = 0,
    CAPTAIN = 1,
    WARLORD = 2
};

struct damage_profile {
    int fire = 0;
    int bullet = 0;
    int cut_stab = 0;
    int bash = 0;
    int electric = 0;

    int total() const {
        return fire + bullet + cut_stab + bash + electric;
    }

    void add( const damage_type_id &dt, int amount );
    damage_scar_type dominant_scar( int min_threshold = 12 ) const;
};

struct nemesis_entry {
    int id = 0;
    bool is_human = false;
    std::string base_name;
    std::string epithet;
    std::string type_id;
    std::string faction_id;
    nemesis_rank rank = nemesis_rank::HUNTER;
    std::vector<damage_scar_type> scars;
    damage_profile dmg_history;
    std::string origin_reason;
    int squad_id = 0;
    int retinue_size = 1;
    int encounters = 1;
    int kills = 0;
    int hp_pct = 100;
    bool alive = true;
    bool provoked_early = false;
    bool hunting_player = false;
    tripoint_abs_omt pos;
    tripoint_abs_omt last_seen_pos;
    time_point last_seen_time = calendar::before_time_starts;
    time_point created_time = calendar::turn_zero;
    time_point defeated_time = calendar::before_time_starts;
    bool has_sighting = false;
    std::vector<std::string> trophy_items;

    std::string full_name() const;
    std::string rank_title() const;
};

struct alife_squad {
    int id = 0;
    squad_archetype archetype = squad_archetype::RAIDER_BAND;
    std::string name;
    std::string faction_id;
    std::string leader_type_id;
    std::vector<std::string> member_type_ids;
    tripoint_abs_omt pos;
    tripoint_abs_omt home_pos;
    tripoint_abs_omt target_pos;
    int strength = 40;
    int max_strength = 40;
    int member_count = 3;
    int loot_tier = 1;
    int kills = 0;
    int nemesis_id = 0;
    bool materialized = false;
    std::vector<int> spawned_npc_ids;
    bool has_sighting = false;
    tripoint_abs_omt last_seen_pos;
    time_point last_seen_time = calendar::before_time_starts;
    time_point skirmish_cooldown_until = calendar::turn_zero;
};

struct aftermath_site {
    tripoint_abs_omt pos;
    std::string summary;
    int casualties = 2;
    bool had_gunfire = true;
    bool spawned_debris = false;
    time_point timestamp = calendar::turn_zero;
    time_point expires_at = calendar::turn_zero;
};

struct intel_entry {
    time_point timestamp = calendar::turn_zero;
    std::string category;
    std::string text;
    tripoint_abs_omt pos;
};

// Option helpers
bool is_alife_enabled();
bool is_nemesis_enabled();
int get_grace_period_days();

// Lifecycle & Simulation
void clear();
void on_new_game();
void tick_15_minutes();
void tick_1_minute();
void on_reality_bubble_shift();

// Combat & Nemesis tracking hooks
void record_monster_damage( monster &mon, Creature *source, const damage_type_id &dt, int amount );
void record_npc_damage( npc &guy, Creature *source, const damage_type_id &dt, int amount );
void record_player_wounded_by( Creature *source, const damage_type_id &dt, int amount );

void on_monster_death( monster &mon, map *here, Creature *killer );
void on_npc_death( npc &guy, map *here, Creature *killer );
void on_monster_despawn( monster &mon );
void on_npc_unload( npc &guy );

// Stat & Armor integration
void apply_monster_bonuses( monster &mon );
void apply_npc_bonuses( npc &guy );
int get_nemesis_hp_bonus( const monster &mon );

// Overmap & UI integration
bool get_overmap_marker( const tripoint_abs_omt &omp, std::string &sym, nc_color &col );
void get_overmap_hover_info( const tripoint_abs_omt &omp,
                             std::vector<std::pair<nc_color, std::string>> &out_lines );
void show_dossier_ui();

// Persistence
void serialize( JsonOut &json );
void deserialize( const JsonObject &data );

} // namespace alife_nemesis

#endif // CATA_SRC_ALIFE_NEMESIS_H
