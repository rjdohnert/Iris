#pragma once

#include <string>
#include <vector>

struct FuzzyMatchResult {
    std::string text;
    int score = 0;
    std::vector<int> match_positions;
};

class IrisFuzzyMatcher {
public:
    // Calculates a fuzzy score (higher is better, returns false if no match).
    // Fills match_positions with indices into candidate if non-null.
    static bool Match(const std::string& pattern, const std::string& candidate, int& out_score, std::vector<int>* positions = nullptr);

    // Recursively scans root_dir for files, skipping VCS and build directories.
    static std::vector<std::string> ScanFiles(const std::string& root_dir = ".", size_t max_files = 5000);

    // Filters and ranks candidates by pattern, returning top max_results matches.
    static std::vector<FuzzyMatchResult> FilterAndRank(const std::string& pattern, const std::vector<std::string>& candidates, size_t max_results = 20);
};
