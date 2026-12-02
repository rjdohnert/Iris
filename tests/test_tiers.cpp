#include "iris_fuzzy.h"
#include "iris_git.h"
#include "iris_grep.h"
#include "iris_file_io.h"
#include "iris_largefile.h"
#include "iris_lsp.h"
#include "iris_console.h"
#include "iris_theme.h"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#endif

namespace {

struct TemporaryTestDirectory {
    std::filesystem::path path;

    TemporaryTestDirectory() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        for (unsigned int attempt = 0; attempt < 100; ++attempt) {
            path = std::filesystem::temp_directory_path() /
                ("iris_test_tiers_" + std::to_string(stamp) + "_" +
                 std::to_string(attempt));
            std::error_code ec;
            if (std::filesystem::create_directory(path, ec)) return;
        }
        assert(false && "unable to create test directory");
    }

    ~TemporaryTestDirectory() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

void TestLspCharacterToByteOffset() {
    std::size_t offset = 0;
    const std::string ascii = "abc";
    assert(LspCharacterToByteOffset(ascii, 2, LspPositionEncoding::Utf8, offset) && offset == 2);
    assert(LspCharacterToByteOffset(ascii, 2, LspPositionEncoding::Utf16, offset) && offset == 2);
    assert(LspCharacterToByteOffset(ascii, 2, LspPositionEncoding::Utf32, offset) && offset == 2);

    const std::string accented = "\xC3\xA9" "x";
    assert(LspCharacterToByteOffset(accented, 2, LspPositionEncoding::Utf8, offset) && offset == 2);
    assert(!LspCharacterToByteOffset(accented, 1, LspPositionEncoding::Utf8, offset));
    assert(LspCharacterToByteOffset(accented, 1, LspPositionEncoding::Utf16, offset) && offset == 2);

    const std::string supplementary = "A\xF0\x9F\x98\x80" "Z";
    assert(LspCharacterToByteOffset(supplementary, 5, LspPositionEncoding::Utf8, offset) && offset == 5);
    assert(LspCharacterToByteOffset(supplementary, 3, LspPositionEncoding::Utf16, offset) && offset == 5);
    assert(!LspCharacterToByteOffset(supplementary, 2, LspPositionEncoding::Utf16, offset));
    assert(LspCharacterToByteOffset(supplementary, 2, LspPositionEncoding::Utf32, offset) && offset == 5);
    assert(!LspCharacterToByteOffset(supplementary, 7, LspPositionEncoding::Utf16, offset));

    const std::string malformed("\xC0\xAF", 2);
    assert(!LspCharacterToByteOffset(malformed, 1, LspPositionEncoding::Utf8, offset));
}

void TestUtf8InputDecoder() {
    auto decode_one = [](const std::string& bytes, uint32_t expected) {
        std::string input = bytes;
        uint32_t codepoint = 0;
        assert(IrisDecodeUtf8Input(input, codepoint));
        assert(codepoint == expected);
        assert(input.empty());
    };

    decode_one("\xC2\xA2", 0x00A2);
    decode_one("\xE2\x82\xAC", 0x20AC);
    decode_one("\xF0\x9F\x98\x80", 0x1F600);

    for (const std::string& prefix : {
             std::string("\xC2", 1),
             std::string("\xE2\x82", 2),
             std::string("\xF0\x9F\x98", 3)}) {
        std::string input = prefix;
        const std::string original = input;
        uint32_t codepoint = 0;
        assert(!IrisDecodeUtf8Input(input, codepoint));
        assert(input == original);
    }

    auto expect_replacement_and_remainder = [](const std::string& bytes,
                                               const std::string& remainder) {
        std::string input = bytes;
        uint32_t codepoint = 0;
        assert(IrisDecodeUtf8Input(input, codepoint));
        assert(codepoint == 0xFFFD);
        assert(input == remainder);
    };

    expect_replacement_and_remainder("\xE2" "A\x82", "A\x82");
    expect_replacement_and_remainder("\xE2" "A", "A");
    expect_replacement_and_remainder("\xC0\xAF", "\xAF");
    expect_replacement_and_remainder("\xE0\x80\x80", "\x80\x80");
    expect_replacement_and_remainder("\xED\xA0\x80", "\xA0\x80");
    expect_replacement_and_remainder("\xF4\x90\x80\x80", "\x90\x80\x80");
    expect_replacement_and_remainder("\xF5\x80\x80\x80", "\x80\x80\x80");
    expect_replacement_and_remainder("\x80", "");
}

void TestLargeFileTruncationFlag() {
    TemporaryTestDirectory temp;
    const auto path = temp.path / "oversized-line.txt";
    constexpr std::size_t cap = 10 * 1024 * 1024;
    {
        std::ofstream out(path, std::ios::binary);
        assert(out.is_open());
        std::string oversized(cap + 17, 'x');
        out.write(oversized.data(), static_cast<std::streamsize>(oversized.size()));
        out << '\n' << "short line";
        assert(out.good());
    }

    IrisLargeFileReader reader;
    std::string error;
    assert(reader.Open(path.string(), error));

    bool truncated = false;
    const std::string first_read = reader.GetLine(0, &truncated);
    assert(first_read.size() == cap);
    assert(truncated);

    truncated = false;
    const std::string cached_read = reader.GetLine(0, &truncated);
    assert(cached_read == first_read);
    assert(truncated);

    truncated = true;
    assert(reader.GetLine(1, &truncated) == "short line");
    assert(!truncated);
}

void TestFileIoPermissionsAndBackupFailure() {
    TemporaryTestDirectory temp;
    const auto target = temp.path / "target.txt";
    {
        std::ofstream out(target, std::ios::binary);
        assert(out.is_open());
        out << "old contents";
    }

    std::string error;
#ifndef _WIN32
    assert(::chmod(target.c_str(), 0600) == 0);
#endif
    assert(WriteFileAtomically(target, "new contents", false, error));

    std::string contents;
    assert(ReadFileBytes(target, contents, error) == FileReadResult::Loaded);
    assert(contents == "new contents");

#ifndef _WIN32
    struct stat target_stat{};
    assert(::stat(target.c_str(), &target_stat) == 0);
    assert((target_stat.st_mode & 0777) == 0600);

    const auto backup_target = temp.path / "backup-target.txt";
    {
        std::ofstream out(backup_target, std::ios::binary);
        assert(out.is_open());
        out << "must remain unchanged";
    }
    const auto backup_path = std::filesystem::path(backup_target.string() + ".bak");
    assert(std::filesystem::create_directory(backup_path));

    error.clear();
    assert(!WriteFileAtomically(backup_target, "replacement", true, error));
    assert(!error.empty());
    assert(ReadFileBytes(backup_target, contents, error) == FileReadResult::Loaded);
    assert(contents == "must remain unchanged");
#endif
}

} // namespace

