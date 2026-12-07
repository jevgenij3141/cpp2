#include "terminal.h"

#include <QDir>
#include <QStandardPaths>
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <vector>
#include <windows.h>

namespace {
struct CloseHandleOnExit {
    void operator()(void *handle) const { CloseHandle(handle); }
};
using Handle = std::unique_ptr<void, CloseHandleOnExit>;

QString quoteArgument(const QString &argument) {
    // Keep simple arguments bare for executables such as wsl.exe that parse options from the raw line.
    if (!argument.isEmpty() && std::none_of(argument.cbegin(), argument.cend(),
        [](QChar character) { return character.isSpace() || character == '"'; })) return argument;
    QString quoted = "\"";
    qsizetype slashes = 0;
    for (const auto character : argument) {
        if (character == '\\') {
            ++slashes;
            continue;
        }
        quoted += QString(slashes * (character == '"' ? 2 : 1), '\\');
        if (character == '"') quoted += '\\';
        quoted += character;
        slashes = 0;
    }
    return quoted + QString(slashes * 2, '\\') + '"';
}

bool createInputPipe(Handle &reader, Handle &writer) {
    // ConPTY reads synchronously. The GTK thread submits overlapped writes to the other end.
    static std::atomic_uint sequence = 0;
    const auto name = QStringLiteral("\\\\.\\pipe\\classic-cpp-%1-%2")
        .arg(GetCurrentProcessId()).arg(++sequence).toStdWString();
    const auto server = CreateNamedPipeW(name.c_str(),
        PIPE_ACCESS_OUTBOUND | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, 1, 4096, 4096, 0, nullptr);
    if (server == INVALID_HANDLE_VALUE) return false;
    writer.reset(server);

    const auto client = CreateFileW(name.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (client == INVALID_HANDLE_VALUE) return false;
    reader.reset(client);
    return true;
}

COORD consoleSize(GtkWidget *widget) {
    const auto width = gtk_widget_get_width(widget);
    const auto height = gtk_widget_get_height(widget);
    return {static_cast<short>(width > 0 ? qBound(10, width / 8, 32767) : 80),
            static_cast<short>(height > 0 ? qBound(2, height / 17, 32767) : 24)};
}
}

struct Terminal::Console {
    ~Console() {
        if (writing) {
            CancelIoEx(input.get(), &operation);
            DWORD ignored;
            GetOverlappedResult(input.get(), &operation, &ignored, TRUE);
        }
        if (process && WaitForSingleObject(process.get(), 0) == WAIT_TIMEOUT)
            TerminateProcess(process.get(), 1);
        input.reset();
        // Closing the read end releases ConPTY even if it is waiting to flush its final frame.
        output.reset();
        if (terminal) ClosePseudoConsole(terminal);
    }

    Handle input;
    Handle output;
    Handle process;
    Handle writeEvent;
    HPCON terminal = nullptr;
    OVERLAPPED operation{};
    QByteArray writeBuffer;
    bool writing = false;
    ULONGLONG exitedAt = 0;
};

void Terminal::CloseConsole::operator()(Console *console) const { delete console; }

bool Terminal::running() const { return connected(); }
bool Terminal::connected() const { return bool(console_); }

void Terminal::stop() {
    if (consoleSource_) g_source_remove(consoleSource_);
    consoleSource_ = 0;
    console_.reset();
    resetState();
}

bool Terminal::launch(const QString &directory, const QString &program, const QStringList &arguments) {
    resetDisplay();
    const auto error = [this](const QByteArray &message, DWORD code) {
        append(message + " (Windows error 0x" + QByteArray::number(code, 16) + ")\r\n");
        return false;
    };
    const auto executable = QStandardPaths::findExecutable(program);
    if (executable.isEmpty()) {
        append("Executable not found: " + program.toUtf8() + "\r\n");
        return false;
    }

    std::unique_ptr<Console, CloseConsole> console(new Console);
    Handle inputReader;
    if (!createInputPipe(inputReader, console->input))
        return error("Cannot create terminal input pipe", GetLastError());
    HANDLE outputReader = nullptr;
    HANDLE outputWriter = nullptr;
    if (!CreatePipe(&outputReader, &outputWriter, nullptr, 0))
        return error("Cannot create terminal output pipe", GetLastError());
    console->output.reset(outputReader);
    Handle writer(outputWriter);
    console->writeEvent.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!console->writeEvent) return error("Cannot create terminal I/O event", GetLastError());

