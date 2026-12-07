/*
 * This file is part of Katvan
 * Copyright (c) 2024 - 2026 Igor Khanin
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif

#include "typstdriver_packagemanager_p.h"
#include "typstdriver_rs/src/bridge.rs.h"

#include <archive.h>
#include <archive_entry.h>
#include <curl/curl.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace katvan::typstdriver {
namespace {

namespace fs = std::filesystem;
using Error = PackageManagerError;

struct Failure : std::runtime_error {
    Error code;
    Failure(Error code, const std::string& message)
        : std::runtime_error(message), code(code) {}
};

std::string pathString(const fs::path& path)
{
    const auto text = path.u8string();
    return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

fs::path environmentPath(const char* name)
{
#ifdef _WIN32
    const std::wstring wideName(name, name + std::char_traits<char>::length(name));
    const auto* value = _wgetenv(wideName.c_str());
    return value ? fs::path(value) : fs::path();
#else
    const auto* value = std::getenv(name);
    return value ? fs::u8path(value) : fs::path();
#endif
}

fs::path defaultCacheDirectory()
{
    fs::path root;
#ifdef _WIN32
    root = environmentPath("LOCALAPPDATA");
#elif defined(__APPLE__)
    root = environmentPath("HOME");
    if (!root.empty()) {
        root /= "Library/Caches";
    }
#else
    root = environmentPath("XDG_CACHE_HOME");
    if (root.empty()) {
        root = environmentPath("HOME");
        if (!root.empty()) {
            root /= ".cache";
        }
    }
#endif
    if (root.empty()) {
        throw Failure(Error::IoError, "cannot determine the standard Typst cache directory");
    }
    return root / "typst/packages";
}

std::vector<fs::path> defaultDataDirectories()
{
    std::vector<fs::path> roots;
    const auto append = [&roots](fs::path path) {
        if (!path.empty() && std::find(roots.begin(), roots.end(), path) == roots.end()) {
            roots.push_back(std::move(path));
        }
    };
#ifdef _WIN32
    append(environmentPath("APPDATA"));
#elif defined(__APPLE__)
    const auto home = environmentPath("HOME");
    if (!home.empty()) {
        append(home / "Library/Application Support");
    }
    append("/Library/Application Support");
#else
    const auto home = environmentPath("HOME");
    const auto dataHome = environmentPath("XDG_DATA_HOME");
    append(dataHome.empty() && !home.empty() ? home / ".local/share" : dataHome);
    const auto* configured = std::getenv("XDG_DATA_DIRS");
    std::string_view directories = configured && *configured ? configured : "/usr/local/share:/usr/share";
    while (!directories.empty()) {
        const auto separator = directories.find(':');
        const auto directory = directories.substr(0, separator);
        if (!directory.empty()) {
            append(fs::u8path(directory.begin(), directory.end()));
        }
        if (separator == std::string_view::npos) {
            break;
        }
        directories.remove_prefix(separator + 1);
    }
    // Also cover applications running with an overridden XDG_DATA_HOME.
    if (!home.empty()) {
        append(home / ".local/share");
    }
#endif
    return roots;
}

bool validComponent(std::string_view text)
{
    const auto alnum = [](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
    };
    if (text.empty() || text.front() == '.' || text.back() == '.') {
        return false;
    }
    return std::all_of(text.begin(), text.end(), [&](unsigned char c) {
        return alnum(c) || c == '-' || c == '_' || c == '.' || c == '+';
    });
}

// Cooperating processes only remove locks they successfully created. A stale
// lock is deliberately never stolen: callers receive an error after 30 seconds.
class CacheLock {
public:
    explicit CacheLock(const fs::path& cache) : path_(cache / ".lock")
    {
        fs::create_directories(cache);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        for (;;) {
            std::error_code ec;
            if (fs::create_directory(path_, ec)) {
                owned_ = true;
                return;
            }
            if (ec && ec != std::errc::file_exists) {
                throw fs::filesystem_error("cannot lock the package cache", path_, ec);
            }
            if (std::chrono::steady_clock::now() >= deadline) {
                throw Failure(Error::IoError, "timed out locking the package cache: " + pathString(path_));
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }

    ~CacheLock()
    {
        if (owned_) {
            std::error_code ignored;
            fs::remove(path_, ignored);
        }
    }
    CacheLock(const CacheLock&) = delete;
    CacheLock& operator=(const CacheLock&) = delete;

private:
    fs::path path_;
    bool owned_ = false;
};

class TemporaryDirectory {
public:
    explicit TemporaryDirectory(const fs::path& parent)
    {
        fs::create_directories(parent);
        static std::atomic<unsigned long long> sequence{0};
        for (unsigned attempt = 0; attempt < 100; ++attempt) {
            const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
            auto candidate = parent / (".typst-stage-" + std::to_string(tick) + "-" +
                std::to_string(sequence.fetch_add(1, std::memory_order_relaxed)));
            std::error_code ec;
            if (fs::create_directory(candidate, ec)) {
                path_ = std::move(candidate);
                return;
            }
            if (ec && ec != std::errc::file_exists) {
                throw fs::filesystem_error("cannot create temporary package directory", candidate, ec);
            }
        }
        throw Failure(Error::IoError, "cannot create a unique temporary package directory");
    }

    ~TemporaryDirectory()
    {
        std::error_code ignored;
        fs::remove_all(path_, ignored);
    }
    const fs::path& path() const { return path_; }
    TemporaryDirectory(const TemporaryDirectory&) = delete;
    TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;

private:
    fs::path path_;
};

struct DownloadSink {
    std::ofstream file;
    bool failed = false;
};

std::size_t writeDownload(char* data, std::size_t size, std::size_t count, void* opaque) noexcept
{
    auto& sink = *static_cast<DownloadSink*>(opaque);
    if (size != 0 && count > std::numeric_limits<std::size_t>::max() / size) {
        sink.failed = true;
        return 0;
    }
    const auto bytes = size * count;
    if (bytes > static_cast<std::size_t>(std::numeric_limits<std::streamsize>::max())) {
        sink.failed = true;
        return 0;
    }
    try {
        sink.file.write(data, static_cast<std::streamsize>(bytes));
        if (sink.file) {
            return bytes;
        }
    }
    catch (...) {
        // Never unwind through libcurl's C callback.
    }
    sink.failed = true;
    return 0;
}

void download(const ::typstdriver::PackageOptions& options, const std::string& resource, const fs::path& target)
{
    // C++ static initialization is synchronized; never clean up curl globally
    // while another proxy (or another library in the process) can still use it.
    static const CURLcode initialized = curl_global_init(CURL_GLOBAL_DEFAULT);
    if (initialized != CURLE_OK) {
        throw Failure(Error::NetworkError, "cannot initialize libcurl");
    }
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), &curl_easy_cleanup);
    if (!curl) {
        throw Failure(Error::NetworkError, "cannot create a libcurl request");
    }
    DownloadSink sink;
    sink.file.open(target, std::ios::binary | std::ios::trunc);
    if (!sink.file) {
        throw Failure(Error::IoError, "cannot create download file: " + pathString(target));
    }
    std::string url = options.repositoryUrl;
    if (url.empty() || url.back() != '/') {
        url += '/';
    }
    url += resource;
    std::array<char, CURL_ERROR_SIZE> details{};
    const auto set = [&curl](CURLoption option, auto value) {
        const auto result = curl_easy_setopt(curl.get(), option, value);
        if (result != CURLE_OK) {
            throw Failure(Error::NetworkError, curl_easy_strerror(result));
        }
    };
    set(CURLOPT_URL, url.c_str());
    set(CURLOPT_ERRORBUFFER, details.data());
    set(CURLOPT_WRITEFUNCTION, &writeDownload);
    set(CURLOPT_WRITEDATA, &sink);
    set(CURLOPT_NOSIGNAL, 1L);
    set(CURLOPT_FOLLOWLOCATION, 1L);
    set(CURLOPT_MAXREDIRS, 5L);
    set(CURLOPT_SSL_VERIFYPEER, 1L);
    set(CURLOPT_SSL_VERIFYHOST, 2L);
    set(CURLOPT_USERAGENT, "typstdriver/standalone");
    const auto timeout = static_cast<long>(std::min<unsigned long long>(
        std::max(1u, options.timeoutSeconds), static_cast<unsigned long long>(std::numeric_limits<long>::max())));
    set(CURLOPT_TIMEOUT, timeout);
    set(CURLOPT_CONNECTTIMEOUT, timeout);
#if LIBCURL_VERSION_NUM >= 0x075500
    set(CURLOPT_PROTOCOLS_STR, "http,https");
    set(CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
#else
    set(CURLOPT_PROTOCOLS, static_cast<long>(CURLPROTO_HTTP | CURLPROTO_HTTPS));
    set(CURLOPT_REDIR_PROTOCOLS, static_cast<long>(CURLPROTO_HTTP | CURLPROTO_HTTPS));
#endif
    const auto result = curl_easy_perform(curl.get());
    long status = 0;
    curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &status);
    if (status == 404) {
        throw Failure(Error::NotFound, "package repository resource not found: " + url);
    }
    if (sink.failed) {
        throw Failure(Error::IoError, "cannot write download file: " + pathString(target));
    }
    if (result != CURLE_OK) {
        throw Failure(Error::NetworkError, "failed to download " + url + ": " +
            (details[0] ? details.data() : curl_easy_strerror(result)));
    }
    if (status < 200 || status >= 300) {
        throw Failure(Error::NetworkError, "unexpected HTTP status " + std::to_string(status) + " for " + url);
    }
    sink.file.close();
    if (!sink.file) {
        throw Failure(Error::IoError, "cannot finish download file: " + pathString(target));
    }
}

std::string readFile(const fs::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        throw Failure(Error::IoError, "cannot read package index: " + pathString(path));
    }
    std::string contents((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (file.bad()) {
        throw Failure(Error::IoError, "failed reading package index: " + pathString(path));
    }
    return contents;
}

rust::Vec<PackageEntry> parseIndex(const fs::path& path)
{
    const auto contents = readFile(path);
    try {
        return parse_package_index(rust::Str(contents));
    }
    catch (const rust::Error& error) {
        throw Failure(Error::ParseError, "failed to parse package index: " + std::string(error.what()));
    }
    catch (const std::invalid_argument& error) {
        // rust::Str validates UTF-8 before entering the Rust JSON parser.
        throw Failure(Error::ParseError, "invalid package index text: " + std::string(error.what()));
    }
}

std::string archiveError(struct archive* reader)
{
    const auto* message = archive_error_string(reader);
    return message ? message : "invalid package archive";
}

fs::path archiveRelativePath(struct archive_entry* entry)
{
    const char* name = archive_entry_pathname_utf8(entry);
    if (!name) {
        name = archive_entry_pathname(entry);
    }
    if (!name || !*name) {
        throw Failure(Error::ArchiveError, "package archive contains an empty path");
    }
    const std::string_view text(name);
    // Reject Windows separators, drive prefixes and alternate data streams on
    // every platform, so the same archive has the same safety rules everywhere.
    if (text.find('\\') != std::string_view::npos || text.find(':') != std::string_view::npos) {
        throw Failure(Error::ArchiveError, "unsafe path in package archive: " + std::string(text));
    }
    auto path = fs::u8path(text.begin(), text.end());
    if (path.has_root_path()) {
        throw Failure(Error::ArchiveError, "absolute path in package archive: " + std::string(text));
    }
    for (const auto& component : path) {
        if (component == "..") {
            throw Failure(Error::ArchiveError, "parent traversal in package archive: " + std::string(text));
        }
        const auto part = pathString(component);
        if (!part.empty() && part != "." && (part.back() == '.' || part.back() == ' ')) {
            throw Failure(Error::ArchiveError, "ambiguous path in package archive: " + std::string(text));
        }
#ifdef _WIN32
        auto device = part.substr(0, part.find('.'));
        std::transform(device.begin(), device.end(), device.begin(), [](unsigned char c) {
            return static_cast<char>(c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c);
        });
        if (device == "CON" || device == "PRN" || device == "AUX" || device == "NUL" ||
            (device.size() == 4 && (device.starts_with("COM") || device.starts_with("LPT")) &&
                device[3] >= '1' && device[3] <= '9')) {
            throw Failure(Error::ArchiveError, "device path in package archive: " + std::string(text));
        }
#endif
    }
    return path;
}

void extractArchive(const fs::path& archivePath, const fs::path& destination)
{
    std::unique_ptr<struct archive, decltype(&archive_read_free)> reader(archive_read_new(), &archive_read_free);
    if (!reader) {
        throw Failure(Error::ArchiveError, "cannot allocate an archive reader");
    }
    if (archive_read_support_filter_gzip(reader.get()) != ARCHIVE_OK ||
        archive_read_support_format_tar(reader.get()) != ARCHIVE_OK) {
        throw Failure(Error::ArchiveError, archiveError(reader.get()));
    }
#ifdef _WIN32
    const auto opened = archive_read_open_filename_w(reader.get(), archivePath.c_str(), 10240);
#else
    const auto opened = archive_read_open_filename(reader.get(), archivePath.c_str(), 10240);
#endif
    if (opened != ARCHIVE_OK) {
        throw Failure(Error::ArchiveError, "cannot open package archive: " + archiveError(reader.get()));
    }
    fs::create_directory(destination);
    std::array<char, 65536> buffer;
    struct archive_entry* entry = nullptr;
    for (;;) {
        const auto result = archive_read_next_header(reader.get(), &entry);
        if (result == ARCHIVE_EOF) {
            break;
        }
        if (result != ARCHIVE_OK) {
            throw Failure(Error::ArchiveError, archiveError(reader.get()));
        }
        if (archive_entry_symlink(entry) || archive_entry_hardlink(entry)) {
            throw Failure(Error::ArchiveError, "links are not allowed in package archives");
        }
        const auto type = archive_entry_filetype(entry);
        if (type != AE_IFREG && type != AE_IFDIR) {
            throw Failure(Error::ArchiveError, "unsupported entry type in package archive");
        }
        const auto target = destination / archiveRelativePath(entry);
        if (type == AE_IFDIR) {
            fs::create_directories(target);
            continue;
        }
        fs::create_directories(target.parent_path());
        std::ofstream file(target, std::ios::binary | std::ios::trunc);
        if (!file) {
            throw Failure(Error::IoError, "cannot create package file: " + pathString(target));
        }
        for (;;) {
            const auto size = archive_read_data(reader.get(), buffer.data(), buffer.size());
            if (size < 0) {
                throw Failure(Error::ArchiveError, archiveError(reader.get()));
            }
            if (size == 0) {
                break;
            }
            file.write(buffer.data(), static_cast<std::streamsize>(size));
            if (!file) {
                throw Failure(Error::IoError, "cannot write package file: " + pathString(target));
            }
        }
        file.close();
        if (!file) {
            throw Failure(Error::IoError, "cannot finish package file: " + pathString(target));
        }
    }
    if (archive_read_close(reader.get()) != ARCHIVE_OK) {
        throw Failure(Error::ArchiveError, archiveError(reader.get()));
    }
}

void publishIndex(const fs::path& source, const fs::path& target)
{
#ifdef _WIN32
    if (!MoveFileExW(source.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        throw fs::filesystem_error("cannot publish package index", source, target,
            std::error_code(static_cast<int>(GetLastError()), std::system_category()));
    }
#else
    fs::rename(source, target);
#endif
}

} // namespace

struct PackageManagerProxy::Impl {
    explicit Impl(::typstdriver::PackageOptions configured) : options(std::move(configured)) {}

    ::typstdriver::PackageOptions options;
    Error lastError = Error::Success;
    std::string lastMessage;

    void reset()
    {
        lastError = Error::Success;
        lastMessage.clear();
    }

    void fail(Error code, const std::string& message)
    {
        lastError = code;
        lastMessage = message;
    }

    void requirePreview() const
    {
        if (!options.allowPreviewPackages) {
            throw Failure(Error::NotAllowed, "use of Typst Universe preview packages is disabled");
        }
    }

    fs::path previewCache() const
    {
        return (options.cacheDirectory.empty() ? defaultCacheDirectory() : options.cacheDirectory) / "preview";
    }

    fs::path packagePath(const std::string& packageNamespace, const std::string& name, const std::string& version)
    {
        if (packageNamespace == "preview") {
            requirePreview();
        }
        if (!validComponent(packageNamespace) || !validComponent(name) || !validComponent(version)) {
            throw Failure(Error::NotFound, "invalid package namespace, name, or version");
        }
        if (packageNamespace != "preview") {
            const auto directories = options.dataDirectories.empty() ? defaultDataDirectories() : options.dataDirectories;
            for (const auto& root : directories) {
                if (root.empty()) {
                    continue;
                }
                const auto path = root / "typst/packages" / packageNamespace / name / version;
                if (fs::is_directory(path)) {
                    return fs::canonical(path);
                }
            }
            throw Failure(Error::NotFound, "local package not found");
        }

        const auto cache = previewCache();
        CacheLock lock(cache);
        const auto target = cache / name / version;
        if (fs::is_directory(target)) {
            return fs::canonical(target);
        }
        if (!options.allowDownloads) {
            throw Failure(Error::NotFound, "package is not cached and downloads are disabled");
        }
        TemporaryDirectory work(target.parent_path());
        const auto archive = work.path() / "package.tar.gz";
        const auto staged = work.path() / "contents";
        download(options, name + "-" + version + ".tar.gz", archive);
        extractArchive(archive, staged);
        fs::rename(staged, target);
        return fs::canonical(target);
    }

    rust::Vec<PackageEntry> listing()
    {
        requirePreview();
        const auto cache = previewCache();
        CacheLock lock(cache);
        const auto index = cache / "index.json";
        if (!options.allowDownloads) {
            if (!fs::is_regular_file(index)) {
                throw Failure(Error::NotFound, "package index is not cached and downloads are disabled");
            }
            return parseIndex(index);
        }

        TemporaryDirectory work(cache);
        const auto downloaded = work.path() / "index.json";
        try {
            // Refresh normally; network failures can use the last valid cached
            // index. No conditional HTTP/304 handling is required.
            download(options, "index.json", downloaded);
        }
        catch (const Failure& failure) {
            if ((failure.code == Error::NetworkError || failure.code == Error::NotFound) &&
                fs::is_regular_file(index)) {
                return parseIndex(index);
            }
            throw;
        }
        auto entries = parseIndex(downloaded);
        publishIndex(downloaded, index);
        return entries;
    }
};

PackageManagerProxy::PackageManagerProxy(::typstdriver::PackageOptions options)
    : impl_(std::make_unique<Impl>(std::move(options)))
{
}

PackageManagerProxy::~PackageManagerProxy() = default;

rust::String PackageManagerProxy::getPackageLocalPath(rust::Str packageNamespace, rust::Str name, rust::Str version)
{
    impl_->reset();
    try {
        return rust::String(pathString(impl_->packagePath(std::string(packageNamespace), std::string(name), std::string(version))));
    }
    catch (const Failure& failure) {
        impl_->fail(failure.code, failure.what());
    }
    catch (const std::exception& failure) {
        impl_->fail(Error::IoError, failure.what());
    }
    return rust::String();
}

rust::Vec<PackageEntry> PackageManagerProxy::getPreviewPackagesListing()
{
    impl_->reset();
    try {
        return impl_->listing();
    }
    catch (const Failure& failure) {
        impl_->fail(failure.code, failure.what());
    }
    catch (const std::exception& failure) {
        impl_->fail(Error::IoError, failure.what());
    }
    return rust::Vec<PackageEntry>();
}

PackageManagerError PackageManagerProxy::error() const
{
    return impl_->lastError;
}

rust::String PackageManagerProxy::errorMessage() const
{
    return rust::String(impl_->lastMessage);
}

} // namespace katvan::typstdriver
