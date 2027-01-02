# セルフホストの調査と方針

- 対象: Dorothy のコンパイラを Dorothy で書き直す計画（#293）
- 状態: 字句解析（#309）、構文解析（#310、#311）、名前と型の検査（#312）、null 安全性の検査（#313）、設計との照合（#319）、LLVM IR の生成（#315、#316、#317）、契約の実行時の検査と条件の表の検査（#320）、検証器のうち状態・式・呼び出し（#323）、`forall`・`exists`、ループ（#324）、`spec flow`、`spec relation`、図（#321）、`lint`、`check`、ビルドと実行（#326）を移した。残りは、検証器のうち再帰のある関数と帰納法（#324）である。自分自身をコンパイルでき、次の世代も同じ IR を出力する（#318、6.7）。コンパイラ本体の入口は `selfhost/main.dorothy`（Windows では `selfhost/main_windows.dorothy`）で、工程を移すたびに `selfhost/compiler.dorothy` を広げる
- 調べた版: v0.0.10（`develop-llvm` の fef6faa）

## 1. 結論

- **今の言語のまま書き始められる。** 調べた機能は、どれも Dorothy で書いた部品か別の書き方で補えた。書き始める前に必要な言語の変更はない。
- **実行速度は妨げにならない。** `clang -O2` でビルドした小さな測定では、ほとんどの処理が C++ の 2 倍以内だった（4 章）。
- **一番の問題は、ビルドのたびに行う静的な検証の時間である。** Munchkin（5,193 行）のビルド約 21 秒のうち、約 20 秒が検証だった。開発中のビルドでは `--no-verify` で省く（#329）。
- 一番難しい段階は検証器（#323、#324）である。例外と、値としてコピーする表に強く依存している。
- 確かめたのは Linux（x86_64）だけである。Windows と macOS は、各段階の issue で確かめる。

## 2. C++ 版が使っている機能

`src/`・`include/`・`cli/` は合計 27,139 行である。数は、コメントだけの行を除いて `grep` で数えた、おおよその値である。構文木（`ast.hpp`）は「構文」に、VM の命令の生成（`ast.cpp`）は「VM」に含む。「`spec` ほか」は、契約、条件の表、`spec flow`、`spec relation`、設定、診断、`check`、`lint`、`graph` である。

| 機能 | 字句 | 構文 | 名前・型・null | IR 生成 | VM | `spec` ほか | 検証器 | CLI |
|---|--:|--:|--:|--:|--:|--:|--:|--:|
| 行数 | 386 | 3,626 | 1,609 | 4,923 | 2,206 | 6,525 | 7,199 | 665 |
| `map<...>` | 0 | 248 | 17 | 34 | 178 | 62 | 73 | 1 |
| `set<...>` | 0 | 13 | 13 | 8 | 1 | 102 | 124 | 1 |
| `vector<...>` | 3 | 319 | 22 | 53 | 92 | 289 | 286 | 4 |
| `substr` と検索 | 3 | 10 | 26 | 67 | 21 | 92 | 113 | 19 |
| `to_string` | 2 | 0 | 3 | 29 | 4 | 48 | 21 | 2 |
| `<<` による出力 | 0 | 0 | 0 | 2,280 | 157 | 158 | 10 | 70 |
| `dynamic_cast` | 0 | 8 | 154 | 90 | 14 | 129 | 217 | 0 |
| `throw` | 5 | 196 | 9 | 57 | 38 | 42 | 17 | 0 |
| `catch` | 2 | 2 | 1 | 5 | 4 | 9 | 33 | 4 |
| ラムダ式 | 4 | 9 | 5 | 6 | 8 | 94 | 59 | 1 |
| 範囲 `for` | 0 | 34 | 57 | 64 | 22 | 374 | 566 | 6 |
| 条件演算子 `? :` | 1 | 38 | 53 | 63 | 29 | 246 | 228 | 13 |
| `continue` | 0 | 5 | 6 | 30 | 1 | 108 | 146 | 3 |
| `break`（`switch` を含む） | 7 | 12 | 4 | 16 | 52 | 14 | 26 | 1 |
| `switch` | 1 | 4 | 3 | 5 | 5 | 7 | 1 | 2 |
| `enum` | 1 | 3 | 0 | 3 | 2 | 14 | 10 | 1 |

ほかに、次のものを使っている。

- 構文木の派生クラスが 51 個。親を指すフィールドはない。
- 表のキーはほとんどが文字列である。整数（約 120 か所。主に検証器と `spec`）、組、式をキーにするものもある。
- 128 ビットの整数（`null_safety.cpp` と検証器）、正規表現 2 つ（`diagnostic.cpp`）、`template` 10 か所、`std::function` 14 か所。
- 別のプロセスの起動（`clang`、`z3`、example の実行）、`std::filesystem`（パスの正規化と探索）、時刻。
- `new` が約 140 か所。`delete` はなく、構文木は終了まで解放しない。

## 3. 今の Dorothy で書けるか

小さなプログラムをネイティブにビルドし、実行して確かめた。

| 必要なもの | 結果 | 書き方 |
|---|---|---|
| 文字列の長さ、比較、数値との変換 | 書ける | `strlen`、`==` と `<`（バイト順で、`std::string` と同じ）、`snprintf`、`strtol`、`strtod` |
| 部分文字列、検索、1 文字の文字列 | ライブラリで補う | 5.1。`s + s[i]` は、`s[i]` が整数なのでコンパイルエラーになる（#306） |
| 長い文字列の組み立て | ライブラリで補う | `+` は毎回全体をコピーする。伸びるバイト列を `malloc` / `realloc` で作る |
| 0 のバイトを含む文字列 | `string` では扱えない | 字句解析の `"\0"` と、ファイルの読み込みだけで必要。長さを別に持つ |
| ファイルの入出力 | 書ける | `fopen`、`fread`、`fwrite` |
| 文字列をキーにする `map` / `set` | ライブラリで補う | `StringMap`（#301）。5.3 |
| 利用者が定義するジェネリックな型 | 書けない | 必要な型ごとに書く。今のところ `StringMap` だけで足りる |
| 構文木 | 書ける | `trait Node` と `any Node`。`dynamic_cast` は `as` に置き換える |
| 親への参照 | 書ける | `weak var`。型は `class` に限られ、`any Node` にはできない。C++ 版の構文木では不要 |
| `enum` と `switch` | 別の書き方 | 整数を返す関数（`func kwIf() -> int { return 8; }`）と `if` / `else if`。綴りの誤りは `undefined.function` になる。漏れは検査できない |
| 例外 | 別の書き方 | 5.2 |
| `break`、`continue` | 別の書き方 | 5.4 |
| 条件演算子、範囲 `for`、`+=` | 別の書き方 | `if`、`while`、`i = i + 1`。行数が増えるだけである |
| 値のない `return;` | 別の書き方 | `return 0;` |
| ラムダ式、`std::function` | 別の書き方 | 普通の関数にするか、`trait` を実装した `class` を渡す |
| グローバル変数 | 書けない | 1 つのオブジェクトにまとめ、引数で渡す |
| ビット演算、符号なし整数、16 進数 | 書けない | 使うのは、JSON の `\u` の変換など一部だけ。割り算と余りで書く |
| 128 ビットの整数 | ライブラリで補う | 2 つの `long` を持つ `struct`。積は、20,001 組の値で正しいことを確かめた |
| コマンドライン引数 | 書ける | `func main(argc: int, argv: pointer<string>)`。`argv` の null の検査が要る |
| 環境変数、終了コード | 書ける | `getenv`、`exit`。`exit` の後にも `return` が要る |
| 別のプロセス | 書ける | `popen`、`system`、`fork`、`pipe`、`dup2`、`waitpid` |
| `stderr`、`errno` | 直接は使えない | `write(2, ...)` を使う |
| `_` で始まる C の関数 | 呼べない | 名前を `_` で始められない。Windows の `_mkdir` などは、別の名前の関数を使う |
| OS ごとの違い | 別の書き方 | 条件付きのコンパイルがない。同じ関数名を持つファイルを OS ごとに作り、入口のファイルで選ぶ |
| `import` の循環 | 書ける | 2 つのファイルが互いを `import` し、互いの型を使える |

`spec` についても、書く量に影響する点がある。

- `main` 以外のすべての関数、`class`、`struct` に `spec` が要る。Munchkin では、`spec` は本体の約 17% の大きさ（バイト数）である。
- ほかの型のフィールドは、`spec` に書いたものだけを読める。書き込むには `writes` も要る。構文木の結果の書き込みは、メソッドを通す方が短くなる。

## 4. 測定

Docker の Ubuntu 24.04（clang 18、CPU は 2 個分まで）で、1 回ずつ測った。ほかの処理も動いていたので、おおよその値である。

### 4.1 Dorothy で書いたプログラムの速度

同じ処理を C++（`g++ -O1`）でも書いて比べた。単位はミリ秒。

| 処理 | Dorothy（`-t`、最適化なし） | Dorothy（`-O2`） | C++ |
|---|--:|--:|--:|
| `+` で 1 文字ずつ 5 万文字をつなぐ | 45 | 44 | 21 |
| バイト列に 1,000 万文字を足す | 218 | 40 | 16 |
| バイト列に短い文字列を 200 万回足す | 68 | 27 | 34 |
| 構文木のような節を 200 万個作る | 101 | 64 | 53 |
| 節を `any` の呼び出しでのべ 1,000 万個たどる | 80 | 49 | 59 |
| 配列に 1,000 万個を足す | 113 | 53 | 90 |
| 配列の 1,000 万個を読む | 42 | 4 | 5 |
| 6.6 MB の C++ のソースを単語に分け、表で数える（約 76 万語） | 467 | 175 | 137 |
| メモリの最大値（全体） | 267 MB | 266 MB | 281 MB |

- `dorothy -t` は最適化しない。コンパイラは `--emit-llvm` の出力を `clang -O2` に渡してビルドする。
- **ARC**: C++ 版は構文木を解放しないので、この比較には ARC の費用も入っている。`class` を返す関数を 5,000 万回呼ぶ測定では、`-O2` で 143 ミリ秒だった。
- **実行時の検査**: 単語の処理は、`--no-contracts` を付けると 175 から 148 ミリ秒になった。配列の範囲の検査は `--no-contracts` でも残るが、上の表のとおり小さい。
- **深い参照の解放**: 1 つずつつながる `class` を約 26 万個解放すると、スタックがあふれて異常終了する（8 MB のスタック）。解放が再帰で行われるためである。長い列は `Array` で持つ。

### 4.2 コンパイル時間

| 対象 | 行数 | `--emit-llvm` | うち検証を除く | `check` |
|---|--:|--:|--:|--:|
| Munchkin（契約あり） | 5,193 | 20.9 秒 | 1.0 秒 | 21.8 秒 |
| 生成したプログラム（契約なし） | 14,932 | 3.7 秒 | — | 3.8 秒 |
| 同上 | 37,264 | 12.8 秒 | 6.6 秒 | — |

