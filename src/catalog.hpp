#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <string>

using LaunchGame = std::function<void(const std::string&, const std::string&)>;

GtkWidget* create_catalog_page(LaunchGame launch);
