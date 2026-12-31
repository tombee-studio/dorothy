/* Copyright 2026(Tomoya Bansho@tomoya-kwansei) */
// Compiles a Dorothy program with the LLVM backend, runs it and returns its
// exit code. Import paths are relative to the repository root.
#ifndef DOROTHY_TESTS_RUNNER_HPP_
#define DOROTHY_TESTS_RUNNER_HPP_

#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

#include "../include/ast.hpp"
#include "../include/lexer.hpp"
#include "../include/llvm_gen.hpp"
#include "../include/parser.hpp"
#include "snippet_parser.hpp"

// Output of a command without the trailing newline, or "" if it failed.
inline std::string command_output(const std::string &cmd) {
  FILE *fp = popen((cmd + " 2>/dev/null").c_str(), "r");
  if (!fp)
    return "";
  std::string out;
  char buf[512];
  while (fgets(buf, sizeof(buf), fp))
    out += buf;
  if (pclose(fp) != 0)
    return "";
  while (!out.empty() && (out.back() == '\n' || out.back() == '\r'))
    out.pop_back();
  return out;
}

inline std::string sdl_link_flags(bool with_ttf) {
  std::string flags = command_output("sdl2-config --libs");
  if (flags.empty())
    flags = "-lSDL2";
  if (with_ttf) {
    std::string ttf = command_output("pkg-config --libs SDL2_ttf");
    flags += " " + (ttf.empty() ? std::string("-lSDL2_ttf") : ttf);
  }
  return flags;
}

inline int run_program(const std::vector<Function *> &program, bool with_ttf = false,
                       const std::string &clang_flags = "") {
  char tmp_ll[] = "/tmp/dorothy_test_run_XXXXXX.ll";
  char tmp_bin[] = "/tmp/dorothy_test_run_bin_XXXXXX";
  int fd_ll = mkstemps(tmp_ll, 3);
  int fd_bin = mkstemp(tmp_bin);
  if (fd_ll >= 0)
    close(fd_ll);
  if (fd_bin >= 0)
    close(fd_bin);

  {
    std::ofstream ofs(tmp_ll);
    LLVMGenCtx ctx(ofs);
    for (auto func : program) {
      if (!func->isImport())
        ctx.defined_funcs.insert(func->getName());
    }
    for (auto func : program)
      func->llvm_pre_register(ctx);
    for (auto func : program)
      func->llvm_emit(ctx);
  }

  std::string err_file = std::string(tmp_bin) + ".err";
  std::string cmd = "clang -Wno-override-module " + clang_flags + " -o " +
                    tmp_bin + " " + tmp_ll + " " + sdl_link_flags(with_ttf) +
                    " >" + err_file + " 2>&1";
  int compile_res = system(cmd.c_str());
  std::ifstream efs(err_file);
  std::string err((std::istreambuf_iterator<char>(efs)),
                  std::istreambuf_iterator<char>());
  remove(err_file.c_str());
  remove(tmp_ll);
  if (compile_res != 0) {
    remove(tmp_bin);
    throw std::runtime_error("clang compilation failed:\n" + err);
  }

  int status = system(tmp_bin);
  remove(tmp_bin);
  return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

inline int run_dorothy(const std::string &source, bool with_ttf = false,
                       const std::string &clang_flags = "") {
  Lexer lexer;
  SnippetParser parser;
  auto tokens = lexer.lex(source);
  return run_program(parser.parse(tokens), with_ttf, clang_flags);
}

#endif  // DOROTHY_TESTS_RUNNER_HPP_
