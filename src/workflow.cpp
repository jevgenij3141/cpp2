#include "window.h"
#include "language.h"
#include "widgets.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStandardPaths>
#ifdef Q_OS_WIN
#include <windows.h>
#include <shellapi.h>
#endif

using namespace widgets;

namespace {
void emptyList(GtkWidget *widget) {
    while (auto *child = gtk_widget_get_first_child(widget)) gtk_list_box_remove(GTK_LIST_BOX(widget), child);
}

bool ensureCMakeQuery(const QString &path) {
    if (QFileInfo(path).isFile()) return true;
    QFile query(path);
    return query.open(QIODevice::WriteOnly | QIODevice::NewOnly);
}

QJsonObject readJson(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

QStringList cmakeExecutables(const QString &directory) {
    QDir reply(QDir(directory).filePath(".cmake/api/v1/reply"));
    const auto indexes = reply.entryList({"index-*.json"}, QDir::Files, QDir::Name | QDir::Reversed);
    if (indexes.isEmpty()) return {};
    const auto index = readJson(reply.filePath(indexes.first()));
    const auto modelName = index["reply"].toObject()["codemodel-v2"].toObject()["jsonFile"].toString();
    const auto model = readJson(reply.filePath(modelName));
    QStringList executables;
    for (const auto configuration : model["configurations"].toArray()) {
        const auto config = configuration.toObject();
        const auto name = config["name"].toString();
        if (!name.isEmpty() && name != "Debug") continue;
        for (const auto metadata : config["targets"].toArray()) {
            const auto target = readJson(reply.filePath(metadata.toObject()["jsonFile"].toString()));
            if (target["type"].toString() != "EXECUTABLE") continue;
            for (const auto artifact : target["artifacts"].toArray()) {
                const auto path = artifact.toObject()["path"].toString();
                const QFileInfo file(QDir(directory).absoluteFilePath(path));
                if (file.isFile() && file.isExecutable()) executables.append(file.absoluteFilePath());
            }
        }
    }
    executables.removeDuplicates();
    executables.sort();
    return executables;
}
}

BuildPlan Window::buildPlan() const {
    BuildPlan plan;
    plan.directory = project_;
    const QDir directory(project_);
    if (!options_.executable.isEmpty()) plan.executable = directory.absoluteFilePath(options_.executable);
    if (!options_.command.isEmpty()) {
#ifdef Q_OS_WIN
        plan.commands.append({qEnvironmentVariable("ComSpec", "cmd.exe"), {}});
        plan.nativeArguments = "/d /s /c \"" + options_.command + '"';
#else
        plan.commands.append({"/bin/sh", {"-c", options_.command}});
#endif
    } else if (directory.exists("CMakeLists.txt")) {
        const auto build = directory.filePath(".classic-build/cmake");
        auto configure = cmakeConfigureArguments(project_, build);
        configure += {"-DCMAKE_EXPORT_COMPILE_COMMANDS=ON", "-DCMAKE_COLOR_DIAGNOSTICS=OFF"};
        plan.commands.append({"cmake", configure});
        plan.commands.append({"cmake", {"--build", build, "--config", "Debug", "--parallel"}});
    } else {
        auto *editor = current();
        if (!editor || !isTranslationUnit(editor->path)) return plan;
        const auto build = directory.filePath(".classic-build");
        if (plan.executable.isEmpty()) {
            const auto info = QFileInfo(editor->path);
            const auto token = QCryptographicHash::hash(editor->path.toUtf8(), QCryptographicHash::Sha256).toHex().first(8);
            plan.executable = QDir(build).filePath(info.completeBaseName() + '-' + QString::fromLatin1(token));
#ifdef Q_OS_WIN
            plan.executable += ".exe";
#endif
        }
        const bool c = QFileInfo(editor->path).suffix().toLower() == "c";
        plan.commands.append({c ? QString("gcc") : options_.compiler, {c ? QString("-std=c17") : "-std=" + options_.standard,
            "-g", "-O0", "-Wall", "-Wextra", "-fdiagnostics-color=never", editor->path, "-o", plan.executable}});
    }
    return plan;
}

void Window::build(Launch launch) {
    if (launch == Launch::Debug && debugger_.state() == Debugger::State::Paused) { debugger_.resume(); return; }
    if (builder_.busy() || program_.running() || debugger_.state() != Debugger::State::Idle) return;
    if (auto *editor = current(); editor && languageForPath(editor->path) == Language::Php) {
        const auto script = editor->path;
        if (!saveAll()) return;
        if (launch != Launch::None) {
            startProgram(launch, script);
            return;
        }
        const auto php = QStandardPaths::findExecutable("php");
        if (php.isEmpty()) {
            notice("Install PHP CLI and make php available on PATH.");
            return;
        }
        buildDirectory_ = project_;
        pendingLaunch_ = Launch::None;
        BuildPlan plan;
        plan.directory = project_;
        plan.commands.append({php, {"-d", "xdebug.start_with_request=no", "-l", script}});
        showPanel(PanelId::Output, true);
        gtk_notebook_set_current_page(GTK_NOTEBOOK(outputTabs_), 0);
        gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(log_)), "", 0);
        builder_.start(plan);
        updateActions();
        updateStatus();
        return;
    }
    const auto startupForm = projectValue("project/startupForm").toString();
    if (launch == Launch::Run && !startupForm.isEmpty()) {
        runForm(QDir(project_).filePath(startupForm));
        return;
    }
    auto plan = buildPlan();
    if (plan.commands.isEmpty()) {
        notice("Open a CMake project, select a C++ source file, or set a custom build command.");
        return;
    }
    if (launch != Launch::None && !options_.command.isEmpty() && plan.executable.isEmpty()) {
        notice("Set the executable path in Project Settings to run a custom build.");
        return;
    }
    if (launch == Launch::Debug && QStandardPaths::findExecutable("gdb").isEmpty()) {
        notice("Install GDB and make it available on PATH to start debugging.");
        return;
    }
    if (!saveAll()) return;
    if (options_.command.isEmpty()) {
        buildDirectory_ = QDir(project_).filePath(".classic-build");
        if (!QDir().mkpath(buildDirectory_)) {
            notice("Could not create the build directory: " + buildDirectory_);
            return;
        }
        if (QFileInfo::exists(QDir(project_).filePath("CMakeLists.txt"))) {
            buildDirectory_ = QDir(buildDirectory_).filePath("cmake");
            const auto query = QDir(buildDirectory_).filePath(".cmake/api/v1/query");
            if (!QDir().mkpath(query) || !ensureCMakeQuery(QDir(query).filePath("codemodel-v2"))) {
                notice("Could not prepare the CMake target query in " + buildDirectory_);
                return;
            }
        }
    } else buildDirectory_ = project_;
    pendingLaunch_ = launch;
    showPanel(PanelId::Output, true);
    gtk_notebook_set_current_page(GTK_NOTEBOOK(outputTabs_), 0);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(log_)), "", 0);
    appendLog("Building in " + project_ + "\n\n");
    builder_.start(plan);
    updateActions();
    updateStatus();
}