- 検証を除いた時間は、検証を呼ばないように変えた C++ 版で測った。v0.0.10 のオプションでは省けない（`--no-contracts` でも検証は行われる）。この結果から、`--no-verify` を加えた（#329）。
- Munchkin の検証 19.7 秒のうち、15.6 秒は 0.5 秒以上かかる関数が占めた。最も長い関数は 2.2 秒だった。分岐とフィールドの多い長い関数が遅い。
- `import` したファイルも毎回検証する。883 行の `check.dorothy` の `check` は、Munchkin を読み込むので 25.7 秒かかった。
- ファイルは 1 つのプログラムにまとめて処理されるので、分割しても速くならない。1 つのファイルや関数の大きさの制限には当たらなかった（1,500 個の `if` が並ぶ関数は 0.4 秒）。
- 生成された IR は 37,264 行で 19 MB。`clang` は最適化なしで 1.4 秒、`-O1` では 14,932 行で 16 秒だった。

数万行になるコンパイラに単純に延ばすと、検証を含む 1 回のビルドや `check` は 2 分前後になる。

## 5. 足りないものの補い方

言語は変えない（#202）。次の 4 つが主な書き方になる。

### 5.1 文字列とファイル（#307）

`"" + buffer` は、C の文字列を参照カウントで管理する `string` にコピーする。`malloc` の結果は null の検査をしてから使う。次の例は、そのまま動く。

```dorothy
import "stdio.h";
import "stdlib.h";
import "string.h";

func substr(s: string, at: long, count: long) -> string {
    var buffer: pointer<char> = malloc(count + 1);
    var i: long = 0;
    if (buffer == null) { exit(1); return ""; }
    while (i < count) { buffer[i] = s[at + i]; i = i + 1; }
    buffer[count] = 0;
    let result: string = "" + buffer;
    free(buffer);
    return result;
}

func fromLong(value: long) -> string {
    var digits: char[24];
    snprintf(digits, 24, "%ld", value);
    return "" + digits;
}

func main(argc: int, argv: pointer<string>) -> int {
    if (argv == null) { return 1; }
    printf("%d %s %s\n", argc, substr("hello, world", 7, 5), fromLong(strlen(argv[0])));
    return 0;
}
```

ビルドには、`substr` と `fromLong` の `spec` も要る。

### 5.2 エラーの通知

C++ 版の例外には、2 つの使い方がある。

- **利用者のプログラムの誤り**（`CompileError`、`ParseError` など）: ほとんどは、最初の 1 つを表示して終わる。表示して `exit(1)` を呼ぶ `fail` で足りる。コンパイラは `fail` が戻らないことを知らないので、値を返す関数では、その後に `return` を書く。続けて調べる必要がある処理は、`SpecError` と同じように診断の配列を返す。
- **途中で諦める処理**（検証器の `TooComplex`）: 深い呼び出しから抜けるために使っている。処理を持つオブジェクトに旗を置き、最初の 1 回だけ記録して、呼び出しの後で調べる。

```dorothy
impl Evaluator {
    func sum(left: any Node, right: any Node) -> long {
        let a: long = left.eval(this);
        if (this.failed != 0) { return 0; }
        let b: long = right.eval(this);
        if (this.failed != 0) { return 0; }
        return a + b;
    }
}
```

旗の調べ忘れは、コンパイラには見つけられない。旗が立った後の結果を捨てる場所は、C++ 版の `catch` と同じ場所にそろえる。例外を言語に加えると、ARC の解放、検証器、2 つのバックエンドのすべてに影響するので、加えない。

### 5.3 文字列をキーにする表（#301）

下書きの PR #302 の `StringMap` を調べた。工程の多くは、これで足りる。

- 検索、追加、削除と、`std::map<string, ...>` と同じ順の取り出しができる。C++ 版と IR の順序をそろえるのに必要な性質である。
- 4.1 の単語の処理は、この表を使って測った。C++ 版が使う `std::map` との差は小さい。
- 値は `long` だけである。オブジェクトは `Array<T>` に置き、添字を表に入れる。
- **表のコピーはない。** null 安全性の検査と検証器は、状態を値としてコピーする。検証器は Munchkin で約 130 万回コピーしていた。null 安全性の検査（#313）の状態は、書き換えるときに初めてコピーする（5.9 の `Facts`）。検証器（#323）でも、コピーの操作か、変更した部分だけを持つ構造が要る。
- 整数をキーにする表は、番号の順に並べた `Array` を二分探索する `IdMap` と `IdSet`（`selfhost/linear.dorothy`）を使う。式をキーにする表は、証明器の時間のほとんどを占める所では、係数のハッシュを `Array` で順に比べ、ほかでは式を文字列にして `StringMap` を使う（#322）。

### 5.4 `break`、`continue`、`enum` を加えない理由

- **`break`**: 多くは `switch` の中にあり、`if` に変えれば消える。ループの途中で終えるものは、関数に分けて `return` を使う。
- **`continue`**: ループの中身を関数に分けて `return 0;` と書くか、条件を逆にして `if` で囲む。約 300 か所のうち、IR の生成までの段階では 41 か所である。残りは `spec` と検証器にあり、そこへ進む前に、書き直した部分が読みにくければ見直す。加える場合は、検証器のループの推論も直す必要がある。
- **`enum` と `match`**: #193 の見送りを変えるほどの理由は見つからなかった。種類の多くは構文木の節で、`any Expression` などの trait の値と `as` で分けられる（5.5）。

### 5.5 構文木（#310）

構文木は `selfhost/ast.dorothy`、型は `selfhost/types.dorothy`、関数とファイルと型の表は `selfhost/program.dorothy`（5.6）にある。後のすべての工程が、同じ木を読む。

**形**

| trait | 節 |
|---|---|
| `Expression` | `IntLiteral` `RealLiteral` `StringLiteral` `NullLiteral` `This` `Name` `Binary` `Unary` `Assign` `Call` `CallMethod` `Member` `Index` `NewClass` `NewStruct` `As` `ArrayLiteral` `State`（`Flow.State`） |
| `Statement` | `Declare` `Evaluate` `Block` `If` `While` `For` `Return` |
| `Item`（ファイルの直下） | `Function` `ImportFunction` `ImportHeader` |

- **trait を 3 つに分けた。** `if` の条件に文を入れるような誤りを、型の検査で見つけられる。種類は `as` で調べる。`any` の値から trait への変換はないので、1 つの `Node` にまとめると、すべての場所で `as` が要る。
- **C++ 版の 51 個のクラスを減らした。** 二項演算と比較は `Binary` の 1 つにし、`operator` で分ける。後の工程の多くは、演算子によらず両辺を同じように調べるためである。`-x` は C++ 版と同じく、左辺が 0 の `Binary` にして、`negates` を付ける。整数では `0 - x` と同じだが、実数では符号を変える（`0.0` は `-0.0` になる。#367）。
- **`parts()` が、直下の式を書いた順に返す。** 種類ごとに違う処理をしない工程は、これだけで木をたどれる。作るたびに配列を割り当てるので、時間が問題になる処理では、フィールドを直接読む。
- **位置は `Token` への参照で持つ。** 8 バイトで、ファイル、行、列、名前が分かる。C++ 版は、節ごとに `"file:line:column"` の文字列を作る。コンパイラが作る節には、元になった `Token` を渡すか、新しく作る。
- **C++ 版が位置を持たない節**（`Member`、`Unary` など）には、`Token` を持たせていない。エラーの位置を C++ 版とそろえるためで、要るようになった工程で加える。
- **循環はない。** 節が指すのは、内側の節、`Token`、`Type`、`Variable` だけである。呼び出す関数は、再帰すると循環になるので、`Function` を指さず名前で引く。

**後の工程が結果を書く場所**

| 場所 | 書く工程 | 使い方 |
|---|---|---|
| 式の `setType()` | #312 | 決まった型。C++ 版の `AddExp::pointers`、`Access` と `ArrayIndex` の `setPointee`、`ArrayLiteralExp::setElementType` は、どれも部分の型から求められるので、別の場所を作らない。 |
| `Name.variable` | #312 | 宣言した `Variable`。後の工程は、スコープをたどり直さずに済む。 |
| `Variable.type` | #312 | 型を書かない宣言は `tyAuto()` で作り、決まった型に置き換える。書いた型は `Variable.written` に残る。 |
| `CallMethod.name` | #320 | 実際に呼ぶメソッド（C++ 版の `target`）。書いた名前は `at.text` に残る。 |
| `Program` の表 | #311 以降 | C++ 版の大域変数の代わり。5.6 に書く。 |

- C++ 版は工程ごとに式の型を求め直す。Dorothy 版は #312 で 1 回だけ求める（5.9）。
- **検証器のメッセージに要る元の文字列は、作らずに番号で持つ。** `Binary` と `Index` の `start`、`center`、`end` は、そのファイルの `SourceFile.tokens` の番号である。C++ 版は `+`、`/`、`a[i]` のすべてで文字列を作るが、使うのは警告を出すときだけである。
- 型は作った後で変えないので、いくつもの節で共有する。違う型が要るときは、新しい `Type` を作る。

**構文解析の分け方**

`Parser` は 1 つの `class` で、メソッドをファイルに分けた。

| ファイル | 内容 |
|---|---|
| `parser.dorothy` | トークン、ファイルの直下、関数 |
| `parse_expressions.dorothy`、`parse_statements.dorothy` | 式、文 |
| `parse_types.dorothy` | 型の書き方、`class`、`struct`、`trait` |
| `parse_impls.dorothy` | `impl`。全ファイルを読んだ後に、メソッドを型に加え、vtable の順番を決める |
| `parse_specs.dorothy` | `spec flow` と `Flow.State`。`spec relation` のほかの `spec` は範囲だけを残す |
| `parse_relations.dorothy` | `spec relation`。名前しか使わないので、その場で読む |
| `parse_designs.dorothy`、`parse_clauses.dorothy` | 残した範囲の `spec`、`stereotype`、`example` と、契約の節（5.12） |
| `load.dorothy` | ファイルの読み込みと `import` |

メソッドの本体は、C++ 版と同じく、後から別の `Parser` で読む。トークンはコピーせず、範囲（`Slice`）で持つ。default のメソッドは採用する型ごとに読み直すので、`Parser` はトークンの配列を書き換えない。`position: 12` の番号は、範囲の先頭から数える。

入れ子の深さは再帰の深さになり、上限はない（#345 で決める）。

### 5.6 プログラムと型の表（#311）

`selfhost/program.dorothy` の `Program` 1 つに、読んだものがすべて入る。

