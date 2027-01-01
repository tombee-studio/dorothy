/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
#include "../include/z3.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <tuple>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace z3 {

namespace {

// ===== Processes =====

const size_t kMostOutput = 16 << 20; // bytes

struct Run {
    string problem;  // why there is no normal end, or ""
    int status = -1; // the exit code
    string output;
};

// Starts a program without a shell, writes `input` to its standard input and
// reads its standard output. Both happen at the same time, because a program
// that waits for its output to be read does not read its input.
#ifdef _WIN32
struct Pipes {
    HANDLE input, output, job;
    const string *text;
    string read;
    bool too_long = false;
};

DWORD WINAPI write_input(void *data) {
    auto &pipes = *(Pipes *)data;
    const string &text = *pipes.text;
    for (size_t done = 0; done < text.size();) {
        DWORD written = 0;
        if (!WriteFile(pipes.input, &text[done], (DWORD)std::min<size_t>(text.size() - done, 65536), &written, nullptr)) break;
        done += written;
    }
    CloseHandle(pipes.input);
    return 0;
}

DWORD WINAPI read_output(void *data) {
    auto &pipes = *(Pipes *)data;
    char buffer[65536];
    DWORD count = 0;
    while (ReadFile(pipes.output, buffer, sizeof(buffer), &count, nullptr)) {
        pipes.read.append(buffer, count);
        if (pipes.read.size() > kMostOutput) {
            pipes.too_long = true;
            TerminateJobObject(pipes.job, 1);
            break;
        }
    }
    return 0;
}

Run run(const fs::path &program, const vector<string> &arguments, const string &input, double seconds) {
    Run result;
    result.problem = "it could not be started";
    // None of the arguments needs quotes, and a path cannot contain any.
    std::wstring command = L"\"" + program.wstring() + L"\"";
    for (auto &argument : arguments) command += L" " + std::wstring(argument.begin(), argument.end());

    SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
    HANDLE in_read = nullptr, in_write = nullptr, out_read = nullptr, out_write = nullptr;
    if (!CreatePipe(&in_read, &in_write, &inherit, 0)) return result;
    if (!CreatePipe(&out_read, &out_write, &inherit, 0)) {
        CloseHandle(in_read);
        CloseHandle(in_write);
        return result;
    }
    SetHandleInformation(in_write, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(out_read, HANDLE_FLAG_INHERIT, 0);
    HANDLE nowhere = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr);

    // Ends the program together with Dorothy, and with everything it started.
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = in_read;
    startup.hStdOutput = out_write;
    startup.hStdError = nowhere;
    PROCESS_INFORMATION process{};
    // The program inherits this, so that a crash does not open a window.
    UINT mode = SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    bool started = CreateProcessW(program.c_str(), &command[0], nullptr, nullptr, TRUE,
                                  CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process);
    SetErrorMode(mode);
    for (auto handle : {in_read, out_write, nowhere}) CloseHandle(handle);
    if (started && !AssignProcessToJobObject(job, process.hProcess)) {
        TerminateProcess(process.hProcess, 1);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        started = false;
    }
    if (!started) {
        for (auto handle : {in_write, out_read, job}) CloseHandle(handle);
        return result;
    }
    result.problem = "";

    Pipes pipes{in_write, out_read, job, &input, "", false};
    HANDLE writer = CreateThread(nullptr, 0, write_input, &pipes, 0, nullptr);
    HANDLE reader = CreateThread(nullptr, 0, read_output, &pipes, 0, nullptr);
    if (!writer) CloseHandle(in_write);
    ResumeThread(process.hThread);
    HANDLE both[] = {process.hProcess, reader};
    if (!writer || !reader) result.problem = "there are too many threads";
    else if (WaitForMultipleObjects(2, both, TRUE, (DWORD)(seconds * 1000)) == WAIT_TIMEOUT) result.problem = "it did not answer in time";
    TerminateJobObject(job, 1); // also lets the threads end
    WaitForSingleObject(process.hProcess, INFINITE);
    for (auto thread : {writer, reader}) {
        if (!thread) continue;
        WaitForSingleObject(thread, INFINITE);
        CloseHandle(thread);
    }
    DWORD code = 0;
    GetExitCodeProcess(process.hProcess, &code);
    for (auto handle : {process.hThread, process.hProcess, out_read, job}) CloseHandle(handle);
    if (pipes.too_long) result.problem = "its output is too long";
    else if (result.problem.empty() && code > 255) result.problem = "it crashed"; // an exception
    result.status = (int)code;
    result.output = pipes.read;
    return result;
}
#else
// The same file, but not as one of the standard streams, and closed when
// another program starts.
int moved(int file) {
    int copy = fcntl(file, F_DUPFD_CLOEXEC, 3);
    close(file);
    return copy;
}

Run run(const fs::path &program, const vector<string> &arguments, const string &input, double seconds) {
    typedef std::chrono::steady_clock Clock;
    Run result;
    result.problem = "it could not be started";
    int in[2], out[2];
    if (pipe(in)) return result;
    if (pipe(out)) {
        close(in[0]);
        close(in[1]);
        return result;
    }
    for (int *file : {&in[0], &in[1], &out[0], &out[1]}) *file = moved(*file);
    vector<char *> argv{const_cast<char *>(program.c_str())};
    for (auto &argument : arguments) argv.push_back(const_cast<char *>(argument.c_str()));
    argv.push_back(nullptr);

    // Writing to a program that has ended must not end this one.
    struct sigaction ignore {}, before {};
    ignore.sa_handler = SIG_IGN;
    sigaction(SIGPIPE, &ignore, &before);
    pid_t child = in[0] < 0 || in[1] < 0 || out[0] < 0 || out[1] < 0 ? -1 : fork();
    if (child == 0) {
        sigaction(SIGPIPE, &before, nullptr);
        dup2(in[0], 0);
        dup2(out[1], 1);
        int nowhere = open("/dev/null", O_WRONLY);
        if (nowhere >= 0) dup2(nowhere, 2);
        execv(argv[0], argv.data());
        _exit(127);
    }
    close(in[0]);
    close(out[1]);
    if (child < 0) {
        close(in[1]);
        close(out[0]);
        sigaction(SIGPIPE, &before, nullptr);
        return result;
    }
    result.problem = "";

    auto deadline = Clock::now() + std::chrono::duration<double>(seconds);
    auto remaining = [&] { // in milliseconds
        return (int)std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
    };
    fcntl(in[1], F_SETFL, O_NONBLOCK);
    fcntl(out[0], F_SETFL, O_NONBLOCK);
    size_t written = 0;
    bool writing = true, reading = true;
    while (reading && result.problem.empty()) {
        if (writing && written == input.size()) {
            close(in[1]);
            writing = false;
        }
        struct pollfd files[] = {{out[0], POLLIN, 0}, {in[1], POLLOUT, 0}};
        int left = remaining();
        if (left <= 0) {
            result.problem = "it did not answer in time";
            break;
        }
        if (poll(files, writing ? 2 : 1, left) <= 0) continue;
        if (files[0].revents) {
            char buffer[65536];
            ssize_t count = read(out[0], buffer, sizeof(buffer));
            if (count > 0) result.output.append(buffer, count);
            else if (count == 0 || (errno != EAGAIN && errno != EINTR)) reading = false;
            if (result.output.size() > kMostOutput) result.problem = "its output is too long";
        }
        if (writing && files[1].revents) {
            ssize_t count = write(in[1], input.data() + written, input.size() - written);
            if (count > 0) written += count;
            else if (count < 0 && errno != EAGAIN && errno != EINTR) written = input.size(); // it does not want the rest
        }
    }
    if (writing) close(in[1]);
    close(out[0]);
    sigaction(SIGPIPE, &before, nullptr);

    int status = 0;
    if (result.problem.empty()) { // it has closed its output, so it should end now
        while (waitpid(child, &status, WNOHANG) == 0) {
            if (remaining() <= 0) {
                result.problem = "it did not answer in time";
                break;
            }
            poll(nullptr, 0, 1);
        }
    }
    if (!result.problem.empty()) {
        kill(child, SIGKILL);
        while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
    } else if (WIFEXITED(status)) {
        result.status = WEXITSTATUS(status);
        if (result.status == 127) result.problem = "it could not be started";
    } else {
        result.problem = "it crashed";
    }
    return result;
}
#endif

// ===== Finding the program =====

#ifdef _WIN32
typedef std::wstring Text;
const wchar_t kSeparator = L';';
Text variable(const char *name) {
    const wchar_t *value = _wgetenv(Text(name, name + string(name).size()).c_str());
    return value ? value : L"";
}
// Windows runs .bat and .cmd files with a shell.
bool is_program(const fs::path &path) {
    string extension = path.extension().string();
    for (char &c : extension) c = (char)tolower(c);
    std::error_code error;
    return extension == ".exe" && fs::is_regular_file(path, error);
}
const char *const kName = "z3.exe";
#else
typedef string Text;
const char kSeparator = ':';
Text variable(const char *name) {
    const char *value = getenv(name);
    return value ? value : "";
}
bool is_program(const fs::path &path) {
    std::error_code error;
    return fs::is_regular_file(path, error) && access(path.c_str(), X_OK) == 0;
}
const char *const kName = "z3";
#endif

fs::path find_in_path() {
    Text directories = variable("PATH");
    for (size_t start = 0; start <= directories.size();) {
        size_t end = std::min(directories.find(kSeparator, start), directories.size());
        Text name = directories.substr(start, end - start);
        start = end + 1;
        if (name.size() > 1 && name.front() == '"' && name.back() == '"') name = name.substr(1, name.size() - 2);
        fs::path directory(name);
        // A relative one would depend on the current directory, where a file
        // that only looks like Z3 may be.
        if (directory.is_absolute() && is_program(directory / kName)) return directory / kName;
    }
    return {};
}

// ===== Output =====

// Reads one SMT-LIB expression. Returns false if there is no complete one.
struct Expression {
    string text; // with single spaces
    vector<Expression> items;
    bool list = false;
};
const int kMostDepth = 1000;

void skip_space(const string &text, size_t &at) {
    while (at < text.size() && isspace((unsigned char)text[at])) ++at;
}

bool read_expression(const string &text, size_t &at, Expression &out, int depth = 0) {
    skip_space(text, at);
    if (at == text.size() || text[at] == ')' || depth > kMostDepth) return false;
    if (text[at] == '(') {
        out.list = true;
        out.text = "(";
        ++at;
        while (true) {
            skip_space(text, at);
            if (at == text.size()) return false;
            if (text[at] == ')') break;
            Expression item;
            if (!read_expression(text, at, item, depth + 1)) return false;
            out.text += (out.items.empty() ? "" : " ") + item.text;
            out.items.push_back(item);
        }
        out.text += ")";
        ++at;
        return true;
    }
    size_t start = at;
    if (text[at] == '"' || text[at] == '|') {
        char quote = text[at++];
        while (true) {
            at = text.find(quote, at);
            if (at == string::npos) return false;
            ++at;
            if (quote == '|' || at == text.size() || text[at] != '"') break;
            ++at; // "" is a quote inside a string
        }
    } else {
        while (at < text.size() && !isspace((unsigned char)text[at]) && !strchr("()\"|", text[at])) ++at;
    }
    out.text = text.substr(start, at - start);
    return true;
}

const char *const kEnd = "dorothy-end"; // after this, nothing is missing

Reply not_known(const string &reason) {
    Reply reply;
    reply.reason = reason;
    return reply;
}

// Only accepts exactly what ask() expects. Z3 goes on after an error, without
// the assertion that it did not understand, so the answer after one is wrong.
Reply understand(const Run &run, const vector<string> &names) {
    if (!run.problem.empty()) return not_known(run.problem);
    vector<Expression> parts;
    size_t at = 0;
    for (Expression part; read_expression(run.output, at, part); part = {}) parts.push_back(part);
    skip_space(run.output, at);
    auto is_error = [](const Expression &e) { return e.list && e.items.size() == 2 && e.items[0].text == "error"; };
    if (!parts.empty() && is_error(parts[0])) return not_known("it reported " + parts[0].items[1].text);
    const Reply broken = not_known("its output was not understood");
    if (at != run.output.size() || parts.size() != (names.empty() ? 3 : 4) || parts.back().text != kEnd) return broken;
    if (parts[1].items.size() != 2 || parts[1].items[0].text != ":reason-unknown") return broken;

    Reply reply;
    const string &answer = parts[0].text;
    if (answer != "sat" && answer != "unsat" && answer != "unknown") return broken;
    reply.answer = answer == "sat" ? SAT : answer == "unsat" ? UNSAT : UNKNOWN;
    if (reply.answer == UNKNOWN) {
        string reason = parts[1].items[1].text;
        reply.gave_up = true;
        reply.reason = "it gave up: " + reason.substr(1, std::max<size_t>(reason.size(), 2) - 2);
    }
    bool failed = !names.empty() && is_error(parts[2]); // there are no values
    if (run.status != (failed ? 1 : 0)) return broken;
    if (reply.answer != SAT) return failed || names.empty() || answer == "unknown" ? reply : broken;
    if (names.empty()) return reply;
    if (failed || parts[2].items.size() != names.size()) return broken;
    for (size_t i = 0; i < names.size(); ++i) {
        auto &pair = parts[2].items[i].items;
        if (pair.size() != 2 || pair[0].text != names[i]) return broken;
        reply.values[names[i]] = pair[1].text;
    }
    return reply;
}

bool is_symbol(const string &name) {
    if (name.empty() || isdigit((unsigned char)name[0])) return false;
    for (char c : name) if (!isalnum((unsigned char)c) && c != '_') return false;
    return true;
}

} // namespace

