#include "combat_overhaul.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "calendar.h"
#include "character.h"
#include "creature.h"
#include "creature_tracker.h"
#include "damage.h"
#include "effect_source.h"
#include "flag.h"
#include "game.h"
#include "item.h"
#include "map.h"
#include "mapdata.h"
#include "messages.h"
#include "monster.h"
#include "mtype.h"
#include "npc.h"
#include "proc_anim.h"
#include "rng.h"
#include "sounds.h"
#include "string_formatter.h"
#include "translations.h"
#include "type_id.h"
#include "vehicle.h"
#include "vpart_position.h"

static const damage_type_id damage_bash( "bash" );
static const damage_type_id damage_cut( "cut" );
static const damage_type_id damage_electric( "electric" );
static const damage_type_id damage_heat( "heat" );
static const damage_type_id damage_stab( "stab" );

static const efftype_id effect_bleed( "bleed" );
static const efftype_id effect_onfire( "onfire" );
static const efftype_id effect_posture_broken( "posture_broken" );
static const efftype_id effect_sensor_stun( "sensor_stun" );
static const efftype_id effect_suppressed( "suppressed" );

static const flag_id flag_ALIEN_PHASE( "ALIEN_PHASE" );
static const flag_id flag_ARMOR_ABLATION( "ARMOR_ABLATION" );
static const flag_id flag_EMP_WEAPON( "EMP_WEAPON" );
static const flag_id flag_MYTHIC_TIER( "MYTHIC_TIER" );
static const flag_id flag_PLASMA_BURN( "PLASMA_BURN" );
static const flag_id flag_SHIELD_PIERCE( "SHIELD_PIERCE" );

static const material_id material_alien_alloy( "alien_alloy" );
static const material_id material_superalloy( "superalloy" );

