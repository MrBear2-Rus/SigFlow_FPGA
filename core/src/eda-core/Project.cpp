#include "Project.h"

#include "Platform.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <system_error>

namespace eda {
namespace {

bool WriteAtomic(const std::filesystem::path& path, const Json& value, std::string& error) {
    std::error_code errorCode;
    std::filesystem::create_directories(path.parent_path(), errorCode);

    const std::filesystem::path temporary = std::filesystem::path(path).concat(".tmp");
    {
        std::ofstream out(temporary, std::ios::trunc | std::ios::binary);
        if (!out) {
            error = "unable to write project file: " + temporary.string();
            return false;
        }
        out << value.dump(2) << "\n";
        if (!out) {
            error = "unable to flush project file: " + temporary.string();
            return false;
        }
    }

    errorCode.clear();
    std::filesystem::rename(temporary, path, errorCode);
    if (errorCode) {
        // Windows 下 rename 到已存在目标会失败：先移除目标再重试。
        std::error_code removeError;
        std::filesystem::remove(path, removeError);
        errorCode.clear();
        std::filesystem::rename(temporary, path, errorCode);
    }
    if (errorCode) {
        error = "unable to replace project file: " + errorCode.message();
        std::error_code cleanupError;
        std::filesystem::remove(temporary, cleanupError);
        return false;
    }
    return true;
}

} // namespace

bool JsonProject::Load(const std::filesystem::path& projectFile, std::string& error) {
    std::ifstream input(projectFile, std::ios::binary);
    if (!input) {
        error = "project file not found: " + projectFile.string();
        return false;
    }
    const std::string content((std::istreambuf_iterator<char>(input)),
                              std::istreambuf_iterator<char>());
    Json document;
    try {
        document = Json::parse(content);
    } catch (const std::exception& parseError) {
        error = std::string("invalid project file: ") + parseError.what();
        return false;
    }
    if (!document.is_object()) {
        error = "project file must be a JSON object";
        return false;
    }
    if (!document.contains("build") || !document["build"].is_object()) {
        document["build"] = Json::object();
    }
    if (!document.contains("paths") || !document["paths"].is_object()) {
        document["paths"] = Json::object();
    }
    if (!document["paths"].contains("source_files") || !document["paths"]["source_files"].is_array()) {
        document["paths"]["source_files"] = Json::array();
    }
    path_ = projectFile;
    document_ = std::move(document);
    loaded_ = true;
    return true;
}

bool JsonProject::Save(std::string& error) {
    if (!loaded_) {
        error = "no project loaded";
        return false;
    }
    return WriteAtomic(path_, document_, error);
}

Json& JsonProject::SourceArray() {
    if (!document_.contains("paths") || !document_["paths"].is_object()) {
        document_["paths"] = Json::object();
    }
    if (!document_["paths"].contains("source_files") ||
        !document_["paths"]["source_files"].is_array()) {
        document_["paths"]["source_files"] = Json::array();
    }
    return document_["paths"]["source_files"];
}

std::string JsonProject::TopModule() const {
    if (document_.contains("build") && document_["build"].is_object() &&
        document_["build"].contains("top_module") &&
        document_["build"]["top_module"].is_array() &&
        !document_["build"]["top_module"].empty() &&
        document_["build"]["top_module"][0].is_string()) {
        return document_["build"]["top_module"][0].get<std::string>();
    }
    return {};
}

void JsonProject::SetTopModule(const std::string& name) {
    if (!document_.contains("build") || !document_["build"].is_object()) {
        document_["build"] = Json::object();
    }
    document_["build"]["top_module"] = Json::array({name});
}

std::vector<std::filesystem::path> JsonProject::SourceFiles() const {
    std::vector<std::filesystem::path> files;
    if (document_.contains("paths") && document_["paths"].is_object() &&
        document_["paths"].contains("source_files") &&
        document_["paths"]["source_files"].is_array()) {
        for (const auto& entry : document_["paths"]["source_files"]) {
            if (entry.is_string()) {
                // 工程文件里的路径是 UTF-8。Windows 上直接构造 path 会把每个字节
                // 当成一个宽字符（见 Platform.h），中文/空格路径会因此找不到文件。
                files.emplace_back(platform::PathFromUtf8(entry.get<std::string>()));
            }
        }
    }
    return files;
}

bool JsonProject::AddSourceFile(const std::filesystem::path& file, std::string& error) {
    if (!loaded_) {
        error = "no project loaded";
        return false;
    }
    const std::string value = platform::PathToUtf8(file);
    Json& sources = SourceArray();
    for (const auto& entry : sources) {
        if (entry.is_string() && entry.get<std::string>() == value) {
            return true; // 幂等
        }
    }
    sources.push_back(value);
    return true;
}

bool JsonProject::RemoveSourceFile(const std::filesystem::path& file, std::string& error) {
    if (!loaded_) {
        error = "no project loaded";
        return false;
    }
    const std::string value = platform::PathToUtf8(file);
    Json& sources = SourceArray();
    for (auto it = sources.begin(); it != sources.end(); ++it) {
        if (it->is_string() && it->get<std::string>() == value) {
            sources.erase(it);
            return true;
        }
    }
    error = "source file not present in project: " + value;
    return false;
}

std::vector<std::string> JsonProject::IncludeDirs() const {
    std::vector<std::string> out;
    if (document_.contains("rtl") && document_["rtl"].is_object() &&
        document_["rtl"].contains("include_dirs") &&
        document_["rtl"]["include_dirs"].is_array()) {
        for (const auto& d : document_["rtl"]["include_dirs"]) {
            if (d.is_string()) out.push_back(d.get<std::string>());
        }
    }
    return out;
}

void JsonProject::SetIncludeDirs(const std::vector<std::string>& dirs) {
    if (!document_.contains("rtl") || !document_["rtl"].is_object()) {
        document_["rtl"] = Json::object();
    }
    document_["rtl"]["include_dirs"] = dirs;
}

std::vector<std::string> JsonProject::LibraryDirs() const {
    std::vector<std::string> out;
    if (document_.contains("rtl") && document_["rtl"].is_object() &&
        document_["rtl"].contains("library_dirs") &&
        document_["rtl"]["library_dirs"].is_array()) {
        for (const auto& d : document_["rtl"]["library_dirs"]) {
            if (d.is_string()) out.push_back(d.get<std::string>());
        }
    }
    return out;
}

void JsonProject::SetLibraryDirs(const std::vector<std::string>& dirs) {
    if (!document_.contains("rtl") || !document_["rtl"].is_object()) {
        document_["rtl"] = Json::object();
    }
    document_["rtl"]["library_dirs"] = dirs;
}

std::vector<std::pair<std::string, std::string>> JsonProject::Defines() const {
    std::vector<std::pair<std::string, std::string>> out;
    if (document_.contains("rtl") && document_["rtl"].is_object() &&
        document_["rtl"].contains("defines") &&
        document_["rtl"]["defines"].is_object()) {
        for (const auto& kv : document_["rtl"]["defines"].items()) {
            out.emplace_back(kv.key(), kv.value().is_string() ? kv.value().get<std::string>()
                                                              : kv.value().dump());
        }
    }
    return out;
}

void JsonProject::SetDefines(const std::vector<std::pair<std::string, std::string>>& defines) {
    if (!document_.contains("rtl") || !document_["rtl"].is_object()) {
        document_["rtl"] = Json::object();
    }
    Json obj = Json::object();
    for (const auto& kv : defines) obj[kv.first] = kv.second;
    document_["rtl"]["defines"] = std::move(obj);
}

std::vector<std::string> JsonProject::TopModules() const {
    std::vector<std::string> out;
    if (document_.contains("rtl") && document_["rtl"].is_object() &&
        document_["rtl"].contains("top_modules") &&
        document_["rtl"]["top_modules"].is_array()) {
        for (const auto& t : document_["rtl"]["top_modules"]) {
            if (t.is_object() && t.contains("module") && t["module"].is_string()) {
                out.push_back(t["module"].get<std::string>());
            } else if (t.is_string()) {
                out.push_back(t.get<std::string>());
            }
        }
    }
    if (out.empty()) {
        const std::string primary = TopModule();
        if (!primary.empty()) out.push_back(primary);
    }
    return out;
}

void JsonProject::SetTopModules(const std::vector<std::string>& modules) {
    if (!document_.contains("rtl") || !document_["rtl"].is_object()) {
        document_["rtl"] = Json::object();
    }
    Json arr = Json::array();
    for (std::size_t i = 0; i < modules.size(); ++i) {
        arr.push_back({{"top_id", "top:" + modules[i]},
                       {"module", modules[i]},
                       {"primary", i == 0}});
    }
    document_["rtl"]["top_modules"] = std::move(arr);
    if (!modules.empty()) {
        SetTopModule(modules.front());
    }
}

} // namespace eda
