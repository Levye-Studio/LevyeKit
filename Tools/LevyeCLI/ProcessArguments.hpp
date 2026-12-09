#pragma once

#include <string>
#include <filesystem>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <limits>
#include <stdexcept>
#endif

namespace LevyeCLI {

inline std::string WebPath(const std::filesystem::path& path) {
#ifdef _WIN32
  const auto value = path.generic_u8string();
  return {value.begin(), value.end()};
#else
  return path.generic_string();
#endif
}

#ifdef _WIN32
inline std::wstring NativeWide(const std::string& text) {
  if (text.empty()) return {};
  if (text.size() > static_cast<size_t>((std::numeric_limits<int>::max)()) ||
      text.find('\0') != std::string::npos)
    throw std::runtime_error("Invalid native process argument length or embedded NUL.");
  const int length = static_cast<int>(text.size());
  const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), length, nullptr, 0);
  if (!size) throw std::runtime_error("Invalid UTF-8 native process argument.");
  std::wstring result(size, L'\0');
  if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), length, result.data(), size))
    throw std::runtime_error("Native process argument conversion failed.");
  return result;
}
#endif


/** @brief Quotes one argument for the platform shell used by std::system().
 * @param value Argument to quote.
 * @return Shell-quoted argument for the current host platform.
 */
inline std::string QuoteArgument(const std::string& value) {
#ifdef _WIN32
  std::string result = "\"";

  std::size_t backslashes = 0;

  for (char c : value) {
    if (c == '\\') {
      ++backslashes;
      continue;
    }

    if (c == '"') {
      result.append(backslashes * 2 + 1, '\\');
      result += '"';
      backslashes = 0;
      continue;
    }

    result.append(backslashes, '\\');
    backslashes = 0;
    result += c;
  }

  result.append(backslashes * 2, '\\');
  result += '"';

  return result;
#else
  std::string result = "'";

  for (char c : value) {
    if (c == '\'')
      result += "'\\''";
    else
      result += c;
  }

  result += '\'';
  return result;
#endif
}

}  // namespace LevyeCLI
