#include "ClangSemanticAnalyzer.hpp"

#include "SHA256.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string_view>
#include <system_error>

namespace LevyeCLI {
namespace {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

/** @brief Small bounded JSON value used for filtered Clang AST documents. */
struct Json {
  enum class Kind { Null, Boolean, Number, String, Array, Object } kind = Kind::Null;
  std::string value;
  std::vector<Json> array;
  std::map<std::string, Json> object;
  const Json* Get(std::string_view key) const {
    const auto it = object.find(std::string(key));
    return kind == Kind::Object && it != object.end() ? &it->second : nullptr;
  }
  std::string String(std::string_view key) const {
    const auto* item = Get(key);
    return item && (item->kind == Kind::String || item->kind == Kind::Number) ? item->value : "";
  }
  bool True(std::string_view key) const {
    const auto* item = Get(key);
    return item && item->kind == Kind::Boolean && item->value == "true";
  }
};

/** @brief Parses multiple bounded JSON documents emitted by Clang's dump filter. */
class JsonReader {
 public:
  explicit JsonReader(std::string_view input) : input_(input) {}
  bool Read(std::vector<Json>& documents) {
    Skip();
    while (position_ < input_.size()) {
      Json item;
      if (!Value(item, 0))
        return false;
      documents.push_back(std::move(item));
      if (documents.size() > 128)
        return false;
      Skip();
    }
    return !documents.empty();
  }

