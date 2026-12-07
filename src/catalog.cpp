#include "catalog.hpp"

#include <archive.h>
#include <archive_entry.h>
#include <curl/curl.h>
#include <json-glib/json-glib.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace fs = std::filesystem;

constexpr const char* url =
    "https://github.com/ffabiomc/gamestation/releases/download/catalogo-snes-1.0.0/"
    "GameStation-Catalogo-SNES-1.0.0.zip";
constexpr const char* digest = "43ae426d0312dd0cd7899a2d691428c6b37d79e13e9061f51fbbc880221890f4";
constexpr curl_off_t zip_size = 383842695;

struct Game {
    std::string title;
    std::string description;
    std::string genre;
    std::string cover;
    std::string rom;
};

struct Category {
    GtkWidget* section;
    std::vector<GtkWidget*> cards;
};

struct Catalog {
    LaunchGame launch;
    fs::path root = fs::path(g_get_user_data_dir()) / "gamestation" / "snes-1.0.0";
    GtkProgressBar* progress{};
    GtkLabel* status{};
    GtkWidget* retry{};
    GtkSearchEntry* search{};
    GtkStack* pages{};
    GtkBox* sections{};
    GtkWidget* featured{};
    GtkWidget* details{};
    GtkWidget* back{};
    GtkWidget* return_focus{};
    GtkLabel* empty{};
    std::vector<Category> categories;
    std::atomic<double> fraction{0};
    std::atomic<bool> extracting{false};
    bool running = false;
    guint timer = 0;
    guint snapshot_timer = 0;
    fs::path detail_rom;
    GtkWidget* resume_button{};
    bool start_fullscreen = false;

    void stop_snapshot_timer() {
        if (snapshot_timer) g_source_remove(snapshot_timer);
        snapshot_timer = 0;
    }

    ~Catalog() {
        stop_snapshot_timer();
        if (timer) g_source_remove(timer);
    }
};

struct Cleanup {
    fs::path path;
    ~Cleanup() {
        std::error_code error;
        fs::remove_all(path, error);
    }
};

size_t write_zip(char* data, size_t size, size_t count, void* destination) {
    return std::fwrite(data, 1, size * count, static_cast<FILE*>(destination));
}

int download_progress(void* state, curl_off_t, curl_off_t received, curl_off_t, curl_off_t) {
    static_cast<Catalog*>(state)->fraction = std::clamp(static_cast<double>(received) / zip_size, 0.0, 1.0);
    return received > zip_size;
}

void download(Catalog& catalog, const fs::path& path) {
    std::unique_ptr<FILE, decltype(&std::fclose)> file(std::fopen(path.c_str(), "wb"), std::fclose);
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), curl_easy_cleanup);
    if (!file || !curl) throw std::runtime_error("Não foi possível iniciar o download.");
    curl_easy_setopt(curl.get(), CURLOPT_URL, url);
    curl_easy_setopt(curl.get(), CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_REDIR_PROTOCOLS_STR, "https");
    curl_easy_setopt(curl.get(), CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(curl.get(), CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT, 20L);
    curl_easy_setopt(curl.get(), CURLOPT_LOW_SPEED_LIMIT, 1024L);
    curl_easy_setopt(curl.get(), CURLOPT_LOW_SPEED_TIME, 60L);
    curl_easy_setopt(curl.get(), CURLOPT_MAXFILESIZE_LARGE, zip_size);
    curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, write_zip);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, file.get());
    curl_easy_setopt(curl.get(), CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl.get(), CURLOPT_XFERINFOFUNCTION, download_progress);
    curl_easy_setopt(curl.get(), CURLOPT_XFERINFODATA, &catalog);
    auto result = curl_easy_perform(curl.get());
    auto close_result = std::fclose(file.release());
    if (result != CURLE_OK || close_result != 0 || fs::file_size(path) != zip_size)
        throw std::runtime_error("O download do catálogo falhou. Verifique a conexão e o espaço disponível.");
}

void verify(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    std::unique_ptr<GChecksum, decltype(&g_checksum_free)> checksum(g_checksum_new(G_CHECKSUM_SHA256), g_checksum_free);
    char buffer[65536];
    while (file.read(buffer, sizeof buffer) || file.gcount())
        g_checksum_update(checksum.get(), reinterpret_cast<const guchar*>(buffer), file.gcount());
    if (!file.eof() || std::string(g_checksum_get_string(checksum.get())) != digest)
        throw std::runtime_error("A verificação de integridade do catálogo falhou.");
}

