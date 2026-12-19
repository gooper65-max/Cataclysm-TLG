#pragma once
#ifndef CATA_SRC_TOUCH_HUD_H
#define CATA_SRC_TOUCH_HUD_H

#include <functional>
#include <optional>
#include <string>

#include "coordinates.h"
#include "input.h"
#include "point.h"

#if defined(TILES)
#include "sdl_wrappers.h"
#endif

namespace touch_hud
{

struct hud_env {
    int window_w = 0;
    int window_h = 0;
    float density_scale = 1.0f;
    std::string input_category;
    bool hud_visible = true;
    bool ime_visible = false;
};

#if defined(TILES)
using draw_text_fn = std::function<void( const std::string &text, int cx, int cy, int max_w, int max_h,
                     int color_idx, float opacity )>;
#endif

// Returns true when ANDROID_HUD_MODE == "dynamic" and the current context uses the Dynamic HUD
// (DEFAULTMODE or TARGET). Returns false on non-Android builds or in modal menus.
bool is_active_for_category( const std::string &category );

// Hit-test & touch lifecycle for finger 0.
// Returns true if the touch was consumed by the Dynamic HUD (D-Pad or Action Cluster).
bool handle_finger_down( const hud_env &env, float x, float y, uint32_t ticks );
bool handle_finger_motion( const hud_env &env, float x, float y, uint32_t ticks );
// Returns an input_event to emit if a button/D-pad tap completed on finger up.
std::optional<input_event> handle_finger_up( const hud_env &env, float x, float y, uint32_t ticks,
        bool &consumed );
// Called periodically while holding a D-Pad direction to repeat movement smoothly.
std::optional<input_event> poll_dpad_repeat( const hud_env &env, uint32_t ticks );

// Returns true if finger 0 is currently pressing a Dynamic HUD control.
bool is_hud_touch_active();

// Smart Tap-to-Target: called when a quick single tap lands on the map outside HUD controls.
// map_tile is the resolved bubble map coordinate under the tap (if inside the map viewport).
std::optional<input_event> handle_map_tap( const hud_env &env,
        const std::optional<tripoint_bub_ms> &map_tile, uint32_t ticks );

#if defined(TILES)
// Render the 8-Way D-Pad, Context-Sensitive Right Action Cluster, and Top-Left Stance/Posture Pill.
void draw( const SDL_Renderer_Ptr &renderer, const hud_env &env, const draw_text_fn &draw_text );
#endif

} // namespace touch_hud

#endif // CATA_SRC_TOUCH_HUD_H