    const auto size = consoleSize(root_);
    const auto result = CreatePseudoConsole(size, inputReader.get(), writer.get(), 0, &console->terminal);
    if (FAILED(result)) return error("Cannot open terminal", result);
    inputReader.reset();
    writer.reset();

    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    // Null standard handles let ConPTY attach its console even when the IDE's streams are redirected.
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    std::vector<std::max_align_t> storage((bytes + sizeof(std::max_align_t) - 1) / sizeof(std::max_align_t));
    startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &bytes))
        return error("Cannot initialize terminal startup", GetLastError());
    const std::unique_ptr<std::remove_pointer_t<LPPROC_THREAD_ATTRIBUTE_LIST>,
                          decltype(&DeleteProcThreadAttributeList)>
        attributes(startup.lpAttributeList, DeleteProcThreadAttributeList);
    if (!UpdateProcThreadAttribute(attributes.get(), 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
                                   console->terminal, sizeof(HPCON), nullptr, nullptr))
        return error("Cannot attach the terminal to the program", GetLastError());

    const auto nativePath = QDir::toNativeSeparators(executable);
    auto command = quoteArgument(nativePath);
    for (const auto &argument : arguments) command += ' ' + quoteArgument(argument);
    auto commandLine = command.toStdWString();
    const auto workingDirectory = QDir::toNativeSeparators(directory).toStdWString();
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(nativePath.toStdWString().c_str(), commandLine.data(), nullptr, nullptr,
                        FALSE, EXTENDED_STARTUPINFO_PRESENT, nullptr,
                        workingDirectory.empty() ? nullptr : workingDirectory.c_str(),
                        &startup.StartupInfo, &process))
        return error("Cannot start terminal program", GetLastError());
    CloseHandle(process.hThread);
    console->process.reset(process.hProcess);
    console_ = std::move(console);
    rows_ = size.Y;
    columns_ = size.X;
    restartCursorBlink();
    consoleSource_ = g_timeout_add(20, +[](gpointer data) -> gboolean {
        return static_cast<Terminal *>(data)->serviceConsole();
    }, this);
    return true;
}

void Terminal::resize() {
    if (!gtk_widget_get_mapped(root_)) return;
    const auto size = consoleSize(root_);
    if (size.X == columns_ && size.Y == rows_) return;
    if (SUCCEEDED(ResizePseudoConsole(console_->terminal, size))) {
        rows_ = size.Y;
        columns_ = size.X;
    }
}

void Terminal::write(const QByteArray &data) {
    if (!connected() || data.isEmpty()) return;
    restartCursorBlink();
    pendingInput_ += data;
}

bool Terminal::serviceConsole() {
    auto &console = *console_;
    char buffer[8192];
    bool outputOpen = true;
    for (int i = 0; i < 16; ++i) {
        DWORD available = 0;
        outputOpen = PeekNamedPipe(console.output.get(), nullptr, 0, nullptr, &available, nullptr);
        if (!outputOpen || !available) break;
        DWORD received = 0;
        if (!ReadFile(console.output.get(), buffer, qMin<DWORD>(sizeof(buffer), available), &received, nullptr)
            || !received) break;
        append(QByteArray(buffer, received));
    }

    if (WaitForSingleObject(console.process.get(), 0) == WAIT_OBJECT_0) {
        const auto now = GetTickCount64();
        if (!console.exitedAt) console.exitedAt = now;
        // Give the pseudoconsole time to deliver output queued just before exit.
        if (outputOpen && now - console.exitedAt < 200) return true;
        DWORD code = 0;
        GetExitCodeProcess(console.process.get(), &code);
        consoleSource_ = 0;
        console_.reset();
        pendingInput_.clear();
        restartCursorBlink();
        processExited(QByteArray::number(code));
        return false;
    }

    if (console.writing && WaitForSingleObject(console.writeEvent.get(), 0) == WAIT_OBJECT_0) {
        DWORD written = 0;
        if (GetOverlappedResult(console.input.get(), &console.operation, &written, FALSE))
            pendingInput_.prepend(console.writeBuffer.mid(written));
        console.writing = false;
        console.writeBuffer.clear();
    }
    if (!console.writing && !pendingInput_.isEmpty()) {
        console.writeBuffer = pendingInput_.left(4096);
        pendingInput_.remove(0, console.writeBuffer.size());
        ResetEvent(console.writeEvent.get());
        console.operation = {};
        console.operation.hEvent = console.writeEvent.get();
        DWORD written = 0;
        if (WriteFile(console.input.get(), console.writeBuffer.constData(),
                      static_cast<DWORD>(console.writeBuffer.size()), &written, &console.operation)) {
            pendingInput_.prepend(console.writeBuffer.mid(written));
        } else {
            console.writing = GetLastError() == ERROR_IO_PENDING;
        }
    }
    resize();
    return true;
}
