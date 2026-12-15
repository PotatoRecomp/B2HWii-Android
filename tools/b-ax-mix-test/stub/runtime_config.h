#pragma once
#include <filesystem>
#include <optional>
#include <string>
namespace RuntimeConfigFile {
inline bool g_mixWorker = false;
inline std::optional<std::filesystem::path> ExecutableDirectory() {
    return std::filesystem::path(AX_TEST_COEF_DIR);
}
inline std::string PathToUtf8(const std::filesystem::path& p) { return p.string(); }
inline bool AudioMixWorkerEnabled(bool) { return g_mixWorker; }
}
