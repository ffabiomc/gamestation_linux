#pragma once

#include "session_options.hpp"

#include <gtk/gtk.h>

#include <functional>
#include <string>

using LaunchGame = std::function<void(const std::string&, const std::string&, SessionOptions)>;

GtkWidget* create_catalog_page(LaunchGame launch);
