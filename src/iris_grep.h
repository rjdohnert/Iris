#pragma once

#include <cstddef>
#include <string>
#include <vector>

struct GrepMatch {
    std::string file_path;
    int line_number = 1; // 1-based
    int col_offset = 0;  // 0-based
    std::string line_content;
};

class IrisGrep {
public:
    // Performs search for query across text files in root_dir.
    // Skips binaries, VCS directories (.git, .hg, .svn), and build folders.
    // Returns matched lines up to max_results.
    static std::vector<GrepMatch> Search(
        const std::string& query,
        const std::string& root_dir = ".",
        bool case_sensitive = false,
        size_t max_results = 500
    );
};
