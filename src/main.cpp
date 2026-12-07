#include "catalog.hpp"
#include "emulator.hpp"
#include "playback.hpp"

#include <cstdio>
#include <unistd.h>

#include <gtk/gtk.h>
#include <curl/curl.h>
#include <SDL.h>

#include <array>
#include <memory>
#include <string>
#include <vector>

namespace {
constexpr const char* title = "GameStation";
constexpr auto keyboard = "teclado";
constexpr auto disabled = "desativado";
constexpr std::array<const char*, 13> labels{
    "↑", "↓", "←", "→", "B", "A", "Y", "X", "L", "R", "Start", "Select", "Menu"
};
constexpr std::array<guint, labels.size()> defaults{
    GDK_KEY_Up, GDK_KEY_Down, GDK_KEY_Left, GDK_KEY_Right,
    GDK_KEY_z, GDK_KEY_x, GDK_KEY_a, GDK_KEY_s,
    GDK_KEY_q, GDK_KEY_w, GDK_KEY_Return, GDK_KEY_Shift_R, GDK_KEY_Escape
};
constexpr std::array<SDL_GameControllerButton, labels.size()> buttons{
    SDL_CONTROLLER_BUTTON_DPAD_UP, SDL_CONTROLLER_BUTTON_DPAD_DOWN,
    SDL_CONTROLLER_BUTTON_DPAD_LEFT, SDL_CONTROLLER_BUTTON_DPAD_RIGHT,
    SDL_CONTROLLER_BUTTON_A, SDL_CONTROLLER_BUTTON_B,
    SDL_CONTROLLER_BUTTON_X, SDL_CONTROLLER_BUTTON_Y,
    SDL_CONTROLLER_BUTTON_LEFTSHOULDER, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER,
    SDL_CONTROLLER_BUTTON_START, SDL_CONTROLLER_BUTTON_BACK, SDL_CONTROLLER_BUTTON_GUIDE
};
using Buttons = GamepadState;
using Pad = std::unique_ptr<SDL_GameController, decltype(&SDL_GameControllerClose)>;

struct Device {
    std::string id;
    std::string name;
    Pad pad;
};

struct Controls {
    std::string config = std::string(g_get_user_config_dir()) + "/gamestation";
    std::array<std::string, 2> assigned{keyboard, disabled};
    std::array<guint, labels.size()> keys = defaults;
    Buttons pressed{};
    int editing = -1;
    bool syncing = false;
    bool sdl = false;
    GtkLabel* status{};
    std::array<GtkComboBoxText*, 2> selectors{};
    std::array<GtkButton*, labels.size()> mappings{};
    std::array<std::array<GtkWidget*, labels.size()>, 2> indicators{};
    std::vector<Device> devices;
    guint timer = 0;

    ~Controls() {
        if (timer) g_source_remove(timer);
        devices.clear();
        if (sdl) SDL_Quit();
    }

    void load() {
        auto* file = g_key_file_new();
        if (g_key_file_load_from_file(file, (config + "/controls.ini").c_str(), G_KEY_FILE_NONE, nullptr)) {
            for (unsigned i = 0; i < assigned.size(); ++i) {
                auto* value = g_key_file_get_string(file, "Jogadores", std::to_string(i + 1).c_str(), nullptr);
                if (value) assigned[i] = value;
                g_free(value);
            }
            for (unsigned i = 0; i < keys.size(); ++i) {
                auto value = g_key_file_get_uint64(file, "Teclado", std::to_string(i).c_str(), nullptr);
                if (value && value <= G_MAXUINT) keys[i] = static_cast<guint>(value);
            }
        }
        g_key_file_unref(file);
    }

    void save() {
        auto* file = g_key_file_new();
        for (unsigned i = 0; i < assigned.size(); ++i)
            g_key_file_set_string(file, "Jogadores", std::to_string(i + 1).c_str(), assigned[i].c_str());
        for (unsigned i = 0; i < keys.size(); ++i)
            g_key_file_set_uint64(file, "Teclado", std::to_string(i).c_str(), keys[i]);
        if (g_mkdir_with_parents(config.c_str(), 0700) != 0 ||
            !g_key_file_save_to_file(file, (config + "/controls.ini").c_str(), nullptr))
            gtk_label_set_text(status, "Não foi possível salvar as configurações.");
        g_key_file_unref(file);
    }

