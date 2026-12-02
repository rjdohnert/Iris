#pragma once

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

class IrisLargeFileReader {
public:
    IrisLargeFileReader();
    ~IrisLargeFileReader();

    IrisLargeFileReader(const IrisLargeFileReader&) = delete;
    IrisLargeFileReader& operator=(const IrisLargeFileReader&) = delete;

    // Checks if file size exceeds threshold (default 25 MB)
    static bool IsLargeFile(const std::string& path, uint64_t threshold_bytes = 25 * 1024 * 1024);

    // Opens file and indexes line offsets without loading full file into memory
    bool Open(const std::string& path, std::string& error);
    void Close();

    bool IsOpen() const;
    size_t GetLineCount() const;
    uint64_t GetFileSize() const;
    std::string GetFilePath() const;

    // Retrieves a line by 0-based index using chunk cache
    std::string GetLine(size_t line_index, bool* truncated = nullptr);

    // Reads raw bytes at offset for hex viewer
    size_t ReadBytes(uint64_t offset, void* buffer, size_t count);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
