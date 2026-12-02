#include "iris_largefile.h"

#include <algorithm>
#include <deque>
#include <filesystem>
#include <mutex>

struct IrisLargeFileReader::Impl {
    std::string file_path;
    uint64_t file_size = 0;
    std::vector<uint64_t> line_offsets;
    mutable std::ifstream stream;
    mutable std::mutex file_mutex;

    // Cache of recent lines
    struct CacheEntry {
        size_t index;
        std::string line;
        bool truncated = false;
    };
    std::deque<CacheEntry> cache;
    static constexpr size_t kMaxCacheLines = 1024;
};

IrisLargeFileReader::IrisLargeFileReader() : impl_(std::make_unique<Impl>()) {}
IrisLargeFileReader::~IrisLargeFileReader() = default;

bool IrisLargeFileReader::IsLargeFile(const std::string& path, uint64_t threshold_bytes) {
    std::error_code ec;
    auto sz = std::filesystem::file_size(path, ec);
    if (ec) return false;
    return sz >= threshold_bytes;
}

bool IrisLargeFileReader::Open(const std::string& path, std::string& error) {
    Close();

    std::error_code ec;
    auto sz = std::filesystem::file_size(path, ec);
    if (ec) {
        error = "File not found or inaccessible: " + ec.message();
        return false;
    }

    impl_->stream.open(path, std::ios::binary);
    if (!impl_->stream.is_open()) {
        error = "Failed to open file";
        return false;
    }

    impl_->file_path = path;
    impl_->file_size = sz;
    impl_->line_offsets.clear();
    impl_->line_offsets.push_back(0); // Line 0 begins at offset 0

    // Index line offsets in 64KB chunks
    char buffer[65536];
    uint64_t current_offset = 0;
    while (impl_->stream.read(buffer, sizeof(buffer)) || impl_->stream.gcount() > 0) {
        std::streamsize bytes = impl_->stream.gcount();
        for (std::streamsize i = 0; i < bytes; ++i) {
            if (buffer[i] == '\n') {
                impl_->line_offsets.push_back(current_offset + static_cast<uint64_t>(i) + 1);
            }
        }
        current_offset += static_cast<uint64_t>(bytes);
    }

    impl_->stream.clear();
    if (impl_->file_size > 0 && impl_->line_offsets.size() > 1 &&
        impl_->line_offsets.back() == impl_->file_size) {
        impl_->line_offsets.pop_back();
    }
    return true;
}

void IrisLargeFileReader::Close() {
    if (impl_->stream.is_open()) {
        impl_->stream.close();
    }
    impl_->file_path.clear();
    impl_->file_size = 0;
    impl_->line_offsets.clear();
    impl_->cache.clear();
}

bool IrisLargeFileReader::IsOpen() const {
    return impl_->stream.is_open();
}

size_t IrisLargeFileReader::GetLineCount() const {
    return impl_->line_offsets.empty() ? 0 : impl_->line_offsets.size();
}

uint64_t IrisLargeFileReader::GetFileSize() const {
    return impl_->file_size;
}

std::string IrisLargeFileReader::GetFilePath() const {
    return impl_->file_path;
}

std::string IrisLargeFileReader::GetLine(size_t line_index, bool* truncated) {
    if (truncated != nullptr) *truncated = false;
    if (line_index >= impl_->line_offsets.size()) return "";

    std::lock_guard<std::mutex> lock(impl_->file_mutex);

    // Check cache
    for (auto it = impl_->cache.begin(); it != impl_->cache.end(); ++it) {
        if (it->index == line_index) {
            std::string res = it->line;
            if (truncated != nullptr) *truncated = it->truncated;
            // Move to front (LRU)
            if (it != impl_->cache.begin()) {
                Impl::CacheEntry entry = *it;
                impl_->cache.erase(it);
                impl_->cache.push_front(std::move(entry));
            }
            return res;
        }
    }

    // Read from disk with bounded line length to prevent memory exhaustion DoS
    uint64_t start = impl_->line_offsets[line_index];
    uint64_t end = (line_index + 1 < impl_->line_offsets.size()) ?
                   impl_->line_offsets[line_index + 1] : impl_->file_size;

    constexpr size_t kMaxLineBytes = 10 * 1024 * 1024; // 10MB line cap
    size_t length = static_cast<size_t>(end > start ? end - start : 0);
    const bool line_truncated = length > kMaxLineBytes;
    if (line_truncated) length = kMaxLineBytes;
    if (truncated != nullptr) *truncated = line_truncated;

    std::string line_content;
    try {
        line_content.resize(length);
    } catch (...) {
        return "";
    }

    impl_->stream.clear();
    impl_->stream.seekg(static_cast<std::streamoff>(start));
    impl_->stream.read(&line_content[0], length);

    // Strip trailing \r\n or \n
    while (!line_content.empty() && (line_content.back() == '\r' || line_content.back() == '\n')) {
        line_content.pop_back();
    }

    // Insert into cache
    if (impl_->cache.size() >= Impl::kMaxCacheLines) {
        impl_->cache.pop_back();
    }
    impl_->cache.push_front({line_index, line_content, line_truncated});

    return line_content;
}

size_t IrisLargeFileReader::ReadBytes(uint64_t offset, void* buffer, size_t count) {
    if (!buffer || !impl_->stream.is_open() || offset >= impl_->file_size) return 0;

    std::lock_guard<std::mutex> lock(impl_->file_mutex);
    impl_->stream.clear();
    impl_->stream.seekg(static_cast<std::streamoff>(offset));

    uint64_t available = impl_->file_size - offset;
    size_t to_read = (std::min)(static_cast<uint64_t>(count), available);

    impl_->stream.read(reinterpret_cast<char*>(buffer), to_read);
    return static_cast<size_t>(impl_->stream.gcount());
}
