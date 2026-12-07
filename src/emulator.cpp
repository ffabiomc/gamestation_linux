#include "emulator.hpp"

#include <glib.h>
#include <unistd.h>
#include <libretro.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <vector>

namespace {
namespace fs = std::filesystem;

template <typename Function>
Function load_symbol(void* module, const char* name) {
    auto symbol = SDL_LoadFunction(module, name);
    if (!symbol) throw std::runtime_error(std::string("Núcleo SNES incompatível: ") + name);
    return reinterpret_cast<Function>(symbol);
}

constexpr std::array<unsigned, 12> snes_buttons{
    RETRO_DEVICE_ID_JOYPAD_UP, RETRO_DEVICE_ID_JOYPAD_DOWN,
    RETRO_DEVICE_ID_JOYPAD_LEFT, RETRO_DEVICE_ID_JOYPAD_RIGHT,
    RETRO_DEVICE_ID_JOYPAD_B, RETRO_DEVICE_ID_JOYPAD_A,
    RETRO_DEVICE_ID_JOYPAD_Y, RETRO_DEVICE_ID_JOYPAD_X,
    RETRO_DEVICE_ID_JOYPAD_L, RETRO_DEVICE_ID_JOYPAD_R,
    RETRO_DEVICE_ID_JOYPAD_START, RETRO_DEVICE_ID_JOYPAD_SELECT
};
}

struct Emulator::Session {
    static Session* active;

#define GS_CORE_API(X) \
    X(retro_api_version) X(retro_set_environment) X(retro_set_video_refresh) \
    X(retro_set_audio_sample) X(retro_set_audio_sample_batch) X(retro_set_input_poll) \
    X(retro_set_input_state) X(retro_init) X(retro_deinit) X(retro_get_system_info) \
    X(retro_load_game) X(retro_unload_game) X(retro_get_system_av_info) X(retro_run) \
    X(retro_set_controller_port_device) X(retro_get_memory_data) X(retro_get_memory_size)
#define GS_DECLARE(name) decltype(&::name) name = nullptr;
    GS_CORE_API(GS_DECLARE)
#undef GS_DECLARE

    void* module = nullptr;
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    SDL_Texture* texture = nullptr;
    SDL_AudioDeviceID audio = 0;
    unsigned texture_width = 0;
    unsigned texture_height = 0;
    bool initialized = false;
    bool game_loaded = false;
    bool video_initialized = false;
    bool audio_initialized = false;
    bool closing = false;
    int ready_fd = -1;
    uint32_t pixel_format = SDL_PIXELFORMAT_RGB555;
    std::string rom_path;
    std::string save_dir;
    std::string save_path;
    std::vector<char> rom;
    GamepadReader input;
    std::array<GamepadState, 2> controls{};
    double period_us = 16667;
    double next_frame = 0;

    ~Session() {
        if (ready_fd >= 0) close(ready_fd);
        if (game_loaded) {
            auto size = retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
            auto* data = static_cast<const char*>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
            if (data && size && !g_file_set_contents(save_path.c_str(), data, size, nullptr))
                g_warning("Não foi possível gravar o save SNES.");
            retro_unload_game();
        }
        if (initialized) retro_deinit();
        if (audio) SDL_CloseAudioDevice(audio);
        if (texture) SDL_DestroyTexture(texture);
        if (renderer) SDL_DestroyRenderer(renderer);
        if (window) SDL_DestroyWindow(window);
        if (audio_initialized) SDL_QuitSubSystem(SDL_INIT_AUDIO);
        if (video_initialized) SDL_QuitSubSystem(SDL_INIT_VIDEO);
        if (module) SDL_UnloadObject(module);
        active = nullptr;
    }

