#include "iris_git.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#ifdef _WIN32
#define POPEN _popen
#define PCLOSE _pclose
#else
#define POPEN popen
#define PCLOSE pclose
#endif

namespace {

std::string Trim(const std::string& str) {
    size_t start = 0;
    while (start < str.size() && (str[start] == ' ' || str[start] == '\t' || str[start] == '\r' || str[start] == '\n')) {
        start++;
    }
    size_t end = str.size();
    while (end > start && (str[end - 1] == ' ' || str[end - 1] == '\t' || str[end - 1] == '\r' || str[end - 1] == '\n')) {
        end--;
    }
    return str.substr(start, end - start);
}

std::filesystem::path ResolveGitDir(const std::filesystem::path& git_entry) {
    std::error_code ec;
    if (std::filesystem::is_directory(git_entry, ec)) {
        return git_entry;
    }
    if (std::filesystem::is_regular_file(git_entry, ec)) {
        std::ifstream f(git_entry);
        if (f.is_open()) {
            std::string line;
            if (std::getline(f, line)) {
                line = Trim(line);
                const std::string prefix = "gitdir:";
                if (line.rfind(prefix, 0) == 0) {
                    std::string target = Trim(line.substr(prefix.size()));
                    std::filesystem::path p(target);
                    if (p.is_relative()) {
                        return (git_entry.parent_path() / p).lexically_normal();
                    }
                    return p;
                }
            }
        }
    }
    return {};
}

} // namespace

std::string IrisGit::FindRepoRoot(const std::string& start_path) {
    std::error_code ec;
    std::filesystem::path current = std::filesystem::absolute(start_path.empty() ? "." : start_path, ec);
    if (ec) return "";

    if (!std::filesystem::is_directory(current, ec)) {
        current = current.parent_path();
    }

    while (!current.empty()) {
        std::filesystem::path git_candidate = current / ".git";
        if (std::filesystem::exists(git_candidate, ec)) {
            return current.string();
        }
        std::filesystem::path parent = current.parent_path();
        if (parent == current) break;
        current = parent;
    }
    return "";
}

std::string IrisGit::GetRepoRelativePath(const std::string& file_path) {
    std::string root = FindRepoRoot(file_path);
    if (root.empty()) return "";

    std::error_code ec;
    std::filesystem::path abs_file = std::filesystem::absolute(file_path, ec);
    if (ec) return "";
    std::filesystem::path abs_root = std::filesystem::path(root);

    std::filesystem::path rel = std::filesystem::relative(abs_file, abs_root, ec);
    if (ec) return "";

    std::string s = rel.generic_string();
    return s;
}

std::string IrisGit::GetBranch(const std::string& start_path) {
    std::string repo_root = FindRepoRoot(start_path);
    if (repo_root.empty()) return "";

    std::filesystem::path git_dir = ResolveGitDir(std::filesystem::path(repo_root) / ".git");
    if (git_dir.empty()) return "";

    std::filesystem::path head_file = git_dir / "HEAD";
    std::ifstream head(head_file);
    if (!head.is_open()) return "";

    std::string line;
    if (std::getline(head, line)) {
        line = Trim(line);
        const std::string ref_prefix = "ref: refs/heads/";
        if (line.rfind(ref_prefix, 0) == 0) {
            return line.substr(ref_prefix.size());
        }
        // Detached HEAD: hash
        if (line.size() >= 7) {
            bool all_hex = true;
            for (size_t i = 0; i < 7; ++i) {
                if (!std::isxdigit(static_cast<unsigned char>(line[i]))) {
                    all_hex = false;
                    break;
                }
            }
            if (all_hex) {
                return "(" + line.substr(0, 7) + ")";
            }
        }
    }
    return "";
}