| フィールド | 内容 |
|---|---|
| `items`、`functions` | 関数と C の `import`（LLVM IR に出す順）と、関数の名前から番号を引く表。`struct` のメソッドは最後に加わる |
| `types` | 型の名前 → 種類。定義より前で使えるように、ファイルを読み始めるときに登録する。flow は `tyFlow()` |
| `onlySpecs` | `types` のうち、`spec` にしかない名前 |
| `definitions`、`defined` | `class`、`struct`、`trait` の定義と、名前から番号を引く表。`definition(name)` で引く |
| `flows` | `spec flow`。状態は値として式に書けるので、`spec` の中でこれだけを先に読む |
| `relations` | `spec relation`（`relations.dorothy`）。名前は `defined` にも -1 で入り、同じ名前の型は作れない |
| `files`、`loaded` | 読んだファイル（`.spec.dorothy` も含む、読んだ順）と、その絶対パス |
| `specs`、`examples` | `spec`、`stereotype`、`example` の範囲。読んだ順 |
| `designs`、`designFields`、`tests` | 上の範囲から読んだ設計、そのプロパティの型、`example`（5.12） |

- **`class`、`struct`、`trait` は、同じ `Definition` で表す。** C++ 版は `struct` だけ別の表にしている。違いは `kind` で分ける。
- **メソッドとコンストラクターも `Function` で表す。** `owner` が型、`fromTrait` が採用した trait の名前である。`trait` の宣言には本体がない（`body` が `null`）。
- **vtable の順番は `Definition.slots` にある。** 先頭は、すべての trait（名前順）のメソッドで、どの class でも同じ位置になる。採用していない trait の位置は `null` である。
- **default のメソッドは、採用した型ごとに別の木を持つ。** 型の検査（#312）が、型ごとに違う結果を木に書けるようにするためである。trait の `defaults` にも木があるが、構文を確かめるためのもので、コードにはならない。
- フィールドの書き換えは、その型のメソッド（`addField()` など）で行う。ほかの型のフィールドを直接書くと、`spec` に `writes` が要るためである。

### 5.7 パス（#311）

OS による違いは、trait の `Paths`（`selfhost/paths.dorothy`）にまとめた。Dorothy には条件付きのコンパイルがないので、OS ごとの実装を別のファイルに書き、入口のファイルが選ぶ。

| ファイル | 内容 |
|---|---|
| `paths_posix.dorothy`（Linux、macOS） | `access` と `realpath` |
| `paths_windows.dorothy` | `GetFullPathNameW` など。`windows.h` は大きいので、`import GetFullPathNameW;` のように名前で使う |
| `main.dorothy`、`main_windows.dorothy` | 実装を選び、`compiler.dorothy` の `run()` を呼ぶ。引数は `command_line.dorothy` が読む |

- 同じ名前の関数を OS ごとに書く方法もあるが、どちらか一方を `import` しないと、そのファイルだけの `dorothy check` ができない。trait なら、OS によらないモジュールを単独で調べられ、example では代わりの実装を使える。
- ファイルは、正規化した絶対パスで区別する。同じファイルは、書き方が違っても 1 度しか読まない。
- エラーに出すパスは、今のフォルダーより下なら、そこからの相対パス（区切りは `/`）、それ以外は絶対パスである。
- パスは、Windows でも UTF-8 で持つ。コマンドの引数は、システムの文字コードから直す。C++ 版は、日本語を含むパスを Windows で開けない（#359）。

### 5.8 別のプロセス（#325）

ほかのプログラムを、標準入力と制限時間を付けて動かし、標準出力、標準エラー、終了コードを受け取る処理も、同じように trait の `Processes`（`selfhost/processes.dorothy`）にまとめた（`run()`）。環境変数、プログラムを探すときのパスの規則、一時フォルダーも、ここに入る。Z3、`example` の実行、ビルドに使う。ビルドの道具と `dorothy <file>` のプログラムは、標準入出力をそのまま引き継いで動かす（`runHere()`）。

| ファイル | 内容 |
|---|---|
| `processes_posix.dorothy`（Linux、macOS） | `fork`、`pipe`、`poll`。時間切れでは `SIGKILL` で止め、`waitpid` で片付ける。Ctrl+C は、動かしているプログラムだけが受け取る |
| `processes_windows.dorothy` | `CreateProcessW`。Dorothy にはスレッドがなく、パイプの両端を同時に扱えないので、入力と出力は一時ファイルに置く。最後に使うプロセスが終わると、Windows がファイルを消す。引数は、C のプログラムが同じ引数に戻せるように引用符を付ける。ジョブに入れるので、Dorothy が異常終了しても、起動したプログラムは残らない |

- C の構造体を宣言できないので、`STARTUPINFOW` や `sigaction` は、`long` の配列として大きさと位置を決めて書く。どれも 64 ビットの対象だけを考えている。
- `fork` した子では、`exec` に失敗しても `exit()` を呼ばない。親の出力のバッファーが 2 度書かれるためである。
- プログラムごとの異常（起動できない、時間切れ、出力が多すぎる、異常終了）は、C++ 版と同じ文で `Run.problem` に入る。

### 5.9 名前と型（#312）

構文木を読んだ後に、2 つの検査を順に行う。C++ 版と同じ順で、同じエラーを出す。

| 順 | 関数 | 調べること | エラー |
|---|---|---|---|
| 1 | `checkNames`（`names.dorothy`） | 未定義の名前、定数への代入、未対応の文（`break`、`continue`） | 全部をまとめて出す |
| 2 | `checkTypes`（`checker.dorothy`） | 式の型、型のエラー、整数の範囲、null 安全性、コンストラクターでのフィールドの初期化 | 最初の 1 つで終わる |

1 の前に設計とプログラムの宣言を照合し、1 と 2 の間に `invariant` のフィールドを調べて（5.12）、契約を組み込む（5.13）。

`src/typechecker.cpp` は、C++ 版のコンパイラでは使われず、GoogleTest だけが使うので、移さない。コンパイラの型の検査は `src/null_safety.cpp` にある。

**型の検査の分け方**

`Checker` は 1 つの `class` で、メソッドをファイルに分けた。

| ファイル | 内容 |
|---|---|
| `checker.dorothy` | 入口、関数とコンストラクター、エラー |
| `check_statements.dorothy`、`check_expressions.dorothy` | 文と宣言、多くの式 |
| `check_assignments.dorothy`、`check_operators.dorothy` | 代入とフィールド、計算と比較 |
| `check_calls.dorothy`、`check_arrays.dorothy` | 呼び出し、配列と文字列とポインタ |
| `check_conversions.dorothy` | ほかの型として使えるか |
| `check_null.dorothy` | null の状態と、フィールドの初期化（#313） |
| `value.dorothy` | 式の結果（`Value`）と、プログラムのその場所で分かっていること（`Facts`） |
| `constants.dorothy`、`c_functions.dorothy` | 定数の計算、呼べる C 関数 |

- **式の型は `Checker.value()` だけが求める。** 求めた型は `setType()` で木に書く。ほかの工程は `type()` を読み、求め直さない。
- **実行の順にたどり、変数について分かっていることを `Facts` に持つ。** `if` の両側では `copy()` したものを別々に使い、合流で `joined()` を使う。ループは、変わらなくなるまで（`matches()`）くり返す。`class` は参照なので、コピーを忘れると、片側の変更が反対側に見える。
- **`Facts` は、書き換えるときに初めて中身をコピーする。** `copy()` は中身を共有するだけなので、`if` やループが多くても遅くならない。持つものは次の 4 つである。

| `Facts` | 内容 |
|---|---|
| `sources` | `long` の値の由来。C 関数はアドレスも数で返すので、`long` の変数がアドレスかもしれないかどうかを、代入をたどって決める |
| `nonNull` | 今は `null` でないと分かっている変数 |
| `checked` | 今は `null` でないと分かっているフィールド。`a.next` のような道（`pathOf()`）で持つ。呼び出しや、フィールドと配列の変更で忘れる |
| `assigned` | コンストラクターで、もう値が入ったフィールド。`struct` の中は `p.ref` のように持つ |

- `checked` と `assigned` の `FieldSet` は、変わらない値である。`with()` や `without()` は新しい `FieldSet` を返す。
- **最初のエラーで終わるので、調べる順番も C++ 版と同じにする。** 順番がずれると、先に出るエラーが変わる。
- **C++ 版の不具合も、エラーが変わるものは同じにした。** `a.items[f()] = b` のように添字に呼び出しがある変更では、C++ 版が左辺を 2 度調べるので、正しいプログラムにエラーを出すことがある（#386）。Dorothy 版は `changeInside()` で同じエラーを出す。C++ 版を直すときに、一緒に直す。
- **C ヘッダーは、1 回のコンパイルで 1 度しか読まない。** `CFunctions` を 1 つ作り、すべての工程に渡す。生成するコードが自分で宣言する関数（`malloc`、`strlen`、`printf` など）は、ヘッダーを読まずに分かる。
- 定数は 128 ビット（`wide.dorothy`）で計算する。`long` に収まらない途中の値も、エラーの文に正しく出すためである。

**型を読むときの注意**

| 場所 | 型 |
|---|---|
| `return` の後の、実行されない文 | 調べないので、`type()` は `null` のまま。コードも生成しない |
| `Assign` | 数なら代入先の型、参照なら右辺の値の型。代入先の型は、いつも `target.type()` にある |
| 固定長配列の名前 | `Name.variable.type` は `tyFixedArray()`、式の型は要素への `pointer` |
| C 関数の呼び出し | 使う場所が `pointer` なら `pointer`。ほかは、実数が `double`、整数とアドレスが `long` |
| 型を書かない数の変数 | `long` か `double` |
| 型を書かない参照の変数 | `null` を持てるかどうかも、`Variable.type` に入っている |
| `Point(x=1)` の `x` | 変数ではないので、`Name.variable` は `null`。型はフィールドの型 |

### 5.10 コードがすることの記録（#313）

`spec` の検査（5.12）は、`uses only` や `writes` を確かめるために、コードが使う型、関数、フィールドを知る必要がある。C++ 版では、型の検査が `CodeRecord` に書き込む。Dorothy 版では、型の検査の後の、別の工程にした。

```
checkTypes(program, functions, errors);
let record: CodeRecord = codeRecord(program);   // selfhost/code_facts.dorothy
```

- 検査はループをくり返したどるが、この工程は 1 度だけたどる。型は、検査が木に書いた `type()` を読む。
- `record.facts` は `CodeFact` の列で、同じものは 1 つだけ入る。種類は `usesType()` から `usesField()` までの 7 つで、C++ 版の `CodeFact::Kind` と 1 対 1 に対応する。
- `record.selfCalls` は、`this` のメソッドの呼び出しである。`invariant` を確かめない呼び出しを決めるために、`Weaver` が使う（5.13）。
- `return` の後の、実行されない文は入らない。
- trait の default のメソッドは、採用した型ごとに、その型のメソッドとして入る。
- `example` の中も入る。場所は `example "名前"` である。契約の節の中は、`record.contracts` に分けて入る。設計の検査だけが使い、`--emit-code-facts` には出ない。
- C++ 版は、型を書かない配列の宣言がループの中にあるときだけ、要素の型も使ったことにする（#394）。Dorothy 版は、書いてある型だけを入れる。

`--emit-code-facts` で C++ 版と比べられる（[比べ方](selfhost-compare.md) の 8 章）。

### 5.11 LLVM IR の生成（#315、#316、#317）

