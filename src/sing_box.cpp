#include "sing_box.hpp"

#include <fstream>
#include <map>
#include <set>
#include <string>
#include <sys/wait.h>
#include <unistd.h>

#include <fmt/format.h>
#include <json/json.h>

#include "build_tools.hpp"
#include "common.hpp"
#include "filter.hpp"
#include "fs_utils_temp.hpp"
#include "log.hpp"
#include "net_convert.hpp"

std::optional<std::vector<SingBoxRuleSetSource>> generateSingBoxRuleSets(
    const std::vector<DownloadedSourcePair>& sources,
    const SourcesStorage& storage
) {
    std::vector<SingBoxRuleSetSource> rulesetsSources;

    struct SectionData {
        std::set<std::string> fullDomains;
        std::set<std::string> suffixDomains;
        std::set<std::string> keywordDomains;
        std::set<std::string> regexDomains;
        std::set<std::string> uniqueIps;
        size_t fixedDomains = 0;
        size_t skippedDomains = 0;
        size_t skippedIps = 0;
    };

    try {
        std::map<std::string, SectionData> groupedData;

        // ===================
        // FILL ARRAYS WITH SUBNETS AND DOMAINS
        // ===================
        for (const auto& [sourceId, filePath] : sources) {
            const auto& source = storage.at(sourceId);
            auto& data = groupedData[source.section];

            std::ifstream file(filePath);
            if (!file.is_open()) {
                LOG_WARNING("Failed to open source file for Sing-Box RuleSet: {}", filePath.string());
                continue;
            }

            std::string line;
            while (std::getline(file, line)) {
                const std::string trimmed = trimWhitespace(line);
                if (trimmed.empty() || trimmed[0] == '#' || trimmed[0] == '!') {
                    continue;
                }

                if (source.inetType == Source::InetType::DOMAIN) {
                    const auto parsed = parseDomainRule(trimmed);
                    if (!parsed.has_value()) {
                        ++data.skippedDomains;
                        continue;
                    }
                    if (parsed->wasFixed) {
                        ++data.fixedDomains;
                    }

                    switch (parsed->type) {
                        case ParsedDomainRule::Type::DOMAIN:
                            data.fullDomains.insert(parsed->value);
                            data.suffixDomains.insert("." + parsed->value);
                            break;
                        case ParsedDomainRule::Type::FULL:
                            data.fullDomains.insert(parsed->value);
                            break;
                        case ParsedDomainRule::Type::KEYWORD:
                            data.keywordDomains.insert(parsed->value);
                            break;
                        case ParsedDomainRule::Type::REGEXP:
                            data.regexDomains.insert(parsed->value);
                            break;
                    }
                } else if (source.inetType == Source::InetType::IP) {
                    if (auto normalized = NetUtils::Convert::normalizeIpCidr(trimmed); normalized.has_value()) {
                        data.uniqueIps.insert(std::move(*normalized));
                    } else {
                        ++data.skippedIps;
                    }
                } else {
                    LOG_WARNING("Unknown inet type for source ID {} in section [{}], skipping",
                                source.id, source.section);
                    break;
                }
            }
        }
        // ===================

        // ===================
        // CREATE JSON RULESET FILE WITH ARRAYS
        // ===================
        for (const auto& [sectionName, data] : groupedData) {
            if (data.fixedDomains > 0 || data.skippedDomains > 0) {
                LOG_WARNING("Sing-Box domain sanitization [{}]: fixed {} entries, skipped {} invalid entries",
                            sectionName, data.fixedDomains, data.skippedDomains);
            }
            if (data.skippedIps > 0) {
                LOG_WARNING("Sing-Box IP CIDR sanitization [{}]: skipped {} invalid entries",
                            sectionName, data.skippedIps);
            }

            const bool hasDomains = !data.fullDomains.empty() || !data.suffixDomains.empty() ||
                                    !data.keywordDomains.empty() || !data.regexDomains.empty();
            const bool hasIps = !data.uniqueIps.empty();

            if (!hasDomains && !hasIps) {
                continue;
            }

            const FS::Utils::Temp::SessionTempFileRegistry registry(sectionName);
            const fs::path ruleSetJsonPath = registry.createTempFileDetached("json")->path;

            Json::Value root;
            root["version"] = 1;

            Json::Value rulesArray(Json::arrayValue);

            if (hasDomains) {
                Json::Value domainRule;
                if (!data.fullDomains.empty()) {
                    Json::Value domainArray(Json::arrayValue);
                    for (const auto& d : data.fullDomains) domainArray.append(d);
                    domainRule["domain"] = domainArray;
                }

                if (!data.suffixDomains.empty()) {
                    Json::Value suffixArray(Json::arrayValue);
                    for (const auto& d : data.suffixDomains) suffixArray.append(d);
                    domainRule["domain_suffix"] = suffixArray;
                }

                if (!data.keywordDomains.empty()) {
                    Json::Value keywordArray(Json::arrayValue);
                    for (const auto& d : data.keywordDomains) keywordArray.append(d);
                    domainRule["domain_keyword"] = keywordArray;
                }

                if (!data.regexDomains.empty()) {
                    Json::Value regexArray(Json::arrayValue);
                    for (const auto& d : data.regexDomains) regexArray.append(d);
                    domainRule["domain_regex"] = regexArray;
                }

                rulesArray.append(domainRule);
            }

            if (hasIps) {
                Json::Value ipRule;
                Json::Value ipArray(Json::arrayValue);
                for (const auto& ip : data.uniqueIps) ipArray.append(ip);
                ipRule["ip_cidr"] = ipArray;

                rulesArray.append(ipRule);
            }

            root["rules"] = rulesArray;

            std::ofstream outFile(ruleSetJsonPath);
            if (!outFile.is_open()) {
                LOG_WARNING("Failed to open JSON RuleSet file for writing: {}", ruleSetJsonPath.string());
                continue;
            }

            Json::StreamWriterBuilder builder;
            builder["indentation"] = "  ";
            std::unique_ptr<Json::StreamWriter> writer(builder.newStreamWriter());
            writer->write(root, &outFile);

            if (!outFile.good()) {
                LOG_WARNING("Failed to write JSON RuleSet file: {}", ruleSetJsonPath.string());
                continue;
            }

            rulesetsSources.push_back({sectionName, ruleSetJsonPath});
        }
        // ===================

    } catch (const std::exception& e) {
        LOG_ERROR("Exception while generating Sing-Box RuleSets: {}", e.what());
        return std::nullopt;
    } catch (...) {
        LOG_ERROR("Unknown exception while generating Sing-Box RuleSets");
        return std::nullopt;
    }

    return rulesetsSources;
}

