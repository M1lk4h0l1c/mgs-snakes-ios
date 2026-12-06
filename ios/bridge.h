#pragma once

#include <string>
#include <vector>

namespace rt::ios {
// Keep user-supplied disc images out of iCloud backups (they are large and reproducible).
bool excludeFromBackup(const std::string& path);
int excludeDiscsFromBackup(const std::string& folder);

// Pick a disc image in Files, copy it into Documents and return its path ("" on cancel/failure).
std::string pickDiscDocument();

// The system's HTTPS stack (NSURLSession).
struct HttpResponse {
    bool ok = false;
    int status = 0;
    std::string body;
};
HttpResponse httpFetch(const std::string& url, const std::string& post, const std::string& contentType,
                       const std::string& userAgent, const std::vector<std::string>& headers, int timeoutSeconds);

// Screen/device facts for first-start display defaults.
double screenAspect();
bool isPad();
}  // namespace rt::ios
