#include "CMakeFileAPI.hpp"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string_view>

namespace Levye {
namespace {
namespace fs = std::filesystem;

/** @brief Small JSON value type for bounded CMake reply inspection. */
struct Json {
  enum class Kind { Null, Boolean, Number, String, Array, Object } kind = Kind::Null;
  std::string scalar;
  std::vector<Json> array;
  std::map<std::string, Json> object;

  const Json* Get(std::string_view key) const {
    if (kind != Kind::Object)
      return nullptr;
    const auto item = object.find(std::string(key));
    return item == object.end() ? nullptr : &item->second;
  }
  std::string String(std::string_view key) const {
    const auto* value = Get(key);
    return value && value->kind == Kind::String ? value->scalar : "";
  }
  std::optional<std::size_t> Index(std::string_view key) const {
    const auto* value = Get(key);
    if (!value || value->kind != Kind::Number)
      return std::nullopt;
    std::size_t index = 0;
    const auto result =
        std::from_chars(value->scalar.data(), value->scalar.data() + value->scalar.size(), index);
    if (result.ec != std::errc{} || result.ptr != value->scalar.data() + value->scalar.size())
      return std::nullopt;
    return index;
  }
  bool True(std::string_view key) const {
    const auto* value = Get(key);
    return value && value->kind == Kind::Boolean && value->scalar == "true";
  }
};

/** @brief Parses only JSON syntax, with input-size and nesting bounds supplied by callers. */
class JsonParser {
 public:
  explicit JsonParser(std::string_view text) : text_(text) {}
  bool Parse(Json& value) {
    Skip();
    return Value(value, 0) && (Skip(), position_ == text_.size());
  }

