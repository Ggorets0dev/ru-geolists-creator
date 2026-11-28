#include "url_handle.hpp"
#include "log.hpp"
#include "exception.hpp"
#include "libnetwork_settings.hpp"

#include <curl/curl.h>
#include <fstream>
#include <algorithm>
#include <thread>
#include <regex>

#include "fs_utils_temp.hpp"

#define GITHUB_TOKEN_HEADER             "Authorization: Bearer "

#define USER_AGENT                      "RGLC"

static size_t writeToFileCallback(void* contents, size_t size, size_t nmemb, void* userp) {
    auto* outFile = static_cast<std::ofstream*>(userp);
    size_t totalSize = size * nmemb;

    if (outFile->is_open()) {
        outFile->write(static_cast<char*>(contents), totalSize);
    }

    return totalSize;
}

NetUtils::CurlSession::CurlSession()
    : handle_(curl_easy_init()) {}

NetUtils::CurlSession::~CurlSession() {
    if (handle_) {
        curl_easy_cleanup(static_cast<CURL*>(handle_));
        handle_ = nullptr;
    }
}

NetUtils::CurlSession::CurlSession(CurlSession&& other) noexcept
    : handle_(other.handle_) {
    other.handle_ = nullptr;
}

NetUtils::CurlSession& NetUtils::CurlSession::operator=(CurlSession&& other) noexcept {
    if (this != &other) {
        if (handle_) {
            curl_easy_cleanup(static_cast<CURL*>(handle_));
        }
        handle_ = other.handle_;
        other.handle_ = nullptr;
    }
    return *this;
}

// Curl guard (RAII)
struct CurlResourceGuard {
    CURL* curl;
    bool ownsCurl;
    curl_slist* headers;

    CurlResourceGuard(CURL* c, const bool owns = true) : curl(c), ownsCurl(owns), headers(nullptr) {}
    ~CurlResourceGuard() {
        if (headers) curl_slist_free_all(headers);
        if (curl) {
            if (ownsCurl) {
                curl_easy_cleanup(curl);
            } else {
                curl_easy_reset(curl);
            }
        }
    }
};

static bool isUrlAccessible(const std::string& url, const char* httpHeader = nullptr, long* outResponseCode = nullptr,
                            CURL* externalCurl = nullptr, CURLcode* outCurlCode = nullptr) {
    const bool ownsCurl = (externalCurl == nullptr);
    CURL* curl = ownsCurl ? curl_easy_init() : externalCurl;
    if (!curl) {
        throw CurlError(fmt::format("Failed to initialize cURL handle for URL '{}'", url), CURLE_FAILED_INIT);
    }

    if (!ownsCurl) {
        curl_easy_reset(curl);
    }

    CurlResourceGuard guard(curl, ownsCurl);

    long responseCode = 0;
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_NOBODY, 1L);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, gLibNetworkSettings.curlOperationTimeoutSec);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, gLibNetworkSettings.curlConnectionTimeoutSec);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, USER_AGENT);

    if (httpHeader && *httpHeader) {
        guard.headers = curl_slist_append(guard.headers, httpHeader);
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, guard.headers);
    }

    CURLcode res = curl_easy_perform(curl);

    if (res == CURLE_OK) {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &responseCode);
    }

    if (outCurlCode) {
        *outCurlCode = res;
    }

    if (outResponseCode) {
        *outResponseCode = responseCode;
    }

    return (res == CURLE_OK && responseCode >= 200 && responseCode < 400);
}

static void downloadFile(const std::string& url, const std::string& filePath, const char* httpHeader = nullptr,
                         CURL* externalCurl = nullptr) {
    std::ofstream outFile(filePath, std::ios::binary);
    if (!outFile.is_open()) {
        throw std::ios_base::failure(FILE_OPEN_ERROR_MSG + filePath);
    }

    const bool ownsCurl = (externalCurl == nullptr);
    CURL* curl = ownsCurl ? curl_easy_init() : externalCurl;
    if (!curl) {
        throw CurlError(fmt::format("Failed to initialize cURL handle for URL '{}'", url), CURLE_FAILED_INIT);
    }

    if (!ownsCurl) {
        curl_easy_reset(curl);
    }

    CurlResourceGuard guard(curl, ownsCurl);
    long responseCode = 0;

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_USERAGENT, USER_AGENT);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeToFileCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &outFile);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, gLibNetworkSettings.curlOperationTimeoutSec);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, gLibNetworkSettings.curlConnectionTimeoutSec);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);

    if (httpHeader && *httpHeader) {
        guard.headers = curl_slist_append(guard.headers, httpHeader);
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, guard.headers);
    }

    const CURLcode res = curl_easy_perform(curl);

    if (res == CURLE_OK) {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &responseCode);
    } else {
        throw CurlError(fmt::format("Failed to download file from '{}' to '{}'", url, filePath), res);
    }

    if (responseCode < 200 || responseCode >= 400) {
        throw CurlError(
            fmt::format("HTTP error {} while downloading file from '{}' to '{}'", responseCode, url, filePath),
            CURLE_HTTP_RETURNED_ERROR,
            responseCode
        );
    }
}

