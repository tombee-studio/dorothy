# C++ 版と Dorothy 版の比べ方

- 対象: セルフホスト（#293）で移した工程を、C++ 版と比べるときの出力の形と道具（#308）
- 方針の全体: [セルフホストの調査と方針](selfhost.md)

## 1. 使い方

リポジトリの一番上のフォルダーで動かす。

```sh
sh selfhost/compare.sh dist/dorothy dist/dorothy-selfhost                        # すべて
sh selfhost/compare.sh --stage tokens dist/dorothy dist/lexer                    # 工程を選ぶ
sh selfhost/compare.sh --stage ast dist/dorothy dist/parser example/primes.dorothy selfhost/programs
```

今の Dorothy 版は `--emit-tokens`（#309）、`--emit-ast`（#310、#311）、`--emit-c-functions`（#314）、`--emit-code-facts`（#313）、`--emit-llvm`（#312、#313、#315、#316、#317）、`--emit-conditions` と `--emit-summary`（#323）を受け取る。次のようにビルドして比べる。Windows では `selfhost/main_windows.dorothy` を使う。

```sh
dist/dorothy --no-verify --emit-llvm selfhost/main.dorothy > main.ll
clang -O2 -Wno-override-module main.ll -o dist/dorothy-selfhost -lm
sh selfhost/compare.sh --stage tokens dist/dorothy dist/dorothy-selfhost
```

`spec` と `example` の誤りは、`errors`、`code-facts`、`ir` で比べる（#319）。契約の実行時の検査は `contracts` で比べる（#320）。検証器は `conditions`、`summary`、`verify` で比べる（#323）。ループ、`forall`、再帰のあるプログラムは未対応になる（#324）。`spec flow` と `spec relation` の照合（#321）の結果は、`errors` から `contracts` までのどの工程にも出る。図は `tests/language_test.sh --stage commands` で比べる。

`sh tests/selfhost_test.sh dist/dorothy` は、`selfhost/` の `dorothy check`、このビルド、移した工程の比較、期待する結果を書いたテスト（[言語の動作のテスト](language-tests.md)）を行う。CI でも Linux と Windows で動く。工程を移したら、このスクリプトに `--stage` を加える。時間がかかるので、`dorothy check` と比較を同時に動かす。同時に動かすのは 2 つまでにする。Linux の CI では、証明器の `dorothy check` と残りを別のジョブで動かす。割り当ては `tests/shard.sh` に書く。

2 つの世代の Dorothy 版を比べて、自分自身をコンパイルできることを確かめるのは、`selfhost/bootstrap.sh` である（[方針](selfhost.md) の 6.7）。

1 つ目のコンパイラを基準に、プログラムごとの標準出力、標準エラー、終了コードを比べる。違えば、最初に違う行を示す。

```
DIFFERENT: ast example/primes.dorothy
  standard output:
  line 12
    reference:       name 5:12 i
    other:           name 5:13 i
ast: 1 program, 1 different
  reference: 0.01 s, 5.1 MB
  other:     0.01 s, 6.0 MB
```

- 終了コードは、すべて同じなら 0、違いがあれば 1、呼び出し方の誤りなら 2、違いはないが未対応があれば 3。
- ファイルやフォルダーを指定しなければ、`example`、`frameworks`、`selfhost` の全部を比べる。`selfhost/programs` には、誤りのあるプログラムと、ほかで使わない書き方のプログラムがある。工程を移すときに足りないものがあれば、ここに加える。
- Linux、macOS、Windows の Git Bash で動く。位置とパスの書き方は OS で変わるので、比べるのは同じ OS で動かした結果どうしにする。
- 2 つとも 1 より大きい終了コードで終わったときは、異常終了とみなして失敗にする。最初に小さなプログラムを渡し、指定した工程に対応していないコンパイラも失敗にする。どちらも、同じ誤りどうしを一致と数えないためである。
- 2 つ目のコンパイラが `is not supported yet` で終わるエラーを出したプログラムは、「未対応」（`unsupported`）と数え、一致に含めない。基準のコンパイラがそのプログラムの誤りを見つけたときは、`UNSUPPORTED:` の行と、見つけたエラーを表示する。まだ移していないエラーが、これで分かる。
- `--missing <正規表現>` を付けると、基準のコンパイラがそれに合うエラーや警告を出し、2 つ目が残りだけを出すプログラムも「未対応」と数える。たとえば、ある名前のエラーをまだ移していないときは、`--missing "[[](flow|relation)[.]"` のように付ける。
- `--keep <フォルダー>` を付けると、両方の出力と、プログラムごとの時間とメモリ（`times.txt`、タブ区切り）を残す。

