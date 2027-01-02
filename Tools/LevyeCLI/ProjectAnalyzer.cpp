#include <set>
#include "SHA256.hpp"
#include "ProjectAnalyzer.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <optional>
#include <regex>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace Levye {
namespace {
namespace fs = std::filesystem;

/** @brief One syntactically parsed CMake command; its arguments remain unexpanded. */
struct Command {
  std::string name;
  std::string body;
};

/** @brief Source token with offsets used to preserve validated drawing text. */
struct Token {
  std::string text;
  std::size_t begin = 0;
  std::size_t end = 0;
};

bool ReadRegular(const fs::path& path, std::string& text) {
  std::error_code ec;
  if (!fs::is_regular_file(fs::symlink_status(path, ec)) || ec)
    return false;
  std::ifstream input(path, std::ios::binary);
  if (!input)
    return false;
  text.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  return !input.bad();
}

/** @brief Accepts only existing project-relative source files without symlink components. */
bool SafeSource(const fs::path& root, const fs::path& source) {
  const auto spelling = source.generic_string();
  if (source.empty() || source.is_absolute() || source.has_root_name() ||
      (spelling.size() >= 2 && std::isalpha(static_cast<unsigned char>(spelling[0])) &&
       spelling[1] == ':') ||
      spelling.starts_with("\\\\"))
    return false;
  fs::path current = root;
  for (const auto& part : source) {
    if (part == "." || part == ".." || part.empty())
      return false;
    current /= part;
    std::error_code ec;
    const auto status = fs::symlink_status(current, ec);
    if (ec || fs::is_symlink(status))
      return false;
    if (current == root / source)
      return fs::is_regular_file(status);
    if (!fs::is_directory(status))
      return false;
  }
  return false;
}

/** @brief Accepts only existing project-relative directories without symlink components. */
bool SafeDirectory(const fs::path& root, const fs::path& directory) {
  const auto spelling = directory.generic_string();
  if (directory.empty() || directory.is_absolute() || directory.has_root_name() ||
      (spelling.size() >= 2 && std::isalpha(static_cast<unsigned char>(spelling[0])) &&
       spelling[1] == ':') ||
      spelling.starts_with("\\\\"))
    return false;
  fs::path current = root;
  for (const auto& part : directory) {
    if (part == "." || part == ".." || part.empty())
      return false;
    current /= part;
    std::error_code ec;
    if (!fs::is_directory(fs::symlink_status(current, ec)) || ec)
      return false;
  }
  return true;
}

/** @brief A conventional asset name and its un-followed filesystem status. */
struct AssetCandidate {
  fs::path path;
  fs::file_status status;
};

bool DiscoverAssets(const fs::path& root, std::vector<AssetCandidate>& candidates,
                    std::string& error) {
  // Iterate with error_code so inaccessible directories become diagnostics
  // instead of filesystem exceptions during a read-only analysis.
  std::error_code ec;
  fs::directory_iterator entry(root, ec);
  const fs::directory_iterator end;

  if (ec) {
    error = "Cannot inspect project asset directories.";
    return false;
  }

  while (entry != end) {
    const auto name = entry->path().filename();

    // Compare exact names: a case-sensitive asset path must retain its spelling.
    if (name == "Assets" || name == "assets" || name == "Resources" || name == "resources") {
      const auto status = entry->symlink_status(ec);

      if (ec) {
        error = "Cannot inspect asset path: " + name.generic_string();
        return false;
      }

      candidates.push_back({name, status});
    }

    entry.increment(ec);
    if (ec) {
      error = "Cannot inspect project asset directories.";
      return false;
    }
  }

  // Filesystem iteration order is unspecified; report ambiguous candidates consistently.
  std::sort(candidates.begin(), candidates.end(),
            [](const AssetCandidate& a, const AssetCandidate& b) {
              return a.path.generic_string() < b.path.generic_string();
            });

  return true;
}

bool SafeName(std::string_view name) {
  if (name.empty() || !(std::isalpha(static_cast<unsigned char>(name[0])) || name[0] == '_'))
    return false;
  for (unsigned char c : name)
    if (!std::isalnum(c) && c != '_' && c != '-' && c != '.' && c != '+')
      return false;
  return true;
}

/** @brief Rejects malformed UTF-8 before interpreting CMake text. */
bool ValidUTF8(std::string_view text) {
  for (std::size_t i = 0; i < text.size();) {
    const auto first = static_cast<unsigned char>(text[i]);
    if (first < 0x80) {
      ++i;
      continue;
    }
    const int extra = first >= 0xC2 && first <= 0xDF   ? 1
                      : first >= 0xE0 && first <= 0xEF ? 2
                      : first >= 0xF0 && first <= 0xF4 ? 3
                                                       : -1;
    if (extra < 0 || i + extra >= text.size())
      return false;
    const auto second = static_cast<unsigned char>(text[i + 1]);
    if ((extra == 2 && ((first == 0xE0 && second < 0xA0) || (first == 0xED && second >= 0xA0))) ||
        (extra == 3 && ((first == 0xF0 && second < 0x90) || (first == 0xF4 && second >= 0x90))))
      return false;
    for (int offset = 1; offset <= extra; ++offset) {
      const auto continuation = static_cast<unsigned char>(text[i + offset]);
      if (continuation < 0x80 || continuation > 0xBF)
        return false;
    }
    i += static_cast<std::size_t>(extra) + 1;
  }
  return true;
}

/** @brief Parses the restricted CMake syntax without configuring or executing the project. */
bool ParseCommands(const std::string& cmake, std::vector<Command>& commands, std::string& error) {
  if (!ValidUTF8(cmake)) {
    error = "Malformed UTF-8 in CMake file.";
    return false;
  }
  // A UTF-8 BOM is an encoding marker, not CMake syntax. Keep the original bytes
  // for backup and conversion; only skip the marker while parsing.
  std::size_t i = cmake.starts_with("\xEF\xBB\xBF") ? 3 : 0;
  while (i < cmake.size()) {
    if (std::isspace(static_cast<unsigned char>(cmake[i]))) {
      ++i;
      continue;
    }
    if (cmake[i] == '#') {
      const auto end = cmake.find('\n', i);
      i = end == std::string::npos ? cmake.size() : end + 1;
      continue;
    }
    const auto begin = i;
    while (i < cmake.size() &&
           (std::isalnum(static_cast<unsigned char>(cmake[i])) || cmake[i] == '_'))
      ++i;
    if (begin == i) {
      error = "Unsupported CMake text outside commands.";
      return false;
    }
    std::string name = cmake.substr(begin, i - begin);
    std::transform(name.begin(), name.end(), name.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    while (i < cmake.size() && std::isspace(static_cast<unsigned char>(cmake[i])))
      ++i;
    if (i == cmake.size() || cmake[i] != '(') {
      error = "Unsupported CMake command syntax near " + name + ".";
      return false;
    }
    const auto bodyStart = ++i;
    int depth = 1;
    bool quoted = false, escaped = false, comment = false;
    for (; i < cmake.size(); ++i) {
      const char c = cmake[i];
      if (comment) {
        if (c == '\n')
          comment = false;
        continue;
      }
      if (escaped) {
        escaped = false;
        continue;
      }
      if (c == '\\') {
        escaped = true;
        continue;
      }
      if (c == '"') {
        quoted = !quoted;
        continue;
      }
      if (!quoted && c == '#') {
        comment = true;
        continue;
      }
      if (!quoted && c == '(')
        ++depth;
      if (!quoted && c == ')' && --depth == 0)
        break;
    }
    if (i == cmake.size() || quoted || depth != 0) {
      error = "Unbalanced CMake command: " + name + ".";
      return false;
    }
    commands.push_back({std::move(name), cmake.substr(bodyStart, i - bodyStart)});
    ++i;
  }
  return true;
}

/** @brief Splits simple CMake arguments, rejecting lists and unsupported quoting. */
bool CMakeArguments(const std::string& body, std::vector<std::string>& arguments,
                    bool allowEmpty = false) {
  for (std::size_t i = 0; i < body.size();) {
    if (std::isspace(static_cast<unsigned char>(body[i]))) {
      ++i;
      continue;
    }
    if (body[i] == '#') {
      const auto end = body.find('\n', i);
      i = end == std::string::npos ? body.size() : end + 1;
      continue;
    }
    std::string value;
    if (body[i] == '"') {
      ++i;
      while (i < body.size() && body[i] != '"') {
        if (body[i] == '\\')
          return false;
        value += body[i++];
      }
      if (i == body.size())
        return false;
      ++i;
      if (i < body.size() && !std::isspace(static_cast<unsigned char>(body[i])) && body[i] != '#')
        return false;
    } else {
      while (i < body.size() && !std::isspace(static_cast<unsigned char>(body[i])) &&
             body[i] != '#')
        value += body[i++];
    }
    if ((!allowEmpty && value.empty()) || value.find(';') != std::string::npos ||
        value.find('*') != std::string::npos || value.find('(') != std::string::npos ||
        value.find(')') != std::string::npos)
      return false;
    arguments.push_back(std::move(value));
  }
  return true;
}

bool IsPlainValue(std::string_view value) {
  if (value.empty())
    return false;
  for (unsigned char c : value) {
    if (!std::isalnum(c) && c != '_' && c != '-' && c != '.' && c != '/' && c != '+' && c != '=' &&
        c != ':')
      return false;
  }
  return true;
}

/** @brief Removes comments from a logical directive without changing quoted header names. */
bool CleanDirective(std::string_view input, std::string& output) {
  bool quoted = false;
  for (std::size_t i = 0; i < input.size();) {
    if (input[i] == '"') {
      quoted = !quoted;
      output += input[i++];
    } else if (!quoted && input.substr(i, 2) == "/*") {
      const auto end = input.find("*/", i + 2);
      if (end == std::string_view::npos)
        return false;
      output += ' ';
      i = end + 2;
    } else if (!quoted && input.substr(i, 2) == "//") {
      break;
    } else {
      output += input[i++];
    }
  }
  return !quoted;
}

bool ParseCpp(const std::string& source, std::vector<Token>& tokens,
              std::vector<std::string>& directives) {
  bool lineStart = true;
  for (std::size_t i = 0; i < source.size();) {
    const unsigned char c = static_cast<unsigned char>(source[i]);
    if (c == '\\' && i + 1 < source.size() &&
        (source[i + 1] == '\n' ||
         (source[i + 1] == '\r' && i + 2 < source.size() && source[i + 2] == '\n'))) {
      i += source[i + 1] == '\r' ? 3 : 2;
      continue;
    }
    if (c == '\n') {
      lineStart = true;
      ++i;
      continue;
    }
    if (std::isspace(c)) {
      ++i;
      continue;
    }
    if (source.compare(i, 2, "//") == 0) {
      i += 2;
      while (i < source.size()) {
        if (source[i] == '\\' && i + 1 < source.size() &&
            (source[i + 1] == '\n' ||
             (source[i + 1] == '\r' && i + 2 < source.size() && source[i + 2] == '\n'))) {
          i += source[i + 1] == '\r' ? 3 : 2;
          continue;
        }
        if (source[i] == '\n')
          break;
        ++i;
      }
      continue;
    }
    if (source.compare(i, 2, "/*") == 0) {
      const auto end = source.find("*/", i + 2);
      if (end == std::string::npos)
        return false;
      if (source.substr(i, end + 2 - i).find('\n') != std::string::npos)
        lineStart = true;
      i = end + 2;
      continue;
    }
    if (lineStart && c == '#') {
      std::string directive;
      while (i < source.size() && source[i] != '\n') {
        if (source[i] == '\r' && i + 1 < source.size() && source[i + 1] == '\n') {
          ++i;
          break;
        }
        if (source[i] == '\\' && i + 1 < source.size() &&
            (source[i + 1] == '\n' ||
             (source[i + 1] == '\r' && i + 2 < source.size() && source[i + 2] == '\n'))) {
          directive += ' ';
          i += source[i + 1] == '\r' ? 3 : 2;
        } else {
          directive += source[i++];
        }
      }
      std::string cleaned;
      if (!CleanDirective(directive, cleaned))
        return false;
      directives.push_back(std::move(cleaned));
      continue;
    }
    lineStart = false;
    const auto begin = i;
    if (c == 'R' && i + 1 < source.size() && source[i + 1] == '"') {
      const auto delimiterEnd = source.find('(', i + 2);
      if (delimiterEnd == std::string::npos || delimiterEnd - i > 18)
        return false;
      const auto terminator = ")" + source.substr(i + 2, delimiterEnd - i - 2) + '"';
      const auto end = source.find(terminator, delimiterEnd + 1);
      if (end == std::string::npos)
        return false;
      i = end + terminator.size();
    } else if (std::isalpha(c) || c == '_') {
      while (i < source.size() &&
             (std::isalnum(static_cast<unsigned char>(source[i])) || source[i] == '_'))
        ++i;
    } else if (std::isdigit(c)) {
      while (i < source.size() && (std::isalnum(static_cast<unsigned char>(source[i])) ||
                                   source[i] == '.' || source[i] == '_'))
        ++i;
    } else if (c == '"' || c == '\'') {
      const char quote = static_cast<char>(c);
      ++i;
      bool escaped = false, closed = false;
      while (i < source.size()) {
        if (!escaped && source[i] == quote) {
          ++i;
          closed = true;
          break;
        }
        if (!escaped && source[i] == '\\')
          escaped = true;
        else
          escaped = false;
        if (source[i] == '\n')
          lineStart = true;
        ++i;
      }
      if (!closed)
        return false;
    } else {
      ++i;
    }
    tokens.push_back({source.substr(begin, i - begin), begin, i});
  }
  return true;
}

bool IsInteger(const Token& token, int& value) {
  if (token.text.empty() || !std::all_of(token.text.begin(), token.text.end(),
                                         [](unsigned char c) { return std::isdigit(c); }))
    return false;
  try {
    value = std::stoi(token.text);
  } catch (...) {
    return false;
  }
  return true;
}

bool IsNumber(const Token& token) {
  static const std::regex number(R"(^[0-9]+(?:\.[0-9]+)?[fF]?$)");
  return std::regex_match(token.text, number);
}

bool IsColor(std::string_view value) {
  constexpr std::string_view colors[] = {
      "WHITE",  "BLACK",  "RAYWHITE",   "LIGHTGRAY", "GRAY",  "DARKGRAY",
      "YELLOW", "GOLD",   "ORANGE",     "PINK",      "RED",   "MAROON",
      "GREEN",  "LIME",   "DARKGREEN",  "SKYBLUE",   "BLUE",  "DARKBLUE",
      "PURPLE", "VIOLET", "DARKPURPLE", "BEIGE",     "BROWN", "DARKBROWN"};
  return std::find(std::begin(colors), std::end(colors), value) != std::end(colors);
}

bool DrawArguments(std::string_view call, const std::vector<std::vector<Token>>& args) {
  if (call == "ClearBackground")
    return args.size() == 1 && args[0].size() == 1 && IsColor(args[0][0].text);
  if (call == "DrawFPS")
    return args.size() == 2 && args[0].size() == 1 && args[1].size() == 1 && IsNumber(args[0][0]) &&
           IsNumber(args[1][0]);
  std::size_t count = 0;
  bool firstString = false;
  if (call == "DrawText") {
    count = 5;
    firstString = true;
  } else if (call == "DrawRectangle")
    count = 5;
  else if (call == "DrawCircle")
    count = 4;
  else if (call == "DrawLine")
    count = 6;
  else
    return false;
  if (args.size() != count || args.back().size() != 1 || !IsColor(args.back()[0].text))
    return false;
  for (std::size_t i = 0; i + 1 < args.size(); ++i) {
    const auto& arg = args[i];
    if (firstString && i == 0) {
      if (arg.size() != 1 || arg[0].text.size() < 2 || arg[0].text.front() != '"')
        return false;
    } else {
      const auto offset = arg.size() == 2 && arg[0].text == "-" ? 1u : 0u;
      if (arg.size() != offset + 1 || !IsNumber(arg[offset]))
        return false;
    }
  }
  return true;
}

/** @brief Accepts only the fixed raylib window and drawing lifecycle the template can host.
 * @note The captured drawing text is reused only after every call and argument is validated.
 */
bool ParseRaylibMain(const std::string& source, std::string_view projectName,
                     ConversionAnalysis& result, std::string& error) {
  std::vector<Token> tokens;
  std::vector<std::string> directives;
  if (!ParseCpp(source, tokens, directives)) {
    error = "Malformed C++ source.";
    return false;
  }
  const std::regex include(R"(^#\s*include\s*[<"]raylib\.h[>"]\s*$)");
  if (directives.empty() ||
      !std::all_of(directives.begin(), directives.end(),
                   [&](const std::string& d) { return std::regex_match(d, include); })) {
    error = "Automatic raylib conversion supports only a raylib.h include in the entry file.";
    return false;
  }
  std::size_t i = 0;
  auto take = [&](std::string_view expected) {
    if (i >= tokens.size() || tokens[i].text != expected)
      return false;
    ++i;
    return true;
  };
  if (!take("int") || !take("main") || !take("(")) {
    error = "Expected a standalone int main() entry point.";
    return false;
  }
  if (i < tokens.size() && tokens[i].text == "void")
    ++i;
  if (!take(")") || !take("{") || !take("InitWindow") || !take("(")) {
    error = "Expected InitWindow at the start of main().";
    return false;
  }
  if (i >= tokens.size() || !IsInteger(tokens[i++], result.windowWidth) || !take(",") ||
      i >= tokens.size() || !IsInteger(tokens[i++], result.windowHeight) || !take(",") ||
      i >= tokens.size()) {
    error = "InitWindow must use positive literal dimensions.";
    return false;
  }
  const auto title = tokens[i++].text;
  if (title != "\"" + std::string(projectName) + "\"" || result.windowWidth <= 0 ||
      result.windowHeight <= 0 || !take(")") || !take(";")) {
    error = "InitWindow title must match the CMake project name and use literal dimensions.";
    return false;
  }
  if (!take("SetTargetFPS") || !take("(") || i >= tokens.size() ||
      !IsInteger(tokens[i++], result.targetFPS) || result.targetFPS <= 0 || !take(")") ||
      !take(";")) {
    error = "Expected SetTargetFPS with a positive literal frame rate.";
    return false;
  }
  if (!take("while") || !take("(") || !take("!") || !take("WindowShouldClose") || !take("(") ||
      !take(")") || !take(")") || !take("{") || !take("BeginDrawing") || !take("(") || !take(")") ||
      !take(";")) {
    error = "Expected the standard WindowShouldClose/BeginDrawing loop.";
    return false;
  }
  const auto drawStart = i < tokens.size() ? tokens[i].begin : source.size();
  int drawCount = 0;
  while (i < tokens.size() && tokens[i].text != "EndDrawing") {
    const auto call = tokens[i++].text;
    if (!take("(")) {
      error = "Drawing loop contains an unsupported statement.";
      return false;
    }
    std::vector<std::vector<Token>> arguments(1);
    while (i < tokens.size() && tokens[i].text != ")") {
      if (tokens[i].text == ",")
        arguments.emplace_back();
      else
        arguments.back().push_back(tokens[i]);
      ++i;
    }
    if (!take(")") || !take(";") || !DrawArguments(call, arguments)) {
      error = "Drawing loop contains an unsupported call or expression: " + call;
      return false;
    }
    ++drawCount;
  }
  if (drawCount == 0 || i == tokens.size()) {
    error = "Drawing loop must contain supported raylib drawing calls.";
    return false;
  }
  const auto drawEnd = tokens[i].begin;
  result.drawCalls = source.substr(drawStart, drawEnd - drawStart);
  if (!take("EndDrawing") || !take("(") || !take(")") || !take(";") || !take("}") ||
      !take("CloseWindow") || !take("(") || !take(")") || !take(";")) {
    error = "Expected EndDrawing and CloseWindow in the standard lifecycle.";
    return false;
  }
  if (i < tokens.size() && tokens[i].text == "return") {
    ++i;
    if (!take("0") || !take(";")) {
      error = "Only return 0 is supported after CloseWindow.";
      return false;
    }
  }
  if (!take("}") || i != tokens.size()) {
    error = "Entry file has additional statements outside the supported main().";
    return false;
  }
  return true;
}

/** @brief Classifies known native platform preprocessor identifiers. */
std::string NativeMacroCategory(std::string_view name) {
  if (name == "_WIN32" || name == "_WIN64")
    return "windows";

  if (name == "__APPLE__" || name == "__MACH__")
    return "apple";

  if (name == "TARGET_OS_IOS" || name == "TARGET_OS_IPHONE")
    return "ios";

  if (name == "__linux__" || name == "__linux")
    return "linux";

  if (name == "__ANDROID__")
    return "android";

  if (name == "__EMSCRIPTEN__")
    return "web";

  if (name == "__unix__" || name == "__unix")
    return "unix";

  return {};
}

/** @brief Classifies known native platform header dependencies. */
std::string NativeHeaderCategory(std::string_view name) {
  if (name == "windows.h" || name == "winsock2.h" || name == "Windows.h")
    return "windows";

  if (name == "TargetConditionals.h" || name.starts_with("Cocoa/") || name.starts_with("AppKit/") ||
      name.starts_with("CoreFoundation/"))
    return "apple";

  if (name.starts_with("UIKit/"))
    return "ios";

  if (name.starts_with("linux/") || name.starts_with("X11/"))
    return "linux";

  if (name == "jni.h" || name.starts_with("android/"))
    return "android";

  if (name == "emscripten.h" || name.starts_with("emscripten/"))
    return "web";

  return {};
}

/** @brief Reports recognizable native dependencies in one C++ source or header.
 * @note This is a bounded lexical inspection, not a C++ preprocessor.
 */
void InspectNativeSource(const std::string& code, const fs::path& source,
                         ConversionAnalysis& result) {
  std::vector<Token> tokens;
  std::vector<std::string> directives;

  if (!ParseCpp(code, tokens, directives)) {
    result.errors.push_back("Malformed C++ source or header: " + source.generic_string());
    return;
  }

  struct NativeEvidence {
    std::string category;
    std::string detail;
    bool blocker;
  };
  std::vector<NativeEvidence> detected;

  auto record = [&](std::string category, std::string evidence, bool blocker) {
    if (category.empty())
      return;
    if (std::none_of(detected.begin(), detected.end(), [&](const NativeEvidence& item) {
          return item.category == category && item.detail == evidence;
        }))
      detected.push_back({std::move(category), std::move(evidence), blocker});
  };

  static const std::regex includePattern(R"rx(^#\s*include\s*[<"]([^>"]+)[>"])rx");

  static const std::regex conditionPattern(R"(^#\s*(if|ifdef|ifndef|elif)\b(.*)$)");

  static const std::regex identifierPattern(R"([A-Za-z_][A-Za-z0-9_]*)");

  for (const auto& directive : directives) {
    std::smatch match;

    if (std::regex_search(directive, match, includePattern)) {
      const auto header = match[1].str();

      record(NativeHeaderCategory(header), "header " + header, true);

      continue;
    }

    if (!std::regex_match(directive, match, conditionPattern))
      continue;

    // Reuse lexical parsing to exclude comments and quoted literals.
    std::vector<Token> conditionTokens;
    std::vector<std::string> ignoredDirectives;

    if (!ParseCpp(match[2].str(), conditionTokens, ignoredDirectives))
      continue;

    for (const auto& token : conditionTokens) {
      if (!std::regex_match(token.text, identifierPattern))
        continue;

      record(NativeMacroCategory(token.text), "macro " + token.text, false);
    }
  }

  const auto nativeFunction = [](std::string_view name) -> std::string_view {
    if (name == "WinMain" || name == "wWinMain")
      return "windows";
    if (name == "android_main" || name == "JNI_OnLoad" || name == "ANativeActivity_onCreate")
      return "android";
    return {};
  };
  const auto nativeCall = [](std::string_view name) -> std::string_view {
    if (name == "emscripten_set_main_loop" || name == "emscripten_set_main_loop_arg")
      return "web";
    if (name == "UIApplicationMain")
      return "ios";
    if (name == "NSApplicationMain")
      return "apple";
    return {};
  };
  for (std::size_t i = 0; i + 1 < tokens.size(); ++i) {
    const auto& name = tokens[i].text;
    if (tokens[i + 1].text != "(")
      continue;
    if (i > 0 && (tokens[i - 1].text == "." || tokens[i - 1].text == "->"))
      continue;
    std::size_t close = i + 2;
    int depth = 1;
    for (; close < tokens.size() && depth; ++close) {
      if (tokens[close].text == "(")
        ++depth;
      if (tokens[close].text == ")")
        --depth;
    }
    if (depth != 0)
      continue;
    // A declaration has a type-like token before the name; direct calls occur
    // in statement or expression positions. Do not infer ownership from a prototype.
    const bool callPosition = i == 0 || tokens[i - 1].text == "{" || tokens[i - 1].text == ";" ||
                              tokens[i - 1].text == "return" || tokens[i - 1].text == "=" ||
                              tokens[i - 1].text == "(" || tokens[i - 1].text == "," ||
                              tokens[i - 1].text == "!";
    if (const auto category = nativeCall(name); !category.empty() && callPosition)
      record(std::string(category), "lifecycle call " + name, true);
    const auto category = nativeFunction(name);
    if (!category.empty() && close < tokens.size() && tokens[close].text == "{")
      record(std::string(category), "entry point " + name, true);
  }

  std::sort(detected.begin(), detected.end(), [](const NativeEvidence& a, const NativeEvidence& b) {
    return std::tie(a.category, a.detail) < std::tie(b.category, b.detail);
  });

  for (const auto& item : detected) {
    const auto detail =
        "Native platform dependency in " + source.generic_string() + ": " + item.detail;
    result.findings.push_back({item.category, detail, item.blocker});
    if (item.blocker)
      result.errors.push_back(detail + "; manual platform adaptation required.");
  }
}

/** @brief Inspects safely resolved project headers exactly once across all target sources.
 * @note Inspection is capped at 512 files, 8 MiB of source text and 32 include levels.
 */
void InspectTargetHeaders(const fs::path& root, const ConversionTarget& target,
                          ConversionAnalysis& result) {
  constexpr std::size_t maxFiles = 512;
  constexpr std::size_t maxBytes = 8 * 1024 * 1024;
  constexpr std::size_t maxDepth = 32;
  std::vector<std::pair<fs::path, std::size_t>> pending;
  std::unordered_set<std::string> seen;
  for (const auto& source : target.sources)
    pending.emplace_back(source, 0);
  std::size_t bytes = 0;
  static const std::regex includePattern(R"rx(^#\s*include\s*([<"])([^>"]+)([>"])\s*$)rx");
  for (std::size_t index = 0; index < pending.size(); ++index) {
    const auto [relative, depth] = pending[index];
    if (!seen.insert(relative.generic_string()).second)
      continue;
    if (seen.size() > maxFiles || !SafeSource(root, relative)) {
      result.errors.push_back("Unsafe or excessive local include traversal at: " +
                              relative.generic_string());
      return;
    }
    std::string code;
    std::error_code sizeError;
    const auto fileBytes = fs::file_size(root / relative, sizeError);
    if (sizeError || fileBytes > maxBytes - bytes) {
      result.errors.push_back(
          "Local source and header inspection exceeds 8 MiB or file size is unavailable: " +
          relative.generic_string());
      return;
    }
    if (!ReadRegular(root / relative, code)) {
      result.errors.push_back("Cannot read local source or header: " + relative.generic_string());
      continue;
    }
    bytes += code.size();
    if (bytes > maxBytes) {
      result.errors.push_back("Local source and header inspection exceeds 8 MiB.");
      return;
    }
    std::vector<Token> tokens;
    std::vector<std::string> directives;
    if (!ParseCpp(code, tokens, directives)) {
      result.errors.push_back("Malformed C++ source or header: " + relative.generic_string());
      continue;
    }
    InspectNativeSource(code, relative, result);
    for (const auto& directive : directives) {
      std::smatch match;
      if (!std::regex_match(directive, match, includePattern) ||
          (match[1].str() == "<" ? match[3].str() != ">" : match[3].str() != "\"")) {
        if (std::regex_search(directive, std::regex(R"(^#\s*include\b)")))
          result.errors.push_back("Unsupported include directive in " + relative.generic_string());
        continue;
      }
      const auto name = match[2].str();
      if (!NativeHeaderCategory(name).empty() || name == "raylib.h" || name == "raymath.h" ||
          name == "rlgl.h")
        continue;
      const bool quoted = match[1].str() == "\"";
      const fs::path include(name);
      const auto spelling = include.generic_string();
      if (include.is_absolute() || include.has_root_name() ||
          (spelling.size() >= 2 && std::isalpha(static_cast<unsigned char>(spelling[0])) &&
           spelling[1] == ':') ||
          spelling.starts_with("\\\\")) {
        result.errors.push_back("Unsafe local include in " + relative.generic_string() + ": " +
                                name);
        continue;
      }
      std::vector<fs::path> bases;
      if (quoted)
        bases.push_back(relative.parent_path());
      for (const auto& directory : target.includeDirectories)
        bases.emplace_back(directory);
      bool resolved = false, unsafe = false;
      for (const auto& base : bases) {
        const auto candidate = (base / include).lexically_normal();
        if (candidate.empty() || candidate.is_absolute() || *candidate.begin() == "..") {
          unsafe = true;
          continue;
        }
        std::error_code ec;
        const auto status = fs::symlink_status(root / candidate, ec);
        if (ec == std::errc::no_such_file_or_directory)
          continue;
        if (ec || !fs::is_regular_file(status) || !SafeSource(root, candidate)) {
          unsafe = true;
          continue;
        }
        if (depth >= maxDepth) {
          result.errors.push_back("Local include traversal exceeds 32 levels at: " +
                                  candidate.generic_string());
        } else {
          if (pending.size() >= maxFiles) {
            result.errors.push_back("Local include traversal exceeds 512 files.");
            return;
          }
          pending.emplace_back(candidate, depth + 1);
        }
        resolved = true;
        break;
      }
      if (unsafe)
        result.errors.push_back("Unsafe local include in " + relative.generic_string() + ": " +
                                name);
      if (!resolved && !unsafe && quoted)
        result.errors.push_back("Unresolved local include in " + relative.generic_string() + ": " +
                                name);
      if (!resolved && !unsafe && !quoted &&
          (name.find('/') != std::string::npos ||
           (name.find('.') != std::string::npos && name != "assert.h" && name != "ctype.h" &&
            name != "errno.h" && name != "float.h" && name != "limits.h" && name != "math.h" &&
            name != "stddef.h" && name != "stdint.h" && name != "stdio.h" && name != "stdlib.h" &&
            name != "string.h" && name != "time.h")))
        result.errors.push_back("Unresolved nonstandard angle include in " +
                                relative.generic_string() + ": " + name);
    }
  }
}