    static bool environment(unsigned command, void* data) {
        auto& s = *active;
        switch (command) {
        case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
            switch (*static_cast<retro_pixel_format*>(data)) {
            case RETRO_PIXEL_FORMAT_RGB565: s.pixel_format = SDL_PIXELFORMAT_RGB565; return true;
            case RETRO_PIXEL_FORMAT_XRGB8888: s.pixel_format = SDL_PIXELFORMAT_RGB888; return true;
            case RETRO_PIXEL_FORMAT_0RGB1555: s.pixel_format = SDL_PIXELFORMAT_RGB555; return true;
            default: return false;
            }
        case RETRO_ENVIRONMENT_GET_CAN_DUPE:
            *static_cast<bool*>(data) = true;
            return true;
        case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
        case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
            *static_cast<const char**>(data) = s.save_dir.c_str();
            return true;
        case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
            *static_cast<bool*>(data) = false;
            return true;
        case RETRO_ENVIRONMENT_SHUTDOWN:
            s.closing = true;
            return true;
        default:
            return false;
        }
    }

    static void frame(const void* data, unsigned width, unsigned height, size_t pitch) {
        auto& s = *active;
        if (!s.renderer || !data || !width || !height) return;
        if (!s.texture || s.texture_width != width || s.texture_height != height) {
            if (s.texture) SDL_DestroyTexture(s.texture);
            s.texture = SDL_CreateTexture(s.renderer, s.pixel_format, SDL_TEXTUREACCESS_STREAMING, width, height);
            s.texture_width = width;
            s.texture_height = height;
        }
        if (!s.texture || SDL_UpdateTexture(s.texture, nullptr, data, pitch) != 0) return;
        SDL_RenderClear(s.renderer);
        SDL_RenderCopy(s.renderer, s.texture, nullptr, nullptr);
        SDL_RenderPresent(s.renderer);
        if (s.ready_fd >= 0) {
            constexpr char ready[] = "GAMESTATION_READY\n";
            [[maybe_unused]] auto sent = write(s.ready_fd, ready, sizeof ready - 1);
            close(s.ready_fd);
            s.ready_fd = -1;
        }
    }

    static size_t samples(const int16_t* data, size_t count) {
        auto device = active->audio;
        if (device && SDL_GetQueuedAudioSize(device) < 24000)
            SDL_QueueAudio(device, data, count * sizeof(int16_t) * 2);
        return count;
    }

    static int16_t input_state(unsigned port, unsigned device, unsigned index, unsigned id) {
        if (port >= active->controls.size() || device != RETRO_DEVICE_JOYPAD || index) return 0;
        auto it = std::find(snes_buttons.begin(), snes_buttons.end(), id);
        return it != snes_buttons.end() && active->controls[port][it - snes_buttons.begin()];
    }

    void open_core() {
        std::unique_ptr<char, decltype(&SDL_free)> base(SDL_GetBasePath(), SDL_free);
        if (!base) throw std::runtime_error("Não foi possível localizar a instalação do GameStation.");
        auto dir = fs::path(base.get());
        auto installed = dir / "../lib/gamestation/snes9x_libretro.so";
        auto development = dir / "snes9x_libretro.so";
        module = SDL_LoadObject(installed.c_str());
        if (!module) module = SDL_LoadObject(development.c_str());
        if (!module) throw std::runtime_error("O núcleo Snes9x não foi encontrado. Reinstale o GameStation.");
#define GS_LOAD(name) name = load_symbol<decltype(name)>(module, #name);
        GS_CORE_API(GS_LOAD)
#undef GS_LOAD
#undef GS_CORE_API
        if (retro_api_version() != RETRO_API_VERSION)
            throw std::runtime_error("A versão do núcleo Snes9x é incompatível.");
    }

