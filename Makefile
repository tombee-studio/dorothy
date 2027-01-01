GTEST_CFLAGS = $(shell pkg-config --cflags gtest)
GTEST_LIBS   = $(shell pkg-config --libs gtest_main) -lpthread

.PHONY: default setup lib cli test test-z3 vscode clean

default: lib
	sh install.sh
	git config core.hooksPath .githooks

cli:
		make lib
		g++ --std=c++17 -o dist/dorothy cli/main.cpp Lib/libdorothy.a
		sudo cp dist/dorothy /usr/local/bin/

vscode:
		mkdir -p ~/.vscode/extensions
		ln -sfn "$$(pwd)/editors/vscode" ~/.vscode/extensions/dorothy-vscode
		@echo "Dorothy VS Code extension installed to ~/.vscode/extensions/dorothy-vscode"
		@echo "Please reload or restart Visual Studio Code (Cmd+Shift+P -> Developer: Reload Window) to activate."


test: | obj dist
		g++ -c --std=c++17 $(CXXFLAGS) src/code.cpp -o obj/code.o
		g++ -c --std=c++17 $(CXXFLAGS) src/cpu.cpp -o obj/cpu.o
		g++ -c --std=c++17 $(CXXFLAGS) src/lexer.cpp -o obj/lexer.o
		g++ -c --std=c++17 $(CXXFLAGS) src/ast.cpp -o obj/ast.o
		g++ -c --std=c++17 $(CXXFLAGS) src/parser.cpp -o obj/parser.o
		g++ -c --std=c++17 $(CXXFLAGS) src/llvm_gen.cpp -o obj/llvm_gen.o
		g++ -c --std=c++17 $(CXXFLAGS) src/typechecker.cpp -o obj/typechecker.o
		g++ -c --std=c++17 $(CXXFLAGS) src/names.cpp -o obj/names.o
		g++ -c --std=c++17 $(CXXFLAGS) src/syntax_dump.cpp -o obj/syntax_dump.o
		g++ -c --std=c++17 $(CXXFLAGS) src/null_safety.cpp -o obj/null_safety.o
		g++ -c --std=c++17 $(CXXFLAGS) src/spec.cpp -o obj/spec.o
		g++ -c --std=c++17 $(CXXFLAGS) src/diagnostic.cpp -o obj/diagnostic.o
		g++ -c --std=c++17 $(CXXFLAGS) src/settings.cpp -o obj/settings.o
		g++ -c --std=c++17 $(CXXFLAGS) src/contract.cpp -o obj/contract.o
		g++ -c --std=c++17 $(CXXFLAGS) src/verify.cpp -o obj/verify.o
		g++ -c --std=c++17 $(CXXFLAGS) src/check.cpp -o obj/check.o
		g++ -c --std=c++17 $(CXXFLAGS) src/graph.cpp -o obj/graph.o
		g++ -c --std=c++17 $(CXXFLAGS) src/flow.cpp -o obj/flow.o
		g++ -c --std=c++17 $(CXXFLAGS) src/relation.cpp -o obj/relation.o
		g++ -c --std=c++17 $(CXXFLAGS) src/cases.cpp -o obj/cases.o
		g++ -c --std=c++17 $(CXXFLAGS) src/linear.cpp -o obj/linear.o
		g++ -c --std=c++17 $(CXXFLAGS) src/condition.cpp -o obj/condition.o
		g++ -c --std=c++17 $(CXXFLAGS) src/linear_prover.cpp -o obj/linear_prover.o
		g++ -c --std=c++17 $(CXXFLAGS) src/condition_text.cpp -o obj/condition_text.o
		g++ -c --std=c++17 $(CXXFLAGS) src/quantifiers.cpp -o obj/quantifiers.o
		g++ -c --std=c++17 $(CXXFLAGS) src/real_prover.cpp -o obj/real_prover.o
		g++ -c --std=c++17 $(CXXFLAGS) src/lint.cpp -o obj/lint.o
		g++ -c --std=c++17 $(CXXFLAGS) src/z3.cpp -o obj/z3.o
		g++ -c --std=c++17 $(CXXFLAGS) src/z3_prover.cpp -o obj/z3_prover.o
		g++ --std=c++17 $(CXXFLAGS) $(GTEST_CFLAGS) \
			tests/gtest_code.cpp \
			tests/gtest_lexer.cpp \
			tests/gtest_pointer.cpp \
			tests/gtest_parser.cpp \
			tests/gtest_integration.cpp \
			tests/gtest_struct.cpp \
			tests/gtest_recursive_methods.cpp \
			tests/gtest_class.cpp tests/gtest_impl_trait.cpp tests/gtest_spec.cpp \
			tests/gtest_contract.cpp tests/gtest_condition.cpp tests/gtest_graph.cpp tests/gtest_settings.cpp tests/gtest_lint.cpp tests/gtest_flow.cpp tests/gtest_relation.cpp tests/gtest_cases.cpp \
			tests/gtest_glinda.cpp \
			tests/gtest_munchkin.cpp \
			tests/gtest_munchkin_coroutine.cpp \
			tests/gtest_munchkin_library.cpp \
			tests/gtest_glinda_library.cpp \
			tests/gtest_selfhost.cpp \
			tests/gtest_typechecker.cpp \
			tests/gtest_null_safety.cpp \
			tests/gtest_names.cpp \
			tests/gtest_string.cpp \
			tests/gtest_constants.cpp \
			tests/gtest_array.cpp \
			tests/gtest_codegen_regressions.cpp \
			tests/gtest_arc.cpp \
			tests/gtest_array_ownership.cpp \
			tests/gtest_z3.cpp tests/gtest_z3_prover.cpp \
			obj/*.o $(GTEST_LIBS) -o dist/test_runner
		./dist/test_runner
		g++ --std=c++17 -o dist/dorothy cli/main.cpp obj/*.o
		sh tests/cli_test.sh dist/dorothy
		sh tests/compare_test.sh dist/dorothy
		sh tests/selfhost_test.sh dist/dorothy

# Only the part that runs Z3. Unlike the other tests, these also run on Windows.
test-z3: | dist
		g++ --std=c++17 $(CXXFLAGS) $(GTEST_CFLAGS) src/z3.cpp tests/gtest_z3.cpp $(GTEST_LIBS) -o dist/z3_test_runner
		./dist/z3_test_runner

lib: | obj Lib
		g++ -c --std=c++17 src/code.cpp -o obj/code.o
		g++ -c --std=c++17 src/cpu.cpp -o obj/cpu.o
		g++ -c --std=c++17 src/lexer.cpp -o obj/lexer.o
		g++ -c --std=c++17 src/ast.cpp -o obj/ast.o
		g++ -c --std=c++17 src/parser.cpp -o obj/parser.o
		g++ -c --std=c++17 src/llvm_gen.cpp -o obj/llvm_gen.o
		g++ -c --std=c++17 src/typechecker.cpp -o obj/typechecker.o
		g++ -c --std=c++17 src/names.cpp -o obj/names.o
		g++ -c --std=c++17 src/syntax_dump.cpp -o obj/syntax_dump.o
		g++ -c --std=c++17 src/null_safety.cpp -o obj/null_safety.o
		g++ -c --std=c++17 src/spec.cpp -o obj/spec.o
		g++ -c --std=c++17 src/diagnostic.cpp -o obj/diagnostic.o
		g++ -c --std=c++17 src/settings.cpp -o obj/settings.o
		g++ -c --std=c++17 src/contract.cpp -o obj/contract.o
		g++ -c --std=c++17 src/verify.cpp -o obj/verify.o
		g++ -c --std=c++17 src/check.cpp -o obj/check.o
		g++ -c --std=c++17 src/graph.cpp -o obj/graph.o
		g++ -c --std=c++17 src/flow.cpp -o obj/flow.o
		g++ -c --std=c++17 src/relation.cpp -o obj/relation.o
		g++ -c --std=c++17 src/cases.cpp -o obj/cases.o
		g++ -c --std=c++17 src/linear.cpp -o obj/linear.o
		g++ -c --std=c++17 src/condition.cpp -o obj/condition.o
		g++ -c --std=c++17 src/linear_prover.cpp -o obj/linear_prover.o
		g++ -c --std=c++17 src/condition_text.cpp -o obj/condition_text.o
		g++ -c --std=c++17 src/quantifiers.cpp -o obj/quantifiers.o
		g++ -c --std=c++17 src/real_prover.cpp -o obj/real_prover.o
		g++ -c --std=c++17 src/lint.cpp -o obj/lint.o
		g++ -c --std=c++17 src/z3.cpp -o obj/z3.o
		g++ -c --std=c++17 src/z3_prover.cpp -o obj/z3_prover.o
		ar -rcs Lib/libdorothy.a obj/*.o
obj dist Lib:
		mkdir -p $@

clean:
		rm -rf Lib obj dist
		mkdir Lib
		mkdir obj
		mkdir dist
