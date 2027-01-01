/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
#include "../include/check.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>

#include "../include/contract.hpp"
#include "../include/diagnostic.hpp"
#include "../include/llvm_gen.hpp"
#include "../include/parser.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

struct RunResult {
    bool timed_out = false;
    int status = -1; // the exit code, or -1 when it did not end normally
};

#ifdef _WIN32
RunResult run_process(const string &exe, const string &argument, const string &out, const string &err, double timeout) {
    SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
    auto open = [&](const string &path, bool write) {
        return CreateFileA(path.c_str(), write ? GENERIC_WRITE : GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit,
                           write ? CREATE_ALWAYS : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    };
    STARTUPINFOA startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = open("NUL", false);
    startup.hStdOutput = open(out, true);
    startup.hStdError = open(err, true);
    PROCESS_INFORMATION process{};
    string command = "\"" + exe + "\" " + argument;
    bool started = CreateProcessA(nullptr, &command[0], nullptr, nullptr, TRUE, 0, nullptr, nullptr, &startup, &process);
    for (auto handle : {startup.hStdInput, startup.hStdOutput, startup.hStdError}) CloseHandle(handle);
    RunResult result;
    if (!started) return result;
    if (WaitForSingleObject(process.hProcess, (DWORD)(timeout * 1000)) == WAIT_TIMEOUT) {
        result.timed_out = true;
        TerminateProcess(process.hProcess, 1);
        WaitForSingleObject(process.hProcess, INFINITE);
    } else {
        DWORD code = 0;
        GetExitCodeProcess(process.hProcess, &code);
        result.status = code < 256 ? (int)code : -1; // larger ones are exceptions
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return result;
}
#else
RunResult run_process(const string &exe, const string &argument, const string &out, const string &err, double timeout) {
    RunResult result;
    pid_t child = fork();
    if (child < 0) return result;
    if (child == 0) {
        int in = open("/dev/null", O_RDONLY);
        int to = open(out.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        int errors = open(err.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        dup2(in, 0);
        dup2(to, 1);
        dup2(errors, 2);
        execl(exe.c_str(), exe.c_str(), argument.c_str(), (char *)nullptr);
        _exit(127);
    }
    auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<double>(timeout);
    int status = 0;
    while (waitpid(child, &status, WNOHANG) == 0) {
        if (std::chrono::steady_clock::now() > deadline) {
            result.timed_out = true;
            kill(child, SIGKILL);
            waitpid(child, &status, 0);
            return result;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    if (WIFEXITED(status)) result.status = WEXITSTATUS(status);
    return result;
}
#endif

string read_file(const fs::path &path) {
    std::ifstream file(path, std::ios::binary);
    return string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

vector<string> split(const string &text, char separator) {
    vector<string> parts{""};
    for (char c : text) {
        if (c == separator) parts.push_back("");
        else parts.back() += c;
    }
    return parts;
}

// Take the record out of what the program wrote. See contract_report.
bool take_record(string &output, vector<string> &fields) {
    size_t begin = output.find(kRecordMark);
    if (begin == string::npos) return false;
    size_t end = output.find(kRecordMark, begin + 1);
    if (end == string::npos) return false;
    fields = split(output.substr(begin + 1, end - begin - 1), kFieldMark);
    output.erase(begin, end + 1 - begin);
    for (char c : {'\r', '\n'}) if (begin < output.size() && output[begin] == c) output.erase(begin, 1);
    return true;
}

// The program without `main`, and a `main` that runs the example whose number
// is the length of the first argument.
void emit_examples(std::ostream &file, const vector<Function *> &program, const vector<Function *> &examples) {
    vector<Function *> functions;
    for (auto function : program)
        if (function->getName() != "main" && function->getName() != "main$body") functions.push_back(function);
    functions.insert(functions.end(), examples.begin(), examples.end());
    LLVMGenCtx ctx(file);
    for (auto function : functions) if (!function->isImport()) ctx.defined_funcs.insert(function->getName());
    for (auto function : functions) function->llvm_pre_register(ctx);
    for (auto function : functions) function->llvm_emit(ctx);
    file << "\n@.example.done = private unnamed_addr constant [8 x i8] c\"\\1Edone\\1E\\0A\\00\"\n"
         << "define i32 @main(i32 %argc, ptr %argv) {\nentry:\n"
         << "  %slot = getelementptr ptr, ptr %argv, i64 1\n  %arg = load ptr, ptr %slot\n"
         << "  %number = call i64 @strlen(ptr %arg)\n  switch i64 %number, label %done [\n";
    for (size_t i = 0; i < examples.size(); ++i) file << "    i64 " << i + 1 << ", label %run" << i << "\n";
    file << "  ]\n";
    for (size_t i = 0; i < examples.size(); ++i)
        file << "run" << i << ":\n  call i64 @" << examples[i]->getName() << "()\n  br label %done\n";
    file << "done:\n  call void @_dorothy_diag_str(ptr @.example.done)\n  ret i32 0\n}\n";
}

} // namespace

int run_check(const string &file, const CheckOptions &options, std::ostream &out, std::ostream &err) {
    int errors = 0, passed = 0;
    auto report = [&](const Diagnostic &d) {
        if (d.severity != "warning") errors++;
        if (options.json) {
            out << d.json() << "\n";
            return;
        }
        out << d.text() << "\n";
        if (!d.blame.empty() && !d.related.empty())
            out << (d.blame == "caller" ? "  required at: " : "  implemented at: ") << d.related[0] << "\n";
        if (!d.example.empty()) for (auto &value : d.values) out << "  " << value.first << " = " << value.second << "\n";
    };

    Parser parser;
    parser.setStrictContracts(options.strict);
    vector<Function *> program;
    bool parsed = false;
    vector<Diagnostic> found;
    try {
        program = parser.parse_file(file);
        parsed = true;
    } catch (const SpecError &e) {
        found = e.diagnostics;
    } catch (const std::exception &e) {
        found = Diagnostic::parse(e.what());
    }
    for (auto &d : parser.getWarningDiagnostics()) report(d);
    for (auto &d : found) report(d);

    auto examples = parsed ? parser.getExamples() : vector<Function *>();
    auto finish = [&]() {
        auto &contracts = parser.getContractSummary();
        if (options.json && contracts.verified) out << parser.getZ3Usage().json() << "\n" << contracts.json() << "\n";
        if (!options.json && options.stats)
            for (auto &unit : contracts.units) out << unit.first << ": " << unit.second.text() << "\n";
        out.flush();
        if (!options.json)
            err << "contracts: " << (contracts.verified ? contracts.total.text() : "not verified because of the errors above") << "\n";
        if (!options.json && contracts.verified) err << parser.getZ3Usage().text() << "\n";
        if (!options.json || errors)
            err << errors << (errors == 1 ? " error, " : " errors, ") << passed << " of " << examples.size()
                << (examples.size() == 1 ? " example" : " examples") << " passed" << std::endl;
        return errors ? 1 : 0;
    };
    if (!parsed || examples.empty()) return finish();

    static int runs = 0;
    auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    fs::path folder = fs::temp_directory_path() / ("dorothy_check_" + std::to_string(stamp) + "_" + std::to_string(runs++));
    fs::create_directories(folder);
    struct Cleanup {
        fs::path folder;
        ~Cleanup() { std::error_code ignored; fs::remove_all(folder, ignored); }
    } cleanup{folder};
    string ir = (folder / "examples.ll").generic_string();
#ifdef _WIN32
    string exe = (folder / "examples.exe").generic_string();
#else
    string exe = (folder / "examples").generic_string();
#endif
    Diagnostic failure;
    failure.code = "compile";
    failure.severity = "error";
    failure.location = "";
    try {
        g_contracts.active = g_contracts.records = true;
        std::ofstream stream(ir, std::ios::binary);
        emit_examples(stream, program, examples);
        g_contracts.records = false;
    } catch (const std::exception &e) {
        g_contracts.records = false;
        for (auto &d : Diagnostic::parse(e.what())) report(d);
        return finish();
    }
    if (!options.build(ir, exe)) {
        failure.message = "the examples could not be built";
        report(failure);
        return finish();
    }
    for (size_t i = 0; i < examples.size(); ++i) {
        string stdout_file = (folder / "out.txt").string(), stderr_file = (folder / "err.txt").string();
        auto result = run_process(exe, string(i + 1, 'x'), stdout_file, stderr_file, options.timeout);
        string errors_text = read_file(stderr_file);
        vector<string> fields;
        bool recorded = take_record(errors_text, fields);
        if (recorded && fields[0] == "done" && result.status == 0) {
            passed++;
            continue;
        }
        Diagnostic d;
        d.severity = "error";
        d.example = examples[i]->label;
        d.location = examples[i]->location;
        d.target = examples[i]->label;
        string title = "example \"" + examples[i]->label + "\"";
        if (recorded && fields.size() >= 6) {
            bool expect = fields[0] == "example.failed";
            d.code = fields[0];
            d.target = fields[1];
            d.clause = fields[2];
            d.location = fields[3];
            d.blame = fields[4];
            if (!fields[5].empty()) d.related.push_back(fields[5]);
            for (size_t f = 6; f + 1 < fields.size(); f += 2) d.values.push_back({fields[f], fields[f + 1]});
            d.message = expect ? title + ": '" + d.clause + "' does not hold"
                               : "'" + d.clause + "' of " + d.target + " does not hold in " + title;
            if (d.blame == "caller" && !d.related.empty()) std::swap(d.location, d.related[0]);
        } else if (result.timed_out) {
            d.code = "example.timeout";
            std::ostringstream message;
            message << title << " did not end within " << options.timeout << " seconds";
            d.message = message.str();
        } else {
            d.code = "example.crashed";
            d.message = title + (result.status < 0 ? " crashed" : " ended before its last statement, with exit code " +
                                                                      std::to_string(result.status));
        }
        report(d);
        if (!options.json) {
            for (auto &text : {read_file(stdout_file), errors_text}) {
                if (text.empty()) continue;
                out << "  output:\n";
                std::istringstream lines(text);
                for (string line; std::getline(lines, line);) out << "    " << line << "\n";
            }
        }
    }
    return finish();
}
