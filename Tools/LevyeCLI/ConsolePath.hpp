#pragma once
#include <filesystem>
#include <iostream>
#include <string>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace LevyeCLI {
// Prefixes are ASCII; filesystem paths retain their native Unicode representation.
inline void PrintConsolePath(const std::string& prefix, const std::filesystem::path& path) {
#ifdef _WIN32
  std::cout.flush();
  const auto handle = GetStdHandle(STD_OUTPUT_HANDLE);
  DWORD mode = 0;
  if (GetConsoleMode(handle, &mode)) {
    const auto line = std::wstring(prefix.begin(), prefix.end()) + path.wstring() + L"\r\n";
    DWORD written = 0;
    if (WriteConsoleW(handle, line.data(), static_cast<DWORD>(line.size()), &written, nullptr))
      return;
  }
  const auto utf8 = path.u8string();
  std::cout << prefix << std::string(utf8.begin(), utf8.end()) << '\n';
#else
  std::cout << prefix << path << '\n';
#endif
}
}  // namespace LevyeCLI