string Solver::text() const {
    // u8string() is another type since C++20.
    auto name = path.u8string();
    string file(name.begin(), name.end());
    if (state == READY) return "Z3 " + version + " (" + file + ")";
    if (state == OFF) return "Z3 is turned off by DOROTHY_Z3";
    if (state == MISSING) return "Z3 was not found";
    return "Z3 (" + file + ") cannot be used: " + problem;
}

Solver find() {
    Solver solver;
    Text wanted = variable("DOROTHY_Z3");
    if (wanted == Text{'o', 'f', 'f'}) {
        solver.state = Solver::OFF;
        return solver;
    }
    solver.path = wanted.empty() ? find_in_path() : fs::path(wanted);
    if (solver.path.empty()) return solver;
    solver.state = Solver::UNUSABLE;
    std::error_code error;
    if (!solver.path.is_absolute()) solver.path = fs::absolute(solver.path, error);
    if (error || !is_program(solver.path)) {
        solver.problem = "it is not a program";
        return solver;
    }
    Run answer = run(solver.path, {"--version"}, "", 20);
    int major = 0, minor = 0, patch = 0;
    if (!answer.problem.empty()) {
        solver.problem = answer.problem;
    } else if (answer.status != 0 || sscanf(answer.output.c_str(), "Z3 version %9d.%9d.%9d", &major, &minor, &patch) != 3) {
        solver.problem = "it did not tell its version";
    } else {
        solver.version = std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(patch);
        if (std::tie(major, minor, patch) >= std::make_tuple(4, 8, 12) && major <= 5) solver.state = Solver::READY;
        else solver.problem = "version " + solver.version + " is not supported, only 4.8.12 to 5.x";
    }
    return solver;
}

