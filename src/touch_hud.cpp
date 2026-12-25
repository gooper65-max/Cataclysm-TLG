#include "touch_hud.h"

#if defined(__ANDROID__) && defined(TILES)

#include <algorithm>
#include <cmath>
#include <sstream>
#include <vector>

#include "avatar.h"
#include "bodypart.h"
#include "calendar.h"
#include "catacharset.h"
#include "character.h"
#include "combat_overhaul.h"
#include "creature.h"
#include "creature_tracker.h"
#include "cursesdef.h"
#include "game.h"
#include "item.h"
#include "item_location.h"
#include "map.h"
#include "mapdata.h"
#include "messages.h"
#include "omdata.h"
#include "options.h"
#include "output.h"
#include "overmapbuffer.h"
#include "string_formatter.h"
#include "translations.h"
#include "vehicle.h"
#include "vpart_position.h"
#include "weather.h"
#include "weather_type.h"

namespace touch_hud
{

namespace
{

enum class icon_id : int {
    none = 0,
    arrow_n, arrow_ne, arrow_e, arrow_se, arrow_s, arrow_sw, arrow_w, arrow_nw,
    dot_wait,
    sword, crosshair, shield, reload, swap, burst,
    hand, backpack, compass,
    walk, runner, crouch,
    stairs_up, stairs_down, door, cleaver, wheel, grab,
    bolt, dna, throw_arc,
    grid_more, keyboard, eye_open, eye_closed, sidebar_panel,
    check_ok, cancel_x, chevron_left, chevron_right, star_fav, search_glass, dpad_mini
};

enum class hud_context : int {
    explore = 0,
    melee_danger,
    ranged_danger,
    aiming,
    driving,
    universal_menu
};

enum class button_kind : int {
    key_event = 0,
    cycle_aim_tier,
    toggle_drawer,
    close_drawer,
    select_drawer_tab,
    drawer_page_prev,
    drawer_page_next,
    drawer_action,
    toggle_collapse,
    toggle_keyboard,
    toggle_sidebar_peek,
    toggle_menu_dpad,
    menu_page_prev,
    menu_page_next
};

struct hud_button {
    SDL_Rect rect{ 0, 0, 0, 0 };
    std::string label;
    std::string sublabel;
    std::string fav_key;
    input_event ev;
    button_kind kind = button_kind::key_event;
    icon_id icon = icon_id::none;
    int param = 0;
    SDL_Color accent{ 195, 205, 220, 255 };
    bool is_dpad = false;
    bool is_primary = false;
    bool is_pinned = false;
    bool is_custom_panel = false;
};

struct drawer_item {
    const char *cat;
    const char *label;
    const char *key_hint;
    std::string fav_key;
    input_event ev;
    icon_id icon;
    SDL_Color accent;
};

struct hud_touch_state {
    bool active = false;
    bool is_dpad = false;
    int down_btn_idx = -1;
    int active_btn_idx = -1;
    uint32_t down_time = 0;
    uint32_t last_repeat_time = 0;
    bool repeated_once = false;
    bool fired_on_down = false;
    bool long_press_handled = false;

    // HUD modes & toggles
    bool hud_collapsed = false;
    bool sidebar_peek = false;
    bool drawer_open = false;
    int drawer_tab = 0; // 0=Favs, 1=Combat, 2=Interact, 3=Inv, 4=Craft, 5=Look, 6=Info, 7=Misc
    int drawer_page = 0;

