// Runs command-line regression cases against the centaur executable.
//
//   centaur_cli_tests <cases-file> <centaur-executable> [case-name ...]
//
// With no case names every case in the file is run. Paths in the cases are
// relative to the current directory, which CTest sets to the repository root.
// The format of the cases file is described at the top of tests/cli_cases.txt.

#include <cstdio>
#include <iostream>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _WIN32
#define CENTAUR_POPEN _popen
#define CENTAUR_PCLOSE _pclose
#else
#include <sys/wait.h>
#define CENTAUR_POPEN popen
#define CENTAUR_PCLOSE pclose
#endif

namespace {

struct Case {
    std::string name;
    int line = 0;
    std::vector<std::string> arguments;
    std::vector<std::string> expect;   // consecutive complete output lines
    std::vector<std::string> output;   // the complete output, line by line
    bool exact_output = false;
    std::vector<std::string> contains; // substrings of the output
    std::vector<std::string> match;    // regular expressions found in the output
    bool fails = false;                // non-zero exit status expected
};

std::runtime_error format_error(const std::string& file, int line, const std::string& what) {
    return std::runtime_error(file + ":" + std::to_string(line) + ": " + what);
}

// Splits a command line the way a shell would for plain words and quoted
// strings: whitespace separates, and '...' or "..." group without escapes.
std::vector<std::string> split_arguments(const std::string& text,
                                         const std::string& file,
                                         int line) {
    std::vector<std::string> arguments;
    std::string current;
    bool in_word = false;
    char quote = '\0';
    for (const char ch : text) {
        if (quote != '\0') {
            if (ch == quote) {
                quote = '\0';
            } else {
                current.push_back(ch);
            }
        } else if (ch == '\'' || ch == '"') {
            quote = ch;
            in_word = true;
        } else if (ch == ' ' || ch == '\t') {
            if (in_word) {
                arguments.push_back(current);
                current.clear();
                in_word = false;
            }
        } else {
            current.push_back(ch);
            in_word = true;
        }
    }
    if (quote != '\0') {
        throw format_error(file, line, "unterminated quote in run line");
    }
    if (in_word) {
        arguments.push_back(current);
    }
    return arguments;
}

std::vector<Case> read_cases(const std::string& file) {
    std::ifstream in(file);
    if (!in) {
        throw std::runtime_error("could not open cases file: " + file);
    }
    std::vector<Case> cases;
    std::set<std::string> names;
    std::string raw;
    int line = 0;
    while (std::getline(in, raw)) {
        ++line;
        if (!raw.empty() && raw.back() == '\r') {
            raw.pop_back();
        }
        const std::size_t start = raw.find_first_not_of(" \t");
        if (start == std::string::npos || raw[start] == '#') {
            continue;
        }
        const std::size_t space = raw.find(' ', start);
        const std::string keyword = raw.substr(start, space - start);
        // Everything after the single space that follows the keyword, kept
        // verbatim so expected lines may have leading or inner spaces.
        const std::string rest = space == std::string::npos ? "" : raw.substr(space + 1);

        if (keyword == "test") {
            const std::string name = rest.substr(0, rest.find_last_not_of(" \t") + 1);
            if (name.empty() || !names.insert(name).second) {
                throw format_error(file, line, "missing or duplicate test name '" + name + "'");
            }
            cases.emplace_back();
            cases.back().name = name;
            cases.back().line = line;
            continue;
        }
        if (cases.empty()) {
            throw format_error(file, line, "'" + keyword + "' before the first test");
        }
        Case& current = cases.back();
        if (keyword == "run") {
            current.arguments = split_arguments(rest, file, line);
        } else if (keyword == "expect") {
            current.expect.push_back(rest);
        } else if (keyword == "output") {
            current.output.push_back(rest);
            current.exact_output = true;
        } else if (keyword == "contains") {
            current.contains.push_back(rest);
        } else if (keyword == "match") {
            current.match.push_back(rest);
        } else if (keyword == "fails") {
            current.fails = true;
        } else {
            throw format_error(file, line, "unknown keyword '" + keyword + "'");
        }
    }
    return cases;
}

std::string quote_for_shell(const std::string& argument) {
#ifdef _WIN32
    std::string quoted = "\"";
    for (const char ch : argument) {
        if (ch == '"') {
            quoted += '\\';
        }
        quoted += ch;
    }
    return quoted + "\"";
#else
    std::string quoted = "'";
    for (const char ch : argument) {
        if (ch == '\'') {
            quoted += "'\\''";
        } else {
            quoted += ch;
        }
    }
    return quoted + "'";
#endif
}

struct Result {
    std::string output; // stdout and stderr, interleaved as written
    int status = 0;
};

Result run(const std::string& executable, const std::vector<std::string>& arguments) {
    std::string command = quote_for_shell(executable);
    for (const auto& argument : arguments) {
        command += " " + quote_for_shell(argument);
    }
    command += " 2>&1";
#ifdef _WIN32
    command = "\"" + command + "\""; // cmd.exe strips one outer pair of quotes
#endif
    FILE* pipe = CENTAUR_POPEN(command.c_str(), "r");
    if (pipe == nullptr) {
        throw std::runtime_error("could not run: " + command);
    }
    Result result;
    char buffer[4096];
    std::size_t count = 0;
    while ((count = std::fread(buffer, 1, sizeof buffer, pipe)) > 0) {
        result.output.append(buffer, count);
    }
    const int status = CENTAUR_PCLOSE(pipe);
#ifdef _WIN32
    result.status = status;
#else
    result.status = WIFEXITED(status) ? WEXITSTATUS(status) : 128;
#endif
    return result;
}

std::vector<std::string> split_lines(const std::string& text) {
    std::vector<std::string> lines;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        lines.push_back(line);
    }
    return lines;
}

