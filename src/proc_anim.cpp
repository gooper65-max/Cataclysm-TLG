#include "proc_anim.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <unordered_map>

#include "game.h"
#include "options.h"
#include "output.h"
#include "ui_manager.h"

#if defined(TILES)
#include "sdl_wrappers.h"
#endif

extern bool test_mode;

namespace proc_anim
{

namespace
{

using clock_t = std::chrono::steady_clock;
using time_pt = clock_t::time_point;

constexpr float PI_F = 3.14159265358979323846f;

struct walk_tween {
    bool active = false;
    time_pt start;
    float duration_ms = 105.0f;
    float from_dx = 0.0f; // starting offset in tiles relative to new pos
    float from_dy = 0.0f;
    float tilt_sign = 1.0f;
};

struct lunge_tween {
    bool active = false;
    time_pt start;
    float duration_ms = 155.0f;
    float dir_x = 0.0f; // normalized direction toward target
    float dir_y = 0.0f;
};

struct hit_tween {
    bool active = false;
    time_pt start;
    float duration_ms = 185.0f;
    bool is_crit = false;
    flash_style style = flash_style::standard_hit;
};

struct recoil_tween {
    bool active = false;
    time_pt start;
    float duration_ms = 130.0f;
    float dir_x = 0.0f; // normalized kickback direction (away from target)
    float dir_y = 0.0f;
};

struct entity_state {
    bool has_last_pos = false;
    tripoint_abs_ms last_pos;
    int step_parity = 0;
    time_pt last_seen;
    walk_tween walk;
    lunge_tween lunge;
    hit_tween hit;
    recoil_tween recoil;
};

struct death_ghost_entry {
    tripoint_abs_ms pos_abs;
    std::string sprite_id;
    std::string subcategory;
    int facing_rot = 0;
    float tip_sign = 1.0f;
    time_pt start;
    float duration_ms = 280.0f;
};

struct popup_entry {
    tripoint_abs_ms pos_abs;
    std::string text;
    uint8_t r = 255;
    uint8_t g = 255;
    uint8_t b = 255;
    time_pt start;
    float duration_ms = 750.0f;
};

struct bubble_entry {
    const Creature *anchor = nullptr;
    tripoint_abs_ms pos_abs;
    std::string text;
    bubble_tone tone = bubble_tone::neutral;
    time_pt start;
    float duration_ms = 2800.0f;
};

struct camera_shake_state {
    bool active = false;
    time_pt start;
    float duration_ms = 220.0f;
    float intensity_tiles = 0.0f;
    float phase_x = 0.0f;
    float phase_y = 1.7f;
};

std::unordered_map<const Creature *, entity_state> &entities()
{
    static std::unordered_map<const Creature *, entity_state> map;
    return map;
}

std::vector<death_ghost_entry> &death_ghosts()
{
    static std::vector<death_ghost_entry> ghosts;
    return ghosts;
}

std::vector<popup_entry> &combat_popups()
{
    static std::vector<popup_entry> popups;
    return popups;
}

std::vector<bubble_entry> &combat_bubbles()
{
    static std::vector<bubble_entry> bubbles;
    return bubbles;
}

camera_shake_state &cam_shake()
{
    static camera_shake_state shake;
    return shake;
}

float elapsed_ms( const time_pt &start, const time_pt &now )
{
    return std::chrono::duration<float, std::milli>( now - start ).count();
}

float scaled_duration( const float base_ms )
{
    const float mult = std::clamp( speed_multiplier(), 0.25f, 4.0f );
    return std::max( 25.0f, base_ms / mult );
}

} // namespace

bool is_enabled()
{
    if( test_mode ) {
        return false;
    }
    return get_option<bool>( "PROCEDURAL_ANIMATIONS" );
}

bool is_screen_shake_enabled()
{
    if( !is_enabled() ) {
        return false;
    }
    return get_option<bool>( "CAMERA_SCREEN_SHAKE" );
}

bool are_combat_bubbles_enabled()
{
    if( test_mode ) {
        return false;
    }
    return get_option<bool>( "COMBAT_INTERACTION_BUBBLES" );
}

float speed_multiplier()
{
    const int pct = get_option<int>( "PROCEDURAL_ANIMATION_SPEED" );
    return std::clamp( static_cast<float>( pct ) / 100.0f, 0.5f, 2.0f );
}

void tick()
{
    const time_pt now = clock_t::now();

    auto &ents = entities();
    for( auto it = ents.begin(); it != ents.end(); ) {
        entity_state &st = it->second;
        if( st.walk.active && elapsed_ms( st.walk.start, now ) >= st.walk.duration_ms ) {
            st.walk.active = false;
        }
        if( st.lunge.active && elapsed_ms( st.lunge.start, now ) >= st.lunge.duration_ms ) {
            st.lunge.active = false;
        }
        if( st.hit.active && elapsed_ms( st.hit.start, now ) >= st.hit.duration_ms ) {
            st.hit.active = false;
        }
        if( st.recoil.active && elapsed_ms( st.recoil.start, now ) >= st.recoil.duration_ms ) {
            st.recoil.active = false;
        }
        // Evict stale offscreen entities after 5 seconds with no active tweens
        const bool any_active = st.walk.active || st.lunge.active || st.hit.active || st.recoil.active;
        if( !any_active && elapsed_ms( st.last_seen, now ) > 5000.0f ) {
            it = ents.erase( it );
        } else {
            ++it;
        }
    }

    auto &ghosts = death_ghosts();
    ghosts.erase(
        std::remove_if( ghosts.begin(), ghosts.end(), [&now]( const death_ghost_entry & g ) {
            return elapsed_ms( g.start, now ) >= g.duration_ms;
        } ),
        ghosts.end()
    );

    auto &popups = combat_popups();
    popups.erase(
        std::remove_if( popups.begin(), popups.end(), [&now]( const popup_entry & p ) {
            return elapsed_ms( p.start, now ) >= p.duration_ms;
        } ),
        popups.end()
    );

    auto &bubbles = combat_bubbles();
    bubbles.erase(
        std::remove_if( bubbles.begin(), bubbles.end(), [&now]( const bubble_entry & b ) {
            return elapsed_ms( b.start, now ) >= b.duration_ms;
        } ),
        bubbles.end()
    );

    camera_shake_state &sh = cam_shake();
    if( sh.active && elapsed_ms( sh.start, now ) >= sh.duration_ms ) {
        sh.active = false;
    }
}

bool has_fast_active()
{
    if( !is_enabled() ) {
        return false;
    }
    tick();
    if( cam_shake().active && is_screen_shake_enabled() ) {
        return true;
    }
    if( !death_ghosts().empty() || !combat_popups().empty() ) {
        return true;
    }
    for( const auto &kv : entities() ) {
        const entity_state &st = kv.second;
        if( st.walk.active || st.lunge.active || st.hit.active || st.recoil.active ) {
            return true;
        }
    }
    return false;
}

bool has_active()
{
    if( has_fast_active() ) {
        return true;
    }
    if( are_combat_bubbles_enabled() ) {
        tick();
        if( !combat_bubbles().empty() ) {
            return true;
        }
    }
    return false;
}

void observe_creature_pos( const Creature *c, const tripoint_abs_ms &pos_abs )
{
    if( c == nullptr || !is_enabled() ) {
        return;
    }
    const time_pt now = clock_t::now();
    entity_state &st = entities()[c];
    st.last_seen = now;

    if( !st.has_last_pos ) {
        st.last_pos = pos_abs;
        st.has_last_pos = true;
        return;
    }

    if( st.last_pos == pos_abs ) {
        return;
    }

    const point delta = ( pos_abs - st.last_pos ).xy().raw();
    const int dz = pos_abs.z() - st.last_pos.z();
    const int dist = std::max( std::abs( delta.x ), std::abs( delta.y ) );

    // Smoothly animate 1-2 tile steps on the same z-level; snap on teleports/stairs
    if( dz == 0 && dist >= 1 && dist <= 2 ) {
        // Carry over any remaining in-flight offset so rapid walking blends smoothly
        float carry_x = 0.0f;
        float carry_y = 0.0f;
        if( st.walk.active ) {
            const float t = std::clamp( elapsed_ms( st.walk.start, now ) / st.walk.duration_ms, 0.0f, 1.0f );
            const float rem = ( 1.0f - t ) * ( 1.0f - t );
            carry_x = st.walk.from_dx * rem;
            carry_y = st.walk.from_dy * rem;
        }

        st.step_parity = 1 - st.step_parity;
        st.walk.active = true;
        // Slight 18ms lead-in so even the very first rendered frame shows lift & lean
        st.walk.start = now - std::chrono::milliseconds( 18 );
        st.walk.duration_ms = scaled_duration( 220.0f );
        st.walk.from_dx = std::clamp( static_cast<float>( -delta.x ) + carry_x, -2.0f, 2.0f );
        st.walk.from_dy = std::clamp( static_cast<float>( -delta.y ) + carry_y, -2.0f, 2.0f );
        st.walk.tilt_sign = ( st.step_parity == 0 ) ? 1.0f : -1.0f;
    } else {
        st.walk.active = false;
    }

    st.last_pos = pos_abs;
}

void trigger_melee_lunge( const Creature *attacker, const tripoint_abs_ms &attacker_pos,
                          const tripoint_abs_ms &target_pos, const bool is_visible_combat )
{
    if( attacker == nullptr || !is_enabled() ) {
        return;
    }
    const time_pt now = clock_t::now();
    entity_state &st = entities()[attacker];
    st.last_seen = now;
    st.last_pos = attacker_pos;
    st.has_last_pos = true;

    const point d = ( target_pos - attacker_pos ).xy().raw();
    const float len = std::hypot( static_cast<float>( d.x ), static_cast<float>( d.y ) );
    const float nx = len > 0.001f ? static_cast<float>( d.x ) / len : 1.0f;
    const float ny = len > 0.001f ? static_cast<float>( d.y ) / len : 0.0f;

    st.lunge.active = true;
    st.lunge.start = now - std::chrono::milliseconds( 15 );
    st.lunge.duration_ms = scaled_duration( 220.0f );
    st.lunge.dir_x = nx;
    st.lunge.dir_y = ny;

    if( is_visible_combat ) {
        run_combat_beat();
    }
}

void trigger_hit_reaction( const Creature *target, const bool is_crit, const bool is_player_hit )
{
    trigger_tinted_hit_reaction( target,
                                 is_crit ? flash_style::crit_weakpoint : flash_style::standard_hit,
                                 is_player_hit );
}

void trigger_tinted_hit_reaction( const Creature *target, const flash_style style,
                                  const bool is_player_hit )
{
    if( target == nullptr || !is_enabled() ) {
        return;
    }
    const time_pt now = clock_t::now();
    entity_state &st = entities()[target];
    st.last_seen = now;

    const bool heavy = ( style == flash_style::crit_weakpoint ||
                         style == flash_style::posture_break ||
                         style == flash_style::scifi_emp );
    st.hit.active = true;
    st.hit.start = now;
    st.hit.duration_ms = scaled_duration( heavy ? 235.0f : 175.0f );
    st.hit.is_crit = heavy;
    st.hit.style = style;

    if( is_player_hit ) {
        trigger_camera_shake( heavy ? 0.25f : 0.14f, heavy ? 240 : 170 );
    } else if( heavy ) {
        trigger_camera_shake( style == flash_style::posture_break ? 0.17f : 0.12f, 175 );
    }
}

void trigger_combat_popup( const tripoint_abs_ms &pos_abs, const std::string &text,
                           const uint8_t r, const uint8_t g, const uint8_t b )
{
    if( text.empty() || !is_enabled() ) {
        return;
    }
    popup_entry p;
    p.pos_abs = pos_abs;
    p.text = text;
    p.r = r;
    p.g = g;
    p.b = b;
    p.start = clock_t::now();
    p.duration_ms = scaled_duration( 760.0f );

    auto &popups = combat_popups();
    if( popups.size() >= 24 ) {
        popups.erase( popups.begin() );
    }
    popups.push_back( std::move( p ) );
}

void trigger_combat_bubble( const Creature *anchor, const tripoint_abs_ms &pos_abs,
                            const std::string &text, const bubble_tone tone,
                            const int duration_ms )
{
    if( text.empty() || !are_combat_bubbles_enabled() ) {
        return;
    }

    // Strip Cataclysm <color_...> / </color> markup and collapse double spaces
    std::string clean;
    clean.reserve( text.size() );
    for( size_t i = 0; i < text.size(); ++i ) {
        if( text[i] == '<' ) {
            const size_t close = text.find( '>', i );
            if( close != std::string::npos ) {
                const std::string tag = text.substr( i, close - i + 1 );
                if( tag == "</color>" || tag.rfind( "<color_", 0 ) == 0 ) {
                    i = close;
                    continue;
                }
            }
        }
        if( text[i] == ' ' && !clean.empty() && clean.back() == ' ' ) {
            continue;
        }
        clean.push_back( text[i] );
    }
    if( clean.empty() ) {
        return;
    }

    auto &bubbles = combat_bubbles();

    // Limit to at most 2 concurrent bubbles per creature so stacks stay clean
    if( anchor != nullptr ) {
        int count_for_anchor = 0;
        for( const bubble_entry &b : bubbles ) {
            if( b.anchor == anchor ) {
                ++count_for_anchor;
            }
        }
        if( count_for_anchor >= 2 ) {
            for( auto it = bubbles.begin(); it != bubbles.end(); ++it ) {
                if( it->anchor == anchor ) {
                    bubbles.erase( it );
                    break;
                }
            }
        }
    }
    if( bubbles.size() >= 10 ) {
        bubbles.erase( bubbles.begin() );
    }

    bubble_entry b;
    b.anchor = anchor;
    b.pos_abs = pos_abs;
    b.text = std::move( clean );
    b.tone = tone;
    b.start = clock_t::now();
    b.duration_ms = static_cast<float>( std::clamp( duration_ms, 1200, 6000 ) );
    bubbles.push_back( std::move( b ) );
}

void trigger_ranged_recoil( const Creature *shooter, const tripoint_abs_ms &shooter_pos,
                            const tripoint_abs_ms &target_pos )
{
    if( shooter == nullptr || !is_enabled() ) {
        return;
    }
    const time_pt now = clock_t::now();
    entity_state &st = entities()[shooter];
    st.last_seen = now;
    st.last_pos = shooter_pos;
    st.has_last_pos = true;

    const point d = ( shooter_pos - target_pos ).xy().raw();
    const float len = std::hypot( static_cast<float>( d.x ), static_cast<float>( d.y ) );
    const float nx = len > 0.001f ? static_cast<float>( d.x ) / len : -1.0f;
    const float ny = len > 0.001f ? static_cast<float>( d.y ) / len : 0.0f;

    st.recoil.active = true;
    st.recoil.start = now;
    st.recoil.duration_ms = scaled_duration( 130.0f );
    st.recoil.dir_x = nx;
    st.recoil.dir_y = ny;
}

void trigger_death_ghost( const Creature *victim, const tripoint_abs_ms &pos_abs,
                          const std::string &sprite_id, const std::string &subcategory,
                          const int facing_rot )
{
    if( !is_enabled() || sprite_id.empty() ) {
        return;
    }
    if( victim != nullptr ) {
        clear_creature( victim );
    }
    death_ghost_entry g;
    g.pos_abs = pos_abs;
    g.sprite_id = sprite_id;
    g.subcategory = subcategory;
    g.facing_rot = facing_rot;
    g.tip_sign = ( facing_rot == -1 ) ? -1.0f : 1.0f;
    g.start = clock_t::now();
    g.duration_ms = scaled_duration( 280.0f );

    auto &ghosts = death_ghosts();
    if( ghosts.size() >= 32 ) {
        ghosts.erase( ghosts.begin() );
    }
    ghosts.push_back( std::move( g ) );
}

void trigger_camera_shake( const float intensity_tiles, const int duration_ms )
{
    if( !is_screen_shake_enabled() || intensity_tiles <= 0.0f ) {
        return;
    }
    camera_shake_state &sh = cam_shake();
    const float clamped = std::clamp( intensity_tiles, 0.04f, 0.55f );
    // Keep the stronger shake if one is already active
    if( !sh.active || clamped >= sh.intensity_tiles * 0.7f ) {
        sh.active = true;
        sh.start = clock_t::now();
        sh.duration_ms = scaled_duration( static_cast<float>( duration_ms ) );
        sh.intensity_tiles = clamped;
        sh.phase_x += 1.13f;
        sh.phase_y += 2.07f;
    }
}

void clear_creature( const Creature *c )
{
    if( c == nullptr ) {
        return;
    }
    entities().erase( c );
    // Detach anchor from any live bubbles so they stay at last known position safely
    for( bubble_entry &b : combat_bubbles() ) {
        if( b.anchor == c ) {
            b.anchor = nullptr;
        }
    }
}

void clear_all()
{
    entities().clear();
    death_ghosts().clear();
    combat_popups().clear();
    combat_bubbles().clear();
    cam_shake().active = false;
}

sprite_transform get_creature_transform( const Creature *c )
{
    sprite_transform out;
    if( c == nullptr || !is_enabled() ) {
        return out;
    }
    auto &ents = entities();
    auto it = ents.find( c );
    if( it == ents.end() ) {
        return out;
    }

    const time_pt now = clock_t::now();
    const entity_state &st = it->second;

    // 1. Walk glide + juicy step-hop + squash-and-stretch + waddle tilt
    if( st.walk.active ) {
        const float t = std::clamp( elapsed_ms( st.walk.start, now ) / st.walk.duration_ms, 0.0f, 1.0f );
        const float rem = ( 1.0f - t ) * ( 1.0f - t ); // quadratic ease-out
        const float arc = std::sin( PI_F * t );
        const float squash = std::sin( 2.0f * PI_F * t );

        out.offset_x += st.walk.from_dx * rem;
        out.offset_y += st.walk.from_dy * rem - 0.22f * arc;
        out.scale_x *= ( 1.0f - 0.12f * arc + 0.08f * squash );
        out.scale_y *= ( 1.0f + 0.14f * arc - 0.08f * squash );
        out.angle_deg += static_cast<double>( 8.5f * st.walk.tilt_sign * arc );
    }

    // 2. Melee lunge: fast punch-out to ~48% tile, snappy ease-out return
    if( st.lunge.active ) {
        const float t = std::clamp( elapsed_ms( st.lunge.start, now ) / st.lunge.duration_ms, 0.0f, 1.0f );
        float curve = 0.0f;
        if( t < 0.28f ) {
            const float u = t / 0.28f;
            curve = std::sin( u * PI_F * 0.5f );
        } else {
            const float u = ( t - 0.28f ) / 0.72f;
            curve = ( 1.0f - u ) * ( 1.0f - u );
        }
        out.offset_x += st.lunge.dir_x * 0.48f * curve;
        out.offset_y += st.lunge.dir_y * 0.48f * curve - 0.08f * curve;
        out.scale_x *= ( 1.0f + 0.16f * curve );
        out.scale_y *= ( 1.0f - 0.10f * curve );
        const float lean = st.lunge.dir_x >= 0.0f ? 1.0f : -1.0f;
        out.angle_deg += static_cast<double>( 14.0f * lean * curve );
    }

    // 3. Ranged recoil: quick kickback + brief squash
    if( st.recoil.active ) {
        const float t = std::clamp( elapsed_ms( st.recoil.start, now ) / st.recoil.duration_ms, 0.0f, 1.0f );
        const float curve = ( t < 0.2f ) ? ( t / 0.2f ) : ( ( 1.0f - t ) / 0.8f ) * ( ( 1.0f - t ) / 0.8f );
        out.offset_x += st.recoil.dir_x * 0.22f * curve;
        out.offset_y += st.recoil.dir_y * 0.22f * curve;
        out.scale_x *= ( 1.0f + 0.12f * curve );
        out.scale_y *= ( 1.0f - 0.12f * curve );
        const float kick_lean = st.recoil.dir_x >= 0.0f ? 1.0f : -1.0f;
        out.angle_deg += static_cast<double>( 9.0f * kick_lean * curve );
    }

    // 4. Hit reaction: damped micro-shake + squash + red/white flash
    if( st.hit.active ) {
        const float t = std::clamp( elapsed_ms( st.hit.start, now ) / st.hit.duration_ms, 0.0f, 1.0f );
        const float decay = 1.0f - t;
        const float amp = st.hit.is_crit ? 0.18f : 0.12f;
        out.offset_x += amp * decay * std::sin( t * 30.0f );
        out.offset_y += ( amp * 0.5f ) * decay * std::cos( t * 24.0f );
        out.scale_x *= ( 1.0f + 0.18f * decay * decay );
        out.scale_y *= ( 1.0f - 0.16f * decay * decay );

        out.flash_strength = decay * decay;
        switch( st.hit.style ) {
            case flash_style::posture_break:
                // Bright gold flash for posture break / stagger
                out.flash_r = 255;
                out.flash_g = 215;
                out.flash_b = 65;
                break;
            case flash_style::guard_block:
                // Crisp cyan flash for guard / parry / shield deflect
                out.flash_r = 85;
                out.flash_g = 225;
                out.flash_b = 255;
                break;
            case flash_style::scifi_emp:
                // Electric blue flash for EMP / sci-fi shock
                out.flash_r = 90;
                out.flash_g = 165;
                out.flash_b = 255;
                break;
            case flash_style::alien_phase:
                // Violet phase flash for alien weapons
                out.flash_r = 210;
                out.flash_g = 100;
                out.flash_b = 255;
                break;
            case flash_style::crit_weakpoint:
                // Bright crimson-white flash for weakpoint crits
                out.flash_r = 255;
                out.flash_g = 75;
                out.flash_b = 75;
                break;
            case flash_style::standard_hit:
            default:
                // Crisp crimson hit flash
                out.flash_r = 255;
                out.flash_g = 90;
                out.flash_b = 90;
                break;
        }
    }

    return out;
}

std::vector<death_ghost_draw> get_active_death_ghosts()
{
    std::vector<death_ghost_draw> out;
    if( !is_enabled() ) {
        return out;
    }
    const time_pt now = clock_t::now();
    for( const death_ghost_entry &g : death_ghosts() ) {
        const float t = std::clamp( elapsed_ms( g.start, now ) / g.duration_ms, 0.0f, 1.0f );
        if( t >= 1.0f ) {
            continue;
        }
        const float ease = 1.0f - ( 1.0f - t ) * ( 1.0f - t );
        death_ghost_draw d;
        d.pos_abs = g.pos_abs;
        d.sprite_id = g.sprite_id;
        d.subcategory = g.subcategory;
        d.facing_rot = g.facing_rot;
        d.transform.angle_deg = static_cast<double>( 90.0f * g.tip_sign * ease );
        d.transform.offset_y = 0.15f * ease;
        d.transform.alpha = std::max( 0.0f, 1.0f - t * t );
        d.transform.flash_strength = std::max( 0.0f, ( 1.0f - t * 2.5f ) );
        d.transform.flash_r = 255;
        d.transform.flash_g = 70;
        d.transform.flash_b = 70;
        out.push_back( std::move( d ) );
    }
    return out;
}

std::vector<floating_popup> get_active_popups()
{
    std::vector<floating_popup> out;
    if( !is_enabled() ) {
        return out;
    }
    const time_pt now = clock_t::now();
    for( const popup_entry &p : combat_popups() ) {
        const float t = std::clamp( elapsed_ms( p.start, now ) / p.duration_ms, 0.0f, 1.0f );
        if( t >= 1.0f ) {
            continue;
        }
        floating_popup fp;
        fp.pos_abs = p.pos_abs;
        fp.text = p.text;
        fp.r = p.r;
        fp.g = p.g;
        fp.b = p.b;
        const float ease = 1.0f - ( 1.0f - t ) * ( 1.0f - t );
        fp.offset_y = -0.35f - 0.85f * ease;
        fp.alpha = t < 0.65f ? 1.0f : std::max( 0.0f, 1.0f - ( t - 0.65f ) / 0.35f );
        out.push_back( std::move( fp ) );
    }
    return out;
}

std::vector<interaction_bubble> get_active_bubbles()
{
    std::vector<interaction_bubble> out;
    if( !are_combat_bubbles_enabled() ) {
        return out;
    }
    const time_pt now = clock_t::now();
    const auto &ents = entities();
    for( const bubble_entry &b : combat_bubbles() ) {
        const float t = std::clamp( elapsed_ms( b.start, now ) / b.duration_ms, 0.0f, 1.0f );
        if( t >= 1.0f ) {
            continue;
        }
        interaction_bubble ib;
        ib.pos_abs = b.pos_abs;
        if( b.anchor != nullptr ) {
            auto it = ents.find( b.anchor );
            if( it != ents.end() && it->second.has_last_pos ) {
                ib.pos_abs = it->second.last_pos;
            }
        }
        ib.text = b.text;
        ib.tone = b.tone;
        // Snappy pop-in (first 8%), steady read, smooth fade-out (last 28%)
        if( t < 0.08f ) {
            ib.alpha = t / 0.08f;
            ib.rise_px = ( 1.0f - ib.alpha ) * 8.0f;
        } else if( t > 0.72f ) {
            const float u = ( t - 0.72f ) / 0.28f;
            ib.alpha = std::max( 0.0f, 1.0f - u );
            ib.rise_px = -u * 10.0f;
        } else {
            ib.alpha = 1.0f;
            ib.rise_px = 0.0f;
        }
        out.push_back( std::move( ib ) );
    }
    return out;
}

point get_camera_shake_px( const int tile_width )
{
    if( !is_screen_shake_enabled() || tile_width <= 0 ) {
        return point::zero;
    }
    camera_shake_state &sh = cam_shake();
    if( !sh.active ) {
        return point::zero;
    }
    const time_pt now = clock_t::now();
    const float t = std::clamp( elapsed_ms( sh.start, now ) / sh.duration_ms, 0.0f, 1.0f );
    if( t >= 1.0f ) {
        sh.active = false;
        return point::zero;
    }
    const float decay = ( 1.0f - t ) * ( 1.0f - t );
    const float px = sh.intensity_tiles * static_cast<float>( tile_width ) * decay;
    const int sx = static_cast<int>( std::lround( px * std::sin( t * 42.0f + sh.phase_x ) ) );
    const int sy = static_cast<int>( std::lround( px * 0.85f * std::cos( t * 37.0f + sh.phase_y ) ) );
    return point( sx, sy );
}

point get_camera_glide_px( const Creature *player, const int tile_width, const int tile_height )
{
    if( player == nullptr || !is_enabled() || tile_width <= 0 || tile_height <= 0 ) {
        return point::zero;
    }
    auto &ents = entities();
    auto it = ents.find( player );
    if( it == ents.end() || !it->second.walk.active ) {
        return point::zero;
    }
    const entity_state &st = it->second;
    const float t = std::clamp( elapsed_ms( st.walk.start, clock_t::now() ) / st.walk.duration_ms,
                                0.0f, 1.0f );
    if( t >= 1.0f ) {
        return point::zero;
    }
    const float rem = ( 1.0f - t ) * ( 1.0f - t );
    const int gx = static_cast<int>( std::lround( -st.walk.from_dx * rem * tile_width ) );
    const int gy = static_cast<int>( std::lround( -st.walk.from_dy * rem * tile_height ) );
    return point( gx, gy );
}

void run_combat_beat()
{
#if defined(TILES)
    if( !is_enabled() ) {
        return;
    }
    const float beat_ms = scaled_duration( 40.0f );
    const time_pt start = clock_t::now();
    while( elapsed_ms( start, clock_t::now() ) < beat_ms ) {
        SDL_PumpEvents();
        // Never block queued player input (finger tap or keypress cuts the beat immediately)
        if( SDL_HasEvent( CATA_FINGERDOWN ) || SDL_HasEvent( CATA_KEYDOWN ) ) {
            break;
        }
        if( g ) {
            g->invalidate_main_ui_adaptor();
        }
        ui_manager::redraw_invalidated();
        refresh_display();
        SDL_Delay( 8 );
    }
#endif
}

} // namespace proc_anim