void TestTier1Git() {
    std::cout << "[TEST] Running Tier 1: Git Integration tests...\n";

    TemporaryTestDirectory temp_repo;
    const auto git_dir = temp_repo.path / ".git";
    assert(std::filesystem::create_directory(git_dir));
    {
        std::ofstream head(git_dir / "HEAD");
        head << "ref: refs/heads/audit-test\n";
    }

    // 1. Git branch detection
    std::string branch = IrisGit::GetBranch(temp_repo.path.string());
    std::cout << "  Current branch: " << (branch.empty() ? "(none)" : branch) << "\n";
    assert(branch == "audit-test");
    std::string root = IrisGit::FindRepoRoot(temp_repo.path.string());
    assert(!root.empty());

    // 2. Diff marks calculation
    std::vector<std::string> head = {"line 1", "line 2", "line 3", "line 4"};
    std::vector<std::string> current = {"line 1", "line 2 modified", "line 3", "line 3.5 added", "line 4"};
    auto marks = IrisGit::ComputeGutterMarks(head, current);
    assert(marks.size() == current.size());
    assert(marks[0] == GitGutterMark::None);
    assert(marks[1] == GitGutterMark::Modified);
    assert(marks[2] == GitGutterMark::None);
    assert(marks[3] == GitGutterMark::Added);
    assert(marks[4] == GitGutterMark::None);

    // 3. Unified diff generation
    std::string diff = IrisGit::GenerateUnifiedDiff("test.txt", head, current);
    assert(diff.find("--- a/test.txt") != std::string::npos);
    assert(diff.find("+++ b/test.txt") != std::string::npos);
    assert(diff.find("+line 3.5 added") != std::string::npos);

    std::cout << "  [PASS] Tier 1 Git Integration tests passed!\n";
}

