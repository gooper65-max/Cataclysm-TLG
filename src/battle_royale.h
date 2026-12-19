#pragma once
#ifndef CATA_SRC_BATTLE_ROYALE_H
#define CATA_SRC_BATTLE_ROYALE_H

#include <string>
#include <utility>
#include <vector>

#include "calendar.h"
#include "color.h"
#include "coordinates.h"

class Creature;
class JsonObject;
class JsonOut;
class map;
class npc;

namespace battle_royale
{

static constexpr int TOTAL_CONTENDERS = 99;
static constexpr int MAX_ONLINE_CONTENDERS = 6;
static constexpr int MAX_KILL_FEED = 30;
static constexpr int ARENA_INITIAL_RADIUS = 26; // ~52x52 OMT arena

enum class ai_archetype : int {
    AGGRESSIVE_HUNTER = 0,
    CAUTIOUS_LOOTER = 1,
    SUPPLY_AMBUSHER = 2,
    SCAVENGER_NOMAD = 3
};

struct contender {
    int id = 0; // 1..99
    std::string name;
    ai_archetype archetype = ai_archetype::SCAVENGER_NOMAD;
    tripoint_abs_omt pos;
    int hp_pct = 100;
    int gear_tier = 1; // 1 (Common) .. 5 (Mythic)
    bool has_ranged = false;
    int kills = 0;
    bool alive = true;
    bool materialized = false;
    int spawned_npc_id = -1;
    std::string killed_by;
};

struct supply_drop {
    int id = 0;
    tripoint_abs_omt pos;
    int phase = 1;
    bool spawned_items = false;
    bool claimed = false;
    time_point dropped_at = calendar::turn_zero;
};

struct kill_feed_entry {
    time_point when = calendar::turn_zero;
    std::string message;
};

// State queries
bool is_active();
int alive_count();
int player_kills();
int current_phase();
float current_radius();
bool is_pos_in_safe_zone( const tripoint_abs_omt &pos );

// Lifecycle hooks
void clear();
void on_new_game();
void on_reality_bubble_shift();
void tick_1_minute();
void tick_5_minutes();

// Combat / NPC sync hooks
void on_npc_death( const npc &guy, map *here, Creature *killer );
void on_npc_unload( const npc &guy );

// Overmap & HUD integration
bool get_overmap_marker( const tripoint_abs_omt &omp, std::string &sym, nc_color &color );
void get_overmap_hover_info( const tripoint_abs_omt &omp,
                             std::vector<std::pair<nc_color, std::string>> &out_lines );
std::string get_hud_status_line();

// UI popups
void show_leaderboard_ui();

// Save / Load
void serialize( JsonOut &json );
void deserialize( const JsonObject &jo );

} // namespace battle_royale

#endif // CATA_SRC_BATTLE_ROYALE_H