### 時間とメモリ

工程ごとに、時間の合計と、メモリの最大値の中で一番大きいものを表示する。

| 環境 | 時間 | メモリ |
|---|---|---|
| Linux（`/usr/bin/time` がある。Ubuntu では `time` パッケージ） | ○ | ○ |
| macOS | ○ | ○ |
| Git Bash、`/usr/bin/time` のない bash | ○ | 測らない |

時間にはプロセスの起動も入り、Linux と macOS では 0.01 秒の単位になる。「2 倍以内」のような判断には、処理に 1 秒ほどかかる大きなファイルを使う。

## 2. 工程

Dorothy 版も、比べる工程のオプションを C++ 版と同じ名前で受け取る。`--emit-tokens`、`--emit-ast`、`--emit-code-facts`、`--emit-c-functions`、`--emit-conditions`、`--emit-summary`、`--prove-conditions`、`--emit-smt`、`--ask-z3` は開発用で、`--help` には載せない。

| `--stage` | 渡すオプション | 比べるもの | 主に使う issue |
|---|---|---|---|
| `tokens` | `--emit-tokens` | トークン、字句のエラー | #309 |
| `ast` | `--emit-ast` | 構文木と型の表、構文のエラー | #310、#311 |
| `errors` | `--no-verify --no-contracts --emit-llvm` | 標準エラーと終了コードだけ | #312、#313、#319 |
| `code-facts` | `--no-verify --no-contracts --emit-code-facts` | 型、関数、フィールドの使い方の記録（8 章）と、`errors` で比べるもの | #313、#319、#320 |
| `ir` | `--no-verify --no-contracts --emit-llvm` | 上に加えて LLVM IR | #315 から #318 |
| `contracts` | `--no-verify --emit-llvm` | `ir` に加えて、契約の実行時の検査。検証をしないので、すべての節を検査する | #320 |
| `c-functions` | `--emit-c-functions`（と `-t`） | C ヘッダーの関数の表 | #314 |
| `conditions` | `--emit-conditions` | 検証器が証明器に渡す検証条件 | #323、#324 |
| `summary` | `--emit-summary` | 契約の集計（`dorothy check --json` の最後の行と同じ）と、検証のエラーと警告 | #323、#324 |
| `verify` | `--emit-llvm` | 普通のビルドの IR と警告。証明した節は実行時に検査しない | #323、#324 |
| `proofs` | `--prove-conditions` | 検証条件に対する、内蔵の証明器の答え | #322 |
| `smt` | `--emit-smt` | 検証条件について、Z3 に渡す文 | #325 |
| `z3` | `--ask-z3` | 検証条件に対する、Z3 も使った答え | #325 |

