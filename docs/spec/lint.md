# LINT 仕様書

- 状態: 組み込みの規則と `dorothy lint` を実装済み
- 対象: Dorothy のソースファイルの書き方の規則
- 前提: [spec 仕様書](spec-block.md)（診断の形式は8章）、[プロジェクト設定](settings.md)

## 1. 概要

LINT は、プログラムとしては正しくても揃えておきたい書き方を検査する。違反があってもプログラムの動作は変わらない。

### 1.1 決めたことと理由

| 項目 | 決定 | 理由 |
|---|---|---|
| 規則の定義 | 組み込みの規則を設定で切り替える。独自の規則は定義できない | 独自の規則には、規則を書くための構文か拡張の仕組みが要る。組み込みの規則を使ってみて、足りないものが分かってから決める（7章） |
| 設定の場所 | `.dorothy/settings.json` の `lint` キー | 書き方はプロジェクト全体の取り決めで、プログラムの意味には関わらない。構文にすると、コンパイラの言語仕様が規則の数だけ増える |
| 実行方法 | 新しいコマンド `dorothy lint <file>`。`dorothy check` には含めない | `check` の結果と終了コードを変えない。また、`spec` がまだない書きかけのコードや、契約の証明に時間のかかるコードも、すぐに検査できる |
| 重大度 | 規則ごとに `error`、`warning`、`off`。既定はすべて `warning` | 導入した直後に、既存のコードで CI が失敗しないようにする。守らせたい規則だけを `error` にする |
| 例外 | コメント `lint:ignore` と `lint:ignore-file`。規則の名前を必ず書く | 構文を増やさずに、理由を例外のすぐ近くに残せる。名前を必須にして、意図しない規則まで無効になるのを防ぐ |

### 1.2 spec・stereotype との分担

| 仕組み | 決めること |
|---|---|
| `spec`、`stereotype` | 設計の制約。何を使い、何を変え、何を公開してよいか |
| LINT | 書き方の規則。どの設計のコードにも同じように当てはまるもの |

命名は LINT だけが扱う。`stereotype` ごとに違う命名規則（例: 「`Repository` の型は名前が `Repository` で終わる」）は、今回は採用しない（7章）。

## 2. コマンド

```
dorothy lint [--json] <file>
```

- 検査するのは、渡したファイルと、それが直接 import する `.spec.dorothy` ファイルである。ほかの import 先は検査しない。ライブラリの書き方は、利用する側では直せないからである。
- `.spec.dorothy` ファイルでは、名前（`naming`）と `example` の中のコードを検査する。コードと `spec` の両方にある同じ名前の違反は、コードの側だけに表示する。
- 先に構文を検査する。エラーがあれば、規則は検査せずに、それを `dorothy check` と同じ形で表示する。`spec` との照合、契約の検証、`example` の実行は行わない。
- 結果は標準出力に、件数は標準エラーに出力する。違反は、ファイルごとに位置の順に並ぶ。

| 終了コード | 条件 |
|---|---|
| 0 | 違反がない。または、警告だけである |
| 1 | `error` の違反、構文エラー、設定の誤り、引数の誤りのどれかがある |

### 2.1 診断

形式は `dorothy check` と同じで、コードは `lint.` に規則の名前を付けたものになる。

```text
shop.dorothy:4:9: warning[lint.naming]: variable 'unit_price' is not in lowerCamelCase
```

`--json` は1行に1つの JSON オブジェクトを出力する。`target` は、関数なら `Type.method`、変数と引数なら `Type.method.name` である。エラーがなければ、標準エラーには何も出力しない。

```json
{"code":"lint.naming","severity":"warning","target":"main.unit_price","message":"variable 'unit_price' is not in lowerCamelCase","location":"shop.dorothy:4:9"}
```

## 3. 規則

「位置」は、診断が示す場所である。

| 規則 | 違反 | 位置 |
|---|---|---|
| `naming` | 型、trait、`stereotype` の名前が `UpperCamelCase` でない。関数、メソッド、変数、引数、プロパティの名前が `lowerCamelCase` でない | 名前 |
| `unused_variable` | 変数の値が一度も読まれない。代入だけの変数も含む | 名前 |
| `unused_parameter` | 引数の値が一度も読まれない | 名前 |
| `unused_import` | import したものを何も使っていない | `import` |
| `unreachable` | `return` の後など、実行されない文がある | 最初の文。ブロックごとに1つ |
| `empty_block` | ブロックが空で、コメントもない | `{` |
| `prefer_let` | 値を付けて `var` で宣言し、一度も書き換えない | 名前 |
| `max_function_lines` | 関数の行数が上限（既定60）を超える | 名前 |
| `max_parameters` | 引数の数が上限（既定6）を超える | 名前 |
| `max_depth` | `if`、`for`、`while` の入れ子が上限（既定4）を超える | 上限を超えた文。関数ごとに1つ |

