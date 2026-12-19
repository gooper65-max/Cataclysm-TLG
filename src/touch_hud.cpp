#include "touch_hud.h"

#if defined(__ANDROID__) && defined(TILES)

#include <algorithm>
#include <cmath>
#include <vector>

#include "avatar.h"
#include "character.h"
#include "combat_overhaul.h"
#include "creature.h"
#include "creature_tracker.h"
#include "cursesdef.h"
#include "game.h"
#include "item.h"
#include "item_location.h"
#include "map.h"
#include "options.h"
#include "translations.h"
#include "vehicle.h"
#include "vpart_position.h"

namespace touch_hud
{

namespace
{

enum class hud_context : int {
    explore = 0,
    melee_danger,
    ranged_danger,
    aiming,
    driving
};

enum class button_kind : int {
    key_event = 0,
    cycle_aim_tier
};

struct hud_button {
    SDL_Rect rect{ 0, 0, 0, 0 };
    std::string label;
    std::string sublabel;
    input_event ev;
    button_kind kind = button_kind::key_event;
    SDL_Color accent{ 195, 205, 220, 255 };
    bool is_dpad = false;
    bool is_primary = false;
};

struct hud_touch_state {
    bool active = false;
    bool is_dpad = false;
    int active_btn_idx = -1;
    uint32_t down_time = 0;
    uint32_t last_repeat_time = 0;
    bool repeated_once = false;
    // Double-tap enemy detection for Smart Tap-to-Target
    const Creature *last_tapped_enemy = nullptr;
    uint32_t last_enemy_tap_time = 0;
};

hud_touch_state g_state;
std::vector<hud_button> g_buttons;

bool point_in_rect( const float x, const float y, const SDL_Rect &r )
{
    return x >= static_cast<float>( r.x ) && x <= static_cast<float>( r.x + r.w ) &&
           y >= static_cast<float>( r.y ) && y <= static_cast<float>( r.y + r.h );
}

hud_context resolve_context( const hud_env &env )
{
    if( env.input_category == "TARGET" ) {
        return hud_context::aiming;
    }
    if( !g ) {
        return hud_context::explore;
    }

    const Character &you = get_player_character();
    const map &here = get_map();

    // Check if controlling a vehicle
    if( you.in_vehicle ) {
        if( const optional_vpart_position vp = here.veh_at( you.pos_bub( here ) ) ) {
            if( vp->vehicle().player_in_control( here, you ) ) {
                return hud_context::driving;
            }
        }
    }

    const item_location wielded = you.get_wielded_item();
    const bool wielding_gun = wielded && wielded->is_gun();
    const int threat_range = wielding_gun ? 20 : 12;

    bool hostile_visible = false;
    for( const Creature &c : g->all_creatures() ) {
        if( &c == &you || c.is_dead_state() ) {
            continue;
        }
        if( you.attitude_to( c ) != Creature::Attitude::HOSTILE ) {
            continue;
        }
        if( rl_dist( you.pos_bub( here ), c.pos_bub( here ) ) <= threat_range &&
            you.sees( here, c ) ) {
            hostile_visible = true;
            break;
        }
    }

    if( hostile_visible ) {
        return wielding_gun ? hud_context::ranged_danger : hud_context::melee_danger;
    }
    return hud_context::explore;
}

void rebuild_layout( const hud_env &env )
{
    g_buttons.clear();
    if( env.window_w <= 0 || env.window_h <= 0 ) {
        return;
    }

    const float user_scale = std::clamp( get_option<float>( "ANDROID_DPAD_SCALE" ), 0.60f, 1.60f );
    const float base_unit = std::clamp( std::min( env.window_w, env.window_h ) * 0.085f * user_scale,
                                        44.0f, 128.0f );
    const int cell = static_cast<int>( std::round( base_unit ) );
    const int gap = std::max( 4, cell / 10 );
    const int margin_x = std::max( 14, static_cast<int>( env.window_w * 0.022f ) );
    const int margin_y = std::max( 14, static_cast<int>( env.window_h * 0.030f ) );

    const hud_context ctx = resolve_context( env );

    // =========================================================================
    // 1. Left Thumb: Fixed 8-Way D-Pad (3x3 grid)
    // =========================================================================
    const int dpad_left = margin_x;
    const int dpad_top = env.window_h - margin_y - ( cell * 3 + gap * 2 );

    struct dpad_def {
        int gx;
        int gy;
        const char *label;
        input_event ev;
    };

    const input_event center_ev = ( ctx == hud_context::aiming )
                                  ? input_event( 'f', input_event_t::keyboard_char )
                                  : input_event( '.', input_event_t::keyboard_char );
    const char *center_lbl = ( ctx == hud_context::aiming ) ? "OK" : ".";

    const dpad_def dpad_cells[9] = {
        { 0, 0, "NW", input_event( JOY_LS_UP_LEFT, input_event_t::gamepad ) },
        { 1, 0, "^",  input_event( KEY_UP, input_event_t::keyboard_char ) },
        { 2, 0, "NE", input_event( JOY_LS_UP_RIGHT, input_event_t::gamepad ) },
        { 0, 1, "<",  input_event( KEY_LEFT, input_event_t::keyboard_char ) },
        { 1, 1, center_lbl, center_ev },
        { 2, 1, ">",  input_event( KEY_RIGHT, input_event_t::keyboard_char ) },
        { 0, 2, "SW", input_event( JOY_LS_DOWN_LEFT, input_event_t::gamepad ) },
        { 1, 2, "v",  input_event( KEY_DOWN, input_event_t::keyboard_char ) },
        { 2, 2, "SE", input_event( JOY_LS_DOWN_RIGHT, input_event_t::gamepad ) }
    };

    for( const dpad_def &def : dpad_cells ) {
        hud_button b;
        b.rect = SDL_Rect{
            dpad_left + def.gx * ( cell + gap ),
            dpad_top + def.gy * ( cell + gap ),
            cell,
            cell
        };
        b.label = def.label;
        b.ev = def.ev;
        b.is_dpad = true;
        b.accent = ( def.gx == 1 && def.gy == 1 )
                   ? SDL_Color{ 180, 210, 255, 255 }
                   : SDL_Color{ 205, 215, 230, 255 };
        g_buttons.push_back( std::move( b ) );
    }

    // =========================================================================
    // 2. Right Thumb: Context-Sensitive Action Cluster
    // =========================================================================
    const int pri_size = static_cast<int>( std::round( cell * 1.38f ) );
    const int sec_size = static_cast<int>( std::round( cell * 0.96f ) );
    const int pri_x = env.window_w - margin_x - pri_size;
    const int pri_y = env.window_h - margin_y - pri_size;

    const SDL_Rect rect_primary{ pri_x, pri_y, pri_size, pri_size };
    const SDL_Rect rect_sec_left{ pri_x - gap - sec_size, pri_y + ( pri_size - sec_size ), sec_size, sec_size };
    const SDL_Rect rect_sec_top{ pri_x + ( pri_size - sec_size ), pri_y - gap - sec_size, sec_size, sec_size };
    const SDL_Rect rect_sec_diag{ pri_x - gap - sec_size, pri_y - gap - sec_size, sec_size, sec_size };

    // Stance accent color for quick visual recognition
    combat_overhaul::combat_stance st = combat_overhaul::combat_stance::balanced;
    if( g ) {
        st = static_cast<combat_overhaul::combat_stance>( get_player_character().combat_stance_val );
    }
    const SDL_Color stance_col =
        ( st == combat_overhaul::combat_stance::aggressive ) ? SDL_Color{ 255, 110, 85, 255 } :
        ( st == combat_overhaul::combat_stance::guard )      ? SDL_Color{ 95, 225, 255, 255 } :
        SDL_Color{ 215, 220, 230, 255 };
    const std::string stance_lbl = combat_overhaul::stance_short_label( st );

    auto add_btn = []( const SDL_Rect &r, const std::string &lbl, const std::string &sub,
                       const input_event &ev, const SDL_Color &acc, bool primary = false,
                       button_kind kind = button_kind::key_event ) {
        hud_button b;
        b.rect = r;
        b.label = lbl;
        b.sublabel = sub;
        b.ev = ev;
        b.accent = acc;
        b.is_primary = primary;
        b.kind = kind;
        g_buttons.push_back( std::move( b ) );
    };

    switch( ctx ) {
        case hud_context::explore: {
            bool items_here = false;
            if( g ) {
                const map &here = get_map();
                items_here = here.has_items( get_player_character().pos_bub( here ) );
            }
            add_btn( rect_primary, items_here ? _( "GET" ) : _( "ACT" ), "",
                     input_event( items_here ? 'g' : 'e', input_event_t::keyboard_char ),
                     SDL_Color{ 120, 230, 155, 255 }, true );
            add_btn( rect_sec_left, _( "INV" ), "",
                     input_event( 'i', input_event_t::keyboard_char ),
                     SDL_Color{ 210, 215, 230, 255 } );
            add_btn( rect_sec_top, _( "MAP" ), "",
                     input_event( 'm', input_event_t::keyboard_char ),
                     SDL_Color{ 155, 210, 255, 255 } );
            add_btn( rect_sec_diag, _( "WAIT" ), "",
                     input_event( '.', input_event_t::keyboard_char ),
                     SDL_Color{ 200, 200, 210, 255 } );
            break;
        }
        case hud_context::melee_danger: {
            add_btn( rect_primary, _( "ATK" ), "",
                     input_event( '\t', input_event_t::keyboard_char ),
                     SDL_Color{ 255, 105, 85, 255 }, true );
            add_btn( rect_sec_left, stance_lbl, _( "STN" ),
                     input_event( '`', input_event_t::keyboard_char ),
                     stance_col );
            add_btn( rect_sec_top, _( "SWAP" ), "",
                     input_event( 'w', input_event_t::keyboard_char ),
                     SDL_Color{ 235, 200, 110, 255 } );
            add_btn( rect_sec_diag, _( "WAIT" ), "",
                     input_event( '.', input_event_t::keyboard_char ),
                     SDL_Color{ 180, 210, 240, 255 } );
            break;
        }
        case hud_context::ranged_danger: {
            add_btn( rect_primary, _( "AIM" ), "",
                     input_event( 'f', input_event_t::keyboard_char ),
                     SDL_Color{ 255, 165, 70, 255 }, true );
            add_btn( rect_sec_left, _( "RLD" ), "",
                     input_event( 'r', input_event_t::keyboard_char ),
                     SDL_Color{ 140, 225, 255, 255 } );
            add_btn( rect_sec_top, _( "MODE" ), "",
                     input_event( 'F', input_event_t::keyboard_char ),
                     SDL_Color{ 240, 205, 110, 255 } );
            add_btn( rect_sec_diag, stance_lbl, _( "STN" ),
                     input_event( '`', input_event_t::keyboard_char ),
                     stance_col );
            break;
        }
        case hud_context::aiming: {
            const combat_overhaul::aim_tier tier = combat_overhaul::get_player_aim_tier();
            const int fire_key = ( tier == combat_overhaul::aim_tier::quick ) ? 'f' :
                                 ( tier == combat_overhaul::aim_tier::precise ? 'p' : 'c' );
            add_btn( rect_primary, _( "FIRE" ), combat_overhaul::aim_tier_label( tier ),
                     input_event( fire_key, input_event_t::keyboard_char ),
                     SDL_Color{ 255, 85, 75, 255 }, true );
            add_btn( rect_sec_left, combat_overhaul::aim_tier_label( tier ), _( "TIER" ),
                     input_event(),
                     SDL_Color{ 255, 215, 85, 255 }, false, button_kind::cycle_aim_tier );
            add_btn( rect_sec_top, _( "NEXT" ), "",
                     input_event( '+', input_event_t::keyboard_char ),
                     SDL_Color{ 130, 225, 255, 255 } );
            add_btn( rect_sec_diag, _( "ESC" ), "",
                     input_event( KEY_ESCAPE, input_event_t::keyboard_char ),
                     SDL_Color{ 210, 160, 160, 255 } );
            break;
        }
        case hud_context::driving: {
            add_btn( rect_primary, _( "GAS" ), "",
                     input_event( KEY_UP, input_event_t::keyboard_char ),
                     SDL_Color{ 120, 235, 150, 255 }, true );
            add_btn( rect_sec_left, _( "BRK" ), "",
                     input_event( KEY_DOWN, input_event_t::keyboard_char ),
                     SDL_Color{ 255, 120, 95, 255 } );
            add_btn( rect_sec_top, _( "CTRL" ), "",
                     input_event( '^', input_event_t::keyboard_char ),
                     SDL_Color{ 235, 205, 120, 255 } );
            add_btn( rect_sec_diag, _( "WAIT" ), "",
                     input_event( '.', input_event_t::keyboard_char ),
                     SDL_Color{ 195, 205, 220, 255 } );
            break;
        }
    }

    // =========================================================================
    // 3. Compact Top-Right Utility Pills (Inv / Menu / Escape)
    // =========================================================================
    const int util_w = static_cast<int>( std::round( cell * 0.92f ) );
    const int util_h = static_cast<int>( std::round( cell * 0.56f ) );
    const int util_y = std::max( 10, margin_y / 2 );

    if( ctx != hud_context::aiming ) {
        add_btn( SDL_Rect{ env.window_w - margin_x - util_w, util_y, util_w, util_h },
                 _( "MENU" ), "",
                 input_event( KEY_ESCAPE, input_event_t::keyboard_char ),
                 SDL_Color{ 195, 205, 220, 255 } );
        add_btn( SDL_Rect{ env.window_w - margin_x - util_w * 2 - gap, util_y, util_w, util_h },
                 _( "INV" ), "",
                 input_event( 'i', input_event_t::keyboard_char ),
                 SDL_Color{ 185, 215, 235, 255 } );
        add_btn( SDL_Rect{ env.window_w - margin_x - util_w * 3 - gap * 2, util_y, util_w, util_h },
                 _( "LOG" ), "",
                 input_event( 'P', input_event_t::keyboard_char ),
                 SDL_Color{ 210, 200, 175, 255 } );
    }
}

int hit_test_button( const float x, const float y )
{
    for( size_t i = 0; i < g_buttons.size(); ++i ) {
        if( point_in_rect( x, y, g_buttons[i].rect ) ) {
            return static_cast<int>( i );
        }
    }
    return -1;
}

input_event direction_to_input( const int dx, const int dy )
{
    if( dx < 0 && dy < 0 ) {
        return input_event( JOY_LS_UP_LEFT, input_event_t::gamepad );
    }
    if( dx == 0 && dy < 0 ) {
        return input_event( KEY_UP, input_event_t::keyboard_char );
    }
    if( dx > 0 && dy < 0 ) {
        return input_event( JOY_LS_UP_RIGHT, input_event_t::gamepad );
    }
    if( dx < 0 && dy == 0 ) {
        return input_event( KEY_LEFT, input_event_t::keyboard_char );
    }
    if( dx > 0 && dy == 0 ) {
        return input_event( KEY_RIGHT, input_event_t::keyboard_char );
    }
    if( dx < 0 && dy > 0 ) {
        return input_event( JOY_LS_DOWN_LEFT, input_event_t::gamepad );
    }
    if( dx == 0 && dy > 0 ) {
        return input_event( KEY_DOWN, input_event_t::keyboard_char );
    }
    if( dx > 0 && dy > 0 ) {
        return input_event( JOY_LS_DOWN_RIGHT, input_event_t::gamepad );
    }
    return input_event( '.', input_event_t::keyboard_char );
}

} // namespace

bool is_active_for_category( const std::string &category )
{
    if( get_option<std::string>( "ANDROID_HUD_MODE" ) != "dynamic" ) {
        return false;
    }
    return category == "DEFAULTMODE" || category == "TARGET";
}

bool is_hud_touch_active()
{
    return g_state.active;
}

bool handle_finger_down( const hud_env &env, const float x, const float y, const uint32_t ticks )
{
    if( !env.hud_visible || env.ime_visible || !is_active_for_category( env.input_category ) ) {
        g_state.active = false;
        g_state.active_btn_idx = -1;
        return false;
    }

    rebuild_layout( env );
    const int idx = hit_test_button( x, y );
    if( idx < 0 ) {
        g_state.active = false;
        g_state.active_btn_idx = -1;
        return false;
    }

    g_state.active = true;
    g_state.active_btn_idx = idx;
    g_state.is_dpad = g_buttons[idx].is_dpad;
    g_state.down_time = ticks;
    g_state.last_repeat_time = 0;
    g_state.repeated_once = false;
    return true;
}

bool handle_finger_motion( const hud_env &env, const float x, const float y, const uint32_t )
{
    if( !g_state.active ) {
        return false;
    }
    rebuild_layout( env );
    const int idx = hit_test_button( x, y );
    if( g_state.is_dpad ) {
        // Allow smoothly sliding thumb across D-Pad cells
        if( idx >= 0 && g_buttons[idx].is_dpad ) {
            g_state.active_btn_idx = idx;
        }
    } else {
        g_state.active_btn_idx = idx;
    }
    return true;
}

std::optional<input_event> handle_finger_up( const hud_env &env, const float x, const float y,
        const uint32_t, bool &consumed )
{
    if( !g_state.active ) {
        consumed = false;
        return std::nullopt;
    }
    consumed = true;
    rebuild_layout( env );

    const int idx = hit_test_button( x, y );
    const bool already_repeated = g_state.repeated_once;
    const bool was_dpad = g_state.is_dpad;
    const int prev_idx = g_state.active_btn_idx;

    g_state.active = false;
    g_state.is_dpad = false;
    g_state.active_btn_idx = -1;
    g_state.repeated_once = false;

    const int target_idx = ( idx >= 0 ) ? idx : ( was_dpad ? prev_idx : -1 );
    if( target_idx < 0 || target_idx >= static_cast<int>( g_buttons.size() ) ) {
        return std::nullopt;
    }

    // Avoid firing an extra step when a held D-pad already repeated
    if( was_dpad && already_repeated ) {
        return std::nullopt;
    }

    const hud_button &btn = g_buttons[target_idx];
    if( btn.kind == button_kind::cycle_aim_tier ) {
        combat_overhaul::cycle_player_aim_tier();
        return std::nullopt;
    }
    return btn.ev;
}

std::optional<input_event> poll_dpad_repeat( const hud_env &env, const uint32_t ticks )
{
    if( !g_state.active || !g_state.is_dpad || g_state.active_btn_idx < 0 ) {
        return std::nullopt;
    }
    if( !is_active_for_category( env.input_category ) ) {
        return std::nullopt;
    }
    const uint32_t initial_delay = static_cast<uint32_t>(
                                       std::max( 120, get_option<int>( "ANDROID_INITIAL_DELAY" ) ) );
    const uint32_t repeat_delay = static_cast<uint32_t>(
                                      std::max( 65, get_option<int>( "ANDROID_REPEAT_DELAY_MIN" ) ) );

    if( ticks - g_state.down_time < initial_delay ) {
        return std::nullopt;
    }
    if( g_state.last_repeat_time > 0 && ticks - g_state.last_repeat_time < repeat_delay ) {
        return std::nullopt;
    }

    rebuild_layout( env );
    if( g_state.active_btn_idx >= static_cast<int>( g_buttons.size() ) ||
        !g_buttons[g_state.active_btn_idx].is_dpad ) {
        return std::nullopt;
    }

    g_state.last_repeat_time = ticks;
    g_state.repeated_once = true;
    return g_buttons[g_state.active_btn_idx].ev;
}

std::optional<input_event> handle_map_tap( const hud_env &env,
        const std::optional<tripoint_bub_ms> &map_tile, const uint32_t ticks )
{
    if( !get_option<bool>( "ANDROID_TAP_TO_TARGET" ) || !map_tile || !g ) {
        return std::nullopt;
    }

    const Character &you = get_player_character();
    const map &here = get_map();
    const tripoint_bub_ms p = *map_tile;

    // In TARGET (Aim) mode: tap moves reticle / selects directly via mouse event
    if( env.input_category == "TARGET" ) {
        return input_event( MouseInput::LeftButtonReleased, input_event_t::mouse );
    }

    if( env.input_category != "DEFAULTMODE" ) {
        return std::nullopt;
    }

    const tripoint_bub_ms you_pos = you.pos_bub( here );
    if( p == you_pos ) {
        // Tapping self picks up items if standing on loot, otherwise waits 1 turn
        if( here.has_items( you_pos ) ) {
            return input_event( 'g', input_event_t::keyboard_char );
        }
        return input_event( '.', input_event_t::keyboard_char );
    }

    // Check for a visible hostile creature on the tapped tile
    const Creature *crit = get_creature_tracker().creature_at( p );
    if( crit && !crit->is_dead_state() && you.sees( here, *crit ) &&
        you.attitude_to( *crit ) == Creature::Attitude::HOSTILE ) {
        const bool is_double_tap = ( g_state.last_tapped_enemy == crit ) &&
                                   ( ticks - g_state.last_enemy_tap_time <= 900 );
        g_state.last_tapped_enemy = crit;
        g_state.last_enemy_tap_time = ticks;

        combat_overhaul::set_locked_target( crit );

        if( is_double_tap ) {
            const item_location wielded = you.get_wielded_item();
            if( wielded && wielded->is_gun() ) {
                return input_event( 'f', input_event_t::keyboard_char );
            }
            const int dx = std::clamp( p.x() - you_pos.x(), -1, 1 );
            const int dy = std::clamp( p.y() - you_pos.y(), -1, 1 );
            return direction_to_input( dx, dy );
        }
        return std::nullopt;
    }

    // Tapping an adjacent non-hostile tile: examine/interact if furniture/door/items present
    if( square_dist( you_pos, p ) <= 1 ) {
        if( here.has_furn( p ) || here.has_items( p ) ) {
            return input_event( 'e', input_event_t::keyboard_char );
        }
    }

    return std::nullopt;
}

void draw( const SDL_Renderer_Ptr &renderer, const hud_env &env, const draw_text_fn &draw_text )
{
    if( !env.hud_visible || env.ime_visible || !is_active_for_category( env.input_category ) ) {
        return;
    }

    rebuild_layout( env );
    const float opacity = std::clamp( get_option<int>( "ANDROID_HUD_OPACITY" ) * 0.01f, 0.15f, 1.0f );

    SetRenderDrawBlendMode( renderer, SDL_BLENDMODE_BLEND );

    // Draw buttons (D-Pad + Context Action Cluster + Utility Pills)
    for( size_t i = 0; i < g_buttons.size(); ++i ) {
        const hud_button &b = g_buttons[i];
        const bool pressed = g_state.active && g_state.active_btn_idx == static_cast<int>( i );

        const uint8_t bg_a = static_cast<uint8_t>( ( pressed ? 215.0f : 145.0f ) * opacity );
        const uint8_t border_a = static_cast<uint8_t>( ( pressed ? 255.0f : 210.0f ) * opacity );

        if( pressed ) {
            SetRenderDrawColor( renderer, b.accent.r / 3, b.accent.g / 3, b.accent.b / 3, bg_a );
        } else {
            SetRenderDrawColor( renderer, 18, 22, 30, bg_a );
        }
        RenderFillRect( renderer, &b.rect );

        // Crisp 2px accent border
        SetRenderDrawColor( renderer, b.accent.r, b.accent.g, b.accent.b, border_a );
        RenderDrawRect( renderer, &b.rect );
        SDL_Rect inner{ b.rect.x + 1, b.rect.y + 1, std::max( 1, b.rect.w - 2 ), std::max( 1, b.rect.h - 2 ) };
        RenderDrawRect( renderer, &inner );

        // Map accent to curses color index for crisp text
        int text_col = 15; // bright white
        if( b.accent.r >= 220 && b.accent.g <= 130 ) {
            text_col = 12; // light red
        } else if( b.accent.g >= 200 && b.accent.b >= 220 ) {
            text_col = 11; // light cyan
        } else if( b.accent.r >= 220 && b.accent.g >= 180 ) {
            text_col = 14; // yellow
        } else if( b.accent.g >= 210 && b.accent.r <= 150 ) {
            text_col = 10; // light green
        }

        if( b.sublabel.empty() ) {
            draw_text( b.label, b.rect.x + b.rect.w / 2, b.rect.y + b.rect.h / 2,
                       static_cast<int>( b.rect.w * 0.82f ), static_cast<int>( b.rect.h * 0.56f ),
                       text_col, opacity );
        } else {
            draw_text( b.label, b.rect.x + b.rect.w / 2, b.rect.y + static_cast<int>( b.rect.h * 0.38f ),
                       static_cast<int>( b.rect.w * 0.84f ), static_cast<int>( b.rect.h * 0.40f ),
                       text_col, opacity );
            draw_text( b.sublabel, b.rect.x + b.rect.w / 2, b.rect.y + static_cast<int>( b.rect.h * 0.74f ),
                       static_cast<int>( b.rect.w * 0.78f ), static_cast<int>( b.rect.h * 0.28f ),
                       7, opacity * 0.9f );
        }
    }

    // Top-Left Compact Stance & Posture Pill
    if( g ) {
        const Character &you = get_player_character();
        const combat_overhaul::combat_stance st =
            static_cast<combat_overhaul::combat_stance>( you.combat_stance_val );
        const float poise = combat_overhaul::get_posture_ratio( you );
        const bool staggered = combat_overhaul::is_posture_broken( you );

        const int pill_w = std::clamp( env.window_w / 7, 130, 240 );
        const int pill_h = std::clamp( env.window_h / 17, 36, 62 );
        const int pill_x = std::max( 14, static_cast<int>( env.window_w * 0.022f ) );
        const int pill_y = std::max( 10, static_cast<int>( env.window_h * 0.015f ) );

        SDL_Rect pill{ pill_x, pill_y, pill_w, pill_h };
        SetRenderDrawColor( renderer, 14, 18, 24, static_cast<uint8_t>( 165.0f * opacity ) );
        RenderFillRect( renderer, &pill );

        const SDL_Color border_col =
            staggered ? SDL_Color{ 255, 215, 55, 255 } :
            ( st == combat_overhaul::combat_stance::aggressive ) ? SDL_Color{ 255, 105, 85, 255 } :
            ( st == combat_overhaul::combat_stance::guard ) ? SDL_Color{ 95, 225, 255, 255 } :
            SDL_Color{ 180, 195, 215, 255 };
        SetRenderDrawColor( renderer, border_col.r, border_col.g, border_col.b,
                            static_cast<uint8_t>( 210.0f * opacity ) );
        RenderDrawRect( renderer, &pill );

        const std::string title = staggered ? _( "STAGGERED!" ) : combat_overhaul::stance_name( st );
        const int title_col = staggered ? 14 :
                              ( st == combat_overhaul::combat_stance::aggressive ? 12 :
                                ( st == combat_overhaul::combat_stance::guard ? 11 : 15 ) );
        draw_text( title, pill.x + pill.w / 2, pill.y + static_cast<int>( pill.h * 0.36f ),
                   pill.w - 14, static_cast<int>( pill.h * 0.44f ), title_col, opacity );

        // Posture bar inside pill
        const int bar_m = 8;
        const int bar_h = std::max( 5, pill.h / 6 );
        SDL_Rect bar_bg{ pill.x + bar_m, pill.y + pill.h - bar_h - 6, pill.w - bar_m * 2, bar_h };
        SetRenderDrawColor( renderer, 40, 44, 54, static_cast<uint8_t>( 200.0f * opacity ) );
        RenderFillRect( renderer, &bar_bg );

        SDL_Rect bar_fg{ bar_bg.x, bar_bg.y,
                         std::clamp( static_cast<int>( std::round( bar_bg.w * poise ) ), 1, bar_bg.w ),
                         bar_bg.h };
        SetRenderDrawColor( renderer, staggered ? 255 : 240, staggered ? 85 : 195, 65,
                            static_cast<uint8_t>( 235.0f * opacity ) );
        RenderFillRect( renderer, &bar_fg );
    }

    SetRenderDrawBlendMode( renderer, SDL_BLENDMODE_NONE );
}

} // namespace touch_hud

#else // Non-Android or non-TILES builds

namespace touch_hud
{

bool is_active_for_category( const std::string & )
{
    return false;
}

bool handle_finger_down( const hud_env &, float, float, uint32_t )
{
    return false;
}

bool handle_finger_motion( const hud_env &, float, float, uint32_t )
{
    return false;
}

std::optional<input_event> handle_finger_up( const hud_env &, float, float, uint32_t, bool &consumed )
{
    consumed = false;
    return std::nullopt;
}

std::optional<input_event> poll_dpad_repeat( const hud_env &, uint32_t )
{
    return std::nullopt;
}

bool is_hud_touch_active()
{
    return false;
}

std::optional<input_event> handle_map_tap( const hud_env &, const std::optional<tripoint_bub_ms> &,
        uint32_t )
{
    return std::nullopt;
}

#if defined(TILES)
void draw( const SDL_Renderer_Ptr &, const hud_env &, const draw_text_fn & ) {}
#endif

} // namespace touch_hud

#endif