int CountMains(const std::string& source) {
  std::vector<Token> tokens;
  std::vector<std::string> directives;
  if (!ParseCpp(source, tokens, directives))
    return -1;
  int count = 0;
  for (std::size_t i = 1; i + 1 < tokens.size(); ++i)
    if (tokens[i].text == "main" && tokens[i + 1].text == "(" &&
        (tokens[i - 1].text == "int" || tokens[i - 1].text == "auto"))
      ++count;
  return count;
}

/** @brief Classifies conventional platform directory names independently of filesystem case rules. */
std::string PlatformDirectoryCategory(std::string name) {
  std::transform(name.begin(), name.end(), name.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

  if (name == "android")
    return "android";
  if (name == "ios")
    return "ios";
  if (name == "web" || name == "emscripten")
    return "web";
  if (name == "windows" || name == "win32")
    return "windows";
  if (name == "macos" || name == "osx" || name == "darwin")
    return "apple";
  if (name == "linux")
    return "linux";

  return {};
}

/** @brief Reports conventional platform directories without following symlinks.
 * @note Discovery is limited to the project root and its Platforms directory.
 * Directory names indicate possible integrations, not active build dependencies.
 */
void InspectPlatformDirectories(const fs::path& root, ConversionAnalysis& result) {
  std::vector<std::pair<std::string, std::string>> discovered;

  auto inspect = [&](const fs::path& directory, bool inspectContainer, auto&& self) -> void {
    std::error_code ec;
    fs::directory_iterator entry(directory, ec);
    const fs::directory_iterator end;

    while (!ec && entry != end) {
      const auto path = entry->path();
      const auto status = entry->symlink_status(ec);

      if (ec)
        break;

      if (fs::is_directory(status)) {
        const auto name = path.filename().generic_string();
        const auto category = PlatformDirectoryCategory(name);

        if (!category.empty()) {
          discovered.emplace_back(path.lexically_relative(root).generic_string(), category);
        }

        std::string lowerName = name;
        std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

        if (inspectContainer && lowerName == "platforms")
          self(path, false, self);
      }

      entry.increment(ec);
    }

    if (ec)
      result.errors.push_back("Cannot fully inspect platform directories in: " +
                              directory.lexically_relative(root).generic_string());
  };

  inspect(root, true, inspect);

  // Preserve actual path spelling and report findings in stable order.
  std::sort(discovered.begin(), discovered.end());

  for (const auto& [path, category] : discovered)
    result.findings.push_back(
        {category, "Existing platform directory requires review: " + path, true});
}

void InspectCapabilities(const fs::path& root, const std::string& cmake,
                         ConversionAnalysis& result) {
  // Findings expose integration work for manual adapters; they do not by
  // themselves establish that automatic conversion is safe.
  auto add = [&](std::string category, std::string detail, bool adapter) {
    result.findings.push_back({std::move(category), std::move(detail), adapter});
  };
  if (cmake.find("FetchContent") != std::string::npos)
    add("dependency", "FetchContent dependencies require reviewed CMake integration", true);
  if (cmake.find("add_test(") != std::string::npos ||
      cmake.find("enable_testing(") != std::string::npos)
    add("tests", "Existing CMake tests must remain buildable after conversion", true);
  // Inspect parsed conditional commands rather than raw CMake text.
  // Comments and unrelated command arguments must not imply platform support.
  std::vector<Command> platformCommands;
  std::string platformParseError;
  std::vector<std::string> detectedPlatforms;

  if (ParseCommands(cmake, platformCommands, platformParseError)) {
    for (const auto& command : platformCommands) {
      if (command.name != "if" && command.name != "elseif")
        continue;

      std::vector<std::string> args;
      if (!CMakeArguments(command.body, args))
        continue;

      for (const auto& arg : args) {
        std::string category;
        std::string detail;

        if (arg == "ANDROID") {
          category = "android";
          detail = "Android conditional build requires a platform adapter";
        } else if (arg == "EMSCRIPTEN") {
          category = "web";
          detail = "Emscripten conditional build requires a platform adapter";
        } else if (arg == "WIN32" || arg == "Windows") {
          category = "windows";
          detail = "Windows conditional build requires a platform adapter";
        } else if (arg == "APPLE" || arg == "Darwin") {
          category = "apple";
          detail = "Apple conditional build requires a platform adapter";
        } else if (arg == "IOS" || arg == "iOS") {
          category = "ios";
          detail = "iOS conditional build requires a platform adapter";
        } else if (arg == "Linux") {
          category = "linux";
          detail = "Linux conditional build requires a platform adapter";
        } else if (arg == "UNIX") {
          category = "unix";
          detail = "Unix conditional build requires a platform adapter";
        }

        if (!category.empty() && std::find(detectedPlatforms.begin(), detectedPlatforms.end(),
                                           category) == detectedPlatforms.end()) {
          detectedPlatforms.push_back(category);
          add(category, detail, true);
        }
      }
    }
  }
  InspectPlatformDirectories(root, result);
  std::vector<AssetCandidate> candidates;
  std::string assetError;

  if (DiscoverAssets(root, candidates, assetError)) {
    for (const auto& candidate : candidates) {
      if (fs::is_directory(candidate.status))
        add("assets", "Discovered asset directory: " + candidate.path.generic_string(), false);
    }
  }
}

/** @brief Collects literal build facts without changing automatic conversion eligibility.
 * @note No CMake command is evaluated. Only bounded, nonsymlink nested directories are read.
 */
void DiscoverStaticCMake(const fs::path& root, ConversionAnalysis& result) {
  std::unordered_set<std::string> visited;
  std::unordered_set<std::string> emitted;
  auto add = [&](std::string category, std::string detail, bool requiresAdapter = false) {
    if (emitted.insert(category + ":" + detail).second) {
      result.discoveryFacts.push_back({category, ".", detail, DiscoveryState::StaticCandidate});
      result.findings.push_back({std::move(category), std::move(detail), requiresAdapter});
    }
  };
  auto scan = [&](const fs::path& directory, const auto& self) -> void {
    const auto location = directory.empty() ? std::string(".") : directory.generic_string();
    if (visited.size() >= 64) {
      add("discovery", "Nested CMake discovery stopped at the 64-directory limit", true);
      return;
    }
    if (!visited.insert(location).second)
      return;
    const fs::path cmakeFile = directory / "CMakeLists.txt";
    if (!SafeSource(root, cmakeFile)) {
      add("discovery", "Unsafe or missing nested CMakeLists.txt: " + cmakeFile.generic_string(),
          true);
      return;
    }
    std::error_code ec;
    if (fs::file_size(root / cmakeFile, ec) > 1024 * 1024 || ec) {
      add("discovery",
          "CMake file exceeds the 1 MiB discovery limit: " + cmakeFile.generic_string(), true);
      return;
    }
    std::string source;
    if (!ReadRegular(root / cmakeFile, source)) {
      add("discovery", "Cannot read CMake file: " + cmakeFile.generic_string(), true);
      return;
    }
    std::vector<Command> commands;
    std::string error;
    if (!ParseCommands(source, commands, error)) {
      add("discovery", "Cannot parse " + cmakeFile.generic_string() + ": " + error, true);
      return;
    }
    std::string literalProject;
    for (const auto& command : commands) {
      std::vector<std::string> args;
      if (!CMakeArguments(command.body, args)) {
        if (command.name == "add_subdirectory" || command.name == "project" ||
            command.name == "fetchcontent_declare")
          add("discovery", "Unresolved arguments in " + command.name + " at " + location, true);
        continue;
      }
      if (command.name == "project" && !args.empty()) {
        if (SafeName(args[0])) {
          literalProject = args[0];
          std::string languages;
          for (std::size_t i = 1; i < args.size(); ++i)
            if (args[i] == "LANGUAGES" && i + 1 < args.size()) {
              for (++i; i < args.size(); ++i)
                languages += (languages.empty() ? "" : ",") + args[i];
              break;
            }
          add("project", location + ": " + args[0] +
                             (languages.empty() ? " (languages implicit or unresolved)"
                                                : " (languages " + languages + ")"));
        } else
          add("discovery", "Dynamic project name at " + location + "; requires configuration",
              true);
      } else if ((command.name == "add_executable" || command.name == "add_library") &&
                 !args.empty()) {
        std::string type = command.name == "add_executable" ? "application" : "library";
        if (command.name == "add_executable" &&
            (directory.filename() == "tests" || directory.filename() == "test"))
          type = "test application candidate";
        if (command.name == "add_library" && args.size() > 1 &&
            (args[1] == "STATIC" || args[1] == "SHARED" || args[1] == "INTERFACE"))
          type = args[1] + std::string(" library");
        if (SafeName(args[0]))
          add("target", location + ": " + type + " " + args[0]);
        else if (args[0] == "${PROJECT_NAME}" && !literalProject.empty())
          add("target",
              location + ": " + type + " " + literalProject +
                  " (PROJECT_NAME candidate; unconfigured)",
              true);
        else
          add("discovery", "Dynamic " + type + " name at " + location + "; requires configuration",
              true);
      } else if (command.name == "set" && args.size() >= 2 && args[0] == "CMAKE_CXX_STANDARD") {
        add("standard", location + ": C++" + args[1]);
      } else if (command.name == "set_property" && args.size() >= 5 && args[0] == "TARGET" &&
                 args[2] == "PROPERTY" && args[3] == "CXX_STANDARD") {
        add("standard", location + ": target " + args[1] + " requires C++" + args[4]);
      } else if (command.name == "target_link_libraries" && args.size() >= 3) {
        for (std::size_t index = 1; index < args.size(); ++index) {
          if (args[index] == "PRIVATE" || args[index] == "PUBLIC" || args[index] == "INTERFACE")
            continue;
          add("link", location + ": " + args[0] + " links " + args[index], true);
        }
      } else if (command.name == "fetchcontent_declare" && !args.empty() && args[0] == "raylib") {
        std::string revision = "unknown";
        for (std::size_t i = 1; i + 1 < args.size(); ++i) {
          if (args[i] == "GIT_TAG")
            revision = args[i + 1];
          else if (args[i] == "URL") {
            const std::string& url = args[i + 1];
            const auto tag = url.find("/tags/");
            if (tag != std::string::npos) {
              revision = url.substr(tag + 6);
              const auto dot = revision.find(".tar.");
              if (dot != std::string::npos)
                revision.resize(dot);
            }
          }
        }
        add("dependency", location + ": raylib FetchContent revision " + revision, true);
        if (result.requestedRaylibVersion.empty() && revision != "unknown" &&
            revision != "master" && revision != "main")
          result.requestedRaylibVersion = revision;
        if (revision == "master" || revision == "main")
          add("compatibility",
              "Moving raylib revision " + revision + "; exact source version is unknown", true);
      } else if (command.name == "add_git_dependency" && args.size() >= 3 &&
                 args[1].find("/raylib.git") != std::string::npos) {
        add("dependency",
            location + ": raylib revision " + args[2] +
                " declared through a custom CMake function; resolution unverified",
            true);
        if (args[2] == "master" || args[2] == "main")
          add("compatibility",
              "Moving raylib revision " + args[2] + "; exact source version is unknown", true);
      } else if ((command.name == "if" || command.name == "elseif") && !args.empty()) {
        for (const auto& arg : args)
          if (arg == "WIN32" || arg == "ANDROID" || arg == "APPLE" || arg == "EMSCRIPTEN" ||
              arg == "IOS" || arg == "UNIX" || arg == "CMAKE_BUILD_TYPE")
            add("condition",
                location + ": conditional " + arg + " may change effective targets/settings", true);
      } else if (command.name == "set" && args.size() >= 2 && args[0] == "ENV{CMAKE_TLS_VERIFY}" &&
                 args[1] == "0") {
        add("risk", location + ": CMake disables TLS certificate verification", true);
      }
      if (command.name == "execute_process" || command.name == "file" ||
          command.name == "configure_file" || command.name == "externalproject_add" ||
          command.name == "fetchcontent_makeavailable" || command.name == "fetchcontent_populate" ||
          command.name == "make_directory")
        add("risk",
            location + ": " + command.name +
                " may perform filesystem, process, or network side effects",
            true);
      if (command.name == "add_subdirectory" && !args.empty()) {
        const fs::path spelling(args.front());
        const fs::path nested = (directory / spelling).lexically_normal();
        bool parentTraversal = false;
        for (const auto& part : spelling)
          parentTraversal |= part == "..";
        if (args.front().find('$') != std::string::npos || parentTraversal ||
            !SafeDirectory(root, nested))
          add("discovery",
              "Unsafe or dynamic add_subdirectory at " + location +
                  "; requires configuration or manual review",
              true);
        else
          self(nested, self);
      }
    }
  };
  scan({}, scan);
}

/** @brief Summarizes repeated errors without changing rejection semantics. */
void SummarizeUnsupportedCommands(ConversionAnalysis& result) {
  std::unordered_map<std::string, std::size_t> counts;
  std::vector<std::string> concise;
  constexpr std::string_view prefix = "Unsupported CMake command: ";
  for (const auto& error : result.errors) {
    if (!counts.contains(error))
      concise.push_back(error);
    ++counts[error];
  }
  std::vector<std::string> summary;
  std::size_t commandKinds = 0, setKinds = 0;
  for (const auto& error : concise) {
    const bool command = error.starts_with(prefix);
    const bool setting = error.starts_with("Unsupported CMake set() expression:");
    if ((command && commandKinds++ >= 12) || (setting && setKinds++ >= 8))
      continue;
    summary.push_back(error + (counts[error] == 1 ? ""
                                                  : " (" + std::to_string(counts[error]) +
                                                        " occurrences; review manually)"));
  }
  if (commandKinds > 12)
    summary.push_back(std::to_string(commandKinds - 12) +
                      " additional unsupported CMake command kinds; manual build review required.");
  if (setKinds > 8)
    summary.push_back(std::to_string(setKinds - 8) +
                      " additional unresolved CMake settings; configured values are unknown.");
  result.errors = std::move(summary);
}
}  // namespace


