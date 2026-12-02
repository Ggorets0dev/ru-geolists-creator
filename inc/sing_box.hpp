#ifndef SING_BOX_HPP
#define SING_BOX_HPP

#include <optional>
#include <string>
#include <vector>
#include "main_sources.hpp"

struct SingBoxRuleSetSource {
    std::string section;
    fs::path jsonPath;
};

std::optional<std::vector<SingBoxRuleSetSource>> generateSingBoxRuleSets(
    const std::vector<DownloadedSourcePair>& sources,
    const SourcesStorage& storage
);

std::optional<std::vector<fs::path>> compileSingBoxRuleSets(
    const fs::path& binaryPath,
    const fs::path& targetDir,
    const std::vector<SingBoxRuleSetSource>& jsonSources
);

#endif // SING_BOX_HPP
