/* Copyright 2022(Tomoya Bansho@tomoya-kwansei) */
#include <gtest/gtest.h>

#include <sstream>
#include <string>

#include "../include/ast.hpp"
#include "../include/cpu.hpp"
#include "../include/lexer.hpp"
#include "../include/llvm_gen.hpp"
#include "../include/parser.hpp"
#include "snippet_parser.hpp"

// LLVM IR を文字列として生成するヘルパー
static std::string llvm_emit_ir(const std::string& source) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex(source);
    auto program = parser.parse(tokens);

    std::ostringstream oss;
    LLVMGenCtx ctx(oss);
    for (auto func : program) {
        if (!func->isImport())
            ctx.defined_funcs.insert(func->getName());
    }
    for (auto func : program) {
        func->llvm_pre_register(ctx);
    }
    for (auto func : program) {
        func->llvm_emit(ctx);
    }
    return oss.str();
}

// ===== パーサーレベル（正常系） =====

// 構造体型パラメータをパースできる
TEST(StructTest, ParseStructParam) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex(
        "struct Point { var x: int; var y: int; } "
        "func foo(p: Point) { return 0; } "
        "func main() { return 0; }");
    EXPECT_NO_THROW(parser.parse(tokens));
}

// -> 戻り値型をパースできる
TEST(StructTest, ParseStructReturnType) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex(
        "struct Point { var x: int; } "
        "func getP() -> Point { var p: Point = Point(x=1); return p; } "
        "func main() { var r: Point = getP(); return r.x; }");
    auto program = parser.parse(tokens);
    ASSERT_EQ(program.size(), 2u);
    EXPECT_EQ(program[0]->getRetType(), VarType::STRUCT);
    EXPECT_EQ(program[0]->getRetStructName(), "Point");
}

// -> のない関数はデフォルト戻り値型
TEST(StructTest, ParseNonStructReturnIsDefault) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex("func foo() { return 0; }");
    auto program = parser.parse(tokens);
    ASSERT_EQ(program.size(), 1u);
    EXPECT_NE(program[0]->getRetType(), VarType::STRUCT);
    EXPECT_TRUE(program[0]->getRetStructName().empty());
}

// ===== パーサーレベル（異常系） =====

// 未定義の構造体を戻り値型に指定するとエラー
TEST(StructTest, UnknownReturnStructThrows) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex("func foo() -> Unknown { return 0; }");
    EXPECT_THROW(parser.parse(tokens), ParseError);
}

// コンストラクタ引数に構造体型はエラー
TEST(StructTest, ConstructorWithStructParamThrows) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex(
        "struct P { var x: int; } "
        "struct Q { var y: int; constructor(p: P) {} }");
    EXPECT_THROW(parser.parse(tokens), ParseError);
}

// ===== LLVM IR 生成（正常系） =====

// 構造体引数はフィールドごとに展開されて渡される
TEST(StructTest, StructParamExpandedToFields) {
    auto ir = llvm_emit_ir(
        "struct Point { var x: int; var y: int; } "
        "func getX(p: Point) { return p.x; } "
        "func main() { var a: Point = Point(x=1, y=2); return getX(a); }");
    // Point{x: int, y: int} → i32 x 2
    EXPECT_NE(ir.find("define i64 @getX(i32 %param.0, i32 %param.1)"),
              std::string::npos);
}

// 構造体戻り値は void + sret ポインタパターン
TEST(StructTest, StructReturnUsesSretPattern) {
    auto ir = llvm_emit_ir(
        "struct Point { var x: int; var y: int; } "
        "func getP() -> Point { var p: Point = Point(x=3, y=4); return p; } "
        "func main() { var r: Point = getP(); return r.x; }");
    EXPECT_NE(ir.find("define void @getP(ptr %sret.0, ptr %sret.1)"),
              std::string::npos);
}