    void load(const std::string& path, const std::string& title, GamepadReader reader) {
        active = this;
        rom_path = path;
        input = std::move(reader);
        save_dir = (fs::path(g_get_user_data_dir()) / "gamestation" / "saves" / "snes").string();
        fs::create_directories(save_dir);
        save_path = (fs::path(save_dir) / (fs::path(path).parent_path().filename().string() + ".srm")).string();
        open_core();
        if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0)
            throw std::runtime_error(std::string("Não foi possível abrir a tela do jogo: ") + SDL_GetError());
        video_initialized = true;
        audio_initialized = SDL_InitSubSystem(SDL_INIT_AUDIO) == 0;
        window = SDL_CreateWindow(title.c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                  960, 720, SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
        if (!window) throw std::runtime_error(std::string("Não foi possível abrir a janela do jogo: ") + SDL_GetError());
        renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
        if (!renderer) throw std::runtime_error(std::string("Não foi possível iniciar o vídeo: ") + SDL_GetError());
        SDL_RenderSetLogicalSize(renderer, 320, 240);
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_RenderClear(renderer);
        SDL_RenderPresent(renderer);

        retro_set_environment(environment);
        retro_set_video_refresh(frame);
        retro_set_audio_sample([](int16_t left, int16_t right) {
            const int16_t sample[]{left, right};
            samples(sample, 1);
        });
        retro_set_audio_sample_batch(samples);
        retro_set_input_poll([] {});
        retro_set_input_state(input_state);
        retro_init();
        initialized = true;
        retro_system_info system{};
        retro_get_system_info(&system);
        if (!system.need_fullpath) {
            auto size = fs::file_size(path);
            if (!size || size > 32 * 1024 * 1024)
                throw std::runtime_error("Tamanho de ROM SNES inválido.");
            rom.resize(size);
            std::ifstream file(path, std::ios::binary);
            if (!file.read(rom.data(), rom.size())) throw std::runtime_error("Não foi possível ler a ROM.");
        }
        retro_game_info game{rom_path.c_str(), rom.empty() ? nullptr : rom.data(), rom.size(), nullptr};
        if (!retro_load_game(&game)) throw std::runtime_error("O Snes9x não conseguiu abrir esta ROM.");
        game_loaded = true;
        for (unsigned port = 0; port < controls.size(); ++port)
            retro_set_controller_port_device(port, RETRO_DEVICE_JOYPAD);
        auto size = retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
        auto* memory = retro_get_memory_data(RETRO_MEMORY_SAVE_RAM);
        std::ifstream save(save_path, std::ios::binary | std::ios::ate);
        if (memory && size && save && save.tellg() == static_cast<std::streamoff>(size)) {
            save.seekg(0);
            save.read(static_cast<char*>(memory), size);
        }
        retro_system_av_info av{};
        retro_get_system_av_info(&av);
        if (av.timing.fps > 0) period_us = 1000000.0 / av.timing.fps;
        if (audio_initialized && av.timing.sample_rate > 0) {
            SDL_AudioSpec wanted{};
            wanted.freq = static_cast<int>(av.timing.sample_rate);
            wanted.format = AUDIO_S16SYS;
            wanted.channels = 2;
            wanted.samples = 1024;
            audio = SDL_OpenAudioDevice(nullptr, 0, &wanted, nullptr, 0);
            if (audio) SDL_PauseAudioDevice(audio, 0);
        }
        SDL_RaiseWindow(window);
        next_frame = g_get_monotonic_time();
    }
};

Emulator::Session* Emulator::Session::active = nullptr;
Emulator::Emulator() = default;
Emulator::~Emulator() = default;

bool Emulator::running() const { return session != nullptr; }

void Emulator::start(const std::string& rom, const std::string& title, GamepadReader input, int ready_fd) {
    if (running()) {
        SDL_RaiseWindow(session->window);
        return;
    }
    auto next = std::make_unique<Session>();
    next->ready_fd = ready_fd;
    next->load(rom, title, std::move(input));
    session = std::move(next);
}

void Emulator::handle_event(const SDL_Event& event) {
    if (session && (event.type == SDL_QUIT ||
        (event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_CLOSE &&
         event.window.windowID == SDL_GetWindowID(session->window))))
        session->closing = true;
}

void Emulator::tick() {
    if (!session) return;
    if (session->closing) {
        session.reset();
        return;
    }
    double now = g_get_monotonic_time();
    if (now < session->next_frame) return;
    for (unsigned i = 0; i < session->controls.size(); ++i)
        session->controls[i] = session->input(i);
    if (session->controls[0].back() || session->controls[1].back()) {
        session.reset();
        return;
    }
    session->retro_run();
    session->next_frame = std::max(now - session->period_us, session->next_frame + session->period_us);
}