static std::vector<std::string> downloadGhAssetsReq(const Json::Value& value, const std::vector<std::string>& fileNames, const fs::path& dirPath) {
    std::vector<std::string> downloads;
    downloads.reserve(fileNames.size());

    if (value.isMember("assets") && value["assets"].isArray()) {
        const Json::Value& assets = value["assets"];
        for (const auto& asset : assets) {
            if (std::find(fileNames.begin(), fileNames.end(), asset["name"].asString()) == fileNames.end()) {
                continue;
            }

            if (const bool status = NetUtils::tryDownloadFile(asset["browser_download_url"].asString(), dirPath / asset["name"].asString()); !status) {
                return downloads;
            }

            downloads.push_back(dirPath / asset["name"].asString());
        }
    }

    return downloads;
}

static bool tryAccessGhAssetsReq(const Json::Value& value, const std::vector<std::string>& fileNames) {
    bool isAccessed = true;
    size_t checksCount = 0;

    if (value.isMember("assets") && value["assets"].isArray()) {
        const Json::Value& assets = value["assets"];
        for (const auto& asset : assets) {
            const std::string assetName = asset["name"].asString();
            if (std::find(fileNames.begin(), fileNames.end(), assetName) == fileNames.end()) {
                continue;
            }

            const std::string downloadUrl = asset["browser_download_url"].asString();
            long responseCode = 0;
            if (!isUrlAccessible(downloadUrl, nullptr, &responseCode)) {
                LOG_WARNING("GitHub release asset '{}' at '{}' is inaccessible (HTTP {})",
                            assetName, downloadUrl, responseCode);
                isAccessed = false;
            }
            ++checksCount;
        }
    }

    return isAccessed && checksCount > 0;
}

static std::string genGithubTokenHeader(const std::string& token) {
    return GITHUB_TOKEN_HEADER + token;
}

bool NetUtils::tryAccessUrl(const std::string& url, const char* httpHeader, long* outResponseCode, CurlSession* session) {
    CurlSession localSession;
    CURL* sharedCurl = static_cast<CURL*>(session ? session->raw() : localSession.raw());

    long responseCode = 0;
    CURLcode curlCode = CURLE_OK;

    for (unsigned int i = 0; i < gLibNetworkSettings.connectAttemptsCount; ++i) {
        responseCode = 0;
        curlCode = CURLE_OK;

        if (isUrlAccessible(url, httpHeader, &responseCode, sharedCurl, &curlCode)) {
            if (outResponseCode) {
                *outResponseCode = responseCode;
            }
            return true;
        }

        const unsigned int attempt = i + 1;
        const unsigned int maxAttempts = gLibNetworkSettings.connectAttemptsCount;

        if (responseCode > 0) {
            LOG_WARNING("Access attempt {}/{} failed for URL '{}' (HTTP {})",
                attempt, maxAttempts, url, responseCode);
            if (responseCode == 404) {
                break;
            }
        } else if (curlCode != CURLE_OK) {
            LOG_WARNING("Access attempt {}/{} failed for URL '{}': {}",
                attempt, maxAttempts, url, curl_easy_strerror(curlCode));
        } else {
            LOG_WARNING("Access attempt {}/{} failed for URL '{}'",
                attempt, maxAttempts, url);
        }

        if (attempt < maxAttempts) {
            LOG_WARNING("Retrying in {}s...", gLibNetworkSettings.connectAttemptDelaySec);
            std::this_thread::sleep_for(std::chrono::seconds(gLibNetworkSettings.connectAttemptDelaySec));
        }
    }

    if (outResponseCode) {
        *outResponseCode = responseCode;
    }

    LOG_ERROR("Failed to access URL '{}' after {} attempts", url, gLibNetworkSettings.connectAttemptsCount);
    return false;
}

bool NetUtils::tryDownloadFromGithub(const std::string& url, const std::string& filePath, const std::string& apiToken) {
    const std::string tokenHeader = genGithubTokenHeader(apiToken);

    if (!apiToken.empty()) {
        return tryDownloadFile(url, filePath, tokenHeader.c_str());
    }

    return tryDownloadFile(url, filePath);
}