- 指定しなければ、`tokens`、`ast`、`ir` を比べる。`errors` で比べるものは、`ir` に含まれる。
- `c-functions` は、プログラムではなく、指定したプログラムが `import` する C ヘッダーを 1 つずつ比べる。それぞれ、`-t` なしと、`-t linux`、`-t win`、`-t macos` の 4 回である。関数が 1 つも見つからなければ、そのヘッダーがないとみなして `SKIPPED` と表示し、失敗にはしない。`clang` が要る。
- `proofs`、`smt`、`z3` は、プログラムごとに、基準のコンパイラの `--emit-conditions` で検証条件を作り、両方に同じ条件を渡す。条件が 1 つもないプログラムは数えない。名前が `.dorothy` で終わらないファイルを指定すると、それ自体を検証条件とみなす。
- `smt` に Z3 は要らない。`z3` では、両方が同じ Z3 を探して使う（[Z3 の仕様書](z3.md) の 2 章）。見つからなくても失敗にはせず、どちらも内蔵の証明器だけの答えになるので、最後の行を確かめる。
- `summary` と `verify` は、見つかった Z3 も使う。Z3 の有無で結果が変わらないように、`DOROTHY_Z3=off` を付けて比べる。`conditions` は Z3 を使わない。
- `verify` では、まだ移していない検証があっても、2 つ目のコンパイラはエラーで終わらない。違いがあったときは `--emit-summary` も動かし、それが `is not supported yet` で終われば「未対応」と数える。
- `.spec.dorothy` のファイルを直接渡すのは `tokens` だけである。
- `errors` では標準出力を見ないので、IR を出力しない段階の Dorothy 版でも使える。
- `--no-contracts` の IR は、検証の結果に左右されない。`--no-verify` を外しても、変わるのは標準エラーの警告だけで、IR は変わらないことを、すべての対象で確かめた。

## 3. 共通の決まり

- 出力は 1 行に 1 つで、項目は空白 1 つで区切る。ポインタの値や、実行のたびに変わるものは書かない。
- **エラー**: 標準出力には何も書かない。標準エラーに `error: ` と文（位置を含む）を書き、終了コード 1 で終わる。途中までのトークンや木は出力しない。
- **文字列**: `"` で囲む。表示できる ASCII の文字（32 から 126）はそのまま書き、`"`、`\` とそのほかのバイトは、`\` と 16 進数の大文字 2 桁にする。`\0` は `\00`、改行は `\0A`、「あ」は `\E3\81\82` になる。LLVM IR の文字列と同じ規則なので、Dorothy 版でも 1 つの関数で足りる。
- **実数**: C の `snprintf` の `%.17g` で書く。`2.0` は `2`、`0.1` は `0.10000000000000001` になる。
- **位置**: `行:桁`。どちらも 1 から始まり、桁はバイトで数える。

## 4. トークン

指定したファイルだけを読み、`import` したファイルは読まない。1 行は `行:桁 種類 [値]` である。

```
1:1 func
1:6 ID main
1:10 (
1:11 )
1:13 {
1:15 return
1:22 INT 0
1:23 ;
1:25 }
2:1 EOF
```

| 書き方 | 意味 |
|---|---|
| `ID 名前` | 名前。`spec`、`as`、`any` などの、場所によって意味を持つ語も含む |
| `INT 整数` | 整数と文字リテラル。`'a'` は `INT 97` |
| `FLOAT 実数` | 実数 |
| `STRING "文字列"` | 文字列。エスケープを処理した後の値 |
| `EOF` | ファイルの終わり。必ず最後の 1 行になる |
| 小文字の語 | 予約語。`String` は `string` と同じ種類なので、`string` になる |
| 記号 | 演算子と区切りの記号 |

## 5. 構文木

### 5.1 どの時点の木を出力するか

**構文解析の直後で、名前や型の検査の前の木を出力する。** `impl` のメソッドと、trait の既定のメソッドを型に割り当てた後である。

- #310 と #311 は、構文解析だけを移す。検査が木に加えるもの（省略した型、配列の要素の型、ポインタの計算の種類、契約の検査）が混ざると、検査を移すまで一致しない。
- `impl` の割り当ては、`src/parser.cpp` の処理で、#311 の範囲に入る。`impl.*` のエラーもここで見つかる。
- #312 の入力はこの木なので、`ast` が一致していれば、`errors` の違いは検査の違いである。検査が求めた型の違いは、エラーの文と、IR に現れる。検査の後の木は出力しない。

次のものは出力しない。

- `spec`、契約、`example`。`.spec.dorothy` にだけある型も除く。`spec` の誤りは `errors` で比べる（#319）。`spec flow` と `spec relation` だけは構文解析の途中で読むので、その誤りは `ast` でも報告される。
- 検証のメッセージに使う、式の原文。

### 5.2 行の形

1 つの節が 1 行で、子は空白 2 つ分深く書く。1 行は `種類 位置 [名前など] [型]` で、木が位置を持たない節の位置は `-` になる。型は空白を含むことがあるので、必ず行の最後に置く。

```
class example/trait_demo.dorothy:5:7 Square
  impl example/trait_demo.dorothy:24:6 Shape
  field - side int
  constructor -
    param - side int
    block -
      expr 7:30
        assign -
          member - side
            this -
          name 7:42 side
