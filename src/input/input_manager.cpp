#include "pkgi/input/input_manager.hpp"

#include "pkgi/core/logger.hpp"

#include <algorithm>
#include <cmath>

namespace pkgi {

namespace {

// Matches OpenOrbis PS4 SDL2 joystick button layout verified in samples/SDL2/SDL2/Game.h
enum Ps4PadButton : uint8_t {
    PS4_BTN_CROSS    = 0,
    PS4_BTN_CIRCLE   = 1,
    PS4_BTN_SQUARE   = 2,
    PS4_BTN_TRIANGLE = 3,
    PS4_BTN_L1       = 4,
    PS4_BTN_R1       = 5,
    PS4_BTN_OPTIONS  = 9,
    PS4_BTN_L3       = 11,
    PS4_BTN_R3       = 12,
    PS4_BTN_UP       = 13,
    PS4_BTN_DOWN     = 14,
    PS4_BTN_LEFT     = 15,
    PS4_BTN_RIGHT    = 16,
    PS4_BTN_TOUCHPAD = 17,
    PS4_BTN_L2       = 18,
    PS4_BTN_R2       = 19
};

constexpr uint32_t kInitialRepeatDelayMs = 420;
constexpr uint32_t kRepeatIntervalMs     = 150;

} // namespace

InputManager::InputManager() = default;

InputManager::~InputManager() {
    shutdown();
}

bool InputManager::init() {
    reset_held_state();
    if (SDL_NumJoysticks() > 0) {
#if !defined(__PS4__)
        if (SDL_IsGameController(0)) {
            game_controller_ = SDL_GameControllerOpen(0);
            if (game_controller_) {
                Logger::instance().info("Input", std::string("Opened GameController: ") +
                                                     (SDL_GameControllerName(game_controller_)
                                                          ? SDL_GameControllerName(game_controller_)
                                                          : "DualShock 4"));
                return true;
            }
        }
#endif
        joystick_ = SDL_JoystickOpen(0);
        if (joystick_) {
            Logger::instance().info("Input", std::string("Opened Joystick: ") +
                                                 (SDL_JoystickName(joystick_) ? SDL_JoystickName(joystick_) : "PS4 Pad"));
            return true;
        }
    }
    Logger::instance().info("Input", "No hardware gamepad attached; using keyboard DualShock 4 mapping");
    return true;
}

void InputManager::shutdown() {
    if (game_controller_) {
        SDL_GameControllerClose(game_controller_);
        game_controller_ = nullptr;
    }
    if (joystick_) {
        SDL_JoystickClose(joystick_);
        joystick_ = nullptr;
    }
    reset_held_state();
}

void InputManager::reset_held_state() {
    dpad_held_.fill(false);
    stick_held_.fill(false);
    key_held_.fill(false);
    was_held_.fill(false);
    repeat_next_tick_.fill(0);
    raw_stick_x_ = 0.0f;
    raw_stick_y_ = 0.0f;
    l2_held_ = false;
    r2_held_ = false;
}

bool InputManager::has_controller() const {
    return game_controller_ != nullptr || joystick_ != nullptr;
}

const char* InputManager::controller_name() const {
    if (game_controller_) {
        const char* n = SDL_GameControllerName(game_controller_);
        return n ? n : "DualShock 4";
    }
    if (joystick_) {
        const char* n = SDL_JoystickName(joystick_);
        return n ? n : "DualShock 4";
    }
    return "Keyboard (DS4 Map)";
}

void InputManager::apply_circular_deadzone(float raw_x, float raw_y,
                                           float low_deadzone, float high_deadzone,
                                           float& out_x, float& out_y) {
    float mag = std::sqrt(raw_x * raw_x + raw_y * raw_y);
    if (mag > low_deadzone) {
        float legal = std::max(0.001f, 1.0f - high_deadzone - low_deadzone);
        float norm_mag = std::min(1.0f, (mag - low_deadzone) / legal);
        float scale = norm_mag / mag;
        out_x = raw_x * scale;
        out_y = raw_y * scale;
    } else {
        out_x = 0.0f;
        out_y = 0.0f;
    }
}

NavAction InputManager::map_ps4_joystick_button(uint8_t b) const {
    switch (b) {
        case PS4_BTN_CROSS:    return NavAction::Confirm;
        case PS4_BTN_CIRCLE:   return NavAction::Back;
        case PS4_BTN_SQUARE:   return NavAction::Square;
        case PS4_BTN_TRIANGLE: return NavAction::Triangle;
        case PS4_BTN_L1:       return NavAction::L1;
        case PS4_BTN_R1:       return NavAction::R1;
        case PS4_BTN_L2:       return NavAction::L2;
        case PS4_BTN_R2:       return NavAction::R2;
        case PS4_BTN_OPTIONS:  return NavAction::Options;
        case PS4_BTN_UP:       return NavAction::Up;
        case PS4_BTN_DOWN:     return NavAction::Down;
        case PS4_BTN_LEFT:     return NavAction::Left;
        case PS4_BTN_RIGHT:    return NavAction::Right;
        default:               return NavAction::None;
    }
}

NavAction InputManager::map_gamecontroller_button(uint8_t b) const {
    switch (b) {
        case SDL_CONTROLLER_BUTTON_A:             return NavAction::Confirm;
        case SDL_CONTROLLER_BUTTON_B:             return NavAction::Back;
        case SDL_CONTROLLER_BUTTON_X:             return NavAction::Square;
        case SDL_CONTROLLER_BUTTON_Y:             return NavAction::Triangle;
        case SDL_CONTROLLER_BUTTON_LEFTSHOULDER:  return NavAction::L1;
        case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return NavAction::R1;
        case SDL_CONTROLLER_BUTTON_START:         return NavAction::Options;
        case SDL_CONTROLLER_BUTTON_DPAD_UP:       return NavAction::Up;
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN:     return NavAction::Down;
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT:     return NavAction::Left;
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:    return NavAction::Right;
        default:                                  return NavAction::None;
    }
}

NavAction InputManager::map_keyboard_key(SDL_Keycode sym) const {
    switch (sym) {
        case SDLK_UP:
        case SDLK_w:         return NavAction::Up;
        case SDLK_DOWN:
        case SDLK_s:         return NavAction::Down;
        case SDLK_LEFT:
        case SDLK_a:         return NavAction::Left;
        case SDLK_RIGHT:
        case SDLK_d:         return NavAction::Right;
        case SDLK_RETURN:
        case SDLK_SPACE:
        case SDLK_z:         return NavAction::Confirm;
        case SDLK_ESCAPE:
        case SDLK_BACKSPACE:
        case SDLK_x:         return NavAction::Back;
        case SDLK_f:
        case SDLK_c:         return NavAction::Square;
        case SDLK_SLASH:
        case SDLK_v:         return NavAction::Triangle;
        case SDLK_q:
        case SDLK_PAGEUP:    return NavAction::L1;
        case SDLK_e:
        case SDLK_PAGEDOWN:  return NavAction::R1;
        case SDLK_1:         return NavAction::L2;
        case SDLK_2:         return NavAction::R2;
        case SDLK_TAB:
        case SDLK_o:         return NavAction::Options;
        default:             return NavAction::None;
    }
}

void InputManager::handle_direction_repeat(uint32_t now_ticks, std::vector<NavAction>& out) {
    static constexpr NavAction kDirActions[4] = {
        NavAction::Up, NavAction::Down, NavAction::Left, NavAction::Right
    };
    for (int i = 0; i < 4; ++i) {
        bool held = dpad_held_[i] || stick_held_[i] || key_held_[i];
        if (held) {
            if (!was_held_[i]) {
                out.push_back(kDirActions[i]);
                repeat_next_tick_[i] = now_ticks + kInitialRepeatDelayMs;
            } else if (static_cast<int32_t>(now_ticks - repeat_next_tick_[i]) >= 0) {
                out.push_back(kDirActions[i]);
                repeat_next_tick_[i] = now_ticks + kRepeatIntervalMs;
            }
        }
        was_held_[i] = held;
    }
}

std::vector<NavAction> InputManager::poll(uint32_t now_ticks) {
    std::vector<NavAction> actions;
    SDL_Event ev;

    while (SDL_PollEvent(&ev)) {
        switch (ev.type) {
            case SDL_QUIT:
                actions.push_back(NavAction::Quit);
                break;

            case SDL_CONTROLLERDEVICEADDED:
            case SDL_JOYDEVICEADDED:
                if (!game_controller_ && !joystick_) {
                    init();
                }
                break;

            case SDL_CONTROLLERDEVICEREMOVED:
            case SDL_JOYDEVICEREMOVED:
                shutdown();
                break;

            case SDL_CONTROLLERBUTTONDOWN: {
                NavAction a = map_gamecontroller_button(ev.cbutton.button);
                if (a == NavAction::Up)         dpad_held_[DIR_UP] = true;
                else if (a == NavAction::Down)  dpad_held_[DIR_DOWN] = true;
                else if (a == NavAction::Left)  dpad_held_[DIR_LEFT] = true;
                else if (a == NavAction::Right) dpad_held_[DIR_RIGHT] = true;
                else if (a != NavAction::None)  actions.push_back(a);
                break;
            }
            case SDL_CONTROLLERBUTTONUP: {
                NavAction a = map_gamecontroller_button(ev.cbutton.button);
                if (a == NavAction::Up)         dpad_held_[DIR_UP] = false;
                else if (a == NavAction::Down)  dpad_held_[DIR_DOWN] = false;
                else if (a == NavAction::Left)  dpad_held_[DIR_LEFT] = false;
                else if (a == NavAction::Right) dpad_held_[DIR_RIGHT] = false;
                break;
            }
            case SDL_CONTROLLERAXISMOTION: {
                if (ev.caxis.axis == SDL_CONTROLLER_AXIS_LEFTX) {
                    raw_stick_x_ = static_cast<float>(ev.caxis.value) / 32767.0f;
                } else if (ev.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) {
                    raw_stick_y_ = static_cast<float>(ev.caxis.value) / 32767.0f;
                } else if (ev.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT) {
                    bool pressed = ev.caxis.value > 22000;
                    if (pressed && !l2_held_) actions.push_back(NavAction::L2);
                    l2_held_ = pressed;
                } else if (ev.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT) {
                    bool pressed = ev.caxis.value > 22000;
                    if (pressed && !r2_held_) actions.push_back(NavAction::R2);
                    r2_held_ = pressed;
                }
                break;
            }

            case SDL_JOYBUTTONDOWN: {
                if (game_controller_) break; // Already handled by GameController events
                NavAction a = map_ps4_joystick_button(ev.jbutton.button);
                if (a == NavAction::Up)         dpad_held_[DIR_UP] = true;
                else if (a == NavAction::Down)  dpad_held_[DIR_DOWN] = true;
                else if (a == NavAction::Left)  dpad_held_[DIR_LEFT] = true;
                else if (a == NavAction::Right) dpad_held_[DIR_RIGHT] = true;
                else if (a != NavAction::None)  actions.push_back(a);
                break;
            }
            case SDL_JOYBUTTONUP: {
                if (game_controller_) break;
                NavAction a = map_ps4_joystick_button(ev.jbutton.button);
                if (a == NavAction::Up)         dpad_held_[DIR_UP] = false;
                else if (a == NavAction::Down)  dpad_held_[DIR_DOWN] = false;
                else if (a == NavAction::Left)  dpad_held_[DIR_LEFT] = false;
                else if (a == NavAction::Right) dpad_held_[DIR_RIGHT] = false;
                break;
            }
            case SDL_JOYHATMOTION: {
                if (!game_controller_ && ev.jhat.hat == 0) {
                    dpad_held_[DIR_UP] = (ev.jhat.value & SDL_HAT_UP) != 0;
                    dpad_held_[DIR_DOWN] = (ev.jhat.value & SDL_HAT_DOWN) != 0;
                    dpad_held_[DIR_LEFT] = (ev.jhat.value & SDL_HAT_LEFT) != 0;
                    dpad_held_[DIR_RIGHT] = (ev.jhat.value & SDL_HAT_RIGHT) != 0;
                }
                break;
            }

            case SDL_JOYAXISMOTION: {
                if (game_controller_) break;
                if (ev.jaxis.axis == 0) {
                    raw_stick_x_ = static_cast<float>(ev.jaxis.value) / 32767.0f;
                } else if (ev.jaxis.axis == 1) {
                    raw_stick_y_ = static_cast<float>(ev.jaxis.value) / 32767.0f;
                }
                break;
            }

            case SDL_KEYDOWN: {
                if (ev.key.repeat) break;
                NavAction a = map_keyboard_key(ev.key.keysym.sym);
                if (a == NavAction::Up)         key_held_[DIR_UP] = true;
                else if (a == NavAction::Down)  key_held_[DIR_DOWN] = true;
                else if (a == NavAction::Left)  key_held_[DIR_LEFT] = true;
                else if (a == NavAction::Right) key_held_[DIR_RIGHT] = true;
                else if (a != NavAction::None)  actions.push_back(a);
                break;
            }
            case SDL_KEYUP: {
                NavAction a = map_keyboard_key(ev.key.keysym.sym);
                if (a == NavAction::Up)         key_held_[DIR_UP] = false;
                else if (a == NavAction::Down)  key_held_[DIR_DOWN] = false;
                else if (a == NavAction::Left)  key_held_[DIR_LEFT] = false;
                else if (a == NavAction::Right) key_held_[DIR_RIGHT] = false;
                break;
            }
            default:
                break;
        }
    }

    // Refresh held state from SDL's current device state as well as button
    // events. Some controller/USB stacks can drop a button-up event; trusting
    // only the event would leave navigation repeating forever.
    if (game_controller_) {
        SDL_GameControllerUpdate();
        dpad_held_[DIR_UP] = SDL_GameControllerGetButton(game_controller_, SDL_CONTROLLER_BUTTON_DPAD_UP) != 0;
        dpad_held_[DIR_DOWN] = SDL_GameControllerGetButton(game_controller_, SDL_CONTROLLER_BUTTON_DPAD_DOWN) != 0;
        dpad_held_[DIR_LEFT] = SDL_GameControllerGetButton(game_controller_, SDL_CONTROLLER_BUTTON_DPAD_LEFT) != 0;
        dpad_held_[DIR_RIGHT] = SDL_GameControllerGetButton(game_controller_, SDL_CONTROLLER_BUTTON_DPAD_RIGHT) != 0;
        raw_stick_x_ = static_cast<float>(SDL_GameControllerGetAxis(game_controller_, SDL_CONTROLLER_AXIS_LEFTX)) / 32767.0f;
        raw_stick_y_ = static_cast<float>(SDL_GameControllerGetAxis(game_controller_, SDL_CONTROLLER_AXIS_LEFTY)) / 32767.0f;
    } else if (joystick_) {
        SDL_JoystickUpdate();
        // Authoritative per-frame refresh: never OR with the previous frame's
        // state. Latching stale state made navigation keep repeating forever
        // after the D-pad was released (stuck-moving bug) whenever a
        // button-up event was dropped or the pad exposed no hat.
        bool hat_up = false, hat_down = false, hat_left = false, hat_right = false;
        if (SDL_JoystickNumHats(joystick_) > 0) {
            const Uint8 hat = SDL_JoystickGetHat(joystick_, 0);
            hat_up = (hat & SDL_HAT_UP) != 0;
            hat_down = (hat & SDL_HAT_DOWN) != 0;
            hat_left = (hat & SDL_HAT_LEFT) != 0;
            hat_right = (hat & SDL_HAT_RIGHT) != 0;
        }
        // Some PS4 SDL joystick mappings expose the D-pad as buttons even
        // when a hat is also present; combine both representations.
        bool btn_up = false, btn_down = false, btn_left = false, btn_right = false;
        if (SDL_JoystickNumButtons(joystick_) > PS4_BTN_RIGHT) {
            btn_up = SDL_JoystickGetButton(joystick_, PS4_BTN_UP) != 0;
            btn_down = SDL_JoystickGetButton(joystick_, PS4_BTN_DOWN) != 0;
            btn_left = SDL_JoystickGetButton(joystick_, PS4_BTN_LEFT) != 0;
            btn_right = SDL_JoystickGetButton(joystick_, PS4_BTN_RIGHT) != 0;
        }
        dpad_held_[DIR_UP] = hat_up || btn_up;
        dpad_held_[DIR_DOWN] = hat_down || btn_down;
        dpad_held_[DIR_LEFT] = hat_left || btn_left;
        dpad_held_[DIR_RIGHT] = hat_right || btn_right;
        if (SDL_JoystickNumAxes(joystick_) > 1) {
            raw_stick_x_ = static_cast<float>(SDL_JoystickGetAxis(joystick_, 0)) / 32767.0f;
            raw_stick_y_ = static_cast<float>(SDL_JoystickGetAxis(joystick_, 1)) / 32767.0f;
        }
    }

    float sx = 0.0f, sy = 0.0f;
    apply_circular_deadzone(raw_stick_x_, raw_stick_y_, 0.30f, 0.05f, sx, sy);
    constexpr float kStickPressThreshold = 0.48f;
    constexpr float kStickReleaseThreshold = 0.28f;
    stick_held_[DIR_LEFT] = stick_held_[DIR_LEFT] ? sx < -kStickReleaseThreshold : sx < -kStickPressThreshold;
    stick_held_[DIR_RIGHT] = stick_held_[DIR_RIGHT] ? sx > kStickReleaseThreshold : sx > kStickPressThreshold;
    stick_held_[DIR_UP] = stick_held_[DIR_UP] ? sy < -kStickReleaseThreshold : sy < -kStickPressThreshold;
    stick_held_[DIR_DOWN] = stick_held_[DIR_DOWN] ? sy > kStickReleaseThreshold : sy > kStickPressThreshold;

    handle_direction_repeat(now_ticks, actions);
    return actions;
}

} // namespace pkgi
