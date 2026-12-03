// VibeZUpdater.exe: runs after VibeZ.exe exits, applies the downloaded
// installer silently and relaunches the application. It is deliberately plain
// Win32 (no Qt) because the installer replaces every Qt DLL while this process
// keeps running.
#include <windows.h>
#include <shellapi.h>

#include <cstdio>
#include <cwchar>
#include <iterator>
#include <string>
#include <vector>

namespace {

void AppendLog(const std::wstring& path, const std::wstring& message) {
    if (path.empty()) return;
    const HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr,
                                    OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;

    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t prefix[64]{};
    std::swprintf(prefix, std::size(prefix), L"[%04u-%02u-%02u %02u:%02u:%02u] ", now.wYear,
                  now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);

    const std::wstring line = std::wstring(prefix) + message + L"\r\n";
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, line.c_str(), static_cast<int>(line.size()),
                                          nullptr, 0, nullptr, nullptr);
    if (bytes > 0) {
        std::string utf8(static_cast<std::size_t>(bytes), '\0');
        WideCharToMultiByte(CP_UTF8, 0, line.c_str(), static_cast<int>(line.size()), utf8.data(),
                            bytes, nullptr, nullptr);
        DWORD written = 0;
        WriteFile(file, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
    }
    CloseHandle(file);
}

std::wstring Argument(const std::vector<std::wstring>& arguments, const std::wstring& name) {
    for (std::size_t i = 0; i + 1 < arguments.size(); ++i) {
        if (arguments[i] == name) return arguments[i + 1];
    }
    return {};
}

std::wstring Quoted(const std::wstring& value) { return L"\"" + value + L"\""; }

bool RunAndWait(const std::wstring& executable,
                std::wstring commandLine,
                const std::wstring& workingDirectory,
                DWORD& exitCode) {
    std::vector<wchar_t> buffer(commandLine.begin(), commandLine.end());
    buffer.push_back(L'\0');

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};

    const wchar_t* directory = workingDirectory.empty() ? nullptr : workingDirectory.c_str();
    if (!CreateProcessW(executable.c_str(), buffer.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, directory, &startup, &process)) {
        return false;
    }
    WaitForSingleObject(process.hProcess, 15 * 60 * 1000);
    exitCode = 1;
    GetExitCodeProcess(process.hProcess, &exitCode);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}

void Relaunch(const std::wstring& appDirectory, const std::wstring& logPath) {
    const std::wstring executable = appDirectory + L"\\VibeZ.exe";
    std::wstring commandLine = Quoted(executable);
    std::vector<wchar_t> buffer(commandLine.begin(), commandLine.end());
    buffer.push_back(L'\0');

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    // Start the client and leave it running: this helper must not stay alive
    // (and keep the staged updater locked) for as long as the user keeps VibeZ
    // open.
    if (!CreateProcessW(executable.c_str(), buffer.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, appDirectory.c_str(), &startup, &process)) {
        AppendLog(logPath, L"failed to relaunch VibeZ.exe");
        return;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int argumentCount = 0;
    LPWSTR* rawArguments = CommandLineToArgvW(GetCommandLineW(), &argumentCount);
    std::vector<std::wstring> arguments;
    if (rawArguments) {
        arguments.reserve(static_cast<std::size_t>(argumentCount));
        for (int i = 0; i < argumentCount; ++i) arguments.emplace_back(rawArguments[i]);
        LocalFree(rawArguments);
    }

    const std::wstring logPath = Argument(arguments, L"--log");
    const std::wstring installer = Argument(arguments, L"--installer");
    std::wstring appDirectory = Argument(arguments, L"--app-dir");
    const std::wstring parentPidText = Argument(arguments, L"--parent-pid");

    while (!appDirectory.empty() &&
           (appDirectory.back() == L'\\' || appDirectory.back() == L'/')) {
        appDirectory.pop_back();
    }

    AppendLog(logPath, L"updater started");
    if (installer.empty() || appDirectory.empty()) {
        AppendLog(logPath, L"missing --installer or --app-dir");
        return 2;
    }

    if (!parentPidText.empty()) {
        const DWORD parentPid = static_cast<DWORD>(std::wcstoul(parentPidText.c_str(), nullptr, 10));
        if (parentPid != 0) {
            const HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, parentPid);
            if (parent) {
                AppendLog(logPath, L"waiting for the running client to exit");
                WaitForSingleObject(parent, 120 * 1000);
                CloseHandle(parent);
            }
        }
    }
    // Give the old process a moment to release the executable and DLL handles.
    Sleep(500);

    std::wstring commandLine = Quoted(installer) +
        L" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /SP- /CLOSEAPPLICATIONS /DIR=" +
        Quoted(appDirectory);
    if (!logPath.empty()) commandLine += L" /LOG=" + Quoted(logPath + L".install.log");

    AppendLog(logPath, L"running installer");
    DWORD exitCode = 1;
    if (!RunAndWait(installer, commandLine, appDirectory, exitCode)) {
        AppendLog(logPath, L"failed to start the installer");
        Relaunch(appDirectory, logPath);
        return 3;
    }

    if (exitCode == 0 || exitCode == 3010) {
        AppendLog(logPath, L"installer finished successfully; relaunching client");
        Relaunch(appDirectory, logPath);
        return 0;
    }

    AppendLog(logPath, L"installer failed with exit code " + std::to_wstring(exitCode) +
                           L"; relaunching the previous client");
    Relaunch(appDirectory, logPath);
    return 1;
}