void TestTier1Grep() {
    std::cout << "[TEST] Running Tier 1: Project Grep tests...\n";

    // Create a temporary test file
    std::string test_file = "grep_test_sample.tmp";
    {
        std::ofstream out(test_file);
        out << "Hello World\n";
        out << "Project Search Grep Target\n";
        out << "Another line here\n";
        out << "Grep Target Line Two\n";
    }

    auto matches = IrisGrep::Search("Grep Target", ".", false, 100);
    assert(!matches.empty());
    bool found_sample = false;
    for (const auto& m : matches) {
        if (m.file_path.find("grep_test_sample.tmp") != std::string::npos) {
            found_sample = true;
            assert(m.line_number == 2 || m.line_number == 4);
        }
    }
    assert(found_sample);

    std::filesystem::remove(test_file);
    std::cout << "  [PASS] Tier 1 Project Grep tests passed!\n";
}

void TestFuzzyMatcher() {
    std::cout << "[TEST] Running Fuzzy Matcher tests...\n";

    int score = 0;
    std::vector<int> positions;

    // 1. Basic matching
    assert(IrisFuzzyMatcher::Match("prj", "project.cpp", score, &positions));
    assert(score > 0);
    assert(positions.size() == 3);

    // 2. Empty pattern matches everything
    assert(IrisFuzzyMatcher::Match("", "anything.txt", score));

    // 3. Pattern longer than candidate fails
    assert(!IrisFuzzyMatcher::Match("verylongpattern", "short", score));

    // 4. Non-matching pattern fails
    assert(!IrisFuzzyMatcher::Match("xyz", "abcdef.txt", score));

    // 5. Ranking prefers CamelCase and word boundaries
    std::vector<std::string> candidates = {"foo_bar.cpp", "football.txt", "FooBar.h"};
    auto ranked = IrisFuzzyMatcher::FilterAndRank("fb", candidates, 10);
    assert(ranked.size() >= 2);
    // FooBar or foo_bar should rank higher than football
    assert(ranked[0].text.find("FooBar") != std::string::npos ||
           ranked[0].text.find("foo_bar") != std::string::npos);

    std::cout << "  [PASS] Fuzzy Matcher tests passed!\n";
}

void TestTier2Themes() {
    std::cout << "[TEST] Running Tier 2: 24-bit TrueColor Theme tests...\n";

    IrisThemeManager::Initialize();

    // 1. Color hex parsing
    IrisColor c = IrisColor::FromHex("#61afef");
    assert(c.is_rgb);
    assert(c.r == 0x61);
    assert(c.g == 0xaf);
    assert(c.b == 0xef);
    assert(c.ToFgAnsi() == "\x1b[38;2;97;175;239m");

    // 2. Theme switching
    bool set_onedark = IrisThemeManager::SetTheme("ONEDARK");
    assert(set_onedark);
    assert(IrisThemeManager::GetCurrentTheme().name == "ONEDARK");
    std::string kw_ansi = IrisThemeManager::GetTokenAnsi(SyntaxTokenType::Keyword);
    assert(kw_ansi.find("\x1b[38;2;") != std::string::npos);

    bool set_monokai = IrisThemeManager::SetTheme("MONOKAI");
    assert(set_monokai);
    assert(IrisThemeManager::GetCurrentTheme().name == "MONOKAI");

    bool set_dracula = IrisThemeManager::SetTheme("DRACULA");
    assert(set_dracula);
    assert(IrisThemeManager::GetCurrentTheme().name == "DRACULA");

    // 3. Custom theme registration
    ThemeColors custom;
    custom.name = "MYCUSTOM";
    custom.keyword = IrisColor::FromHex("#ff007f");
    IrisThemeManager::RegisterCustomTheme(custom);
    assert(IrisThemeManager::SetTheme("MYCUSTOM"));
    assert(IrisThemeManager::GetTokenAnsi(SyntaxTokenType::Keyword) == "\x1b[38;2;255;0;127m");

    // Reset to default
    IrisThemeManager::SetTheme("DEFAULT");
    std::cout << "  [PASS] Tier 2 TrueColor Theme tests passed!\n";
}