#ifdef LEVYE_WITH_EXPERIMENTAL_CONVERTER
// Match only literal nested raylib applications. No evaluation of variables or build scripts.
bool DiscoverPreviewTarget(const ConversionAnalysis& analysis, PreviewTarget& result,
                           std::string& error) {
  using Args = std::vector<std::string>;
  const auto& root = analysis.projectRoot;
  auto reject = [&](std::string message) {
    error = std::move(message);
    return false;
  };
  PreviewTarget t;
  fs::path dir;
  bool fetch = false, declared = false, available = false, standard = false, linked = false;
  for (bool nested : {false, true}) {
    auto path = dir / "CMakeLists.txt";
    std::string bytes;
    std::vector<Command> commands;
    if (!SafeSource(root, path) || !ReadRegular(root / path, bytes) ||
        bytes.find("#[") != std::string::npos || !ParseCommands(bytes, commands, error))
      return reject("Unsafe or unsupported build input " + path.string());
    (nested ? t.targetDigest : t.rootDigest) = SHA256(bytes);
    std::string condition;
    bool conditionalBody = false;
    for (const auto& command : commands) {
      Args a;
      const auto& op = command.name;
      if (!CMakeArguments(command.body, a, true))
        return reject("Nonliteral arguments in " + op);
      if (!nested) {
        if (!dir.empty())
          return reject("Unexpected command after application subdirectory");
        if (op == "cmake_minimum_required" && a == Args{"VERSION", "3.20"})
          continue;
        if (op == "project" && t.project.empty() && a.size() == 4 && SafeName(a[0]) &&
            a == Args{a[0], "LANGUAGES", "C", "CXX"}) {
          t.project = a[0];
          continue;
        }
        if (op == "include" && !fetch && a == Args{"FetchContent"}) {
          fetch = true;
          continue;
        }
        if (op == "set" &&
            (a == Args{"ENV{CMAKE_TLS_VERIFY}", "0"} ||
             (a.size() == 6 &&
              (a[0] == "BUILD_EXAMPLES" || a[0] == "BUILD_GAMES" || a[0] == "BUILD_SHARED_LIBS") &&
              a == Args{a[0], "OFF", "CACHE", "BOOL", "", "FORCE"})))
          continue;
        if (op == "fetchcontent_declare" && fetch && !declared &&
            a == Args{"raylib", "URL",
                      "https://github.com/raysan5/raylib/archive/refs/tags/5.5.tar.gz",
                      "DOWNLOAD_EXTRACT_TIMESTAMP", "TRUE"}) {
          declared = true;
          continue;
        }
        if (op == "fetchcontent_makeavailable" && declared && !available && a == Args{"raylib"}) {
          available = true;
          continue;
        }
        if (op == "add_subdirectory" && available && !t.project.empty() && a.size() == 1 &&
            std::regex_match(a[0], std::regex("[A-Za-z0-9_-]+(/[A-Za-z0-9_-]+)*"))) {
          dir = a[0];
          continue;
        }
        return reject("Unsupported project or dependency declaration: " + op);
      }
      if (op == "add_executable" && t.name.empty() && a.size() > 1 && SafeName(a[0]) &&
          a[0] != "raylib") {
        t.name = a[0];
        std::set<std::string> seen;
        for (size_t i = 1; i < a.size(); ++i) {
          auto file = dir / a[i];
          if (!std::regex_match(a[i],
                                std::regex("[A-Za-z0-9_-]+(/[A-Za-z0-9_-]+)*[.](cpp|h|hpp)")) ||
              !SafeSource(root, file) || !seen.insert(file.string()).second)
            return reject("Unsafe, missing or duplicate target source: " + a[i]);
          if (file.extension() == ".cpp") {
            if (!t.source.empty())
              return reject("Ambiguous translation units");
            t.source = file;
          } else
            t.headers.push_back(file);
        }
        continue;
      }
      if (t.name.empty())
        return reject("Expected a literal executable declaration");
      if (op == "if" && condition.empty() &&
          (a == Args{"WIN32"} || a == Args{"CMAKE_VERSION", "VERSION_GREATER", "3.12"})) {
        condition = a.front();
        conditionalBody = false;
        continue;
      }
      if (op == "endif" && !condition.empty() && conditionalBody && a.empty()) {
        condition.clear();
        continue;
      }
      if (!condition.empty()) {
        if (conditionalBody ||
            !(condition == "WIN32"
                  ? op == "target_link_libraries" && a == Args{t.name, "PRIVATE", "winmm"}
                  : op == "set_property" &&
                        a == Args{"TARGET", t.name, "PROPERTY", "CXX_STANDARD", "20"}))
          return reject("Unsupported conditional target settings");
        conditionalBody = true;
        continue;
      }
      if (op == "set_property" && a == Args{"TARGET", t.name, "PROPERTY", "CXX_STANDARD", "20"}) {
        standard = true;
        continue;
      }
      if (op == "set_property" &&
          a == Args{"TARGET", t.name, "PROPERTY", "CXX_STANDARD_REQUIRED", "ON"})
        continue;
      if (op == "target_link_libraries" && !linked && a == Args{t.name, "PRIVATE", "raylib"}) {
        linked = true;
        continue;
      }
      return reject("Unsupported or mismatched target declaration: " + op);
    }
    if (dir.empty() || !condition.empty())
      return reject("Incomplete nested application");
  }
  if (!linked || !standard || t.source.empty())
    return reject("Require one C++20 translation unit linked to raylib");
  result = std::move(t);
  return true;
}