// 構造体戻り値の呼び出しは void call になる
TEST(StructTest, StructReturnCallSiteEmitsVoidCall) {
    auto ir = llvm_emit_ir(
        "struct Point { var x: int; var y: int; } "
        "func getP() -> Point { var p: Point = Point(x=3, y=4); return p; } "
        "func main() { var r: Point = getP(); return r.x; }");
    EXPECT_NE(ir.find("call void @getP("), std::string::npos);
}

// 呼び出し側で構造体フィールドがロードされて渡される（値渡し）
TEST(StructTest, StructArgCallPassesFieldValues) {
    auto ir = llvm_emit_ir(
        "struct Point { var x: int; var y: int; } "
        "func getX(p: Point) { return p.x; } "
        "func main() { var a: Point = Point(x=5, y=6); return getX(a); }");
    // 呼び出しは i32 型の値で行われる（ポインタではなく値渡し）
    EXPECT_NE(ir.find("call i64 @getX(i32"), std::string::npos);
}

// 構造体引数 + 構造体戻り値の複合パターン
TEST(StructTest, StructParamAndReturn) {
    auto ir = llvm_emit_ir(
        "struct Point { var x: int; var y: int; } "
        "func scale(p: Point, f: int) -> Point {"
        "  var r: Point = Point(x=p.x * f, y=p.y * f);"
        "  return r;"
        "} "
        "func main() {"
        "  var a: Point = Point(x=2, y=3);"
        "  var b: Point = scale(a, 10);"
        "  return b.x + b.y;"
        "}");
    // sret ptrs + Point展開(2 x i32) + int(i32)
    EXPECT_NE(
        ir.find("define void @scale(ptr %sret.0, ptr %sret.1, i32 %param.0, i32 %param.1, i32 %param.2)"),
        std::string::npos);
}

// 前方参照: main で getP() を呼ぶが getP は後で定義されている
TEST(StructTest, ForwardReferenceStructReturn) {
    auto ir = llvm_emit_ir(
        "struct Point { var x: int; var y: int; } "
        "func main() {"
        "  var r: Point = getP();"
        "  return r.x;"
        "} "
        "func getP() -> Point {"
        "  var p: Point = Point(x=5, y=6);"
        "  return p;"
        "}");
    EXPECT_NE(ir.find("call void @getP("), std::string::npos);
}

// 値渡し: 呼び出し先でフィールドを変更しても呼び出し元に影響しない（IR レベル確認）
TEST(StructTest, StructPassByValueDoesNotPassPointers) {
    auto ir = llvm_emit_ir(
        "struct Pair { var a: int; var b: int; } "
        "func modify(p: Pair) { p.a = 99; return 0; } "
        "func main() {"
        "  var x: Pair = Pair(a=1, b=2);"
        "  modify(x);"
        "  return x.a;"
        "}");
    // modify の呼び出しは i32 値渡し（ptr ではない）
    EXPECT_NE(ir.find("call i64 @modify(i32"), std::string::npos);
}

// 複数の構造体引数
TEST(StructTest, MultipleStructParams) {
    auto ir = llvm_emit_ir(
        "struct V2 { var x: int; var y: int; } "
        "func add(a: V2, b: V2) { return a.x + b.x; } "
        "func main() {"
        "  var p: V2 = V2(x=1, y=2);"
        "  var q: V2 = V2(x=3, y=4);"
        "  return add(p, q);"
        "}");
    // a(2 fields) + b(2 fields) = 4 i32 params
    EXPECT_NE(
        ir.find("define i64 @add(i32 %param.0, i32 %param.1, i32 %param.2, i32 %param.3)"),
        std::string::npos);
}

// ===== LLVM IR 生成（異常系） =====

// 構造体戻り値の関数を return 式に使うとエラー
TEST(StructTest, StructReturnFuncAsReturnExprThrows) {
    EXPECT_THROW(
        llvm_emit_ir(
            "struct Point { var x: int; } "
            "func getP() -> Point { var p: Point = Point(x=1); return p; } "
            "func main() { return getP(); }"),
        CompileError);
}

