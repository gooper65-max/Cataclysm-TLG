#pragma once
#ifndef CATA_SRC_COMBAT_OVERHAUL_H
#define CATA_SRC_COMBAT_OVERHAUL_H

#include <string>

#include "coordinates.h"

class Character;
class Creature;
struct damage_instance;
class item;
class map;

namespace combat_overhaul
{

enum class combat_stance : int {
    balanced = 0,
    aggressive = 1,
    guard = 2
};

enum class weapon_class_sig : int {
    generic = 0,
    spear_polearm,
    blunt_heavy,
    blade_pierce,
    scifi_energy,
    alien_phase
};

enum class aim_tier : int {
    quick = 0,
    aimed = 1,
    precise = 2
};

// --- Stance helpers ---
std::string stance_name( combat_stance s );
std::string stance_short_label( combat_stance s );
combat_stance next_stance( combat_stance s );
void cycle_player_stance( Character &you );
void evaluate_ai_stance( Creature &c );

// --- Posture / Poise ---
int get_max_posture( const Creature &c );
int get_cur_posture( const Creature &c );
float get_posture_ratio( const Creature &c );
bool is_posture_broken( const Creature &c );

// Deals posture damage to target. Returns true if this hit broke target's posture (stagger).
bool deal_posture_damage( Creature &target, Creature *source, int amount,
                          bool is_ranged_suppression = false );

// Called once per turn from Creature::process_turn().
void process_creature_turn( Creature &c );

// --- Footwork Momentum ---
// Updates advance momentum & evasive footwork window when a creature steps between tiles.
void on_creature_step( Creature &mover, const tripoint_bub_ms &from, const tripoint_bub_ms &to );

// --- Melee Combat Hooks ---
weapon_class_sig classify_weapon( const item &weap );
std::string weapon_class_label( weapon_class_sig sig );

// Adjusts melee attack move cost based on attacker stance.
int adjust_melee_move_cost( const Character &attacker, int base_move_cost );
// Adjusts melee stamina burn based on attacker stance.
int adjust_melee_stamina_cost( const Character &attacker, int base_stamina_cost );

// Applies Stance, Footwork Momentum, Riposte, Weapon Class Signature, and Staggered Weakpoint
// bonuses to an outgoing melee hit. Returns true if target's staggered weakpoint was consumed.
bool apply_melee_attack_modifiers( Character &attacker, const item &weap, Creature &target,
                                   damage_instance &d, bool &is_crit, bool reach_attacking );

// Post-hit melee hook: deals posture damage, applies bleed/multiversal procs, triggers popups.
void on_melee_hit_resolved( Character &attacker, const item &weap, Creature &target,
                            int dealt_dmg, bool is_crit, bool consumed_stagger );

// Guard/Parry hook called during Creature::deal_melee_hit when a hit is blocked or guarded.
// Returns true if a Guard/Parry deflected the attack (setting riposte ready & cyan feedback).
bool handle_guard_and_block( Creature &defender, Creature *attacker, damage_instance &d,
                             int incoming_raw_dmg, int post_block_dmg );

// Dodge bonus from Evasive Footwork & Stance (positive helps defender, negative hurts).
float get_stance_and_footwork_dodge_mod( const Creature &defender );

// --- Ranged Combat Hooks: Aim Tiers, Cover, Suppression & Multiversal ---
aim_tier get_player_aim_tier();
void set_player_aim_tier( aim_tier t );
void cycle_player_aim_tier();
std::string aim_tier_label( aim_tier t );
float aim_tier_dispersion_mult( aim_tier t );
float aim_tier_move_cost_mult( aim_tier t );
float aim_tier_weakpoint_bonus( aim_tier t );
float aim_tier_damage_mult( aim_tier t );

// Returns directional partial cover score (0 = open, 1 = light, 2 = medium, 3 = heavy).
int calc_tile_cover_score( const map &here, const tripoint_bub_ms &shooter_pos,
                           const tripoint_bub_ms &target_pos );

// Applies ranged suppression to enemies near target_pos when firing bursts or heavy weapons.
void apply_ranged_suppression( Creature *shooter, const map &here,
                               const tripoint_bub_ms &target_pos, const item &gun, int shots );

// Applies Multiversal/Sci-Fi/Alien on-hit traits (EMP, plasma burn, armor ablation, shield-pierce).
void apply_multiversal_traits_on_hit( Creature *source, const item *weap, Creature &target,
                                      bool is_ranged );

// --- Active Combat Target Lock (Desktop & Android Tap-to-Target) ---
void set_locked_target( const Creature *c );
const Creature *get_locked_target();
void clear_locked_target_if( const Creature *c );
void clear_locked_target();

} // namespace combat_overhaul

#endif // CATA_SRC_COMBAT_OVERHAUL_H