bool safe_path(const fs::path& path) {
    if (path.empty() || path.is_absolute()) return false;
    for (const auto& component : path)
        if (component == ".." || component == ".") return false;
    return true;
}

void extract(Catalog& catalog, const fs::path& zip, const fs::path& output) {
    std::unique_ptr<archive, decltype(&archive_read_free)> reader(archive_read_new(), archive_read_free);
    archive_read_support_format_zip(reader.get());
    if (archive_read_open_filename(reader.get(), zip.c_str(), 65536) != ARCHIVE_OK)
        throw std::runtime_error("Não foi possível abrir o ZIP do catálogo.");
    archive_entry* entry = nullptr;
    int result;
    while ((result = archive_read_next_header(reader.get(), &entry)) == ARCHIVE_OK) {
        fs::path relative = archive_entry_pathname(entry);
        if (!safe_path(relative) || archive_entry_hardlink(entry) || archive_entry_symlink(entry))
            throw std::runtime_error("O ZIP contém um caminho inválido.");
        auto target = output / relative;
        if (archive_entry_filetype(entry) == AE_IFDIR) {
            fs::create_directories(target);
            continue;
        }
        if (archive_entry_filetype(entry) != AE_IFREG)
            throw std::runtime_error("O ZIP contém um arquivo incompatível.");
        fs::create_directories(target.parent_path());
        std::unique_ptr<FILE, decltype(&std::fclose)> file(std::fopen(target.c_str(), "wb"), std::fclose);
        if (!file) throw std::runtime_error("Não foi possível gravar os arquivos do catálogo.");
        auto written = archive_read_data_into_fd(reader.get(), fileno(file.get()));
        if (std::fclose(file.release()) != 0 || written != ARCHIVE_OK)
            throw std::runtime_error("Falha ao extrair o catálogo. Verifique o espaço disponível.");
        catalog.fraction = std::clamp(static_cast<double>(archive_filter_bytes(reader.get(), -1)) / zip_size, 0.0, 1.0);
    }
    if (result != ARCHIVE_EOF || !fs::is_regular_file(output / "catalogo.json"))
        throw std::runtime_error("O catálogo extraído está incompleto.");
}

void install(Catalog& catalog) {
    fs::create_directories(catalog.root.parent_path());
    auto pattern = (catalog.root.parent_path() / ".snes-XXXXXX").string();
    if (!g_mkdtemp(pattern.data())) throw std::runtime_error("Não foi possível criar a pasta de instalação.");
    Cleanup temporary{pattern};
    auto zip = temporary.path / "catalogo.zip";
    auto output = temporary.path / "catalogo";
    download(catalog, zip);
    catalog.extracting = true;
    catalog.fraction = 0;
    verify(zip);
    extract(catalog, zip, output);
    std::error_code error;
    fs::rename(output, catalog.root, error);
    if (error && !fs::is_regular_file(catalog.root / "catalogo.json"))
        throw std::runtime_error("Não foi possível concluir a instalação do catálogo.");
}

GtkWidget* label(const char* text, const char* style = nullptr) {
    auto* widget = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(widget), 0);
    if (style) gtk_widget_add_css_class(widget, style);
    return widget;
}

GtkWidget* cover(const Catalog& catalog, const Game& game, int width, int height) {
    auto* picture = gtk_picture_new();
    gtk_widget_set_size_request(picture, width, height);
    gtk_widget_add_css_class(picture, "game-cover");
    gtk_picture_set_content_fit(GTK_PICTURE(picture), GTK_CONTENT_FIT_CONTAIN);
    if (safe_path(game.cover)) {
        auto* pixels = gdk_pixbuf_new_from_file_at_scale(
            (catalog.root / game.cover).c_str(), width, height, true, nullptr);
        if (pixels) {
            auto* texture = gdk_texture_new_for_pixbuf(pixels);
            gtk_picture_set_paintable(GTK_PICTURE(picture), GDK_PAINTABLE(texture));
            g_object_unref(texture);
            g_object_unref(pixels);
        }
    }
    return picture;
}

