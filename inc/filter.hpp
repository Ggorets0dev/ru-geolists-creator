#ifndef FILTER_HPP
#define FILTER_HPP

#include <optional>
#include <string>
#include <fs_utils.hpp>

#include "net_types_base.hpp"
#include "main_sources.hpp"

bool checkAddressByLists(const std::string& addr, const NetTypes::ListIPv4& ipv4, const NetTypes::ListIPv6& ipv6);

bool checkFileByIPvLists(const fs::path& path, const NetTypes::ListIPvxPair& listsPair, bool applyFix);

void parseAddressFile(const fs::path& path, NetTypes::ListIPvxPair& listsPair);

bool isUrl(const std::string& str);

void filterDownloadsByWhitelist(const std::vector<DownloadedSourcePair>& downloadedFiles);

struct ParsedDomainRule {
    enum class Type {
        DOMAIN,
        FULL,
        KEYWORD,
        REGEXP
    };

    Type type;
    std::string value;
    bool wasFixed = false;
};

bool isValidDomain(const std::string& domain);

std::optional<std::string> extractDomainFromLine(const std::string& line);

std::optional<ParsedDomainRule> parseDomainRule(const std::string& rawLine);

bool extractDomainsInPlace(const std::string& filePath);

#endif // FILTER_HPP