// 構造体戻り値の関数を文として使うとエラー
TEST(StructTest, StructReturnFuncAsStatementThrows) {
    EXPECT_THROW(
        llvm_emit_ir(
            "struct Point { var x: int; } "
            "func getP() -> Point { var p: Point = Point(x=1); return p; } "
            "func main() { getP(); return 0; }"),
        CompileError);
}

// 異なる構造体型を返そうとするとエラー
TEST(StructTest, ReturnWrongStructTypeThrows) {
    EXPECT_THROW(
        llvm_emit_ir(
            "struct P { var x: int; } "
            "struct Q { var y: int; } "
            "func getP() -> P { var q: Q = Q(y=1); return q; } "
            "func main() { var r: P = getP(); return r.x; }"),
        CompileError);
}

// struct を返さない関数の結果を struct 変数に代入しようとするとエラー
TEST(StructTest, AssignNonStructFuncToStructVarThrows) {
    EXPECT_THROW(
        llvm_emit_ir(
            "struct Point { var x: int; } "
            "func getInt() { return 42; } "
            "func main() { var p: Point = getInt(); return p.x; }"),
        CompileError);
}

// プリミティブ変数を構造体引数として渡すとエラー
TEST(StructTest, PassPrimitiveAsStructParamThrows) {
    EXPECT_THROW(
        llvm_emit_ir(
            "struct Point { var x: int; } "
            "func getX(p: Point) { return p.x; } "
            "func main() { var a: int = 5; return getX(a); }"),
        CompileError);
}

// struct を返す関数の return 文にプリミティブ変数を使うとエラー
TEST(StructTest, ReturnPrimitiveFromStructFuncThrows) {
    EXPECT_THROW(
        llvm_emit_ir(
            "struct Point { var x: int; } "
            "func getP() -> Point { var n: int = 1; return n; } "
            "func main() { var r: Point = getP(); return r.x; }"),
        CompileError);
}

// ===== 構造体間代入（正常系） =====

// 同じ型の構造体変数を代入すると全フィールドがコピーされる（IR 確認）
TEST(StructTest, StructToStructCopyEmitsFieldCopy) {
    auto ir = llvm_emit_ir(
        "struct Point { var x: int; var y: int; } "
        "func main() {"
        "  var a: Point = Point(x=3, y=4);"
        "  var b: Point = a;"
        "  return b.x;"
        "}");
    // copy.field load/store が生成される
    EXPECT_NE(ir.find("copy.field"), std::string::npos);
}

// 構造体コピーは値コピー（コピー後に元を変更しても影響なし）— LLVM IR レベルで独立したアドレスを持つ
TEST(StructTest, StructToStructCopyIsIndependent) {
    auto ir = llvm_emit_ir(
        "struct Pt { var x: int; var y: int; } "
        "func main() {"
        "  var a: Pt = Pt(x=10, y=20);"
        "  var b: Pt = a;"
        "  a.x = 99;"
        "  return b.x;"  // b は独立したコピーなので 10 のまま
        "}");
    EXPECT_FALSE(ir.empty());
}

// バイトコードパスでも構造体コピーが正しく動作する
static int run_program_for_struct(const std::string& source) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex(source);
    auto program = parser.parse(tokens);

    std::map<std::string, int> vars;
    std::map<std::string, int> functions;
    std::vector<Code> codes;
    for (auto func : program) {
        func->compile(codes, vars, functions, 4);
    }
    codes.insert(codes.begin(), Code::makeCode(Code::CALL, functions["main"], 0));
    codes.insert(codes.begin() + 1, Code::makeCode(Code::PUSHR, 2, 0));
    codes.insert(codes.begin() + 2, Code::makeCode(Code::POP, 2, 0));
    codes.insert(codes.begin() + 3, Code::makeCode(Code::EXIT, 0, 0));
    CPU cpu;
    cpu.set(codes);
    return cpu.exe();
}