void Window::buildCompleted(bool ok, QString binary) {
    if (closing_) return;
    completion_.configure(project_, options_.standard);
    const auto launch = pendingLaunch_;
    pendingLaunch_ = Launch::None;
    updateActions();
    updateStatus();
    if (!ok || launch == Launch::None) return;
    if (!binary.isEmpty()) { startProgram(launch, binary); return; }
    const auto executables = cmakeExecutables(buildDirectory_);
    if (executables.isEmpty()) {
        notice("The build succeeded without an executable target. Set Executable path in Project Settings if the binary is produced separately.");
        return;
    }
    if (executables.size() == 1) { startProgram(launch, executables.first()); return; }
    auto *list = gtk_string_list_new(nullptr);
    for (const auto &path : executables)
        gtk_string_list_append(list, QDir(buildDirectory_).relativeFilePath(path).toUtf8().constData());
    auto *choices = gtk_drop_down_new(G_LIST_MODEL(list), nullptr);
    modal(GTK_WINDOW(window_), "Choose Executable", choices, {{"_Cancel", GTK_RESPONSE_CANCEL},
        {"_Launch", GTK_RESPONSE_ACCEPT}}, [this, launch, choices, executables](int response) {
        if (response != GTK_RESPONSE_ACCEPT) return;
        const auto index = gtk_drop_down_get_selected(GTK_DROP_DOWN(choices));
        if (index < static_cast<guint>(executables.size())) startProgram(launch, executables.at(index));
    }, 350);
}