namespace combat_overhaul
{

namespace
{

aim_tier g_player_aim_tier = aim_tier::aimed;
const Creature *g_locked_target = nullptr;

bool is_hostile_pair( const Creature &a, const Creature &b )
{
    if( &a == &b || b.is_dead_state() ) {
        return false;
    }
    return a.attitude_to( b ) == Creature::Attitude::HOSTILE;
}

bool is_visible_to_player( const Creature &c )
{
    if( c.is_avatar() ) {
        return true;
    }
    if( !g ) {
        return false;
    }
    const Character &you = get_player_character();
    return you.sees( get_map(), c );
}

void ensure_posture_initialized( Creature &c )
{
    if( c.combat_posture < 0 ) {
        c.combat_posture = get_max_posture( c );
    }
}

} // namespace

// ============================================================================
// Stance helpers
// ============================================================================

std::string stance_name( const combat_stance s )
{
    switch( s ) {
        case combat_stance::aggressive:
            return _( "Aggressive" );
        case combat_stance::guard:
            return _( "Guard/Parry" );
        case combat_stance::balanced:
        default:
            return _( "Balanced" );
    }
}

std::string stance_short_label( const combat_stance s )
{
    switch( s ) {
        case combat_stance::aggressive:
            return _( "AGG" );
        case combat_stance::guard:
            return _( "GRD" );
        case combat_stance::balanced:
        default:
            return _( "BAL" );
    }
}

combat_stance next_stance( const combat_stance s )
{
    switch( s ) {
        case combat_stance::balanced:
            return combat_stance::aggressive;
        case combat_stance::aggressive:
            return combat_stance::guard;
        case combat_stance::guard:
        default:
            return combat_stance::balanced;
    }
}

void cycle_player_stance( Character &you )
{
    const combat_stance cur = static_cast<combat_stance>( you.combat_stance_val );
    const combat_stance nxt = next_stance( cur );
    you.combat_stance_val = static_cast<int>( nxt );

    switch( nxt ) {
        case combat_stance::aggressive:
            add_msg( m_warning,
                     _( "Combat stance: <color_light_red>Aggressive</color> (+damage & posture break, slower recovery)." ) );
            proc_anim::trigger_combat_popup( you.pos_abs(), _( "AGGRESSIVE" ), 255, 110, 90 );
            proc_anim::trigger_combat_bubble( &you, you.pos_abs(),
                                              _( "Stance: Aggressive" ),
                                              proc_anim::bubble_tone::crit_hit, 1900 );
            break;
        case combat_stance::guard:
            add_msg( m_info,
                     _( "Combat stance: <color_light_cyan>Guard/Parry</color> (halves posture loss, enables riposte)." ) );
            proc_anim::trigger_combat_popup( you.pos_abs(), _( "GUARD" ), 95, 225, 255 );
            proc_anim::trigger_combat_bubble( &you, you.pos_abs(),
                                              _( "Stance: Guard/Parry" ),
                                              proc_anim::bubble_tone::block_parry, 1900 );
            break;
        case combat_stance::balanced:
        default:
            add_msg( m_neutral, _( "Combat stance: <color_white>Balanced</color>." ) );
            proc_anim::trigger_combat_popup( you.pos_abs(), _( "BALANCED" ), 220, 220, 220 );
            proc_anim::trigger_combat_bubble( &you, you.pos_abs(),
                                              _( "Stance: Balanced" ),
                                              proc_anim::bubble_tone::neutral, 1700 );
            break;
    }
}

void evaluate_ai_stance( Creature &c )
{
    if( c.is_avatar() || c.is_dead_state() ) {
        return;
    }

    const int max_p = get_max_posture( c );
    const int cur_p = get_cur_posture( c );
    const float posture_ratio = max_p > 0 ? static_cast<float>( cur_p ) / static_cast<float>( max_p ) :
                                1.0f;
    const int max_hp = std::max( 1, c.get_hp_max() );
    const float hp_ratio = static_cast<float>( c.get_hp() ) / static_cast<float>( max_hp );

    // Intelligent humanoids (NPCs, Battle Royale survivors, Nemesis) and tough monsters adapt stances.
    if( c.has_effect( effect_posture_broken ) ) {
        c.combat_stance_val = static_cast<int>( combat_stance::balanced );
        return;
    }

    if( c.has_effect( effect_suppressed ) || posture_ratio < 0.35f || hp_ratio < 0.35f ) {
        // Defensive posture when low on poise, hurt, or under heavy fire.
        c.combat_stance_val = static_cast<int>( combat_stance::guard );
        return;
    }

    // Check if an adjacent hostile is staggered -> switch to Aggressive to punish!
    const map &here = get_map();
    const creature_tracker &creatures = get_creature_tracker();
    const tripoint_bub_ms pos = c.pos_bub( here );
    bool adjacent_staggered_foe = false;
    bool adjacent_foe = false;

    for( const tripoint_bub_ms &p : here.points_in_radius( pos, 1 ) ) {
        if( p == pos ) {
            continue;
        }
        const Creature *other = creatures.creature_at( p );
        if( other && is_hostile_pair( c, *other ) ) {
            adjacent_foe = true;
            if( is_posture_broken( *other ) ) {
                adjacent_staggered_foe = true;
                break;
            }
        }
    }

    if( adjacent_staggered_foe ) {
        c.combat_stance_val = static_cast<int>( combat_stance::aggressive );
    } else if( adjacent_foe && posture_ratio > 0.75f && hp_ratio > 0.65f ) {
        // Confident high-poise combatants occasionally press aggressively.
        if( c.is_npc() ) {
            c.combat_stance_val = static_cast<int>( combat_stance::aggressive );
        } else {
            c.combat_stance_val = static_cast<int>( combat_stance::balanced );
        }
    } else {
        c.combat_stance_val = static_cast<int>( combat_stance::balanced );
    }
}

// ============================================================================
// Posture / Poise
// ============================================================================

int get_max_posture( const Creature &c )
{
    int base = 80;
    const int size_idx = static_cast<int>( c.get_size() ); // tiny=1..huge=5
    base += ( size_idx - 2 ) * 22;

    if( const Character *ch = c.as_character() ) {
        base += ch->get_str() * 4;
        base += static_cast<int>( ch->get_melee() * 5.0f );
    } else if( const monster *m = c.as_monster() ) {
        base += std::clamp( m->get_hp_max() / 4, 0, 140 );
        base += m->type->melee_skill * 4;
    }

    return std::clamp( base, 45, 320 );
}

int get_cur_posture( const Creature &c )
{
    if( c.combat_posture < 0 ) {
        return get_max_posture( c );
    }
    return std::clamp( c.combat_posture, 0, get_max_posture( c ) );
}

float get_posture_ratio( const Creature &c )
{
    const int max_p = get_max_posture( c );
    if( max_p <= 0 ) {
        return 1.0f;
    }
    return std::clamp( static_cast<float>( get_cur_posture( c ) ) / static_cast<float>( max_p ),
                       0.0f, 1.0f );
}

bool is_posture_broken( const Creature &c )
{
    return c.has_effect( effect_posture_broken );
}

bool deal_posture_damage( Creature &target, Creature *source, int amount,
                          const bool is_ranged_suppression )
{
    if( amount <= 0 || target.is_dead_state() || target.is_hallucination() ) {
        return false;
    }
    ensure_posture_initialized( target );

    // Guard stance reduces incoming posture damage by 45% (unless already broken).
    if( !is_posture_broken( target ) &&
        static_cast<combat_stance>( target.combat_stance_val ) == combat_stance::guard ) {
        amount = std::max( 1, static_cast<int>( std::round( amount * 0.55f ) ) );
    }

    target.combat_posture = std::max( 0, target.combat_posture - amount );

    if( target.combat_posture <= 0 && !target.has_effect( effect_posture_broken ) ) {
        // Posture broken! Stagger target and reset poise bar partially after stagger expires.
        const time_duration stagger_dur = is_ranged_suppression ? 2_turns : 3_turns;
        target.add_effect( effect_source( source ), effect_posture_broken, stagger_dur );
        target.combat_posture = get_max_posture( target ) / 2;

        if( is_visible_to_player( target ) ) {
            proc_anim::trigger_tinted_hit_reaction( &target, proc_anim::flash_style::posture_break,
                                                    target.is_avatar() );
            proc_anim::trigger_camera_shake( target.is_avatar() ? 0.28f : 0.18f, 240 );
            proc_anim::trigger_combat_popup( target.pos_abs(), _( "STAGGER!" ), 255, 215, 65 );
            proc_anim::trigger_combat_bubble( &target, target.pos_abs(),
                                              target.is_avatar() ? _( "Your posture breaks — STAGGERED!" )
                                              : _( "Posture shattered — STAGGER!" ),
                                              proc_anim::bubble_tone::stagger_gold, 2800 );
            sfx::play_variant_sound( "melee_hit_flesh", "bash",
                                     sfx::get_heard_volume( target.pos_bub() ),
                                     sfx::get_heard_angle( target.pos_bub() ), 0.72, 0.85 );
            if( !target.is_avatar() ) {
                add_msg( m_good, _( "%s's posture shatters—wide open for a critical strike!" ),
                         target.disp_name( false, true ) );
            }
        }
        return true;
    }
    return false;
}

void process_creature_turn( Creature &c )
{
    if( c.is_dead_state() ) {
        clear_locked_target_if( &c );
        return;
    }

    ensure_posture_initialized( c );

    // Decay footwork momentum and evasive window.
    if( c.momentum_turns > 0 ) {
        --c.momentum_turns;
        if( c.momentum_turns <= 0 ) {
            c.momentum_stacks = 0;
        }
    }
    if( c.evasion_turns > 0 ) {
        --c.evasion_turns;
    }

    // Recover posture when not staggered or heavily suppressed.
    const int max_p = get_max_posture( c );
    if( c.combat_posture < max_p && !c.has_effect( effect_posture_broken ) ) {
        int regen = std::max( 4, max_p / 14 );
        if( c.has_effect( effect_suppressed ) ) {
            regen = std::max( 1, regen / 3 );
        } else if( static_cast<combat_stance>( c.combat_stance_val ) == combat_stance::guard ) {
            regen = static_cast<int>( regen * 1.35f );
        }
        c.combat_posture = std::min( max_p, c.combat_posture + regen );
    }

    // AI stance adaptation (full symmetry for NPCs / Battle Royale / Nemesis / monsters).
    if( !c.is_avatar() ) {
        evaluate_ai_stance( c );
    }
}

// ============================================================================
// Footwork Momentum
// ============================================================================

void on_creature_step( Creature &mover, const tripoint_bub_ms &from, const tripoint_bub_ms &to )
{
    if( from == to || mover.is_dead_state() ) {
        return;
    }
    const map &here = get_map();
    const creature_tracker &creatures = get_creature_tracker();

    bool stepped_closer = false;
    bool sidestepped_or_retreated = false;

    for( const tripoint_bub_ms &p : here.points_in_radius( to, 3 ) ) {
        const Creature *other = creatures.creature_at( p );
        if( !other || !is_hostile_pair( mover, *other ) ) {
            continue;
        }
        const int dist_before = square_dist( from, p );
        const int dist_after = square_dist( to, p );

        if( dist_after < dist_before && dist_after <= 2 ) {
            stepped_closer = true;
        } else if( dist_before <= 1 && dist_after >= dist_before ) {
            sidestepped_or_retreated = true;
        }
    }

    if( stepped_closer ) {
        mover.momentum_stacks = std::min( 2, mover.momentum_stacks + 1 );
        mover.momentum_turns = 2;
    }
    if( sidestepped_or_retreated ) {
        mover.evasion_turns = 2;
        if( mover.is_avatar() ) {
            proc_anim::trigger_combat_popup( mover.pos_abs(), _( "EVADE+" ), 130, 235, 255 );
        }
    }
}

// ============================================================================
// Weapon Class Signatures & Melee Modifiers
// ============================================================================

weapon_class_sig classify_weapon( const item &weap )
{
    if( weap.is_null() ) {
        return weapon_class_sig::generic;
    }

    if( weap.has_flag( flag_ALIEN_PHASE ) || weap.made_of( material_alien_alloy ) ) {
        return weapon_class_sig::alien_phase;
    }
    if( weap.has_flag( flag_EMP_WEAPON ) || weap.has_flag( flag_PLASMA_BURN ) ||
        weap.has_flag( flag_SHIELD_PIERCE ) || weap.has_flag( flag_USE_UPS ) ||
        weap.damage_melee( damage_electric ) > 0 || weap.damage_melee( damage_heat ) > 0 ) {
        return weapon_class_sig::scifi_energy;
    }
    if( weap.has_flag( flag_SPEAR ) || weap.has_flag( flag_POLEARM ) ||
        weap.has_flag( flag_REACH_ATTACK ) || weap.has_flag( flag_REACH3 ) ) {
        return weapon_class_sig::spear_polearm;
    }

    const int bash = weap.damage_melee( damage_bash );
    const int cut = weap.damage_melee( damage_cut );
    const int stab = weap.damage_melee( damage_stab );

    if( bash >= cut && bash >= stab && bash >= 12 ) {
        return weapon_class_sig::blunt_heavy;
    }
    if( ( cut > bash || stab > bash ) && std::max( cut, stab ) >= 10 ) {
        return weapon_class_sig::blade_pierce;
    }
    return weapon_class_sig::generic;
}

std::string weapon_class_label( const weapon_class_sig sig )
{
    switch( sig ) {
        case weapon_class_sig::spear_polearm:
            return _( "Reach/Polearm" );
        case weapon_class_sig::blunt_heavy:
            return _( "Heavy Blunt" );
        case weapon_class_sig::blade_pierce:
            return _( "Blade/Precision" );
        case weapon_class_sig::scifi_energy:
            return _( "Sci-Fi Energy" );
        case weapon_class_sig::alien_phase:
            return _( "Alien Phase" );
        case weapon_class_sig::generic:
        default:
            return _( "Standard" );
    }
}

int adjust_melee_move_cost( const Character &attacker, const int base_move_cost )
{
    const combat_stance st = static_cast<combat_stance>( attacker.combat_stance_val );
    if( st == combat_stance::aggressive ) {
        return static_cast<int>( std::round( base_move_cost * 1.15f ) );
    }
    return base_move_cost;
}

int adjust_melee_stamina_cost( const Character &attacker, const int base_stamina_cost )
{
    // Stamina cost in TLG melee is negative (burn).
    const combat_stance st = static_cast<combat_stance>( attacker.combat_stance_val );
    if( st == combat_stance::aggressive ) {
        return static_cast<int>( std::round( base_stamina_cost * 1.20f ) );
    }
    return base_stamina_cost;
}

bool apply_melee_attack_modifiers( Character &attacker, const item &weap, Creature &target,
                                   damage_instance &d, bool &is_crit, const bool reach_attacking )
{
    bool consumed_stagger = false;
    const combat_stance st = static_cast<combat_stance>( attacker.combat_stance_val );
    const weapon_class_sig sig = classify_weapon( weap );

    // 1. Posture-broken target: guaranteed weakpoint critical strike!
    if( is_posture_broken( target ) ) {
        is_crit = true;
        consumed_stagger = true;
        d.mult_damage( 1.25 );
        for( damage_unit &du : d.damage_units ) {
            du.res_pen += 6.0f;
        }
    }

    // 2. Parry Riposte window from Guard stance
    if( attacker.parry_riposte_ready ) {
        attacker.parry_riposte_ready = false;
        is_crit = true;
        d.mult_damage( 1.20 );
        if( is_visible_to_player( attacker ) ) {
            proc_anim::trigger_combat_popup( attacker.pos_abs(), _( "RIPOSTE!" ), 95, 235, 255 );
            proc_anim::trigger_combat_bubble( &attacker, attacker.pos_abs(),
                                              _( "Counter RIPOSTE!" ),
                                              proc_anim::bubble_tone::block_parry, 2200 );
        }
    }

    // 3. Stance offensive multipliers
    if( st == combat_stance::aggressive ) {
        d.mult_damage( 1.20 );
    } else if( st == combat_stance::guard ) {
        d.mult_damage( 0.82 );
    }

    // 4. Advance Footwork Momentum
    if( attacker.momentum_stacks > 0 ) {
        const double mom_mult = 1.0 + 0.09 * attacker.momentum_stacks;
        d.mult_damage( mom_mult );
        attacker.momentum_stacks = 0;
        attacker.momentum_turns = 0;
    }

    // 5. Weapon Class Signatures
    const bool mythic = !weap.is_null() && weap.has_flag( flag_MYTHIC_TIER );
    switch( sig ) {
        case weapon_class_sig::spear_polearm:
            if( reach_attacking || st == combat_stance::guard ) {
                // Hold-the-line / lunge thrust bonus
                d.mult_damage( mythic ? 1.22 : 1.12 );
            }
            break;
        case weapon_class_sig::blunt_heavy:
            // Armor crush: bonus armor penetration on bash
            for( damage_unit &du : d.damage_units ) {
                if( du.type == damage_bash ) {
                    du.res_pen += mythic ? 9.0f : 5.0f;
                }
            }
            break;
        case weapon_class_sig::blade_pierce:
            if( is_crit ) {
                d.mult_damage( mythic ? 1.25 : 1.15 );
            }
            break;
        case weapon_class_sig::scifi_energy:
            for( damage_unit &du : d.damage_units ) {
                du.res_pen += mythic ? 10.0f : 6.0f;
            }
            break;
        case weapon_class_sig::alien_phase:
            // Phase weapons partially ignore conventional armor
            for( damage_unit &du : d.damage_units ) {
                du.res_mult *= mythic ? 0.45f : 0.65f;
            }
            break;
        case weapon_class_sig::generic:
        default:
            break;
    }

    return consumed_stagger;
}

void on_melee_hit_resolved( Character &attacker, const item &weap, Creature &target,
                            const int dealt_dmg, const bool is_crit, const bool consumed_stagger )
{
    if( target.is_dead_state() || target.is_hallucination() ) {
        return;
    }

    if( consumed_stagger ) {
        target.remove_effect( effect_posture_broken );
    }

    const combat_stance st = static_cast<combat_stance>( attacker.combat_stance_val );
    const weapon_class_sig sig = classify_weapon( weap );

    // Compute posture damage
    int posture_dmg = std::max( 8, dealt_dmg / 2 + attacker.get_str() );
    if( st == combat_stance::aggressive ) {
        posture_dmg = static_cast<int>( std::round( posture_dmg * 1.40f ) );
    } else if( st == combat_stance::guard ) {
        posture_dmg = static_cast<int>( std::round( posture_dmg * 0.75f ) );
    }
    if( sig == weapon_class_sig::blunt_heavy ) {
        posture_dmg = static_cast<int>( std::round( posture_dmg * 1.45f ) );
    } else if( sig == weapon_class_sig::spear_polearm ) {
        posture_dmg = static_cast<int>( std::round( posture_dmg * 1.15f ) );
    }
    if( is_crit ) {
        posture_dmg = static_cast<int>( std::round( posture_dmg * 1.35f ) );
    }

    // Don't immediately re-stagger on the exact strike that consumed stagger
    bool broke_posture = false;
    if( !consumed_stagger ) {
        broke_posture = deal_posture_damage( target, &attacker, posture_dmg, false );
    }

    // Blade/Precision bleed proc on crit or solid cut/stab hit
    if( sig == weapon_class_sig::blade_pierce && ( is_crit || ( dealt_dmg >= 14 && one_in( 3 ) ) ) ) {
        if( !target.has_flag( mon_flag_ELECTRONIC ) ) {
            target.add_effect( effect_source( &attacker ), effect_bleed, 10_turns,
                               target.get_random_body_part(), false, is_crit ? 3 : 1 );
        }
    }

    // Multiversal / Sci-Fi / Alien on-hit procs
    apply_multiversal_traits_on_hit( &attacker, weap.is_null() ? nullptr : &weap, target, false );

    // Diegetic floating combat popup & RimWorld-style interaction bubble
    if( is_visible_to_player( target ) && dealt_dmg > 0 ) {
        const std::string tname = target.disp_name( false, false );
        if( target.is_avatar() ) {
            proc_anim::trigger_combat_bubble( &target, target.pos_abs(),
                                              string_format( _( "%s hits you for %d!" ),
                                                      attacker.disp_name( false, true ), dealt_dmg ),
                                              proc_anim::bubble_tone::player_hurt, 2800 );
        } else if( consumed_stagger ) {
            proc_anim::trigger_tinted_hit_reaction( &target, proc_anim::flash_style::crit_weakpoint,
                                                    target.is_avatar() );
            proc_anim::trigger_combat_popup( target.pos_abs(),
                                             string_format( _( "CRIT! -%d" ), dealt_dmg ),
                                             255, 75, 75 );
            proc_anim::trigger_combat_bubble( &target, target.pos_abs(),
                                              string_format( _( "WEAKPOINT CRIT! %d dmg to %s!" ),
                                                      dealt_dmg, tname ),
                                              proc_anim::bubble_tone::crit_hit, 2800 );
        } else if( is_crit && !broke_posture ) {
            proc_anim::trigger_tinted_hit_reaction( &target, proc_anim::flash_style::crit_weakpoint,
                                                    target.is_avatar() );
            proc_anim::trigger_combat_popup( target.pos_abs(),
                                             string_format( _( "CRIT -%d" ), dealt_dmg ),
                                             255, 110, 80 );
            proc_anim::trigger_combat_bubble( &target, target.pos_abs(),
                                              string_format( _( "CRIT! %d dmg to %s!" ),
                                                      dealt_dmg, tname ),
                                              proc_anim::bubble_tone::crit_hit, 2600 );
        } else if( !broke_posture ) {
            proc_anim::trigger_combat_popup( target.pos_abs(),
                                             string_format( "-%d", dealt_dmg ),
                                             245, 245, 245 );
            proc_anim::trigger_combat_bubble( &target, target.pos_abs(),
                                              string_format( _( "Hit %s for %d!" ), tname, dealt_dmg ),
                                              proc_anim::bubble_tone::good_hit, 2400 );
        }
    }
}

bool handle_guard_and_block( Creature &defender, Creature *attacker, damage_instance &d,
                             const int incoming_raw_dmg, const int post_block_dmg )
{
    if( defender.is_dead_state() || is_posture_broken( defender ) ) {
        return false;
    }

    const combat_stance st = static_cast<combat_stance>( defender.combat_stance_val );
    const bool was_blocked = post_block_dmg < incoming_raw_dmg;

    if( st == combat_stance::guard ) {
        // Active Guard/Parry absorbs an extra 30% damage and enables a Riposte window!
        d.mult_damage( 0.70 );
        defender.parry_riposte_ready = true;

        // Guard costs a small amount of stamina for Characters
        if( Character *ch = defender.as_character() ) {
            ch->mod_stamina( -120 );
        }

        // Guarding still takes partial posture chip damage
        const int chip_posture = std::max( 5, incoming_raw_dmg / 3 );
        deal_posture_damage( defender, attacker, chip_posture, false );

        if( is_visible_to_player( defender ) ) {
            proc_anim::trigger_tinted_hit_reaction( &defender, proc_anim::flash_style::guard_block,
                                                    defender.is_avatar() );
            proc_anim::trigger_combat_popup( defender.pos_abs(),
                                             was_blocked ? _( "PARRY!" ) : _( "GUARD" ),
                                             95, 225, 255 );
            proc_anim::trigger_combat_bubble( &defender, defender.pos_abs(),
                                              was_blocked ? _( "Parried! Riposte ready!" )
                                              : _( "Guarded blow! Riposte ready!" ),
                                              proc_anim::bubble_tone::block_parry, 2500 );
            sfx::play_variant_sound( "melee_hit_metal", "bash",
                                     sfx::get_heard_volume( defender.pos_bub() ),
                                     sfx::get_heard_angle( defender.pos_bub() ), 1.05, 1.2 );
        }
        return true;
    }

    if( was_blocked && is_visible_to_player( defender ) ) {
        proc_anim::trigger_tinted_hit_reaction( &defender, proc_anim::flash_style::guard_block,
                                                defender.is_avatar() );
        proc_anim::trigger_combat_popup( defender.pos_abs(), _( "BLOCK" ), 120, 210, 255 );
        proc_anim::trigger_combat_bubble( &defender, defender.pos_abs(),
                                          _( "Blocked incoming strike!" ),
                                          proc_anim::bubble_tone::block_parry, 2200 );
    }

    return false;
}

float get_stance_and_footwork_dodge_mod( const Creature &defender )
{
    float mod = 0.0f;
    if( is_posture_broken( defender ) ) {
        mod -= 4.0f;
    }
    const combat_stance st = static_cast<combat_stance>( defender.combat_stance_val );
    if( st == combat_stance::aggressive ) {
        mod -= 1.5f;
    } else if( st == combat_stance::guard ) {
        mod += 0.75f;
    }
    if( defender.evasion_turns > 0 ) {
        mod += 2.0f;
    }
    return mod;
}

// ============================================================================
// Ranged Combat: Aim Tiers, Cover, Suppression & Multiversal Procs
// ============================================================================

aim_tier get_player_aim_tier()
{
    return g_player_aim_tier;
}

void set_player_aim_tier( const aim_tier t )
{
    g_player_aim_tier = t;
}

void cycle_player_aim_tier()
{
    switch( g_player_aim_tier ) {
        case aim_tier::quick:
            g_player_aim_tier = aim_tier::aimed;
            break;
        case aim_tier::aimed:
            g_player_aim_tier = aim_tier::precise;
            break;
        case aim_tier::precise:
        default:
            g_player_aim_tier = aim_tier::quick;
            break;
    }
}

std::string aim_tier_label( const aim_tier t )
{
    switch( t ) {
        case aim_tier::quick:
            return _( "Quick" );
        case aim_tier::precise:
            return _( "Precise" );
        case aim_tier::aimed:
        default:
            return _( "Aimed" );
    }
}

float aim_tier_dispersion_mult( const aim_tier t )
{
    switch( t ) {
        case aim_tier::quick:
            return 1.35f;
        case aim_tier::precise:
            return 0.70f;
        case aim_tier::aimed:
        default:
            return 1.0f;
    }
}

float aim_tier_move_cost_mult( const aim_tier t )
{
    switch( t ) {
        case aim_tier::quick:
            return 0.72f;
        case aim_tier::precise:
            return 1.35f;
        case aim_tier::aimed:
        default:
            return 1.0f;
    }
}

float aim_tier_weakpoint_bonus( const aim_tier t )
{
    switch( t ) {
        case aim_tier::quick:
            return -1.5f;
        case aim_tier::precise:
            return 3.5f;
        case aim_tier::aimed:
        default:
            return 0.0f;
    }
}

int calc_tile_cover_score( const map &here, const tripoint_bub_ms &shooter_pos,
                           const tripoint_bub_ms &target_pos )
{
    const int dist = rl_dist( shooter_pos, target_pos );
    if( dist <= 1 ) {
        return 0; // Point-blank negates partial cover
    }

    // Step 1 tile from target toward shooter to inspect directional cover obstacle
    const int dx = shooter_pos.x() > target_pos.x() ? 1 : ( shooter_pos.x() < target_pos.x() ? -1 : 0 );
    const int dy = shooter_pos.y() > target_pos.y() ? 1 : ( shooter_pos.y() < target_pos.y() ? -1 : 0 );
    const tripoint_bub_ms cover_tile = target_pos + point( dx, dy );

    int score = 0;

    // Vehicles provide strong partial cover
    if( here.veh_at( cover_tile ) ) {
        score = std::max( score, 2 );
    }

    // Low furniture / counters / barricades / window frames
    if( here.has_furn( cover_tile ) ) {
        const furn_t &f = here.furn( cover_tile ).obj();
        if( f.movecost != 2 && f.transparent ) {
            score = std::max( score, 1 );
        }
        if( f.coverage >= 40 ) {
            score = std::max( score, 2 );
        }
    }

    const ter_t &t = here.ter( cover_tile ).obj();
    if( t.coverage >= 60 ) {
        score = std::max( score, 3 );
    } else if( t.coverage >= 30 ) {
        score = std::max( score, 2 );
    } else if( t.coverage >= 15 ) {
        score = std::max( score, 1 );
    }

    return std::clamp( score, 0, 3 );
}

void apply_ranged_suppression( Creature *shooter, const map &here,
                               const tripoint_bub_ms &target_pos, const item &gun,
                               const int shots )
{
    if( shots <= 0 ) {
        return;
    }
    const int radius = shots >= 3 ? 2 : 1;
    const int base_posture = shots >= 3 ? ( 14 + shots * 4 ) : 10;
    creature_tracker &creatures = get_creature_tracker();

    for( const tripoint_bub_ms &p : here.points_in_radius( target_pos, radius ) ) {
        Creature *c = creatures.creature_at( p );
        if( !c || c == shooter || c->is_dead_state() ) {
            continue;
        }
        if( shooter && !is_hostile_pair( *shooter, *c ) ) {
            continue;
        }

        const bool direct_tile = ( p == target_pos );
        if( !direct_tile && shots < 2 ) {
            continue;
        }

        // Apply suppressed status + posture pressure
        const int intensity = std::clamp( shots / 2 + ( direct_tile ? 1 : 0 ), 1, 3 );
        c->add_effect( effect_source( shooter ), effect_suppressed, 4_turns, false, intensity );
        deal_posture_damage( *c, shooter, direct_tile ? base_posture : base_posture / 2, true );

        if( direct_tile && is_visible_to_player( *c ) && shots >= 2 ) {
            proc_anim::trigger_combat_popup( c->pos_abs(), _( "SUPPRESSED" ), 255, 190, 85 );
            proc_anim::trigger_combat_bubble( c, c->pos_abs(),
                                              _( "Pinned down — SUPPRESSED!" ),
                                              proc_anim::bubble_tone::stagger_gold, 2600 );
        }
    }
    ( void )gun;
}

void apply_multiversal_traits_on_hit( Creature *source, const item *weap, Creature &target,
                                      const bool is_ranged )
{
    if( weap == nullptr || weap->is_null() || target.is_dead_state() ) {
        return;
    }

    const bool mythic = weap->has_flag( flag_MYTHIC_TIER );

    // EMP / Sci-Fi energy disruption against robots/cybernetics
    if( weap->has_flag( flag_EMP_WEAPON ) || weap->damage_melee( damage_electric ) > 0 ) {
        if( target.has_flag( mon_flag_ELECTRONIC ) ) {
            target.add_effect( effect_source( source ), effect_sensor_stun,
                               mythic ? 4_turns : 2_turns );
            deal_posture_damage( target, source, mythic ? 45 : 28, is_ranged );
            if( is_visible_to_player( target ) ) {
                proc_anim::trigger_tinted_hit_reaction( &target, proc_anim::flash_style::scifi_emp,
                                                        target.is_avatar() );
                proc_anim::trigger_combat_popup( target.pos_abs(), _( "EMP!" ), 90, 175, 255 );
                proc_anim::trigger_combat_bubble( &target, target.pos_abs(),
                                                  _( "EMP overload!" ),
                                                  proc_anim::bubble_tone::status_effect, 2400 );
            }
        }
    }

    // Plasma / Thermal burn
    if( weap->has_flag( flag_PLASMA_BURN ) || ( !is_ranged && weap->damage_melee( damage_heat ) >= 10 ) ) {
        if( mythic || one_in( 2 ) ) {
            target.add_effect( effect_source( source ), effect_onfire, 2_turns );
            if( is_visible_to_player( target ) ) {
                proc_anim::trigger_combat_popup( target.pos_abs(), _( "BURN!" ), 255, 130, 50 );
                proc_anim::trigger_combat_bubble( &target, target.pos_abs(),
                                                  _( "Ignited by plasma!" ),
                                                  proc_anim::bubble_tone::status_effect, 2400 );
            }
        }
    }

    // Alien Phase disruption
    if( weap->has_flag( flag_ALIEN_PHASE ) || weap->made_of( material_alien_alloy ) ) {
        deal_posture_damage( target, source, mythic ? 30 : 18, is_ranged );
        if( is_visible_to_player( target ) ) {
            proc_anim::trigger_tinted_hit_reaction( &target, proc_anim::flash_style::alien_phase,
                                                    target.is_avatar() );
        }
    }

    // Armor Ablation (softens heavily armored targets via posture shock)
    if( weap->has_flag( flag_ARMOR_ABLATION ) || weap->made_of( material_superalloy ) ) {
        deal_posture_damage( target, source, mythic ? 24 : 14, is_ranged );
    }
}

// ============================================================================
// Active Combat Target Lock
// ============================================================================

void set_locked_target( const Creature *c )
{
    g_locked_target = c;
}

const Creature *get_locked_target()
{
    if( g_locked_target == nullptr ) {
        return nullptr;
    }
    // Validate pointer against live creature tracker to avoid dangling pointers
    if( !g ) {
        g_locked_target = nullptr;
        return nullptr;
    }
    bool alive = false;
    for( const Creature &c : g->all_creatures() ) {
        if( &c == g_locked_target && !c.is_dead_state() ) {
            alive = true;
            break;
        }
    }
    if( !alive ) {
        g_locked_target = nullptr;
    }
    return g_locked_target;
}

void clear_locked_target_if( const Creature *c )
{
    if( g_locked_target == c ) {
        g_locked_target = nullptr;
    }
}

void clear_locked_target()
{
    g_locked_target = nullptr;
}

} // namespace combat_overhaul
