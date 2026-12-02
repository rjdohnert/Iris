#include "iris_grep.h"
#include "iris_fuzzy.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>

namespace {

std::string ToLowerStr(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

} // namespace

std::vector<GrepMatch> IrisGrep::Search(
    const std::string& query,
    const std::string& root_dir,
    bool case_sensitive,
    size_t max_results)
{
    std::vector<GrepMatch> results;
    if (query.empty()) return results;

    std::vector<std::string> files = IrisFuzzyMatcher::ScanFiles(root_dir, 3000);
    const std::string query_lower = case_sensitive ? "" : ToLowerStr(query);

    for (const auto& file_path : files) {
        if (results.size() >= max_results) break;

        // Skip files larger than 25MB to prevent memory exhaustion / UI freezes
        std::error_code ec;
        auto sz = std::filesystem::file_size(file_path, ec);
        if (ec || sz > 25 * 1024 * 1024) continue;

        std::ifstream file(file_path, std::ios::binary);
        if (!file.is_open()) continue;

        // Quick check for binary file
        char sample[512];
        file.read(sample, sizeof(sample));
        std::streamsize bytes_read = file.gcount();
        if (bytes_read > 0) {
            bool has_null = false;
            for (std::streamsize i = 0; i < bytes_read; ++i) {
                if (sample[i] == '\0') {
                    has_null = true;
                    break;
                }
            }
            if (has_null) continue;
        }

        // Rewind and process line by line
        file.clear();
        file.seekg(0, std::ios::beg);

        std::string line;
        int line_num = 0;
        while (std::getline(file, line)) {
            line_num++;
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }

            size_t match_pos = std::string::npos;
            if (case_sensitive) {
                match_pos = line.find(query);
            } else {
                std::string line_lower = ToLowerStr(line);
                match_pos = line_lower.find(query_lower);
            }

            if (match_pos != std::string::npos) {
                GrepMatch m;
                m.file_path = file_path;
                m.line_number = line_num;
                m.col_offset = static_cast<int>(match_pos);
                m.line_content = line;
                results.push_back(std::move(m));
                if (results.size() >= max_results) break;
            }
        }
    }

    return results;
}