    void refresh_keys() {
        for (unsigned i = 0; i < keys.size(); ++i) {
            const char* key = gdk_keyval_name(keys[i]);
            gtk_button_set_label(mappings[i], static_cast<int>(i) == editing ? "Pressione uma tecla…" : (key ? key : "—"));
        }
    }

    void refresh_selectors() {
        syncing = true;
        for (unsigned i = 0; i < selectors.size(); ++i) {
            auto* selector = selectors[i];
            gtk_combo_box_text_remove_all(selector);
            gtk_combo_box_text_append(selector, disabled, "Desativado");
            gtk_combo_box_text_append(selector, keyboard, "Teclado");
            for (const auto& device : devices)
                gtk_combo_box_text_append(selector, device.id.c_str(), device.name.c_str());
            if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(selector), assigned[i].c_str())) {
                gtk_combo_box_text_append(selector, assigned[i].c_str(), "Joystick desconectado");
                gtk_combo_box_set_active_id(GTK_COMBO_BOX(selector), assigned[i].c_str());
            }
        }
        syncing = false;
    }

    void discover() {
        devices.clear();
        for (int i = 0; i < SDL_NumJoysticks(); ++i) {
            Pad pad(SDL_GameControllerOpen(i), SDL_GameControllerClose);
            if (!pad) continue;
            auto* joystick = SDL_GameControllerGetJoystick(pad.get());
            char guid[33]{};
            SDL_JoystickGetGUIDString(SDL_JoystickGetGUID(joystick), guid, sizeof guid);
            const char* serial = SDL_GameControllerGetSerial(pad.get());
            std::string prefix = std::string(guid) + "/" + (serial ? serial : "");
            unsigned slot = 1;
            for (const auto& device : devices)
                if (device.id.rfind(prefix + "/", 0) == 0) ++slot;
            const char* name = SDL_GameControllerName(pad.get());
            devices.push_back({prefix + "/" + std::to_string(slot),
                               std::string(name ? name : "Joystick USB") + " (" + std::to_string(slot) + ")",
                               std::move(pad)});
        }
        if (selectors[0]) refresh_selectors();
    }

    Buttons read(unsigned player, bool gameplay) const {
        Buttons active{};
        if (assigned[player] == keyboard) {
            if (!gameplay) return pressed;
            if (!SDL_GetKeyboardFocus()) return active;
            auto* down = SDL_GetKeyboardState(nullptr);
            for (unsigned i = 0; i < keys.size(); ++i) {
                const char* name = gdk_keyval_name(keys[i]);
                auto key = name ? SDL_GetKeyFromName(name) : SDLK_UNKNOWN;
                switch (keys[i]) {
                case GDK_KEY_Shift_R: key = SDLK_RSHIFT; break;
                case GDK_KEY_Shift_L: key = SDLK_LSHIFT; break;
                case GDK_KEY_Return: key = SDLK_RETURN; break;
                case GDK_KEY_space: key = SDLK_SPACE; break;
                default: break;
                }
                auto code = SDL_GetScancodeFromKey(key);
                if (code != SDL_SCANCODE_UNKNOWN) active[i] = down[code];
            }
        }
        for (const auto& device : devices) {
            if (assigned[player] != device.id) continue;
            for (unsigned i = 0; i < buttons.size(); ++i)
                active[i] = SDL_GameControllerGetButton(device.pad.get(), buttons[i]);
            const auto x = SDL_GameControllerGetAxis(device.pad.get(), SDL_CONTROLLER_AXIS_LEFTX);
            const auto y = SDL_GameControllerGetAxis(device.pad.get(), SDL_CONTROLLER_AXIS_LEFTY);
            active[0] |= y < -16000;
            active[1] |= y > 16000;
            active[2] |= x < -16000;
            active[3] |= x > 16000;
            break;
        }
        return active;
    }

    void update() {
        if (sdl) {
            SDL_Event event{};
            bool topology_changed = false;
            while (SDL_PollEvent(&event)) {
                if (event.type == SDL_CONTROLLERDEVICEADDED || event.type == SDL_CONTROLLERDEVICEREMOVED)
                    topology_changed = true;
            }
            if (topology_changed && sdl) discover();
        }
        for (unsigned player = 0; player < assigned.size(); ++player) {
            auto active = read(player, false);
            for (unsigned i = 0; i < active.size(); ++i) {
                if (active[i]) gtk_widget_add_css_class(indicators[player][i], "pressed");
                else gtk_widget_remove_css_class(indicators[player][i], "pressed");
            }
        }
    }

};