std::pair<std::string, std::string> NetUtils::makeAsIpRangesUrls(const int asn) {
    static const std::string apiTemplate = "https://raw.githubusercontent.com/ipverse/as-ip-blocks/refs/heads/master/as/{}/{}";
    return {
        fmt::format(apiTemplate, asn, "ipv4-aggregated.txt"),
        fmt::format(apiTemplate, asn, "ipv6-aggregated.txt")
    };
}

bool NetUtils::getAsIpRangesUrls(const int asn, std::vector<std::string>& urls, CurlSession* session) {
    CurlSession localSession;
    CurlSession* activeSession = session ? session : &localSession;

    const auto [urlv4, urlv6] = makeAsIpRangesUrls(asn);
    long responseCode = 0;

    bool status = tryAccessUrl(urlv4, nullptr, &responseCode, activeSession);
    if (status && responseCode == 200) {
        urls.push_back(urlv4);
    } else {
        LOG_WARNING("Failed to access AS CIDR url: {} (IPv4)", urlv4);
        return false;
    }

    status = tryAccessUrl(urlv6, nullptr, &responseCode, activeSession);
    if (status && responseCode == 200) {
        urls.push_back(urlv6);
    } else {
        LOG_WARNING("Failed to access AS CIDR url: {} (IPv6)", urlv6);
    }

    return true;
}

std::vector<std::string> NetUtils::downloadGithubReleaseAssets(const std::string& url,
    const std::vector<std::string>& fileNames,
    const fs::path& dirPath,
    const std::string& apiToken) {

    bool status;
    FS::Utils::Temp::SessionTempFileRegistry tempFileReg;

    try {
        auto urlApi = convertToGithubApi(url);
        Json::Value value;
        auto reqFile = tempFileReg.createTempFile("json");

        status = tryDownloadFromGithub(urlApi, reqFile.lock()->path, apiToken);

        if (!status) {
            LOG_WARNING("Failed perform Github API request: {}", urlApi);
            return {};
        }

        status = readJsonFromFile(reqFile.lock()->path, value);

        if (!status) {
            LOG_WARNING("Failed read Github API request: {}", urlApi);
            return {};
        }

        return downloadGhAssetsReq(value, fileNames, dirPath);
    } catch (...) {
        return {};
    }
}

bool NetUtils::tryAccessGithubReleaseAssets(const std::string& url, const std::vector<std::string>& assets, const std::string& apiToken) {
    bool status;
    FS::Utils::Temp::SessionTempFileRegistry tempFileReg;

    try {
        auto urlApi = convertToGithubApi(url);
        Json::Value value;
        auto reqFile = tempFileReg.createTempFile("json");

        status = tryDownloadFromGithub(urlApi, reqFile.lock()->path, apiToken);

        if (!status) {
            LOG_WARNING("Failed perform Github API request: {}", urlApi);
            return false;
        }

        status = readJsonFromFile(reqFile.lock()->path, value);

        if (!status) {
            LOG_WARNING("Failed read Github API request: {}", urlApi);
            return false;
        }

        return tryAccessGhAssetsReq(value, assets);
    } catch (const std::exception& e) {
        LOG_ERROR("Exception while accessing GitHub release assets for '{}': {}", url, e.what());
        return false;
    } catch (...) {
        LOG_ERROR("Unknown error while accessing GitHub release assets for '{}'", url);
        return false;
    }
}

std::string NetUtils::convertToGithubApi(const std::string& repoUrl) {
    const std::regex re(R"(github\.com/([^/]+)/([^/]+))");

    if (std::smatch match; std::regex_search(repoUrl, match, re)) {
        const std::string owner = match[1];
        std::string repo = match[2];

        if (repo.size() > 4 && repo.substr(repo.size() - 4) == ".git") {
            repo.erase(repo.size() - 4);
        }

        return "https://api.github.com/repos/" + owner + "/" + repo + "/releases/latest";
    }

    throw std::invalid_argument("Invalid GitHub URL");
}