 private:
  void Skip() {
    while (position_ < text_.size() && (text_[position_] == ' ' || text_[position_] == '\n' ||
                                        text_[position_] == '\r' || text_[position_] == '\t'))
      ++position_;
  }
  bool Take(char expected) {
    Skip();
    if (position_ >= text_.size() || text_[position_] != expected)
      return false;
    ++position_;
    return true;
  }
  bool String(std::string& result) {
    if (!Take('"'))
      return false;
    while (position_ < text_.size()) {
      const unsigned char ch = static_cast<unsigned char>(text_[position_++]);
      if (ch == '"')
        return true;
      if (ch < 0x20)
        return false;
      if (ch != '\\') {
        result += static_cast<char>(ch);
        continue;
      }
      if (position_ == text_.size())
        return false;
      const char escaped = text_[position_++];
      switch (escaped) {
        case '"':
          result += '"';
          break;
        case '\\':
          result += '\\';
          break;
        case '/':
          result += '/';
          break;
        case 'b':
          result += '\b';
          break;
        case 'f':
          result += '\f';
          break;
        case 'n':
          result += '\n';
          break;
        case 'r':
          result += '\r';
          break;
        case 't':
          result += '\t';
          break;
        case 'u': {
          if (position_ + 4 > text_.size())
            return false;
          unsigned code = 0;
          for (int i = 0; i < 4; ++i) {
            const char digit = text_[position_++];
            code <<= 4;
            if (digit >= '0' && digit <= '9')
              code += digit - '0';
            else if (digit >= 'a' && digit <= 'f')
              code += digit - 'a' + 10;
            else if (digit >= 'A' && digit <= 'F')
              code += digit - 'A' + 10;
            else
              return false;
          }
          if (code >= 0xD800 && code <= 0xDFFF)
            return false;  // Reply paths with UTF-16 surrogate escapes require review.
          if (code < 0x80)
            result += static_cast<char>(code);
          else if (code < 0x800) {
            result += static_cast<char>(0xC0 | (code >> 6));
            result += static_cast<char>(0x80 | (code & 0x3F));
          } else {
            result += static_cast<char>(0xE0 | (code >> 12));
            result += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
            result += static_cast<char>(0x80 | (code & 0x3F));
          }
          break;
        }
        default:
          return false;
      }
    }
    return false;
  }
  bool Value(Json& value, unsigned depth) {
    if (depth > 48 || position_ >= text_.size())
      return false;
    Skip();
    if (position_ >= text_.size())
      return false;
    const char ch = text_[position_];
    if (ch == '"') {
      value.kind = Json::Kind::String;
      return String(value.scalar);
    }
    if (ch == '[') {
      value.kind = Json::Kind::Array;
      ++position_;
      if (Take(']'))
        return true;
      do {
        if (value.array.size() >= 16384)
          return false;
        Json child;
        if (!Value(child, depth + 1))
          return false;
        value.array.push_back(std::move(child));
        if (Take(']'))
          return true;
      } while (Take(','));
      return false;
    }
    if (ch == '{') {
      value.kind = Json::Kind::Object;
      ++position_;
      if (Take('}'))
        return true;
      do {
        if (value.object.size() >= 16384)
          return false;
        std::string key;
        if (!String(key) || !Take(':'))
          return false;
        Json child;
        if (!Value(child, depth + 1) ||
            !value.object.emplace(std::move(key), std::move(child)).second)
          return false;
        if (Take('}'))
          return true;
      } while (Take(','));
      return false;
    }
    const std::string_view remainder = text_.substr(position_);
    for (const auto literal : {"true", "false", "null"})
      if (remainder.starts_with(literal)) {
        value.kind = literal[0] == 'n' ? Json::Kind::Null : Json::Kind::Boolean;
        value.scalar = literal;
        position_ += std::char_traits<char>::length(literal);
        return true;
      }
    const auto begin = position_;
    if (ch == '-')
      ++position_;
    if (position_ >= text_.size() || !std::isdigit(static_cast<unsigned char>(text_[position_])))
      return false;
    if (text_[position_] == '0')
      ++position_;
    else
      while (position_ < text_.size() && std::isdigit(static_cast<unsigned char>(text_[position_])))
        ++position_;
    if (position_ < text_.size() && text_[position_] == '.') {
      ++position_;
      if (position_ == text_.size() || !std::isdigit(static_cast<unsigned char>(text_[position_])))
        return false;
      while (position_ < text_.size() && std::isdigit(static_cast<unsigned char>(text_[position_])))
        ++position_;
    }
    if (position_ < text_.size() && (text_[position_] == 'e' || text_[position_] == 'E')) {
      ++position_;
      if (position_ < text_.size() && (text_[position_] == '+' || text_[position_] == '-'))
        ++position_;
      if (position_ == text_.size() || !std::isdigit(static_cast<unsigned char>(text_[position_])))
        return false;
      while (position_ < text_.size() && std::isdigit(static_cast<unsigned char>(text_[position_])))
        ++position_;
    }
    value.kind = Json::Kind::Number;
    value.scalar = text_.substr(begin, position_ - begin);
    return true;
  }
  std::string_view text_;
  std::size_t position_ = 0;
};

/** @brief Reads a bounded regular JSON reply without following symlinks. */
bool ReadJson(const fs::path& path, Json& json, std::string& error, std::size_t& totalBytes) {
  std::error_code ec;
  if (!fs::is_regular_file(fs::symlink_status(path, ec)) || ec) {
    error = "Missing or unsafe File API reply: " + path.string();
    return false;
  }
  const auto size = fs::file_size(path, ec);
  if (ec || size > 16 * 1024 * 1024 || totalBytes > 64 * 1024 * 1024 - size) {
    error = "File API reply exceeds the 16 MiB per-file or 64 MiB total limit: " + path.string();
    return false;
  }
  totalBytes += static_cast<std::size_t>(size);
  std::ifstream input(path, std::ios::binary);
  const std::string text(std::istreambuf_iterator<char>{input}, {});
  if (!input || input.bad() || !JsonParser(text).Parse(json)) {
    error = "Malformed File API JSON reply: " + path.string();
    return false;
  }
  return true;
}

/** @brief Restricts reply references to a single filename inside the reply directory. */
bool ReplyName(std::string_view name) {
  if (name.empty() || name.size() > 240 || name == "." || name == "..")
    return false;
  for (const unsigned char ch : name)
    if (!std::isalnum(ch) && ch != '-' && ch != '_' && ch != '.')
      return false;
  return name.ends_with(".json");
}

/** @brief Prevents control characters and oversized fields from reaching diagnostics. */
bool SafeField(std::string_view value) {
  if (value.empty() || value.size() > 4096)
    return false;
  for (const unsigned char ch : value)
    if (ch < 0x20 || ch == 0x7F)
      return false;
  return true;
}

bool SamePath(const fs::path& actual, const fs::path& expected) {
  if (actual.empty() || expected.empty())
    return false;
  std::error_code leftError, rightError;
  const auto left = fs::weakly_canonical(actual, leftError);
  const auto right = fs::weakly_canonical(expected, rightError);
  return !leftError && !rightError && left == right;
}

/** @brief Rejects symlink components inside the File API directory tree. */
bool SafeReplyTree(const fs::path& buildDirectory) {
  fs::path current = buildDirectory;
  for (const auto& part : fs::path(".cmake/api/v1/reply")) {
    current /= part;
    std::error_code ec;
    if (!fs::is_directory(fs::symlink_status(current, ec)) || ec)
      return false;
  }
  return true;
}

const std::vector<Json>* Array(const Json& value, std::string_view key) {
  const auto* child = value.Get(key);
  return child && child->kind == Json::Kind::Array ? &child->array : nullptr;
}

std::string PathClass(const std::string& name, const fs::path& source, const fs::path& build,
                      bool generated) {
  const fs::path path(name);
  for (const auto& part : path)
    if (part == "..")
      return "unresolved path traversal";
  auto unsafeBelow = [](fs::path base, const fs::path& relative) {
    for (const auto& part : relative) {
      base /= part;
      std::error_code ec;
      if (fs::is_symlink(fs::symlink_status(base, ec)))
        return true;
    }
    return false;
  };
  if (!path.is_absolute())
    return unsafeBelow(source, path) ? "unsafe symlink"
           : generated               ? "generated/project-relative"
                                     : "project-relative";
  std::error_code sourceError, buildError, pathError;
  const auto canonicalSource = fs::weakly_canonical(source, sourceError);
  const auto canonicalBuild = fs::weakly_canonical(build, buildError);
  const auto canonicalPath = fs::weakly_canonical(path, pathError);
  if (sourceError || buildError || pathError)
    return "unresolved path";
  const auto normalized = canonicalPath.generic_string();
  const auto src = canonicalSource.generic_string() + "/";
  const auto bin = canonicalBuild.generic_string() + "/";
  if (normalized.starts_with(src)) {
    const auto relative = canonicalPath.lexically_relative(canonicalSource);
    return unsafeBelow(canonicalSource, relative) ? "unsafe symlink"
           : generated                            ? "generated/project"
                                                  : "project";
  }
  if (normalized.starts_with(bin)) {
    const auto relative = canonicalPath.lexically_relative(canonicalBuild);
    return unsafeBelow(canonicalBuild, relative) ? "unsafe symlink" : "generated/build";
  }
  return "external dependency";
}
}  // namespace

ConfiguredDiscovery ReadCMakeFileAPI(const fs::path& projectRoot, const fs::path& buildDirectory) {
  ConfiguredDiscovery result;
  std::error_code ec;
  if (buildDirectory.empty() || !fs::is_directory(fs::symlink_status(buildDirectory, ec)) || ec) {
    result.error = "--cmake-build-dir must name an existing nonsymlink directory.";
    return result;
  }
  const auto reply = buildDirectory / ".cmake/api/v1/reply";
  if (!SafeReplyTree(buildDirectory) || !fs::is_directory(fs::symlink_status(reply, ec)) || ec) {
    result.error = "No existing CMake File API reply directory in the supplied build directory.";
    return result;
  }
  std::string latest;
  std::string latestFailure;
  std::size_t entries = 0;
  for (fs::directory_iterator it(reply, ec), end; !ec && it != end; it.increment(ec)) {
    if (++entries > 4096) {
      result.error = "File API reply directory exceeds 4096 entries.";
      return result;
    }
    const auto name = it->path().filename().string();
    if (name.starts_with("index-") && name.ends_with(".json") && ReplyName(name) && name > latest)
      latest = name;
    if (name.starts_with("error-") && name.ends_with(".json") && ReplyName(name) &&
        name > latestFailure)
      latestFailure = name;
  }
  if (!latestFailure.empty() && (latest.empty() || latestFailure.substr(6) > latest.substr(6))) {
    result.error =
        "The newest File API index reports a failed CMake configuration; older "
        "successful replies may be stale.";
    return result;
  }
  if (ec || latest.empty()) {
    result.error = "No readable CMake File API index reply found.";
    return result;
  }
  Json index;
  std::size_t totalBytes = 0;
  if (!ReadJson(reply / latest, index, result.error, totalBytes))
    return result;
  const auto* objects = Array(index, "objects");
  if (!objects) {
    result.error = "File API index has no objects array.";
    return result;
  }
  std::string codemodelName;
  for (const auto& object : *objects) {
    if (object.String("kind") != "codemodel")
      continue;
    const auto* version = object.Get("version");
    if (!version || version->Index("major") != 2) {
      result.error = "Unsupported File API codemodel major version.";
      return result;
    }
    codemodelName = object.String("jsonFile");
    break;
  }
  if (!ReplyName(codemodelName)) {
    result.error = "Missing or unsafe codemodel-v2 reply reference.";
    return result;
  }
  Json model;
  if (!ReadJson(reply / codemodelName, model, result.error, totalBytes))
    return result;
  const auto* paths = model.Get("paths");
  if (model.String("kind") != "codemodel" || !paths || !model.Get("version") ||
      model.Get("version")->Index("major") != 2) {
    result.error = "Invalid or unsupported codemodel-v2 reply.";
    return result;
  }
  result.sourceDirectory = paths->String("source");
  result.binaryDirectory = paths->String("build");
  if (!SafeField(result.sourceDirectory) || !SafeField(result.binaryDirectory) ||
      !fs::path(result.sourceDirectory).is_absolute() ||
      !fs::path(result.binaryDirectory).is_absolute() ||
      !SamePath(result.sourceDirectory, projectRoot) ||
      !SamePath(result.binaryDirectory, buildDirectory)) {
    result.error =
        "File API source or binary directory does not match the requested project/build directory.";
    return result;
  }
  const auto* configurations = Array(model, "configurations");
  if (!configurations || configurations->empty() || configurations->size() > 16) {
    result.error = "Missing or ambiguous File API configurations (limit 16).";
    return result;
  }
  for (const auto& configuration : *configurations) {
    const std::string configName = configuration.String("name");
    if (!configName.empty() && !SafeField(configName)) {
      result.error = "Unsafe File API configuration name.";
      return result;
    }
    result.configurations.push_back(configName.empty() ? "(default)" : configName);
    result.facts.push_back(
        {"configuration", result.configurations.back(), "present", DiscoveryState::ConfiguredFact});
    const auto* projects = Array(configuration, "projects");
    const auto* targets = Array(configuration, "targets");
    const auto* directories = Array(configuration, "directories");
    if (!projects || !targets || !directories || targets->size() > 512 ||
        directories->size() > 512) {
      result.error = "Malformed or oversized File API project/target/directory list.";
      return result;
    }
    for (const auto& project : *projects) {
      const auto name = project.String("name");
      if (!SafeField(name)) {
        result.error = "Unsafe File API project name.";
        return result;
      }
      if (!name.empty() &&
          std::find(result.projects.begin(), result.projects.end(), name) == result.projects.end())
        result.projects.push_back(name);
      result.facts.push_back({"project", name, "configured", DiscoveryState::ConfiguredFact});
    }
    for (const auto& directory : *directories) {
      const auto projectIndex = directory.Index("projectIndex");
      if ((directory.Get("projectIndex") && (!projectIndex || *projectIndex >= projects->size())) ||
          directory.String("source").empty() || directory.String("build").empty()) {
        result.error = "Invalid File API directory/project reference.";
        return result;
      }
    }
    for (const auto& project : *projects) {
      ConfiguredProject detail;
      detail.name = project.String("name");
      const auto* indexes = Array(project, "directoryIndexes");
      if (!indexes) {
        result.error = "File API project has no directory references.";
        return result;
      }
      for (const auto& item : *indexes) {
        if (item.kind != Json::Kind::Number) {
          result.error = "Malformed File API project directory index.";
          return result;
        }
        std::size_t index = 0;
        const auto parsed =
            std::from_chars(item.scalar.data(), item.scalar.data() + item.scalar.size(), index);
        if (parsed.ec != std::errc{} || parsed.ptr != item.scalar.data() + item.scalar.size() ||
            index >= directories->size()) {
          result.error = "Invalid File API project directory index.";
          return result;
        }
        detail.sourceDirectories.push_back((*directories)[index].String("source"));
        detail.binaryDirectories.push_back((*directories)[index].String("build"));
      }
      result.projectDetails.push_back(std::move(detail));
    }
    std::set<std::string> ids;
    for (const auto& target : *targets) {
      if (!SafeField(target.String("id")) || !ids.insert(target.String("id")).second) {
        result.error = "Missing or duplicate File API target ID.";
        return result;
      }
    }
    for (const auto& targetRef : *targets) {
      const auto filename = targetRef.String("jsonFile");
      const auto projectIndex = targetRef.Index("projectIndex");
      const auto directoryIndex = targetRef.Index("directoryIndex");
      if (!ReplyName(filename) || !projectIndex || *projectIndex >= projects->size() ||
          !directoryIndex || *directoryIndex >= directories->size()) {
        result.error = "Unsafe or invalid File API target reference.";
        return result;
      }
      Json targetJson;
      if (!ReadJson(reply / filename, targetJson, result.error, totalBytes))
        return result;
      ConfiguredTarget target;
      target.configuration = configName.empty() ? "(default)" : configName;
      target.name = targetJson.String("name");
      target.id = targetJson.String("id");
      target.type = targetJson.String("type");
      target.project = (*projects)[*projectIndex].String("name");
      const auto* directory = &(*directories)[*directoryIndex];
      target.sourceDirectory = directory->String("source");
      target.binaryDirectory = directory->String("build");
      const auto* targetPaths = targetJson.Get("paths");
      const auto* targetVersion = targetJson.Get("codemodelVersion");
      if (target.id != targetRef.String("id") || target.name != targetRef.String("name") ||
          !SafeField(target.name) || !SafeField(target.id) || !SafeField(target.type) ||
          !SafeField(target.project) || !SafeField(target.sourceDirectory) ||
          !SafeField(target.binaryDirectory) || !targetPaths ||
          (targetVersion && targetVersion->Index("major") != 2) ||
          targetPaths->String("source") != target.sourceDirectory ||
          targetPaths->String("build") != target.binaryDirectory) {
        result.error = "Target reply identity does not match its codemodel reference.";
        return result;
      }
      if (const auto* deps = Array(targetJson, "dependencies"))
        for (const auto& dep : *deps) {
          const auto id = dep.String("id");
          if (!SafeField(id)) {
            result.error = "Malformed target dependency reference.";
            return result;
          }
          target.dependencies.push_back(id);
          result.facts.push_back({"dependency", target.name, id, DiscoveryState::ConfiguredFact});
          if (!ids.contains(id))
            result.warnings.push_back("Dependency " + id +
                                      " is not a build-system target in configuration " +
                                      target.configuration + ".");
        }
      if (const auto* groups = Array(targetJson, "compileGroups")) {
        if (groups->size() > 256) {
          result.error = "Target exceeds 256 compile groups.";
          return result;
        }
        for (const auto& group : *groups) {
          ConfiguredCompileGroup parsed;
          parsed.language = group.String("language");
          if (const auto* standard = group.Get("languageStandard"))
            parsed.standard = standard->String("standard");
          result.facts.push_back(
              {"standard", target.name + ":" + parsed.language,
               parsed.standard.empty() ? "unreported" : parsed.standard,
               parsed.standard.empty() ? DiscoveryState::Unknown : DiscoveryState::ConfiguredFact});
          if (const auto* includes = Array(group, "includes"))
            for (const auto& include : *includes) {
              parsed.includes.push_back(include.String("path"));
              result.facts.push_back(
                  {"include", target.name, parsed.includes.back(), DiscoveryState::ConfiguredFact});
            }
          if (const auto* definitions = Array(group, "defines"))
            for (const auto& definition : *definitions) {
              parsed.definitions.push_back(definition.String("define"));
              result.facts.push_back({"definition", target.name, parsed.definitions.back(),
                                      DiscoveryState::ConfiguredFact});
            }
          if (const auto* options = Array(group, "compileCommandFragments"))
            for (const auto& option : *options) {
              parsed.options.push_back(option.String("fragment"));
              result.facts.push_back({"compile option", target.name, parsed.options.back(),
                                      DiscoveryState::ConfiguredFact});
            }
          target.compileGroups.push_back(std::move(parsed));
        }
      }
      if (const auto* sources = Array(targetJson, "sources")) {
        if (sources->size() > 8192) {
          result.error = "Target exceeds 8192 source entries.";
          return result;
        }
        for (const auto& source : *sources) {
          ConfiguredSource parsed;
          parsed.path = source.String("path");
          if (!SafeField(parsed.path)) {
            result.error = "Malformed target source path.";
            return result;
          }
          parsed.generated = source.True("isGenerated");
          parsed.ownership = PathClass(parsed.path, projectRoot, buildDirectory, parsed.generated);
          result.facts.push_back({"source", target.name,
                                  parsed.path + " [" + parsed.ownership + "]",
                                  DiscoveryState::ConfiguredFact});
          if (const auto group = source.Index("compileGroupIndex")) {
            if (*group >= target.compileGroups.size()) {
              result.error = "Source references an invalid compile group.";
              return result;
            }
            parsed.compileGroup = static_cast<int>(*group);
          }
          target.sources.push_back(std::move(parsed));
        }
      }
      if (const auto* link = targetJson.Get("link"))
        if (const auto* fragments = Array(*link, "commandFragments"))
          for (const auto& fragment : *fragments) {
            target.linkFragments.push_back(fragment.String("fragment"));
            result.facts.push_back({"link fragment", target.name, target.linkFragments.back(),
                                    DiscoveryState::ConfiguredFact});
          }
      result.facts.push_back({"link", target.name,
                              target.linkFragments.empty() ? "unreported" : "fragments reported",
                              target.linkFragments.empty() ? DiscoveryState::Unknown
                                                           : DiscoveryState::ConfiguredFact});
      result.facts.push_back({"target", target.name, target.type, DiscoveryState::ConfiguredFact});
      result.targets.push_back(std::move(target));
    }
  }
  result.warnings.push_back(
      "Configured replies are observations of an earlier CMake run; matching paths do not "
      "prove freshness or that project scripts were trustworthy.");
  if (result.configurations.size() > 1)
    result.warnings.push_back(
        "Multiple configurations are reported separately; no single "
        "effective configuration is selected.");
  return result;
}
}  // namespace Levye