```

型、関数、メソッドなど、ファイルの中で宣言したものの位置には、エラーの文と同じ書き方でファイルの名前を付ける。その中の節は、`行:桁` だけにする。

全体の順序は、次のとおりである。

1. `struct`。名前のバイト順（`StringMap` の `sorted()` と同じ）
2. `class` と `trait`。同じく名前のバイト順
3. 関数と `import`。プログラムの順で、`import` した Dorothy のファイルの中身は、その `import` の場所に入る。`struct` のメソッドは最後に続く

### 5.3 宣言

| 行 | 子 |
|---|---|
| `struct 位置 名前` | `impl`、`field`、`constructor`、`method`（名前のバイト順） |
| `class 位置 名前` | `impl`、`field` か `weak-field`、`constructor`、`method`（vtable の順）、`no-method` |
| `trait 位置 名前` | `method`（vtable の順。本体はない）、`no-method`、`default` |
| `impl 位置 trait名` | 実装した trait。位置は `impl` に書いた trait の名前 |
| `field - 名前 型`、`weak-field - 名前 型` | |
| `constructor -` | 引数と本体 |
| `method 位置 名前 trait名 戻り値の型` | 引数と本体。trait のメソッドでなければ、trait名は `-` |
| `no-method -` | vtable の空き。実装していない trait のメソッドの場所 |
| `default 位置 名前 - 戻り値の型` | trait の既定のメソッドの引数と本体 |
| `func 位置 名前 戻り値の型` | 引数と本体 |
| `struct-method 位置 型名.名前` | `struct` のメソッドの順序だけを表す。中身は `struct` にある |
| `import 位置 名前` | `import 名前;` で使う外部の関数 |
| `include - "ヘッダー"` | C ヘッダー |
| `param - 名前 型`、`let-param - 名前 型` | 引数。`let` を付けたものは `let-param` |

- 戻り値の型を省略すると `-` になる。
- 型は `int`、`string?`、`Array<any Shape>`、`pointer<char>`、`int[3]` のように書く。`T[]` は `Array<T>` にする。`pointer` は必ず null になれるので、`?` を付けない。
- 型を省略した変数は、初期値の形から構文解析で決まるものだけ型を書き、ほかは `auto` にする。配列リテラルで要素の型が決まっていなければ `Array` になる。

### 5.4 文

| 行 | 子 |
|---|---|
| `block 位置` | 文 |
| `var 位置 名前 型`、`let 位置 名前 型` | 初期値の式。固定長の配列では `values -` の下に値が並ぶ。初期値がなければ、子もない |
| `expr 位置` | 式 |
| `return 位置` | 式 |
| `if 位置` | 条件、真の文、（あれば）偽の文。文が波括弧のない変数の宣言なら、それを入れた `block` になる（`while`、`for` も同じ） |
| `while 位置` | 条件、本体 |
| `for 位置` | 最初の式、条件、次の式、本体 |

構文解析が補う初期値も書く。`var a: int[];` の初期値は `array -`、`var b: Box?;` の初期値は `null -` である。

### 5.5 式

| 行 | 子 |
|---|---|
| `int - 整数`、`float - 実数`、`string - "文字列"`、`null -`、`pointer.null -`、`this -` | |
| `name 位置 名前` | |
| `state 位置 flow名.状態名` | |
| `assign -` | 左辺、右辺 |
| `add`、`sub`、`mul`、`div`、`mod` と演算子の位置 | 左、右 |
| `neg 位置` | 単項の `-`。`0 - x` と同じ木で持つので、子は `int - 0` と式になる。整数では `0 - x` と同じだが、実数では符号を変える |
| `eq -`、`ne -`、`lt -`、`le -`、`gt -`、`ge -`、`and -`、`or -` | 左、右 |
| `not -` | 式 |
| `implies -` | `a ==> b` は `!a \|\| b` として持つので、`not -` と `b` |
| `address -`、`deref -` | 式（`&x` と `*x`） |
| `index 位置` | 配列、添字。位置は `[` |
| `member - 名前` | オブジェクト |
| `as - class名` | 式 |
| `array -` | 要素 |
| `call 位置 名前` | 引数 |
| `call-method 位置 名前` | オブジェクト、引数。位置はメソッドの名前 |
| `new-class 位置 名前`、`new-struct 位置 名前` | 引数。`Point(x=1)` の `x=1` は `assign -` |

## 6. C ヘッダーの関数

`--emit-c-functions [-t <対象>] <ヘッダー>` は、プログラムの代わりに `stdio.h` や `./own.h` のような、`import` に書く名前を受け取る。1 行は `名前 [unsigned] 戻り値の型 引数の型... [...]` で、名前のバイト順に並ぶ。

```
abs i32 i32
fabsl x86_fp80 x86_fp80
printf i32 ptr ...
strlen unsigned i64 ptr
```

- 型は LLVM の型である。`long` と `long double` は、対象によって変わる。
- `unsigned` は、戻り値が符号なしの整数であることを表す。引数の符号は持たない。
- 最後の `...` は、可変長引数である。
- `_` で始まる名前は出力しない。
- ヘッダーが読めなくても終了コードは 0 で、読めた分だけを出力する。`-t` を付けたときは、標準エラーに警告も書く。

## 7. 検証条件

検証条件の意味は [検証条件の仕様書](verification-conditions.md) にある。ここでは、その書き方だけを決める。

- `--emit-conditions <プログラム>` は、プログラムを検証しながら、証明器に渡した条件を順に出力する。ビルドはしない。標準エラーには、いつもと同じ警告やエラーを書く。エラーで終わっても、それまでの条件は出力に残る。
- `--prove-conditions <ファイル>` は、その形のファイルを読んで、条件ごとの答えを出力する。
- どちらも内蔵の証明器だけを使う。Z3 を使うと、条件がコンピュータごとに変わるためである。
- `--emit-smt <ファイル>` と `--ask-z3 <ファイル>` も同じ形のファイルを読む。出力は 7.4 にある。

### 7.1 条件

`condition` か `rows` の行から、次のその行までが 1 つの問いである。中の行の順序は、答えに影響する。

```
condition "near.dorothy:4:15" "near" "10 / values[at]"
atom -2147483648 2147483647 - -
atom -2147483648 2147483647 - - "the value of 'values[at]' is not known"
le 1,0:1
read 1 0,0:1 0 0,1:1
against-le 0,1:1
```

- **式**は `定数,番号:係数,番号:係数` と書く。番号は原子の番号で、小さい順に並ぶ。`1,0:1,2:-3` は `1 + a0 - 3 * a2` である。
- 条件に関係する原子だけを、元の順序のまま 0 から番号を付け直して書く。答えも仕事の量も変わらない。
- 理由などの文字列は、3 章の書き方で `"` で囲む。空なら書かない。

| 行 | 意味 |
|---|---|
| `condition ["位置" "対象" "原文"]` | `Condition`。文字列は、診断になる条件にだけ付く |
| `rows` | `cases` が `solve` に直接渡す行。続くのは `le` と `ne` だけで、原子の行はない |
| `atom 下限 上限 least greatest ["理由"]` | 次の番号の原子（整数）。制限がなければ `-` |
| `product 番号... ["理由"]` | 積。番号は因数 |
| `real any float ["理由"]`、`real any double` | 分からない実数。`float` は、`float` で表せるもの |
| `real integer float 式`、`real integer double 式` | 整数を実数にしたもの |
| `real constant 実数` | 定数。`nan`、`inf`、`-inf` もある |
| `real rounded a` | `a` を `float` に丸めたもの |
| `real add a b`（と `sub`、`mul`、`div`） | 計算の結果 |
| `le 式`、`ne 式` | 分かっていること。式が 0 以下、0 でない |
| `holds lt a b`、`fails lt a b`（と `eq`、`le`） | 実数の比較が成り立つ、成り立たない |
| `read メモリ 配列 添字 値`、`write メモリ 配列 添字 値` | 要素の読み書き。メモリは番号で、ほかは式 |
| `lose メモリ 配列` | 配列全体が分からなくなる |
| `universal 位置 usable 最初の番号`（か `unusable`） | 範囲のすべての数についての事実。位置は、その前に済んだ読み書きの数 |
| ` outer 番号...`、` bound 番号 下限 上限`、` case`、`  le 式`、`  ne 式`、`  read ...` | `universal` の中身。字下げして続ける |
| `against-le 式`、`against-ne 式` | 結論の否定 |
| `range 最小 最大 式` | 式がこの範囲から出るかどうか |
| `subject 番号...`、`shown 番号...`、`replaced 番号...` | `Condition` の同じ名前のもの |
| `no-example`、`ignores-universals`、`brief`、`vague "理由"`、`doubt "理由"` | 同じく |

### 7.2 答え

```
1 violated 542
  example 0:-8 1:0
  involved 0 1
  concluded unproved "the value of 'f(x)' is not known"
```

最初の行は `番号 答え 仕事の量` である。答えは `proved`、`violated`、`unproved` で、`rows` では `possible`、`impossible`、`unsure`、`too-complex` になる。仕事の量は、`solve` が調べた数の個数で、検証器が関数ごとの上限に使う。答えが同じでもこれが違えば、検証の結果が変わりうる。反例（`example`）、関係する原子（`involved`）、理由（`reason`）は、あるときだけ続く。`conclude()` が答えを変えるときは、`concluded` の行が付く。

### 7.3 証明器を比べる

```sh
dist/dorothy --no-verify --emit-llvm selfhost/prover_main.dorothy > prover.ll
clang -O2 -Wno-override-module -o dist/prover prover.ll -lm
sh selfhost/compare.sh --stage proofs dist/dorothy dist/prover
```

すべてのプログラムの条件は数 GB になり、数分かかる。

- プログラムの条件には、`universal` が出てこない。`tests/gtest_selfhost.cpp` の `ProverMatchesTheOneInCpp` が、すべての種類の行を含む条件を乱数で作って比べる。
- GoogleTest が作る条件は、環境変数 `DOROTHY_TEST_CONDITIONS` で集められる。Z3 を使うテストはこのとき失敗するが、条件は集まる。

```sh
DOROTHY_TEST_CONDITIONS=tests.txt dist/test_runner --gtest_filter='*Condition*:*Contract*:*Z3Prover*'
sh selfhost/compare.sh --stage proofs dist/dorothy dist/prover tests.txt
```

### 7.4 Z3 を使う答え

`--emit-smt` は、条件ごとに、Z3 に渡す SMT-LIB の文を出力する。Z3 は起動しない。内蔵の証明器で答えが出る条件も出力する。

```
1 atoms 0 2
(declare-const a0 Int)
(declare-const a1 Int)
...
without limits
...
```

- `atoms` の後の番号は、文の中の `a0`、`a1`、… にあたる原子である。
- 積のある条件では、先に尋ねる、`long` の範囲を書かない文が `without limits` の後に続く。
- `rows` の問いは Z3 に尋ねないので、番号だけを数えて何も出力しない。

`--ask-z3` の出力は 7.2 と同じで、Z3 が決めた答えには、最初の行の次に `  by Z3` の行が付く。最後の 2 行は、利用者に見せる Z3 の結果の文と、その JSON である。`--z3-seconds <秒>` を後ろに付けると、止まらない Z3 を待つ時間（普段は 60 秒）を変えられる。

Dorothy 版は 7.3 のプログラムを使う。Windows では `selfhost/prover_main_windows.dorothy` をビルドする（`-lm` は要らない）。

`sh tests/z3_process_test.sh dist/dorothy` は、Z3 の探し方と動かし方を C++ 版と比べる。Z3 のふりをするプログラム（`tests/fake_z3.c`）が、異常終了する、途中で止まる、終わらない、といった動作をする。時間切れの後にプロセスやファイルが残らないことも調べる。本物の Z3 があれば、それでも比べる。CI では Linux（一番古い版も）、macOS、Windows で動く。

## 8. コードがすることの記録

`--emit-code-facts` は、`spec` の検査に使う記録を、1 行に 1 つ、バイト順に出力する。同じ行は 1 度だけ出る。`example` の中も入り、場所は `example "名前"` になる。エラーがあれば、記録は出力しない。ただし、この記録を使う検査（`uses only` など）のエラーは、記録の後に出る。警告も出さない。

```
call-method Box.move box.dorothy:8:9 Point.clear
change-field Box.move box.dorothy:8:9 Box.at this Point.clear
use-type main box.dorothy:17:5 Box
write-field Box.move box.dorothy:7:9 Point.x nested
```

1 行は `種類 場所 位置 もの [this] [nested] [メソッド]` である。

| 種類 | もの |
|---|---|
| `use-type` | 使った `class`、`struct`、trait。`Array<Box>` は `Box` を使う |
| `use-function` | 呼び出した関数。C 関数も入る |
| `call-method` | 呼び出したメソッド（`型.名前`） |
| `use-field` | 読むか書いたフィールド（`型.名前`） |
| `write-field` | 書き換えたフィールド。中の配列や `struct` の値を変えたときも入る |
| `change-field` | フィールドの中の `struct` の値に、メソッドを呼び出した。最後にそのメソッドが付く |
| `impure` | 契約の中でしてはいけないこと。`creates an object` などの説明 |

- 場所は、関数の名前か `型.メソッド` である。コンストラクターとフィールドの宣言は `型.constructor` になる。
- 位置は、文の始まりである。引数、戻り値、フィールドの型では、宣言の位置になる。
- `this` は、`this` のフィールドかメソッドであることを表す。
- `nested` は、ほかのフィールドに入っている `struct` の値のフィールドであることを表す。外側のフィールドの行が別にある。

## 9. 変えるとき

- 出力の形を変えるときは、`src/syntax_dump.cpp`（C ヘッダーの関数は `src/llvm_gen.cpp` の `print_c_functions`、検証条件は `src/condition_text.cpp`、コードがすることの記録は `src/spec.cpp` の `write_code_facts`）、この文書、`tests/compare_test.sh` と、Dorothy 版を一緒に変える。
- 工程を加えるときは、`selfhost/compare.sh` の `run` にオプションを書く。
- 道具と出力の形のテストは `sh tests/compare_test.sh dist/dorothy` で、CI でも動く。コンパイラを指定しなければ、道具だけを短い時間で調べる。
