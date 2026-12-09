#pragma once
#include "ProcessArguments.hpp"
#include <filesystem>
#include <string>
#include <vector>
#include <cstdlib>
#include <iostream>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
namespace LevyeCLI {
inline bool RunWebTool(const std::filesystem::path& framework, const std::vector<std::string>& args) {
#ifdef _WIN32
  try {
  const auto wrapper = framework / "Platforms/Web/with-emsdk-windows.ps1";
  if (!std::filesystem::is_regular_file(wrapper)) {
    std::cerr << "[Levye] Windows Web toolchain wrapper is missing: " << WebPath(wrapper) << '\n';
    return false;
  }
  // Encode a PowerShell command to avoid cmd.exe and its metacharacter expansion.
  auto literal = [](std::wstring value) {
    std::wstring out = L"'";
    for (auto c : value) { out += c; if (c == L'\'') out += c; }
    return out + L"'";
  };
  std::wstring script = L"$ErrorActionPreference = 'Stop'; $global:LASTEXITCODE = 0; try { & " +
      literal(wrapper.wstring()) + L" -Command @(";
  for (size_t i = 0; i < args.size(); ++i) {
    if (i) script += L",";
    script += literal(NativeWide(args[i]));
  }
  script += L"); if (-not $?) { exit 1 }; exit $LASTEXITCODE } "
            L"catch { [Console]::Error.WriteLine($_.ToString()); exit 1 }";
  const char* alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::wstring encoded;
  unsigned acc = 0, bits = 0;
  for (wchar_t c : script) for (unsigned byte : {unsigned(c) & 255u, unsigned(c) >> 8}) {
    acc = (acc << 8) | byte; bits += 8;
    while (bits >= 6) { bits -= 6; encoded += alphabet[(acc >> bits) & 63]; }
  }
  if (bits) encoded += alphabet[(acc << (6-bits)) & 63];
  while (encoded.size() % 4) encoded += L'=';
  wchar_t system[MAX_PATH];
  const auto systemLength = GetSystemDirectoryW(system, MAX_PATH);
  if (!systemLength || systemLength >= MAX_PATH) {
    std::cerr << "[Levye] Cannot resolve Windows system directory (error " << GetLastError() << ").\n";
    return false;
  }
  auto exe = std::filesystem::path(system) / "WindowsPowerShell/v1.0/powershell.exe";
  std::wstring command = L"\"" + exe.wstring() + L"\" -NoProfile -NonInteractive -ExecutionPolicy Bypass -EncodedCommand " + encoded;
  if (command.size() >= 32767) {
    std::cerr << "[Levye] Web tool command exceeds Windows command-line limit.\n";
    return false;
  }
  STARTUPINFOW si{}; si.cb = sizeof(si); PROCESS_INFORMATION pi{};
  if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) {
    const auto error = GetLastError();
    std::cerr << "[Levye] Cannot start Web PowerShell process (Windows error " << error << ").\n";
    return false;
  }
  CloseHandle(pi.hThread);
  DWORD status = 1;
  if (WaitForSingleObject(pi.hProcess, INFINITE) != WAIT_OBJECT_0 ||
      !GetExitCodeProcess(pi.hProcess, &status)) {
    const auto error = GetLastError();
    CloseHandle(pi.hProcess);
    std::cerr << "[Levye] Cannot obtain Web process status (Windows error " << error << ").\n";
    return false;
  }
  CloseHandle(pi.hProcess);
  if (status != 0)
    std::cerr << "[Levye] Web tool exited with code " << status << ".\n";
  return status == 0;
  } catch (const std::exception& error) {
    std::cerr << "[Levye] Web process argument error: " << error.what() << '\n';
    return false;
  }
#else
  std::string command = "bash " + QuoteArgument((framework / "Platforms/Web/with-emsdk.sh").string());
  for (const auto& arg : args) command += " " + QuoteArgument(arg);
  return std::system(command.c_str()) == 0;
#endif
}
inline bool BuildWeb(const std::filesystem::path& framework, const std::filesystem::path& root,
    const std::filesystem::path& build, const std::filesystem::path& output,
    const std::filesystem::path& payload, const std::string& config) {
  std::vector<std::string> args{"emcmake", "cmake", "-S", WebPath((framework / "Platforms/Web")),
      "-B", WebPath(build), "-DCMAKE_BUILD_TYPE=" + config,
      "-DLEVYE_ROOT=" + WebPath(framework), "-DLEVYE_PROJECT_ROOT=" + WebPath(root),
      "-DLEVYE_WEB_OUTPUT=" + WebPath(output), "-DLEVYE_WEB_PAYLOAD=" + WebPath(payload)};
#ifdef _WIN32
  args.insert(args.end(), {"-G", "Ninja"});
#endif
  return RunWebTool(framework, args) && RunWebTool(framework, {"cmake", "--build", WebPath(build), "--config", config});
}
}
