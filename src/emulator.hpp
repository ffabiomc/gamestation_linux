#pragma once

#include "session_options.hpp"

#include <SDL.h>

#include <array>
#include <functional>
#include <memory>
#include <string>

using GamepadState = std::array<bool, 13>;
using GamepadReader = std::function<GamepadState(unsigned)>;

class Emulator {
public:
    Emulator();
    ~Emulator();
    bool running() const;
    void start(const std::string& rom, const std::string& title, GamepadReader input, int ready_fd, SessionOptions options);
    void handle_event(const SDL_Event& event);
    void tick();

private:
    struct Session;
    std::unique_ptr<Session> session;
};