bool NetUtils::tryDownloadFile(const std::string& url, const std::string& filePath, const char* httpHeader, CurlSession* session) {
    CurlSession localSession;
    CURL* sharedCurl = static_cast<CURL*>(session ? session->raw() : localSession.raw());

    for (unsigned int i = 0; i < gLibNetworkSettings.downloadAttemptCount; ++i) {
        try {
            downloadFile(url, filePath, httpHeader, sharedCurl);
            return true;
        } catch (const CurlError& e) {
            const unsigned int attempt = i + 1;
            const unsigned int maxAttempts = gLibNetworkSettings.downloadAttemptCount;

            LOG_WARNING("Download attempt {}/{} failed for '{}': {}", attempt, maxAttempts, url, e.what());

            if (e.getHttpCode() == 404) {
                break;
            }

            if (attempt < maxAttempts) {
                LOG_WARNING("Retrying in {}s...", gLibNetworkSettings.downloadAttemptDelaySec);
                std::this_thread::sleep_for(std::chrono::seconds(gLibNetworkSettings.downloadAttemptDelaySec));
            }
        } catch (const std::exception& e) {
            const unsigned int attempt = i + 1;
            const unsigned int maxAttempts = gLibNetworkSettings.downloadAttemptCount;

            LOG_WARNING("Download attempt {}/{} failed for '{}': {}", attempt, maxAttempts, url, e.what());

            if (attempt < maxAttempts) {
                LOG_WARNING("Retrying in {}s...", gLibNetworkSettings.downloadAttemptDelaySec);
                std::this_thread::sleep_for(std::chrono::seconds(gLibNetworkSettings.downloadAttemptDelaySec));
            }
        }
    }

    LOG_ERROR("Failed to download requested file from '{}' after {} attempts", url, gLibNetworkSettings.downloadAttemptCount);

    std::error_code ec;
    fs::remove(filePath, ec);

    return false;
}

NetTypes::AddressType NetUtils::getAddressType(const std::string& input) {
    try {
        // IPv4 with mask /0–32
        static const std::regex kPatternIPv4(
            R"(^(25[0-5]|2[0-4]\d|1\d\d|[1-9]?\d)\.)"
            R"((25[0-5]|2[0-4]\d|1\d\d|[1-9]?\d)\.)"
            R"((25[0-5]|2[0-4]\d|1\d\d|[1-9]?\d)\.)"
            R"((25[0-5]|2[0-4]\d|1\d\d|[1-9]?\d))"
            R"((/(3[0-2]|[12]?\d))?$)"
        );

        // IPv6 (simplified, ECMAScript-compatible)
        static const std::regex kPatternIPv6(
            R"(([0-9a-fA-F]{1,4}:){7,7}[0-9a-fA-F]{1,4}|([0-9a-fA-F]{1,4}:){1,7}:|([0-9a-fA-F]{1,4}:){1,6}:[0-9a-fA-F]{1,4}|([0-9a-fA-F]{1,4}:){1,5}(:[0-9a-fA-F]{1,4}){1,2}|([0-9a-fA-F]{1,4}:){1,4}(:[0-9a-fA-F]{1,4}){1,3}|([0-9a-fA-F]{1,4}:){1,3}(:[0-9a-fA-F]{1,4}){1,4}|([0-9a-fA-F]{1,4}:){1,2}(:[0-9a-fA-F]{1,4}){1,5}|[0-9a-fA-F]{1,4}:((:[0-9a-fA-F]{1,4}){1,6})|:((:[0-9a-fA-F]{1,4}){1,7}|:)|fe80:(:[0-9a-fA-F]{0,4}){0,4}%[0-9a-zA-Z]{1,}|::(ffff(:0{1,4}){0,1}:){0,1}((25[0-5]|(2[0-4]|1{0,1}[0-9]){0,1}[0-9])\.){3,3}(25[0-5]|(2[0-4]|1{0,1}[0-9]){0,1}[0-9])|([0-9a-fA-F]{1,4}:){1,4}:((25[0-5]|(2[0-4]|1{0,1}[0-9]){0,1}[0-9])\.){3,3}(25[0-5]|(2[0-4]|1{0,1}[0-9]){0,1}[0-9]))"
        );

        static const std::regex kPatternDomain(
            // Доменное имя: одна или более меток, разделённых точкой
            // Каждая метка: 1–63 символа, не начинается и не заканчивается дефисом
            // TLD: только буквы, минимум 2 символа
            R"(^((?![0-9-])[A-Za-z0-9-]{0,62}[A-Za-z0-9]\.)*(?![0-9-])[A-Za-z0-9-]{0,62}[A-Za-z0-9]\.[A-Za-z]{2,63}$)"
        );

        if (std::regex_match(input, kPatternIPv4)) {
            return NetTypes::AddressType::IPV4;
        }
        if (std::regex_match(input, kPatternIPv6)) {
            return NetTypes::AddressType::IPV6;
        }
        if (std::regex_match(input, kPatternDomain) || input == "localhost") {
            return NetTypes::AddressType::DOMAIN;
        }

        return NetTypes::AddressType::UNKNOWN;
    }
    catch (const std::regex_error& e) {
        LOG_ERROR("Regex error occured after trying to get address type: ", e.what());
        return NetTypes::AddressType::UNKNOWN;
    }
}