bool IrisGit::LoadHeadLines(const std::string& file_path, std::vector<std::string>& head_lines) {
    head_lines.clear();
    std::string repo_root = FindRepoRoot(file_path);
    if (repo_root.empty()) return false;

    std::string rel_path = GetRepoRelativePath(file_path);
    if (rel_path.empty()) return false;

    // Security: Validate repo_root and rel_path against shell metacharacters to prevent command injection
    auto has_shell_metachars = [](const std::string& s) {
        return s.find_first_of("\"`$;|&><\r\n") != std::string::npos;
    };
    if (has_shell_metachars(repo_root) || has_shell_metachars(rel_path)) {
        return false;
    }

    // Execute git show "HEAD:<rel_path>" from repo_root
    std::string cmd = "git -C \"" + repo_root + "\" show \"HEAD:" + rel_path + "\" 2>";
#ifdef _WIN32
    cmd += "NUL";
#else
    cmd += "/dev/null";
#endif

    FILE* pipe = POPEN(cmd.c_str(), "r");
    if (!pipe) return false;

    std::string full_output;
    char buffer[4096];
    while (fgets(buffer, sizeof(buffer), pipe)) {
        full_output += buffer;
    }
    int exit_code = PCLOSE(pipe);
    if (exit_code != 0) return false;

    std::istringstream stream(full_output);
    std::string line;
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        head_lines.push_back(std::move(line));
    }
    return true;
}

std::vector<GitGutterMark> IrisGit::ComputeGutterMarks(
    const std::vector<std::string>& head_lines,
    const std::vector<std::string>& current_lines)
{
    const size_t n = head_lines.size();
    const size_t m = current_lines.size();
    std::vector<GitGutterMark> marks(m, GitGutterMark::None);
    if (m == 0) return marks;
    if (n == 0) {
        std::fill(marks.begin(), marks.end(), GitGutterMark::Added);
        return marks;
    }

    // For very large buffers (> 5000 lines), fallback to fast prefix/suffix anchor matching
    if (n > 4000 || m > 4000) {
        size_t common_prefix = 0;
        while (common_prefix < n && common_prefix < m && head_lines[common_prefix] == current_lines[common_prefix]) {
            marks[common_prefix] = GitGutterMark::None;
            common_prefix++;
        }
        size_t common_suffix = 0;
        while (common_suffix < (n - common_prefix) && common_suffix < (m - common_prefix) &&
               head_lines[n - 1 - common_suffix] == current_lines[m - 1 - common_suffix]) {
            marks[m - 1 - common_suffix] = GitGutterMark::None;
            common_suffix++;
        }
        for (size_t i = common_prefix; i < m - common_suffix; ++i) {
            marks[i] = (m > n) ? GitGutterMark::Added : GitGutterMark::Modified;
        }
        return marks;
    }

    // Standard LCS-based diff for lines using flat 1D vector to eliminate thousands of heap allocations
    // dp stores length of LCS
    std::vector<int> dp((n + 1) * (m + 1), 0);
    auto at = [&](size_t row, size_t col) -> int& {
        return dp[row * (m + 1) + col];
    };

    for (size_t i = 1; i <= n; ++i) {
        for (size_t j = 1; j <= m; ++j) {
            if (head_lines[i - 1] == current_lines[j - 1]) {
                at(i, j) = at(i - 1, j - 1) + 1;
            } else {
                at(i, j) = (std::max)(at(i - 1, j), at(i, j - 1));
            }
        }
    }

    // Backtrack to label additions, modifications, and deletions
    std::vector<bool> current_matched(m, false);
    std::vector<bool> head_matched(n, false);
    size_t i = n, j = m;
    while (i > 0 && j > 0) {
        if (head_lines[i - 1] == current_lines[j - 1]) {
            current_matched[j - 1] = true;
            head_matched[i - 1] = true;
            i--;
            j--;
        } else if (at(i - 1, j) >= at(i, j - 1)) {
            i--;
        } else {
            j--;
        }
    }

    // Determine marks
    for (size_t cur = 0; cur < m; ++cur) {
        if (!current_matched[cur]) {
            marks[cur] = GitGutterMark::Added;
        }
    }

    // Refine: if an added block replaces a deleted block, mark as Modified
    // Also track deletion marks
    size_t cur_idx = 0;
    size_t head_idx = 0;
    while (cur_idx < m || head_idx < n) {
        if (cur_idx < m && head_idx < n && current_matched[cur_idx] && head_matched[head_idx]) {
            cur_idx++;
            head_idx++;
            continue;
        }
        size_t cur_unmatched_start = cur_idx;
        while (cur_idx < m && !current_matched[cur_idx]) cur_idx++;
        size_t cur_unmatched_count = cur_idx - cur_unmatched_start;

        size_t head_unmatched_start = head_idx;
        while (head_idx < n && !head_matched[head_idx]) head_idx++;
        size_t head_unmatched_count = head_idx - head_unmatched_start;

        if (cur_unmatched_count > 0 && head_unmatched_count > 0) {
            // Modification
            for (size_t k = cur_unmatched_start; k < cur_idx; ++k) {
                marks[k] = GitGutterMark::Modified;
            }
        } else if (cur_unmatched_count == 0 && head_unmatched_count > 0) {
            // Deletion only: place Deleted marker on adjacent line if possible
            if (cur_idx < m) {
                if (marks[cur_idx] == GitGutterMark::None) {
                    marks[cur_idx] = GitGutterMark::Deleted;
                }
            } else if (cur_unmatched_start > 0) {
                if (marks[cur_unmatched_start - 1] == GitGutterMark::None) {
                    marks[cur_unmatched_start - 1] = GitGutterMark::Deleted;
                }
            }
        }
    }

    return marks;
}