void activate(GtkApplication* app, gpointer) {
    if (auto* existing = gtk_application_get_active_window(app)) {
        gtk_window_present(existing);
        return;
    }

    auto* state = new Controls;
    state->load();
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    state->sdl = SDL_Init(SDL_INIT_GAMECONTROLLER) == 0;
    auto* window = gtk_application_window_new(app);
    g_object_set_data_full(G_OBJECT(window), "controls", state, [](gpointer data) {
        delete static_cast<Controls*>(data);
    });
    gtk_window_set_title(GTK_WINDOW(window), title);
    gtk_window_set_default_size(GTK_WINDOW(window), 1100, 720);
    gtk_widget_add_css_class(window, "gamestation");

    auto* css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css, R"CSS(
        window.gamestation, .gamestation viewport, .gamestation scrolledwindow {
            background-color: #08090b;
            color: #f5f7fa;
        }
        .gamestation headerbar {
            background: #08090b;
            color: #f5f7fa;
            box-shadow: none;
            border-bottom: 1px solid #20242a;
            padding: 9px 16px;
        }
        .gamestation .brand { font-size: 24px; font-weight: 800; }
        .gamestation .catalog-page { padding: 18px 24px 24px; }
        .gamestation .game-title { font-weight: 800; font-size: 27px; }
        .gamestation .section-title { font-weight: 700; font-size: 20px; }
        .gamestation .muted { color: #abb3bf; }
        .gamestation .offline { color: #58d4ef; font-weight: 700; }
        .gamestation button, .gamestation entry {
            background: #15181d;
            color: #f5f7fa;
            border: 1px solid #323943;
            box-shadow: none;
            border-radius: 8px;
        }
        .gamestation button:hover, .gamestation button:checked { background: #202831; }
        .gamestation button:focus-visible, .gamestation entry:focus-within {
            outline: 2px solid #58d4ef;
            outline-offset: -2px;
        }
        .gamestation button:disabled { color: #89919d; }
        .gamestation .game-card { padding: 5px 5px 9px; }
        .gamestation .card-title { padding: 0 4px; font-weight: 600; }
        .gamestation .game-cover { background: #111318; border-radius: 5px; }
        .gamestation .featured-game { padding: 12px; }
        .gamestation .indicator { padding: 6px; border-radius: 6px; }
        .gamestation .pressed { background: #075985; color: white; }
    )CSS", -1);
    gtk_style_context_add_provider_for_display(gtk_widget_get_display(window),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    auto* header = gtk_header_bar_new();
    auto* brand = gtk_label_new(nullptr);
    gtk_label_set_markup(GTK_LABEL(brand), "Game<span foreground='#58d4ef'>Station</span>");
    gtk_widget_add_css_class(brand, "brand");
    gtk_header_bar_set_title_widget(GTK_HEADER_BAR(header), brand);
    gtk_window_set_titlebar(GTK_WINDOW(window), header);
    auto* scroll = gtk_scrolled_window_new();
    auto* stack = GTK_STACK(gtk_stack_new());
    gtk_window_set_child(GTK_WINDOW(window), GTK_WIDGET(stack));
    auto* playback = new Playback(GTK_WINDOW(window));
    g_object_set_data_full(G_OBJECT(window), "playback", playback, [](gpointer data) {
        delete static_cast<Playback*>(data);
    });
    gtk_stack_add_titled(stack, create_catalog_page([playback](const std::string& rom, const std::string& game, SessionOptions options) {
        playback->start(rom, game + " - SNES", options);
    }), "catalog", "Catálogo");
    gtk_stack_add_titled(stack, scroll, "controls", "Controles");
    auto* switcher = GTK_STACK_SWITCHER(gtk_stack_switcher_new());
    gtk_stack_switcher_set_stack(switcher, stack);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(header), GTK_WIDGET(switcher));
    auto* content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    for (auto setter : {gtk_widget_set_margin_start, gtk_widget_set_margin_end,
                        gtk_widget_set_margin_top, gtk_widget_set_margin_bottom})
        setter(content, 20);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), content);

    auto* heading = gtk_label_new("Configurações de controle · SNES");
    gtk_widget_add_css_class(heading, "title-1");
    gtk_label_set_xalign(GTK_LABEL(heading), 0);
    gtk_box_append(GTK_BOX(content), heading);

    for (unsigned i = 0; i < state->selectors.size(); ++i) {
        auto* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_box_append(GTK_BOX(row), gtk_label_new(i == 0 ? "Jogador 1" : "Jogador 2"));
        auto* selector = gtk_combo_box_text_new();
        gtk_widget_set_hexpand(selector, true);
        state->selectors[i] = GTK_COMBO_BOX_TEXT(selector);
        gtk_box_append(GTK_BOX(row), selector);
        gtk_box_append(GTK_BOX(content), row);

        auto* indicators = gtk_flow_box_new();
        gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(indicators), GTK_SELECTION_NONE);
        gtk_widget_set_can_focus(indicators, false);
        gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(indicators), labels.size());
        for (unsigned j = 0; j < labels.size(); ++j) {
            auto* indicator = gtk_label_new(labels[j]);
            gtk_widget_add_css_class(indicator, "indicator");
            state->indicators[i][j] = indicator;
            gtk_flow_box_append(GTK_FLOW_BOX(indicators), indicator);
        }
        gtk_box_append(GTK_BOX(content), indicators);
        g_signal_connect(selector, "changed", G_CALLBACK(+[](GtkComboBox* box, gpointer data) {
            auto& controls = *static_cast<Controls*>(data);
            const char* id = gtk_combo_box_get_active_id(box);
            if (controls.syncing || !id) return;
            unsigned player = box == GTK_COMBO_BOX(controls.selectors[0]) ? 0 : 1;
            controls.assigned[player] = id;
            if (controls.assigned[1 - player] == id && controls.assigned[player] != disabled)
                controls.assigned[1 - player] = disabled;
            controls.refresh_selectors();
            controls.save();
        }), state);
    }

    auto* grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
    gtk_grid_set_column_homogeneous(GTK_GRID(grid), true);
    gtk_box_append(GTK_BOX(content), grid);
    for (unsigned i = 0; i < labels.size(); ++i) {
        int column = static_cast<int>(i % 2) * 2;
        int row = static_cast<int>(i / 2);
        gtk_grid_attach(GTK_GRID(grid), gtk_label_new(labels[i]), column, row, 1, 1);
        auto* button = gtk_button_new();
        state->mappings[i] = GTK_BUTTON(button);
        g_object_set_data(G_OBJECT(button), "action", GUINT_TO_POINTER(i));
        g_signal_connect(button, "clicked", G_CALLBACK(+[](GtkButton* selected, gpointer data) {
            auto& controls = *static_cast<Controls*>(data);
            controls.editing = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(selected), "action"));
            controls.refresh_keys();
        }), state);
        gtk_grid_attach(GTK_GRID(grid), button, column + 1, row, 1, 1);
    }

    auto* restore = gtk_button_new_with_label("Restaurar teclas padrão");
    g_signal_connect(restore, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        auto& controls = *static_cast<Controls*>(data);
        controls.keys = defaults;
        controls.editing = -1;
        controls.pressed.fill(false);
        controls.refresh_keys();
        controls.save();
    }), state);
    gtk_box_append(GTK_BOX(content), restore);
    state->status = GTK_LABEL(gtk_label_new(state->sdl
        ? "Pressione os botões para testar. Selecione uma tecla acima para alterá-la."
        : "Joystick indisponível. O teclado continua ativo."));
    gtk_label_set_wrap(state->status, true);
    gtk_box_append(GTK_BOX(content), GTK_WIDGET(state->status));

    auto* controller = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(controller, GTK_PHASE_CAPTURE);
    gtk_widget_add_controller(scroll, controller);
    g_signal_connect(controller, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey*, guint key,
            guint, GdkModifierType, gpointer data) -> gboolean {
        auto& controls = *static_cast<Controls*>(data);
        key = gdk_keyval_to_lower(key);
        if (controls.editing >= 0) {
            auto& selected = controls.keys[controls.editing];
            for (auto& binding : controls.keys)
                if (&binding != &selected && binding == key) {
                    binding = selected;
                    break;
                }
            selected = key;
            controls.editing = -1;
            controls.pressed.fill(false);
            controls.refresh_keys();
            controls.save();
            return TRUE;
        }
        auto* focus = gtk_window_get_focus(GTK_WINDOW(gtk_widget_get_root(GTK_WIDGET(controls.status))));
        if (focus && (GTK_IS_COMBO_BOX(focus) || gtk_widget_get_ancestor(focus, GTK_TYPE_COMBO_BOX))) return FALSE;
        for (unsigned i = 0; i < controls.keys.size(); ++i)
            if (controls.keys[i] == key) {
                controls.pressed[i] = true;
                return TRUE;
            }
        return FALSE;
    }), state);
    g_signal_connect(controller, "key-released", G_CALLBACK(+[](GtkEventControllerKey*, guint key,
            guint, GdkModifierType, gpointer data) {
        auto& controls = *static_cast<Controls*>(data);
        for (unsigned i = 0; i < controls.keys.size(); ++i)
            if (controls.keys[i] == gdk_keyval_to_lower(key)) controls.pressed[i] = false;
    }), state);
    g_signal_connect(window, "notify::is-active", G_CALLBACK(+[](GtkWindow* current, GParamSpec*, gpointer data) {
        if (!gtk_window_is_active(current)) static_cast<Controls*>(data)->pressed.fill(false);
    }), state);

    state->refresh_keys();
    if (state->sdl) state->discover();
    else state->refresh_selectors();
    state->timer = g_timeout_add(16, [](gpointer data) -> gboolean {
        static_cast<Controls*>(data)->update();
        return G_SOURCE_CONTINUE;
    }, state);
    gtk_window_present(GTK_WINDOW(window));
}
int play_snes(const char* rom, const char* title, SessionOptions options) {
    const int ready_fd = dup(STDOUT_FILENO);
    if (ready_fd < 0 || dup2(STDERR_FILENO, STDOUT_FILENO) < 0) return 1;
    Controls controls;
    controls.load();
    controls.sdl = SDL_Init(SDL_INIT_GAMECONTROLLER) == 0;
    if (controls.sdl) controls.discover();
    Emulator emulator;
    try {
        emulator.start(rom, title, [&controls](unsigned player) { return controls.read(player, true); }, ready_fd, options);
        while (emulator.running()) {
            SDL_Event event{};
            bool changed = false;
            while (SDL_PollEvent(&event)) {
                emulator.handle_event(event);
                changed |= event.type == SDL_CONTROLLERDEVICEADDED || event.type == SDL_CONTROLLERDEVICEREMOVED;
            }
            if (changed && controls.sdl) controls.discover();
            emulator.tick();
            SDL_Delay(2);
        }
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "GameStation SNES: %s\n", error.what());
        return 1;
    }
}

}

int main(int argc, char** argv) {
    if (argc == 6 && g_strcmp0(argv[1], "--snes-player") == 0)
        return play_snes(argv[2], argv[3],
                         {g_strcmp0(argv[4], "resume") == 0, g_strcmp0(argv[5], "fullscreen") == 0});
    curl_global_init(CURL_GLOBAL_DEFAULT);
    auto* app = gtk_application_new("com.fabiomenezes.GameStation", G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "activate", G_CALLBACK(activate), nullptr);
    int result = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    return result;
}
