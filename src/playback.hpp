#pragma once

#include "session_options.hpp"

#include <gtk/gtk.h>
#include <memory>
#include <string>

class Playback {
public:
    explicit Playback(GtkWindow* window);
    ~Playback();
    void start(const std::string& rom, const std::string& title, SessionOptions options);

private:
    struct State;
    std::shared_ptr<State> state;
};