std::string IrisGit::GenerateUnifiedDiff(
    const std::string& file_name,
    const std::vector<std::string>& head_lines,
    const std::vector<std::string>& current_lines)
{
    std::ostringstream diff;
    diff << "--- a/" << file_name << "\n";
    diff << "+++ b/" << file_name << "\n";

    const size_t n = head_lines.size();
    const size_t m = current_lines.size();

    // LCS table
    std::vector<std::vector<int>> dp(n + 1, std::vector<int>(m + 1, 0));
    for (size_t i = 1; i <= n; ++i) {
        for (size_t j = 1; j <= m; ++j) {
            if (head_lines[i - 1] == current_lines[j - 1]) {
                dp[i][j] = dp[i - 1][j - 1] + 1;
            } else {
                dp[i][j] = (std::max)(dp[i - 1][j], dp[i][j - 1]);
            }
        }
    }

    struct DiffOp {
        char type; // ' ', '-', '+'
        std::string line;
        int orig_line;
        int new_line;
    };
    std::vector<DiffOp> ops;
    size_t i = n, j = m;
    while (i > 0 || j > 0) {
        if (i > 0 && j > 0 && head_lines[i - 1] == current_lines[j - 1]) {
            ops.push_back({' ', head_lines[i - 1], static_cast<int>(i), static_cast<int>(j)});
            i--; j--;
        } else if (j > 0 && (i == 0 || dp[i][j - 1] >= dp[i - 1][j])) {
            ops.push_back({'+', current_lines[j - 1], 0, static_cast<int>(j)});
            j--;
        } else if (i > 0 && (j == 0 || dp[i][j - 1] < dp[i - 1][j])) {
            ops.push_back({'-', head_lines[i - 1], static_cast<int>(i), 0});
            i--;
        }
    }
    std::reverse(ops.begin(), ops.end());

    if (ops.empty()) {
        diff << "@@ -0,0 +0,0 @@ (No differences)\n";
        return diff.str();
    }

    // Output unified diff hunks
    diff << "@@ -1," << n << " +1," << m << " @@\n";
    for (const auto& op : ops) {
        diff << op.type << op.line << "\n";
    }

    return diff.str();
}
