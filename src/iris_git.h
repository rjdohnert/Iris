#pragma once

#include <cstdint>
#include <string>
#include <vector>

enum class GitGutterMark : uint8_t {
    None = 0,
    Added,
    Modified,
    Deleted
};

class IrisGit {
public:
    // Finds the current git branch name for the given workspace or file path.
    // Inspects .git/HEAD directly for speed (zero subprocess fork).
    // Returns empty string if not in a git repository.
    static std::string GetBranch(const std::string& start_path = ".");

    // Finds the root directory of the enclosing git repository.
    // Returns empty string if not inside a git repository.
    static std::string FindRepoRoot(const std::string& start_path = ".");

    // Gets the relative path of file_path with respect to the git repo root.
    // Returns empty string if not in a git repository.
    static std::string GetRepoRelativePath(const std::string& file_path);

    // Loads the HEAD revision of a file from git.
    // Returns true if successful and populates head_lines.
    static bool LoadHeadLines(const std::string& file_path, std::vector<std::string>& head_lines);

    // Computes line-by-line diff markers (Added, Modified, Deleted) comparing
    // current buffer lines against original HEAD lines using LCS diff algorithm.
    // The returned vector has the same size as current_lines.
    static std::vector<GitGutterMark> ComputeGutterMarks(
        const std::vector<std::string>& head_lines,
        const std::vector<std::string>& current_lines
    );

    // Generates a unified diff string comparing head_lines against current_lines.
    static std::string GenerateUnifiedDiff(
        const std::string& file_name,
        const std::vector<std::string>& head_lines,
        const std::vector<std::string>& current_lines
    );
};