std::optional<std::vector<fs::path>> compileSingBoxRuleSets(
    const fs::path& binaryPath,
    const fs::path& targetDir,
    const std::vector<SingBoxRuleSetSource>& jsonSources
) {
    if (!fs::exists(binaryPath) || jsonSources.empty()) {
        return std::nullopt;
    }

    std::vector<fs::path> rulesetsPaths;
    rulesetsPaths.reserve(jsonSources.size());

    for (const auto& [section, jsonPath] : jsonSources) {
        const std::string ruleSetSrsFilename = fmt::format("{}-{}.{}",
            RULESET_BASE_FILENAME,
            section,
            SING_RS_FILES_EXT);

        const fs::path ruleSetSrsPath = targetDir / ruleSetSrsFilename;

        const pid_t pid = fork();
        if (pid == 0) {
            const std::string binStr = binaryPath.string();
            const std::string binName = binaryPath.filename().string();
            const std::string jsonStr = jsonPath.string();
            const std::string srsStr = ruleSetSrsPath.string();

            execl(binStr.c_str(),
                  binName.c_str(),
                  "rule-set",
                  "compile",
                  jsonStr.c_str(),
                  "-o",
                  srsStr.c_str(),
                  nullptr);
            _exit(127);
        }

        if (pid < 0) {
            LOG_ERROR("Failed to fork process for compiling Sing-Box RuleSet: {}", section);
            continue;
        }

        int status = 0;
        if (waitpid(pid, &status, 0) < 0) {
            LOG_ERROR("waitpid failed while compiling Sing-Box RuleSet: {}", section);
            continue;
        }

        if (WIFEXITED(status) && WEXITSTATUS(status) == 0 && fs::exists(ruleSetSrsPath)) {
            LOG_INFO("Compiled ruleset from json to srs for section: {}", section);
            rulesetsPaths.push_back(ruleSetSrsPath);
        } else {
            LOG_WARNING("Failed to compile json to srs for section: {} (exit status: {})",
                        section, WIFEXITED(status) ? WEXITSTATUS(status) : -1);
        }
    }

    if (!rulesetsPaths.empty()) {
        return rulesetsPaths;
    }

    return std::nullopt;
}