`checkTypes` の後に、`generate`（`generator.dorothy`）が IR を書く。C++ 版と、番号も順序も同じ文字列にする。言語の全体を書ける。契約の実行時の検査は 5.13 に書く。

`Generator` は 1 つの `class` で、`Checker` と同じようにメソッドをファイルに分けた。

| ファイル | 内容 |
|---|---|
| `generator.dorothy` | 入口、モジュールの順序、関数、文字列リテラルの宣言 |
| `generate_statements.dorothy` | 文と宣言、`return` |
| `generate_expressions.dorothy` | リテラル、変数、代入、アドレス |
| `generate_operators.dorothy` | 計算と比較 |
| `generate_calls.dorothy` | プログラムの関数と C 関数の呼び出し |
| `generate_structs.dorothy` | `struct` の場所、コピー、コンストラクタ、メソッド |
| `generate_arrays.dorothy` | `Array<T>`、配列の中の `struct`、固定長配列 |
| `generate_classes.dorothy` | `class` の定義、vtable、デストラクタ、生成、フィールド、メソッドの呼び出し、`as` |
| `generate_references.dorothy` | 参照の保持と解放 |
| `generate_types.dorothy` | 値の置き方と、計算するときの形 |
| `code.dorothy` | IR の文字列。Dorothy のことは何も知らない |
| `frame.dorothy` | 1 つの関数を書く間だけ持つもの |
| `layouts.dorothy` | `struct` の末端のフィールドの一覧 |
| `literals.dorothy`、`runtime.dorothy` | 文字列の定数と、どのプログラムでも同じ部分 |

**関数ごとの文脈**

| もの | 場所 | 説明 |
|---|---|---|
| 次の番号 | `Code.next` | レジスタとブロックで共通。モジュール全体で続き、関数ごとに戻さない |
| `alloca`、本体 | `Code.variables`、`Code.body` | 別の `Buffer` に書き、関数の終わりにつなげる。ループの中の `alloca` もスタックを増やさない |
| 今のブロックが続いているか | `Code.isOpen` | `end()`、`jump()`、`branch()` で 0、`start()` で 1 になる |
| 変数の場所 | `Frame.places` | `Variable.number` で引く、アドレスのレジスタの一覧。名前では引かない |
| `this` の場所、`struct` の結果を書く場所 | `Frame.self`、`Frame.results` | 末端のフィールドのアドレスの一覧 |
| LLVM での戻り値の型 | `Frame.returns` | `i64` など。`struct` を返す関数と、コンストラクタは `void` |
| 参照を持つ変数 | `Frame.owned` | 場所と種類のスタック。ブロックの終わりで解放する |
| 文が持つ一時的な参照 | `Frame.temporaries` | 値のレジスタと種類のスタック。文の終わりで解放する |

- **スコープは、始まりのときのスタックの高さ（`count`）だけで表す。** 終わりで、そこまでを逆の順に解放する。`return` は 0 まで解放するが、スタックは縮めない。縮めるのは、そのブロックを閉じる側だけである。
- **番号は、C++ 版が `fresh()` を呼ぶ順に取る。** 命令を書く順と違うところでは、先に `register()` で取り、後で `set()` で書く。1 行にまとめて書ける `value()` は、番号を取ってすぐに書く。
- 命令は、`$` に値を順に入れる形で書く。例: `code.value("t", "add i64 $, $", [left, right])`

**値**

式の値は、定数かレジスタの文字列である。種類は値には付けず、木から求める。

| 関数 | 答えるもの |
|---|---|
| `storedKind(node)` | 置く場所の型。`int` なら `i32`、参照とポインタなら `ptr` |
| `computedKind(node)` | 計算するときの形。`kwDouble()`（`double`）、`kwString()`、`kwLong()`（`i64`）の 3 つだけ |

- `p[i]` の要素の型は、`pointer<T>` なら `T`、型のない `pointer` なら `long` である。文字列と、型の上では数のもの（`var p = malloc(4);` の `p`）は、0 から 255 のバイトを読む。
- 参照は、計算の間は `i64` のアドレスである。`toStored()` と `toComputed()` が、2 つの形の間を変換する。
- 変数の型は `variable.type` を使う。固定長配列では、`node.type()` は要素への `pointer` になるためである。

**参照の持ち主**

- 変数と引数は、参照を 1 つ持つ。`a + b` や呼び出しのように文字列を作る式は、それを文に渡す（`own()`、`temporaries.add()`）。ほかの式の値は借りているだけである。
- 借りた値を、ほかの式を計算した後に使うときは、`hold()` で文の終わりまで保持する。その式が参照を解放するかもしれないとき（`canRelease()`）だけである。
- 文字列を数として置くと、だれも解放しない。`pin()` で保持したままにする。

**`struct`（#316）**

- `struct` は、末端のフィールドの並びである。フィールドが `struct` なら、その中のフィールドに展開する。並びは `Layouts.get(name)` が作り、`start(field)` がフィールドの始まりの番号を返す。
- 変数は、末端ごとに `alloca` を持つ。`structPlaces(node, owners)` は、変数、フィールド、配列の要素、値のどれでも、末端のアドレスの一覧を返す。フィールドは、その一覧の一部分である。
- 引数は末端の値を並べて渡す。結果は、呼び出す側が末端のアドレスを先頭の引数で渡し、関数がそこに書く。コンストラクタも同じ形の関数 `P.constructor` である（#384）。メソッドは `this` の末端のアドレスを受け取る。
- 代入は、新しい値をすべて読んで保持し、前の値を読み、書いてから、前の値を解放する。`a = a` でも安全である。

**配列（#316）**

- `Array<T>` は実行時関数が持つものへの参照で、要素は 1 つ 8 バイトである。`double` はビットのまま `i64` にする。要素の種類の番号（0: 分からない、1: 文字列、2: オブジェクト、3: 配列、4: 数とポインタ）を、`ownedCode()` が返す。
- 配列リテラルの種類は、最初に参照が現れた要素で決まる。なければ、数かポインタの要素で決まる。空の配列の容量は 0 である（#358）。
- `push`、`a[i] = v`、`remove` は、入れる値の種類も実行時関数に渡す。配列の型が参照の要素を持つなら、その種類である。ほかは値の種類で、`null` と、型を書かない `Array` の要素だけは、配列の種類をそのまま渡す（`ownedKindIn()`、`ownedKind()`、#399）。数が入った配列は、参照を所有しない。
- 引数や値の式が配列を解放するかもしれないときは、`holdArray()` で文の終わりまで配列を保持する。
- **配列の中の `struct` は、1 つずつ箱に入る。** 箱は `{ ptr, i64, i64, 末端… }` で、オブジェクトと同じ形なので、配列はオブジェクトとして解放する。箱の vtable と解放する関数（`@box.vtable.P`、`@box.destructor.P`）は、その `struct` の箱を最初に使った関数の直後に書く（`writeBoxes()`）。
- `a[i].x = f()` や `a[i].m()` では、式の途中で配列が変わって箱が解放されることがある。`structPlaces()` に `owners` の一覧を渡すと、箱を保持してそこに加える。呼び出す側は `releaseOwners()` で終える。読むだけのときは `null` を渡す。
- 固定長配列は、変数のアドレスと要素の先頭のアドレスを持つ。添字は、範囲の外ならプログラムを終える検査を通る。

**モジュールの順序**

1. C ヘッダーの関数の宣言。`import` の順で、1 つのヘッダーの中は名前の順
2. 文字列と配列の実行時関数
3. `class` のコンストラクタとメソッドの中の、文字列リテラル。型の名前の順に、コンストラクタ、vtable の順のメソッド、契約が加えたメソッド
4. 契約の実行時関数（検査する節があるときだけ）と、オブジェクトの実行時関数（参照カウントと `weak`）
5. `class` と `trait` の定義。すべてのオブジェクトの形、すべての vtable、型ごとのデストラクタ、コンストラクタ、メソッド（名前の順）
6. `struct` のコンストラクタ。名前の順に、`P.constructor` という名前の関数として書く
7. `program.items` の順に、関数。前に、その関数の文字列リテラルを、後に、その関数が最初に使った箱の解放を置く

**`class` と `trait`（#317）**

- オブジェクトは `{ ptr, i64, i64, フィールド… }` で、先頭は vtable のアドレス、強い参照の数、弱い参照の数である。フィールドの `struct` は、別に確保した領域（`storageType()`）に入り、オブジェクトはそのアドレスを持つ。
- vtable の先頭はデストラクタで、`Definition.slots` が続く。`any T` のメソッドの呼び出しも `class` のものと同じで、`slots` の位置だけで決まる。
- **オブジェクトを作る式と返す呼び出しは、参照を 1 つ、受け取る側に渡す。** `isNewObject()` がその式かどうかを答える。変数やフィールドに置くときと `return` では、もう 1 つ保持せずにそのまま受け取る。配列は自分で保持するので、入れた後に 1 つ解放する（`releaseValue()`）。引数、レシーバー、比較、条件のように、だれも受け取らない場所では、`ownNew()` で文に渡す。
- 文字列と配列は、作った式がすぐに文へ渡す（`own()`）。受け取る側が自分で保持するので、`isNewObject()` に当たる区別は要らない。
- C の関数に直接渡した新しいオブジェクトは、解放しない。C の側が持ち続けるかもしれないためである。
- フィールドへの代入とメソッドの呼び出しでは、途中で対象が解放されないように、対象を `owners` に入れて保持する（`keep()`）。配列の中の `struct` と同じ仕組みである。
- `weak` のフィールドは弱い参照の数だけを増やし、読むときに、もう破棄されたものを `null` にする（`isWeakField()`）。
- `as` は、vtable のアドレスを比べる。`class` ごとに vtable が 1 つなので、型が分かる。
- `this` は、いつも `%this` である。型の外で使う誤りは、名前の検査（`names.dorothy`）が見つける。
- メソッドも `function()` が書く。違うのは、最初の引数の `%this` と、コンストラクタの `void` だけである。コンストラクタの `return` は、値を解放して `ret void` で終わる（#411）。

### 5.12 設計と設定（#319）

`spec`、`stereotype`、`example`、`.dorothy/settings.json` を読み、プログラムと照合する。`compiler.dorothy` の `emit()` が、次の順に行う。エラーが 2 つ以上あるときに同じものを報告するため、順番も C++ 版の `check_program()` と同じにする。

