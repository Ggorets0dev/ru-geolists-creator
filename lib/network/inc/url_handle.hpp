#ifndef URL_HANDLE_HPP
#define URL_HANDLE_HPP

#include <string>
#include <utility>
#include <json_io.hpp>

#include "net_types_base.hpp"
#include "fs_utils.hpp"

namespace NetUtils {
    class CurlSession {
    public:
        CurlSession();
        ~CurlSession();

        CurlSession(const CurlSession&) = delete;
        CurlSession& operator=(const CurlSession&) = delete;
        CurlSession(CurlSession&& other) noexcept;
        CurlSession& operator=(CurlSession&& other) noexcept;

        void* raw() const { return handle_; }

    private:
        void* handle_ = nullptr;
    };

    NetTypes::AddressType getAddressType(const std::string& input);

    std::vector<std::string> downloadGithubReleaseAssets(const std::string& url,
        const std::vector<std::string>& fileNames,
        const fs::path& dirPath,
        const std::string& apiToken);

    bool tryAccessUrl(const std::string& url, const char* httpHeader = nullptr, long* outResponseCode = nullptr, CurlSession* session = nullptr);

    bool tryDownloadFile(const std::string& url, const std::string& filePath, const char* httpHeader = nullptr, CurlSession* session = nullptr);

    bool tryAccessGithubReleaseAssets(const std::string& url, const std::vector<std::string>& assets, const std::string& apiToken);

    std::string convertToGithubApi(const std::string& repoUrl);

    bool tryDownloadFromGithub(const std::string& url, const std::string& filePath, const std::string& apiToken);

    std::pair<std::string, std::string> makeAsIpRangesUrls(int asn);

    bool getAsIpRangesUrls(int asn, std::vector<std::string>& urls, CurlSession* session = nullptr);
}

#endif //URL_HANDLE_HPP