void return_to_catalog(Catalog& catalog) {
    catalog.stop_snapshot_timer();
    gtk_stack_set_visible_child_name(catalog.pages, "browse");
    auto* window = GTK_WINDOW(gtk_widget_get_root(GTK_WIDGET(catalog.pages)));
    gtk_window_set_default_widget(window, nullptr);
    gtk_window_set_title(window, "GameStation");
    if (catalog.return_focus) gtk_widget_grab_focus(catalog.return_focus);
}

void open_details(Catalog& catalog, const Game& game, GtkWidget* source) {
    catalog.stop_snapshot_timer();
    catalog.return_focus = source;
    auto* box = GTK_BOX(catalog.details);
    while (auto* child = gtk_widget_get_first_child(catalog.details)) gtk_box_remove(box, child);

    catalog.back = gtk_button_new_with_label("‹  Voltar");
    gtk_widget_set_halign(catalog.back, GTK_ALIGN_START);
    g_signal_connect(catalog.back, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        return_to_catalog(*static_cast<Catalog*>(data));
    }), &catalog);
    gtk_box_append(box, catalog.back);

    auto* layout = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 28);
    gtk_box_append(box, layout);
    auto* art = cover(catalog, game, 300, 212);
    gtk_widget_set_valign(art, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(layout), art);

    auto* info = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_widget_set_hexpand(info, true);
    gtk_box_append(GTK_BOX(layout), info);
    auto* name = label(game.title.c_str(), "game-title");
    gtk_label_set_wrap(GTK_LABEL(name), true);
    gtk_box_append(GTK_BOX(info), name);
    auto console = "SNES  ·  " + game.genre;
    gtk_box_append(GTK_BOX(info), label(console.c_str(), "muted"));

    auto* description = label(game.description.c_str());
    gtk_label_set_wrap(GTK_LABEL(description), true);
    gtk_box_append(GTK_BOX(info), description);
    std::error_code error;
    const bool available = safe_path(game.rom) && fs::is_regular_file(catalog.root / game.rom, error);
    if (!available) g_message("ROM SNES ausente no catálogo: %s", game.rom.c_str());
    auto* status = label(available ? "Disponível offline" : "ROM indisponível no catálogo local",
                         available ? "offline" : "muted");
    gtk_box_append(GTK_BOX(info), status);
    auto* actions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append(GTK_BOX(info), actions);
    auto* resume = gtk_button_new_with_label("Continuar");
    auto* play = gtk_button_new_with_label("Jogar");
    gtk_widget_set_sensitive(play, available);
    gtk_box_append(GTK_BOX(actions), resume);
    gtk_box_append(GTK_BOX(actions), play);
    catalog.resume_button = resume;
    catalog.detail_rom = available ? catalog.root / game.rom : fs::path{};
    gtk_widget_set_visible(resume, available && !resume_snapshot(catalog.detail_rom).empty());
    if (available) {
        catalog.snapshot_timer = g_timeout_add_seconds(1, [](gpointer data) -> gboolean {
            auto& current = *static_cast<Catalog*>(data);
            gtk_widget_set_visible(current.resume_button, !resume_snapshot(current.detail_rom).empty());
            return G_SOURCE_CONTINUE;
        }, &catalog);
    }

    auto* fullscreen = GTK_CHECK_BUTTON(gtk_check_button_new_with_label("Abrir em tela cheia"));
    gtk_check_button_set_active(fullscreen, catalog.start_fullscreen);
    g_signal_connect(fullscreen, "toggled", G_CALLBACK(+[](GtkCheckButton* button, gpointer data) {
        static_cast<Catalog*>(data)->start_fullscreen = gtk_check_button_get_active(button);
    }), &catalog);
    gtk_box_append(GTK_BOX(info), GTK_WIDGET(fullscreen));
    auto* shortcuts = label("F5 salvar  ·  F9 carregar  ·  F11 tela cheia", "muted");
    gtk_label_set_wrap(GTK_LABEL(shortcuts), true);
    gtk_box_append(GTK_BOX(info), shortcuts);

    auto* message = GTK_LABEL(label("", "muted"));
    gtk_label_set_wrap(message, true);
    gtk_box_append(GTK_BOX(info), GTK_WIDGET(message));
    struct Play {
        Catalog* catalog;
        GtkLabel* message;
        std::string title;
        bool resume;
    };
    for (auto* button : {resume, play}) {
        g_object_set_data_full(G_OBJECT(button), "play", new Play{&catalog, message, game.title, button == resume}, [](gpointer data) {
            delete static_cast<Play*>(data);
        });
        g_signal_connect(button, "clicked", G_CALLBACK(+[](GtkButton* selected, gpointer) {
            auto& action = *static_cast<Play*>(g_object_get_data(G_OBJECT(selected), "play"));
            gtk_label_set_text(action.message, "");
            try {
                action.catalog->launch(action.catalog->detail_rom.string(), action.title,
                    {action.resume, action.catalog->start_fullscreen});
            } catch (const std::exception& error) {
                gtk_label_set_text(action.message, error.what());
            }
        }), nullptr);
    }

    gtk_stack_set_visible_child_name(catalog.pages, "details");
    auto window_title = game.title + " — GameStation";
    auto* window = GTK_WINDOW(gtk_widget_get_root(GTK_WIDGET(catalog.pages)));
    gtk_window_set_title(window, window_title.c_str());
    auto* primary = gtk_widget_get_visible(resume) ? resume : available ? play : catalog.back;
    gtk_window_set_default_widget(window, primary);
    gtk_widget_grab_focus(primary);
}

