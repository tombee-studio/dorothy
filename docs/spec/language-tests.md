# 言語の動作のテスト

- 対象: プログラムと期待する結果をファイルに書き、コンパイラのコマンドを通して確かめるテスト（#327）
- 場所: `tests/language/*.txt` と、それを動かす `tests/language_test.sh`
- 目的: 同じテストを、C++ 版と Dorothy 版（#293）の両方で使う。方針は [セルフホストの調査と方針](selfhost.md) の 6.5

## 1. 動かし方

リポジトリの一番上のフォルダーで動かす。

```sh
sh tests/language_test.sh dist/dorothy                                  # すべて
sh tests/language_test.sh dist/dorothy tests/language/string.txt        # ファイルを選ぶ
sh tests/language_test.sh --stage syntax dist/dorothy-selfhost          # 工程を選ぶ
```

最初の引数が、試すコンパイラである。C++ 版では、`make test` と CI で動く。Dorothy 版では、`tests/selfhost_test.sh` がビルドした後に `--stage syntax` で動かす。工程を移したら、そこの `--stage` を変える。

| 工程（`--stage`） | 確かめること | コンパイラに渡すオプション |
|---|---|---|
| `syntax` | 構文解析まで。`--- syntax error` のプログラムはそのエラーになり、ほかは読み込める | `--emit-ast` |
| `errors` | 検査と IR の生成まで。すべてのエラーと、`--- ir` の行 | `--no-spec --no-verify --no-contracts --emit-llvm` |
| `run` | `errors` と同じことと、ビルドして動かした結果。clang が要る | 同上。`--- vm` があれば、`--emit-llvm` を外してもう一度 |
| `commands` | `--- command` のテスト | テストに書いたもの |

- `--stage` は何度も書ける。省くと `syntax`、`run`、`commands` を続けて動かす。
- `--jobs` は同時に動かすプロセスの数で、省くと 2。
- `--keep <フォルダー>` は、プログラムとすべての出力を残す。失敗の原因を調べるときに使う。フォルダーの中の番号は `plan` にある。
- 終了コードは、すべて成功なら 0、失敗があれば 1、呼び出しやファイルの誤りなら 2、失敗はないが未対応があれば 3。
- 環境変数 `GTEST_TOTAL_SHARDS` と `GTEST_SHARD_INDEX` があれば、GoogleTest と同じように、その部分だけを動かす。Linux の CI は 4 つのジョブに分ける。Windows の CI は、プロセスを始めるのが遅いので `syntax` を省き、ほかをすべて動かす。

失敗すると、テストの場所と、最初に違う行を示す。

```
FAILED: tests/language/constants.txt:59: reassign let throws
  the errors:
    expected: 3:5: error[constant.assign]: cannot assign to constant 'a'; declare it with 'var' to change it
    got:      3:5: error[constant.assign]: cannot assign to constant 'b'; declare it with 'var' to change it
run: 1981 programs, 1980 passed, 1 failed
```

### まだ対応していないとき

**まだ対応していない機能に出会ったコンパイラは、`is not supported yet` で終わるエラーを出す**（例: `error: main.dorothy:4:1: 'trait' is not supported yet`）。そのプログラムは「未対応」（`unsupported`）と数え、成功にも失敗にも含めない。C++ 版にこの文のエラーはない。構文（`--stage syntax`）には、Dorothy 版でも未対応のものがない（#311）。

工程のオプションを受け取れないコンパイラでは、始める前に確かめて、終了コード 2 で終わる。エラーを期待するテストが、オプションの誤りで成功することはない。

## 2. ファイルの形

1 つのファイルに、いくつものテストを書く。

```
### 後で宣言した関数 (#226)
=== a constant cannot be changed
func main() -> int {
    let a: int = 1;
    a = 2;
    return a;
}
--- error
3:5: error[constant.assign]: cannot assign to constant 'a'; declare it with 'var' to change it

=== prints and returns
import "stdio.h";
func main() -> int {
    printf("%d\n", 42);
    return 7;
}
--- exit 7
--- output
42
```

- `=== <名前>` でテストが始まり、続く行がプログラムになる。名前は 1 つのファイルの中で重ならない。
- `---` の行は、期待する結果などを表す。続く行がその中身になる。最後の空行は無視する。
- `###` の行はコメントで、どこにでも書ける。
- プログラムは `main.dorothy` という名前で、テストごとに空のフォルダーに置かれる。`func main` は必ず書く。`spec` は要らない。

| 行 | 意味 |
|---|---|
| `--- exit 42` | 期待する終了コード。省くと 0 |
| `--- output` | 期待する出力（標準出力、続けて標準エラー）。省くと、何も出力しない |
| `--- error` | 検査か IR の生成で出るエラーの全文。最初の `error: ` と、`main.dorothy:` は書かない |
| `--- syntax error` | 構文解析で出るエラーの全文 |
| `--- ir` | IR のどこかの行に含まれるもの。1 行に 1 つ |
| `--- not in ir` | IR のどの行にも含まれないもの |
| `--- vm` | VM でも同じ結果になる（VM を廃止する #330 で消す） |
| `--- memory` | 確保したメモリをすべて解放し、解放した後で使わない。AddressSanitizer があれば使う |
| `--- not run` | コンパイルできることだけを確かめる |
| `--- file lib.dorothy` | このテストだけが使う、別のファイル |
| `--- command check --json` | プログラムを動かす代わりに、このオプションでコンパイラを動かし、終了コードと出力を比べる |

