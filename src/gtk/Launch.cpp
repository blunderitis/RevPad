#include "Launch.h"
#include "../OnlineHelp.h"
#include <cstdint>
#include <string_view>
#include "ScintillaTypes.h"
#include "ScintillaCall.h"
#include <map>

void openOnlineHelp(GtkWindow* parent)
{
    if (gtk_show_uri_on_window(parent, OnlineHelpUrl, GDK_CURRENT_TIME, nullptr))
        return;

    auto* dialog = gtk_message_dialog_new(parent, GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR,
        GTK_BUTTONS_CLOSE, "Could not open the default browser.");
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s", OnlineHelpUrl);
    gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
}

void configureLaunchers(GtkWindow* parent)
{
    auto commands = Preferences::get().launchCommands();
    auto* dialog = gtk_dialog_new_with_buttons("Custom Commands", parent, GTK_DIALOG_MODAL,
        "_Cancel", GTK_RESPONSE_CANCEL, "_Apply", GTK_RESPONSE_ACCEPT, nullptr);
    auto* grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 5);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
    gtk_container_set_border_width(GTK_CONTAINER(grid), 10);
    gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), grid);
    gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Slot"), 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Name"), 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Command and arguments"), 2, 0, 1, 1);
    std::array<GtkEntry*, 10> names{}, entries{};
    for (size_t i = 0; i < commands.size(); ++i)
    {
        auto slot = std::to_string(i);
        gtk_grid_attach(GTK_GRID(grid), gtk_label_new(slot.c_str()), 0, i + 1, 1, 1);
        names[i] = GTK_ENTRY(gtk_entry_new());
        entries[i] = GTK_ENTRY(gtk_entry_new());
        gtk_entry_set_width_chars(entries[i], 44);
        gtk_entry_set_text(names[i], commands[i].label.c_str());
        gtk_entry_set_text(entries[i], commands[i].command.c_str());
        gtk_grid_attach(GTK_GRID(grid), GTK_WIDGET(names[i]), 1, i + 1, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), GTK_WIDGET(entries[i]), 2, i + 1, 1, 1);
    }
    auto* hint = gtk_label_new("Quote arguments containing spaces. Available substitutions include $(TAB_PATH), $(TAB_DIR), "
                               "$(TAB_NAME), $(TAB_EXT), $(LINE), $(POS), $(SEL_TEXT), and $(SEL_TEXT_ESCAPED).");
    gtk_label_set_line_wrap(GTK_LABEL(hint), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(hint), 75);
    gtk_grid_attach(GTK_GRID(grid), hint, 0, 11, 3, 1);
    gtk_widget_show_all(dialog);
    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT)
    {
        for (size_t i = 0; i < commands.size(); ++i)
            commands[i] = {gtk_entry_get_text(names[i]), gtk_entry_get_text(entries[i])};
        Preferences::get().setLaunchCommands(commands);
    }
    gtk_widget_destroy(dialog);
}

void populateLaunchMenu(GMenu* menu)
{
    g_menu_remove_all(menu);
    g_menu_append(menu, "Open File Manager", "win.launch-manager");
    g_menu_append(menu, "Open Terminal", "win.launch-terminal");
    g_menu_append(menu, "Scheme Console", "win.scheme-console");
    g_menu_append(menu, "Run Scheme Program", "win.scheme-run");
    auto commands = Preferences::get().launchCommands();
    for (size_t i = 0; i < commands.size(); ++i)
    {
        if (commands[i].command.empty())
            continue;
        auto slot = std::to_string(i);
        auto label = commands[i].label.empty() ? "Custom Command " + slot : commands[i].label;
        g_menu_append(menu, label.c_str(), ("win.launch-" + slot).c_str());
    }
    g_menu_append(menu, "Configure Custom Commands", "win.configure-launch");
}

void launchTool(GtkWindow* parent, const std::string& action, const std::string& command,
                const std::filesystem::path& file, const std::filesystem::path& directory, Scintilla::ScintillaCall& editor)
{
    GError* error = nullptr;
    if (action == "launch-manager")
    {
        auto* uri = g_filename_to_uri(directory.c_str(), nullptr, &error);
        if (uri)
            gtk_show_uri_on_window(parent, uri, GDK_CURRENT_TIME, &error);
        g_free(uri);
    }
    else
    {
        std::vector<std::string> arguments;
        if (action == "launch-terminal")
        {
#ifdef __APPLE__
            arguments = {"/usr/bin/open", "-a", "Terminal", directory.string()};
#else
            for (auto program : {"xdg-terminal-exec", "x-terminal-emulator", "gnome-terminal", "konsole", "xfce4-terminal", "xterm"})
            {
                auto* executable = g_find_program_in_path(program);
                if (executable)
                {
                    arguments.emplace_back(executable);
                    g_free(executable);
                    break;
                }
            }
            if (arguments.empty())
                g_set_error_literal(&error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "Could not find a terminal emulator.");
#endif
        }
        else
        {
            gchar** argv = nullptr;
            if (g_shell_parse_argv(command.c_str(), nullptr, &argv, &error))
            {
                auto pos = editor.CurrentPos();
                auto start = editor.SelectionStart(), end = editor.SelectionEnd();
                if (start == end)
                {
                    start = editor.WordStartPosition(pos, true);
                    end = editor.WordEndPosition(pos, true);
                }
                auto selection = editor.StringOfRange({start, end});
                auto* escaped = g_uri_escape_string(selection.c_str(), nullptr, FALSE);
                auto ext = file.extension().string();
                const std::map<std::string, std::string> values = {
                    {"TAB_PATH", file.string()}, {"TAB_DIR", file.parent_path().string()}, {"TAB_NAME", file.stem().string()},
                    {"TAB_EXT", ext.empty() ? ext : ext.substr(1)}, {"LINE", std::to_string(editor.LineFromPosition(pos))},
                    {"POS", std::to_string(pos)}, {"SEL_TEXT", selection}, {"SEL_TEXT_ESCAPED", escaped}};
                g_free(escaped);
                for (auto** arg = argv; *arg; ++arg)
                {
                    std::string value(*arg);
                    size_t offset = 0;
                    while ((offset = value.find("$(", offset)) != value.npos)
                    {
                        auto last = value.find(')', offset + 2);
                        if (last == value.npos)
                            break;
                        auto it = values.find(value.substr(offset + 2, last - offset - 2));
                        if (it == values.end())
                            offset += 2;
                        else
                        {
                            value.replace(offset, last - offset + 1, it->second);
                            offset += it->second.size();
                        }
                    }
                    arguments.push_back(std::move(value));
                }
                g_strfreev(argv);
            }
        }
        if (!arguments.empty())
        {
            std::vector<const gchar*> argv;
            for (const auto& arg : arguments)
                argv.push_back(arg.c_str());
            argv.push_back(nullptr);
            auto* launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_NONE);
            g_subprocess_launcher_set_cwd(launcher, directory.c_str());
            auto* process = g_subprocess_launcher_spawnv(launcher, argv.data(), &error);
            g_clear_object(&process);
            g_object_unref(launcher);
        }
    }
    if (error)
    {
        auto* dialog = gtk_message_dialog_new(parent, GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR,
            GTK_BUTTONS_CLOSE, "%s", error->message);
        gtk_dialog_run(GTK_DIALOG(dialog));
        gtk_widget_destroy(dialog);
        g_error_free(error);
    }
}
