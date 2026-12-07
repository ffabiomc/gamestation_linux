#include "playback.hpp"

#include <stdexcept>

struct Playback::State : std::enable_shared_from_this<State> {
    GWeakRef window;
    GSubprocess* process = nullptr;
    guint timer = 0;
    bool ready = false;
    bool stopping = false;
    bool tried_x11 = false;
    std::string rom;
    std::string title;
    SessionOptions options;

    explicit State(GtkWindow* parent) { g_weak_ref_init(&window, G_OBJECT(parent)); }
    ~State() {
        if (timer) g_source_remove(timer);
        g_clear_object(&process);
        g_weak_ref_clear(&window);
    }

    void report(const char* text) {
        auto* parent = g_weak_ref_get(&window);
        if (!parent) return;
        auto* dialog = gtk_message_dialog_new(GTK_WINDOW(parent), GTK_DIALOG_DESTROY_WITH_PARENT,
            GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, "%s", text);
        g_signal_connect_swapped(dialog, "response", G_CALLBACK(gtk_window_destroy), dialog);
        gtk_window_present(GTK_WINDOW(dialog));
        g_object_unref(parent);
    }

    void cancel_timer() {
        if (timer) g_source_remove(timer);
        timer = 0;
    }

    void launch(bool x11) {
        std::unique_ptr<char, decltype(&g_free)> executable(g_file_read_link("/proc/self/exe", nullptr), g_free);
        if (!executable) throw std::runtime_error("Não foi possível localizar o executável do GameStation.");
        auto* launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE);
        if (x11) g_subprocess_launcher_setenv(launcher, "SDL_VIDEODRIVER", "x11", TRUE);
        const char* args[]{executable.get(), "--snes-player", rom.c_str(), title.c_str(), options.resume ? "resume" : "new",
                           options.fullscreen ? "fullscreen" : "window", nullptr};
        GError* error = nullptr;
        process = g_subprocess_launcher_spawnv(launcher, args, &error);
        g_object_unref(launcher);
        if (!process) {
            std::string message = error->message;
            g_error_free(error);
            throw std::runtime_error(message);
        }
        ready = false;
        tried_x11 = x11;
        auto* stream = g_data_input_stream_new(g_subprocess_get_stdout_pipe(process));
        g_data_input_stream_read_line_async(stream, G_PRIORITY_DEFAULT, nullptr,
            [](GObject* source, GAsyncResult* result, gpointer data) {
                std::unique_ptr<std::shared_ptr<State>> self(static_cast<std::shared_ptr<State>*>(data));
                std::unique_ptr<char, decltype(&g_free)> line(
                    g_data_input_stream_read_line_finish(G_DATA_INPUT_STREAM(source), result, nullptr, nullptr), g_free);
                if ((*self)->process &&
                    g_filter_input_stream_get_base_stream(G_FILTER_INPUT_STREAM(source)) ==
                        g_subprocess_get_stdout_pipe((*self)->process) &&
                    g_strcmp0(line.get(), "GAMESTATION_READY") == 0) {
                    (*self)->ready = true;
                    (*self)->cancel_timer();
                    g_debug("Primeiro quadro SNES renderizado");
                }
            }, new std::shared_ptr<State>(shared_from_this()));
        g_object_unref(stream);
        g_subprocess_wait_async(process, nullptr, [](GObject* source, GAsyncResult* result, gpointer data) {
            std::unique_ptr<std::shared_ptr<State>> self(static_cast<std::shared_ptr<State>*>(data));
            auto& state = **self;
            bool ended = g_subprocess_wait_finish(G_SUBPROCESS(source), result, nullptr);
            state.cancel_timer();
            g_clear_object(&state.process);
            if (state.stopping || (ended && g_subprocess_get_successful(G_SUBPROCESS(source)))) return;
            if (!state.ready && !state.tried_x11 && g_getenv("DISPLAY") && g_getenv("WAYLAND_DISPLAY")
                && !g_getenv("SDL_VIDEODRIVER")) {
                try {
                    state.launch(true);
                    return;
                } catch (const std::exception& error) {
                    state.report(error.what());
                    return;
                }
            }
            state.report("Não foi possível iniciar ou manter a partida. O catálogo continua disponível.");
        }, new std::shared_ptr<State>(shared_from_this()));
        timer = g_timeout_add_seconds_full(G_PRIORITY_DEFAULT, 12, [](gpointer data) -> gboolean {
            auto& state = **static_cast<std::shared_ptr<State>*>(data);
            state.timer = 0;
            if (state.process) g_subprocess_force_exit(state.process);
            return G_SOURCE_REMOVE;
        }, new std::shared_ptr<State>(shared_from_this()), [](gpointer data) {
            delete static_cast<std::shared_ptr<State>*>(data);
        });
    }
};

Playback::Playback(GtkWindow* window) : state(std::make_shared<State>(window)) {}

Playback::~Playback() {
    state->stopping = true;
    state->cancel_timer();
    if (state->process && !state->ready) g_subprocess_force_exit(state->process);
}

void Playback::start(const std::string& rom, const std::string& title, SessionOptions options) {
    if (state->process) throw std::runtime_error("Já existe uma partida aberta ou iniciando.");
    state->rom = rom;
    state->title = title;
    state->options = options;
    state->launch(false);
}