| 順 | 呼ぶもの | 調べること | エラー |
|---|---|---|---|
| 1 | `loadProgram`（`load.dorothy`） | すべてのファイルの構文。`spec` は範囲だけを残す | 最初の 1 つで終わる |
| 2 | `checkSettings`（`settings.dorothy`） | 読んだファイルの設定の誤り。ファイルの絶対パスの順 | 同じ |
| 3 | `parser.addMethods()`、`parser.parseDesigns()`、`parser.parseExamples()` | `impl`、`spec`、契約の節、`example` の構文 | 同じ |
| 4 | `checkFlows`、`StrictContracts.judgeFlows()`、`checkRelations` | フローと関係を、設計だけと照合する（5.15） | 6 と一緒に出す |
| 5 | `checkCases`（`cases.dorothy`） | 契約の節どうしの矛盾と、場合分けの漏れ（5.14） | 同じ |
| 6 | `DesignChecker.checkDeclarations()`（`check_designs.dorothy`） | 設計とプログラムの宣言が同じか、`stereotype`、`spec.required` | まとめて出す |
| 7 | `checkNames` | 名前。関数の後に `example` | まとめて出す |
| 8 | `invariantFields`（`check_invariants.dorothy`） | `invariant` が使ってよい式か。使うフィールドを集める | 最初の 1 つで終わる |
| 9 | `checkTypes` | 契約を組み込んだ関数（5.13）の型と null 安全性。関数の後に `example` | 同じ |
| 10 | `DesignChecker.checkCode()`（`check_design_code.dorothy`） | 節の中の副作用（`contract.impure`）と、節が読むプロパティ（`property.access`）、`uses only`、`writes`、`exposes only`、`used only by`、設計にないプロパティ、`invariant` のフィールドの書き換え | まとめて出す |

- `--emit-ast` は、2 と、3 の `addMethods()` 以外を行わない。
- `--no-spec` が省くのは `spec.required` だけで、書いてある設計は調べる。
- 警告は、エラーがなければ 10 の後に、標準エラーへまとめて出す。

**設計（`designs.dorothy`）**

| 型 | 内容 |
|---|---|
| `Design` | `spec` か `stereotype` 1 つ。`kind` で種類を分ける。`uses`、`writes`、`exposes`、`usedBy` は、書いていなければ `null`、`none` なら空の `NameList` |
| `DesignField`、`DesignMethod` | プロパティと、メソッドか関数の宣言。`DesignMethod` は `writes` と契約も持つ |
| `Clause` | 契約の節。位置、元の文字列、読んだ式（`value`） |
| `ClauseScope` | 節を読む間だけ持つもの。使える名前と、`old`、`result` を書けるか |
| `Quantifier` | 節の中だけの式。`Expression` の実装で、`parts()` が使える |
| `Old` | `old(e)` の 1 つ。呼び出しの前に値を入れる変数を持つ。式ではない（5.13） |
| `Expect` | `example` の中だけの文 |

- `Program.designs` に、ファイルを読んだ順で入る。`example` は `Program.tests` に、`example "名前"` という名前の関数として入る。プログラムの関数ではないので、`items` には入れない。
- 構文解析は `Parser` の続きで、`parse_designs.dorothy` と `parse_clauses.dorothy` にある。節の中だけの書き方は、`Parser.clause` が `null` でないときに読む。
- `spec flow` と `spec relation` は 1 のときに読み終えている。
- 署名の比較は `Function.matches()`、表示は `signature()` を使う。

**コードの検査**

- 構文木ではなく、5.10 の `CodeRecord` を見る。エラーの順番は記録の順番で決まるので、`sortedFacts()` が C++ 版の `std::set<CodeFact>` と同じ順に並べる。
- `DesignChecker.effectsOf(type, name)` は、呼び出しが契約の中でしてはいけないことをする理由を返す。`contract.impure` の検査と、検証器（5.17）が使う。`Weaver` が関数を加えると `Program.items` の番号が変わるので、`checkCode()` の最初に番号の表を作り直す。

**設定と診断**

- `settings.dorothy` の `SettingsFinder.find()` が、ファイルに使う設定を探す。結果はフォルダーごとに覚える。JSON は `json.dorothy` が読む。
- `verifyRules()` が読む警告の重さ（`severityOf()`）は検証器の `severityFor()` が、`strictSetting()` は `StrictContracts`（5.15）が使う。
- `Diagnostic` は、`dorothy check --json` に要るもの（`target`、`clause`、`blame`、`values`、`example`、`related`）も持つ。`json()` が 1 行を作る。
- C++ 版の正規表現 2 つは、`parseDiagnostics()` が手で読む。例外の文から、`Diagnostic` の列に戻すものである。

### 5.13 契約の実行時の検査（#320）

検証器（5.17）が証明した節は、`Check.isNeeded` が 0 になり、実行時には検査しない。`--no-verify` を付けると、すべての節を検査する。`compiler.dorothy` は、次の順に `Weaver`（`weave.dorothy`）を使う。

| 順 | 呼ぶもの | すること |
|---|---|---|
| 1 | `weaver.weave()` | 名前の検査の後に、契約を関数に組み込む |
| 2 | `checkTypes` | 本体と一緒に、節の型と null 安全性を調べる（`check_contracts.dorothy`）。エラーの順番も C++ 版と同じになる |
| 3 | `weaver.finish()`、または `weaver.undo()` | 実行時に検査する形に仕上げる。`--no-contracts` のときと、節が 1 つもないときは、元の関数に戻す |
| 4 | `generate` | `Check`、`Checks`、`SetContract`、`InContract` の IR を書く（`generate_contracts.dorothy`） |

**組み込んだ後の関数**

書いた関数 `f` の本体は `f$body` に移り、`f` は次の形になる。

```
if (節を調べている途中) { let inner$ = f$body(...); return inner$; }
invariant; requires; let old$0 = ...;
let result$ = f$body(...);
ensures; invariant; return result$;
```

- `invariant` のある型の、契約のあるメソッドには、`invariant` を調べない `m$self` も作る。型が自分で呼ぶのはこれである。`invariant` は、外からの呼び出しが終わるときに成り立てばよい。呼ぶ場所は `record.selfCalls` で分かり、`CallMethod.setName()` で書き換える。
- コンストラクターは関数を分けず、本体の前後に節を置く。後ろの節（`Checks.isEnd`）は、本体の途中の `return` の後でも動く（#417）。型の検査は `return` のときに分かっていたこと（`Checker.atReturns`）を合わせて節を調べ、IR の `return` は節のブロック（`Frame.end`）へ飛ぶ。
- 作った関数は `Function.isGenerated` が 1 になる。エラーに出す名前は `sourceName()` で、`$` の前を使う。

**節の中の式**

- `old(e)` は変数 `old$N` を読む `Name` に、`result` は `result$` に、`forall`、`exists` の変数は `i$qN` になる。元の文字列は `at.text` に残る。
- **`N` は、節を構文解析するたびに増える。** 条件の表の検査（5.14）、フローと関係の照合（5.15）、`invariantFields` も節を読み直すので、その回数も C++ 版と同じにする。同じ節を 1 度だけ読んで使い回すと、IR の名前が変わる。

**成り立たないとき**

- `Check.values` は、節の中の変数とフィールドのうち、表示してよいものである。型の検査が集める。`null` かもしれない文字列は入らない。
- 表示してよいかは、節を評価する前の状態で決める。節の一部（`a == null ==> ...` の右側）だけで分かることは使わない（#412）。
- 文の並びは `Check.report()` が作る `ReportPart` の列で、文字列は `Literals.declareReport()` が `@.diag.N` に置く。

**`class` と `trait`**

- 組み込みと節の IR は `struct` と共通である。違うのは、メソッドを vtable で呼ぶことだけである。
- `m$body` と `m$self` は、`Definition.methods` にだけ加わり、`slots` には入らない。vtable の `m` は検査つきになるので、`any T` から呼んでも検査する。
- `callObject()` は、`CallMethod.name` が `at.text` と違えば、vtable を使わずに、その関数を直接呼ぶ。
- `markCall()` は、メソッドとコンストラクターの `call` の直前に置く。失敗の報告に、呼び出した場所を出すためである。

### 5.14 条件の表の検査（#320）

`checkCases`（`cases.dorothy`）が、設計の照合の直前に、契約を 1 つずつ調べる。C++ 版の `cases.cpp` に当たる。何を報告するかは [spec ブロック](spec-block.md) の 4.10 に書いてある。

| ファイル | 内容 |
|---|---|
| `cases.dorothy` | 入口、`CaseChecker`、呼び出しが決める場所（`PlaceUse`）、見つけた入力の表示（`Witness`） |
| `case_contract.dorothy` | 契約の読み方。節の一覧、場所、条件が決める対象（`Decision`） |
| `case_conditions.dorothy` | 分からない値（`CaseAtom`）と、条件が成り立つ道（`CasePath`） |
| `case_conflicts.dorothy` | 矛盾（`contract.conflict`）。出力を消去して、入力の条件だけを残す |
| `case_gaps.dorothy` | 漏れ（`contract.incomplete`） |

- 1 次式の計算と解き方は、証明器の `linear.dorothy` を使う。
- `textOf()` が同じ文字列を返す式は、同じ値とみなす。実数の定数は `toExact()` で、読み直すと同じ値になる 15〜17 桁で書く。違う値が同じ文字列になってはならない（#378）。
- C++ 版は、複雑すぎると例外（`TooComplex`）で終わる。Dorothy 版は `work.giveUp()` を呼び、その後の計算は何も変えない。`work.recovers()` で受け止めた場所が、`contract.undecided` を報告する。
- C++ 版が `Path` をコピーする場所では、`path.copy()` を呼ぶ。一覧の中の `CasePath` は共有しているので、書き換えない。
- アトムの番号と、表示する値の順番は、最初に読んだ順で決まる。`std::map` と `std::set` を順にたどる場所は、`sorted()` と `RowSet` が同じ順にする。

### 5.15 フロー、関係、図（#321）

`spec flow` と `spec relation` を、型と関数の設計だけと照合する。プログラムの本体は見ないので、実装する前でも調べられる。何を報告するかは [spec flow](spec-flow.md) と [spec relation](spec-relation.md) に書いてある。C++ 版の `flow.cpp`、`relation.cpp`、`graph.cpp` に当たる。

| ファイル | 内容 |
|---|---|
| `relations.dorothy`、`parse_relations.dorothy` | `spec relation` の木と構文解析 |
| `operations.dorothy` | 設計にある操作（コンストラクター、メソッド、関数）の一覧と、その契約の式。フローと関係の照合が一緒に使う |
| `check_flows.dorothy` | フローだけの誤りと、契約が許す遷移（`flow.*`） |
| `relation_contracts.dorothy` | 契約が許す参照の数。節を「成り立ち方」（`Outcome`）に分けて、数を 1 つずつ当てはめる |
| `check_relations.dorothy` | 関係だけの誤り、参照を持つプロパティ、参照の数、共有、`invariant unique`（`relation.*`） |
| `strict.dorothy` | `verify.strict` の設定で、警告をエラーにするかどうか |
| `graph.dorothy` | `graph` コマンドの 3 つの図 |