void Window::startProgram(Launch launch, const QString &binary) {
    const QFileInfo executable(binary);
    const bool phpScript = launch != Launch::Form && languageForPath(binary) == Language::Php;
    if (!executable.isFile() || (!phpScript && !executable.isExecutable())) {
        notice("The executable could not be opened: " + binary);
        return;
    }
    QStringList args;
    if (launch != Launch::Form && !options_.arguments.isEmpty()) {
#ifdef Q_OS_WIN
        const auto commandLine = (QStringLiteral("classic-cpp.exe ") + options_.arguments).toStdWString();
        int count = 0;
        auto **values = CommandLineToArgvW(commandLine.c_str(), &count);
        if (!values) {
            notice("Could not read the Windows program arguments.");
            return;
        }
        for (int i = 1; i < count; ++i) args.append(QString::fromWCharArray(values[i]));
        LocalFree(values);
#else
        GError *error = nullptr;
        char **values = nullptr;
        int count = 0;
        if (!g_shell_parse_argv(options_.arguments.toUtf8().constData(), &count, &values, &error)) {
            notice("Invalid program arguments: " + QString::fromUtf8(error->message));
            g_error_free(error);
            return;
        }
        for (int i = 0; i < count; ++i) args.append(QString::fromUtf8(values[i]));
        g_strfreev(values);
#endif
    }
    showPanel(PanelId::Output, true);
    gtk_notebook_set_current_page(GTK_NOTEBOOK(outputTabs_), phpScript && launch == Launch::Debug ? 0 : 2);
    appendLog((launch == Launch::Debug ? QString("Debugging ") : QString("Running ")) + binary + '\n');
    if (phpScript) {
        const auto php = QStandardPaths::findExecutable("php");
        if (php.isEmpty()) {
            notice("Install PHP CLI and make php available on PATH.");
            return;
        }
        if (launch == Launch::Debug) {
            updateBreakpoints();
            debugger_.startPhp(php, binary, project_, args);
            executionActive_ = debugger_.phpActive();
            showPanel(PanelId::Debugger, true);
        } else {
            const QStringList command{"-d", "xdebug.start_with_request=no", "-f", binary, "--"};
            if (!program_.launch(project_, php, command + args)) notice("Could not start PHP in the program terminal.");
        }
    } else if (launch != Launch::Debug) {
        if (!program_.launch(project_, binary, args)) notice("Could not start a program terminal.");
    } else {
#ifdef Q_OS_WIN
        program_.stop();
        appendLog("GDB opens the program in a separate console on Windows.\n");
        const QString tty;
#else
        const auto tty = program_.openDebuggerConsole();
        if (tty.isEmpty()) { notice("Could not open the debugger's pseudoterminal."); return; }
#endif
        updateBreakpoints();
        executionActive_ = true;
        debugger_.start(binary, project_, args, tty);
        showPanel(PanelId::Debugger, true);
    }
    updateStatus();
    updateActions();
}

void Window::appendLog(const QString &text) {
    if (closing_) return;
    auto *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(log_));
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(buffer, &end);
    gtk_text_buffer_insert(buffer, &end, text.toUtf8().constData(), -1);
    if (gtk_text_buffer_get_line_count(buffer) > 12000) {
        GtkTextIter start, cut;
        gtk_text_buffer_get_start_iter(buffer, &start);
        gtk_text_buffer_get_iter_at_line(buffer, &cut, 1000);
        gtk_text_buffer_delete(buffer, &start, &cut);
        gtk_text_buffer_get_end_iter(buffer, &end);
    }
    gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(log_), &end, 0, FALSE, 0, 0);
}

void Window::jumpToDiagnostic(int line) {
    auto *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(log_));
    GtkTextIter start;
    gtk_text_buffer_get_iter_at_line(buffer, &start, line);
    auto end = start;
    gtk_text_iter_forward_to_line_end(&end);
    auto *raw = gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
    const auto text = QString::fromUtf8(raw);
    g_free(raw);
    static const QRegularExpression location(R"(^(.+?):(\d+)(?::(\d+))?(?::|$))");
    static const QRegularExpression phpLocation(R"(\bin (.+) on line (\d+)\b)");
    auto match = location.match(text);
    if (!match.hasMatch()) match = phpLocation.match(text);
    if (!match.hasMatch()) return;
    auto path = match.captured(1).trimmed();
    if (QDir::isRelativePath(path)) {
        if (QFileInfo::exists(QDir(project_).filePath(path))) path = QDir(project_).filePath(path);
        else path = QDir(buildDirectory_).filePath(path);
    }
    if (auto *editor = openFile(path))
        editor->goTo(match.captured(2).toInt(), qMax(1, match.captured(3).toInt()));
}

