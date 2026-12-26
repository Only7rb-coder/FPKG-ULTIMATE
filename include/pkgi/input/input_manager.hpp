#pragma once

#include <SDL.h>
#include <array>
#include <cstdint>
#include <vector>

namespace pkgi {

enum class NavAction : uint8_t {
    None = 0,
    Up,
    Down,
    Left,
    Right,
    Confirm,   // Cross (X)
    Back,      // Circle (O)
    Square,    // Favorite / Toggle / Pause
    Triangle,  // Search / Sync All / Retry
    L1,        // Previous Category / Tab
    R1,        // Next Category / Tab
    L2,        // Cycle Sort
    R2,        // Toggle Grid/List
    Options,   // Context / Quick Menu
    Quit
};

class InputManager {
public:
    InputManager();
    ~InputManager();

    bool init();
    void shutdown();

    // Polls SDL events and updates analog stick deadzone & repeat timers.
    // Returns ordered list of discrete navigation actions triggered this frame.
    std::vector<NavAction> poll(uint32_t now_ticks);

    // Pure math helper (unit-testable): applies Ryan Juckett circular deadzone to [-1, 1] stick axes.
    static void apply_circular_deadzone(float raw_x, float raw_y,
                                        float low_deadzone, float high_deadzone,
                                        float& out_x, float& out_y);

    bool has_controller() const;
    const char* controller_name() const;

private:
    enum DirBit : uint8_t {
        DIR_UP = 0,
        DIR_DOWN = 1,
        DIR_LEFT = 2,
        DIR_RIGHT = 3
    };

    void handle_direction_repeat(uint32_t now_ticks, std::vector<NavAction>& out);
    void reset_held_state();
    NavAction map_ps4_joystick_button(uint8_t button) const;
    NavAction map_gamecontroller_button(uint8_t button) const;
    NavAction map_keyboard_key(SDL_Keycode sym) const;

    SDL_Joystick* joystick_ = nullptr;
    SDL_GameController* game_controller_ = nullptr;

    // Held directional state from D-pad, keyboard, and analog stick
    std::array<bool, 4> dpad_held_{false, false, false, false};
    std::array<bool, 4> stick_held_{false, false, false, false};
    std::array<bool, 4> key_held_{false, false, false, false};
    std::array<uint32_t, 4> repeat_next_tick_{0, 0, 0, 0};
    std::array<bool, 4> was_held_{false, false, false, false};

    float raw_stick_x_ = 0.0f;
    float raw_stick_y_ = 0.0f;
    bool l2_held_ = false;
    bool r2_held_ = false;
};

} // namespace pkgi
