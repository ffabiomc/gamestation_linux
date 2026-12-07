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
#include <memory>
#include <stdexcept>
#include <string>

namespace {
namespace fs = std::filesystem;

constexpr const char* url =
    "https://github.com/ffabiomc/gamestation/releases/download/catalogo-snes-1.0.0/"
    "GameStation-Catalogo-SNES-1.0.0.zip";
constexpr const char* digest = "43ae426d0312dd0cd7899a2d691428c6b37d79e13e9061f51fbbc880221890f4";
constexpr curl_off_t zip_size = 383842695;

struct Catalog {
    fs::path root = fs::path(g_get_user_data_dir()) / "gamestation" / "snes-1.0.0";
    GtkProgressBar* progress{};
    GtkLabel* status{};
    GtkWidget* retry{};
    GtkSearchEntry* search{};
    GtkFlowBox* games{};
    std::atomic<double> fraction{0};
    std::atomic<bool> extracting{false};
    bool running = false;
    guint timer = 0;

    ~Catalog() {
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
    for (guint i = 0; i < json_array_get_length(list); ++i) {
        auto* game = json_array_get_object_element(list, i);
        if (!game) continue;
        const char* title = json_object_get_string_member_with_default(game, "titulo", "");
        const char* description = json_object_get_string_member_with_default(game, "descricao", "");
        fs::path cover = json_object_get_string_member_with_default(game, "capa", "");
        auto* card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
        gtk_widget_set_size_request(card, 168, -1);
        if (safe_path(cover)) {
            auto* picture = gtk_picture_new_for_filename((catalog.root / cover).c_str());
            gtk_widget_set_size_request(picture, 168, 115);
            gtk_picture_set_content_fit(GTK_PICTURE(picture), GTK_CONTENT_FIT_CONTAIN);
            gtk_box_append(GTK_BOX(card), picture);
        }
        auto* label = gtk_label_new(title);
        gtk_label_set_wrap(GTK_LABEL(label), true);
        gtk_label_set_max_width_chars(GTK_LABEL(label), 22);
        gtk_box_append(GTK_BOX(card), label);
        gtk_widget_set_tooltip_text(card, description);
        gtk_flow_box_append(catalog.games, card);
        auto* child = gtk_widget_get_parent(card);
        g_object_set_data_full(G_OBJECT(child), "title", g_utf8_casefold(title, -1), g_free);
    }
    gtk_flow_box_invalidate_filter(catalog.games);
    auto status = std::to_string(json_array_get_length(list)) + " jogos SNES disponíveis offline";
    gtk_label_set_text(catalog.status, status.c_str());
    gtk_widget_set_visible(GTK_WIDGET(catalog.search), true);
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

GtkWidget* create_catalog_page() {
    auto* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    auto* catalog = new Catalog;
    g_object_set_data_full(G_OBJECT(page), "catalog", catalog, [](gpointer data) {
        delete static_cast<Catalog*>(data);
    });
    gtk_widget_set_margin_start(page, 16);
    gtk_widget_set_margin_end(page, 16);
    gtk_widget_set_margin_top(page, 12);
    catalog->status = GTK_LABEL(gtk_label_new(""));
    gtk_label_set_wrap(catalog->status, true);
    gtk_box_append(GTK_BOX(page), GTK_WIDGET(catalog->status));
    catalog->progress = GTK_PROGRESS_BAR(gtk_progress_bar_new());
    gtk_progress_bar_set_show_text(catalog->progress, true);
    gtk_box_append(GTK_BOX(page), GTK_WIDGET(catalog->progress));
    gtk_widget_set_visible(GTK_WIDGET(catalog->progress), false);
    catalog->retry = gtk_button_new_with_label("Tentar novamente");
    gtk_box_append(GTK_BOX(page), catalog->retry);
    gtk_widget_set_visible(catalog->retry, false);
    g_signal_connect_swapped(catalog->retry, "clicked", G_CALLBACK(begin), page);
    catalog->search = GTK_SEARCH_ENTRY(gtk_search_entry_new());
    g_object_set(catalog->search, "placeholder-text", "Buscar jogo", nullptr);
    gtk_box_append(GTK_BOX(page), GTK_WIDGET(catalog->search));
    gtk_widget_set_visible(GTK_WIDGET(catalog->search), false);
    auto* scroll = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(scroll, true);
    gtk_box_append(GTK_BOX(page), scroll);
    catalog->games = GTK_FLOW_BOX(gtk_flow_box_new());
    gtk_flow_box_set_selection_mode(catalog->games, GTK_SELECTION_NONE);
    gtk_flow_box_set_min_children_per_line(catalog->games, 1);
    gtk_flow_box_set_column_spacing(catalog->games, 12);
    gtk_flow_box_set_row_spacing(catalog->games, 12);
    gtk_widget_set_valign(GTK_WIDGET(catalog->games), GTK_ALIGN_START);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), GTK_WIDGET(catalog->games));
    gtk_flow_box_set_filter_func(catalog->games, [](GtkFlowBoxChild* child, gpointer data) -> gboolean {
        auto& value = *static_cast<Catalog*>(data);
        const auto* title = static_cast<const char*>(g_object_get_data(G_OBJECT(child), "title"));
        auto* query = g_utf8_casefold(gtk_editable_get_text(GTK_EDITABLE(value.search)), -1);
        bool match = !*query || (title && g_strstr_len(title, -1, query));
        g_free(query);
        return match;
    }, catalog, nullptr);
    g_signal_connect_swapped(catalog->search, "search-changed", G_CALLBACK(gtk_flow_box_invalidate_filter), catalog->games);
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