bool appear_consecutively(const std::vector<std::string>& lines,
                          const std::vector<std::string>& wanted) {
    if (wanted.size() > lines.size()) {
        return false;
    }
    for (std::size_t start = 0; start + wanted.size() <= lines.size(); ++start) {
        bool all = true;
        for (std::size_t i = 0; i < wanted.size() && all; ++i) {
            all = lines[start + i] == wanted[i];
        }
        if (all) {
            return true;
        }
    }
    return false;
}

void print_block(const std::string& title, const std::vector<std::string>& lines) {
    std::cerr << "  " << title << ":\n";
    for (const auto& line : lines) {
        std::cerr << "    | " << line << '\n';
    }
}

// Runs one case and reports every unmet expectation. Returns true on success.
bool check(const Case& test, const std::string& executable) {
    const Result result = run(executable, test.arguments);
    const std::vector<std::string> lines = split_lines(result.output);
    std::vector<std::string> problems;

    if (test.fails && result.status == 0) {
        problems.push_back("expected a non-zero exit status, got 0");
    }
    if (!test.fails && result.status != 0) {
        problems.push_back("exit status " + std::to_string(result.status));
    }
    if (!test.expect.empty() && !appear_consecutively(lines, test.expect)) {
        problems.push_back("the expected lines do not appear consecutively in the output");
    }
    if (test.exact_output && lines != test.output) {
        problems.push_back("the output is not exactly the expected lines");
    }
    for (const auto& text : test.contains) {
        if (result.output.find(text) == std::string::npos) {
            problems.push_back("the output does not contain: " + text);
        }
    }
    for (const auto& pattern : test.match) {
        if (!std::regex_search(result.output, std::regex(pattern))) {
            problems.push_back("the output does not match: " + pattern);
        }
    }

    if (problems.empty()) {
        return true;
    }
    std::cerr << "FAILED " << test.name << " (cases file line " << test.line << ")\n";
    for (const auto& problem : problems) {
        std::cerr << "  " << problem << '\n';
    }
    std::string command = "centaur";
    for (const auto& argument : test.arguments) {
        // Quoted only where a shell needs it, so the line can be pasted.
        const bool plain = !argument.empty() &&
                           argument.find_first_not_of(
                               "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"
                               "0123456789_./:=+,-") == std::string::npos;
        command += " " + (plain ? argument : quote_for_shell(argument));
    }
    std::cerr << "  command: " << command << '\n';
    if (!test.expect.empty()) {
        print_block("expected lines", test.expect);
    }
    if (test.exact_output) {
        print_block("expected output", test.output);
    }
    print_block("actual output", lines);
    return false;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::cerr << "usage: " << argv[0]
                  << " <cases-file> <centaur-executable> [case-name ...]\n";
        return 2;
    }
    try {
        const std::vector<Case> cases = read_cases(argv[1]);
        const std::string executable = argv[2];
        const std::set<std::string> wanted(argv + 3, argv + argc);

        std::set<std::string> known;
        for (const auto& test : cases) {
            known.insert(test.name);
        }
        for (const auto& name : wanted) {
            if (known.count(name) == 0) {
                std::cerr << "no such case: " << name << '\n';
                return 2;
            }
        }

        int run_count = 0;
        int failed = 0;
        for (const auto& test : cases) {
            if (!wanted.empty() && wanted.count(test.name) == 0) {
                continue;
            }
            ++run_count;
            if (!check(test, executable)) {
                ++failed;
            }
        }
        if (wanted.empty()) {
            std::cout << (run_count - failed) << " of " << run_count << " cases passed\n";
        }
        return failed == 0 ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << "error: " << error.what() << '\n';
        return 2;
    }
}