GtkWidget* game_button(Catalog& catalog, const Game& game, bool featured) {
    auto* button = gtk_button_new();
    gtk_widget_add_css_class(button, featured ? "featured-game" : "game-card");
    gtk_widget_set_cursor_from_name(button, "pointer");
    auto* body = gtk_box_new(featured ? GTK_ORIENTATION_HORIZONTAL : GTK_ORIENTATION_VERTICAL, featured ? 22 : 8);
    gtk_button_set_child(GTK_BUTTON(button), body);
    auto* art = cover(catalog, game, featured ? 230 : 174, featured ? 162 : 122);
    gtk_box_append(GTK_BOX(body), art);
    auto* name = label(game.title.c_str(), featured ? "game-title" : "card-title");
    gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(name), featured ? 25 : 18);
    if (featured) {
        auto* text = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
        gtk_widget_set_valign(text, GTK_ALIGN_CENTER);
        gtk_box_append(GTK_BOX(body), text);
        gtk_box_append(GTK_BOX(text), name);
        auto metadata = "SNES  ·  " + game.genre;
        gtk_box_append(GTK_BOX(text), label(metadata.c_str(), "muted"));
        gtk_box_append(GTK_BOX(text), label("Ver detalhes  ›", "offline"));
    } else {
        gtk_box_append(GTK_BOX(body), name);
    }
    g_object_set_data_full(G_OBJECT(button), "game", new Game(game), [](gpointer data) {
        delete static_cast<Game*>(data);
    });
    g_object_set_data_full(G_OBJECT(button), "search-title", g_utf8_casefold(game.title.c_str(), -1), g_free);
    g_signal_connect(button, "clicked", G_CALLBACK(+[](GtkButton* selected, gpointer data) {
        auto* game = static_cast<Game*>(g_object_get_data(G_OBJECT(selected), "game"));
        open_details(*static_cast<Catalog*>(data), *game, GTK_WIDGET(selected));
    }), &catalog);
    return button;
}

void filter_games(Catalog& catalog) {
    auto* query = g_utf8_casefold(gtk_editable_get_text(GTK_EDITABLE(catalog.search)), -1);
    bool any = false;
    if (catalog.featured) gtk_widget_set_visible(catalog.featured, !*query);
    for (const auto& category : catalog.categories) {
        bool visible = false;
        for (auto* card : category.cards) {
            const auto* title = static_cast<const char*>(g_object_get_data(G_OBJECT(card), "search-title"));
            bool match = !*query || g_strstr_len(title, -1, query);
            gtk_widget_set_visible(card, match);
            visible |= match;
        }
        gtk_widget_set_visible(category.section, visible);
        any |= visible;
    }
    gtk_widget_set_visible(GTK_WIDGET(catalog.empty), !any && *query);
    g_free(query);
}

