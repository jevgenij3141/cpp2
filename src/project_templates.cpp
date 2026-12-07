#include "window.h"
#include "widgets.h"

#include <array>

namespace {
enum class Backend { Console, OpenGL, Vulkan, Web };
enum class Level { Starter, Triangle, Game };

struct ProjectTemplate {
    Backend backend;
    Level level;
    const char *name;
    const char *target;
    const char *description;
    const char *entry = "main.cpp";
    const char *companion = nullptr;
};

constexpr std::array catalog{
    ProjectTemplate{Backend::Console, Level::Starter, "C++ Console", "cpp-console",
        "A C++20 main function and a small example ready for GDB."},
    ProjectTemplate{Backend::OpenGL, Level::Starter, "OpenGL Starter", "opengl-starter",
        "Create a window and an OpenGL context, then clear the screen. Uses SDL3."},
    ProjectTemplate{Backend::OpenGL, Level::Triangle, "Interactive Triangle", "opengl-triangle",
        "A color-interpolated triangle with GLSL and keyboard rotation. Uses SDL3 and GLEW."},
    ProjectTemplate{Backend::OpenGL, Level::Game, "Ridge Run", "opengl-ridge-run",
        "A first-person 3D checkpoint race with procedural terrain. Uses SDL3 and GLEW."},
    ProjectTemplate{Backend::Vulkan, Level::Starter, "Vulkan Starter", "vulkan-starter",
        "Create a Vulkan instance and list physical devices directly with the Vulkan API."},
    ProjectTemplate{Backend::Vulkan, Level::Triangle, "Interactive Triangle", "vulkan-triangle",
        "A rotating triangle with SPIR-V shaders and SDL3 GPU on its Vulkan backend."},
    ProjectTemplate{Backend::Vulkan, Level::Game, "Ridge Run", "vulkan-ridge-run",
        "The 3D checkpoint race rendered with SPIR-V shaders on the SDL3 Vulkan backend."},
    ProjectTemplate{Backend::Web, Level::Starter, "PHP", "php",
        "A PHP page ready for the local development server and Xdebug.", "index.php"},
    ProjectTemplate{Backend::Web, Level::Starter, "JavaScript", "javascript",
        "An HTML page with a JavaScript file and an interactive counter.", "app.js", "index.html"},
    ProjectTemplate{Backend::Web, Level::Starter, "HTML", "html",
        "A static HTML page you can open directly in a browser.", "index.html"},
};

QByteArray resource(const QByteArray &name) {
    const auto path = QByteArray("/org/classiccpp/templates/") + name;
    auto *bytes = g_resources_lookup_data(path.constData(), G_RESOURCE_LOOKUP_FLAGS_NONE, nullptr);
    if (!bytes) return {};
    gsize size = 0;
    const auto *data = static_cast<const char *>(g_bytes_get_data(bytes, &size));
    const QByteArray result(data, size);
    g_bytes_unref(bytes);
    return result;
}

QMap<QString, QByteArray> filesFor(const ProjectTemplate &spec) {
    if (spec.backend == Backend::Web) {
        const auto prefix = "web/" + QByteArray(spec.target) + '/';
        QMap<QString, QByteArray> files{{spec.entry, resource(prefix + spec.entry)}};
        if (spec.companion) files.insert(spec.companion, resource(prefix + spec.companion));
        QByteArray readme = "# " + QByteArray(spec.name) + "\n\n" + spec.description + "\n\n";
        if (QByteArray(spec.entry) == "index.php") {
            readme += "From this folder, run `php -S 127.0.0.1:8000` and open "
                "http://127.0.0.1:8000/ in your browser.\n";
        } else {
            readme += "Open `index.html` in your browser.\n";
        }
        files.insert("README.md", readme);
        return files;
    }

    const QByteArray target(spec.target);
    const bool graphics = spec.level != Level::Starter;
    QMap<QString, QByteArray> files;
    QByteArray cmake = "cmake_minimum_required(VERSION 3.21)\n"
        "project(" + target + " LANGUAGES CXX)\n"
        "set(CMAKE_CXX_STANDARD 20)\nset(CMAKE_CXX_STANDARD_REQUIRED ON)\nset(CMAKE_CXX_EXTENSIONS OFF)\n"
        "add_executable(" + target + " main.cpp" + (graphics ? " renderer.cpp" : "") + ")\n";
    QByteArray dependencies = "CMake and a C++20 compiler.";
    if (spec.backend == Backend::Console) {
        files["main.cpp"] = resource("console.cpp");
    } else if (spec.backend == Backend::Vulkan && !graphics) {
        files["main.cpp"] = resource("vulkan-min.cpp");
        cmake += "find_package(Vulkan REQUIRED)\ntarget_link_libraries(" + target + " PRIVATE Vulkan::Vulkan)\n";
        dependencies = "CMake, a C++20 compiler, Vulkan headers, loader and a Vulkan driver.";
    } else {
        cmake += "find_package(SDL3 3.2 REQUIRED CONFIG)\ntarget_link_libraries(" + target + " PRIVATE SDL3::SDL3)\n";
        dependencies = "CMake, a C++20 compiler and SDL3 development files.";
        if (spec.backend == Backend::OpenGL) {
            cmake += "find_package(OpenGL REQUIRED)\ntarget_link_libraries(" + target + " PRIVATE OpenGL::GL)\n";
            dependencies += " OpenGL development files and a graphics driver.";
            if (graphics) {
                cmake += "find_package(GLEW REQUIRED)\ntarget_link_libraries(" + target + " PRIVATE GLEW::GLEW)\n"
                    "foreach(shader scene.vert scene.frag)\n"
                    "    configure_file(${shader} ${CMAKE_CURRENT_BINARY_DIR}/${shader} COPYONLY)\n"
                    "endforeach()\n";
                dependencies += " GLEW and an OpenGL 3.3-capable driver.";
            } else files["main.cpp"] = resource("opengl-min.cpp");
        } else {
            cmake += "find_program(GLSLC glslc REQUIRED)\n"
                "set(shader_defines -DVULKAN_BACKEND=1)\n";
            if (spec.level == Level::Game) cmake += "list(APPEND shader_defines -DRIDGE_RUN=1)\n";
            cmake += "foreach(shader scene.vert scene.frag)\n"
                "    set(source ${CMAKE_CURRENT_SOURCE_DIR}/${shader})\n"
                "    set(output ${CMAKE_CURRENT_BINARY_DIR}/${shader}.spv)\n"
                "    add_custom_command(OUTPUT ${output}\n"
                "        COMMAND ${GLSLC} -std=450core ${shader_defines} ${source} -o ${output}\n"
                "        DEPENDS ${source} VERBATIM)\n"
                "    list(APPEND shaders ${output})\n"
                "endforeach()\n"
                "add_custom_target(compile-shaders DEPENDS ${shaders})\n"
                "add_dependencies(" + target + " compile-shaders)\n";
            dependencies += " glslc and a Vulkan driver compatible with SDL_GPU.";
        }
        if (graphics) {
            cmake += "set_target_properties(" + target + " PROPERTIES RUNTIME_OUTPUT_DIRECTORY \"$<1:${CMAKE_CURRENT_BINARY_DIR}>\")\n";
            if (spec.level == Level::Game) cmake += "target_compile_definitions(" + target + " PRIVATE RIDGE_RUN=1)\n";
            files["main.cpp"] = resource("graphics-main.cpp");
            files["graphics.h"] = resource("graphics.h");
            files["renderer.cpp"] = resource(spec.backend == Backend::OpenGL ? "opengl-renderer.cpp" : "vulkan-renderer.cpp");
            files["scene.vert"] = resource("scene.vert");
            files["scene.frag"] = resource("scene.frag");
        }
    }
    files["CMakeLists.txt"] = cmake;
    QByteArray readme = "# " + QByteArray(spec.name) + "\n\n" + spec.description +
        "\n\nDependencies: " + dependencies + "\n\nBuild and run in Visual CPP2 with Ctrl+F5, or from a terminal:\n"
        "\n```sh\ncmake -S . -B build\ncmake --build build\n./build/" + target + "\n```\n";
    if (spec.level == Level::Game) readme += "\nPass at least 6 of 8 checkpoints in 33 seconds. Steer with A/D or the arrow keys, accelerate with W/Up and brake with S/Down. The title bar shows the score and time. R restarts and Escape exits.\n";
    if (spec.level == Level::Triangle) readme += "\nUse Left/Right to change the rotation and Escape to exit.\n";
    files["README.md"] = readme;
    return files;
}
}

