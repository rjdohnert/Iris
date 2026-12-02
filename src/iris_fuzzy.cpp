#include "iris_fuzzy.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <unordered_set>

namespace {

bool IsSeparator(char c) {
    return c == '/' || c == '\\' || c == '_' || c == '-' || c == '.' || c == ' ';
}

std::string NormalizePath(const std::filesystem::path& p) {
    std::string s = p.lexically_normal().string();
    for (char& c : s) {
        if (c == '\\') c = '/';
    }
    if (s.rfind("./", 0) == 0) s = s.substr(2);
    return s;
}

const std::unordered_set<std::string>& IgnoredDirectories() {
    static const std::unordered_set<std::string> ignored = {
        ".git", ".hg", ".svn", "node_modules", "build", "bin", "obj",
        "target", ".vs", ".idea", ".vscode", "vendor", "__pycache__", ".pytest_cache"
    };
    return ignored;
}

} // namespace

bool IrisFuzzyMatcher::Match(const std::string& pattern, const std::string& candidate, int& out_score, std::vector<int>* positions) {
    if (candidate.size() > 10000 || pattern.size() > 1000) {
        out_score = -10000;
        return false;
    }
    if (pattern.empty()) {
        out_score = 100 - static_cast<int>(candidate.size());
        if (positions) positions->clear();
        return true;
    }
    if (pattern.size() > candidate.size()) {
        out_score = 0;
        return false;
    }

    size_t pat_idx = 0;
    size_t cand_idx = 0;
    int score = 0;
    int consecutive_bonus = 0;
    std::vector<int> matched_indices;
    matched_indices.reserve(pattern.size());

    size_t last_slash = candidate.find_last_of("/\\");

    while (pat_idx < pattern.size() && cand_idx < candidate.size()) {
        char p = static_cast<char>(std::tolower(static_cast<unsigned char>(pattern[pat_idx])));
        char c = static_cast<char>(std::tolower(static_cast<unsigned char>(candidate[cand_idx])));

        if (p == c) {
            matched_indices.push_back(static_cast<int>(cand_idx));
            int char_score = 10;

            // Consecutive match bonus (capped to prevent integer overflow)
            if (consecutive_bonus > 0) {
                char_score += (std::min)(consecutive_bonus, 50) * 12;
            }
            if (consecutive_bonus < 50) consecutive_bonus++;

            // Start of candidate bonus
            if (cand_idx == 0) {
                char_score += 25;
            } else if (IsSeparator(candidate[cand_idx - 1])) {
                // Word boundary separator bonus
                char_score += 30;
            } else if (std::isupper(static_cast<unsigned char>(candidate[cand_idx])) &&
                       std::islower(static_cast<unsigned char>(candidate[cand_idx - 1]))) {
                // CamelCase bonus
                char_score += 25;
            }

            // Filename component bonus
            if (last_slash != std::string::npos && cand_idx > last_slash) {
                char_score += 15;
            }

            // Exact case match bonus
            if (pattern[pat_idx] == candidate[cand_idx]) {
                char_score += 5;
            }

            score += char_score;
            pat_idx++;
        } else {
            consecutive_bonus = 0;
        }
        cand_idx++;
    }

    if (pat_idx < pattern.size()) {
        out_score = 0;
        return false;
    }

    // Length penalty: prefer compact matches over spread-out strings
    score -= static_cast<int>(candidate.size()) * 2;

    out_score = score;
    if (positions) {
        *positions = std::move(matched_indices);
    }
    return true;
}

std::vector<std::string> IrisFuzzyMatcher::ScanFiles(const std::string& root_dir, size_t max_files) {
    std::vector<std::string> files;
    std::error_code ec;
    std::filesystem::path root(root_dir);

    if (!std::filesystem::exists(root, ec) || !std::filesystem::is_directory(root, ec)) {
        return files;
    }

    std::filesystem::recursive_directory_iterator it(
        root, std::filesystem::directory_options::skip_permission_denied, ec
    );
    std::filesystem::recursive_directory_iterator end;

    const auto& ignored = IgnoredDirectories();

    while (it != end && !ec) {
        if (it->is_directory(ec)) {
            std::string dir_name = it->path().filename().string();
            if (ignored.find(dir_name) != ignored.end()) {
                it.disable_recursion_pending();
            }
        } else if (it->is_regular_file(ec)) {
            files.push_back(NormalizePath(it->path()));
            if (files.size() >= max_files) break;
        }
        it.increment(ec);
    }

    return files;
}

std::vector<FuzzyMatchResult> IrisFuzzyMatcher::FilterAndRank(
    const std::string& pattern, const std::vector<std::string>& candidates, size_t max_results) {
    std::vector<FuzzyMatchResult> results;
    results.reserve(candidates.size());

    for (const auto& cand : candidates) {
        FuzzyMatchResult res;
        res.text = cand;
        if (Match(pattern, cand, res.score, &res.match_positions)) {
            results.push_back(std::move(res));
        }
    }

    std::sort(results.begin(), results.end(), [](const FuzzyMatchResult& a, const FuzzyMatchResult& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.text.size() < b.text.size();
    });

    if (results.size() > max_results) {
        results.resize(max_results);
    }
    return results;
}