void InspectPreviewSources(ConversionAnalysis& result, const std::filesystem::path& source) {
  ConversionTarget target;
  target.sources = {source};
  InspectTargetHeaders(result.projectRoot, target, result);
}

#endif
void InspectConversionAssets(ConversionAnalysis& result, const fs::path& assetOverride) {
  if (!assetOverride.empty()) {
    // Explicit selection bypasses conventional-name discovery, but still must
    // stay within the project and contain no symlink components.
    if (!SafeDirectory(result.projectRoot, assetOverride))
      result.errors.push_back(
          "--assets must name an existing, project-relative directory without symlinks.");
    else
      result.assetDirectory = assetOverride;
    return;
  }
  std::vector<AssetCandidate> candidates;
  std::string assetError;

  if (!DiscoverAssets(result.projectRoot, candidates, assetError)) {
    result.errors.push_back(assetError);
    return;
  }

  bool foundAssets = false;
  // Never follow a conventional-name symlink, even if its destination is a directory.
  for (const auto& candidate : candidates) {
    const auto name = candidate.path.generic_string();

    if (fs::is_symlink(candidate.status)) {
      result.errors.push_back("Asset path is a symlink: " + name);
      continue;
    }

    if (!fs::is_directory(candidate.status)) {
      result.errors.push_back("Asset path is not a directory: " + name);
      continue;
    }

    if (foundAssets) {
      result.errors.push_back(
          "Multiple asset directories found; use --assets <path> to select one.");
    } else {
      result.assetDirectory = candidate.path;
      foundAssets = true;
    }
  }
  return;
}