void Window::newProject() {
    using namespace widgets;
    auto *tabs = gtk_notebook_new();
    gtk_widget_set_size_request(tabs, 520, 325);
    const std::array names{"C++", "OpenGL", "Vulkan", "Web"};
    std::array<GtkWidget *, names.size()> lists{};
    for (size_t i = 0; i < lists.size(); ++i) {
        lists[i] = gtk_list_box_new();
        auto *selection = GTK_LIST_BOX(lists[i]);
        gtk_list_box_set_selection_mode(selection, GTK_SELECTION_BROWSE);
        auto *container = scroll(lists[i]);
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(container), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
        gtk_notebook_append_page(GTK_NOTEBOOK(tabs), container, label(names[i]));
        for (size_t index = 0; index < catalog.size(); ++index) {
            const auto &spec = catalog[index];
            if (static_cast<size_t>(spec.backend) != i) continue;
            auto *row = gtk_list_box_row_new();
            auto *content = box(GTK_ORIENTATION_VERTICAL, 4);
            margins(content, 10);
            append(content, label(spec.name, "heading"));
            auto *description = label(spec.description, "dim-label");
            gtk_label_set_wrap(GTK_LABEL(description), TRUE);
            append(content, description);
            gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), content);
            g_object_set_data(G_OBJECT(row), "project-template", GSIZE_TO_POINTER(index + 1));
            gtk_list_box_append(selection, row);
        }
        gtk_list_box_select_row(selection, gtk_list_box_get_row_at_index(selection, 0));
    }
    modal(GTK_WINDOW(window_), "New Project", tabs, {{"_Cancel", GTK_RESPONSE_CANCEL}, {"_Next…", GTK_RESPONSE_ACCEPT}},
          [this, tabs, lists](int response) {
        if (response != GTK_RESPONSE_ACCEPT) return;
        const auto index = gtk_notebook_get_current_page(GTK_NOTEBOOK(tabs));
        if (index < 0 || static_cast<size_t>(index) >= lists.size()) return;
        auto *row = gtk_list_box_get_selected_row(GTK_LIST_BOX(lists[index]));
        if (!row) return;
        const auto selected = GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(row), "project-template"));
        if (selected == 0 || selected > catalog.size()) return;
        const auto &spec = catalog[selected - 1];
        auto files = filesFor(spec);
        choose(GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER, "Select an Empty Folder for the New Project", {},
               [this, files = std::move(files), entry = QString::fromLatin1(spec.entry)](const QString &path) {
            createProject(path, files, entry);
        });
    });
}