    // Universal menu bar state
    std::string last_menu_category;
    int menu_page = 0;
    bool menu_dpad_open = false;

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

// =============================================================================
// Favorites persistence (ANDROID_HUD_FAVORITES)
// =============================================================================

std::vector<std::string> load_favorites()
{
    std::vector<std::string> out;
    const std::string raw = get_option<std::string>( "ANDROID_HUD_FAVORITES" );
    std::stringstream ss( raw );
    std::string item;
    while( std::getline( ss, item, ',' ) ) {
        if( !item.empty() ) {
            out.push_back( item );
        }
    }
    return out;
}

bool is_favorite( const std::string &key )
{
    if( key.empty() ) {
        return false;
    }
    const std::vector<std::string> favs = load_favorites();
    return std::find( favs.begin(), favs.end(), key ) != favs.end();
}

void toggle_favorite( const std::string &key )
{
    if( key.empty() ) {
        return;
    }
    std::vector<std::string> favs = load_favorites();
    auto it = std::find( favs.begin(), favs.end(), key );
    if( it != favs.end() ) {
        favs.erase( it );
    } else {
        favs.push_back( key );
    }
    std::string joined;
    for( size_t i = 0; i < favs.size(); ++i ) {
        if( i > 0 ) {
            joined += ',';
        }
        joined += favs[i];
    }
    get_options().get_option( "ANDROID_HUD_FAVORITES" ).setValue( joined );
    get_options().save();
}

// =============================================================================
// Full Categorized Gameplay Command Catalog (for MORE ⊞ Drawer)
// =============================================================================

const std::vector<drawer_item> &get_full_drawer_catalog()
{
    static const std::vector<drawer_item> full = []() {
        std::vector<drawer_item> v;
        // Combat
        v.push_back( { "Combat", "Attack",  "Tab", "tab",  input_event( '\t', input_event_t::keyboard_char ), icon_id::sword,     { 255, 105, 85, 255 } } );
        v.push_back( { "Combat", "Fire",    "f",   "f",    input_event( 'f',  input_event_t::keyboard_char ), icon_id::crosshair, { 255, 160, 70, 255 } } );
        v.push_back( { "Combat", "Stance",  "`",   "`",    input_event( '`',  input_event_t::keyboard_char ), icon_id::shield,    { 95, 225, 255, 255 } } );
        v.push_back( { "Combat", "Reload",  "r",   "r",    input_event( 'r',  input_event_t::keyboard_char ), icon_id::reload,    { 130, 220, 255, 255 } } );
        v.push_back( { "Combat", "Mode",    "F",   "F",    input_event( 'F',  input_event_t::keyboard_char ), icon_id::burst,     { 245, 200, 100, 255 } } );
        v.push_back( { "Combat", "Throw",   "t",   "t",    input_event( 't',  input_event_t::keyboard_char ), icon_id::throw_arc, { 255, 180, 95, 255 } } );
        v.push_back( { "Combat", "Style",   "_",   "_",    input_event( '_',  input_event_t::keyboard_char ), icon_id::sword,     { 235, 165, 255, 255 } } );
        v.push_back( { "Combat", "Sprint",  "\"",  "\"",   input_event( '"',  input_event_t::keyboard_char ), icon_id::runner,    { 120, 235, 155, 255 } } );
        v.push_back( { "Combat", "SafeMod", "!",   "!",    input_event( '!',  input_event_t::keyboard_char ), icon_id::shield,    { 255, 215, 85, 255 } } );
        v.push_back( { "Combat", "Bionics", "p",   "p",    input_event( 'p',  input_event_t::keyboard_char ), icon_id::bolt,      { 100, 195, 255, 255 } } );
        v.push_back( { "Combat", "Mutate",  "[",   "[",    input_event( '[',  input_event_t::keyboard_char ), icon_id::dna,       { 195, 125, 255, 255 } } );
        v.push_back( { "Combat", "Dossier", "]",   "]",    input_event( ']',  input_event_t::keyboard_char ), icon_id::star_fav,  { 255, 195, 75, 255 } } );

        // Interact
        v.push_back( { "Interact", "Examine", "e",  "e",   input_event( 'e',  input_event_t::keyboard_char ), icon_id::hand,        { 125, 230, 155, 255 } } );
        v.push_back( { "Interact", "Pickup",  "g",  "g",   input_event( 'g',  input_event_t::keyboard_char ), icon_id::hand,        { 140, 235, 175, 255 } } );
        v.push_back( { "Interact", "AdvInv",  "/",  "/",   input_event( '/',  input_event_t::keyboard_char ), icon_id::backpack,    { 165, 215, 255, 255 } } );
        v.push_back( { "Interact", "Open",    "o",  "o",   input_event( 'o',  input_event_t::keyboard_char ), icon_id::door,        { 225, 200, 130, 255 } } );
        v.push_back( { "Interact", "Close",   "c",  "c",   input_event( 'c',  input_event_t::keyboard_char ), icon_id::door,        { 205, 180, 120, 255 } } );
        v.push_back( { "Interact", "Smash",   "s",  "s",   input_event( 's',  input_event_t::keyboard_char ), icon_id::sword,       { 255, 125, 95, 255 } } );
        v.push_back( { "Interact", "Grab",    "G",  "G",   input_event( 'G',  input_event_t::keyboard_char ), icon_id::grab,        { 230, 205, 120, 255 } } );
        v.push_back( { "Interact", "Haul",    "\\", "\\",  input_event( '\\', input_event_t::keyboard_char ), icon_id::grab,        { 180, 215, 240, 255 } } );
        v.push_back( { "Interact", "Butcher", "B",  "B",   input_event( 'B',  input_event_t::keyboard_char ), icon_id::cleaver,     { 255, 130, 115, 255 } } );
        v.push_back( { "Interact", "Up",      "<",  "<",   input_event( '<',  input_event_t::keyboard_char ), icon_id::stairs_up,   { 160, 230, 255, 255 } } );
        v.push_back( { "Interact", "Down",    ">",  ">",   input_event( '>',  input_event_t::keyboard_char ), icon_id::stairs_down, { 160, 230, 255, 255 } } );
        v.push_back( { "Interact", "Vehicle", "^",  "^",   input_event( '^',  input_event_t::keyboard_char ), icon_id::wheel,       { 245, 205, 105, 255 } } );
        v.push_back( { "Interact", "Talk",    "C",  "C",   input_event( 'C',  input_event_t::keyboard_char ), icon_id::hand,        { 175, 235, 195, 255 } } );

        // Inv
        v.push_back( { "Inv", "Inv",      "i", "i",  input_event( 'i', input_event_t::keyboard_char ), icon_id::backpack, { 195, 215, 240, 255 } } );
        v.push_back( { "Inv", "Wield",    "w", "w",  input_event( 'w', input_event_t::keyboard_char ), icon_id::swap,     { 240, 205, 115, 255 } } );
        v.push_back( { "Inv", "Wear",     "W", "W",  input_event( 'W', input_event_t::keyboard_char ), icon_id::shield,   { 160, 215, 245, 255 } } );
        v.push_back( { "Inv", "TakeOff",  "T", "T",  input_event( 'T', input_event_t::keyboard_char ), icon_id::swap,     { 210, 185, 155, 255 } } );
        v.push_back( { "Inv", "Drop",     "d", "d",  input_event( 'd', input_event_t::keyboard_char ), icon_id::arrow_s,  { 225, 170, 130, 255 } } );
        v.push_back( { "Inv", "Eat/Drk",  "E", "E",  input_event( 'E', input_event_t::keyboard_char ), icon_id::hand,     { 130, 235, 145, 255 } } );
        v.push_back( { "Inv", "Use/Act",  "a", "a",  input_event( 'a', input_event_t::keyboard_char ), icon_id::bolt,     { 255, 215, 95, 255 } } );
        v.push_back( { "Inv", "Unload",   "U", "U",  input_event( 'U', input_event_t::keyboard_char ), icon_id::reload,   { 180, 205, 225, 255 } } );
        v.push_back( { "Inv", "Read",     "R", "R",  input_event( 'R', input_event_t::keyboard_char ), icon_id::none,     { 170, 215, 255, 255 } } );
        v.push_back( { "Inv", "Compare",  "I", "I",  input_event( 'I', input_event_t::keyboard_char ), icon_id::swap,     { 195, 205, 220, 255 } } );
        v.push_back( { "Inv", "SortArm",  "+", "+",  input_event( '+', input_event_t::keyboard_char ), icon_id::shield,   { 195, 205, 220, 255 } } );

        // Craft
        v.push_back( { "Craft", "Craft",   "&", "&", input_event( '&', input_event_t::keyboard_char ), icon_id::wheel,   { 245, 205, 110, 255 } } );
        v.push_back( { "Craft", "Build",   "*", "*", input_event( '*', input_event_t::keyboard_char ), icon_id::wheel,   { 225, 185, 120, 255 } } );
        v.push_back( { "Craft", "Disasm",  "(", "(", input_event( '(', input_event_t::keyboard_char ), icon_id::cleaver, { 215, 165, 145, 255 } } );
        v.push_back( { "Craft", "Recraft", "-", "-", input_event( '-', input_event_t::keyboard_char ), icon_id::reload,  { 170, 225, 185, 255 } } );
        v.push_back( { "Craft", "Zones",   "Y", "Y", input_event( 'Y', input_event_t::keyboard_char ), icon_id::compass, { 155, 215, 255, 255 } } );
        v.push_back( { "Craft", "AutoZon", "O", "O", input_event( 'O', input_event_t::keyboard_char ), icon_id::check_ok,{ 140, 230, 165, 255 } } );

        // Look
        v.push_back( { "Look", "Look",    "x", "x",  input_event( 'x', input_event_t::keyboard_char ), icon_id::search_glass, { 165, 225, 255, 255 } } );
        v.push_back( { "Look", "Peek",    "X", "X",  input_event( 'X', input_event_t::keyboard_char ), icon_id::eye_open,     { 220, 210, 140, 255 } } );
        v.push_back( { "Look", "Map",     "m", "m",  input_event( 'm', input_event_t::keyboard_char ), icon_id::compass,      { 140, 215, 255, 255 } } );
        v.push_back( { "Look", "ListAll", "V", "V",  input_event( 'V', input_event_t::keyboard_char ), icon_id::search_glass, { 235, 205, 130, 255 } } );
        v.push_back( { "Look", "Center",  ";", ";",  input_event( ';', input_event_t::keyboard_char ), icon_id::crosshair,    { 195, 205, 220, 255 } } );
        v.push_back( { "Look", "ZoomIn",  "z", "z",  input_event( 'z', input_event_t::keyboard_char ), icon_id::none,         { 185, 220, 235, 255 } } );
        v.push_back( { "Look", "ZoomOut", "Z", "Z",  input_event( 'Z', input_event_t::keyboard_char ), icon_id::none,         { 185, 220, 235, 255 } } );

        // Info
        v.push_back( { "Info", "Char",    "@", "@",  input_event( '@', input_event_t::keyboard_char ), icon_id::none,     { 165, 225, 255, 255 } } );
        v.push_back( { "Info", "Body",    "{", "{",  input_event( '{', input_event_t::keyboard_char ), icon_id::shield,   { 255, 160, 130, 255 } } );
        v.push_back( { "Info", "Morale",  "v", "v",  input_event( 'v', input_event_t::keyboard_char ), icon_id::star_fav, { 145, 230, 175, 255 } } );
        v.push_back( { "Info", "Mission", "M", "M",  input_event( 'M', input_event_t::keyboard_char ), icon_id::compass,  { 245, 210, 105, 255 } } );
        v.push_back( { "Info", "Faction", "#", "#",  input_event( '#', input_event_t::keyboard_char ), icon_id::none,     { 195, 205, 220, 255 } } );
        v.push_back( { "Info", "Diary",   ")", ")",  input_event( ')', input_event_t::keyboard_char ), icon_id::none,     { 225, 210, 175, 255 } } );
        v.push_back( { "Info", "Log",     "P", "P",  input_event( 'P', input_event_t::keyboard_char ), icon_id::none,     { 210, 200, 175, 255 } } );
        v.push_back( { "Info", "Dossier", "]", "]",  input_event( ']', input_event_t::keyboard_char ), icon_id::star_fav, { 255, 195, 75, 255 } } );

        // Misc
        v.push_back( { "Misc", "Sleep",   "$", "$",  input_event( '$', input_event_t::keyboard_char ), icon_id::dot_wait, { 145, 185, 255, 255 } } );
        v.push_back( { "Misc", "Wait",    "|", "|",  input_event( '|', input_event_t::keyboard_char ), icon_id::dot_wait, { 195, 205, 220, 255 } } );
        v.push_back( { "Misc", "Wait1",   ".", ".",  input_event( '.', input_event_t::keyboard_char ), icon_id::dot_wait, { 195, 205, 220, 255 } } );
        v.push_back( { "Misc", "Actions", "Enter", "act", input_event( '\n', input_event_t::keyboard_char ), icon_id::grid_more, { 215, 220, 235, 255 } } );
        v.push_back( { "Misc", "Help",    "?", "?",  input_event( '?', input_event_t::keyboard_char ), icon_id::none,     { 185, 220, 235, 255 } } );
        v.push_back( { "Misc", "Menu",    "Esc", "esc", input_event( KEY_ESCAPE, input_event_t::keyboard_char ), icon_id::cancel_x, { 235, 155, 155, 255 } } );
        return v;
    }();
    return full;
}

// =============================================================================
// Procedural SDL3 Vector Icon Renderer (crisp at any DPI)
// =============================================================================

void draw_thick_line( const SDL_Renderer_Ptr &renderer, float x1, float y1, float x2, float y2 )
{
    SDL_RenderLine( renderer.get(), x1, y1, x2, y2 );
    SDL_RenderLine( renderer.get(), x1 + 1.0f, y1, x2 + 1.0f, y2 );
    SDL_RenderLine( renderer.get(), x1, y1 + 1.0f, x2, y2 + 1.0f );
}

void draw_icon( const SDL_Renderer_Ptr &renderer, const icon_id ic,
                const int cx, const int cy, const int r, const SDL_Color &col, const uint8_t alpha )
{
    if( ic == icon_id::none || r < 4 ) {
        return;
    }
    SetRenderDrawColor( renderer, col.r, col.g, col.b, alpha );
    const float fx = static_cast<float>( cx );
    const float fy = static_cast<float>( cy );
    const float fr = static_cast<float>( r );

    switch( ic ) {
        case icon_id::arrow_n:
            draw_thick_line( renderer, fx, fy - fr * 0.75f, fx, fy + fr * 0.70f );
            draw_thick_line( renderer, fx, fy - fr * 0.75f, fx - fr * 0.55f, fy - fr * 0.15f );
            draw_thick_line( renderer, fx, fy - fr * 0.75f, fx + fr * 0.55f, fy - fr * 0.15f );
            break;
        case icon_id::arrow_s:
            draw_thick_line( renderer, fx, fy + fr * 0.75f, fx, fy - fr * 0.70f );
            draw_thick_line( renderer, fx, fy + fr * 0.75f, fx - fr * 0.55f, fy + fr * 0.15f );
            draw_thick_line( renderer, fx, fy + fr * 0.75f, fx + fr * 0.55f, fy + fr * 0.15f );
            break;
        case icon_id::arrow_w:
            draw_thick_line( renderer, fx - fr * 0.75f, fy, fx + fr * 0.70f, fy );
            draw_thick_line( renderer, fx - fr * 0.75f, fy, fx - fr * 0.15f, fy - fr * 0.55f );
            draw_thick_line( renderer, fx - fr * 0.75f, fy, fx - fr * 0.15f, fy + fr * 0.55f );
            break;
        case icon_id::arrow_e:
            draw_thick_line( renderer, fx + fr * 0.75f, fy, fx - fr * 0.70f, fy );
            draw_thick_line( renderer, fx + fr * 0.75f, fy, fx + fr * 0.15f, fy - fr * 0.55f );
            draw_thick_line( renderer, fx + fr * 0.75f, fy, fx + fr * 0.15f, fy + fr * 0.55f );
            break;
        case icon_id::arrow_nw:
            draw_thick_line( renderer, fx - fr * 0.65f, fy - fr * 0.65f, fx + fr * 0.55f, fy + fr * 0.55f );
            draw_thick_line( renderer, fx - fr * 0.65f, fy - fr * 0.65f, fx + fr * 0.05f, fy - fr * 0.65f );
            draw_thick_line( renderer, fx - fr * 0.65f, fy - fr * 0.65f, fx - fr * 0.65f, fy + fr * 0.05f );
            break;
        case icon_id::arrow_ne:
            draw_thick_line( renderer, fx + fr * 0.65f, fy - fr * 0.65f, fx - fr * 0.55f, fy + fr * 0.55f );
            draw_thick_line( renderer, fx + fr * 0.65f, fy - fr * 0.65f, fx - fr * 0.05f, fy - fr * 0.65f );
            draw_thick_line( renderer, fx + fr * 0.65f, fy - fr * 0.65f, fx + fr * 0.65f, fy + fr * 0.05f );
            break;
        case icon_id::arrow_sw:
            draw_thick_line( renderer, fx - fr * 0.65f, fy + fr * 0.65f, fx + fr * 0.55f, fy - fr * 0.55f );
            draw_thick_line( renderer, fx - fr * 0.65f, fy + fr * 0.65f, fx + fr * 0.05f, fy + fr * 0.65f );
            draw_thick_line( renderer, fx - fr * 0.65f, fy + fr * 0.65f, fx - fr * 0.65f, fy - fr * 0.05f );
            break;
        case icon_id::arrow_se:
            draw_thick_line( renderer, fx + fr * 0.65f, fy + fr * 0.65f, fx - fr * 0.55f, fy - fr * 0.55f );
            draw_thick_line( renderer, fx + fr * 0.65f, fy + fr * 0.65f, fx - fr * 0.05f, fy + fr * 0.65f );
            draw_thick_line( renderer, fx + fr * 0.65f, fy + fr * 0.65f, fx + fr * 0.65f, fy - fr * 0.05f );
            break;
        case icon_id::dot_wait: {
            const int d = std::max( 4, r / 2 );
            SDL_Rect box{ cx - d / 2, cy - d / 2, d, d };
            RenderFillRect( renderer, &box );
            break;
        }
        case icon_id::sword:
            // Diagonal blade + crossguard + pommel
            draw_thick_line( renderer, fx - fr * 0.65f, fy + fr * 0.65f, fx + fr * 0.72f, fy - fr * 0.72f );
            draw_thick_line( renderer, fx - fr * 0.45f, fy + fr * 0.05f, fx - fr * 0.05f, fy + fr * 0.45f );
            break;
        case icon_id::crosshair: {
            SDL_Rect ring{ cx - r * 2 / 3, cy - r * 2 / 3, r * 4 / 3, r * 4 / 3 };
            RenderDrawRect( renderer, &ring );
            draw_thick_line( renderer, fx - fr * 0.95f, fy, fx - fr * 0.35f, fy );
            draw_thick_line( renderer, fx + fr * 0.35f, fy, fx + fr * 0.95f, fy );
            draw_thick_line( renderer, fx, fy - fr * 0.95f, fx, fy - fr * 0.35f );
            draw_thick_line( renderer, fx, fy + fr * 0.35f, fx, fy + fr * 0.95f );
            break;
        }
        case icon_id::shield:
            draw_thick_line( renderer, fx - fr * 0.65f, fy - fr * 0.65f, fx + fr * 0.65f, fy - fr * 0.65f );
            draw_thick_line( renderer, fx - fr * 0.65f, fy - fr * 0.65f, fx - fr * 0.55f, fy + fr * 0.15f );
            draw_thick_line( renderer, fx + fr * 0.65f, fy - fr * 0.65f, fx + fr * 0.55f, fy + fr * 0.15f );
            draw_thick_line( renderer, fx - fr * 0.55f, fy + fr * 0.15f, fx, fy + fr * 0.78f );
            draw_thick_line( renderer, fx + fr * 0.55f, fy + fr * 0.15f, fx, fy + fr * 0.78f );
            break;
        case icon_id::reload: {
            SDL_Rect box{ cx - r * 2 / 3, cy - r / 2, r * 4 / 3, r };
            RenderDrawRect( renderer, &box );
            draw_thick_line( renderer, fx + fr * 0.65f, fy - fr * 0.50f, fx + fr * 0.95f, fy - fr * 0.20f );
            draw_thick_line( renderer, fx + fr * 0.65f, fy - fr * 0.50f, fx + fr * 0.35f, fy - fr * 0.20f );
            break;
        }
        case icon_id::swap:
            draw_thick_line( renderer, fx - fr * 0.70f, fy - fr * 0.30f, fx + fr * 0.70f, fy - fr * 0.30f );
            draw_thick_line( renderer, fx + fr * 0.35f, fy - fr * 0.60f, fx + fr * 0.70f, fy - fr * 0.30f );
            draw_thick_line( renderer, fx + fr * 0.70f, fy + fr * 0.30f, fx - fr * 0.70f, fy + fr * 0.30f );
            draw_thick_line( renderer, fx - fr * 0.35f, fy + fr * 0.60f, fx - fr * 0.70f, fy + fr * 0.30f );
            break;
        case icon_id::burst:
            draw_thick_line( renderer, fx - fr * 0.65f, fy - fr * 0.45f, fx + fr * 0.65f, fy - fr * 0.45f );
            draw_thick_line( renderer, fx - fr * 0.45f, fy,             fx + fr * 0.75f, fy );
            draw_thick_line( renderer, fx - fr * 0.65f, fy + fr * 0.45f, fx + fr * 0.65f, fy + fr * 0.45f );
            break;
        case icon_id::hand: {
            SDL_Rect palm{ cx - r / 2, cy - r / 6, r, r * 2 / 3 };
            RenderDrawRect( renderer, &palm );
            draw_thick_line( renderer, fx - fr * 0.35f, fy - fr * 0.70f, fx - fr * 0.35f, fy - fr * 0.15f );
            draw_thick_line( renderer, fx,              fy - fr * 0.80f, fx,              fy - fr * 0.15f );
            draw_thick_line( renderer, fx + fr * 0.35f, fy - fr * 0.65f, fx + fr * 0.35f, fy - fr * 0.15f );
            break;
        }
        case icon_id::backpack: {
            SDL_Rect body{ cx - r * 3 / 5, cy - r * 2 / 5, r * 6 / 5, r * 6 / 5 };
            RenderDrawRect( renderer, &body );
            SDL_Rect top{ cx - r / 3, cy - r * 4 / 5, r * 2 / 3, r * 2 / 5 };
            RenderDrawRect( renderer, &top );
            draw_thick_line( renderer, fx - fr * 0.45f, fy + fr * 0.10f, fx + fr * 0.45f, fy + fr * 0.10f );
            break;
        }
        case icon_id::compass:
            draw_thick_line( renderer, fx, fy - fr * 0.80f, fx + fr * 0.45f, fy );
            draw_thick_line( renderer, fx + fr * 0.45f, fy, fx, fy + fr * 0.80f );
            draw_thick_line( renderer, fx, fy + fr * 0.80f, fx - fr * 0.45f, fy );
            draw_thick_line( renderer, fx - fr * 0.45f, fy, fx, fy - fr * 0.80f );
            break;
        case icon_id::walk: {
            SDL_Rect head{ cx - r / 5, cy - r * 4 / 5, r * 2 / 5, r * 2 / 5 };
            RenderFillRect( renderer, &head );
            draw_thick_line( renderer, fx, fy - fr * 0.35f, fx, fy + fr * 0.25f );
            draw_thick_line( renderer, fx, fy + fr * 0.25f, fx - fr * 0.35f, fy + fr * 0.80f );
            draw_thick_line( renderer, fx, fy + fr * 0.25f, fx + fr * 0.35f, fy + fr * 0.80f );
            break;
        }
        case icon_id::runner: {
            SDL_Rect head{ cx + r / 6, cy - r * 4 / 5, r * 2 / 5, r * 2 / 5 };
            RenderFillRect( renderer, &head );
            draw_thick_line( renderer, fx + fr * 0.25f, fy - fr * 0.30f, fx - fr * 0.10f, fy + fr * 0.20f );
            draw_thick_line( renderer, fx - fr * 0.10f, fy + fr * 0.20f, fx + fr * 0.55f, fy + fr * 0.70f );
            draw_thick_line( renderer, fx - fr * 0.10f, fy + fr * 0.20f, fx - fr * 0.60f, fy + fr * 0.65f );
            draw_thick_line( renderer, fx + fr * 0.10f, fy - fr * 0.10f, fx - fr * 0.50f, fy - fr * 0.25f );
            break;
        }
        case icon_id::crouch: {
            SDL_Rect head{ cx + r / 6, cy - r / 3, r * 2 / 5, r * 2 / 5 };
            RenderFillRect( renderer, &head );
            draw_thick_line( renderer, fx + fr * 0.15f, fy + fr * 0.10f, fx - fr * 0.35f, fy + fr * 0.30f );
            draw_thick_line( renderer, fx - fr * 0.35f, fy + fr * 0.30f, fx + fr * 0.40f, fy + fr * 0.70f );
            draw_thick_line( renderer, fx - fr * 0.35f, fy + fr * 0.30f, fx - fr * 0.55f, fy + fr * 0.75f );
            break;
        }
        case icon_id::stairs_up:
            draw_thick_line( renderer, fx - fr * 0.70f, fy + fr * 0.60f, fx - fr * 0.20f, fy + fr * 0.60f );
            draw_thick_line( renderer, fx - fr * 0.20f, fy + fr * 0.60f, fx - fr * 0.20f, fy + fr * 0.10f );
            draw_thick_line( renderer, fx - fr * 0.20f, fy + fr * 0.10f, fx + fr * 0.30f, fy + fr * 0.10f );
            draw_thick_line( renderer, fx + fr * 0.30f, fy + fr * 0.10f, fx + fr * 0.30f, fy - fr * 0.45f );
            draw_thick_line( renderer, fx + fr * 0.30f, fy - fr * 0.45f, fx + fr * 0.75f, fy - fr * 0.45f );
            break;
        case icon_id::stairs_down:
            draw_thick_line( renderer, fx - fr * 0.75f, fy - fr * 0.45f, fx - fr * 0.30f, fy - fr * 0.45f );
            draw_thick_line( renderer, fx - fr * 0.30f, fy - fr * 0.45f, fx - fr * 0.30f, fy + fr * 0.10f );
            draw_thick_line( renderer, fx - fr * 0.30f, fy + fr * 0.10f, fx + fr * 0.20f, fy + fr * 0.10f );
            draw_thick_line( renderer, fx + fr * 0.20f, fy + fr * 0.10f, fx + fr * 0.20f, fy + fr * 0.60f );
            draw_thick_line( renderer, fx + fr * 0.20f, fy + fr * 0.60f, fx + fr * 0.70f, fy + fr * 0.60f );
            break;
        case icon_id::door: {
            SDL_Rect frame{ cx - r / 2, cy - r * 3 / 4, r, r * 3 / 2 };
            RenderDrawRect( renderer, &frame );
            SDL_Rect knob{ cx + r / 6, cy, std::max( 3, r / 5 ), std::max( 3, r / 5 ) };
            RenderFillRect( renderer, &knob );
            break;
        }
        case icon_id::cleaver: {
            SDL_Rect blade{ cx - r / 2, cy - r * 2 / 3, r, r * 3 / 4 };
            RenderFillRect( renderer, &blade );
            draw_thick_line( renderer, fx - fr * 0.45f, fy + fr * 0.10f, fx - fr * 0.45f, fy + fr * 0.80f );
            break;
        }
        case icon_id::wheel: {
            SDL_Rect rim{ cx - r * 3 / 4, cy - r * 3 / 4, r * 3 / 2, r * 3 / 2 };
            RenderDrawRect( renderer, &rim );
            draw_thick_line( renderer, fx - fr * 0.75f, fy, fx + fr * 0.75f, fy );
            draw_thick_line( renderer, fx, fy, fx, fy + fr * 0.75f );
            break;
        }
        case icon_id::grab:
            draw_thick_line( renderer, fx - fr * 0.65f, fy - fr * 0.45f, fx - fr * 0.20f, fy );
            draw_thick_line( renderer, fx - fr * 0.20f, fy, fx - fr * 0.65f, fy + fr * 0.45f );
            draw_thick_line( renderer, fx + fr * 0.65f, fy - fr * 0.45f, fx + fr * 0.20f, fy );
            draw_thick_line( renderer, fx + fr * 0.20f, fy, fx + fr * 0.65f, fy + fr * 0.45f );
            break;
        case icon_id::bolt:
            draw_thick_line( renderer, fx + fr * 0.20f, fy - fr * 0.80f, fx - fr * 0.35f, fy + fr * 0.05f );
            draw_thick_line( renderer, fx - fr * 0.35f, fy + fr * 0.05f, fx + fr * 0.25f, fy + fr * 0.05f );
            draw_thick_line( renderer, fx + fr * 0.25f, fy + fr * 0.05f, fx - fr * 0.25f, fy + fr * 0.80f );
            break;
        case icon_id::dna:
            draw_thick_line( renderer, fx - fr * 0.45f, fy - fr * 0.75f, fx + fr * 0.45f, fy + fr * 0.75f );
            draw_thick_line( renderer, fx + fr * 0.45f, fy - fr * 0.75f, fx - fr * 0.45f, fy + fr * 0.75f );
            draw_thick_line( renderer, fx - fr * 0.35f, fy - fr * 0.35f, fx + fr * 0.35f, fy - fr * 0.35f );
            draw_thick_line( renderer, fx - fr * 0.35f, fy + fr * 0.35f, fx + fr * 0.35f, fy + fr * 0.35f );
            break;
        case icon_id::throw_arc:
            draw_thick_line( renderer, fx - fr * 0.70f, fy + fr * 0.55f, fx, fy - fr * 0.45f );
            draw_thick_line( renderer, fx, fy - fr * 0.45f, fx + fr * 0.70f, fy + fr * 0.15f );
            draw_thick_line( renderer, fx + fr * 0.70f, fy + fr * 0.15f, fx + fr * 0.35f, fy + fr * 0.20f );
            break;
        case icon_id::grid_more: {
            const int d = std::max( 3, r / 3 );
            const int step = std::max( d + 2, r * 2 / 3 );
            for( int gy = -1; gy <= 1; ++gy ) {
                for( int gx = -1; gx <= 1; ++gx ) {
                    SDL_Rect dot{ cx + gx * step - d / 2, cy + gy * step - d / 2, d, d };
                    RenderFillRect( renderer, &dot );
                }
            }
            break;
        }
        case icon_id::keyboard: {
            SDL_Rect kb{ cx - r * 4 / 5, cy - r / 2, r * 8 / 5, r };
            RenderDrawRect( renderer, &kb );
            draw_thick_line( renderer, fx - fr * 0.55f, fy - fr * 0.15f, fx + fr * 0.55f, fy - fr * 0.15f );
            draw_thick_line( renderer, fx - fr * 0.35f, fy + fr * 0.22f, fx + fr * 0.35f, fy + fr * 0.22f );
            break;
        }
        case icon_id::eye_open: {
            draw_thick_line( renderer, fx - fr * 0.75f, fy, fx, fy - fr * 0.50f );
            draw_thick_line( renderer, fx, fy - fr * 0.50f, fx + fr * 0.75f, fy );
            draw_thick_line( renderer, fx + fr * 0.75f, fy, fx, fy + fr * 0.50f );
            draw_thick_line( renderer, fx, fy + fr * 0.50f, fx - fr * 0.75f, fy );
            const int p = std::max( 4, r / 2 );
            SDL_Rect pupil{ cx - p / 2, cy - p / 2, p, p };
            RenderFillRect( renderer, &pupil );
            break;
        }
        case icon_id::eye_closed:
            draw_thick_line( renderer, fx - fr * 0.70f, fy, fx + fr * 0.70f, fy );
            draw_thick_line( renderer, fx - fr * 0.60f, fy + fr * 0.55f, fx + fr * 0.60f, fy - fr * 0.55f );
            break;
        case icon_id::sidebar_panel: {
            SDL_Rect frame{ cx - r * 3 / 4, cy - r * 3 / 5, r * 3 / 2, r * 6 / 5 };
            RenderDrawRect( renderer, &frame );
            const int div_x = frame.x + frame.w * 2 / 3;
            draw_thick_line( renderer, static_cast<float>( div_x ), static_cast<float>( frame.y ),
                             static_cast<float>( div_x ), static_cast<float>( frame.y + frame.h ) );
            SDL_Rect fill{ div_x + 2, frame.y + 2, std::max( 2, frame.x + frame.w - div_x - 3 ),
                           std::max( 2, frame.h - 4 ) };
            RenderFillRect( renderer, &fill );
            break;
        }
        case icon_id::check_ok:
            draw_thick_line( renderer, fx - fr * 0.60f, fy + fr * 0.05f, fx - fr * 0.15f, fy + fr * 0.55f );
            draw_thick_line( renderer, fx - fr * 0.15f, fy + fr * 0.55f, fx + fr * 0.68f, fy - fr * 0.55f );
            break;
        case icon_id::cancel_x:
            draw_thick_line( renderer, fx - fr * 0.58f, fy - fr * 0.58f, fx + fr * 0.58f, fy + fr * 0.58f );
            draw_thick_line( renderer, fx + fr * 0.58f, fy - fr * 0.58f, fx - fr * 0.58f, fy + fr * 0.58f );
            break;
        case icon_id::chevron_left:
            draw_thick_line( renderer, fx + fr * 0.30f, fy - fr * 0.65f, fx - fr * 0.35f, fy );
            draw_thick_line( renderer, fx - fr * 0.35f, fy, fx + fr * 0.30f, fy + fr * 0.65f );
            break;
        case icon_id::chevron_right:
            draw_thick_line( renderer, fx - fr * 0.30f, fy - fr * 0.65f, fx + fr * 0.35f, fy );
            draw_thick_line( renderer, fx + fr * 0.35f, fy, fx - fr * 0.30f, fy + fr * 0.65f );
            break;
        case icon_id::star_fav:
            draw_thick_line( renderer, fx, fy - fr * 0.75f, fx, fy + fr * 0.75f );
            draw_thick_line( renderer, fx - fr * 0.70f, fy, fx + fr * 0.70f, fy );
            draw_thick_line( renderer, fx - fr * 0.50f, fy - fr * 0.50f, fx + fr * 0.50f, fy + fr * 0.50f );
            draw_thick_line( renderer, fx + fr * 0.50f, fy - fr * 0.50f, fx - fr * 0.50f, fy + fr * 0.50f );
            break;
        case icon_id::search_glass: {
            SDL_Rect lens{ cx - r * 3 / 5, cy - r * 3 / 5, r, r };
            RenderDrawRect( renderer, &lens );
            draw_thick_line( renderer, fx + fr * 0.30f, fy + fr * 0.30f, fx + fr * 0.80f, fy + fr * 0.80f );
            break;
        }
        case icon_id::dpad_mini: {
            const int arm = std::max( 4, r / 2 );
            SDL_Rect hbar{ cx - r * 3 / 4, cy - arm / 2, r * 3 / 2, arm };
            SDL_Rect vbar{ cx - arm / 2, cy - r * 3 / 4, arm, r * 3 / 2 };
            RenderFillRect( renderer, &hbar );
            RenderFillRect( renderer, &vbar );
            break;
        }
        case icon_id::none:
        default:
            break;
    }
}

// =============================================================================
// Context & Layout Builders
// =============================================================================

bool is_map_cursor_category( const std::string &cat )
{
    return cat == "OVERMAP" || cat == "LOOKAT" || cat == "ZONE_MANAGER" ||
           cat == "TARGET" || cat == "VEH_INTERACT";
}

hud_context resolve_context( const hud_env &env )
{
    if( env.input_category == "TARGET" ) {
        return hud_context::aiming;
    }
    if( env.input_category != "DEFAULTMODE" ) {
        return hud_context::universal_menu;
    }
    if( !g ) {
        return hud_context::explore;
    }

    const Character &you = get_player_character();
    const map &here = get_map();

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

void add_dpad_grid( const int left, const int top, const int cell, const int gap,
                    const bool include_diagonals, const input_event &center_ev,
                    const icon_id center_icon )
{
    struct dpad_def {
        int gx;
        int gy;
        icon_id icon;
        input_event ev;
        bool diag;
    };

    const dpad_def defs[9] = {
        { 0, 0, icon_id::arrow_nw, input_event( JOY_LS_UP_LEFT, input_event_t::gamepad ),    true },
        { 1, 0, icon_id::arrow_n,  input_event( KEY_UP, input_event_t::keyboard_char ),      false },
        { 2, 0, icon_id::arrow_ne, input_event( JOY_LS_UP_RIGHT, input_event_t::gamepad ),   true },
        { 0, 1, icon_id::arrow_w,  input_event( KEY_LEFT, input_event_t::keyboard_char ),    false },
        { 1, 1, center_icon,       center_ev,                                                false },
        { 2, 1, icon_id::arrow_e,  input_event( KEY_RIGHT, input_event_t::keyboard_char ),   false },
        { 0, 2, icon_id::arrow_sw, input_event( JOY_LS_DOWN_LEFT, input_event_t::gamepad ),  true },
        { 1, 2, icon_id::arrow_s,  input_event( KEY_DOWN, input_event_t::keyboard_char ),    false },
        { 2, 2, icon_id::arrow_se, input_event( JOY_LS_DOWN_RIGHT, input_event_t::gamepad ), true }
    };

    for( const dpad_def &def : defs ) {
        if( def.diag && !include_diagonals ) {
            continue;
        }
        hud_button b;
        b.rect = SDL_Rect{
            left + def.gx * ( cell + gap ),
            top + def.gy * ( cell + gap ),
            cell,
            cell
        };
        b.icon = def.icon;
        b.ev = def.ev;
        b.is_dpad = true;
        b.accent = ( def.gx == 1 && def.gy == 1 )
                   ? SDL_Color{ 155, 215, 255, 255 }
                   : SDL_Color{ 205, 215, 230, 255 };
        g_buttons.push_back( std::move( b ) );
    }
}

void build_command_drawer_layout( const hud_env &env, const int cell, const int gap )
{
    const int margin_x = std::max( 18, static_cast<int>( env.window_w * 0.04f ) );
    const int margin_y = std::max( 16, static_cast<int>( env.window_h * 0.05f ) );
    const int panel_w = env.window_w - margin_x * 2;
    const int panel_h = env.window_h - margin_y * 2;

    // 8 Category Tabs along top of drawer
    static const char *tab_names[8] = {
        "Favs", "Combat", "Act", "Inv", "Craft", "Look", "Info", "Misc"
    };
    static const char *tab_cats[8] = {
        "Favs", "Combat", "Interact", "Inv", "Craft", "Look", "Info", "Misc"
    };

    const int close_w = std::max( 48, static_cast<int>( cell * 0.85f ) );
    const int tab_h = std::max( 42, static_cast<int>( cell * 0.68f ) );
    const int tabs_area_w = panel_w - close_w - gap * 2;
    const int tab_w = std::max( 52, ( tabs_area_w - gap * 7 ) / 8 );

    for( int t = 0; t < 8; ++t ) {
        hud_button tb;
        tb.rect = SDL_Rect{ margin_x + t * ( tab_w + gap ), margin_y, tab_w, tab_h };
        tb.label = tab_names[t];
        tb.kind = button_kind::select_drawer_tab;
        tb.param = t;
        tb.accent = ( g_state.drawer_tab == t )
                    ? SDL_Color{ 255, 215, 75, 255 }
                    : SDL_Color{ 165, 180, 200, 255 };
        g_buttons.push_back( std::move( tb ) );
    }

    // Close drawer button (X)
    {
        hud_button cb;
        cb.rect = SDL_Rect{ margin_x + panel_w - close_w, margin_y, close_w, tab_h };
        cb.icon = icon_id::cancel_x;
        cb.kind = button_kind::close_drawer;
        cb.accent = SDL_Color{ 255, 115, 100, 255 };
        g_buttons.push_back( std::move( cb ) );
    }

    // Gather matching items for current tab
    const std::vector<drawer_item> &all = get_full_drawer_catalog();
    std::vector<const drawer_item *> items;
    if( g_state.drawer_tab == 0 ) {
        const std::vector<std::string> favs = load_favorites();
        for( const std::string &fk : favs ) {
            for( const drawer_item &di : all ) {
                if( di.fav_key == fk ) {
                    items.push_back( &di );
                    break;
                }
            }
        }
    } else {
        const std::string want = tab_cats[std::clamp( g_state.drawer_tab, 1, 7 )];
        for( const drawer_item &di : all ) {
            if( want == di.cat ) {
                items.push_back( &di );
            }
        }
    }

    // Grid layout
    const int grid_top = margin_y + tab_h + gap * 2;
    const int footer_h = std::max( 40, static_cast<int>( cell * 0.62f ) );
    const int grid_h = std::max( 60, panel_h - tab_h - footer_h - gap * 4 );
    const int cols = std::clamp( panel_w / std::max( 88, static_cast<int>( cell * 1.35f ) ), 4, 7 );
    const int tile_w = ( panel_w - gap * ( cols - 1 ) ) / cols;
    const int tile_h = std::clamp( static_cast<int>( cell * 1.05f ), 56, 104 );
    const int rows = std::max( 1, ( grid_h + gap ) / ( tile_h + gap ) );
    const int per_page = std::max( 1, cols * rows );
    const int total_pages = std::max( 1, ( static_cast<int>( items.size() ) + per_page - 1 ) / per_page );
    g_state.drawer_page = std::clamp( g_state.drawer_page, 0, total_pages - 1 );

    const int start_idx = g_state.drawer_page * per_page;
    const int end_idx = std::min( static_cast<int>( items.size() ), start_idx + per_page );

    for( int i = start_idx; i < end_idx; ++i ) {
        const int local = i - start_idx;
        const int col = local % cols;
        const int row = local / cols;
        const drawer_item &di = *items[i];

        hud_button b;
        b.rect = SDL_Rect{
            margin_x + col * ( tile_w + gap ),
            grid_top + row * ( tile_h + gap ),
            tile_w,
            tile_h
        };
        b.label = di.label;
        b.sublabel = di.key_hint;
        b.fav_key = di.fav_key;
        b.ev = di.ev;
        b.icon = di.icon;
        b.accent = di.accent;
        b.kind = button_kind::drawer_action;
        b.is_pinned = is_favorite( di.fav_key );
        g_buttons.push_back( std::move( b ) );
    }

    // Footer: Page Prev/Next + Keyboard shortcut
    const int footer_y = margin_y + panel_h - footer_h;
    const int nav_w = std::max( 64, static_cast<int>( cell * 1.1f ) );
    if( total_pages > 1 ) {
        hud_button prev;
        prev.rect = SDL_Rect{ margin_x, footer_y, nav_w, footer_h };
        prev.icon = icon_id::chevron_left;
        prev.kind = button_kind::drawer_page_prev;
        prev.accent = SDL_Color{ 185, 215, 240, 255 };
        g_buttons.push_back( std::move( prev ) );

        hud_button next;
        next.rect = SDL_Rect{ margin_x + nav_w + gap, footer_y, nav_w, footer_h };
        next.icon = icon_id::chevron_right;
        next.kind = button_kind::drawer_page_next;
        next.accent = SDL_Color{ 185, 215, 240, 255 };
        g_buttons.push_back( std::move( next ) );
    }

    hud_button kb;
    kb.rect = SDL_Rect{ margin_x + panel_w - nav_w, footer_y, nav_w, footer_h };
    kb.icon = icon_id::keyboard;
    kb.sublabel = "KB";
    kb.kind = button_kind::toggle_keyboard;
    kb.accent = SDL_Color{ 170, 220, 255, 255 };
    g_buttons.push_back( std::move( kb ) );
}

void build_universal_menu_layout( const hud_env &env, const int cell, const int gap )
{
    if( g_state.last_menu_category != env.input_category ) {
        g_state.last_menu_category = env.input_category;
        g_state.menu_page = 0;
        g_state.menu_dpad_open = is_map_cursor_category( env.input_category );
    }

    const int margin_x = std::max( 10, static_cast<int>( env.window_w * 0.015f ) );
    const int margin_y = std::max( 8, static_cast<int>( env.window_h * 0.015f ) );
    const int bar_h = std::clamp( static_cast<int>( cell * 0.72f ), 42, 68 );
    const int bar_y = env.window_h - margin_y - bar_h;

    // Optional toggleable Mini-D-Pad above bottom strip
    if( env.has_directions && g_state.menu_dpad_open ) {
        const int mini_cell = std::clamp( static_cast<int>( cell * 0.80f ), 40, 84 );
        const int dpad_h = mini_cell * 3 + gap * 2;
        add_dpad_grid( margin_x, bar_y - gap * 2 - dpad_h, mini_cell, gap, env.has_diagonals,
                       input_event( '\n', input_event_t::keyboard_char ), icon_id::check_ok );
    }

    // Build ordered list of screen actions (Confirm, Back, Tab, PgUp/PgDn, Search, then screen-specific)
    std::vector<screen_action> ordered;
    auto push_unique = [&ordered]( const screen_action &sa ) {
        for( const screen_action &ex : ordered ) {
            if( ex.ev == sa.ev ) {
                return;
            }
        }
        ordered.push_back( sa );
    };

    // High-priority universal navigation buttons
    push_unique( { "CONFIRM", _( "OK" ), input_event( '\n', input_event_t::keyboard_char ) } );
    push_unique( { "QUIT", _( "Back" ), input_event( KEY_ESCAPE, input_event_t::keyboard_char ) } );

    for( const screen_action &sa : env.screen_actions ) {
        if( sa.action_id == "CONFIRM" || sa.action_id == "QUIT" ||
            sa.action_id == "UP" || sa.action_id == "DOWN" ||
            sa.action_id == "LEFT" || sa.action_id == "RIGHT" ||
            sa.action_id == "LEFTUP" || sa.action_id == "LEFTDOWN" ||
            sa.action_id == "RIGHTUP" || sa.action_id == "RIGHTDOWN" ||
            sa.action_id == "ANY_INPUT" ) {
            continue;
        }
        push_unique( sa );
    }

    // Right-side fixed utility controls on the bottom strip: [D-Pad?] [KB] [>] [<]
    const int util_w = std::clamp( static_cast<int>( cell * 0.85f ), 46, 78 );
    int right_edge = env.window_w - margin_x;

    // KB button
    {
        right_edge -= util_w;
        hud_button kb;
        kb.rect = SDL_Rect{ right_edge, bar_y, util_w, bar_h };
        kb.icon = icon_id::keyboard;
        kb.kind = button_kind::toggle_keyboard;
        kb.accent = SDL_Color{ 165, 220, 255, 255 };
        g_buttons.push_back( std::move( kb ) );
        right_edge -= gap;
    }

    // Mini D-Pad toggle button (when directions are registered)
    if( env.has_directions ) {
        right_edge -= util_w;
        hud_button dp;
        dp.rect = SDL_Rect{ right_edge, bar_y, util_w, bar_h };
        dp.icon = icon_id::dpad_mini;
        dp.kind = button_kind::toggle_menu_dpad;
        dp.accent = g_state.menu_dpad_open
                    ? SDL_Color{ 255, 215, 75, 255 }
                    : SDL_Color{ 185, 200, 220, 255 };
        g_buttons.push_back( std::move( dp ) );
        right_edge -= gap;
    }

    // Calculate pagination for action buttons
    const int btn_w = std::clamp( static_cast<int>( cell * 1.18f ), 68, 120 );
    int avail_w = std::max( btn_w, right_edge - margin_x );
    const int max_no_pager = std::max( 1, ( avail_w + gap ) / ( btn_w + gap ) );
    const bool needs_pager = static_cast<int>( ordered.size() ) > max_no_pager;

    if( needs_pager ) {
        const int pg_w = std::clamp( static_cast<int>( cell * 0.70f ), 40, 64 );
        right_edge -= pg_w;
        hud_button next;
        next.rect = SDL_Rect{ right_edge, bar_y, pg_w, bar_h };
        next.icon = icon_id::chevron_right;
        next.kind = button_kind::menu_page_next;
        next.accent = SDL_Color{ 200, 220, 245, 255 };
        g_buttons.push_back( std::move( next ) );
        right_edge -= gap;

        right_edge -= pg_w;
        hud_button prev;
        prev.rect = SDL_Rect{ right_edge, bar_y, pg_w, bar_h };
        prev.icon = icon_id::chevron_left;
        prev.kind = button_kind::menu_page_prev;
        prev.accent = SDL_Color{ 200, 220, 245, 255 };
        g_buttons.push_back( std::move( prev ) );
        right_edge -= gap;

        avail_w = std::max( btn_w, right_edge - margin_x );
    }

    const int per_page = std::max( 1, ( avail_w + gap ) / ( btn_w + gap ) );
    const int total_pages = std::max( 1, ( static_cast<int>( ordered.size() ) + per_page - 1 ) / per_page );
    g_state.menu_page = std::clamp( g_state.menu_page, 0, total_pages - 1 );

    const int start = g_state.menu_page * per_page;
    const int end = std::min( static_cast<int>( ordered.size() ), start + per_page );
    int x = margin_x;

    for( int i = start; i < end; ++i ) {
        const screen_action &sa = ordered[i];
        hud_button b;
        b.rect = SDL_Rect{ x, bar_y, btn_w, bar_h };
        b.ev = sa.ev;
        b.label = sa.label;
        if( sa.action_id == "CONFIRM" ) {
            b.icon = icon_id::check_ok;
            b.accent = SDL_Color{ 125, 235, 155, 255 };
        } else if( sa.action_id == "QUIT" ) {
            b.icon = icon_id::cancel_x;
            b.accent = SDL_Color{ 255, 125, 110, 255 };
        } else if( sa.action_id == "FILTER" || sa.action_id == "SEARCH" || sa.ev.get_first_input() == '/' ) {
            b.icon = icon_id::search_glass;
            b.accent = SDL_Color{ 155, 220, 255, 255 };
        } else {
            b.accent = SDL_Color{ 195, 210, 230, 255 };
        }
        g_buttons.push_back( std::move( b ) );
        x += btn_w + gap;
    }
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

    // Universal Menu Controls for all non-DEFAULTMODE / non-TARGET screens
    if( ctx == hud_context::universal_menu ) {
        g_state.drawer_open = false;
        build_universal_menu_layout( env, cell, gap );
        return;
    }

    // If HUD is collapsed, show only a small translucent Eye restore pill in top-right
    if( g_state.hud_collapsed ) {
        const int eye_sz = std::clamp( static_cast<int>( cell * 0.72f ), 40, 68 );
        hud_button eye;
        eye.rect = SDL_Rect{ env.window_w - margin_x - eye_sz, std::max( 10, margin_y / 2 ), eye_sz, eye_sz };
        eye.icon = icon_id::eye_open;
        eye.kind = button_kind::toggle_collapse;
        eye.accent = SDL_Color{ 170, 210, 240, 255 };
        g_buttons.push_back( std::move( eye ) );
        return;
    }

    // If Command Drawer is open, build full categorized drawer overlay
    if( g_state.drawer_open ) {
        build_command_drawer_layout( env, cell, gap );
        return;
    }

    // =========================================================================
    // 1. Left Thumb: Fixed 8-Way D-Pad (3x3 grid)
    // =========================================================================
    const int dpad_left = margin_x;
    const int dpad_top = env.window_h - margin_y - ( cell * 3 + gap * 2 );
    const input_event center_ev = ( ctx == hud_context::aiming )
                                  ? input_event( 'f', input_event_t::keyboard_char )
                                  : input_event( '.', input_event_t::keyboard_char );
    const icon_id center_ic = ( ctx == hud_context::aiming ) ? icon_id::crosshair : icon_id::dot_wait;
    add_dpad_grid( dpad_left, dpad_top, cell, gap, true, center_ev, center_ic );

    // =========================================================================
    // 2. Top-Left: Stance/Posture Pill (tappable!) + Sprint/Sneak Toggle
    // =========================================================================
    if( g ) {
        const Character &you = get_player_character();
        const int top_y = std::max( 10, static_cast<int>( env.window_h * 0.015f ) );
        const int pill_w = std::clamp( env.window_w / 8, 118, 210 );
        const int pill_h = std::clamp( env.window_h / 16, 40, 64 );

        // Movement Mode (Sprint / Sneak / Walk) button directly right of Stance pill
        const int move_w = std::clamp( static_cast<int>( cell * 0.96f ), 52, 86 );
        hud_button mv;
        mv.rect = SDL_Rect{ margin_x + pill_w + gap, top_y, move_w, pill_h };
        mv.ev = input_event( '"', input_event_t::keyboard_char );
        if( you.is_running() ) {
            mv.icon = icon_id::runner;
            mv.sublabel = _( "RUN" );
            mv.accent = SDL_Color{ 255, 195, 75, 255 };
        } else if( you.is_crouching() || you.is_prone() ) {
            mv.icon = icon_id::crouch;
            mv.sublabel = you.is_prone() ? _( "PRN" ) : _( "SNK" );
            mv.accent = SDL_Color{ 115, 225, 255, 255 };
        } else {
            mv.icon = icon_id::walk;
            mv.sublabel = _( "WLK" );
            mv.accent = SDL_Color{ 195, 210, 225, 255 };
        }
        g_buttons.push_back( std::move( mv ) );
    }

    // =========================================================================
    // 3. Top-Right Utility Pills: [KB] [MORE ⊞] [👁]
    // =========================================================================
    const int util_sz = std::clamp( static_cast<int>( cell * 0.76f ), 44, 72 );
    const int util_y = std::max( 10, static_cast<int>( env.window_h * 0.015f ) );

    {
        hud_button eye;
        eye.rect = SDL_Rect{ env.window_w - margin_x - util_sz, util_y, util_sz, util_sz };
        eye.icon = icon_id::eye_closed;
        eye.kind = button_kind::toggle_collapse;
        eye.accent = SDL_Color{ 180, 195, 215, 255 };
        g_buttons.push_back( std::move( eye ) );

        hud_button more;
        more.rect = SDL_Rect{ env.window_w - margin_x - util_sz * 2 - gap, util_y, util_sz, util_sz };
        more.icon = icon_id::grid_more;
        more.sublabel = _( "ALL" );
        more.kind = button_kind::toggle_drawer;
        more.accent = SDL_Color{ 255, 215, 85, 255 };
        g_buttons.push_back( std::move( more ) );

        hud_button kb;
        kb.rect = SDL_Rect{ env.window_w - margin_x - util_sz * 3 - gap * 2, util_y, util_sz, util_sz };
        kb.icon = icon_id::keyboard;
        kb.kind = button_kind::toggle_keyboard;
        kb.accent = SDL_Color{ 165, 220, 255, 255 };
        g_buttons.push_back( std::move( kb ) );

        if( get_option<bool>( "ANDROID_HUD_HIDE_SIDEBAR" ) ) {
            hud_button side;
            side.rect = SDL_Rect{ env.window_w - margin_x - util_sz * 4 - gap * 3, util_y, util_sz, util_sz };
            side.icon = icon_id::sidebar_panel;
            side.sublabel = _( "SIDE" );
            side.kind = button_kind::toggle_sidebar_peek;
            side.accent = g_state.sidebar_peek
                          ? SDL_Color{ 255, 215, 75, 255 }
                          : SDL_Color{ 170, 215, 235, 255 };
            g_buttons.push_back( std::move( side ) );
        }
    }

    // =========================================================================
    // 4. Permanent Quick Controls (INV, EXAM, SMASH) + Dynamic Context Pills
    // =========================================================================
    if( g && ctx != hud_context::aiming ) {
        const avatar &you = get_avatar();
        map &here = get_map();
        const tripoint_bub_ms pos = you.pos_bub( here );

        struct ctx_pill {
            icon_id icon;
            std::string sub;
            input_event ev;
            SDL_Color col;
        };
        std::vector<ctx_pill> pills;
        auto push_pill = [&pills]( icon_id ic, const std::string &sub, int key, SDL_Color col ) {
            if( pills.size() >= 6 ) {
                return;
            }
            for( const ctx_pill &p : pills ) {
                if( p.ev.get_first_input() == key ) {
                    return;
                }
            }
            pills.push_back( { ic, sub, input_event( key, input_event_t::keyboard_char ), col } );
        };

        // Always-available core controls requested onscreen at all times
        push_pill( icon_id::backpack, _( "INV" ), 'i', { 205, 215, 235, 255 } );
        push_pill( icon_id::hand, _( "EXAM" ), 'e', { 130, 230, 165, 255 } );
        push_pill( icon_id::burst, _( "SMASH" ), 's', { 255, 135, 95, 255 } );

        // World/Tile triggers
        if( here.has_flag( ter_furn_flag::TFLAG_GOES_UP, pos ) ) {
            push_pill( icon_id::stairs_up, _( "UP" ), '<', { 140, 230, 255, 255 } );
        }
        if( here.has_flag( ter_furn_flag::TFLAG_GOES_DOWN, pos ) ) {
            push_pill( icon_id::stairs_down, _( "DN" ), '>', { 140, 230, 255, 255 } );
        }

        bool adj_door = false;
        bool near_corpse = false;
        bool adj_veh = false;
        for( const tripoint_bub_ms &p : here.points_in_radius( pos, 1 ) ) {
            if( here.has_flag( ter_furn_flag::TFLAG_DOOR, p ) ) {
                adj_door = true;
            }
            if( here.veh_at( p ) ) {
                adj_veh = true;
            }
            if( !near_corpse && here.has_items( p ) ) {
                for( const item &it : here.i_at( p ) ) {
                    if( it.is_corpse() ) {
                        near_corpse = true;
                        break;
                    }
                }
            }
        }

        if( you.get_grab_type() != object_type::NONE ) {
            push_pill( icon_id::grab, _( "REL" ), 'G', { 255, 200, 95, 255 } );
        } else if( you.is_hauling() ) {
            push_pill( icon_id::grab, _( "HAUL" ), '\\', { 175, 220, 245, 255 } );
        }
        if( near_corpse && ctx == hud_context::explore ) {
            push_pill( icon_id::cleaver, _( "BUTCH" ), 'B', { 255, 130, 110, 255 } );
        }
        if( adj_door && ctx == hud_context::explore ) {
            push_pill( icon_id::door, _( "DOOR" ), 'o', { 230, 205, 125, 255 } );
        }
        if( adj_veh && ctx != hud_context::driving ) {
            push_pill( icon_id::wheel, _( "VEH" ), '^', { 245, 205, 100, 255 } );
        }
        if( here.has_items( pos ) && ctx == hud_context::explore ) {
            push_pill( icon_id::backpack, _( "LOOT" ), '/', { 150, 230, 175, 255 } );
        }

        // Combat & Abilities triggers
        const item_location wielded = you.get_wielded_item();
        if( wielded && wielded->is_gun() && wielded->ammo_remaining() <= 0 ) {
            push_pill( icon_id::reload, _( "RLD" ), 'r', { 255, 140, 85, 255 } );
        }
        if( ctx == hud_context::melee_danger || ctx == hud_context::ranged_danger ) {
            if( !you.get_bionics().empty() ) {
                push_pill( icon_id::bolt, _( "CBM" ), 'p', { 100, 195, 255, 255 } );
            }
            if( !you.get_mutations().empty() ) {
                push_pill( icon_id::dna, _( "MUT" ), '[', { 195, 125, 255, 255 } );
            }
            push_pill( icon_id::throw_arc, _( "THR" ), 't', { 255, 185, 95, 255 } );
        }

        if( !pills.empty() ) {
            const int dpad_right = dpad_left + ( cell * 3 + gap * 2 );
            const int pri_size_est = static_cast<int>( std::round( cell * 1.38f ) );
            const int sec_size_est = static_cast<int>( std::round( cell * 0.96f ) );
            const int cluster_left = env.window_w - margin_x - pri_size_est - gap - sec_size_est;
            const int avail_center_w = std::max( 120, cluster_left - dpad_right - gap * 2 );

            int pill_sz = std::clamp( static_cast<int>( cell * 0.78f ), 44, 72 );
            const int count = static_cast<int>( pills.size() );
            const int max_pill_sz = ( avail_center_w - ( count - 1 ) * gap ) / std::max( 1, count );
            if( max_pill_sz < pill_sz ) {
                pill_sz = std::max( 36, max_pill_sz );
            }

            const int total_w = count * pill_sz + ( count - 1 ) * gap;
            int px = dpad_right + gap + std::max( 0, ( avail_center_w - total_w ) / 2 );
            const int py = env.window_h - margin_y - pill_sz;
            for( const ctx_pill &cp : pills ) {
                if( px + pill_sz > cluster_left - gap ) {
                    break;
                }
                hud_button b;
                b.rect = SDL_Rect{ px, py, pill_sz, pill_sz };
                b.icon = cp.icon;
                b.sublabel = cp.sub;
                b.ev = cp.ev;
                b.accent = cp.col;
                g_buttons.push_back( std::move( b ) );
                px += pill_sz + gap;
            }
        }
    }

    // =========================================================================
    // 5. Right Thumb: Context-Sensitive 4-Button Action Cluster (with Icons)
    // =========================================================================
    const int pri_size = static_cast<int>( std::round( cell * 1.38f ) );
    const int sec_size = static_cast<int>( std::round( cell * 0.96f ) );
    const int pri_x = env.window_w - margin_x - pri_size;
    const int pri_y = env.window_h - margin_y - pri_size;

    const SDL_Rect rect_primary{ pri_x, pri_y, pri_size, pri_size };
    const SDL_Rect rect_sec_left{ pri_x - gap - sec_size, pri_y + ( pri_size - sec_size ), sec_size, sec_size };
    const SDL_Rect rect_sec_top{ pri_x + ( pri_size - sec_size ), pri_y - gap - sec_size, sec_size, sec_size };
    const SDL_Rect rect_sec_diag{ pri_x - gap - sec_size, pri_y - gap - sec_size, sec_size, sec_size };

    combat_overhaul::combat_stance st = combat_overhaul::combat_stance::balanced;
    if( g ) {
        st = static_cast<combat_overhaul::combat_stance>( get_player_character().combat_stance_val );
    }
    const SDL_Color stance_col =
        ( st == combat_overhaul::combat_stance::aggressive ) ? SDL_Color{ 255, 110, 85, 255 } :
        ( st == combat_overhaul::combat_stance::guard )      ? SDL_Color{ 95, 225, 255, 255 } :
        SDL_Color{ 215, 220, 230, 255 };
    const std::string stance_lbl = combat_overhaul::stance_short_label( st );

    auto add_btn = []( const SDL_Rect &r, const icon_id ic, const std::string &sub,
                       const input_event &ev, const SDL_Color &acc, bool primary = false,
                       button_kind kind = button_kind::key_event ) {
        hud_button b;
        b.rect = r;
        b.icon = ic;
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
            add_btn( rect_primary, icon_id::hand, items_here ? _( "GET" ) : _( "ACT" ),
                     input_event( items_here ? 'g' : 'e', input_event_t::keyboard_char ),
                     SDL_Color{ 120, 230, 155, 255 }, true );
            add_btn( rect_sec_left, icon_id::backpack, _( "INV" ),
                     input_event( 'i', input_event_t::keyboard_char ),
                     SDL_Color{ 210, 215, 230, 255 } );
            add_btn( rect_sec_top, icon_id::compass, _( "MAP" ),
                     input_event( 'm', input_event_t::keyboard_char ),
                     SDL_Color{ 155, 210, 255, 255 } );
            add_btn( rect_sec_diag, icon_id::search_glass, _( "LOOK" ),
                     input_event( 'x', input_event_t::keyboard_char ),
                     SDL_Color{ 200, 215, 230, 255 } );
            break;
        }
        case hud_context::melee_danger: {
            add_btn( rect_primary, icon_id::sword, _( "ATK" ),
                     input_event( '\t', input_event_t::keyboard_char ),
                     SDL_Color{ 255, 105, 85, 255 }, true );
            add_btn( rect_sec_left, icon_id::shield, stance_lbl,
                     input_event( '`', input_event_t::keyboard_char ),
                     stance_col );
            add_btn( rect_sec_top, icon_id::swap, _( "SWAP" ),
                     input_event( 'w', input_event_t::keyboard_char ),
                     SDL_Color{ 235, 200, 110, 255 } );
            add_btn( rect_sec_diag, icon_id::backpack, _( "INV" ),
                     input_event( 'i', input_event_t::keyboard_char ),
                     SDL_Color{ 180, 210, 240, 255 } );
            break;
        }
        case hud_context::ranged_danger: {
            add_btn( rect_primary, icon_id::crosshair, _( "AIM" ),
                     input_event( 'f', input_event_t::keyboard_char ),
                     SDL_Color{ 255, 165, 70, 255 }, true );
            add_btn( rect_sec_left, icon_id::reload, _( "RLD" ),
                     input_event( 'r', input_event_t::keyboard_char ),
                     SDL_Color{ 140, 225, 255, 255 } );
            add_btn( rect_sec_top, icon_id::burst, _( "MODE" ),
                     input_event( 'F', input_event_t::keyboard_char ),
                     SDL_Color{ 240, 205, 110, 255 } );
            add_btn( rect_sec_diag, icon_id::shield, stance_lbl,
                     input_event( '`', input_event_t::keyboard_char ),
                     stance_col );
            break;
        }
        case hud_context::aiming: {
            const combat_overhaul::aim_tier tier = combat_overhaul::get_player_aim_tier();
            const int fire_key = ( tier == combat_overhaul::aim_tier::quick ) ? 'f' :
                                 ( tier == combat_overhaul::aim_tier::precise ? 'p' : 'c' );
            add_btn( rect_primary, icon_id::crosshair, combat_overhaul::aim_tier_label( tier ),
                     input_event( fire_key, input_event_t::keyboard_char ),
                     SDL_Color{ 255, 85, 75, 255 }, true );
            add_btn( rect_sec_left, icon_id::burst, combat_overhaul::aim_tier_label( tier ),
                     input_event(),
                     SDL_Color{ 255, 215, 85, 255 }, false, button_kind::cycle_aim_tier );
            add_btn( rect_sec_top, icon_id::chevron_right, _( "NEXT" ),
                     input_event( '+', input_event_t::keyboard_char ),
                     SDL_Color{ 130, 225, 255, 255 } );
            add_btn( rect_sec_diag, icon_id::cancel_x, _( "ESC" ),
                     input_event( KEY_ESCAPE, input_event_t::keyboard_char ),
                     SDL_Color{ 230, 145, 145, 255 } );
            break;
        }
        case hud_context::driving: {
            add_btn( rect_primary, icon_id::arrow_n, _( "GAS" ),
                     input_event( KEY_UP, input_event_t::keyboard_char ),
                     SDL_Color{ 120, 235, 150, 255 }, true );
            add_btn( rect_sec_left, icon_id::arrow_s, _( "BRK" ),
                     input_event( KEY_DOWN, input_event_t::keyboard_char ),
                     SDL_Color{ 255, 120, 95, 255 } );
            add_btn( rect_sec_top, icon_id::wheel, _( "CTRL" ),
                     input_event( '^', input_event_t::keyboard_char ),
                     SDL_Color{ 235, 205, 120, 255 } );
            add_btn( rect_sec_diag, icon_id::dot_wait, _( "WAIT" ),
                     input_event( '.', input_event_t::keyboard_char ),
                     SDL_Color{ 195, 205, 220, 255 } );
            break;
        }
        case hud_context::universal_menu:
            break;
    }

    // =========================================================================
    // 6. Right-Side Compact Live Message Log Panel (below floating minimap & above action cluster)
    // =========================================================================
    if( g && get_option<bool>( "ANDROID_HUD_COMPACT_LOG" ) && !g_state.sidebar_peek ) {
        const int panel_right = env.window_w - margin_x;
        const int btn_col_left = std::min( env.window_w - margin_x - util_sz * 3 - gap * 2,
                                           rect_sec_diag.x );
        const int panel_w = std::clamp( std::max( panel_right - btn_col_left,
                                        static_cast<int>( env.window_w * 0.165f ) ),
                                        180, 420 );
        const bool show_minimap = get_option<bool>( "ANDROID_HUD_HIDE_SIDEBAR" );
        const int minimap_h = show_minimap
                              ? std::clamp( std::min( panel_w, static_cast<int>( env.window_h * 0.26f ) ), 140, 260 )
                              : 0;
        const int log_top = util_y + util_sz + gap + ( show_minimap ? ( minimap_h + gap ) : 0 );
        const int log_bot = rect_sec_top.y - gap;
        const int log_h = log_bot - log_top;
        if( log_h >= 96 ) {
            const int panel_x = panel_right - panel_w;
            hud_button log_panel;
            log_panel.rect = SDL_Rect{ panel_x, log_top, panel_w, log_h };
            log_panel.accent = SDL_Color{ 130, 165, 210, 255 };
            log_panel.is_custom_panel = true;
            g_buttons.push_back( std::move( log_panel ) );
        }
    }
}

int msg_type_to_color_idx( const game_message_type type, const bool is_recent )
{
    switch( type ) {
        case m_bad:
            return 12; // bright red
        case m_warning:
        case m_headshot:
        case m_critical:
            return 14; // bright yellow
        case m_good:
            return 10; // bright green
        case m_info:
            return 11; // bright cyan
        case m_mixed:
            return 13; // bright magenta
        case m_debug:
            return 9;  // bright blue
        case m_grazing:
        case m_neutral:
        default:
            return is_recent ? 15 : 7; // white if recent, light gray if older
    }
}

std::vector<std::string> wrap_log_line( const std::string &text, const int max_cols )
{
    std::vector<std::string> out;
    if( text.empty() || max_cols <= 2 ) {
        return out;
    }
    std::istringstream iss( text );
    std::string word;
    std::string current;
    int cur_w = 0;

    while( iss >> word ) {
        const int word_w = std::max( 1, utf8_width( word ) );
        if( current.empty() ) {
            if( word_w <= max_cols ) {
                current = word;
                cur_w = word_w;
            } else {
                // Hard-truncate very long unbroken tokens
                current = utf8_truncate( word, max_cols );
                out.push_back( current );
                current.clear();
                cur_w = 0;
            }
        } else if( cur_w + 1 + word_w <= max_cols ) {
            current += ' ';
            current += word;
            cur_w += 1 + word_w;
        } else {
            out.push_back( current );
            if( word_w <= max_cols ) {
                current = word;
                cur_w = word_w;
            } else {
                current = utf8_truncate( word, max_cols );
                out.push_back( current );
                current.clear();
                cur_w = 0;
            }
        }
    }
    if( !current.empty() ) {
        out.push_back( current );
    }
    return out;
}

int hit_test_button( const float x, const float y )
{
    for( size_t i = 0; i < g_buttons.size(); ++i ) {
        if( g_buttons[i].is_custom_panel ) {
            continue;
        }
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
    if( category == "STRING_INPUT" || category == "STRING_EDITOR" ||
        category == "HELP_KEYBINDINGS" ) {
        return false;
    }
    return true;
}

bool is_hud_touch_active()
{
    return g_state.active;
}

bool is_drawer_open()
{
    return g_state.drawer_open;
}

bool is_classic_sidebar_hidden()
{
    return get_option<std::string>( "ANDROID_HUD_MODE" ) == "dynamic" &&
           get_option<bool>( "ANDROID_HUD_HIDE_SIDEBAR" ) &&
           !g_state.sidebar_peek;
}

touch_result handle_finger_down( const hud_env &env, const float x, const float y,
                                 const uint32_t ticks )
{
    touch_result res;
    if( !env.hud_visible || env.ime_visible ||
        !is_active_for_category( env.input_category ) ) {
        g_state.active = false;
        g_state.down_btn_idx = -1;
        g_state.active_btn_idx = -1;
        return res;
    }

    rebuild_layout( env );
    const int idx = hit_test_button( x, y );
    if( idx < 0 ) {
        if( g_state.drawer_open ) {
            // Tapping outside buttons while drawer is open closes the drawer and consumes the tap
            g_state.drawer_open = false;
            g_state.active = false;
            g_state.down_btn_idx = -1;
            g_state.active_btn_idx = -1;
            res.consumed = true;
            return res;
        }
        g_state.active = false;
        g_state.down_btn_idx = -1;
        g_state.active_btn_idx = -1;
        return res;
    }

    res.consumed = true;
    g_state.active = true;
    g_state.down_btn_idx = idx;
    g_state.active_btn_idx = idx;
    g_state.is_dpad = g_buttons[idx].is_dpad;
    g_state.down_time = ticks;
    g_state.last_repeat_time = 0;
    g_state.repeated_once = false;
    g_state.fired_on_down = false;
    g_state.long_press_handled = false;

    // Fire D-Pad directional steps immediately on finger-down for zero lift latency!
    if( g_buttons[idx].is_dpad && g_buttons[idx].kind == button_kind::key_event ) {
        res.event = g_buttons[idx].ev;
        g_state.fired_on_down = true;
    }
    return res;
}

bool handle_finger_motion( const hud_env &env, const float x, const float y, const uint32_t )
{
    if( !g_state.active ) {
        return false;
    }
    rebuild_layout( env );
    const int idx = hit_test_button( x, y );
    if( g_state.is_dpad ) {
        if( idx >= 0 && g_buttons[idx].is_dpad ) {
            g_state.active_btn_idx = idx;
        }
    } else {
        g_state.active_btn_idx = ( idx == g_state.down_btn_idx ) ? idx : -1;
    }
    return true;
}

touch_result handle_finger_up( const hud_env &env, const float x, const float y, const uint32_t )
{
    touch_result res;
    if( !g_state.active ) {
        return res;
    }
    res.consumed = true;
    rebuild_layout( env );

    const int idx = hit_test_button( x, y );
    const bool already_repeated = g_state.repeated_once;
    const bool already_fired_down = g_state.fired_on_down;
    const bool was_dpad = g_state.is_dpad;
    const bool was_long_press = g_state.long_press_handled;
    const int down_idx = g_state.down_btn_idx;
    const int prev_idx = g_state.active_btn_idx;

    g_state.active = false;
    g_state.is_dpad = false;
    g_state.down_btn_idx = -1;
    g_state.active_btn_idx = -1;
    g_state.repeated_once = false;
    g_state.fired_on_down = false;
    g_state.long_press_handled = false;

    if( was_long_press || already_fired_down ) {
        return res;
    }

    const int target_idx = was_dpad
                           ? ( ( idx >= 0 && g_buttons[idx].is_dpad ) ? idx : prev_idx )
                           : ( ( idx >= 0 && idx == down_idx ) ? idx : -1 );
    if( target_idx < 0 || target_idx >= static_cast<int>( g_buttons.size() ) ) {
        return res;
    }
    if( was_dpad && already_repeated ) {
        return res;
    }

    const hud_button &btn = g_buttons[target_idx];
    switch( btn.kind ) {
        case button_kind::cycle_aim_tier:
            combat_overhaul::cycle_player_aim_tier();
            break;
        case button_kind::toggle_drawer:
            g_state.drawer_open = !g_state.drawer_open;
            g_state.drawer_page = 0;
            break;
        case button_kind::close_drawer:
            g_state.drawer_open = false;
            break;
        case button_kind::select_drawer_tab:
            g_state.drawer_tab = btn.param;
            g_state.drawer_page = 0;
            break;
        case button_kind::drawer_page_prev:
            if( g_state.drawer_page > 0 ) {
                --g_state.drawer_page;
            }
            break;
        case button_kind::drawer_page_next:
            ++g_state.drawer_page;
            break;
        case button_kind::drawer_action:
            g_state.drawer_open = false;
            res.event = btn.ev;
            break;
        case button_kind::toggle_collapse:
            g_state.hud_collapsed = !g_state.hud_collapsed;
            g_state.drawer_open = false;
            break;
        case button_kind::toggle_keyboard:
            g_state.drawer_open = false;
            res.request_toggle_keyboard = true;
            break;
        case button_kind::toggle_sidebar_peek:
            g_state.sidebar_peek = !g_state.sidebar_peek;
            g_state.drawer_open = false;
            res.request_resize_ui = true;
            break;
        case button_kind::toggle_menu_dpad:
            g_state.menu_dpad_open = !g_state.menu_dpad_open;
            break;
        case button_kind::menu_page_prev:
            if( g_state.menu_page > 0 ) {
                --g_state.menu_page;
            }
            break;
        case button_kind::menu_page_next:
            ++g_state.menu_page;
            break;
        case button_kind::key_event:
        default:
            res.event = btn.ev;
            break;
    }
    return res;
}

std::optional<input_event> poll_hold( const hud_env &env, const uint32_t ticks, bool &needs_redraw )
{
    needs_redraw = false;
    if( !g_state.active || g_state.active_btn_idx < 0 ||
        !is_active_for_category( env.input_category ) ) {
        return std::nullopt;
    }

    rebuild_layout( env );
    if( g_state.active_btn_idx >= static_cast<int>( g_buttons.size() ) ) {
        return std::nullopt;
    }

    const hud_button &btn = g_buttons[g_state.active_btn_idx];

    // Long-press inside Command Drawer pins/unpins Favorites!
    if( btn.kind == button_kind::drawer_action && !g_state.long_press_handled ) {
        if( ticks - g_state.down_time >= 450 ) {
            toggle_favorite( btn.fav_key );
            g_state.long_press_handled = true;
            needs_redraw = true;
        }
        return std::nullopt;
    }

    // D-Pad hold-to-repeat
    if( !g_state.is_dpad || !btn.is_dpad ) {
        return std::nullopt;
    }
    const uint32_t initial_delay = static_cast<uint32_t>(
                                       std::clamp( get_option<int>( "ANDROID_INITIAL_DELAY" ), 110, 220 ) );
    const uint32_t repeat_delay = static_cast<uint32_t>(
                                      std::max( 55, get_option<int>( "ANDROID_REPEAT_DELAY_MIN" ) ) );

    if( ticks - g_state.down_time < initial_delay ) {
        return std::nullopt;
    }
    if( g_state.last_repeat_time > 0 && ticks - g_state.last_repeat_time < repeat_delay ) {
        return std::nullopt;
    }

    g_state.last_repeat_time = ticks;
    g_state.repeated_once = true;
    needs_redraw = true;
    return btn.ev;
}

std::optional<input_event> handle_map_tap( const hud_env &env,
        const std::optional<tripoint_bub_ms> &map_tile, const uint32_t ticks )
{
    if( g_state.drawer_open || !get_option<bool>( "ANDROID_TAP_TO_TARGET" ) || !map_tile || !g ) {
        return std::nullopt;
    }

    const Character &you = get_player_character();
    const map &here = get_map();
    const tripoint_bub_ms p = *map_tile;

    if( env.input_category == "TARGET" ) {
        return input_event( MouseInput::LeftButtonReleased, input_event_t::mouse );
    }
    if( env.input_category != "DEFAULTMODE" ) {
        return std::nullopt;
    }

    const tripoint_bub_ms you_pos = you.pos_bub( here );
    if( p == you_pos ) {
        if( here.has_items( you_pos ) ) {
            return input_event( 'g', input_event_t::keyboard_char );
        }
        return input_event( '.', input_event_t::keyboard_char );
    }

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

    if( square_dist( you_pos, p ) <= 1 ) {
        if( here.has_furn( p ) || here.has_items( p ) ) {
            return input_event( 'e', input_event_t::keyboard_char );
        }
    }

    return std::nullopt;
}

void draw( const SDL_Renderer_Ptr &renderer, const hud_env &env, const draw_text_fn &draw_text,
           const draw_text_left_fn &draw_text_left, const draw_minimap_fn &draw_minimap )
{
    if( !env.hud_visible || env.ime_visible ||
        !is_active_for_category( env.input_category ) ) {
        return;
    }

    rebuild_layout( env );
    const float opacity = std::clamp( get_option<int>( "ANDROID_HUD_OPACITY" ) * 0.01f, 0.15f, 1.0f );
    const hud_context ctx = resolve_context( env );

    SetRenderDrawBlendMode( renderer, SDL_BLENDMODE_BLEND );

    // Translucent backdrop when Command Drawer is open
    if( g_state.drawer_open ) {
        SDL_Rect full{ 0, 0, env.window_w, env.window_h };
        SetRenderDrawColor( renderer, 8, 10, 16, static_cast<uint8_t>( 210.0f * std::min( 1.0f, opacity + 0.15f ) ) );
        RenderFillRect( renderer, &full );
    }

    // Draw all active HUD buttons (icons + compact sublabels)
    for( size_t i = 0; i < g_buttons.size(); ++i ) {
        const hud_button &b = g_buttons[i];
        const bool pressed = g_state.active && g_state.active_btn_idx == static_cast<int>( i );

        // Custom-rendered Compact Live Log Panel (display-only, non-interactive)
        if( b.is_custom_panel ) {
            const SDL_Rect &pr = b.rect;
            const uint8_t bg_a = static_cast<uint8_t>( 155.0f * opacity );
            const uint8_t border_a = static_cast<uint8_t>( 175.0f * opacity );

            SetRenderDrawColor( renderer, 12, 16, 22, bg_a );
            RenderFillRect( renderer, &pr );

            SetRenderDrawColor( renderer, 95, 120, 155, border_a );
            RenderDrawRect( renderer, &pr );

            const int header_h = std::clamp( pr.h / 18, 22, 32 );
            SDL_Rect hdr{ pr.x + 1, pr.y + 1, std::max( 1, pr.w - 2 ), header_h };
            SetRenderDrawColor( renderer, 24, 32, 46, bg_a );
            RenderFillRect( renderer, &hdr );

            SetRenderDrawColor( renderer, 95, 120, 155, static_cast<uint8_t>( 145.0f * opacity ) );
            SDL_RenderLine( renderer.get(), static_cast<float>( pr.x + 1 ),
                            static_cast<float>( pr.y + header_h ),
                            static_cast<float>( pr.x + pr.w - 2 ),
                            static_cast<float>( pr.y + header_h ) );

            const int pad = 8;
            if( draw_text_left ) {
                const int hdr_font_h = std::max( 12, header_h - 8 );
                draw_text_left( _( "LOG" ), pr.x + pad, pr.y + ( header_h - hdr_font_h ) / 2,
                                hdr_font_h, 11, opacity );

                const int body_top = pr.y + header_h + 6;
                const int body_h = pr.y + pr.h - body_top - 6;
                const int line_h = std::clamp( static_cast<int>( env.window_h * 0.022f ), 15, 24 );
                const int line_step = line_h + 3;
                const int max_lines = std::max( 1, body_h / line_step );

                const float char_w = std::max( 5.0f, static_cast<float>( line_h ) *
                                               static_cast<float>( std::max( 1, env.font_w ) ) /
                                               static_cast<float>( std::max( 1, env.font_h ) ) );
                const int max_cols = std::max( 10, static_cast<int>( static_cast<float>( pr.w - pad * 2 ) / char_w ) );

                struct wrapped_line {
                    std::string text;
                    int color_idx;
                };
                std::vector<wrapped_line> lines;
                const std::vector<Messages::colored_message> msgs = Messages::recent_colored_messages( 28 );
                for( const Messages::colored_message &cm : msgs ) {
                    const int col_idx = msg_type_to_color_idx( cm.type, cm.is_recent );
                    std::vector<std::string> wrapped = wrap_log_line( cm.text, max_cols );
                    for( std::string &wl : wrapped ) {
                        lines.push_back( { std::move( wl ), col_idx } );
                    }
                }

                if( lines.empty() ) {
                    draw_text_left( _( "No messages yet." ), pr.x + pad, body_top, line_h, 7,
                                    opacity * 0.75f );
                } else {
                    const int start_idx = std::max( 0, static_cast<int>( lines.size() ) - max_lines );
                    int cur_y = body_top;
                    for( int li = start_idx; li < static_cast<int>( lines.size() ); ++li ) {
                        if( cur_y + line_h > pr.y + pr.h - 4 ) {
                            break;
                        }
                        draw_text_left( lines[li].text, pr.x + pad, cur_y, line_h,
                                        lines[li].color_idx, opacity );
                        cur_y += line_step;
                    }
                }
            }
            continue;
        }

        const uint8_t bg_a = static_cast<uint8_t>( ( pressed ? 225.0f : 155.0f ) * opacity );
        const uint8_t border_a = static_cast<uint8_t>( ( pressed ? 255.0f : 215.0f ) * opacity );
        const uint8_t icon_a = static_cast<uint8_t>( 245.0f * opacity );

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

        // Gold star indicator on pinned drawer favorites
        if( b.is_pinned ) {
            const int sr = std::max( 4, std::min( b.rect.w, b.rect.h ) / 9 );
            draw_icon( renderer, icon_id::star_fav, b.rect.x + b.rect.w - sr - 5,
                       b.rect.y + sr + 5, sr, SDL_Color{ 255, 215, 65, 255 }, icon_a );
        }

        int text_col = 15;
        if( b.accent.r >= 220 && b.accent.g <= 130 ) {
            text_col = 12;
        } else if( b.accent.g >= 200 && b.accent.b >= 220 ) {
            text_col = 11;
        } else if( b.accent.r >= 220 && b.accent.g >= 180 ) {
            text_col = 14;
        } else if( b.accent.g >= 210 && b.accent.r <= 150 ) {
            text_col = 10;
        }

        const bool has_icon = ( b.icon != icon_id::none );
        const bool has_label = !b.label.empty();
        const bool has_sub = !b.sublabel.empty();

        if( has_icon && !has_label && !has_sub ) {
            const int ir = std::max( 6, std::min( b.rect.w, b.rect.h ) * 30 / 100 );
            draw_icon( renderer, b.icon, b.rect.x + b.rect.w / 2, b.rect.y + b.rect.h / 2,
                       ir, b.accent, icon_a );
        } else if( has_icon && has_sub && !has_label ) {
            const int ir = std::max( 5, std::min( b.rect.w, b.rect.h ) * 24 / 100 );
            draw_icon( renderer, b.icon, b.rect.x + b.rect.w / 2,
                       b.rect.y + static_cast<int>( b.rect.h * 0.38f ), ir, b.accent, icon_a );
            draw_text( b.sublabel, b.rect.x + b.rect.w / 2,
                       b.rect.y + static_cast<int>( b.rect.h * 0.78f ),
                       static_cast<int>( b.rect.w * 0.84f ), static_cast<int>( b.rect.h * 0.28f ),
                       text_col, opacity );
        } else if( has_icon && has_label ) {
            // Drawer / menu tile with icon on left or top + crisp label
            if( b.rect.w > b.rect.h * 1.25f ) {
                const int ir = std::max( 5, b.rect.h * 26 / 100 );
                draw_icon( renderer, b.icon, b.rect.x + ir + 8, b.rect.y + b.rect.h / 2,
                           ir, b.accent, icon_a );
                draw_text( b.label, b.rect.x + ir * 2 + 12 + ( b.rect.w - ir * 2 - 16 ) / 2,
                           b.rect.y + ( has_sub ? static_cast<int>( b.rect.h * 0.38f ) : b.rect.h / 2 ),
                           std::max( 16, b.rect.w - ir * 2 - 18 ),
                           static_cast<int>( b.rect.h * ( has_sub ? 0.42f : 0.52f ) ),
                           text_col, opacity );
                if( has_sub ) {
                    draw_text( b.sublabel, b.rect.x + ir * 2 + 12 + ( b.rect.w - ir * 2 - 16 ) / 2,
                               b.rect.y + static_cast<int>( b.rect.h * 0.76f ),
                               std::max( 16, b.rect.w - ir * 2 - 18 ),
                               static_cast<int>( b.rect.h * 0.26f ), 7, opacity * 0.85f );
                }
            } else {
                const int ir = std::max( 5, std::min( b.rect.w, b.rect.h ) * 22 / 100 );
                draw_icon( renderer, b.icon, b.rect.x + b.rect.w / 2,
                           b.rect.y + static_cast<int>( b.rect.h * 0.34f ), ir, b.accent, icon_a );
                draw_text( b.label, b.rect.x + b.rect.w / 2,
                           b.rect.y + static_cast<int>( b.rect.h * 0.76f ),
                           static_cast<int>( b.rect.w * 0.86f ), static_cast<int>( b.rect.h * 0.30f ),
                           text_col, opacity );
            }
        } else {
            // Text-only tile
            if( has_sub ) {
                draw_text( b.label, b.rect.x + b.rect.w / 2,
                           b.rect.y + static_cast<int>( b.rect.h * 0.38f ),
                           static_cast<int>( b.rect.w * 0.86f ), static_cast<int>( b.rect.h * 0.42f ),
                           text_col, opacity );
                draw_text( b.sublabel, b.rect.x + b.rect.w / 2,
                           b.rect.y + static_cast<int>( b.rect.h * 0.76f ),
                           static_cast<int>( b.rect.w * 0.78f ), static_cast<int>( b.rect.h * 0.26f ),
                           7, opacity * 0.85f );
            } else {
                draw_text( b.label, b.rect.x + b.rect.w / 2, b.rect.y + b.rect.h / 2,
                           static_cast<int>( b.rect.w * 0.86f ), static_cast<int>( b.rect.h * 0.52f ),
                           text_col, opacity );
            }
        }
    }

    // Top-Left Compact Stance & Posture Pill (gameplay & aiming only, when not collapsed/drawer)
    if( g && !g_state.hud_collapsed && !g_state.drawer_open && ctx != hud_context::universal_menu ) {
        const Character &you = get_player_character();
        const combat_overhaul::combat_stance st =
            static_cast<combat_overhaul::combat_stance>( you.combat_stance_val );
        const float poise = combat_overhaul::get_posture_ratio( you );
        const bool staggered = combat_overhaul::is_posture_broken( you );

        const int pill_w = std::clamp( env.window_w / 8, 118, 210 );
        const int pill_h = std::clamp( env.window_h / 16, 40, 64 );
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

        const std::string title = staggered ? _( "STAGGER!" ) : combat_overhaul::stance_name( st );
        const int title_col = staggered ? 14 :
                              ( st == combat_overhaul::combat_stance::aggressive ? 12 :
                                ( st == combat_overhaul::combat_stance::guard ? 11 : 15 ) );
        draw_text( title, pill.x + pill.w / 2, pill.y + static_cast<int>( pill.h * 0.35f ),
                   pill.w - 14, static_cast<int>( pill.h * 0.42f ), title_col, opacity );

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

        // =====================================================================
        // Slim Floating HUD Widgets (when classic sidebar is hidden to maximize play area)
        // All widgets below are display-only (touches pass through to map).
        // =====================================================================
        if( is_classic_sidebar_hidden() ) {
            const avatar &av = get_avatar();
            const float user_scale = std::clamp( get_option<float>( "ANDROID_DPAD_SCALE" ), 0.60f, 1.60f );
            const float base_unit = std::clamp( std::min( env.window_w, env.window_h ) * 0.085f * user_scale,
                                                44.0f, 128.0f );
            const int cell = static_cast<int>( std::round( base_unit ) );
            const int gap = std::max( 4, cell / 10 );
            const int margin_x = std::max( 14, static_cast<int>( env.window_w * 0.022f ) );
            const int margin_y = std::max( 14, static_cast<int>( env.window_h * 0.030f ) );
            const int move_w = std::clamp( static_cast<int>( cell * 0.96f ), 52, 86 );
            const int util_sz = std::clamp( static_cast<int>( cell * 0.76f ), 44, 72 );
            const int util_y = std::max( 10, static_cast<int>( env.window_h * 0.015f ) );
            const int top_right_left = env.window_w - margin_x - util_sz * 4 - gap * 3;
            const uint8_t panel_bg_a = static_cast<uint8_t>( 160.0f * opacity );
            const uint8_t panel_bd_a = static_cast<uint8_t>( 185.0f * opacity );

            // 1. Compact Vitals Strip (6 limb HP bars + Stamina bar + Speed/Pain)
            const int vitals_x = pill_x + pill_w + gap + move_w + gap;
            const int vitals_w = std::clamp( env.window_w / 5, 168, 256 );
            if( vitals_x + vitals_w + gap < top_right_left ) {
                SDL_Rect vr{ vitals_x, pill_y, vitals_w, pill_h };
                SetRenderDrawColor( renderer, 12, 16, 22, panel_bg_a );
                RenderFillRect( renderer, &vr );
                SetRenderDrawColor( renderer, 95, 125, 160, panel_bd_a );
                RenderDrawRect( renderer, &vr );

                // 6 mini limb HP bars: H, T, LA, RA, LL, RL
                static const bodypart_id limbs[6] = {
                    bodypart_id( "head" ), bodypart_id( "torso" ),
                    bodypart_id( "arm_l" ), bodypart_id( "arm_r" ),
                    bodypart_id( "leg_l" ), bodypart_id( "leg_r" )
                };
                const int limbs_w = static_cast<int>( vr.w * 0.66f );
                const int pad = 5;
                const int lgap = 3;
                const int bar_w = std::max( 6, ( limbs_w - pad * 2 - lgap * 5 ) / 6 );
                const int stam_h = std::max( 4, vr.h / 7 );
                const int lbar_h = std::max( 8, vr.h - pad * 2 - stam_h - 4 );

                for( int li = 0; li < 6; ++li ) {
                    const int cur = std::max( 0, av.get_part_hp_cur( limbs[li] ) );
                    const int mx = std::max( 1, av.get_part_hp_max( limbs[li] ) );
                    const float ratio = std::clamp( static_cast<float>( cur ) / static_cast<float>( mx ), 0.0f, 1.0f );
                    const int bx = vr.x + pad + li * ( bar_w + lgap );
                    const int by = vr.y + pad;

                    SDL_Rect lbg{ bx, by, bar_w, lbar_h };
                    SetRenderDrawColor( renderer, 35, 40, 48, static_cast<uint8_t>( 200.0f * opacity ) );
                    RenderFillRect( renderer, &lbg );

                    const int fill_h = std::clamp( static_cast<int>( std::round( lbar_h * ratio ) ),
                                                   cur > 0 ? 1 : 0, lbar_h );
                    if( fill_h > 0 ) {
                        SDL_Rect lfg{ bx, by + ( lbar_h - fill_h ), bar_w, fill_h };
                        if( ratio > 0.65f ) {
                            SetRenderDrawColor( renderer, 85, 220, 120, static_cast<uint8_t>( 235.0f * opacity ) );
                        } else if( ratio > 0.35f ) {
                            SetRenderDrawColor( renderer, 245, 200, 65, static_cast<uint8_t>( 235.0f * opacity ) );
                        } else {
                            SetRenderDrawColor( renderer, 255, 75, 70, static_cast<uint8_t>( 245.0f * opacity ) );
                        }
                        RenderFillRect( renderer, &lfg );
                    }
                }

                // Slim Stamina bar along bottom of limb section
                const float stam_ratio = std::clamp(
                                             static_cast<float>( av.get_stamina() ) /
                                             static_cast<float>( std::max( 1, av.get_stamina_max() ) ),
                                             0.0f, 1.0f );
                SDL_Rect sbg{ vr.x + pad, vr.y + vr.h - pad - stam_h,
                              std::max( 10, limbs_w - pad * 2 ), stam_h };
                SetRenderDrawColor( renderer, 32, 38, 48, static_cast<uint8_t>( 200.0f * opacity ) );
                RenderFillRect( renderer, &sbg );
                SDL_Rect sfg{ sbg.x, sbg.y,
                              std::clamp( static_cast<int>( std::round( sbg.w * stam_ratio ) ), 1, sbg.w ),
                              sbg.h };
                SetRenderDrawColor( renderer, stam_ratio < 0.25f ? 255 : 80,
                                    stam_ratio < 0.25f ? 110 : 210, 255,
                                    static_cast<uint8_t>( 235.0f * opacity ) );
                RenderFillRect( renderer, &sfg );

                // Speed & Pain readout on right side of vitals strip
                const int info_x = vr.x + limbs_w;
                const int info_w = std::max( 20, vr.w - limbs_w - 4 );
                const int spd = av.get_speed();
                const int pain = av.get_perceived_pain();
                draw_text( string_format( "S:%d", spd ), info_x + info_w / 2,
                           vr.y + static_cast<int>( vr.h * ( pain > 0 ? 0.32f : 0.50f ) ),
                           info_w, static_cast<int>( vr.h * 0.40f ),
                           spd < 85 ? 14 : 15, opacity );
                if( pain > 0 ) {
                    draw_text( string_format( "P:%d", pain ), info_x + info_w / 2,
                               vr.y + static_cast<int>( vr.h * 0.72f ),
                               info_w, static_cast<int>( vr.h * 0.38f ),
                               pain >= 40 ? 12 : 14, opacity );
                }
            }

            // 2. Top-Center Time & Weather Pill + Smart Status/Needs Alerts
            const int center_left = vitals_x + vitals_w + gap;
            const int center_avail = top_right_left - gap - center_left;
            if( center_avail >= 115 ) {
                const int tw_w = std::clamp( center_avail, 115, 220 );
                const int tw_h = std::clamp( pill_h * 68 / 100, 26, 40 );
                const int tw_x = center_left + ( center_avail - tw_w ) / 2;
                SDL_Rect twr{ tw_x, pill_y, tw_w, tw_h };
                SetRenderDrawColor( renderer, 12, 16, 22, panel_bg_a );
                RenderFillRect( renderer, &twr );
                SetRenderDrawColor( renderer, 95, 120, 155, panel_bd_a );
                RenderDrawRect( renderer, &twr );

                const std::string time_str = to_string_time_of_day( calendar::turn );
                const std::string weather_str = get_weather().weather_id->name.translated();
                const std::string tw_label = utf8_truncate( time_str + " " + weather_str, 20 );
                draw_text( tw_label, twr.x + twr.w / 2, twr.y + twr.h / 2,
                           twr.w - 12, static_cast<int>( twr.h * 0.62f ), 15, opacity );

                // Smart Status/Needs Alerts (only appear when active!)
                struct alert_badge {
                    std::string text;
                    SDL_Color col;
                    int text_col;
                };
                std::vector<alert_badge> alerts;
                if( av.has_effect( efftype_id( "bleed" ) ) ) {
                    alerts.push_back( { _( "BLEED" ), { 255, 70, 65, 255 }, 12 } );
                }
                if( av.has_effect( efftype_id( "infected" ) ) || av.has_effect( efftype_id( "bite" ) ) ) {
                    alerts.push_back( { _( "INFECT" ), { 235, 95, 235, 255 }, 13 } );
                }
                if( av.get_hunger() >= 100 ) {
                    alerts.push_back( { _( "HUNGRY" ), { 245, 195, 70, 255 }, 14 } );
                }
                if( av.get_thirst() >= 80 ) {
                    alerts.push_back( { _( "THIRST" ), { 95, 215, 255, 255 }, 11 } );
                }
                if( av.get_fatigue() >= 191 ) {
                    alerts.push_back( { _( "TIRED" ), { 235, 170, 85, 255 }, 14 } );
                }
                if( av.weight_carried() > av.weight_capacity() ) {
                    alerts.push_back( { _( "HEAVY" ), { 255, 130, 70, 255 }, 12 } );
                }

                if( !alerts.empty() ) {
                    const int max_alerts = std::min( static_cast<int>( alerts.size() ), 4 );
                    const int ab_h = std::clamp( tw_h * 72 / 100, 20, 28 );
                    const int ab_w = std::clamp( ( center_avail - gap * ( max_alerts - 1 ) ) / max_alerts, 52, 86 );
                    const int total_aw = max_alerts * ab_w + ( max_alerts - 1 ) * 4;
                    int ax = center_left + ( center_avail - total_aw ) / 2;
                    const int ay = twr.y + twr.h + 4;
                    for( int ai = 0; ai < max_alerts; ++ai ) {
                        SDL_Rect ar{ ax, ay, ab_w, ab_h };
                        SetRenderDrawColor( renderer, 20, 16, 18, static_cast<uint8_t>( 185.0f * opacity ) );
                        RenderFillRect( renderer, &ar );
                        SetRenderDrawColor( renderer, alerts[ai].col.r, alerts[ai].col.g, alerts[ai].col.b,
                                            static_cast<uint8_t>( 220.0f * opacity ) );
                        RenderDrawRect( renderer, &ar );
                        draw_text( alerts[ai].text, ar.x + ar.w / 2, ar.y + ar.h / 2,
                                   ar.w - 8, static_cast<int>( ar.h * 0.68f ), alerts[ai].text_col, opacity );
                        ax += ab_w + 4;
                    }
                }
            }

            // 3. Wielded Weapon & Ammo Badge (bottom-left, cleanly tucked right above D-Pad)
            {
                const int dpad_w = cell * 3 + gap * 2;
                const int dpad_top = env.window_h - margin_y - dpad_w;
                const int weap_h = std::clamp( static_cast<int>( cell * 0.48f ), 26, 38 );
                const int weap_y = dpad_top - gap - weap_h;
                if( weap_y > pill_y + pill_h + gap ) {
                    SDL_Rect wr{ margin_x, weap_y, dpad_w, weap_h };
                    SetRenderDrawColor( renderer, 12, 16, 22, panel_bg_a );
                    RenderFillRect( renderer, &wr );

                    const item_location wielded = av.get_wielded_item();
                    std::string wlabel = _( "UNARMED" );
                    SDL_Color wborder{ 120, 140, 165, 255 };
                    int wcol = 7;

                    if( wielded ) {
                        const std::string base_name = remove_color_tags( wielded->tname( 1, false ) );
                        if( wielded->is_gun() ) {
                            const int cur_ammo = wielded->ammo_remaining();
                            const int cap_ammo = cur_ammo + wielded->remaining_ammo_capacity();
                            const std::string ammo_str = cap_ammo > 0
                                                         ? string_format( " %d/%d", cur_ammo, cap_ammo )
                                                         : string_format( " %d", cur_ammo );
                            wlabel = utf8_truncate( base_name, 14 ) + ammo_str;
                            wborder = cur_ammo > 0 ? SDL_Color{ 115, 215, 255, 255 } : SDL_Color{ 255, 90, 80, 255 };
                            wcol = cur_ammo > 0 ? 11 : 12;
                        } else {
                            wlabel = utf8_truncate( base_name, 20 );
                            wborder = SDL_Color{ 170, 215, 185, 255 };
                            wcol = 15;
                        }
                    }

                    SetRenderDrawColor( renderer, wborder.r, wborder.g, wborder.b, panel_bd_a );
                    RenderDrawRect( renderer, &wr );
                    draw_text( wlabel, wr.x + wr.w / 2, wr.y + wr.h / 2,
                               wr.w - 12, static_cast<int>( wr.h * 0.62f ), wcol, opacity );
                }
            }

            // 4. Native Pixel Minimap (top-right, below utility pills & above Compact Log)
            {
                const int pri_size = static_cast<int>( std::round( cell * 1.38f ) );
                const int sec_size = static_cast<int>( std::round( cell * 0.96f ) );
                const int pri_x = env.window_w - margin_x - pri_size;
                const int rect_sec_diag_x = pri_x - gap - sec_size;
                const int panel_right = env.window_w - margin_x;
                const int btn_col_left = std::min( env.window_w - margin_x - util_sz * 3 - gap * 2,
                                                   rect_sec_diag_x );
                const int panel_w = std::clamp( std::max( panel_right - btn_col_left,
                                                static_cast<int>( env.window_w * 0.165f ) ),
                                                180, 420 );
                const int minimap_h = std::clamp( std::min( panel_w, static_cast<int>( env.window_h * 0.26f ) ),
                                                  140, 260 );
                const int panel_x = panel_right - panel_w;
                const int map_y = util_y + util_sz + gap;

                SDL_Rect mr{ panel_x, map_y, panel_w, minimap_h };
                SetRenderDrawColor( renderer, 10, 14, 20, static_cast<uint8_t>( 185.0f * opacity ) );
                RenderFillRect( renderer, &mr );

                // Slim header bar with current overmap location name + Z-level when off ground floor
                const int hdr_h = std::clamp( minimap_h / 9, 20, 26 );
                SDL_Rect hdr{ mr.x + 1, mr.y + 1, std::max( 1, mr.w - 2 ), hdr_h };
                SetRenderDrawColor( renderer, 22, 30, 44, static_cast<uint8_t>( 200.0f * opacity ) );
                RenderFillRect( renderer, &hdr );

                if( draw_text_left ) {
                    const int pad = 6;
                    const int hdr_font_h = std::max( 11, hdr_h - 6 );
                    const tripoint_abs_omt omt_pos = av.pos_abs_omt();
                    std::string loc_name = remove_color_tags(
                                               overmap_buffer.ter( omt_pos )->get_name( om_vision_level::full ) );
                    if( loc_name.empty() ) {
                        loc_name = _( "MAP" );
                    }
                    const int z = omt_pos.z();
                    const std::string z_str = ( z != 0 ) ? string_format( "Z%+d", z ) : std::string();
                    const int max_loc_chars = std::max( 8, ( mr.w - pad * 2 ) / std::max( 5, hdr_font_h * 6 / 10 ) -
                                                        ( z_str.empty() ? 0 : static_cast<int>( z_str.size() ) + 1 ) );
                    draw_text_left( utf8_truncate( loc_name, max_loc_chars ),
                                    mr.x + pad, mr.y + ( hdr_h - hdr_font_h ) / 2,
                                    hdr_font_h, 11, opacity );
                    if( !z_str.empty() ) {
                        const float ch_w = static_cast<float>( hdr_font_h ) *
                                           static_cast<float>( std::max( 1, env.font_w ) ) /
                                           static_cast<float>( std::max( 1, env.font_h ) );
                        const int zw = static_cast<int>( std::ceil( utf8_width( z_str ) * ch_w ) );
                        draw_text_left( z_str, mr.x + mr.w - pad - zw,
                                        mr.y + ( hdr_h - hdr_font_h ) / 2,
                                        hdr_font_h, 14, opacity );
                    }
                }

                // Render Cataclysm's native 132x132 reality-bubble pixel minimap directly inside the card
                const int inner_x = mr.x + 2;
                const int inner_y = mr.y + hdr_h + 2;
                const int inner_w = std::max( 1, mr.w - 4 );
                const int inner_h = std::max( 1, mr.h - hdr_h - 4 );
                if( draw_minimap ) {
                    draw_minimap( inner_x, inner_y, inner_w, inner_h );
                }

                // Crisp outer border & header divider on top
                SetRenderDrawColor( renderer, 95, 130, 165, panel_bd_a );
                RenderDrawRect( renderer, &mr );
                SDL_RenderLine( renderer.get(), static_cast<float>( mr.x + 1 ),
                                static_cast<float>( mr.y + hdr_h + 1 ),
                                static_cast<float>( mr.x + mr.w - 2 ),
                                static_cast<float>( mr.y + hdr_h + 1 ) );
            }
        }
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

touch_result handle_finger_down( const hud_env &, float, float, uint32_t )
{
    return touch_result{};
}

bool handle_finger_motion( const hud_env &, float, float, uint32_t )
{
    return false;
}

touch_result handle_finger_up( const hud_env &, float, float, uint32_t )
{
    return touch_result{};
}

std::optional<input_event> poll_hold( const hud_env &, uint32_t, bool &needs_redraw )
{
    needs_redraw = false;
    return std::nullopt;
}

bool is_hud_touch_active()
{
    return false;
}

bool is_drawer_open()
{
    return false;
}

bool is_classic_sidebar_hidden()
{
    return false;
}

std::optional<input_event> handle_map_tap( const hud_env &, const std::optional<tripoint_bub_ms> &,
        uint32_t )
{
    return std::nullopt;
}

#if defined(TILES)
void draw( const SDL_Renderer_Ptr &, const hud_env &, const draw_text_fn &,
           const draw_text_left_fn &, const draw_minimap_fn & ) {}
#endif

} // namespace touch_hud

#endif