ConversionAnalysis ProjectAnalyzer::Analyze(const fs::path& projectRoot,
                                            const fs::path& assetOverride) {
  ConversionAnalysis result;
  std::error_code ec;
  const auto status = fs::symlink_status(projectRoot, ec);
  if (ec || !fs::is_directory(status)) {
    result.errors.push_back("Project root is missing, a symlink, or not a directory.");
    return result;
  }
  result.projectRoot = fs::canonical(projectRoot, ec);
  if (ec) {
    result.errors.push_back("Cannot resolve project root.");
    return result;
  }
  const auto marker = result.projectRoot / "levye.project";
  if (fs::exists(marker, ec)) {
    result.alreadyLevyeKit = true;
    result.errors.push_back("Already a LevyeKit project; use levye upgrade.");
    return result;
  }
  if (ec || !ReadRegular(result.projectRoot / "CMakeLists.txt", result.originalCMake)) {
    result.errors.push_back("Missing or unsafe CMakeLists.txt.");
    return result;
  }
  InspectCapabilities(result.projectRoot, result.originalCMake, result);
  DiscoverStaticCMake(result.projectRoot, result);
  std::vector<Command> commands;
  std::string error;
  if (!ParseCommands(result.originalCMake, commands, error)) {
    result.errors.push_back(error);
    return result;
  }
  bool supportedStandard = false;
  // Interpret only literal target declarations and a small set of target settings.
  // Unknown CMake commands are blockers rather than speculative rewrites.
  std::unordered_map<std::string, std::vector<std::string>> sourceLists;
  for (const auto& command : commands) {
    std::vector<std::string> args;
    if (!CMakeArguments(command.body, args)) {
      result.errors.push_back("Unsupported arguments in CMake command " + command.name + ".");
      continue;
    }
    if ((command.name == "add_executable" || command.name == "add_library") && !args.empty())
      result.observedTargets.push_back(args.front());
    if (command.name == "find_package" && !args.empty())
      result.observedDependencies.push_back(args.front());
    for (const auto& arg : args) {
      const fs::path path(arg);
      if (arg.find('$') == std::string::npos &&
          (path.extension() == ".cpp" || path.extension() == ".cc" || path.extension() == ".cxx"))
        result.observedSources.push_back(path);
    }
    if (command.name == "cmake_minimum_required") {
      if (args.size() != 2 || args[0] != "VERSION")
        result.errors.push_back("Unsupported CMake version declaration.");
    } else if (command.name == "project") {
      if (args.size() != 3 || args[1] != "LANGUAGES" || args[2] != "CXX" || !SafeName(args[0]) ||
          !result.projectName.empty())
        result.errors.push_back("Expected one literal C++ project(name LANGUAGES CXX).");
      else
        result.projectName = args[0];
    } else if (command.name == "set") {
      if (args.size() == 2 &&
          (args[0] == "CMAKE_CXX_STANDARD" || args[0] == "CMAKE_CXX_STANDARD_REQUIRED" ||
           args[0] == "CMAKE_EXPORT_COMPILE_COMMANDS")) {
        if (args[0] == "CMAKE_CXX_STANDARD") {
          supportedStandard = args[1] == "17" || args[1] == "20";
          result.cppStandard = supportedStandard ? std::stoi(args[1]) : 0;
        }
      } else if (args.size() >= 2 && SafeName(args[0])) {
        bool literalSources = true;
        for (std::size_t i = 1; i < args.size(); ++i) {
          const fs::path source(args[i]);
          if ((source.extension() != ".cpp" && source.extension() != ".cc" &&
               source.extension() != ".cxx") ||
              !SafeSource(result.projectRoot, source)) {
            literalSources = false;
            break;
          }
        }
        if (literalSources)
          sourceLists[args[0]] = {args.begin() + 1, args.end()};
        else
          result.errors.push_back("Unsupported CMake set() expression: " + args[0]);
      } else
        result.errors.push_back("Unsupported CMake set() expression.");
    } else if (command.name == "find_package") {
      if (args.size() >= 3 && args[0] == "raylib" && args[1] != "REQUIRED")
        result.requestedRaylibVersion = args[1];
      if (!((args.size() == 2 && args[0] == "raylib" && args[1] == "REQUIRED") ||
            (args.size() == 3 && args[0] == "raylib" && args[1] == "6.2" && args[2] == "REQUIRED")))
        result.errors.push_back("External package dependencies require manual conversion.");
    } else if (command.name == "add_executable" || command.name == "add_library") {
      if (args.size() < 2) {
        result.errors.push_back("Target has no literal source files.");
        continue;
      }
      ConversionTarget target;
      target.name = args[0];
      if (!SafeName(target.name))
        result.errors.push_back("Unsafe or unsupported target name: " + target.name);
      std::size_t sourceStart = 1;
      if (command.name == "add_executable")
        target.type = ConversionProjectType::Executable;
      else {
        if (args[1] == "STATIC")
          target.type = ConversionProjectType::StaticLibrary;
        else if (args[1] == "SHARED")
          target.type = ConversionProjectType::SharedLibrary;
        else
          result.errors.push_back("Only STATIC or SHARED libraries are supported.");
        sourceStart = 2;
      }
      std::vector<std::string> expanded;
      for (std::size_t i = sourceStart; i < args.size(); ++i) {
        const auto& value = args[i];
        if (value.size() > 3 && value.starts_with("${") && value.back() == '}' &&
            sourceLists.contains(value.substr(2, value.size() - 3))) {
          const auto& sources = sourceLists.at(value.substr(2, value.size() - 3));
          expanded.insert(expanded.end(), sources.begin(), sources.end());
        } else
          expanded.push_back(value);
      }
      for (const auto& value : expanded) {
        const fs::path source(value);
        if (value.find('$') != std::string::npos || value.find('\n') != std::string::npos ||
            value.find('\r') != std::string::npos ||
            (source.extension() != ".cpp" && source.extension() != ".cc" &&
             source.extension() != ".cxx") ||
            !SafeSource(result.projectRoot, source))
          result.errors.push_back("Missing, generated, or escaping source: " + value);
        else
          target.sources.push_back(source);
      }
      if (target.sources.empty())
        result.errors.push_back("Target has no supported C++ sources.");
      result.targets.push_back(std::move(target));
    } else if (command.name == "target_link_libraries" ||
               command.name == "target_include_directories" ||
               command.name == "target_compile_definitions" ||
               command.name == "target_compile_options") {
      if (args.size() < 3 || result.targets.size() != 1 || args[0] != result.targets[0].name ||
          (args[1] != "PRIVATE" && args[1] != "PUBLIC" && args[1] != "INTERFACE")) {
        result.errors.push_back("Unsupported target settings or dependency layout.");
        continue;
      }
      auto& target = result.targets[0];
      if (target.type == ConversionProjectType::Executable && args[1] != "PRIVATE") {
        result.errors.push_back("Executable " + command.name + " uses " + args[1] +
                                " visibility; review its usage requirements before conversion.");
        continue;
      }
      target.cmakeSettings.push_back(command.name + "(" + command.body + ")");
      for (std::size_t i = 2; i < args.size(); ++i) {
        if (command.name == "target_link_libraries") {
          if (args[i] != "raylib")
            result.errors.push_back("External dependency requires manual conversion: " + args[i]);
          else
            target.dependencies.push_back(args[i]);
        } else if (command.name == "target_include_directories") {
          std::string path = args[i];
          constexpr std::string_view prefix = "${CMAKE_CURRENT_SOURCE_DIR}/";
          if (path.starts_with(prefix))
            path.erase(0, prefix.size());
          if (path.find('$') != std::string::npos || !SafeDirectory(result.projectRoot, path))
            result.errors.push_back("Unsupported include directory: " + args[i]);
          else
            target.includeDirectories.push_back(path);
        } else if (!IsPlainValue(args[i])) {
          result.errors.push_back("Unsupported compile setting: " + args[i]);
        } else if (command.name == "target_compile_definitions") {
          target.compileDefinitions.push_back(args[i]);
        } else {
          target.compileOptions.push_back(args[i]);
        }
      }
    } else {
      result.errors.push_back("Unsupported CMake command: " + command.name + ".");
    }
  }
  result.findings.push_back(
      {"sources",
       "Found " + std::to_string(result.observedSources.size()) + " literal C++ source references",
       false});
  result.findings.push_back(
      {"targets",
       "Found " + std::to_string(result.observedTargets.size()) + " CMake target declarations",
       false});
  if (!supportedStandard)
    result.errors.push_back("Supported projects must explicitly use C++17 or C++20.");
  if (result.projectName.empty())
    result.errors.push_back("No supported CMake project name found.");
  if (result.targets.size() != 1)
    result.errors.push_back("Expected exactly one executable or library target.");
  SummarizeUnsupportedCommands(result);
  if (!result.errors.empty())
    return result;

  auto& target = result.targets.front();
  if (target.type == ConversionProjectType::Executable && result.cppStandard == 17)
    result.errors.push_back(
        "C++17 executable sources cannot be moved into the C++20 Game module "
        "without changing their language semantics; adapt them manually.");
  if (target.name == "Game")
    result.errors.push_back("Original target name Game conflicts with the game module.");
  int mainCount = 0;
  for (const auto& source : target.sources) {
    std::error_code sizeError;
    const auto sourceBytes = fs::file_size(result.projectRoot / source, sizeError);
    if (sizeError || sourceBytes > 8 * 1024 * 1024) {
      result.errors.push_back("Source cannot be inspected within the 8 MiB limit: " +
                              source.generic_string());
      continue;
    }
    std::string code;
    if (!ReadRegular(result.projectRoot / source, code)) {
      result.errors.push_back("Cannot read source: " + source.generic_string());
      continue;
    }
    if (target.type == ConversionProjectType::Executable) {
      if (code.find("SDL_Init(") != std::string::npos ||
          code.find("SDL_CreateWindow(") != std::string::npos)
        result.lifecycle = ConversionLifecycle::SDLApplication;
      else if (code.find("glfwInit(") != std::string::npos ||
               code.find("glfwCreateWindow(") != std::string::npos)
        result.lifecycle = ConversionLifecycle::GLFWApplication;
    }

    const int count = CountMains(code);
    if (target.type == ConversionProjectType::Executable && count == 0 &&
        (code.find("InitWindow(") != std::string::npos ||
         code.find("CloseWindow(") != std::string::npos ||
         code.find("BeginDrawing(") != std::string::npos ||
         code.find("EndDrawing(") != std::string::npos))
      result.errors.push_back("Additional source owns a raylib lifecycle call: " +
                              source.generic_string());
    if (count < 0)
      result.errors.push_back("Malformed C++ source: " + source.generic_string());
    else if (count > 0) {
      mainCount += count;
      result.entryPoint = source;
    }
  }
  if (mainCount > 1)
    result.errors.push_back("Multiple main() definitions are unsupported.");
  InspectTargetHeaders(result.projectRoot, target, result);
  if (target.type == ConversionProjectType::Executable) {
    if (mainCount == 0)
      result.errors.push_back("Executable has no main() definition.");
    else if (target.dependencies.size() != 1 || target.dependencies[0] != "raylib")
      result.errors.push_back(
          result.lifecycle == ConversionLifecycle::SDLApplication ||
                  result.lifecycle == ConversionLifecycle::GLFWApplication
              ? "SDL/GLFW lifecycle requires manual adaptation."
              : "Ordinary C++ executable lifecycle requires manual adaptation.");
    else if (result.errors.empty()) {
      std::string code;
      ReadRegular(result.projectRoot / result.entryPoint, code);
      if (!ParseRaylibMain(code, result.projectName, result, error))
        result.errors.push_back(error);
      else
        result.lifecycle = ConversionLifecycle::RaylibApplication;
    }
  } else {
    if (mainCount != 0)
      result.errors.push_back("Library contains a main() entry point.");
    result.lifecycle = ConversionLifecycle::NoEntryPoint;
  }
  InspectConversionAssets(result, assetOverride);
  return result;
}

}  // namespace Levye
