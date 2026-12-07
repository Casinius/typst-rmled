// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace typstdriver {

struct PackageOptions {
    // Empty paths use the platform's standard Typst data/cache locations.
    std::filesystem::path cacheDirectory;
    std::vector<std::filesystem::path> dataDirectories;
    bool allowPreviewPackages = false;
    bool allowDownloads = true;
    std::string repositoryUrl = "https://packages.typst.org/preview/";
    unsigned timeoutSeconds = 15;
};

} // namespace typstdriver