void display_games(Catalog& catalog) {
    auto* parser = json_parser_new();
    auto manifest = catalog.root / "catalogo.json";
    auto* root = json_parser_load_from_file(parser, manifest.c_str(), nullptr) ? json_parser_get_root(parser) : nullptr;
    auto* object = root && JSON_NODE_HOLDS_OBJECT(root) ? json_node_get_object(root) : nullptr;
    auto* list = object ? json_object_get_array_member(object, "jogos") : nullptr;
    if (!list) {
        gtk_label_set_text(catalog.status, "Não foi possível ler o catálogo instalado.");
        g_object_unref(parser);
        return;
    }
    std::map<std::string, std::vector<Game>> genres;
    for (guint i = 0; i < json_array_get_length(list); ++i) {
        auto* item = json_array_get_object_element(list, i);
        if (!item) continue;
        Game game{
            json_object_get_string_member_with_default(item, "titulo", ""),
            json_object_get_string_member_with_default(item, "descricao", ""),
            json_object_get_string_member_with_default(item, "genero", "Outros jogos"),
            json_object_get_string_member_with_default(item, "capa", ""),
            json_object_get_string_member_with_default(item, "caminho_rom", "")
        };
        if (game.title.empty()) continue;
        if (!catalog.featured) {
            catalog.featured = game_button(catalog, game, true);
            gtk_box_append(catalog.sections, catalog.featured);
        }
        genres[game.genre].push_back(std::move(game));
    }
    for (const auto& [name, games] : genres) {
        auto* section = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
        gtk_box_append(catalog.sections, section);
        gtk_box_append(GTK_BOX(section), label(name.c_str(), "section-title"));
        auto* scroll = gtk_scrolled_window_new();
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER);
        gtk_box_append(GTK_BOX(section), scroll);
        auto* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), row);
        Category category{section, {}};
        for (const auto& game : games) {
            auto* card = game_button(catalog, game, false);
            gtk_box_append(GTK_BOX(row), card);
            category.cards.push_back(card);
        }
        catalog.categories.push_back(std::move(category));
    }
    gtk_widget_set_visible(GTK_WIDGET(catalog.status), genres.empty());
    gtk_label_set_text(catalog.status, "Nenhum jogo no catálogo.");
    gtk_widget_set_visible(GTK_WIDGET(catalog.search), !genres.empty());
    g_object_unref(parser);
}

void begin(GtkWidget* page) {
    auto* catalog = static_cast<Catalog*>(g_object_get_data(G_OBJECT(page), "catalog"));
    if (catalog->running) return;
    catalog->running = true;
    catalog->fraction = 0;
    catalog->extracting = false;
    gtk_widget_set_visible(catalog->retry, false);
    gtk_widget_set_visible(GTK_WIDGET(catalog->progress), true);
    gtk_label_set_text(catalog->status, "Baixando o catálogo SNES…");
    catalog->timer = g_timeout_add(150, [](gpointer data) -> gboolean {
        auto& value = *static_cast<Catalog*>(data);
        gtk_progress_bar_set_fraction(value.progress, value.fraction.load());
        if (value.extracting) gtk_label_set_text(value.status, "Verificando e extraindo o catálogo SNES…");
        return G_SOURCE_CONTINUE;
    }, catalog);
    auto* task = g_task_new(page, nullptr, [](GObject* source, GAsyncResult* result, gpointer) {
        auto& value = *static_cast<Catalog*>(g_object_get_data(source, "catalog"));
        g_source_remove(value.timer);
        value.timer = 0;
        value.running = false;
        if (!gtk_widget_get_root(GTK_WIDGET(source))) return;
        gtk_widget_set_visible(GTK_WIDGET(value.progress), false);
        GError* error = nullptr;
        if (g_task_propagate_boolean(G_TASK(result), &error)) display_games(value);
        else {
            gtk_label_set_text(value.status, error->message);
            g_error_free(error);
            gtk_widget_set_visible(value.retry, true);
        }
    }, nullptr);
    g_task_set_task_data(task, catalog, nullptr);
    g_task_run_in_thread(task, [](GTask* job, gpointer, gpointer data, GCancellable*) {
        try {
            install(*static_cast<Catalog*>(data));
            g_task_return_boolean(job, true);
        } catch (const std::exception& error) {
            g_task_return_new_error(job, G_IO_ERROR, G_IO_ERROR_FAILED, "%s", error.what());
        }
    });
    g_object_unref(task);
}
}