- **検証器（#323）に残すものはない。** `flow.unproved` と `relation.unproved` も、証明を試した結果ではない。C++ 版でも、契約の式を状態や数ごとに評価して、決まらないときに出す警告である。証明器は使わない。
- `StrictContracts.judge()` は、検証器（5.17）が `contract.unproved` などの重さを決めるときにも使う。`dorothy check --strict` は、設定より優先する。
- **操作の一覧は、フローと関係のために 1 回ずつ作る。** C++ 版がそうしていて、節を読む回数で `old$N` の番号が変わるためである（5.13）。フローがなければフローの分は作らず、関係も同じである。
- 節の中の型は、型の検査の前なので、設計のプロパティ、プログラムのフィールドの順に探す。
- 配列の添字の中は調べない（`Operation.visits()`）。C++ 版の `walk()` と同じにしている。
- `graph` は、構文解析と設計の読み取りだけをして、設定と `example` は読まない。

### 5.16 lint、check、ビルド（#326）

コマンドと引数は [README](../../README.md) に、`lint` の規則は [dorothy lint](lint.md) に書いてある。

| ファイル | 内容 |
|---|---|
| `command_line.dorothy`、`compiler.dorothy` | 引数とヘルプ、コマンドごとの処理の選択 |
| `lint.dorothy` ほか | `dorothy lint`。コメントは `comments.dorothy` が別に読む |
| `compilation.dorothy` | 読み込みから型の検査、証明、生成まで。`check` とビルドが一緒に使う |
| `proofs.dorothy` | 検証器を動かして、結果をまとめる |
| `check.dorothy`、`check_result.dorothy` | `dorothy check`。警告、誤り、要約を、C++ 版と同じ順に出す |
| `example_runs.dorothy` | `example` を 1 つの実行ファイルにし、1 つずつ別のプロセスで、10 秒まで動かす |
| `build.dorothy`、`tools.dorothy` | `clang`、`llc`、`gcc`（MinGW-w64）の探索、SDL と OpenGL のリンク、`dorothy <file>` の実行 |
| `version.dorothy` | `dorothy --version` の版 |

- **契約の証明は、`proofs.dorothy` の `prove()` だけが受け持つ。** 検証器（5.17）を動かし、結果を `Proofs` に入れる。`check` の要約と `--stats` が使い、証明した節は生成器が省く。まだ調べないコード（#324）があると `isComplete` が 0 になる。そのとき、ビルドは節を実行時の検査に残して続け、`check` は未対応のエラーで終わる（`isBuild()`）。
- **途中で終わる誤りも、`check` では要約まで出す。** `Diagnostics.fail()` はプログラムを終えるので、その前に呼ぶ `ProgramEnd` を `check` が渡す。Dorothy に例外がないためである（5.2）。
- **`example` の結果は、標準エラーに記録として書く。** 成り立たなかった `expect` と契約の、式、変数の値、責任がある側を、区切りの文字で分けて 1 つの記録にする。プログラムが書いた出力と混ざっても見分けられる。
- **`dorothy <file>` は、ネイティブにビルドして動かす。** VM は移さない（6.2）。終了コードは `main` の戻り値である。一時フォルダーは、終わりに消す。
- ビルドの道具は、`LLVM_PREFIX`、よくある場所、`PATH` の順に探す。Windows のカレントフォルダーは見ない。
- リリースの版は、`selfhost/release.sh` が `version.dorothy` の写しに書く（6.8）。C++ 版の `DOROTHY_VERSION` に当たる。
- `tests/cli_test.sh` は、両方の版で動く。Dorothy 版が未対応のエラーを出したテストは、「未対応」と数える。今は 1 つもない。

C++ 版と違うところは次のとおり。

- 道具が見つからないと、`error: 'clang' was not found, which builds the program` と出す。C++ 版は、シェルの文をそのまま出す。
- `example` の出力が 16 MB を超えると、止めて `example.crashed` にする。C++ 版には上限がない。
- Windows の `example` の出力と記録では、行末の `\r` を取り除く。C++ 版は、`--json` に `\u000d` を残す。
- `lint` が数えるコメントの行は、文字リテラルの中の改行も行として数える。
- `check` と `lint` は、名前に日本語を含むファイルも Windows で開ける（5.7）。
- `dorothy --help` は、`dorothy <file>` を「ビルドして動かす」と書く。

### 5.17 検証器（#323、#324）

`Verifier`（`verifier.dorothy`）が、関数を 1 つずつ記号的に実行して契約を証明する。C++ 版の `verify.cpp` に当たる。**再帰のある関数は、まだ調べない（#324）。** そのような関数は「複雑すぎる」とみなし、節を実行時の検査に残す。

| ファイル | 内容 |
|---|---|
| `verifier.dorothy` | `Verifier` のフィールド、証明器への質問、道に加える仮定 |
| `atoms.dorothy` | 値（`Symbolic`）と、分からない数（`Atoms`） |
| `path.dorothy` | 1 つの道で分かっていること（`Path`）。変数、フィールド、事実 |
| `contracts.dorothy` | 関数ごとの節。`Weaver` が作る |
| `mentions.dorothy` | 関数が読み書きするものと、呼ぶもの |
| `questions.dorothy`、`condition_writer.dorothy` | 内蔵の証明器と Z3 の使い分け、`--emit-conditions` の出力 |
| `findings.dorothy` | 見つけたことと、桁あふれに頼った節 |
| `verify_sizes`、`verify_fields`、`verify_elements`、`verify_effects` | 型に収まらない整数、フィールド、配列の要素、呼び出しが変えるもの |
| `verify_branches`、`verify_expressions`、`verify_calls`、`verify_statements` | 条件、式、呼び出し、文 |
| `verify_quantifiers` | `forall` と `exists` |
| `verify_loops`、`loops.dorothy`、`equations.dorothy` | ループの 1 回分をたどる処理と、どの回でも成り立つことの推論 |
| `verify_fillings` | ループが書く配列の要素 |
| `verify_endings`、`endings.dorothy` | 停止性 |
| `verify_obligations` | 節、添字、除数の検査と反例 |
| `verify_units`、`verify_reports` | 関数の順番、強い仮定での調べ直し、警告とエラー |
| `contract_summary.dorothy` | 契約の集計（`check` と `--emit-summary`） |

**道のコピー**

- C++ 版の状態は値で、式と分岐のたびにコピーする。中の表は参照の数を見て、変更するときだけ複製する。Dorothy 版の `Path.copy()` も表を共有し、**変える側が先にその表だけを複製する**。複製が要るかは、`Path` の `ownsVariables` などが覚える。
- `eval()` などは、渡された道を変えてよい。後でも使う呼び出し側が `path.copy()` を渡す。
- 10 万回のコピーと変更で、Dorothy 版は 0.93〜1.05 秒、C++ 版は 3.26〜3.46 秒だった。

**複雑すぎるとき**

- C++ 版は例外（`TooComplex`）で関数から抜ける。Dorothy 版は `work.giveUp()` で `work.isTooComplex` を立てる。その後は証明器に質問せず、アトムも作らず、道の一覧は空になるので、すぐに終わる。
- C++ 版が `catch` する場所では、`work.recovers()` で旗を下ろす。その関数のほかは、続けて調べる。
- **あきらめるまでの仕事の量（`mostWork()` など）は、C++ 版と同じ場所で数える。** 数え方が違うと、大きな関数で診断が変わる。
- 移していないもの（再帰のある関数）は `giveUpUnsupported()` を呼ぶ。普通のビルドでは複雑すぎる関数と同じ警告になる。`check`、`--emit-conditions`、`--emit-summary` は、C++ 版と同じ結果にならないので、`is not supported yet` のエラーで終わる。

**`forall` と `exists`**

- 範囲の長さが定数で 8 以下なら、要素ごとに調べる（`expand()`）。そうでないときは、範囲の中の 1 つの数で調べる（`generalize()`）。
- すべての要素で成り立つと分かったことは、`Universal` として `Facts.universals` に入れる。証明器が、質問に現れる添字に当てはめる。
- **`Universal` と仮定は、複数の道が共有する。** 配列に書いたときは、作り直したものと入れ替える（`universalsAfter()`、`universalsWithout()`）。

**ループ**

- 1 回分の本体を、変わるものをすべて「分からない数」にしてたどる（`anyIteration()`）。その前に、どの回でも成り立つことを推論する（`invariantsOf()`）。
- 推論は、候補を先に作り、ループの前か 1 回分の後で成り立たないものを除く。変わるものがなくなるまでくり返す。候補は、変数の増減と差、条件の `i <= n`（`Bound`）、変数の間の等式（`Equation`）、契約の `forall` と `exists` の範囲を変数で区切ったもの（`Filling`）の 3 種類である。
- **候補を調べる質問と、新しいアトムの順番は、C++ 版と同じにする。** 1 つの道で、差、等式、次の道、の順に調べる（`keepTrue()`）。
- 配列の長さもループの変数として扱う。コードでは使えない名前（`#` で始まる）の変数を道に加え、ループの後で消す。
- 停止性は、条件が比べる 2 つの数の差が、回ごとに小さくなるかで調べる（`roundOf()`、`mustEnd()`）。決して終わらないと分かったものは `termination.never` になる。

**順番**

- アトムの番号は、作った順で決まり、条件と反例に現れる。C++ 版と同じ順に式を評価し、`std::map` を順にたどる場所は `sorted()` を使う。
- 構文解析器は `a ==> b` を `!a || b` の形にしている。検証器は `||` と同じに扱い、もう一度否定しない。
- 契約の検査のために作ったコンストラクターは、集計の関数の数に入れない（`isMadeUp()`）。

**C++ 版と違うところ**

- Z3 が、成り立たない条件まで「証明できた」（`unsat`）と答え続けると、C++ 版は異常終了することがある。Dorothy 版は最後まで動く。すべてに `unsat` と答える代わりのプログラムで、テストの 4 件だけで起きた。本物の Z3 を使った比較は、まだしていない。

**#324 で加えるもの**

- `verify_units.dorothy` の再帰の組（`recursive`）だけが、`giveUpUnsupported()` を呼ぶ。これを移せば、`isUnsupported` とエラーは要らなくなる。

## 6. 検討事項の推奨案

### 6.1 最初のコンパイラの入手方法

**前のリリースの実行ファイルを使う。** 版とハッシュ値をリポジトリに書き、`selfhost/` ではその版にある機能だけを使う。

- 生成した IR をリポジトリに置く方法は採らない。C ヘッダーの型が OS ごとに違うので 3 つ要り、1 つが十数 MB で、変更のたびに差分が大きくなる。
- **使えるのは v0.0.11 からである**（6.8）。
- 版とハッシュ値は `selfhost/first-compiler.txt` にある。`selfhost/first_compiler.sh` が、動かした OS の実行ファイルを取得し、ハッシュ値と版を確かめて、そのパスを出力する。CI の `Release build` のジョブは、これで `release.sh`（6.8）を始める。
- このジョブは、`release.yml` と同じ OS（`ubuntu-latest` など）で動かす。リリースの実行ファイルは、ビルドした OS より古い OS では動かないことがある。v0.0.11 は、Ubuntu 26.04 と macOS 26 でビルドされている。
- 版を上げるのは、`selfhost/` で新しい機能や修正が必要になったときだけにする。
- どのリリースにも Linux、macOS（ARM）、Windows の実行ファイルがある。ほかの環境では、C++ 版の最後の版から順にビルドする。そのため、C++ 版を最後に含む版のタグを文書に残す。