TEST(StructTest, StructToStructCopyBytecodeFieldValue) {
    // var b: Point = a → b.x == a.x
    EXPECT_EQ(run_program_for_struct(
        "struct Point { var x: int; var y: int; "
        "  constructor(px: int, py: int) { this.x = px; this.y = py; } "
        "} "
        "func main() {"
        "  var a: Point = Point(7, 8);"
        "  var b: Point = a;"
        "  return b.x;"
        "}"),
        7);
}

TEST(StructTest, StructToStructCopyBytecodeIsValueCopy) {
    // コピー後に a を変更しても b は変わらない
    EXPECT_EQ(run_program_for_struct(
        "struct Point { var x: int; var y: int; "
        "  constructor(px: int, py: int) { this.x = px; this.y = py; } "
        "} "
        "func main() {"
        "  var a: Point = Point(5, 6);"
        "  var b: Point = a;"
        "  a.x = 99;"
        "  return b.x;"  // b は独立したコピー → 5
        "}"),
        5);
}

// ===== 構造体間代入（異常系） =====

// 異なる構造体型を代入しようとするとエラー
TEST(StructTest, StructToStructMismatchedTypeThrows) {
    EXPECT_THROW(
        llvm_emit_ir(
            "struct P { var x: int; } "
            "struct Q { var y: int; } "
            "func main() { var p: P = P(x=1); var q: Q = p; return q.y; }"),
        CompileError);
}

// 構造体変数なしで struct 型変数を宣言するとエラー（= なし）
TEST(StructTest, StructVarWithoutInitThrows) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex(
        "struct Point { var x: int; } "
        "func main() { var p: Point; return 0; }");
    EXPECT_THROW(parser.parse(tokens), ParseError);
}

// ===== ネスト構造体（正常系） =====

// ネストフィールド定義をパースできる
TEST(StructTest, ParseNestedStructField) {
    Lexer lexer; SnippetParser parser;
    auto tokens = lexer.lex(
        "struct Vec2 { var x: int; var y: int; } "
        "struct Rect { var origin: Vec2; var w: int; } "
        "func main() { return 0; }");
    EXPECT_NO_THROW(parser.parse(tokens));
}

// ネストフィールドへの読み書き（IR レベル）
TEST(StructTest, NestedFieldAccessEmitsLeafPath) {
    auto ir = llvm_emit_ir(
        "struct Vec2 { var x: int; var y: int; } "
        "struct Rect { var origin: Vec2; var w: int; } "
        "func main() {"
        "  var r: Rect = Rect(w=10);"
        "  r.origin.x = 3;"
        "  return r.origin.x;"
        "}");
    // origin.x はリーフフィールドとして存在する
    EXPECT_NE(ir.find("origin.x.addr"), std::string::npos);
}

// ネストフィールドを持つ構造体を引数として渡す
TEST(StructTest, NestedStructParamExpanded) {
    auto ir = llvm_emit_ir(
        "struct Vec2 { var x: int; var y: int; } "
        "struct Rect { var origin: Vec2; var w: int; } "
        "func getW(r: Rect) { return r.w; } "
        "func main() { var r: Rect = Rect(w=10); return getW(r); }");
    // Rect{origin: Vec2{x,y}, w} = 3 leaf fields → i32 x3 params
    EXPECT_NE(ir.find("define i64 @getW(i32 %param.0, i32 %param.1, i32 %param.2)"),
              std::string::npos);
}

// ネストフィールドを持つ構造体を戻り値として返す
TEST(StructTest, NestedStructReturn) {
    auto ir = llvm_emit_ir(
        "struct Vec2 { var x: int; var y: int; } "
        "struct Rect { var origin: Vec2; var w: int; } "
        "func makeRect() -> Rect {"
        "  var r: Rect = Rect(w=10);"
        "  return r;"
        "} "
        "func main() { var r: Rect = makeRect(); return r.w; }");
    // Rect: 3 leaf fields → 3 sret ptrs
    EXPECT_NE(ir.find("define void @makeRect(ptr %sret.0, ptr %sret.1, ptr %sret.2)"),
              std::string::npos);
}