GtkWidget* create_catalog_page(LaunchGame launch) {
    auto* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    auto* catalog = new Catalog;
    catalog->launch = std::move(launch);
    g_object_set_data_full(G_OBJECT(page), "catalog", catalog, [](gpointer data) {
        delete static_cast<Catalog*>(data);
    });
    catalog->pages = GTK_STACK(gtk_stack_new());
    gtk_widget_set_vexpand(GTK_WIDGET(catalog->pages), true);
    gtk_stack_set_transition_type(catalog->pages, GTK_STACK_TRANSITION_TYPE_CROSSFADE);
    gtk_box_append(GTK_BOX(page), GTK_WIDGET(catalog->pages));

    auto* browse = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_add_css_class(browse, "catalog-page");
    gtk_stack_add_named(catalog->pages, browse, "browse");
    catalog->search = GTK_SEARCH_ENTRY(gtk_search_entry_new());
    g_object_set(catalog->search, "placeholder-text", "Buscar jogo", nullptr);
    gtk_widget_set_visible(GTK_WIDGET(catalog->search), false);
    gtk_box_append(GTK_BOX(browse), GTK_WIDGET(catalog->search));
    g_signal_connect(catalog->search, "search-changed", G_CALLBACK(+[](GtkSearchEntry*, gpointer data) {
        filter_games(*static_cast<Catalog*>(data));
    }), catalog);

    catalog->status = GTK_LABEL(label("", "muted"));
    gtk_label_set_wrap(catalog->status, true);
    gtk_box_append(GTK_BOX(browse), GTK_WIDGET(catalog->status));
    catalog->progress = GTK_PROGRESS_BAR(gtk_progress_bar_new());
    gtk_progress_bar_set_show_text(catalog->progress, true);
    gtk_box_append(GTK_BOX(browse), GTK_WIDGET(catalog->progress));
    gtk_widget_set_visible(GTK_WIDGET(catalog->progress), false);
    catalog->retry = gtk_button_new_with_label("Tentar novamente");
    gtk_box_append(GTK_BOX(browse), catalog->retry);
    gtk_widget_set_visible(catalog->retry, false);
    g_signal_connect_swapped(catalog->retry, "clicked", G_CALLBACK(begin), page);
    catalog->empty = GTK_LABEL(label("Nenhum jogo encontrado.", "muted"));
    gtk_widget_set_visible(GTK_WIDGET(catalog->empty), false);
    gtk_box_append(GTK_BOX(browse), GTK_WIDGET(catalog->empty));

    auto* scroll = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(scroll, true);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_box_append(GTK_BOX(browse), scroll);
    catalog->sections = GTK_BOX(gtk_box_new(GTK_ORIENTATION_VERTICAL, 24));
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), GTK_WIDGET(catalog->sections));

    auto* detail_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(detail_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    catalog->details = gtk_box_new(GTK_ORIENTATION_VERTICAL, 24);
    gtk_widget_add_css_class(catalog->details, "catalog-page");
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(detail_scroll), catalog->details);
    gtk_stack_add_named(catalog->pages, detail_scroll, "details");

    auto* keys = gtk_event_controller_key_new();
    gtk_widget_add_controller(page, keys);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey*, guint key,
            guint, GdkModifierType, gpointer data) -> gboolean {
        auto& value = *static_cast<Catalog*>(data);
        if (key != GDK_KEY_Escape || g_strcmp0(gtk_stack_get_visible_child_name(value.pages), "details"))
            return FALSE;
        return_to_catalog(value);
        return TRUE;
    }), catalog);

    g_signal_connect(page, "map", G_CALLBACK(+[](GtkWidget* widget, gpointer) {
        auto& value = *static_cast<Catalog*>(g_object_get_data(G_OBJECT(widget), "catalog"));
        if (g_object_get_data(G_OBJECT(widget), "mapped")) return;
        g_object_set_data(G_OBJECT(widget), "mapped", GINT_TO_POINTER(1));
        std::error_code error;
        if (fs::is_regular_file(value.root / "catalogo.json", error)) display_games(value);
        else begin(widget);
    }), nullptr);
    return page;
}
