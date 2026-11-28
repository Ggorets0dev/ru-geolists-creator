#include "dlc_toolchain.hpp"
#include "log.hpp"
#include "json_io.hpp"
#include "url_handle.hpp"
#include "fs_utils_temp.hpp"
#include "filter.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>

#define DLC_API_LAST_RELEASE_URL    "https://api.github.com/repos/v2fly/domain-list-community/releases/latest"

const fs::path gkDlcToolchainDir = fs::path(std::getenv("HOME")) / ".local" / "lib";

std::optional<std::string> downloadDlcSourceCode() {
    bool status;

    // ========= Temp files control
    FS::Utils::Temp::SessionTempFileRegistry tempFileReg;
    const auto dlcReqFile = tempFileReg.createTempFile("json");
    const auto dlcSourceFile = tempFileReg.createTempFileDetached("tar.gz");
    // =========

    LOG_INFO("Starting to download DLC source code...");

    if (!NetUtils::tryDownloadFile(DLC_API_LAST_RELEASE_URL, dlcReqFile.lock()->path)) {
        LOG_ERROR("Failed to perform API request for DLC repository");
        return std::nullopt;
    }

    Json::Value request;
    status = readJsonFromFile(dlcReqFile.lock()->path, request);

    if (!status) {
        LOG_ERROR("Failed to read JSON from API request (DLC)");
        return std::nullopt;
    }

    std::string lastReleaseUrl = request["tarball_url"].asString();

    if (NetUtils::tryDownloadFile(lastReleaseUrl, dlcSourceFile->path)) {
        LOG_INFO("DLC source code was successfully downloaded");
    } else {
        LOG_ERROR("DLC source code could not be downloaded after several attempts");
        return std::nullopt;
    }

    return dlcSourceFile->path;
}

bool clearDlcDataSection(std::string dlcRootPath) {
    dlcRootPath += "/data"; // Now it points to data section

    try {
        if (fs::exists(dlcRootPath) && fs::is_directory(dlcRootPath)) {
            for (const auto& entry : fs::directory_iterator(dlcRootPath)) {
                if (fs::is_regular_file(entry.path()) || fs::is_symlink(entry.path())) {
                    fs::remove(entry.path());
                } else if (fs::is_directory(entry.path())) {
                    fs::remove_all(entry.path());
                }
            }
            LOG_INFO("Data section of DLC was cleared");
        } else {
            LOG_ERROR("Failed to clear DLC data section. Path is not a directory or does not exist: " + dlcRootPath);
            return false;
        }
    } catch (const fs::filesystem_error& e) {
        LOG_ERROR("Filesystem error:" + std::string(e.what()));
        return false;
    }

    return true;
}

static std::string trimWhitespace(const std::string& str) {
    const size_t first = str.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
        return "";
    }
    const size_t last = str.find_last_not_of(" \t\r\n");
    return str.substr(first, last - first + 1);
}

bool addDomainSource(const std::string& dlcRootPath, const fs::path& sourceFilePath, const std::string& section) {
    fs::path newFilePath = dlcRootPath;

    newFilePath /= "data";
    newFilePath /= section;
    newFilePath.replace_extension("");

    std::ifstream inFile(sourceFilePath);
    if (!inFile.is_open()) {
        LOG_ERROR("Failed to open domain source file for reading: " + sourceFilePath.string());
        return false;
    }

    std::ofstream outFile(newFilePath, std::ios::trunc);
    if (!outFile.is_open()) {
        LOG_ERROR("Failed to open DLC domain target file for writing: " + newFilePath.string());
        return false;
    }

    std::string line;
    size_t fixedCount = 0;
    size_t skippedCount = 0;

    while (std::getline(inFile, line)) {
        std::string trimmed = trimWhitespace(line);
        if (trimmed.empty() || trimmed[0] == '#' || trimmed[0] == '!') {
            continue;
        }

        if (trimmed.rfind("keyword:", 0) == 0 || trimmed.rfind("regexp:", 0) == 0) {
            outFile << trimmed << '\n';
            continue;
        }

        std::string prefix;
        std::string value = trimmed;
        if (trimmed.rfind("domain:", 0) == 0) {
            prefix = "domain:";
            value = trimWhitespace(trimmed.substr(7));
        } else if (trimmed.rfind("full:", 0) == 0) {
            prefix = "full:";
            value = trimWhitespace(trimmed.substr(5));
        }

        if (isValidDomain(value)) {
            std::transform(value.begin(), value.end(), value.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            outFile << prefix << value << '\n';
        } else if (auto extracted = extractDomainFromLine(value); extracted.has_value()) {
            outFile << prefix << *extracted << '\n';
            ++fixedCount;
        } else {
            ++skippedCount;
        }
    }

    if (fixedCount > 0 || skippedCount > 0) {
        LOG_WARNING("Sanitized domain source [{}]: fixed {} entries, skipped {} invalid entries",
                    section, fixedCount, skippedCount);
    }

    return true;
}

std::optional<fs::path> runDlcToolchain(const std::string& rootPath) {
    const fs::path kCurrentDir = fs::current_path();
    std::optional<fs::path> outFilePath;

    fs::current_path(rootPath.c_str());

    // suppressConsoleOutput();

    int result = std::system("go run ./");

    // restoreConsoleOutput();

    if (result == 0) {
        outFilePath = fs::current_path() / "dlc.dat";
        LOG_INFO("Domain address list building with XRay tools has been successfully completed");
    } else {
        outFilePath = std::nullopt;
        LOG_ERROR("Failed to build Domain address list using XRay tools");
    }

    fs::current_path(kCurrentDir);

    return outFilePath;
}