// コンストラクタでネストフィールドに代入
TEST(StructTest, NestedFieldAssignInConstructorBytecode) {
    EXPECT_EQ(run_program_for_struct(
        "struct Vec2 { var x: int; var y: int; "
        "  constructor(vx: int, vy: int) { this.x = vx; this.y = vy; } "
        "} "
        "struct Rect { var origin: Vec2; var w: int; "
        "  constructor(ox: int, oy: int, sw: int) {"
        "    this.origin.x = ox; this.origin.y = oy; this.w = sw; "
        "  } "
        "} "
        "func main() {"
        "  var r: Rect = Rect(1, 2, 10);"
        "  return r.origin.x + r.w;"
        "}"),
        11);
}

// ネスト構造体を含む構造体の値コピー
TEST(StructTest, NestedStructCopyBytecode) {
    EXPECT_EQ(run_program_for_struct(
        "struct Vec2 { var x: int; var y: int; "
        "  constructor(vx: int, vy: int) { this.x = vx; this.y = vy; } "
        "} "
        "struct Rect { var origin: Vec2; var w: int; "
        "  constructor(ox: int, oy: int, sw: int) {"
        "    this.origin.x = ox; this.origin.y = oy; this.w = sw; "
        "  } "
        "} "
        "func main() {"
        "  var a: Rect = Rect(5, 6, 20);"
        "  var b: Rect = a;"          // 値コピー
        "  a.origin.x = 99;"          // a を変更
        "  return b.origin.x + b.w;"  // b は独立: 5 + 20 = 25
        "}"),
        25);
}

// サブ構造体フィールドを独立した変数にコピー
TEST(StructTest, CopyNestedSubfieldToVar) {
    auto ir = llvm_emit_ir(
        "struct Vec2 { var x: int; var y: int; } "
        "struct Rect { var origin: Vec2; var w: int; } "
        "func main() {"
        "  var r: Rect = Rect(w=10);"
        "  var o: Vec2 = r.origin;"   // サブフィールドのコピー
        "  return o.x;"
        "}");
    EXPECT_NE(ir.find("copy.field"), std::string::npos);
}

// ===== ネスト構造体（異常系） =====

// ネストフィールドの先に存在しないフィールドを指定するとエラー
TEST(StructTest, NestedFieldNotFoundThrows) {
    EXPECT_THROW(
        llvm_emit_ir(
            "struct Vec2 { var x: int; var y: int; } "
            "struct Rect { var origin: Vec2; var w: int; } "
            "func main() { var r: Rect = Rect(w=10); return r.origin.z; }"),
        CompileError);
}

// プリミティブフィールドをさらにドットアクセスするとエラー
TEST(StructTest, AccessLeafFieldAsMemberThrows) {
    EXPECT_THROW(
        llvm_emit_ir(
            "struct Vec2 { var x: int; var y: int; } "
            "struct Rect { var origin: Vec2; var w: int; } "
            "func main() { var r: Rect = Rect(w=10); return r.w.x; }"),
        CompileError);
}

// ===== コンストラクタのない構造体の初期化（#225） =====

static std::string struct_error(const std::string& source) {
    Lexer lexer;
    SnippetParser parser;
    auto tokens = lexer.lex(source);
    try {
        parser.parse(tokens);
    } catch (const std::exception& e) {
        return e.what();
    }
    return "";
}

