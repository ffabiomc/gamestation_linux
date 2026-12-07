#pragma once

#include <gtk/gtk.h>
#include <memory>
#include <string>

class Playback {
public:
    explicit Playback(GtkWindow* window);
    ~Playback();
    void start(const std::string& rom, const std::string& title);

private:
    struct State;
    std::shared_ptr<State> state;
};
