#pragma once
#ifndef CATA_SRC_PROC_ANIM_H
#define CATA_SRC_PROC_ANIM_H

#include <cstdint>
#include <string>
#include <vector>

#include "coordinates.h"
#include "point.h"

class Creature;

namespace proc_anim
{

struct sprite_transform {
    // Offset in fractions of a tile (1.0 = one full tile width/height)
    float offset_x = 0.0f;
    float offset_y = 0.0f;
    // Squash-and-stretch multipliers around bottom-center pivot
    float scale_x = 1.0f;
    float scale_y = 1.0f;
    // Rotation in degrees (clockwise)
    double angle_deg = 0.0;
    // Color flash tint (0.0 = none, 1.0 = full flash)
    float flash_strength = 0.0f;
    uint8_t flash_r = 255;
    uint8_t flash_g = 90;
    uint8_t flash_b = 90;
    // Alpha multiplier (1.0 = opaque, 0.0 = invisible)
    float alpha = 1.0f;

    bool is_identity() const {
        return offset_x == 0.0f && offset_y == 0.0f &&
               scale_x == 1.0f && scale_y == 1.0f &&
               angle_deg == 0.0 && flash_strength == 0.0f && alpha >= 0.999f;
    }
};

struct death_ghost_draw {
    tripoint_abs_ms pos_abs;
    std::string sprite_id;
    std::string subcategory;
    int facing_rot = 0; // 0 = right, -1 = left
    sprite_transform transform;
};

// Returns true if procedural animations are enabled in options and not in test_mode
bool is_enabled();
bool is_screen_shake_enabled();
float speed_multiplier();

// Returns true if any entity tween, death ghost, camera shake, or bubble is currently active
bool has_active();

// Returns true if a high-framerate motion/impact animation (walk, lunge, hit, shake, popup) is active
bool has_fast_active();

// Advance/prune expired animations (call once per frame at start of draw)
void tick();

// Observe a visible creature's current absolute position during draw.
// Automatically triggers a juicy walk glide + step-hop + waddle when moving 1-2 tiles.
void observe_creature_pos( const Creature *c, const tripoint_abs_ms &pos_abs );

enum class flash_style : int {
    standard_hit = 0,
    crit_weakpoint,
    posture_break,
    guard_block,
    scifi_emp,
    alien_phase
};

struct floating_popup {
    tripoint_abs_ms pos_abs;
    std::string text;
    uint8_t r = 255;
    uint8_t g = 255;
    uint8_t b = 255;
    // Vertical float offset in tiles (negative = upward)
    float offset_y = 0.0f;
    float alpha = 1.0f;
};

enum class bubble_tone : int {
    neutral = 0,
    good_hit,
    crit_hit,
    player_hurt,
    block_parry,
    dodge_miss,
    stagger_gold,
    status_effect
};

struct interaction_bubble {
    tripoint_abs_ms pos_abs;
    std::string text;
    bubble_tone tone = bubble_tone::neutral;
    float alpha = 1.0f;
    float rise_px = 0.0f;
};

bool are_combat_bubbles_enabled();

// Trigger a RimWorld-style combat interaction bubble above a creature on the map.
void trigger_combat_bubble( const Creature *anchor, const tripoint_abs_ms &pos_abs,
                            const std::string &text, bubble_tone tone = bubble_tone::neutral,
                            int duration_ms = 2800 );

// Query active combat interaction bubbles to render over the map viewport.
std::vector<interaction_bubble> get_active_bubbles();

// Trigger combat/action animations
void trigger_melee_lunge( const Creature *attacker, const tripoint_abs_ms &attacker_pos,
                          const tripoint_abs_ms &target_pos, bool is_visible_combat );
void trigger_hit_reaction( const Creature *target, bool is_crit, bool is_player_hit );
void trigger_tinted_hit_reaction( const Creature *target, flash_style style, bool is_player_hit );
void trigger_combat_popup( const tripoint_abs_ms &pos_abs, const std::string &text,
                           uint8_t r, uint8_t g, uint8_t b );
void trigger_ranged_recoil( const Creature *shooter, const tripoint_abs_ms &shooter_pos,
                            const tripoint_abs_ms &target_pos );
void trigger_death_ghost( const Creature *victim, const tripoint_abs_ms &pos_abs,
                          const std::string &sprite_id, const std::string &subcategory,
                          int facing_rot );
void trigger_camera_shake( float intensity_tiles, int duration_ms = 220 );

// Remove all tracked state for a destroyed creature pointer
void clear_creature( const Creature *c );
void clear_all();

// Query current procedural transform for a creature during draw_critter_at
sprite_transform get_creature_transform( const Creature *c );

// Query active death ghosts to draw on the map
std::vector<death_ghost_draw> get_active_death_ghosts();

// Query active floating combat popups to draw over map tiles
std::vector<floating_popup> get_active_popups();

// Query current camera shake offset in pixels (scaled by tile_width)
point get_camera_shake_px( int tile_width );

// Query smooth camera glide offset in pixels for the player's current walk tween
// so the world scrolls smoothly underneath the player instead of snapping 1 tile at a time.
point get_camera_glide_px( const Creature *player, int tile_width, int tile_height );

// Brief (~95ms scaled by speed) non-stalling combat beat for visible melee lunges
// so combat exchanges read clearly without blocking walking.
void run_combat_beat();

} // namespace proc_anim

#endif // CATA_SRC_PROC_ANIM_H