上限の既定値は、`example/` と `frameworks/` の大半の関数が収まる値にした。

### 3.1 naming

- `UpperCamelCase` は大文字で、`lowerCamelCase` は小文字で始まり、どちらも `_` を含まない。`HTTPClient` のような大文字の連続は区別しない。
- `impl Trait for Type` のメソッド名は trait が決めるので、trait の側だけで検査する。
- C 関数のような、import した名前を使うだけの場所は検査しない。

### 3.2 unused_variable、unused_parameter、unused_import

- フィールドや要素への代入（`a.x = 1`、`a[0] = 1`）は、変数を読んだとみなす。ほかの場所から見えることがあるからである。
- trait のメソッドと `impl Trait for Type` のメソッドの引数は、trait がシグネチャを決めるので、使わなくてもよい。
- `import "x.dorothy"` は、`x.dorothy` とその import 先が宣言した名前を1つでも使えば、使っているとみなす。メソッドの呼び出しだけでは、使ったことにならない。
- C ヘッダーの `import` は、ヘッダーの中身を読まないので検査しない。宣言が見つからない関数を呼んでいて、import 先のファイルだけが import する C ヘッダーがあれば、そのファイルは使っているとみなす。
- `.spec.dorothy` の `import` は、名前を使わなくても効果があるので検査しない。

### 3.3 unreachable

`return`、`return` で終わるブロック、両方の枝が `return` で終わる `if` … `else` の後を、実行されないとみなす。条件の値は調べないので、`while (1)` の後は違反にしない。

### 3.4 empty_block

関数とコンストラクタの本体、`class` などの宣言は、空でもよい。わざと空にするブロックには、理由をコメントで書く。

### 3.5 prefer_let

- `let` に変えてもコンパイルできる変数だけを違反にする。`let` の変数は、そのフィールドと要素にも代入できないので、`a.x = 1` や `a[0] = 1` があれば違反にしない。長さを決めて宣言した配列の `*a = 1` や `*(a + 1) = 1` も同じである。`&a` があるときも違反にしない。
- 同じ関数に同じ名前の変数が複数あり、どれかを書き換えていれば、ほかの変数も違反にしない。
- `unused_variable` の違反になる変数は、重ねて報告しない。

### 3.6 上限

- 行数は、`func` または `constructor` の行から、閉じる `}` の行までを数える。空行とコメントも含む。`example` は数えない。
- `impl Trait for Type` のメソッドの引数の数は検査しない。
- `else if` は、前の `if` と同じ深さとする。

## 4. 設定

`.dorothy/settings.json` の `lint.rules` に、規則の名前（`lint.` を付けない）ごとに書く。書かなかった規則は既定のままになる。ファイルの探し方は[プロジェクト設定](settings.md)の2章に従い、検査するファイルごとに決まる。

```json
{
  "lint": {
    "rules": {
      "naming": "error",
      "prefer_let": "off",
      "max_parameters": { "severity": "warning", "max": 8 }
    }
  }
}
```

- 値は、重大度（`"off"`、`"warning"`、`"error"`）か、`severity` と `max` を持つオブジェクトである。オブジェクトでは、どちらも省略できる。
- `max` は 1 から 1000000 までの整数で、`max_` で始まる規則だけに書ける。
- 知らない規則の名前やキー、正しくない値は `settings.value` のエラーになる。書き間違いで規則が無効になるのを防ぐためである。`lint` の中身を検査するのは `dorothy lint` だけで、ビルドと `dorothy check` は検査しない。

## 5. 例外

```dorothy
let sdl_event = 1;  // lint:ignore naming

// lint:ignore naming, unused_variable: C 側の名前に合わせる
let sdl_window = 2;

// lint:ignore-file max_depth
```

- `lint:ignore` は、コードと同じ行に書けばその行の、コメントだけの行に書けば次にコードがある行の違反を表示しない。対象は、診断の位置がその行にあるものである。
- `lint:ignore-file` は、ファイルのどこに書いても、そのファイル全体に効く。
- 規則の名前は `,` で区切って並べる。`:` の後には理由を自由に書ける。
- 規則の名前がない、知らない名前である、または `lint:` の後の語が違う場合は、`lint.invalid_ignore` の警告になる。この警告は規則ではないので、設定でも例外でも消せない。

## 6. 実装の指針（参考）

規則は `src/lint.cpp` にまとめ、構文木ではなく、1つのファイルのトークンを調べる。構文木の変数や引数には位置がなく、import 先の宣言や、コンパイラが加えたメソッドも混ざっているためである。

規則を追加するときは、`default_lint_rules()` に名前と既定値を加え、違反する場合としない場合のテストを `tests/language/lint.txt` に書き、3章の表に載せる。

## 7. 今回は決めないこと

- プロジェクト独自の規則
- `stereotype` ごとの規則（役割に応じた命名など）
- 違反の自動修正
- 複数のファイルやディレクトリをまとめて検査すること