### 6.2 VM の扱い

**VM は廃止し、`dorothy <file>` はネイティブにビルドして実行する。C++ 版は、切り替えた後の 1 回のリリースの間だけ残し、その後に削除する。** ユーザーが決めた（#330）。

- VM で動くのは言語の一部だけで、Dorothy 版のコンパイラ自身も動かない。VM だけを残すと、C++ 版の構文解析も残すことになる。
- セルフホストの段階では VM を移さない。今の VM は、切り替え（#331）まで C++ 版で使える。
- `dorothy <file>` にも clang が必要になる。切り替えるリリースの説明と README に書く。

### 6.3 メモリ

**構文木は子への強い参照だけにし、解放は ARC に任せる。** C++ 版の構文木は親を指さず、型の表も名前で引くので、循環はできない。`weak` は、後で親への参照が必要になった時に使う。長い列は `Array` で持ち、`class` の連結にはしない（4.1）。

### 6.4 速度とメモリの目標

**同じ入力で、検証を除いた C++ 版（`-O2`）の時間とメモリの 2 倍以内とする。** 検証器は状態のコピーが多いので、3 倍以内とする。4.1 の測定から、届く見込みがある。

字句解析（#309）で最初に確かめ、目標を満たしたので続ける。Munchkin を 40 回つなげたファイル（7.3 MB、約 141 万トークン）の `--emit-tokens` の結果で、時間は中央の値である。

| 測ったもの | C++ 版（`-O2`） | Dorothy 版（`clang -O2`） | 比 |
|---|---|---|---|
| Linux: 時間 | 1.34 秒 | 0.81 秒 | 0.60 倍 |
| Linux: 字句解析だけの時間 | 0.76 秒 | 0.13 秒 | 0.17 倍 |
| Linux: メモリ | 281 MB | 189 MB | 0.67 倍 |
| Windows: 時間 | 1.11 秒 | 1.14 秒 | 1.03 倍 |
| Windows: メモリ | 278 MB | 206 MB | 0.74 倍 |

C++ 版は、予約語と記号を 1 つずつ順に試し、トークンごとにファイルの名前をコピーする。Dorothy 版は最初の文字で分け、予約語を `StringMap` で引き、ファイルの名前を共有する。差の多くはこの作りの違いによると考えられ（分けては測っていない）、言語の速さの違いを表すものではない。

構文解析（#310）も目標を満たした。`class` をまだ読めないので、Munchkin の 292 個のメソッドを関数に直して 40 回つなげたファイル（7.3 MB、約 134 万トークン）で、`--emit-ast` の結果を測った。字句解析と木の出力を含む。

| 測ったもの | C++ 版（`-O2`） | Dorothy 版（`clang -O2`） | 比 |
|---|---|---|---|
| Linux: 時間 | 1.06 秒 | 0.45 秒 | 0.42 倍 |
| Linux: メモリ | 387 MB | 238 MB | 0.62 倍 |
| Windows: 時間 | 0.97 秒 | 0.61 秒 | 0.63 倍 |
| Windows: メモリ | 383 MB | 253 MB | 0.66 倍 |

`class` や `import` を含む構文解析の全体（#311）も目標を満たした。Munchkin（`frameworks/munchkin/check.dorothy`、`import` するファイルと `spec` を含む）をそのまま 41 回読んだ結果と、型と関数の名前を変えて 20 個並べたプログラムを 7 回読んだ結果である。

| 測ったもの | C++ 版（`-O2`） | Dorothy 版（`clang -O2`） | 比 |
|---|---|---|---|
| Linux: そのまま | 55 ミリ秒、25 MB | 20 ミリ秒、15 MB | 0.37 倍、0.59 倍 |
| Linux: 20 個 | 1.34 秒、223 MB | 0.54 秒、175 MB | 0.41 倍、0.78 倍 |
| Windows: そのまま | 78 ミリ秒、26 MB | 39 ミリ秒、14 MB | 0.50 倍、0.55 倍 |
| Windows: 20 個 | 1.20 秒、223 MB | 0.60 秒、197 MB | 0.50 倍、0.88 倍 |

名前と型の検査（#312）までの全体も目標を満たした。C++ 版は、`src/null_safety.cpp` の検査が終わったところで止まるようにしたものを使い、両方から、C ヘッダーを読む時間（0.5 秒から 0.9 秒）を引いた。ヘッダーを読む時間は、同じ `import` だけのプログラムで測った。時間は中央の値である。C++ 版の時間には、Dorothy 版にまだない null の状態の検査（#313）が入る。

| 測ったもの | C++ 版（`-O2`） | Dorothy 版（`clang -O2`） | 比 |
|---|---|---|---|
| Linux: Munchkin | 202 ミリ秒 | 59 ミリ秒 | 0.29 倍 |
| Linux: 20 個 | 2.68 秒、255 MB | 0.59 秒、170 MB | 0.22 倍、0.67 倍 |
| Windows: Munchkin | 173 ミリ秒、27 MB | 68 ミリ秒、15 MB | 0.39 倍、0.57 倍 |
| Windows: 20 個 | 2.26 秒、262 MB | 0.65 秒、177 MB | 0.29 倍、0.67 倍 |

Linux の Munchkin のメモリは、ヘッダーを読む clang の 102 MB が最大になるので、比べられない。

null 安全性の検査（#313）を加えても、C++ 版より速い。両方を `--emit-code-facts` で動かし、3 回の最短を測った。Linux での値で、C ヘッダーを読む時間を含む。

| 測ったもの | C++ 版（`-O2`） | Dorothy 版（`clang -O2`） | 比 |
|---|---|---|---|
| 400 個の変数と、入れ子の `if` が並ぶ 1 つの関数 | 189 ミリ秒、11 MB | 13 ミリ秒、11 MB | 0.07 倍、1.00 倍 |
| 小さな関数 2,000 個 | 1.61 秒、307 MB | 0.83 秒、187 MB | 0.52 倍、0.61 倍 |
| `selfhost/main.dorothy` | 267 ミリ秒 | 129 ミリ秒 | 0.48 倍 |
| `frameworks/munchkin/munchkin.dorothy` | 448 ミリ秒 | 380 ミリ秒 | 0.85 倍 |
LLVM IR の生成（#315）までの全体も目標を満たした。`class` をまだ使えないので、関数、数、文字列、ポインタだけのプログラムを乱数で 2,000 個作り、名前を変えて 1 つにつなげた（2.0 MB、関数 6,812 個、IR は 25.8 MB で、両方同じ）。時間は 7 回の中央の値である。

| 測ったもの | C++ 版（`-O2`） | Dorothy 版（`clang -O2`） | 比 |
|---|---|---|---|
| Linux | 4.82 秒、219 MB | 0.92 秒、129 MB | 0.19 倍、0.59 倍 |
| Windows | 4.05 秒、287 MB | 0.96 秒、139 MB | 0.24 倍、0.48 倍 |

配列と `struct`（#316）を加えても目標を満たす。同じ方法で、`struct`、`Array<T>`、固定長配列も使うプログラムを乱数で 1,200 個作ってつなげた（2.7 MB、関数 6,448 個、IR は 41.2 MB で、両方同じ）。

| 測ったもの | C++ 版（`-O2`） | Dorothy 版（`clang -O2`） | 比 |
|---|---|---|---|
| Linux | 4.41 秒、307 MB | 1.34 秒、189 MB | 0.30 倍、0.62 倍 |
| Windows | 7.24 秒、431 MB | 2.80 秒、214 MB | 0.39 倍、0.50 倍 |

`class` と `trait`（#317）を加えても目標を満たす。同じ方法で、それらも使うプログラムを乱数で 500 個作ってつなげた（1.8 MB、関数とメソッド 3,402 個、IR は 61.9 MB で、両方同じ）。時間は 5 回の中央の値である。

| 測ったもの | C++ 版（`-O2`） | Dorothy 版 | 比 |
|---|---|---|---|
| Linux（`clang -O2`） | 1.60 秒、313 MB | 1.57 秒、196 MB | 0.98 倍、0.63 倍 |
| Windows（`clang -O1`） | 1.96 秒、429 MB | 2.12 秒、204 MB | 1.08 倍、0.48 倍 |
| Linux: `selfhost/main.dorothy`（C ヘッダーを読む時間を含む） | 0.37 秒 | 0.31 秒 | 0.84 倍 |

自分自身のコンパイル（#318）も目標を満たす。`selfhost/bootstrap.sh`（6.7）の値で、入力はコンパイラ本体である（IR は Linux で 8.6 MB、両方同じ）。Linux の値は、C ヘッダーを読む clang の時間とメモリを含まない。Windows の時間は含む。

| 測ったもの | C++ 版（`-O2`） | 第 1 世代（`clang -O2`） | 比 |
|---|---|---|---|
| Linux: `selfhost/main.dorothy`、5 回の最短 | 0.32 秒、60 MB | 0.24 秒、40 MB | 0.75 倍、0.66 倍 |
| Windows: `selfhost/main_windows.dorothy`、7 回の中央 | 0.77 秒、76 MB | 0.65 秒、52 MB | 0.85 倍、0.68 倍 |

証明器（#322）は、プログラムの検証条件に答える時間で測った。条件の読み込みは比べるためだけの処理なので、読み込みだけをする版の時間を引いた。Linux での 5 回の最短である。

| 検証条件 | C++ 版（`-O2`） | Dorothy 版（`clang -O2`） | 比 |
|---|---|---|---|
| `frameworks/munchkin/munchkin.dorothy` | 1.30 秒 | 1.84 秒 | 1.41 倍 |
| `example/glinda_3d_bench.dorothy` | 0.43 秒 | 0.69 秒 | 1.61 倍 |
| `example/breakout.dorothy` | 0.10 秒 | 0.15 秒 | 1.45 倍 |

メモリの最大値は、どれも両方 11 MB である。Dorothy 版の時間の約 3 割は、小さな配列とオブジェクトの確保と解放が占める。

この測定の後、配列の実行時関数を速くした（#358）。空の配列は最初の `push` まで要素の領域を確保せず、`null` の検査、`push`、`length`、`[i]` の読み書きは、呼び出した場所に展開する。同じ証明器で、確保の回数は 13% から 15%、時間は `clang -O2` で 2% から 7%、最適化なしで 20% から 28% 減った。構文解析は、それぞれ 2% と 18% である。

検証器（#323）も目標を満たす。まだ調べない関数があると比べられないので、ループ、`forall`、再帰のある関数を同じところであきらめるように変えた C++ 版と比べた。Windows での 3 回の最短で、`--emit-summary` の時間から、検証の前までの時間（`--emit-code-facts`）を引いた。Z3 は使わない。メモリは、プロセス全体の最大値である。「ループなし」は、`while` と `for` を `if` に置き換えたもので、ほとんどの関数を最後まで調べる。

