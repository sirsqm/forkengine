// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#include "fe/editor/BuildRun.h"

#include <filesystem>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <spawn.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
extern char** environ;
#endif

namespace fe::editor {
namespace {
namespace fs = std::filesystem;
#ifdef _WIN32
std::wstring quote_argument(const std::wstring& argument) {
    std::wstring result = L"\"";
    size_t slashes = 0;
    for (wchar_t ch : argument) {
        if (ch == L'\\') {
            ++slashes;
            continue;
        }
        if (ch == L'"')
            result.append(slashes * 2 + 1, L'\\');
        else
            result.append(slashes, L'\\');
        slashes = 0;
        result += ch;
    }
    result.append(slashes * 2, L'\\');
    return result + L"\"";
}
fs::path executable_directory() {
    std::wstring buffer(32768, L'\0');
    DWORD size = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (size == 0 || size >= buffer.size())
        return {};
    buffer.resize(size);
    return fs::path(buffer).parent_path();
}
Error launch(const std::vector<fs::path>& args, bool wait) {
    std::wstring command;
    for (const auto& arg : args) {
        if (!command.empty())
            command += L' ';
        command += quote_argument(arg.native());
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(args.front().c_str(), command.data(), nullptr, nullptr, FALSE, wait ? CREATE_NO_WINDOW : 0,
                        nullptr, nullptr, &startup, &process))
        return Error("Could not start " + args.front().string() + " (Windows error " + std::to_string(GetLastError()) +
                     ")");
    CloseHandle(process.hThread);
    DWORD code = 0;
    if (wait) {
        WaitForSingleObject(process.hProcess, INFINITE);
        GetExitCodeProcess(process.hProcess, &code);
    }
    CloseHandle(process.hProcess);
    if (code != 0)
        return Error("Export failed with exit code " + std::to_string(code));
    return Error::none();
}
#else
fs::path executable_directory() {
    std::error_code error;
    return fs::read_symlink("/proc/self/exe", error).parent_path();
}
Error launch(const std::vector<fs::path>& args, bool wait) {
    std::vector<std::string> strings;
    for (const auto& arg : args)
        strings.push_back(arg.string());
    std::vector<char*> argv;
    for (auto& arg : strings)
        argv.push_back(arg.data());
    argv.push_back(nullptr);
    pid_t pid{};
    if (posix_spawn(&pid, argv.front(), nullptr, nullptr, argv.data(), environ) != 0)
        return Error("Could not start " + strings.front());
    // Reap the player as well, without blocking the editor.
    if (!wait) {
        std::thread([pid] {
            int status;
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
            }
        }).detach();
        return Error::none();
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR)
            return Error("Could not wait for exporter");
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
        return Error("Export failed");
    return Error::none();
}
#endif
} // namespace

Error create_template_project(const std::string& template_name, const std::string& destination) {
    if (template_name != "platformer2d" && template_name != "firstperson3d")
        return Error("Unknown project template");
    if (destination.empty())
        return Error("Choose a new project directory");
    std::error_code error;
    const auto target = fs::absolute(fs::path(std::u8string(destination.begin(), destination.end())), error);
    if (error || fs::exists(target))
        return Error("Choose a directory that does not exist yet");
    const auto source = executable_directory() / "templates" / template_name;
    if (!fs::exists(source / "fork.project.json"))
        return Error("Project templates are missing beside the editor");
    fs::copy(source, target, fs::copy_options::recursive, error);
    if (error)
        return Error("Could not copy template: " + error.message());
    return Error::none();
}

Error build_and_run(const std::string& project_file) {
    if (project_file.empty())
        return Error("Open and save a project before building");
    std::error_code error;
    const auto project = fs::absolute(fs::path(std::u8string(project_file.begin(), project_file.end())), error);
    if (error || !fs::exists(project))
        return Error("Project file does not exist");
    const auto tools = executable_directory();
#ifdef _WIN32
    const auto exporter = tools / "fork_export.exe";
    const auto player = tools / "fork_player.exe";
#else
    const auto exporter = tools / "fork_export";
    const auto player = tools / "fork_player";
#endif
    if (tools.empty() || !fs::exists(exporter) || !fs::exists(player))
        return Error("Build & Run requires fork_export and fork_player beside the editor");
    const auto output = project.parent_path() / "Build" / "Desktop";
    if (Error result = launch({exporter, "--project", project, "--out", output, "--player", player}, true); result)
        return result;
    return launch({output / player.filename(), "--export", output}, false);
}
} // namespace fe::editor