void Window::showVariables(const QVariantList &variables) {
    emptyList(variables_);
    if (variables.isEmpty()) {
        gtk_list_box_append(GTK_LIST_BOX(variables_), label(
            debugger_.state() == Debugger::State::Paused ? "No locals in this frame" : "Values appear when paused", "dim-label"));
    }
    for (const auto &variable : variables) {
        const auto data = variable.toMap();
        auto *row = box(GTK_ORIENTATION_HORIZONTAL);
        const auto value = data.value("value").toString();
        auto *name = label(data.value("name").toString());
        auto *cell = label(value);
        gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
        gtk_label_set_ellipsize(GTK_LABEL(cell), PANGO_ELLIPSIZE_END);
        gtk_widget_set_size_request(name, 112, -1);
        gtk_widget_set_hexpand(cell, TRUE);
        gtk_widget_set_tooltip_text(cell, value.toUtf8().constData());
        append(row, name);
        append(row, cell);
        gtk_list_box_append(GTK_LIST_BOX(variables_), row);
    }
    refreshWatches();
}

void Window::showStack(const QVariantList &frames) {
    emptyList(stack_);
    if (frames.isEmpty()) gtk_list_box_append(GTK_LIST_BOX(stack_), label("No active frames", "dim-label"));
    for (const auto &frame : frames) {
        const auto data = frame.toMap();
        auto *row = gtk_list_box_row_new();
        const auto function = data.value("func").toString();
        const auto file = data.value("file").toString();
        const auto line = data.value("line").toString();
        const int level = data.value("level").toInt();
        auto *caption = label(QString("#%1  %2%3").arg(level).arg(function, file.isEmpty() ? QString{} : "  ·  " + QFileInfo(file).fileName() + ':' + line));
        gtk_label_set_ellipsize(GTK_LABEL(caption), PANGO_ELLIPSIZE_END);
        gtk_widget_set_tooltip_text(caption, (function + "  " + file + ':' + line).toUtf8().constData());
        g_object_set_data(G_OBJECT(row), "frame-level", GINT_TO_POINTER(level + 1));
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), caption);
        gtk_list_box_append(GTK_LIST_BOX(stack_), row);
    }
}

void Window::selectLocation(const QString &file, int line) {
    if (closing_) return;
    for (auto &editor : editors_) editor->setExecutionLine(0);
    if (file.isEmpty() || line < 1) return;
    const auto resolved = QDir(project_).absoluteFilePath(file);
    if (!QFileInfo(resolved).isFile()) return;
    if (auto *editor = openFile(resolved)) {
        editor->setExecutionLine(line);
        editor->goTo(line);
    }
}

void Window::addWatch() {
    promptEntry(GTK_WINDOW(window_), "Add Watch", "Enter a GDB expression", {}, [this](const QString &expression) {
        const auto trimmed = expression.trimmed();
        if (trimmed.isEmpty() || watches_.contains(trimmed)) return;
        watches_.append(trimmed);
        setProjectValue("project/watches", watches_);
        refreshWatches();
        showPanel(PanelId::Debugger, true);
    });
}

void Window::refreshWatches() {
    if (!watchList_) return;
    const auto version = ++watchVersion_;
    emptyList(watchList_);
    if (watches_.isEmpty()) gtk_list_box_append(GTK_LIST_BOX(watchList_), label("No watch expressions", "dim-label"));
    for (const auto &expression : watches_) {
        auto *row = label(expression + "  =  —");
        gtk_label_set_ellipsize(GTK_LABEL(row), PANGO_ELLIPSIZE_END);
        gtk_list_box_append(GTK_LIST_BOX(watchList_), row);
        if (debugger_.state() == Debugger::State::Paused) {
            debugger_.evaluate(expression, [this, expression, version, row](const QString &value) {
                if (version != watchVersion_ || closing_) return;
                const auto text = expression + "  =  " + (value.isEmpty() ? "—" : value);
                setText(row, text);
                gtk_widget_set_tooltip_text(row, text.toUtf8().constData());
            });
        }
    }
}

