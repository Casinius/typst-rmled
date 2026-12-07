// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "rust/cxx.h"
#include "typstdriver/package_options.hpp"

#include <cstdint>
#include <memory>

namespace katvan::typstdriver {

struct PackageEntry;
enum class PackageManagerError : std::uint8_t;

class PackageManagerProxy {
public:
    explicit PackageManagerProxy(::typstdriver::PackageOptions options);
    ~PackageManagerProxy();
    PackageManagerProxy(const PackageManagerProxy&) = delete;
    PackageManagerProxy& operator=(const PackageManagerProxy&) = delete;

    rust::String getPackageLocalPath(rust::Str packageNamespace, rust::Str name, rust::Str version);
    rust::Vec<PackageEntry> getPreviewPackagesListing();
    PackageManagerError error() const;
    rust::String errorMessage() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace katvan::typstdriver