出力と終了コードは、`-O0` と `-O2` の両方で確かめる。`--- ir` は、出力では分からないことだけに使う。Dorothy 版でも同じ形にする約束（[比べ方](selfhost-compare.md)）があるが、変えたときに直す場所が増えるためである。

### 共有するファイル

`=== file shapes.dorothy` と書くと、その中身を、同じファイルのすべてのテストが `import "shapes.dorothy";` で使える。

### 少しずつ違うプログラム

`@` を含むプログラムは、`--- @` の行の数だけ作られる。

```
=== weak requires a nullable class field
class A { @ }
func main() -> int { return 0; }
--- @ weak var n: int;
--- syntax error
1:20: weak field 'n' must have a nullable class type
--- @ weak var other: A;
--- syntax error
1:20: weak field 'other' must have a nullable class type
```

- 結果は、そのすぐ上に続けて書いた `--- @` の行すべてに当てはまる。結果の後に `--- @` か `--- command` を書くと、次の組が始まる。結果のない最後の組は、終了コード 0 を期待する。
- `--- @T char int long` のように名前を付けると、`@T` が空白で区切った単語の 1 つずつに変わる。名前は大文字だけにする。いくつもあれば、すべての組み合わせを作る。
- 書き直さなかった名前の値は、次の組に引き継ぐ。
- `@3` は、`@T` が `float` か `double` なら `3.0`、ほかは `3` になる。
- 結果の中の `@T` も変わる。`--- ir` の中だけは変わらない（IR では `@` が名前の始まりのため）。

## 3. 書くとき

- **期待する結果は、コンパイラの出力を写す前に、自分で確かめる。**
- 1 つのテストは 1 つのことを確かめる。違いが一部だけのプログラムは `@` でまとめ、違いが見えるようにする。
- 計算の結果は、終了コード（0 から 255）か出力に出す。終了コードで、どの確認に失敗したかを分けるとよい。
- エラーは全文を書くので、文と位置が変わると失敗する。エラーの文を変えるときは、`grep -rl` で探して一緒に直す。
- Windows でも動くように書く。POSIX だけの C ヘッダーは使わない。実数は、どの環境でも同じ桁で出る書式を使う。
- Z3 の有無で結果が変わらないようにする。`--- command` の検証の結果は、C++ 版の中の証明器だけで決まるものにする。

### `spec` と検証のテスト（#328）

`spec` は `--- file main.spec.dorothy` に書き、プログラムで `import "main.spec.dorothy";` する。診断は `--- command check --json` か `--- command lint --json` で比べる。`tests/language/names.txt` の最後に例がある。

実行時に契約を検査するプログラムは、`run` の工程では確かめられない（`--no-contracts` を渡すため）。#328 で必要になったら、`--- contracts` のような行を加え、そのテストだけ `--no-verify --emit-llvm` でコンパイルする。

## 4. 仕組みと時間

clang を 1 件ごとに動かすと 1 件に約 0.1 秒かかる。そこで、100 件ずつ IR を 1 つのモジュールにまとめ、`main` の引数でプログラムを選ぶ。プログラムの中の名前には番号を付け、同じ内容のランタイムは 1 つにする。まとめたものを clang が受け付けないときだけ、1 件ずつビルドして、原因のプログラムを示す。

`--- memory` のプログラムは、`malloc`、`realloc`、`free` を、ブロックを数える関数に置き換えてビルドする。終わったときに残っていれば、標準エラーに書くので、出力の違いとして失敗する。

## 5. GoogleTest に残したもの

#327 では、13 のファイルの 418 件と `gtest_codegen_regressions.cpp` の 20 件、合わせて 438 件を調べ、426 件を移した。次の 12 件と、移したうちの 5 件の一部は、CLI からは確かめられないので C++ に残した。

| 残したもの | 件数 | 理由 |
|---|---|---|
| ほかの OS 向けの IR（`CHeaderTargetTest`） | 6 | `-t` を付けると、IR ではなく実行ファイルを出力する |
| エラーの後の生成器の状態（`CodegenRegressionTest`） | 1 | 生成器のオブジェクトを直接調べる |
| Glinda の `Entity` の解放（`gtest_glinda_library.cpp`） | 1 | SDL2 のリンクが要る |
| VM だけの動作（`gtest_vm.cpp`） | 4 | スタックの深さなど。Dorothy 版に VM はない。#330 で VM と一緒に消す |
| 移したテストのうち、VM の部分（`gtest_vm.cpp`） | （5） | 同上。VM と LLVM で結果が違うものと、数の型のすべての組み合わせ |

部品の API を試すファイル（`gtest_typechecker.cpp` など）は移していない。