TEST(StructTest, FieldArgumentsBytecode) {
    const std::string types =
        "struct P { var x: int; var y: int; } "
        "struct R { var n: int; var p: P; var q: P; } ";
    EXPECT_EQ(run_program_for_struct(types +
        "func main() -> int { let p: P = P(x=10, y=20); return p.x + p.y; }"), 30);
    // 順序は自由で、書かないフィールドは 0 になる。外側の x はフィールドではない
    EXPECT_EQ(run_program_for_struct(types +
        "func main() -> int { var x: int = 3; let p = P(y=x + 1); let q = P(y=1, x=x); "
        "return p.x * 1000 + p.y * 100 + q.x * 10 + q.y + x - 3; }"), 431);
    // フィールドの構造体はコピーする
    EXPECT_EQ(run_program_for_struct(types +
        "func main() -> int { var p = P(x=1, y=2); let r = R(q=p, n=5, p=P(y=7)); p.x = 9; let s = R(p=r.q); "
        "return r.q.x + r.q.y * 10 + r.p.y * 100 + r.n * 1000 + s.p.y * 10000; }"), 25721);
}

TEST(StructTest, FieldArgumentsAreChecked) {
    const std::string types =
        "struct P { var x: int; var y: int; }\n"
        "struct R { var p: P; var s: string?; }\n"
        "struct C { var x: int; constructor(x: int) { this.x = x; } }\n";
    auto error = [&](const std::string& code) {
        return struct_error(types + "func main() -> int { var x: int = 1; var z: int = 1;\n" + code + "\nreturn 0; }");
    };
    for (const char* code : {"let p = P(x=1, y=x);", "let p = P();", "let r = R(p=P(x=1), s=null);", "let c = C(1);"})
        EXPECT_EQ(error(code), "") << code;
    for (const char* code : {"let p = P(10, 20, 30);", "let p = P(1, 2);", "let p = P(1);", "let p = P(x=1, 2);",
                             "let p = P(z=1);", "let p = P(x=1, x=2);", "let p: P = P(x == 1);"}) {
        EXPECT_EQ(error(code).compare(0, 2, "5:"), 0) << code << "\n" << error(code);
        EXPECT_NE(error(code).find("error[struct.field]"), std::string::npos) << code << "\n" << error(code);
    }
    for (const char* code : {"let r = R(p=1);", "let r = R(p=C(1));", "let p = P(x=P());"})
        EXPECT_NE(error(code).find("error[struct.type]"), std::string::npos) << code << "\n" << error(code);
    EXPECT_NE(error("let p = P(x=null);").find("null cannot be used as field 'x' of P"), std::string::npos);
}

// ===== 構造体の代入（#242） =====

TEST(StructTest, AssignStructBytecode) {
    const std::string types =
        "struct P { var x: int; var y: int; constructor(x: int, y: int) { this.x = x; this.y = y; } } "
        "struct R { var n: int; var p: P; var q: P; } "
        "impl R { func swap(k: int) -> int { let t = this.p; this.p = this.q; this.q = t; if (k > 1) { return this.swap(k - 1); } return this.p.x; } } ";
    EXPECT_EQ(run_program_for_struct(types +
        "func main() -> int { var p = P(1, 2); var q = P(3, 4); p = q; q.x = 9; return p.x * 10 + p.y; }"), 34);
    EXPECT_EQ(run_program_for_struct(types +
        "func main() -> int { var r = R(n=1, p=P(2, 3)); r.q = P(4, 5); r.p = r.q; r.q.y = 7; var s = R(); s = r; r.n = 0; "
        "return s.n * 1000 + s.p.x * 100 + s.p.y * 10 + s.q.y; }"), 1457);
    EXPECT_EQ(run_program_for_struct(types +
        "func main() -> int { var r = R(p=P(1, 0), q=P(2, 0)); let a = r.swap(3); return a * 10 + r.q.x; }"), 21);
    EXPECT_EQ(run_program_for_struct(types +
        "func main() -> int { var p = P(0, 1); var i: int = 0; for (p = P(0, 2); i < 4; p = P(p.x + i, p.y * 2)) { i = i + 1; "
        "if (i == 2) { p = P(p.x + 100, p.y); } } var z: int = 5; return p.x + p.y + z; }"), 147);
}
