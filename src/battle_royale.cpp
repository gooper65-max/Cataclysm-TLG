#include "battle_royale.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <sstream>
#include <utility>

#include "avatar.h"
#include "bodypart.h"
#include "character_id.h"
#include "coordinates.h"
#include "creature.h"
#include "creature_tracker.h"
#include "damage.h"
#include "faction.h"
#include "game.h"
#include "game_constants.h"
#include "item.h"
#include "item_factory.h"
#include "loot_rarity.h"
#include "json.h"
#include "map.h"
#include "memory_fast.h"
#include "messages.h"
#include "monster.h"
#include "mtype.h"
#include "npc.h"
#include "npc_class.h"
#include "output.h"
#include "overmapbuffer.h"
#include "rng.h"
#include "scenario.h"
#include "string_formatter.h"
#include "translations.h"
#include "type_id.h"
#include "uilist.h"

extern bool test_mode;

namespace battle_royale
{

namespace
{

struct phase_def {
    int phase_num;
    int start_hour;
    int shrink_end_hour;
    float start_radius;
    float end_radius;
    int storm_dmg_per_min;
    bool spawn_horrors;
};

// 6 phases across ~4 in-game days (~96 hours)
constexpr std::array<phase_def, 6> PHASES = {{
    { 1,  0, 18, 26.0f, 19.0f,  2, false },
    { 2, 18, 36, 19.0f, 13.0f,  4, false },
    { 3, 36, 54, 13.0f,  8.0f,  7, false },
    { 4, 54, 72,  8.0f,  4.5f, 11, true  },
    { 5, 72, 86,  4.5f,  2.0f, 16, true  },
    { 6, 86, 98,  2.0f,  0.0f, 24, true  }
}};

struct match_state {
    bool active = false;
    bool victory_shown = false;
    time_point start_time = calendar::turn_zero;
    tripoint_abs_omt arena_center;
    tripoint_abs_omt next_center;
    int phase = 1;
    float radius = static_cast<float>( ARENA_INITIAL_RADIUS );
    float next_radius = 19.0f;
    int p_kills = 0;
    int drops_claimed = 0;
    int next_drop_id = 1;
    int last_drop_phase = 0;
    std::vector<contender> contenders;
    std::vector<supply_drop> drops;
    std::vector<kill_feed_entry> kill_feed;
};

match_state &state()
{
    static match_state st;
    return st;
}

float omt_dist_2d( const tripoint_abs_omt &a, const tripoint_abs_omt &b )
{
    const float dx = static_cast<float>( a.x() - b.x() );
    const float dy = static_cast<float>( a.y() - b.y() );
    return std::hypot( dx, dy );
}

void push_kill_feed( const std::string &msg, const game_message_type type = m_info )
{
    match_state &st = state();
    st.kill_feed.push_back( { calendar::turn, msg } );
    if( static_cast<int>( st.kill_feed.size() ) > MAX_KILL_FEED ) {
        st.kill_feed.erase( st.kill_feed.begin() );
    }
    add_msg( type, "[BR] %s", msg );
}

std::string random_contender_name( const int idx )
{
    static const std::array<const char *, 24> firsts = {{
        "Alex", "Morgan", "Vex", "Kira", "Dante", "Elena", "Marcus", "Sora",
        "Jules", "Reyes", "Nadia", "Cole", "Tessa", "Viktor", "Yuki", "Owen",
        "Zara", "Devon", "Mina", "Caleb", "Freya", "Rico", "Sasha", "Grant"
    }};
    static const std::array<const char *, 24> lasts = {{
        "Vance", "Cho", "Kowalski", "Mercer", "Hale", "Ortiz", "Novak", "Sato",
        "Cross", "Bishop", "Keller", "Ramos", "Ward", "Volkov", "Chen", "Blake",
        "Frost", "Reeves", "Park", "Steele", "Thorne", "Vega", "Mori", "Stone"
    }};
    const std::string f = firsts[rng( 0, static_cast<int>( firsts.size() ) - 1 )];
    const std::string l = lasts[rng( 0, static_cast<int>( lasts.size() ) - 1 )];
    return string_format( "%s %s #%d", f, l, idx );
}

std::string archetype_name( const ai_archetype a )
{
    switch( a ) {
        case ai_archetype::AGGRESSIVE_HUNTER:
            return _( "Hunter" );
        case ai_archetype::CAUTIOUS_LOOTER:
            return _( "Looter" );
        case ai_archetype::SUPPLY_AMBUSHER:
            return _( "Ambusher" );
        case ai_archetype::SCAVENGER_NOMAD:
        default:
            return _( "Nomad" );
    }
}

std::string pick_valid_item( const std::vector<std::string> &candidates )
{
    std::vector<std::string> valid;
    for( const std::string &cid : candidates ) {
        if( item::type_is_defined( itype_id( cid ) ) ) {
            valid.push_back( cid );
        }
    }
    if( valid.empty() ) {
        return std::string();
    }
    return random_entry( valid );
}

void spawn_supply_drop_for_phase( const int phase_num )
{
    match_state &st = state();
    const float max_r = std::max( 1.5f, st.next_radius * 0.8f );
    const float angle = static_cast<float>( rng_float( 0.0, 6.283185 ) );
    const float dist = static_cast<float>( rng_float( 0.0, max_r ) );

    supply_drop d;
    d.id = st.next_drop_id++;
    d.phase = phase_num;
    d.pos = tripoint_abs_omt(
                st.next_center.x() + static_cast<int>( std::lround( std::cos( angle ) * dist ) ),
                st.next_center.y() + static_cast<int>( std::lround( std::sin( angle ) * dist ) ),
                0 );
    d.dropped_at = calendar::turn;
    st.drops.push_back( d );

    add_msg( m_good,
             _( "[BR] SUPPLY DROP #%d incoming at (%d, %d)!  High-tier weapons, armor, and meds spotted on overmap." ),
             d.id, d.pos.x(), d.pos.y() );
}

void update_zone_phase()
{
    match_state &st = state();
    const double elapsed_hrs = to_turns<double>( calendar::turn - st.start_time ) / 600.0;

    int new_phase = 6;
    for( const phase_def &pd : PHASES ) {
        if( elapsed_hrs < pd.shrink_end_hour ) {
            new_phase = pd.phase_num;
            break;
        }
    }

    const phase_def &cur = PHASES[std::clamp( new_phase - 1, 0, 5 )];
    if( new_phase != st.phase ) {
        st.phase = new_phase;
        // Shift next_center slightly inward for organic final-circle placement
        const int shift = std::max( 1, static_cast<int>( cur.end_radius * 0.3f ) );
        st.next_center = tripoint_abs_omt(
                             st.arena_center.x() + rng( -shift, shift ),
                             st.arena_center.y() + rng( -shift, shift ),
                             0 );
        st.next_radius = cur.end_radius;
        add_msg( m_warning,
                 _( "[BR] ZONE PHASE %d STARTED!  Safe zone shrinking to radius %d OMTs.  %d/100 alive." ),
                 st.phase, static_cast<int>( std::ceil( st.next_radius ) ), alive_count() );
        if( st.last_drop_phase < st.phase ) {
            st.last_drop_phase = st.phase;
            spawn_supply_drop_for_phase( st.phase );
        }
    }

    const double span = std::max( 1.0, static_cast<double>( cur.shrink_end_hour - cur.start_hour ) );
    const double frac = std::clamp( ( elapsed_hrs - cur.start_hour ) / span, 0.0, 1.0 );
    st.radius = static_cast<float>( cur.start_radius + ( cur.end_radius - cur.start_radius ) * frac );
}

std::optional<tripoint_bub_ms> find_bubble_spawn_for_omt( const tripoint_abs_omt &omt )
{
    map &here = get_map();
    const tripoint_abs_ms abs_ms( omt.x() * 24 + 12, omt.y() * 24 + 12, omt.z() );
    if( !here.inbounds( abs_ms ) ) {
        return std::nullopt;
    }
    const tripoint_bub_ms bub = here.get_bub( abs_ms );
    if( bub.x() < 4 || bub.x() > MAPSIZE_X - 5 || bub.y() < 4 || bub.y() > MAPSIZE_Y - 5 ) {
        return std::nullopt;
    }
    return bub;
}

void equip_contender_npc( npc &guy, const contender &c )
{
    // Equip tier-matched melee weapon & armor
    std::vector<std::string> melee_pool;
    std::vector<std::string> armor_pool;
    if( c.gear_tier >= 4 ) {
        melee_pool = { "katana", "broadsword", "halberd", "warhammer", "battleaxe", "nodachi" };
        armor_pool = { "armor_plate", "survivor_suit", "helmet_army", "ballistic_vest_esapi" };
    } else if( c.gear_tier >= 2 ) {
        melee_pool = { "machete", "fire_ax", "spear_steel", "bat_metal", "knife_combat" };
        armor_pool = { "kevlar", "jacket_leather", "helmet_riot", "boots_combat" };
    } else {
        melee_pool = { "crowbar", "bat", "knife_butcher", "pipe", "hatchet" };
        armor_pool = { "jacket_jean", "hoodie", "backpack" };
    }

    const int min_rarity = std::clamp( c.gear_tier - 1, 0, 4 );
    const std::string mw = pick_valid_item( melee_pool );
    if( !mw.empty() ) {
        item weap( itype_id( mw ), calendar::turn );
        loot_rarity::roll_item( weap, min_rarity );
        guy.wield( weap );
    }
    const std::string ar = pick_valid_item( armor_pool );
    if( !ar.empty() ) {
        item arm( itype_id( ar ), calendar::turn );
        loot_rarity::roll_item( arm, min_rarity );
        guy.wear_item( arm, false );
    }

    // Rare ranged weapon if contender scavenged one
    if( c.has_ranged ) {
        const std::string gw = pick_valid_item( { "glock_19", "remington_870", "m4a1", "mp5", "ruger_1022", "crossbow" } );
        if( !gw.empty() ) {
            item gun( itype_id( gw ), calendar::turn );
            loot_rarity::roll_item( gun, min_rarity );
            guy.i_add( gun );
        }
    }
}

void materialize_nearby_contenders_and_drops()
{
    match_state &st = state();
    if( !st.active || !g ) {
        return;
    }
    map &here = get_map();
    const avatar &you = get_avatar();
    const tripoint_abs_omt p_omt = you.pos_abs_omt();

    // 1. Spawn supply drop loot if player enters its OMT
    for( supply_drop &d : st.drops ) {
        if( d.spawned_items ) {
            continue;
        }
        if( omt_dist_2d( d.pos, p_omt ) <= 1.5f ) {
            if( const std::optional<tripoint_bub_ms> bub = find_bubble_spawn_for_omt( d.pos ) ) {
                d.spawned_items = true;
                d.claimed = true;
                st.drops_claimed++;
                const std::vector<std::string> drop_melee = { "katana", "broadsword", "halberd", "warhammer", "fire_ax" };
                const std::vector<std::string> drop_ranged = { "m4a1", "remington_870", "glock_19", "laser_rifle", "mp5" };
                const std::vector<std::string> drop_armor = { "ballistic_vest_esapi", "helmet_army", "survivor_suit", "armor_plate" };
                const std::vector<std::string> drop_meds = { "bandages", "firstaid", "disinfectant", "morphine" };

                for( const auto &pool : { drop_melee, drop_ranged, drop_armor, drop_meds } ) {
                    const std::string id = pick_valid_item( pool );
                    if( !id.empty() ) {
                        item drop_it( itype_id( id ), calendar::turn );
                        loot_rarity::roll_item( drop_it, 2 ); // Supply drops guarantee Rare / Epic / Mythic!
                        here.add_item_or_charges( *bub, drop_it );
                    }
                }
                add_msg( m_good,
                         _( "[BR] You reached Supply Drop #%d!  High-tier weapons, armor, and medical supplies are scattered nearby." ),
                         d.id );
            }
        }
    }

    // 2. Materialize up to MAX_ONLINE_CONTENDERS nearby alive contenders
    int online_count = 0;
    for( const contender &c : st.contenders ) {
        if( c.alive && c.materialized ) {
            online_count++;
        }
    }

    for( contender &c : st.contenders ) {
        if( online_count >= MAX_ONLINE_CONTENDERS ) {
            break;
        }
        if( !c.alive || c.materialized ) {
            continue;
        }
        if( omt_dist_2d( c.pos, p_omt ) > 2.2f ) {
            continue;
        }
        const std::optional<tripoint_bub_ms> bub = find_bubble_spawn_for_omt( c.pos );
        if( !bub ) {
            continue;
        }

        const npc_class_id cls_id = npc_class_id( "NC_SCAVENGER" ).is_valid()
                                    ? npc_class_id( "NC_SCAVENGER" )
                                    : npc_class_id( "NC_NONE" );
        shared_ptr_fast<npc> guy = make_shared_fast<npc>();
        guy->randomize( cls_id );
        guy->name = string_format( "[BR] %s", c.name );
        guy->set_attitude( NPCATT_KILL );
        equip_contender_npc( *guy, c );

        const tripoint_bub_ms spawn_bub(
            std::clamp( bub->x() + rng( -3, 3 ), 2, MAPSIZE_X - 3 ),
            std::clamp( bub->y() + rng( -3, 3 ), 2, MAPSIZE_Y - 3 ),
            bub->z() );
        guy->spawn_at_precise( here.get_abs( spawn_bub ) );
        overmap_buffer.insert_npc( guy );

        c.materialized = true;
        c.spawned_npc_id = guy->getID().get_value();
        online_count++;
        add_msg( m_warning, _( "[BR] Rival contender spotted nearby: %s (%s, Tier %d)!" ),
                 c.name, archetype_name( c.archetype ), c.gear_tier );
    }
    if( online_count > 0 ) {
        g->load_npcs();
    }
}

void check_victory()
{
    match_state &st = state();
    if( !st.active || st.victory_shown || test_mode ) {
        return;
    }
    if( alive_count() <= 1 ) {
        st.victory_shown = true;
        const int hrs = static_cast<int>( to_turns<double>( calendar::turn - st.start_time ) / 600.0 );
        const std::string summary = string_format(
            _( "=== VICTORY ROYALE! #1 / 100 ===\n\n"
               "You are the last survivor standing!\n\n"
               "  Placement:           #1 / 100\n"
               "  Your Eliminations:   %d\n"
               "  Supply Drops Looted: %d\n"
               "  Final Zone Phase:    Phase %d\n"
               "  Time Survived:       %d hours\n\n"
               "Press any key to end the match and return to the main menu." ),
            st.p_kills, st.drops_claimed, st.phase, hrs );
        popup( summary );
        st.active = false;
        if( g ) {
            g->uquit = QUIT_NOSAVED;
        }
    }
}

} // namespace

bool is_active()
{
    return state().active;
}

int alive_count()
{
    const match_state &st = state();
    if( !st.active ) {
        return 0;
    }
    int n = 1; // the player
    for( const contender &c : st.contenders ) {
        if( c.alive ) {
            n++;
        }
    }
    return n;
}

int player_kills()
{
    return state().p_kills;
}

int current_phase()
{
    return state().phase;
}

float current_radius()
{
    return state().radius;
}

bool is_pos_in_safe_zone( const tripoint_abs_omt &pos )
{
    const match_state &st = state();
    if( !st.active ) {
        return true;
    }
    return omt_dist_2d( pos, st.arena_center ) <= st.radius;
}

void clear()
{
    state() = match_state{};
}

void on_new_game()
{
    clear();
    if( test_mode || !g ) {
        return;
    }
    const scenario *scen = get_scenario();
    if( scen == nullptr || scen->ident().str() != "battle_royale_100" ) {
        return;
    }

    match_state &st = state();
    st.active = true;
    st.victory_shown = false;
    st.start_time = calendar::turn;

    const tripoint_abs_omt p_omt = get_avatar().pos_abs_omt();
    // Anchor the ~52x52 OMT arena around the player's drop region
    st.arena_center = tripoint_abs_omt( p_omt.x() + rng( -10, 10 ), p_omt.y() + rng( -10, 10 ), 0 );
    st.next_center = st.arena_center;
    st.phase = 1;
    st.radius = static_cast<float>( ARENA_INITIAL_RADIUS );
    st.next_radius = PHASES[0].end_radius;

    st.contenders.clear();
    st.contenders.reserve( TOTAL_CONTENDERS );
    for( int i = 1; i <= TOTAL_CONTENDERS; ++i ) {
        const float angle = static_cast<float>( rng_float( 0.0, 6.283185 ) );
        const float dist = static_cast<float>( rng_float( 4.0, ARENA_INITIAL_RADIUS - 1.0 ) );
        contender c;
        c.id = i;
        c.name = random_contender_name( i );
        c.archetype = static_cast<ai_archetype>( rng( 0, 3 ) );
        c.pos = tripoint_abs_omt(
                    st.arena_center.x() + static_cast<int>( std::lround( std::cos( angle ) * dist ) ),
                    st.arena_center.y() + static_cast<int>( std::lround( std::sin( angle ) * dist ) ),
                    0 );
        c.hp_pct = 100;
        c.gear_tier = 1;
        c.has_ranged = false;
        c.alive = true;
        st.contenders.push_back( std::move( c ) );
    }

    st.last_drop_phase = 1;
    spawn_supply_drop_for_phase( 1 );

    add_msg( m_good,
             _( "[BR] BATTLE ROYALE STARTED!  100 survivors dropped into the arena.  Stay inside the safe ring (check overmap) and be the last one alive!" ) );
}

void on_reality_bubble_shift()
{
    if( !is_active() ) {
        return;
    }
    materialize_nearby_contenders_and_drops();
}

void tick_1_minute()
{
    match_state &st = state();
    if( !st.active || test_mode || !g ) {
        return;
    }

    update_zone_phase();

    avatar &you = get_avatar();
    const tripoint_abs_omt p_omt = you.pos_abs_omt();
    if( !is_pos_in_safe_zone( p_omt ) ) {
        const phase_def &cur = PHASES[std::clamp( st.phase - 1, 0, 5 )];
        add_msg( m_bad,
                 _( "[BR] The Portal Storm tears at you!  Move toward (%d, %d) to reach the safe zone!" ),
                 st.arena_center.x(), st.arena_center.y() );
        you.apply_damage( nullptr, bodypart_id( "torso" ), cur.storm_dmg_per_min );

        // Late-phase Portal Storm spawns nether horrors if player lingers outside
        if( cur.spawn_horrors && one_in( 4 ) ) {
            static const std::array<const char *, 4> horrors = {{
                "mon_kreck", "mon_gracken", "mon_blank", "mon_shadow"
            }};
            const mtype_id mt( horrors[rng( 0, 3 )] );
            if( mt.is_valid() ) {
                g->place_critter_around( mt, you.pos_bub(), 8 );
                add_msg( m_bad, _( "[BR] A horror tears out of the Portal Storm nearby!" ) );
            }
        }
    }

    materialize_nearby_contenders_and_drops();
    check_victory();
}

void tick_5_minutes()
{
    match_state &st = state();
    if( !st.active || test_mode || !g ) {
        return;
    }

    const phase_def &cur = PHASES[std::clamp( st.phase - 1, 0, 5 )];

    // 1. Offline contender movement, scavenging & storm attrition
    for( contender &c : st.contenders ) {
        if( !c.alive || c.materialized ) {
            continue;
        }

        // Choose movement target: safe zone center, or unclaimed supply drop for ambushers/hunters
        tripoint_abs_omt goal = st.next_center;
        if( ( c.archetype == ai_archetype::SUPPLY_AMBUSHER ||
              c.archetype == ai_archetype::AGGRESSIVE_HUNTER ) &&
            is_pos_in_safe_zone( c.pos ) ) {
            for( const supply_drop &d : st.drops ) {
                if( !d.claimed && omt_dist_2d( c.pos, d.pos ) <= 10.0f ) {
                    goal = d.pos;
                    break;
                }
            }
        }

        // Step 1 OMT toward goal if outside safe zone or periodically while roaming
        const bool outside = !is_pos_in_safe_zone( c.pos );
        if( outside || one_in( 2 ) ) {
            const int dx = ( goal.x() > c.pos.x() ) ? 1 : ( ( goal.x() < c.pos.x() ) ? -1 : 0 );
            const int dy = ( goal.y() > c.pos.y() ) ? 1 : ( ( goal.y() < c.pos.y() ) ? -1 : 0 );
            c.pos = tripoint_abs_omt( c.pos.x() + dx, c.pos.y() + dy, 0 );
        }

        // Offline scavenging: upgrade melee/armor tier; guns remain rare (~15% chance)
        if( !outside && c.gear_tier < 5 && one_in( 18 ) ) {
            c.gear_tier++;
            if( !c.has_ranged && one_in( 7 ) ) {
                c.has_ranged = true;
            }
        }

        // Offline Portal Storm damage
        if( !is_pos_in_safe_zone( c.pos ) ) {
            c.hp_pct -= cur.storm_dmg_per_min * 2;
            if( c.hp_pct <= 0 ) {
                c.alive = false;
                c.killed_by = "Portal Storm";
                push_kill_feed( string_format( _( "%s was consumed by the Portal Storm.  (%d/100 alive)" ),
                                               c.name, alive_count() ), m_info );
                continue;
            }
        }

        // Offline creature encounters (Cataclysm monsters roam the whole arena!)
        if( one_in( 55 ) ) {
            const int monster_threat = rng( 12, 42 ) + st.phase * 5;
            const int defense = c.gear_tier * 8 + ( c.has_ranged ? 10 : 0 );
            const int dmg = std::max( 5, monster_threat - defense / 2 );
            c.hp_pct -= dmg;
            if( c.hp_pct <= 0 ) {
                static const std::array<const char *, 6> killers = {{
                    "a Zombie Brute", "a Feral Hunter", "a Zombie Hulk",
                    "a Mi-Go", "a Shocker Brute", "a pack of zombies"
                }};
                const std::string killer = killers[rng( 0, 5 )];
                c.alive = false;
                c.killed_by = killer;
                push_kill_feed( string_format( _( "%s was killed by %s.  (%d/100 alive)" ),
                                               c.name, killer, alive_count() ), m_info );
            }
        }
    }

    // 2. Offline contender-vs-contender clashes when two alive offline contenders meet
    const int n = static_cast<int>( st.contenders.size() );
    for( int i = 0; i < n; ++i ) {
        contender &a = st.contenders[i];
        if( !a.alive || a.materialized ) {
            continue;
        }
        for( int j = i + 1; j < n; ++j ) {
            contender &b = st.contenders[j];
            if( !b.alive || b.materialized ) {
                continue;
            }
            if( omt_dist_2d( a.pos, b.pos ) > 1.0f ) {
                continue;
            }
            // Probabilistic duel weighted by gear tier, ranged rarity, and HP
            const int power_a = a.gear_tier * 18 + ( a.has_ranged ? 22 : 0 ) + a.hp_pct / 2 + rng( 0, 35 );
            const int power_b = b.gear_tier * 18 + ( b.has_ranged ? 22 : 0 ) + b.hp_pct / 2 + rng( 0, 35 );
            contender &winner = ( power_a >= power_b ) ? a : b;
            contender &loser = ( power_a >= power_b ) ? b : a;

            loser.alive = false;
            loser.killed_by = winner.name;
            winner.kills++;
            winner.hp_pct = std::max( 20, winner.hp_pct - rng( 12, 35 ) );
            winner.gear_tier = std::min( 5, std::max( winner.gear_tier, loser.gear_tier ) );
            if( loser.has_ranged ) {
                winner.has_ranged = true;
            }
            const std::string weapon_tag = winner.has_ranged ? _( "Ranged" ) : _( "Melee" );
            push_kill_feed( string_format( _( "%s eliminated %s (%s).  (%d/100 alive)" ),
                                           winner.name, loser.name, weapon_tag, alive_count() ), m_info );
            break;
        }
    }

    check_victory();
}

void on_npc_death( const npc &guy, map * /*here*/, Creature *killer )
{
    match_state &st = state();
    if( !st.active ) {
        return;
    }
    const int npc_id = guy.getID().get_value();
    for( contender &c : st.contenders ) {
        if( c.alive && c.materialized && c.spawned_npc_id == npc_id ) {
            c.alive = false;
            c.materialized = false;
            c.spawned_npc_id = -1;
            if( killer != nullptr && killer->is_avatar() ) {
                st.p_kills++;
                c.killed_by = "You";
                push_kill_feed( string_format( _( "YOU eliminated %s!  (%d/100 alive | Your kills: %d)" ),
                                               c.name, alive_count(), st.p_kills ), m_good );
            } else {
                const std::string kname = killer ? killer->disp_name() : _( "the wasteland" );
                c.killed_by = kname;
                push_kill_feed( string_format( _( "%s was eliminated by %s.  (%d/100 alive)" ),
                                               c.name, kname, alive_count() ), m_info );
            }
            check_victory();
            return;
        }
    }
}

void on_npc_unload( const npc &guy )
{
    match_state &st = state();
    if( !st.active ) {
        return;
    }
    const int npc_id = guy.getID().get_value();
    for( contender &c : st.contenders ) {
        if( c.alive && c.materialized && c.spawned_npc_id == npc_id ) {
            c.materialized = false;
            c.spawned_npc_id = -1;
            c.pos = guy.pos_abs_omt();
            const int cur_hp = guy.get_hp( bodypart_id( "torso" ) );
            const int max_hp = std::max( 1, guy.get_hp_max( bodypart_id( "torso" ) ) );
            c.hp_pct = std::clamp( ( cur_hp * 100 ) / max_hp, 10, 100 );
            return;
        }
    }
}

bool get_overmap_marker( const tripoint_abs_omt &omp, std::string &sym, nc_color &color )
{
    const match_state &st = state();
    if( !st.active || omp.z() != 0 ) {
        return false;
    }

    // 1. Supply Drops (bright gold 'D')
    for( const supply_drop &d : st.drops ) {
        if( !d.claimed && d.pos.xy() == omp.xy() ) {
            sym = "D";
            color = c_yellow;
            return true;
        }
    }

    // 2. Current safe ring perimeter (cyan 'o')
    const float dist_cur = omt_dist_2d( omp, st.arena_center );
    if( std::abs( dist_cur - st.radius ) <= 0.55f ) {
        sym = "o";
        color = c_light_cyan;
        return true;
    }

    // 3. Next safe ring perimeter (yellow '.')
    const float dist_next = omt_dist_2d( omp, st.next_center );
    if( st.next_radius > 0.5f && std::abs( dist_next - st.next_radius ) <= 0.55f ) {
        sym = ".";
        color = c_yellow;
        return true;
    }

    return false;
}

void get_overmap_hover_info( const tripoint_abs_omt &omp,
                             std::vector<std::pair<nc_color, std::string>> &out_lines )
{
    const match_state &st = state();
    if( !st.active ) {
        return;
    }
    const bool safe = is_pos_in_safe_zone( omp );
    out_lines.emplace_back(
        safe ? c_light_cyan : c_light_red,
        string_format( _( "[BR] ALIVE: %d/100 | Phase %d (R:%d) | %s" ),
                       alive_count(), st.phase, static_cast<int>( std::ceil( st.radius ) ),
                       safe ? _( "SAFE ZONE" ) : _( "PORTAL STORM!" ) ) );
    for( const supply_drop &d : st.drops ) {
        if( !d.claimed && d.pos.xy() == omp.xy() ) {
            out_lines.emplace_back(
                c_yellow,
                string_format( _( "[BR] UNCLAIMED SUPPLY DROP #%d (High-tier loot!)" ), d.id ) );
        }
    }
}

std::string get_hud_status_line()
{
    const match_state &st = state();
    if( !st.active || !g ) {
        return std::string();
    }
    const bool safe = is_pos_in_safe_zone( get_avatar().pos_abs_omt() );
    return string_format(
               _( "BR %d/100 | P%d R:%d | %s | Kills:%d" ),
               alive_count(), st.phase, static_cast<int>( std::ceil( st.radius ) ),
               safe ? _( "SAFE" ) : _( "STORM!" ), st.p_kills );
}

void show_leaderboard_ui()
{
    const match_state &st = state();
    if( !st.active ) {
        popup( _( "No Battle Royale match is currently active.\nStart a new character with the 'Battle Royale (100 Survivors)' scenario to play!" ) );
        return;
    }

    // Find current Kill Leader
    std::string leader_name = _( "You" );
    int leader_kills = st.p_kills;
    for( const contender &c : st.contenders ) {
        if( c.alive && c.kills > leader_kills ) {
            leader_kills = c.kills;
            leader_name = c.name;
        }
    }

    std::ostringstream oss;
    oss << string_format( _( "=== BATTLE ROYALE: %d / 100 ALIVE ===\n" ), alive_count() );
    oss << string_format( _( "Zone Phase: %d  |  Safe Radius: %d OMTs  |  Center: (%d, %d)\n" ),
                          st.phase, static_cast<int>( std::ceil( st.radius ) ),
                          st.arena_center.x(), st.arena_center.y() );
    oss << string_format( _( "Your Kills: %d  |  Kill Leader: %s (%d kills)  |  Drops Claimed: %d\n\n" ),
                          st.p_kills, leader_name, leader_kills, st.drops_claimed );

    oss << _( "--- Active Supply Drops ---\n" );
    bool any_drop = false;
    for( const supply_drop &d : st.drops ) {
        if( !d.claimed ) {
            oss << string_format( _( "  Drop #%d (Phase %d) at OMT (%d, %d)\n" ),
                                  d.id, d.phase, d.pos.x(), d.pos.y() );
            any_drop = true;
        }
    }
    if( !any_drop ) {
        oss << _( "  None unclaimed.\n" );
    }

    oss << _( "\n--- Recent Kill Feed ---\n" );
    const int start_idx = std::max( 0, static_cast<int>( st.kill_feed.size() ) - 10 );
    if( st.kill_feed.empty() ) {
        oss << _( "  No eliminations yet.\n" );
    } else {
        for( int i = static_cast<int>( st.kill_feed.size() ) - 1; i >= start_idx; --i ) {
            oss << "  - " << st.kill_feed[i].message << "\n";
        }
    }

    popup( oss.str() );
}

void serialize( JsonOut &json )
{
    const match_state &st = state();
    json.member( "battle_royale_active", st.active );
    if( !st.active ) {
        return;
    }
    json.member( "battle_royale_data" );
    json.start_object();
    json.member( "start_time", st.start_time );
    json.member( "arena_center", st.arena_center );
    json.member( "next_center", st.next_center );
    json.member( "phase", st.phase );
    json.member( "radius", st.radius );
    json.member( "next_radius", st.next_radius );
    json.member( "p_kills", st.p_kills );
    json.member( "drops_claimed", st.drops_claimed );
    json.member( "next_drop_id", st.next_drop_id );
    json.member( "last_drop_phase", st.last_drop_phase );

    json.member( "contenders" );
    json.start_array();
    for( const contender &c : st.contenders ) {
        json.start_object();
        json.member( "id", c.id );
        json.member( "name", c.name );
        json.member( "archetype", static_cast<int>( c.archetype ) );
        json.member( "pos", c.pos );
        json.member( "hp_pct", c.hp_pct );
        json.member( "gear_tier", c.gear_tier );
        json.member( "has_ranged", c.has_ranged );
        json.member( "kills", c.kills );
        json.member( "alive", c.alive );
        json.member( "materialized", c.materialized );
        json.member( "spawned_npc_id", c.spawned_npc_id );
        json.member( "killed_by", c.killed_by );
        json.end_object();
    }
    json.end_array();

    json.member( "drops" );
    json.start_array();
    for( const supply_drop &d : st.drops ) {
        json.start_object();
        json.member( "id", d.id );
        json.member( "pos", d.pos );
        json.member( "phase", d.phase );
        json.member( "spawned_items", d.spawned_items );
        json.member( "claimed", d.claimed );
        json.member( "dropped_at", d.dropped_at );
        json.end_object();
    }
    json.end_array();

    json.end_object();
}

void deserialize( const JsonObject &jo )
{
    clear();
    if( !jo.has_bool( "battle_royale_active" ) || !jo.get_bool( "battle_royale_active" ) ) {
        return;
    }
    if( !jo.has_object( "battle_royale_data" ) ) {
        return;
    }
    match_state &st = state();
    st.active = true;
    JsonObject data = jo.get_object( "battle_royale_data" );
    data.read( "start_time", st.start_time );
    data.read( "arena_center", st.arena_center );
    data.read( "next_center", st.next_center );
    data.read( "phase", st.phase );
    data.read( "radius", st.radius );
    data.read( "next_radius", st.next_radius );
    data.read( "p_kills", st.p_kills );
    data.read( "drops_claimed", st.drops_claimed );
    data.read( "next_drop_id", st.next_drop_id );
    data.read( "last_drop_phase", st.last_drop_phase );

    if( data.has_array( "contenders" ) ) {
        for( JsonObject co : data.get_array( "contenders" ) ) {
            contender c;
            co.read( "id", c.id );
            co.read( "name", c.name );
            int arch = 0;
            co.read( "archetype", arch );
            c.archetype = static_cast<ai_archetype>( arch );
            co.read( "pos", c.pos );
            co.read( "hp_pct", c.hp_pct );
            co.read( "gear_tier", c.gear_tier );
            co.read( "has_ranged", c.has_ranged );
            co.read( "kills", c.kills );
            co.read( "alive", c.alive );
            co.read( "materialized", c.materialized );
            co.read( "spawned_npc_id", c.spawned_npc_id );
            co.read( "killed_by", c.killed_by );
            st.contenders.push_back( std::move( c ) );
        }
    }
    if( data.has_array( "drops" ) ) {
        for( JsonObject do_obj : data.get_array( "drops" ) ) {
            supply_drop d;
            do_obj.read( "id", d.id );
            do_obj.read( "pos", d.pos );
            do_obj.read( "phase", d.phase );
            do_obj.read( "spawned_items", d.spawned_items );
            do_obj.read( "claimed", d.claimed );
            do_obj.read( "dropped_at", d.dropped_at );
            st.drops.push_back( std::move( d ) );
        }
    }
}

} // namespace battle_royale
