#pragma once

#include "ProcessArguments.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace LevyeCLI {

/** @brief Encodes a filesystem path for native Bash arguments without losing Unicode. */
inline std::string BashPath(const std::filesystem::path& path) {
#ifdef _WIN32
  const auto value = path.generic_u8string();
  return {value.begin(), value.end()};
#else
  return path.string();
#endif
}

#ifdef _WIN32
namespace BashDetail {
inline std::wstring Environment(const wchar_t* name) {
  const auto size = GetEnvironmentVariableW(name, nullptr, 0);
  if (!size) return {};
  std::wstring value(size, L'\0');
  value.resize(GetEnvironmentVariableW(name, value.data(), size));
  return value;
}

// A child-only environment prevents nested Bash/CMake launches from selecting WSL.
inline std::vector<wchar_t> ChildEnvironment(const std::filesystem::path& bash) {
  const auto root = _wcsicmp(bash.parent_path().parent_path().filename().c_str(), L"usr") == 0
                        ? bash.parent_path().parent_path().parent_path()
                        : bash.parent_path().parent_path();
  std::vector<std::wstring> values;
  auto* original = GetEnvironmentStringsW();
  if (original) {
    for (auto* entry = original; *entry; entry += wcslen(entry) + 1) {
      if (_wcsnicmp(entry, L"PATH=", 5) && _wcsnicmp(entry, L"LEVYE_NATIVE_BASH=", 18))
        values.emplace_back(entry);
    }
    FreeEnvironmentStringsW(original);
  }
  values.push_back(L"PATH=" + (root / "usr/bin").wstring() + L";" +
                   (root / "mingw64/bin").wstring() + L";" +
                   (root / "bin").wstring() + L";" + Environment(L"PATH"));
  values.push_back(L"LEVYE_NATIVE_BASH=" + bash.generic_wstring());
  std::sort(values.begin(), values.end(), [](const auto& left, const auto& right) {
    return _wcsicmp(left.c_str(), right.c_str()) < 0;
  });
  std::vector<wchar_t> block;
  for (const auto& value : values) {
    block.insert(block.end(), value.begin(), value.end());
    block.push_back(L'\0');
  }
  block.push_back(L'\0');
  return block;
}

inline int Launch(const std::filesystem::path& bash, const std::string& arguments,
                  bool probe = false) {
  std::wstring command;
  try {
    command = NativeWide(QuoteArgument(BashPath(bash)) + " --noprofile --norc " + arguments);
  } catch (const std::exception& error) {
    if (!probe) std::cerr << "[Levye] Git Bash argument error: " << error.what() << '\n';
    return -1;
  }
  if (command.size() >= 32767) {
    if (!probe) std::cerr << "[Levye] Git Bash command exceeds Windows command-line limit.\n";
    return -1;
  }
  auto environment = ChildEnvironment(bash);
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION process{};
  // Inherit the console and redirected standard handles, including interactive input.
  if (!CreateProcessW(bash.c_str(), command.data(), nullptr, nullptr, TRUE,
                      CREATE_UNICODE_ENVIRONMENT | (probe ? CREATE_NO_WINDOW : 0),
                      environment.data(), nullptr, &startup, &process)) {
    const auto error = GetLastError();
    if (!probe) std::cerr << "[Levye] Git Bash launch failed (Windows error " << error << ").\n";
    return -1;
  }
  CloseHandle(process.hThread);
  const auto wait = WaitForSingleObject(process.hProcess, probe ? 5000 : INFINITE);
  DWORD status = 1;
  if (wait == WAIT_OBJECT_0) {
    if (!GetExitCodeProcess(process.hProcess, &status)) {
      const auto error = GetLastError();
      if (!probe) std::cerr << "[Levye] Git Bash exit status failed (Windows error " << error << ").\n";
      status = 1;
    }
  } else {
    const auto error = GetLastError();
    if (!probe) std::cerr << "[Levye] Git Bash wait failed (Windows error " << error << ").\n";
    TerminateProcess(process.hProcess, 1);
  }
  CloseHandle(process.hProcess);
  return static_cast<int>(status);
}

inline std::filesystem::path Resolve() {
  namespace fs = std::filesystem;
  std::vector<fs::path> candidates;
  const auto addRoot = [&](const fs::path& root) {
    if (!root.empty()) {
      candidates.push_back(root / "bin/bash.exe");
      candidates.push_back(root / "usr/bin/bash.exe");
    }
  };
  const auto override = Environment(L"LEVYE_BASH");
  if (!override.empty()) {
    if (!fs::path(override).is_absolute()) return {};
    candidates.emplace_back(override);
  } else {
    auto path = Environment(L"PATH");
    for (size_t start = 0; start <= path.size();) {
      const auto end = path.find(L';', start);
      auto item = path.substr(start, end == std::wstring::npos ? end : end - start);
      if (item.size() > 1 && item.front() == L'"' && item.back() == L'"')
        item = item.substr(1, item.size() - 2);
      if (!item.empty()) {
        const fs::path directory(item);
        candidates.push_back(directory / "bash.exe");
        // Git commonly exposes cmd/git.exe or mingw64/bin/git.exe on PATH.
        std::error_code ec;
        if (fs::is_regular_file(directory / "git.exe", ec)) {
          addRoot(directory.parent_path());
          addRoot(directory.parent_path().parent_path());
        }
      }
      if (end == std::wstring::npos) break;
      start = end + 1;
    }
    // Git for Windows records nonstandard system and per-user installations here.
    const auto library = LoadLibraryW(L"advapi32.dll");
    if (library) {
      const auto query = reinterpret_cast<decltype(&RegGetValueW)>(
          GetProcAddress(library, "RegGetValueW"));
      if (query) {
        for (auto key : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
          for (auto subkey : {L"SOFTWARE\\GitForWindows", L"SOFTWARE\\WOW6432Node\\GitForWindows"}) {
            wchar_t location[32768];
            DWORD size = sizeof(location);
            if (query(key, subkey, L"InstallPath",
                      RRF_RT_REG_SZ, nullptr, location, &size) == ERROR_SUCCESS)
              addRoot(location);
          }
        }
      }
      FreeLibrary(library);
    }
    for (auto variable : {L"ProgramFiles", L"ProgramFiles(x86)", L"ProgramW6432"}) {
      const auto base = Environment(variable);
      if (!base.empty()) addRoot(fs::path(base) / "Git");
    }
    const auto local = Environment(L"LOCALAPPDATA");
    if (!local.empty()) addRoot(fs::path(local) / "Programs/Git");
  }
  for (const auto& candidate : candidates) {
    std::error_code ec;
    const auto bash = fs::canonical(candidate, ec);
    if (ec || !fs::is_regular_file(bash, ec)) continue;
    const auto root = _wcsicmp(bash.parent_path().parent_path().filename().c_str(), L"usr") == 0
                          ? bash.parent_path().parent_path().parent_path()
                          : bash.parent_path().parent_path();
    // Check the Git installation before executing anything: never probe WSL aliases.
    if (!fs::is_regular_file(root / "cmd/git.exe", ec) ||
        !fs::is_regular_file(root / "usr/bin/msys-2.0.dll", ec)) continue;
    if (Launch(bash, "-c " + QuoteArgument(
            "case $(uname -s) in MINGW*|MSYS*) command -v cygpath >/dev/null;; *) exit 1;; esac"),
               true) == 0)
      return bash;
  }
  return {};
}
}  // namespace BashDetail
#endif

/** @brief Runs quoted Bash arguments, preserving child status and interactive input.
 * Windows uses native Git Bash directly; Unix retains its existing shell resolution.
 */
inline int RunBash(const std::string& arguments) {
#ifdef _WIN32
  const auto bash = BashDetail::Resolve();
  if (bash.empty()) {
    std::cerr << "[Levye] Compatible Git Bash was not found. Install Git for Windows "
                 "or set LEVYE_BASH to its absolute bin/bash.exe path. WSL is not supported.\n";
    return 1;
  }
  const auto status = BashDetail::Launch(bash, arguments);
  if (status == -1)
    std::cerr << "[Levye] Could not start Git Bash.\n";
  return status;
#else
  return std::system(("bash " + arguments).c_str());
#endif
}

}  // namespace LevyeCLI
