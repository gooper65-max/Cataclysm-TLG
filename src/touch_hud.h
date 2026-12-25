#pragma once
#ifndef CATA_SRC_TOUCH_HUD_H
#define CATA_SRC_TOUCH_HUD_H

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "coordinates.h"
#include "input.h"
#include "point.h"

#if defined(TILES)
#include "sdl_wrappers.h"
#endif

namespace touch_hud
{

// A live action exposed by the active screen's input_context (for Universal Menu Controls).
struct screen_action {
    std::string action_id;
    std::string label;
    input_event ev;
};

struct hud_env {
    int window_w = 0;
    int window_h = 0;
    int font_w = 8;
    int font_h = 16;
    float density_scale = 1.0f;
    std::string input_category;
    bool hud_visible = true;
    bool ime_visible = false;
    bool wants_text_input = false;
    bool has_directions = false;
    bool has_diagonals = false;
    std::vector<screen_action> screen_actions;
};

struct touch_result {
    bool consumed = false;
    bool request_toggle_keyboard = false;
    bool request_resize_ui = false;
    std::optional<input_event> event;
};

#if defined(TILES)
using draw_text_fn = std::function<void( const std::string &text, int cx, int cy, int max_w, int max_h,
                     int color_idx, float opacity )>;
using draw_text_left_fn = std::function<void( const std::string &text, int x, int y, int line_h,
                          int color_idx, float opacity )>;
using draw_minimap_fn = std::function<void( int x, int y, int w, int h )>;
#endif

// Returns true when ANDROID_HUD_MODE == "dynamic" and the Dynamic Touch HUD should handle
// this screen (now covers ALL screens except active text-entry IME boxes).
bool is_active_for_category( const std::string &category );

// Hit-test & touch lifecycle for finger 0.
touch_result handle_finger_down( const hud_env &env, float x, float y, uint32_t ticks );
bool handle_finger_motion( const hud_env &env, float x, float y, uint32_t ticks );
touch_result handle_finger_up( const hud_env &env, float x, float y, uint32_t ticks );

// Called periodically while holding a D-Pad direction (repeat) or holding a drawer tile (long-press pin).
std::optional<input_event> poll_hold( const hud_env &env, uint32_t ticks, bool &needs_redraw );

// Returns true if finger 0 is currently pressing a Dynamic HUD control or the Command Drawer is open.
bool is_hud_touch_active();
bool is_drawer_open();

// Returns true when Dynamic Touch HUD is hiding the classic sidebar to maximize play area.
bool is_classic_sidebar_hidden();

// Smart Tap-to-Target: called when a quick single tap lands on the map outside HUD controls.
std::optional<input_event> handle_map_tap( const hud_env &env,
        const std::optional<tripoint_bub_ms> &map_tile, uint32_t ticks );

#if defined(TILES)
// Render the Dynamic Touch HUD (Gameplay D-Pad + Context Cluster + Context Pills + Compact Log + Drawer,
// or Universal Paginated Bottom Bar + Toggleable Mini-D-Pad on non-gameplay screens).
void draw( const SDL_Renderer_Ptr &renderer, const hud_env &env, const draw_text_fn &draw_text,
           const draw_text_left_fn &draw_text_left = {},
           const draw_minimap_fn &draw_minimap = {} );
#endif

} // namespace touch_hud

#endif // CATA_SRC_TOUCH_HUD_H