| プログラム | C++ 版（`-O2`） | Dorothy 版（`clang -O2`） | 比 |
|---|---|---|---|
| `selfhost/verifier.dorothy` | 2.54 秒、87 MB | 3.67 秒、72 MB | 1.44 倍、0.84 倍 |
| `selfhost/parser.dorothy`、ループなし | 2.78 秒、61 MB | 3.60 秒、40 MB | 1.29 倍、0.66 倍 |
| `frameworks/munchkin/munchkin.dorothy`、ループなし | 0.96 秒、39 MB | 1.18 秒、26 MB | 1.23 倍、0.67 倍 |
| `selfhost/verify_fields.dorothy`、ループなし（1 回。`--emit-summary` の全体） | 31.1 秒、192 MB | 49.9 秒、146 MB | 1.60 倍、0.76 倍 |
| `example/breakout_demo.dorothy` | 0.69 秒、38 MB | 0.73 秒、25 MB | 1.06 倍、0.66 倍 |

開発中のビルドの待ち時間は、別の問題である。`--no-verify`（[spec 仕様書](spec-block.md) の 4.8）で検証を省き、CI では必ず `dorothy check` を動かす。

### 6.5 既存のテスト

**プログラムと期待する結果をファイルに分け、CLI を通して両版で動かす。** ファイルの形と動かし方は [言語の動作のテスト](language-tests.md) に書く。#327 の前の GoogleTest は 984 件あった。

- 言語の動作の 438 件のうち 426 件を、`tests/language/` に移した（#327）。C++ に残した 12 件と理由は、[言語の動作のテスト](language-tests.md) の 5 にある。
- `spec` と検証の 283 件のうち 275 件も、同じ形で移した（#328）。再帰も移したら（#324）、`--stage verify` で動かす。
- 部品の API を直接試すファイル（`gtest_lexer`、`gtest_parser`、`gtest_typechecker`、`gtest_code`、`gtest_condition`、`gtest_settings`、`gtest_z3`、`gtest_z3_prover`）は 179 件である。そのままは移さず、出力の比較（#308）と `selfhost/` の example で補う。
- Dorothy 版は、この言語のテストをビルドして動かす（`--stage run`、#315、#316、#317、#320）。すべてが期待どおりに動く。
- Dorothy 版がまだ対応していない機能は、`is not supported yet` で終わるエラーにし、「未対応」と数える。成功には含めない。

### 6.6 C++ 版と比べる方法

トークン、構文木、診断、IR を、工程ごとに `selfhost/compare.sh` で比べる（#308）。使い方と出力の形は [C++ 版と Dorothy 版の比べ方](selfhost-compare.md) に書く。IR は、一時的な名前の番号と出力の順序もそろえ、文字列として一致させる。検証器は、証明器に渡す条件、契約の集計、普通のビルドの IR と警告の 3 つで比べる。

### 6.7 自分自身のコンパイル（#318）

`sh selfhost/bootstrap.sh dist/dorothy` は、C++ 版で第 1 世代を、第 1 世代で第 2 世代をビルドし、次のことを確かめる。CI では、Linux、macOS、Windows の 3 つのジョブ（`Bootstrap`）で動く。

| 確かめること | 方法 |
|---|---|
| C++ 版と第 1 世代が、コンパイラ本体から同じ IR を出力する | 第 1 世代と第 2 世代の、ビルドに使った IR を比べる |
| 第 1 世代と第 2 世代が、同じ IR とエラーを出力する | `selfhost/` のすべてのプログラムを `compare.sh --stage ir` で比べる |
| 第 1 世代の時間とメモリが、C++ 版の 2 倍以内である | コンパイラ本体で 5 回測り、最短を比べる |

- **第 2 世代は、最適化せずに（`-O0`）ビルドする。** 2 つの世代を作る IR は同じなので、同じ設定では同じ実行ファイルになり、比べても何も分からない。設定を変えると、clang の最適化で動作が変わる誤りも見つかる。
- **時間とメモリは、clang を除いて測る。** どちらの版も、C ヘッダーを読むために clang を動かす。clang は、コンパイラ本体より多くのメモリを使うので、そのまま測ると差が見えない。そこで、clang の出力を 1 度だけ保存し、それを返すスクリプトを `PATH` の先頭に置く。Windows ではスクリプトを実行ファイルの代わりにできないので、時間は clang を含み、メモリは測らない。
- C++ 版は `-O2` でビルドして渡す。最適化しないと、Dorothy 版がいつも速く見える。

Dorothy 版は、C++ 版と同じコマンドとオプションを受け取る。まだできないのは、再帰のある関数の証明（#324）だけである。ビルドでは、そのような関数の契約を実行時に検査する。`check` は、`is not supported yet` のエラーで終わる（5.17）。

```sh
dist/dorothy-selfhost main.dorothy          # ビルドして動かす
dist/dorothy-selfhost -t linux main.dorothy # 実行ファイルを作る
dist/dorothy-selfhost check main.dorothy
```

### 6.8 リリースのビルド（#331）

`sh selfhost/release.sh --version 0.0.11 dist/dorothy` は、リリースする実行ファイルを 1 つ作る。動かした OS に合わせて、`dist/` に `dorothy-linux`、`dorothy-macos`、`dorothy-windows.exe` のどれかを書く。**今のリリースは、まだ C++ 版を配る。** CI の `Bootstrap` と `Release build` のジョブが、3 つの OS でこのスクリプトを試す。

1. 渡したコンパイラ（C++ 版か、前のリリース）で、第 1 世代をビルドする。
2. 第 1 世代で、第 2 世代をビルドする。これを配る。
3. 第 2 世代で、もう一度 IR を出力する。第 2 世代を作った IR と同じでなければ、失敗にする。

- `bootstrap.sh`（6.7）は C++ 版と比べるためのもので、`release.sh` は配るためのものである。`release.sh` は、第 1 世代の IR が第 2 世代と違ってもよい。前のリリースは、今と違う IR を出力することがあるためである。
- 第 1 世代と第 2 世代は、違う最適化の設定でビルドする。理由は 6.7 と同じである。
- 版は、`version.dorothy` の写しに書く。リポジトリのファイルは変えない。
- `release.yml` は C++ 版を最適化せずにビルドしているので、`release.sh` も普段は `-O0` を使う。`--optimize 2` を付けると、検証の多いプログラムで 1.3 倍から 1.5 倍速くなる（移している途中の検証器を、Windows で測った）。第 1 世代がもう一方の設定になるので、ビルドの時間はほとんど変わらない。
- `selfhost/` は `--no-verify --no-contracts` でビルドする。証明は、CI の `dorothy check` が行う。

**Windows の実行ファイルは、Windows の MSYS2（UCRT64）でビルドする。** 今の `release.yml` は Ubuntu の MinGW-w64 でビルドしていて、その実行ファイルは古い `msvcrt.dll` を使う。Dorothy 版を `msvcrt.dll` とリンクして試すと、次の 2 つが動かなかった。

- `fopen` の `"wx"`（同じ名前のファイルがあれば失敗する）を使えない。C ヘッダーを読むための一時ファイルを作れず、C 関数の宣言が IR から抜ける。
- `setlocale(LC_CTYPE, ".UTF-8")` を使えない。パスは UTF-8 で持つ（5.7）ので、日本語を含むファイルを開けない。

UCRT は Windows 10 からの標準の部品で、DLL を配る必要はない。CI がテストしている環境とも同じになる。

#### 最初に使える版

**v0.0.11 から使える。** v0.0.10 は使えない。今の `selfhost/` をエラーなしにコンパイルするが、できた第 1 世代が、正しいプログラムを型のエラーにする。`string` を返す呼び出しどうしを、内容ではなくアドレスで比べるためである（#334）。v0.0.10 に足りないのはこの修正だけで、v0.0.11 には入っている。`release.sh` は `--no-verify` も使い、これも v0.0.11 からある（#329）。

公開した v0.0.11 の Windows の実行ファイルで、第 1 世代から第 3 世代までのビルドと、IR の一致を確かめた。Linux は、同じソースからビルドした実行ファイルで確かめた。Linux と macOS の公開した実行ファイルは、CI が確かめる。

**前のリリースから始められないときは、C++ 版をビルドして `release.sh` に渡せばよい。** CI の `Bootstrap` のジョブが、3 つの OS でこの方法も試す。渡したコンパイラは第 1 世代を作るだけなので、どちらから始めても、配る実行ファイルは同じになる。Linux で、v0.0.11、今の C++ 版、Dorothy 版のどれから始めても、1 バイトも違わなかった。

## 7. 段階と依存関係

```mermaid
flowchart LR
    M301["#301 表"] --> L309
    L307["#307 部品"] --> L309["#309 字句解析"]
    C308["#308 比較"] --> L309
    L309 --> P310["#310 構文 1"] --> P311["#311 構文 2"] --> N312["#312 名前・型"]
    N312 --> Z313["#313 null 安全性"] --> S318["#318 自分をコンパイル"]
    L307 --> H314["#314 C ヘッダー"]
    M301 --> H314
    N312 --> G315["#315 IR 1"]
    H314 --> G315 --> G316["#316 IR 2"] --> G317["#317 IR 3"] --> S318
    S318 --> E319["#319 spec・設定"]
    L307 --> V322["#322 証明器"]
    C308 --> V322
    M301 --> V322
    E319 --> E320["#320 契約"] --> V323["#323 検証器 1"] --> V324["#324 検証器 2"] --> I326["#326 check・lint・CLI"]
    V322 --> E320
    V322 --> F321["#321 flow・relation"] --> I326
    E319 --> F321
    V322 --> Z325["#325 Z3"] --> I326
    C308 --> T327["#327 テスト 1"] --> T328["#328 テスト 2"] --> W331["#331 切り替え"]
    I326 --> W331
```

- 最初に始められるのは、#307、#308、#301 である。その後は、#314、#322、#327 を、字句解析や構文解析と並行して進められる。
- #318 で、Dorothy 版が自分自身をコンパイルできるようになった。ここまでが #293 の中心になる。
- ユーザーの判断が必要だった #329（検証を省くオプション）と #330（VM と C++ 版）は、決定した。

## 8. 規模とリスク

条件演算子やラムダ式を書き下す分と `spec` を加えると、Dorothy 版は 3 万 5 千から 4 万 5 千行になると見込む。VM は含まない。測定ではなく見積もりである。

| リスク | 対策 |
|---|---|
| 検証の時間が延び、開発が遅くなる | ビルドでは `--no-verify` を使う。長い関数を分ける。CI の `check` は、ほかのジョブと分ける |
| 検証器の移植で、例外と状態のコピーの違いから診断が変わる | 仕事の量の数え方をそろえ、実際の検証条件で比べる（#322 から #324） |
| 移す間に C++ 版が変わり、2 つを直すことになる | 移した工程の変更は両方に入れ、CI で比べる。言語の変更は、できるだけ切り替えの後にする |
| Windows のプロセスとパスの違い | OS ごとのファイルに集め、#318 から CI で確かめる |
| コンパイラの不具合に当たる | 今回も 1 件見つかった（#306）。C++ 版で直し、`selfhost/` に回避のコードを残さない |