 private:
  void Skip() {
    while (position_ < input_.size() && std::isspace(static_cast<unsigned char>(input_[position_])))
      ++position_;
  }
  bool Take(char expected) {
    Skip();
    if (position_ >= input_.size() || input_[position_] != expected)
      return false;
    ++position_;
    return true;
  }
  bool String(std::string& result) {
    if (!Take('"'))
      return false;
    while (position_ < input_.size()) {
      const unsigned char ch = static_cast<unsigned char>(input_[position_++]);
      if (ch == '"')
        return true;
      if (ch < 0x20)
        return false;
      if (ch != '\\') {
        result += static_cast<char>(ch);
        continue;
      }
      if (position_ == input_.size())
        return false;
      const char escape = input_[position_++];
      if (escape == '"' || escape == '\\' || escape == '/')
        result += escape;
      else if (escape == 'n')
        result += '\n';
      else if (escape == 'r')
        result += '\r';
      else if (escape == 't')
        result += '\t';
      else if (escape == 'b')
        result += '\b';
      else if (escape == 'f')
        result += '\f';
      else if (escape == 'u') {
        if (position_ + 4 > input_.size())
          return false;
        unsigned value = 0;
        for (int i = 0; i < 4; ++i) {
          const char digit = input_[position_++];
          value <<= 4;
          if (digit >= '0' && digit <= '9')
            value += digit - '0';
          else if (digit >= 'a' && digit <= 'f')
            value += digit - 'a' + 10;
          else if (digit >= 'A' && digit <= 'F')
            value += digit - 'A' + 10;
          else
            return false;
        }
        if (value >= 0xd800 && value <= 0xdfff)
          return false;
        if (value < 0x80)
          result += static_cast<char>(value);
        else if (value < 0x800) {
          result += static_cast<char>(0xc0 | (value >> 6));
          result += static_cast<char>(0x80 | (value & 63));
        } else {
          result += static_cast<char>(0xe0 | (value >> 12));
          result += static_cast<char>(0x80 | ((value >> 6) & 63));
          result += static_cast<char>(0x80 | (value & 63));
        }
      } else
        return false;
      if (result.size() > 1024 * 1024)
        return false;
    }
    return false;
  }
  bool Value(Json& item, unsigned depth) {
    if (depth > 96 || ++nodes_ > 250000)
      return false;
    Skip();
    if (position_ >= input_.size())
      return false;
    const char ch = input_[position_];
    if (ch == '"') {
      item.kind = Json::Kind::String;
      return String(item.value);
    }
    if (ch == '{') {
      item.kind = Json::Kind::Object;
      ++position_;
      Skip();
      if (Take('}'))
        return true;
      do {
        std::string key;
        Json value;
        if (!String(key) || !Take(':') || !Value(value, depth + 1))
          return false;
        if (!item.object.emplace(std::move(key), std::move(value)).second)
          return false;
        Skip();
        if (Take('}'))
          return true;
      } while (Take(','));
      return false;
    }
    if (ch == '[') {
      item.kind = Json::Kind::Array;
      ++position_;
      Skip();
      if (Take(']'))
        return true;
      do {
        Json value;
        if (!Value(value, depth + 1))
          return false;
        item.array.push_back(std::move(value));
        Skip();
        if (Take(']'))
          return true;
      } while (Take(','));
      return false;
    }
    if (input_.substr(position_, 4) == "true" || input_.substr(position_, 4) == "null") {
      item.value = std::string(input_.substr(position_, 4));
      item.kind = item.value == "null" ? Json::Kind::Null : Json::Kind::Boolean;
      position_ += 4;
      return true;
    }
    if (input_.substr(position_, 5) == "false") {
      item.value = "false";
      item.kind = Json::Kind::Boolean;
      position_ += 5;
      return true;
    }
    if (ch == '-' || (ch >= '0' && ch <= '9')) {
      const auto start = position_++;
      while (position_ < input_.size() &&
             (std::isdigit(static_cast<unsigned char>(input_[position_])) ||
              input_[position_] == '.' || input_[position_] == 'e' || input_[position_] == 'E' ||
              input_[position_] == '+' || input_[position_] == '-'))
        ++position_;
      item.kind = Json::Kind::Number;
      item.value = std::string(input_.substr(start, position_ - start));
      return true;
    }
    return false;
  }
  std::string_view input_;
  std::size_t position_ = 0, nodes_ = 0;
};

/** @brief Reads a regular file within a byte limit without following an unchecked directory listing. */
bool ReadFile(const fs::path& path, std::string& text, std::size_t limit) {
  std::error_code ec;
  if (!fs::is_regular_file(path, ec) || ec || fs::file_size(path, ec) > limit || ec)
    return false;
  std::ifstream stream(path, std::ios::binary);
  if (!stream)
    return false;
  text.assign(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
  return !stream.bad() && text.size() <= limit;
}

/** @brief Rejects malformed UTF-8 while allowing an initial UTF-8 BOM. */
bool Utf8(std::string_view text) {
  for (std::size_t i = 0; i < text.size();) {
    const auto first = static_cast<unsigned char>(text[i]);
    if (first < 0x80) {
      ++i;
      continue;
    }
    const unsigned count = first >= 0xf0 && first <= 0xf4   ? 4
                           : first >= 0xe0 && first <= 0xef ? 3
                           : first >= 0xc2 && first <= 0xdf ? 2
                                                            : 0;
    if (!count || i + count > text.size())
      return false;
    unsigned scalar = first & (count == 4 ? 7 : count == 3 ? 15 : 31);
    for (unsigned j = 1; j < count; ++j) {
      const auto next = static_cast<unsigned char>(text[i + j]);
      if ((next & 0xc0) != 0x80)
        return false;
      scalar = (scalar << 6) | (next & 63);
    }
    if ((count == 2 && scalar < 0x80) || (count == 3 && scalar < 0x800) ||
        (count == 4 && scalar < 0x10000) || scalar > 0x10ffff ||
        (scalar >= 0xd800 && scalar <= 0xdfff))
      return false;
    i += count;
  }
  return true;
}

/** @brief Restricts reviewed paths to a root and refuses symlink components. */
bool SafePath(const fs::path& path, const fs::path& root, bool directory) {
  if (!path.is_absolute())
    return false;
  for (auto component = path; !component.empty(); component = component.parent_path()) {
    std::error_code ec;
    if (fs::is_symlink(fs::symlink_status(component, ec)))
      return false;
    if (component == component.root_path())
      break;
  }
  const auto normalized = path.lexically_normal();
  const auto relative = normalized.lexically_relative(root.lexically_normal());
  if (relative.empty() || relative.is_absolute() || *relative.begin() == "..")
    return false;
  std::error_code ec;
  return directory ? fs::is_directory(normalized, ec) : fs::is_regular_file(normalized, ec);
}

/** @brief Parses a nonnegative JSON offset without truncation. */
std::optional<std::size_t> Index(const Json* item, std::string_view key) {
  if (!item)
    return std::nullopt;
  const auto* value = item->Get(key);
  if (!value || value->kind != Json::Kind::Number)
    return std::nullopt;
  std::size_t result = 0;
  const auto number =
      std::from_chars(value->value.data(), value->value.data() + value->value.size(), result);
  if (number.ec != std::errc{} || number.ptr != value->value.data() + value->value.size())
    return std::nullopt;
  return result;
}

/** @brief Validates Clang byte offsets and macro provenance against source bytes. */
SemanticRange Range(const Json& node, std::string_view source, const fs::path& sourcePath) {
  SemanticRange result;
  const auto* range = node.Get("range");
  const auto* begin = range ? range->Get("begin") : nullptr;
  const auto* end = range ? range->Get("end") : nullptr;
  if (!begin || !end)
    return result;
  const auto point = [](const Json* value) -> std::optional<SemanticPoint> {
    if (!value)
      return std::nullopt;
    const auto offset = Index(value, "offset");
    if (!offset)
      return std::nullopt;
    SemanticPoint item;
    item.file = value->String("file");
    item.offset = *offset;
    item.tokenLength = Index(value, "tokLen").value_or(0);
    item.line = Index(value, "line").value_or(0);
    item.column = Index(value, "col").value_or(0);
    return item;
  };
  result.spellingBegin = point(begin->Get("spellingLoc"));
  result.spellingEnd = point(end->Get("spellingLoc"));
  result.expansionBegin = point(begin->Get("expansionLoc"));
  result.expansionEnd = point(end->Get("expansionLoc"));
  result.macroExpanded = begin->Get("spellingLoc") || begin->Get("expansionLoc") ||
                         end->Get("spellingLoc") || end->Get("expansionLoc");
  if (const auto* expansion = begin->Get("expansionLoc"))
    begin = expansion;
  if (const auto* expansion = end->Get("expansionLoc"))
    end = expansion;
  const auto start = Index(begin, "offset");
  const auto last = Index(end, "offset");
  const auto length = Index(end, "tokLen");
  if (!start || !last || !length || *length == 0 || *start > *last || *last > source.size() ||
      *length > source.size() - *last)
    return result;
  const auto checkFile = [&](const Json* point) {
    const std::string file = point->String("file");
    return file.empty() || fs::path(file).lexically_normal() == sourcePath.lexically_normal();
  };
  if (!checkFile(begin) || !checkFile(end))
    return result;
  result.begin = *start;
  result.end = *last + *length;
  result.valid = true;
  return result;
}

/** @brief Validates a declaration range against its recorded source or hashed header. */
SemanticRange LocatedRange(const Json& node, const SemanticModel& model, std::string_view source,
                           const fs::path& sourcePath, fs::path& location) {
  const auto* loc = node.Get("loc");
  const std::string file = loc ? loc->String("file") : "";
  location = file.empty() ? sourcePath : fs::path(file);
  if (location == sourcePath)
    return Range(node, source, sourcePath);
  const auto it = std::find_if(model.quotedHeaderSha256.begin(), model.quotedHeaderSha256.end(),
                               [&](const auto& header) { return header.first == location; });
  if (it == model.quotedHeaderSha256.end())
    return {};
  std::string contents;
  if (!ReadFile(location, contents, 2 * 1024 * 1024) || Levye::SHA256(contents) != it->second)
    return {};
  return Range(node, contents, location);
}

/** @brief Traverses a bounded AST subtree while preserving its invocation-local IDs. */
template <typename Fn>
void Walk(const Json& node, Fn&& callback, unsigned depth = 0) {
  if (depth > 96)
    return;
  callback(node);
  if (const auto* inner = node.Get("inner"); inner && inner->kind == Json::Kind::Array)
    for (const auto& child : inner->array)
      Walk(child, callback, depth + 1);
}

/** @brief Returns the direct compound body of a function or method definition. */
const Json* Body(const Json& node) {
  const auto* inner = node.Get("inner");
  if (!inner)
    return nullptr;
  for (const auto& child : inner->array)
    if (child.String("kind") == "CompoundStmt")
      return &child;
  return nullptr;
}

/** @brief Finds a call's referenced function or member without type-name matching. */
std::string CallName(const Json& node) {
  std::string name;
  Walk(node, [&](const Json& child) {
    if (!name.empty())
      return;
    if (child.String("kind") == "MemberExpr")
      name = child.String("name");
    else if (child.String("kind") == "DeclRefExpr") {
      const auto* ref = child.Get("referencedDecl");
      if (ref && (ref->String("kind") == "FunctionDecl" || ref->String("kind") == "CXXMethodDecl"))
        name = ref->String("name");
    }
  });
  return name.empty() ? "unresolved call" : name;
}

/** @brief Captures one direct statement boundary and its nested calls. */
SemanticStatement Statement(const Json& node, std::string_view source, const fs::path& path) {
  SemanticStatement result{node.String("kind"), Range(node, source, path), {}};
  Walk(node, [&](const Json& child) {
    if (child.String("kind") == "CallExpr" || child.String("kind") == "CXXMemberCallExpr")
      result.calls.push_back(CallName(child));
  });
  return result;
}

/** @brief Fingerprints bounded local quoted includes without executing project build scripts. */
bool Headers(const fs::path& sourcePath, const std::vector<fs::path>& includes,
             SemanticModel& model, std::string& error) {
  std::vector<fs::path> pending{sourcePath};
  std::set<fs::path> seen{sourcePath};
  while (!pending.empty()) {
    const auto current = pending.back();
    pending.pop_back();
    std::string text;
    if (!ReadFile(current, text, 2 * 1024 * 1024)) {
      error = "Header is unreadable or too large: " + current.string();
      return false;
    }
    std::size_t start = 0;
    while (start < text.size()) {
      const auto end = text.find('\n', start);
      const std::string_view line(text.data() + start,
                                  (end == std::string::npos ? text.size() : end) - start);
      const auto marker = line.find("#include");
      if (marker != std::string_view::npos &&
          line.substr(0, marker).find_first_not_of(" \t") == std::string_view::npos) {
        const auto quote = line.find('"', marker + 8);
        const auto close = quote == std::string_view::npos ? quote : line.find('"', quote + 1);
        if (close != std::string_view::npos && close > quote + 1) {
          const fs::path name(std::string(line.substr(quote + 1, close - quote - 1)));
          if (name.is_absolute() || name.string().find("..") != std::string::npos) {
            error = "Unsafe quoted header path";
            return false;
          }
          std::vector<fs::path> candidates{current.parent_path() / name};
          for (const auto& include : includes)
            candidates.push_back(include / name);
          fs::path selected;
          for (const auto& candidate : candidates)
            if (fs::is_regular_file(candidate)) {
              selected = candidate;
              break;
            }
          if (selected.empty()) {
            error = "Missing quoted header: " + name.string();
            return false;
          }
          bool safe = false;
          for (const auto& root : includes)
            safe |= SafePath(selected, root, false);
          safe |= SafePath(selected, sourcePath.parent_path(), false);
          if (!safe) {
            error = "Unsafe quoted header: " + selected.string();
            return false;
          }
          if (seen.insert(selected).second) {
            if (seen.size() > 64) {
              error = "Quoted header limit exceeded";
              return false;
            }
            std::string header;
            if (!ReadFile(selected, header, 2 * 1024 * 1024)) {
              error = "Header read failed";
              return false;
            }
            model.quotedHeaderSha256.emplace_back(selected, Levye::SHA256(header));
            pending.push_back(selected);
          }
        }
      }
      if (end == std::string::npos)
        break;
      start = end + 1;
    }
  }
  std::sort(model.quotedHeaderSha256.begin(), model.quotedHeaderSha256.end());
  return true;
}

/** @brief Normalizes only main-invocation identities and keeps other relations unresolved. */
bool Normalize(const std::vector<Json>& docs, std::string_view source, const fs::path& path,
               SemanticModel& model, std::string& error) {
  const Json* main = nullptr;
  for (const auto& doc : docs)
    if (doc.String("kind") == "FunctionDecl" && doc.String("name") == "main" && Body(doc)) {
      if (main) {
        error = "Ambiguous main definitions";
        return false;
      }
      main = &doc;
    }
  if (!main) {
    error = "No main definition in filtered AST";
    return false;
  }
  model.mainRange = Range(*main, source, path);
  if (!model.mainRange.valid || model.mainRange.macroExpanded) {
    error = "Invalid main source range";
    return false;
  }
  model.functions.push_back(
      {"main", "FunctionDecl", "main-filter:" + main->String("id"), path, model.mainRange});
  const auto* body = Body(*main);
  const Json* loop = nullptr;
  for (const auto& child : body->Get("inner")->array) {
    const auto kind = child.String("kind");
    if (kind == "WhileStmt") {
      if (loop) {
        error = "Multiple top-level frame loops";
        return false;
      }
      loop = &child;
    } else if (!loop)
      model.initialization.push_back(Statement(child, source, path));
    else
      model.cleanup.push_back(Statement(child, source, path));
  }
  if (loop) {
    const auto* inner = loop->Get("inner");
    if (inner)
      for (const auto& child : inner->array)
        if (child.String("kind") == "CompoundStmt") {
          if (const auto* statements = child.Get("inner"))
            for (const auto& statement : statements->array)
              model.frame.push_back(Statement(statement, source, path));
          break;
        }
  }
  std::set<std::string> identities;
  Walk(*main, [&](const Json& node) {
    const auto kind = node.String("kind");
    if (kind == "VarDecl" || kind == "ParmVarDecl") {
      SemanticDeclaration declaration;
      declaration.id = node.String("id");
      declaration.name = node.String("name");
      declaration.kind = kind;
      const auto* type = node.Get("type");
      declaration.type = type ? type->String("qualType") : "";
      declaration.desugaredType = type ? type->String("desugaredQualType") : "";
      declaration.typeAliasDeclId = type ? type->String("typeAliasDeclId") : "";
      declaration.range = Range(node, source, path);
      if (const auto* inner = node.Get("inner"))
        for (const auto& child : inner->array) {
          if (child.String("kind") == "TypeRef")
            continue;
          declaration.initializerKind = child.String("kind");
          declaration.initializerRange = Range(child, source, path);
          break;
        }
      declaration.constexprValue = node.True("constexpr");
      if (const auto* inner = node.Get("inner"))
        for (const auto& child : inner->array) {
          if (child.String("kind") == "TypeRef")
            continue;
          if (child.String("kind") == "ConstantExpr" || child.String("kind") == "IntegerLiteral")
            declaration.literalValue = child.String("value");
          break;
        }
      if (!declaration.id.empty() && identities.insert(declaration.id).second)
        model.declarations.push_back(std::move(declaration));
    } else if (kind == "DeclRefExpr") {
      SemanticReference ref;
      const auto* target = node.Get("referencedDecl");
      ref.declarationId = target ? target->String("id") : "";
      ref.name = target ? target->String("name") : "";
      ref.targetKind = target ? target->String("kind") : "";
      ref.range = Range(node, source, path);
      if (ref.range.valid && !ref.range.macroExpanded) {
        ref.spelling = std::string(source.substr(ref.range.begin, ref.range.end - ref.range.begin));
        if (!ref.spelling.ends_with(ref.name) ||
            (ref.spelling.size() > ref.name.size() &&
             ref.spelling[ref.spelling.size() - ref.name.size() - 1] != ':') ||
            !std::all_of(ref.spelling.begin(), ref.spelling.end(), [](unsigned char ch) {
              return std::isalnum(ch) || ch == '_' || ch == ':';
            }))
          ref.range.valid = false;
      }
      model.references.push_back(std::move(ref));
    } else if (kind == "MemberExpr") {
      SemanticMemberReference member;
      member.memberName = node.String("name");
      member.memberDeclarationId = node.String("referencedMemberDecl");
      member.range = Range(node, source, path);
      Walk(node, [&](const Json& child) {
        if (!member.baseDeclarationId.empty() || child.String("kind") != "DeclRefExpr")
          return;
        const auto* target = child.Get("referencedDecl");
        if (target)
          member.baseDeclarationId = target->String("id");
      });
      if (!member.baseDeclarationId.empty() && !member.memberDeclarationId.empty())
        model.memberReferences.push_back(std::move(member));
    } else if (kind == "CallExpr" || kind == "CXXMemberCallExpr")
      model.calls.push_back(CallName(node));
    else if (kind == "WhileStmt" || kind == "ForStmt" || kind == "DoStmt")
      ++model.loopCount;
    else if (kind == "IfStmt" || kind == "SwitchStmt")
      ++model.conditionalCount;
    else if (kind == "ReturnStmt" || kind == "BreakStmt" || kind == "ContinueStmt" ||
             kind == "GotoStmt")
      model.controlFlow.push_back(kind);
  });
  for (auto& ref : model.references) {
    ref.resolved = identities.contains(ref.declarationId);
    if (!ref.resolved)
      model.unresolved.push_back("External or unselected declaration: " + ref.name);
    if (!ref.range.valid)
      model.unresolved.push_back("Reference lacks a validated source range: " + ref.name);
  }
  for (const auto& declaration : model.declarations)
    if (!declaration.range.valid)
      model.unresolved.push_back("Declaration lacks a validated source range: " + declaration.name);
  model.unresolved.push_back(
      "Record definitions/traits are outside the main-only AST filter; type identity remains "
      "unresolved");
  model.normalizedBytes = sizeof(model) + source.size();
  for (const auto& d : model.declarations)
    model.normalizedBytes += sizeof(d) + d.id.size() + d.name.size() + d.type.size();
  model.normalizedBytes += model.references.size() * sizeof(SemanticReference);
  return true;
}
}  // namespace

std::optional<fs::path> DiscoverClangExecutable() {
  std::vector<fs::path> candidates;
#ifdef _WIN32
  if (const char* programFiles = std::getenv("ProgramFiles"))
    candidates.emplace_back(fs::path(programFiles) / "LLVM/bin/clang++.exe");
#elif defined(__APPLE__)
  candidates.emplace_back("/opt/homebrew/opt/llvm/bin/clang++");
  candidates.emplace_back("/usr/local/opt/llvm/bin/clang++");
  candidates.emplace_back("/usr/bin/clang++");
#else
  candidates.emplace_back("/usr/bin/clang++");
  candidates.emplace_back("/usr/local/bin/clang++");
#endif
  for (const auto& candidate : candidates) {
    std::error_code ec;
    const auto canonical = fs::canonical(candidate, ec);
    if (!ec && fs::is_regular_file(canonical, ec) && !ec)
      return canonical;
  }
  return std::nullopt;
}

ClangSemanticResult AnalyzeWithClang(const ClangSemanticRequest& request) {
  ClangSemanticResult result;
  const auto totalStart = Clock::now();
  const auto fail = [&](std::string message) {
    result.error = std::move(message);
    return result;
  };
  if (request.cppStandard != "c++17" && request.cppStandard != "c++20" &&
      request.cppStandard != "c++23")
    return fail("Unsupported C++ standard; raw compiler flags are not accepted");
  const auto requestedCompiler =
      request.compiler.empty() ? DiscoverClangExecutable().value_or(fs::path{}) : request.compiler;
  if (!requestedCompiler.is_absolute() || !request.projectRoot.is_absolute() ||
      !SafePath(request.source, request.projectRoot, false))
    return fail("Unsafe or missing compiler/project/source path");
  if (requestedCompiler.lexically_normal()
          .lexically_relative(request.projectRoot.lexically_normal())
          .string()
          .starts_with("..") == false)
    return fail("Project-owned compiler executables are not trusted");
  std::error_code ec;
  const auto compiler = fs::canonical(requestedCompiler, ec);
  if (ec || !fs::is_regular_file(compiler, ec) || ec)
    return fail("Clang executable missing");
  if (!compiler.lexically_relative(request.projectRoot.lexically_normal())
           .string()
           .starts_with(".."))
    return fail("Canonical compiler executable is project-owned");
  if (request.maxAstBytes < 4096 || request.maxAstBytes > 16 * 1024 * 1024 ||
      request.timeout.count() <= 0 || request.timeout > std::chrono::seconds(30))
    return fail("Invalid semantic resource limits");
  std::string source;
  if (!ReadFile(request.source, source, 2 * 1024 * 1024))
    return fail("Source is unreadable or exceeds 2 MiB");
  if (source.find('\0') != std::string::npos || !Utf8(source))
    return fail("Source has unsupported encoding");
  result.model.translationUnit = request.source;
  result.model.sourceSha256 = Levye::SHA256(source);
  for (const auto& include : request.includeDirectories) {
    bool reviewed = SafePath(include, request.projectRoot, true);
    for (const auto& root : request.reviewedExternalIncludeRoots)
      reviewed |= SafePath(include, root, true);
    if (!reviewed && std::getenv("HOME"))
      reviewed = SafePath(include,
                          fs::path(std::getenv("HOME")) / ".cache/levye/dependencies/raylib", true);
    if (!reviewed)
      return fail("Unreviewed include directory: " + include.string());
  }
  if (!Headers(request.source, request.includeDirectories, result.model, result.error))
    return result;
  ProcessRequest version;
  version.executable = compiler;
  version.workingDirectory = request.projectRoot;
  version.arguments = {"--version"};
  version.timeout = std::chrono::seconds(3);
  version.stdoutLimit = 8192;
  version.stderrLimit = 8192;
  version.environment = {{"PATH", "/usr/bin:/bin"}, {"LANG", "C"}};
#ifdef _WIN32
  version.environment.clear();
  if (const char* systemRoot = std::getenv("SystemRoot"))
    version.environment["SystemRoot"] = systemRoot;
  if (const char* temp = std::getenv("TEMP"))
    version.environment["TEMP"] = temp;
  if (const char* tmp = std::getenv("TMP"))
    version.environment["TMP"] = tmp;
  version.environment["PATH"] = compiler.parent_path().string();
#endif
  const auto identity = RunNativeProcess(version);
  result.model.compilerInvocationCount = 1;
  if (identity.outcome != ProcessOutcome::Exited || identity.exitCode != 0 ||
      identity.standardOutput.find("clang version") == std::string::npos)
    return fail("Executable did not identify as supported Clang");
  result.compilerVersion = identity.standardOutput.substr(0, identity.standardOutput.find('\n'));
  const auto versionAt = result.compilerVersion.find("clang version");
  const auto numberAt = versionAt == std::string::npos
                            ? versionAt
                            : result.compilerVersion.find_first_of("0123456789", versionAt + 13);
  int major = 0;
  if (numberAt == std::string::npos ||
      std::from_chars(result.compilerVersion.data() + numberAt,
                      result.compilerVersion.data() + result.compilerVersion.size(), major)
              .ec != std::errc{} ||
      major < 16 || major > 25)
    return fail("Unsupported Clang major version (supported: 16–25)");
  ProcessRequest process = version;
  process.arguments = {
      "-std=" + request.cppStandard, "-fsyntax-only", "-Xclang", "-ast-dump=json", "-Xclang",
      "-ast-dump-filter=main"};
  for (const auto& include : request.includeDirectories)
    process.arguments.push_back("-I" + include.string());
  process.arguments.push_back(request.source.string());
  process.timeout = request.timeout;
  process.stdoutLimit = request.maxAstBytes;
  process.stderrLimit = 1024 * 1024;
  const auto start = Clock::now();
  auto executed = RunNativeProcess(process);
  ++result.model.compilerInvocationCount;
  result.model.compilerMilliseconds =
      std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
  result.processOutcome = executed.outcome;
  result.diagnostics = std::move(executed.standardError);
  result.model.astBytes = executed.standardOutput.size();
  result.model.retainedAstBytes = executed.standardOutput.size();
  if (executed.outcome != ProcessOutcome::Exited)
    return fail("Clang process did not complete normally: " + executed.error);
  if (executed.exitCode != 0)
    return fail("Clang rejected the source; see diagnostics");
  const auto parseStart = Clock::now();
  std::vector<Json> documents;
  if (!JsonReader(executed.standardOutput).Read(documents))
    return fail("Malformed or excessive Clang AST JSON");
  if (!Normalize(documents, source, request.source, result.model, result.error))
    return result;
  result.model.parseMilliseconds =
      std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - parseStart).count();
  // Inspect user record definitions separately. Their AST IDs remain scoped to
  // these invocations and are deliberately never joined to main by type name.
  std::set<std::string> recordNames;
  for (const auto& declaration : result.model.declarations) {
    const auto& name =
        declaration.desugaredType.empty() ? declaration.type : declaration.desugaredType;
    if (name.empty() || name.size() > 80 || !std::isalpha(static_cast<unsigned char>(name.front())))
      continue;
    if (!std::all_of(name.begin(), name.end(),
                     [](unsigned char ch) { return std::isalnum(ch) || ch == '_' || ch == ':'; }))
      continue;
    if (name != "bool" && name != "int" && name != "float" && name != "double" && name != "long" &&
        name != "char")
      recordNames.insert(name);
  }
  if (recordNames.size() > 8)
    return fail("Too many record filters for bounded inspection");
  std::set<std::string> pendingRecords = recordNames;
  std::set<std::string> inspectedRecords;
  while (!pendingRecords.empty()) {
    const std::string name = *pendingRecords.begin();
    pendingRecords.erase(pendingRecords.begin());
    if (!inspectedRecords.insert(name).second)
      continue;
    if (inspectedRecords.size() > 8)
      return fail("Too many recursive record filters");
    if (Clock::now() - totalStart > std::chrono::seconds(30))
      return fail("Semantic inspection exceeded total time budget");
    ProcessRequest recordProcess = process;
    recordProcess.arguments[5] = "-ast-dump-filter=" + name;
    const auto recordStart = Clock::now();
    auto recordOutput = RunNativeProcess(recordProcess);
    ++result.model.compilerInvocationCount;
    result.model.compilerMilliseconds +=
        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - recordStart).count();
    result.model.astBytes += recordOutput.standardOutput.size();
    if (result.model.astBytes > 32 * 1024 * 1024)
      return fail("Semantic inspection exceeded total AST byte budget");
    result.model.retainedAstBytes =
        std::max(result.model.retainedAstBytes, recordOutput.standardOutput.size());
    if (recordOutput.outcome != ProcessOutcome::Exited || recordOutput.exitCode != 0)
      return fail("Bounded record inspection failed for " + name + " (outcome " +
                  std::to_string(static_cast<int>(recordOutput.outcome)) + ", exit " +
                  std::to_string(recordOutput.exitCode) + ", signal " +
                  std::to_string(recordOutput.terminationSignal) + "): " + recordOutput.error +
                  recordOutput.standardError.substr(0, 200));
    const auto recordParseStart = Clock::now();
    std::vector<Json> recordDocs;
    if (!JsonReader(recordOutput.standardOutput).Read(recordDocs))
      return fail("Malformed record AST for " + name);
    const auto base = name.substr(name.rfind(':') == std::string::npos ? 0 : name.rfind(':') + 1);
    std::size_t found = 0;
    for (const auto& doc : recordDocs) {
      if ((doc.String("kind") != "CXXRecordDecl" && doc.String("kind") != "RecordDecl") ||
          doc.String("name") != base || !doc.True("completeDefinition"))
        continue;
      SemanticRecord record;
      record.name = base;
      record.filterName = name;
      record.scopedId = "record-filter:" + name + ":" + doc.String("id");
      record.range = LocatedRange(doc, result.model, source, request.source, record.sourceFile);
      if (!record.range.valid)
        result.model.unresolved.push_back("Record range or header provenance unresolved: " + name);
      const auto* traits = doc.Get("definitionData");
      record.triviallyCopyable = traits && traits->True("isTriviallyCopyable");
      record.standardLayout = traits && traits->True("isStandardLayout");
      if (const auto* inner = doc.Get("inner"))
        for (const auto& field : inner->array) {
          if (field.String("kind") != "FieldDecl")
            continue;
          const auto* type = field.Get("type");
          record.fields.emplace_back(field.String("name"), type ? type->String("qualType") : "");
        }
      for (const auto& [fieldName, fieldType] : record.fields) {
        if (!record.triviallyCopyable || !record.standardLayout)
          break;
        (void)fieldName;
        std::string nested = fieldType;
        if (const auto bracket = nested.find('['); bracket != std::string::npos)
          nested.resize(bracket);
        while (!nested.empty() && nested.back() == ' ')
          nested.pop_back();
        if (nested.empty() || nested.size() > 80 ||
            !std::isalpha(static_cast<unsigned char>(nested.front())) ||
            !std::all_of(nested.begin(), nested.end(), [](unsigned char ch) {
              return std::isalnum(ch) || ch == '_' || ch == ':';
            }))
          continue;
        if (nested == "bool" || nested == "char" || nested == "short" || nested == "int" ||
            nested == "long" || nested == "float" || nested == "double" || nested == "unsigned")
          continue;
        if (!inspectedRecords.contains(nested))
          pendingRecords.insert(nested);
      }
      result.model.records.push_back(std::move(record));
      ++found;
      Walk(doc, [&](const Json& member) {
        if (member.String("kind") != "CXXMethodDecl" || !Body(member))
          return;
        SemanticFunction function;
        function.name = member.String("name");
        function.kind = "CXXMethodDecl";
        function.scopedId = "record-filter:" + name + ":" + member.String("id");
        function.range =
            LocatedRange(member, result.model, source, request.source, function.sourceFile);
        if (!function.range.valid)
          result.model.unresolved.push_back("Method range unresolved: " + function.name);
        result.model.functions.push_back(std::move(function));
      });
    }
    if (!found)
      result.model.unresolved.push_back("No record definition found for type candidate: " + name);
    if (found > 1)
      result.model.unresolved.push_back("Ambiguous record filter matched multiple definitions: " +
                                        name);
    result.model.parseMilliseconds +=
        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - recordParseStart)
            .count();
  }
  for (const auto& record : result.model.records)
    result.model.normalizedBytes +=
        sizeof(record) + record.name.size() +
        record.fields.size() * sizeof(std::pair<std::string, std::string>);
  std::set<std::string> aliasNames;
  for (const auto& declaration : result.model.declarations)
    if (!declaration.typeAliasDeclId.empty() && !declaration.type.empty() &&
        declaration.type.size() <= 80 &&
        std::isalpha(static_cast<unsigned char>(declaration.type.front())) &&
        std::all_of(declaration.type.begin(), declaration.type.end(),
                    [](unsigned char ch) { return std::isalnum(ch) || ch == '_' || ch == ':'; }))
      aliasNames.insert(declaration.type);
  if (aliasNames.size() > 8)
    return fail("Too many alias filters for bounded inspection");
  for (const auto& name : aliasNames) {
    if (Clock::now() - totalStart > std::chrono::seconds(30))
      return fail("Semantic inspection exceeded total time budget");
    ProcessRequest aliasProcess = process;
    aliasProcess.arguments[5] = "-ast-dump-filter=" + name;
    const auto aliasStart = Clock::now();
    auto aliasOutput = RunNativeProcess(aliasProcess);
    ++result.model.compilerInvocationCount;
    result.model.compilerMilliseconds +=
        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - aliasStart).count();
    result.model.astBytes += aliasOutput.standardOutput.size();
    result.model.retainedAstBytes =
        std::max(result.model.retainedAstBytes, aliasOutput.standardOutput.size());
    if (result.model.astBytes > 32 * 1024 * 1024 || aliasOutput.outcome != ProcessOutcome::Exited ||
        aliasOutput.exitCode != 0)
      return fail("Bounded alias inspection failed for " + name);
    const auto aliasParseStart = Clock::now();
    std::vector<Json> aliasDocs;
    if (!JsonReader(aliasOutput.standardOutput).Read(aliasDocs))
      return fail("Malformed alias AST for " + name);
    const auto base = name.substr(name.rfind(':') == std::string::npos ? 0 : name.rfind(':') + 1);
    std::size_t found = 0;
    for (const auto& doc : aliasDocs) {
      if ((doc.String("kind") != "TypeAliasDecl" && doc.String("kind") != "TypedefDecl") ||
          doc.String("name") != base)
        continue;
      SemanticAlias alias;
      alias.name = base;
      alias.filterName = name;
      const auto* type = doc.Get("type");
      alias.underlyingType = type ? type->String("qualType") : "";
      alias.range = LocatedRange(doc, result.model, source, request.source, alias.sourceFile);
      result.model.aliases.push_back(std::move(alias));
      ++found;
    }
    if (found != 1)
      result.model.unresolved.push_back("Alias definition is missing or ambiguous: " + name);
    result.model.parseMilliseconds +=
        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - aliasParseStart)
            .count();
  }
  for (const auto& alias : result.model.aliases)
    result.model.normalizedBytes += sizeof(alias) + alias.name.size() + alias.underlyingType.size();
  std::set<std::string> constantNames;
  for (const auto& reference : result.model.references) {
    const auto& name = reference.spelling.empty() ? reference.name : reference.spelling;
    if (reference.resolved || reference.targetKind != "VarDecl" || name.empty() ||
        name.size() > 80 || !std::isalpha(static_cast<unsigned char>(name.front())))
      continue;
    if (std::all_of(name.begin(), name.end(),
                    [](unsigned char ch) { return std::isalnum(ch) || ch == '_' || ch == ':'; }))
      constantNames.insert(name);
  }
  if (constantNames.size() > 8)
    return fail("Too many constant filters for bounded inspection");
  for (const auto& name : constantNames) {
    if (Clock::now() - totalStart > std::chrono::seconds(30))
      return fail("Semantic inspection exceeded total time budget");
    ProcessRequest constantProcess = process;
    constantProcess.arguments[5] = "-ast-dump-filter=" + name;
    const auto constantStart = Clock::now();
    auto constantOutput = RunNativeProcess(constantProcess);
    ++result.model.compilerInvocationCount;
    result.model.compilerMilliseconds +=
        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - constantStart).count();
    result.model.astBytes += constantOutput.standardOutput.size();
    if (result.model.astBytes > 32 * 1024 * 1024)
      return fail("Semantic inspection exceeded total AST byte budget");
    result.model.retainedAstBytes =
        std::max(result.model.retainedAstBytes, constantOutput.standardOutput.size());
    if (constantOutput.outcome != ProcessOutcome::Exited || constantOutput.exitCode != 0)
      return fail("Bounded constant inspection failed for " + name + " (outcome " +
                  std::to_string(static_cast<int>(constantOutput.outcome)) + ", exit " +
                  std::to_string(constantOutput.exitCode) + ", signal " +
                  std::to_string(constantOutput.terminationSignal) + "): " + constantOutput.error +
                  constantOutput.standardError.substr(0, 200));
    const auto constantParseStart = Clock::now();
    std::vector<Json> constantDocs;
    if (!JsonReader(constantOutput.standardOutput).Read(constantDocs))
      return fail("Malformed constant AST for " + name);
    const auto base = name.substr(name.rfind(':') == std::string::npos ? 0 : name.rfind(':') + 1);
    std::size_t found = 0;
    for (const auto& doc : constantDocs) {
      if (doc.String("kind") != "VarDecl" || doc.String("name") != base || !doc.True("constexpr"))
        continue;
      SemanticConstant constant;
      constant.name = base;
      constant.filterName = name;
      constant.scopedId = "constant-filter:" + name + ":" + doc.String("id");
      constant.range = LocatedRange(doc, result.model, source, request.source, constant.sourceFile);
      if (!constant.range.valid)
        result.model.unresolved.push_back("Constant range or header provenance unresolved: " +
                                          name);
      const auto* type = doc.Get("type");
      constant.type = type ? type->String("qualType") : "";
      if (const auto* inner = doc.Get("inner"))
        for (const auto& child : inner->array) {
          if (child.String("kind") == "ConstantExpr" || child.String("kind") == "IntegerLiteral")
            constant.literalValue = child.String("value");
          break;
        }
      result.model.constants.push_back(std::move(constant));
      ++found;
    }
    if (!found)
      result.model.unresolved.push_back("No constexpr value found for external variable: " + name);
    if (found > 1)
      result.model.unresolved.push_back("Ambiguous constant filter matched multiple definitions: " +
                                        name);
    result.model.parseMilliseconds +=
        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - constantParseStart)
            .count();
  }
  for (const auto& constant : result.model.constants)
    result.model.normalizedBytes += sizeof(constant) + constant.name.size() + constant.type.size() +
                                    constant.literalValue.size();
  std::string current;
  if (!ReadFile(request.source, current, 2 * 1024 * 1024) ||
      Levye::SHA256(current) != result.model.sourceSha256)
    return fail("Source changed during semantic inspection");
  for (const auto& [header, fingerprint] : result.model.quotedHeaderSha256)
    if (!ReadFile(header, current, 2 * 1024 * 1024) || Levye::SHA256(current) != fingerprint)
      return fail("Quoted header changed during semantic inspection: " + header.string());
  if (Clock::now() - totalStart > std::chrono::seconds(30))
    return fail("Semantic inspection exceeded total time budget");
  result.success = true;
  return result;
}
}  // namespace LevyeCLI