Reply ask(const Solver &solver, const string &script, const vector<string> &names, const Limits &limits) {
    if (!solver.ready()) return not_known(solver.text());
    string input = script + "\n(check-sat)\n(get-info :reason-unknown)\n";
    if (!names.empty()) {
        input += "(get-value (";
        for (auto &name : names) {
            if (!is_symbol(name)) return not_known("'" + name + "' is not a simple name");
            input += name + " ";
        }
        input += "))\n";
    }
    input += "(echo \"" + string(kEnd) + "\")\n";
    // The seeds are the defaults, but that may change.
    return understand(run(solver.path,
                          {"-smt2", "-in", "rlimit=" + std::to_string(limits.work), "-memory:" + std::to_string(limits.megabytes),
                           "smt.random_seed=0", "sat.random_seed=0", "nlsat.seed=0", "parallel.enable=false"},
                          input, limits.seconds),
                      names);
}

bool to_integer(const string &value, long long &number) {
    bool negative = value.rfind("(- ", 0) == 0 && value.back() == ')';
    string digits = negative ? "-" + value.substr(3, value.size() - 4) : value;
    for (size_t i = negative; i < digits.size(); ++i) if (!isdigit((unsigned char)digits[i])) return false;
    if (digits.size() == (size_t)negative) return false;
    errno = 0;
    number = strtoll(digits.c_str(), nullptr, 10);
    return errno == 0;
}

} // namespace z3