void TestTier4LargeFile() {
    std::cout << "[TEST] Running Tier 4: Large File Streaming tests...\n";

    std::string large_sample = "large_sample_test.tmp";
    const size_t total_lines = 10000;
    {
        std::ofstream out(large_sample, std::ios::binary);
        for (size_t i = 0; i < total_lines; ++i) {
            out << "Line number " << i << ": The quick brown fox jumps over the lazy dog\n";
        }
    }

    IrisLargeFileReader reader;
    std::string err;
    bool ok = reader.Open(large_sample, err);
    assert(ok);
    assert(reader.IsOpen());
    assert(reader.GetLineCount() == total_lines);

    // Retrieve line 0
    std::string l0 = reader.GetLine(0);
    assert(l0 == "Line number 0: The quick brown fox jumps over the lazy dog");

    // Retrieve line 5000
    std::string l5000 = reader.GetLine(5000);
    assert(l5000 == "Line number 5000: The quick brown fox jumps over the lazy dog");

    // Retrieve last line
    std::string l9999 = reader.GetLine(9999);
    assert(l9999 == "Line number 9999: The quick brown fox jumps over the lazy dog");

    // Byte reading for hex viewer
    char buf[16];
    size_t bytes = reader.ReadBytes(0, buf, sizeof(buf));
    assert(bytes == 16);
    assert(std::string(buf, 4) == "Line");

    reader.Close();
    std::filesystem::remove(large_sample);

    // Test trailing newline handling for large files (no phantom line)
    std::string newline_sample = "newline_test.tmp";
    {
        std::ofstream out(newline_sample, std::ios::binary);
        out << "First Line\nSecond Line\n";
    }
    IrisLargeFileReader reader_nl;
    assert(reader_nl.Open(newline_sample, err));
    assert(reader_nl.GetLineCount() == 2);
    assert(reader_nl.GetLine(0) == "First Line");
    assert(reader_nl.GetLine(1) == "Second Line");
    reader_nl.Close();
    std::filesystem::remove(newline_sample);

    std::cout << "  [PASS] Tier 4 Large File Streaming tests passed!\n";
}

void TestSecurityFixes() {
    std::cout << "[TEST] Running Security & Defect Fix tests...\n";

    // 1. Git shell injection prevention: filenames with quotes or metacharacters must be rejected
    std::vector<std::string> lines;
    assert(!IrisGit::LoadHeadLines("test\";calc.exe;\"", lines));
    assert(!IrisGit::LoadHeadLines("foo`bar`.txt", lines));
    assert(!IrisGit::LoadHeadLines("file$HOME.txt", lines));
    assert(!IrisGit::LoadHeadLines("file|command.txt", lines));

    // 2. Large file reader null pointer safety: passing nullptr to ReadBytes must return 0
    IrisLargeFileReader reader;
    assert(reader.ReadBytes(0, nullptr, 100) == 0);

    // 3. Fuzzy matcher integer overflow guard: huge candidate strings must be safely handled
    std::string huge_candidate(20000, 'a');
    int score = 0;
    assert(!IrisFuzzyMatcher::Match("a", huge_candidate, score));

    std::cout << "  [PASS] Security & Defect Fix tests passed!\n";
}

int main() {
    std::cout << "========================================\n";
    std::cout << " Iris Tiers 1-4 Modular Test Suite     \n";
    std::cout << "========================================\n";

    TestTier1Git();
    TestTier1Grep();
    TestFuzzyMatcher();
    TestTier2Themes();
    TestTier4LargeFile();
    TestSecurityFixes();
    TestLspCharacterToByteOffset();
    TestUtf8InputDecoder();
    TestLargeFileTruncationFlag();
    TestFileIoPermissionsAndBackupFailure();

    std::cout << "========================================\n";
    std::cout << " ALL TIERS 1-4 TESTS PASSED!            \n";
    std::cout << "========================================\n";
    return 0;
}
