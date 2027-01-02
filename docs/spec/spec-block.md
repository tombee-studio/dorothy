# spec 仕様書

- 状態: 草案。10の構文、プロジェクト設定による `stereotype` の必須化（5.5）、JSON 診断（8章）、`dorothy check`（9章）を実装済み
- 対象: Dorothy 言語コア
- 前提: [class・impl・trait 仕様書](class-impl-trait.md)

## 1. 概要

`spec` は、詳細設計をコードとして書き、実装が従っているかを機械的に検査するための構文である。

人が `trait` と `spec` を承認し、AI または人が `class`、`struct`、`impl`、関数を書く、という分担を想定する。型のプロパティのうち、外部から参照されうるものだけを `spec` に書き、残りは実装に任せる。

### 1.1 10の構文

| 構文 | 役割 | 検査 |
|---|---|---|
| `requires` | 呼び出し側が守る事前条件 | 静的（判定できなければ実行時） |
| `ensures` | 実装側が守る事後条件 | 静的（判定できなければ実行時） |
| `invariant` | 型が常に守る条件 | 静的（判定できなければ実行時） |
| `uses only` | 使ってよい型と関数 | 静的 |
| `writes` | 書き換えてよいフィールド | 静的 |
| `exposes only` | 外部に公開するメソッドと trait | 静的 |
| `stereotype` | 静的な制約に名前を付けて再利用する | 静的 |
| `example` | 具体例で動作を確かめる | テスト実行 |
| `spec flow` | 業務フローの状態と、許可する遷移を定める。[spec flow 仕様書](spec-flow.md)を参照 | 静的 |
| `spec relation` | 型の間の多重度と、重複しないプロパティを定める。[spec relation 仕様書](spec-relation.md)を参照 | 静的 |

設計の説明や責務はコメントに書く。検査できないものは構文にしない。

### 1.2 構文を増やす基準

次の両方を満たすときだけ、新しい構文を追加する。

1. 既存の構文では検査できない。
2. 特定の設計パターンだけでなく、複数の設計で必要になる。

## 2. 全体の例

```dorothy
// account.spec.dorothy
stereotype DomainLogic {
    uses only DomainLogic;
}

// 残高を管理する
spec class Account as DomainLogic {
    var balance: int;

    exposes only withdraw;
    invariant this.balance >= 0;

    constructor(initial: int) {
        requires initial >= 0;
        ensures  this.balance == initial;
    }

    // 残高が足りなければ 0 を返し、何も変えない
    func withdraw(amount: int) -> int {
        requires amount > 0;
        writes   this.balance;
        ensures  result == (amount <= old(this.balance));
        ensures  this.balance == old(this.balance) - amount * result;
    }

    example "引き出すと残高が減る" {
        let account: Account = Account(100);
        expect account.withdraw(30) == 1;
        expect account.balance == 70;
    }

    example "残高を超える額は引き出せない" {
        let account: Account = Account(100);
        expect account.withdraw(101) == 0;
        expect account.balance == 100;
    }
}
```

```dorothy
// account.dorothy
import "account.spec.dorothy";

class Account {
    var balance: int;   // spec にあるので、なければ未実装になる
    var count: int;     // spec にないプロパティも持てる
    constructor(initial: int) { this.balance = initial; this.count = 0; }
}

impl Account {
    func withdraw(amount: int) -> int {
        if (amount > this.balance) { return 0; }
        this.balance = this.balance - amount;
        return 1;
    }
}
```

## 3. 文法

`{ x }` は0回以上の繰り返し、`[ x ]` は省略可能を表す。`Signature`、`Params`、`Block`、`Expression` は既存の定義に従う。

```ebnf
TopLevel       = ... | SpecType | SpecTrait | SpecImpl | SpecFunc
               | Stereotype | Example
               | SpecFlow       (* spec-flow.md *)
               | SpecRelation ; (* spec-relation.md *)

SpecType       = "spec" ( "class" | "struct" ) ID [ "as" ID ] "{" { TypeItem } "}" ;
TypeItem       = Property | Uses | Writes | Exposes | Invariant
               | SpecConstructor | SpecMethod | Example ;
Property       = [ "weak" ] "var" ID ":" Type ";" ;
SpecConstructor = "constructor" Params "{" { Requires | Ensures } "}" ;
SpecMethod     = Signature ( ";" | "{" { Requires | Ensures | Writes } "}" ) ;

SpecTrait      = "spec" "trait" ID "{" { TraitItem } "}" ;
TraitItem      = Signature "{" { Requires | Ensures } "}" ;

SpecImpl       = "spec" "impl" ID "for" ID "{" { ImplItem } "}" ;
ImplItem       = Signature "{" { Ensures | Writes } "}" ;

SpecFunc       = "spec" Signature
                 ( ";" | "{" { Requires | Ensures | Uses | Writes } "}" ) ;

Stereotype     = "stereotype" ID [ "for" ( "class" | "struct" ) ] "{" { RoleItem } "}" ;
RoleItem       = Property | "var" "none" ";" | Signature ";"
               | Uses | UsedBy | Writes | Exposes ;
Example        = "example" STRING "{" { Statement | Expect } "}" ;

Requires       = "requires" Expression ";" ;
Ensures        = "ensures" Expression ";" ;
Invariant      = "invariant" Expression ";" ;
Expect         = "expect" Expression ";" ;

(* requires と ensures の Expression の中で使える（4.16） *)
Quantifier     = ( "forall" | "exists" ) ID "in" Expression ".." Expression ":" Expression ;

Uses           = "uses" "only" ( "none" ";" | ID ";" | "{" ID { NEWLINE ID } "}" ) ;
UsedBy         = "used" "only" "by" ( ID ";" | "{" ID { NEWLINE ID } "}" ) ;
Writes         = "writes" ( "none" ";" | FieldRef ";" | "{" FieldRef { NEWLINE FieldRef } "}" ) ;
FieldRef       = ( "this" | ID ) "." ID ;
Exposes        = "exposes" "only" ( "none" ";" | Exposed ";" | "{" Exposed { NEWLINE Exposed } "}" ) ;
Exposed        = ID | "impl" ID ;
```

`requires`、`ensures`、`invariant`、`expect` は何度でも書け、すべてを満たさなければならない。`uses only`、`used only by`、`writes`、`exposes only` は、1つのブロックに1つだけ書ける。

`uses only`、`used only by`、`writes`、`exposes only` に複数の名前を書くときは、波かっこの中に1行に1つずつ書く。`,` や `;` で区切ることはできない。空のブロックは書けず、何も許可しない場合は `none` を使う。`used only by` に `none` は使えない。

```dorothy
writes {
    this.balance
    this.log
}
```

### 3.1 予約語

**新しい予約語はない。** `spec`、`example`、`old`、`result` などは、上の文法で現れる位置でだけ特別な意味を持ち、それ以外では識別子として使える。既存のコードがこれらを変数名などに使っているためである。

- `result` と `old` は `ensures` の中でだけ特別な意味を持つ。`ensures` を書くメソッドや関数の引数に、この名前は使えない。
- `example` の中では、文の先頭の `expect` は常に `Expect` である。
- `forall` と `exists` は、`requires` と `ensures` の中で、後に「名前 `in`」が続くときだけ量化子になる。それ以外では、引数や関数の名前として使える。`in` も同じである。

### 3.2 書く場所

`spec` と `stereotype` は、`.spec.dorothy` で終わるファイルにだけ書ける。このファイルに、`impl` と通常の関数は書けない。`class`、`struct`、`trait`、`import`、`example` は書ける。

承認が必要な変更を、ファイル名だけで見分けられるようにするためである。承認済みの `spec` が変わったことの検出は、バージョン管理とコードレビューの設定で行う。

`example` はどのファイルにも書ける。実装側が追加した例は、承認の対象にならない。

### 3.3 対象との対応

| 書き方 | 対象 |
|---|---|
| `spec class T` | `class` の `T` と、そのすべての `impl` |
| `spec struct T` | `struct` の `T` と、そのすべての `impl` |
| `spec trait A` | `A` を実装するすべての `impl` |
| `spec impl A for T` | その `impl` だけ |
| `spec func f(...)` | 型に属さない関数 `f` |

- 同じ対象の `spec` は、プログラム全体で1つだけである。
- `spec T` とは書けない。`class` と `struct` を取り違えた場合もエラーにする（`spec.kind`）。以下では、`spec class T` と `spec struct T` をまとめて「型の `spec`」と呼ぶ。
- 型の `spec` に書けるメソッドは固有のメソッドだけである。trait のメソッドは `spec trait` か `spec impl` に書く。
- シグネチャは、`class-impl-trait.md` の 5.3 と同じ基準で一致しなければならない。引数は順序で対応し、契約の中では `spec` 側の引数名を使う。
- `;` で終えると、シグネチャだけを定める。
- trait のデフォルト実装は、それを使う型の `impl` の一部とみなして検査する。
- すべての `class`、`struct`、関数に `spec` が必要である。`main`、`trait`、C 関数は除く。なければ `spec.required` のエラーとし、通常のビルドでも `dorothy check` でも検査する。
- 型の `spec` に `as` を必須とするかは、プロジェクトの設定で決める（5.5）。既定では任意である。

### 3.4 プロパティ

型の `spec` には、外部から参照されうるプロパティを `var 名前: 型;` で書く。

- 書いたプロパティは、実装の `class` か `struct` に必ず必要である。なければ未実装とする。
- 型、null を許すか、`weak` かが、実装と一致しなければならない。順序は問わない。
- `weak` は `spec class` にだけ書ける。
- 実装は、`spec` にないプロパティを持てる。ただし、参照できるのは同じ型のコンストラクタと `impl` の中だけである。型の外で読み書きすると `property.access` のエラーになる。
- 型の外には、ほかの型、関数、`main`、`example` と、ほかの型や関数の契約を含む。`T` 自身の契約では、`spec` にないプロパティも使える。
- 同じ型の別の実体のプロパティは、参照できる。
- 値についての条件は、`ensures` か `invariant` に書く。
- `stereotype` に書いたプロパティは、それを付けた型の `spec` にも書いたものとして扱う（5.4）。

```dorothy
spec class Player {
    var hp: int;
    weak var target: Enemy?;

    constructor(hp: int) { ensures this.hp == hp; }
}
```

### 3.5 未実装

`spec` にある型、プロパティ、メソッド、関数や、`exposes only` にある項目が存在しない場合は、**未実装**として、ほかのエラーと区別して報告する。未実装を含むプログラムから実行ファイルは作れない。

`spec` のある型の名前は、`class` や `struct` を書く前から、ほかの `spec` のシグネチャやプロパティの型に使える。

## 4. 契約

### 4.1 条件式

`requires`、`ensures`、`invariant` の式は、次の規則に従う。

- 値が0以外なら成り立つ。型は整数型でなければならない。
- 代入は書けない。
- 呼べるのは**純粋な**メソッドと関数だけである。
- null 安全性の検査を受ける。前の条項で null でないと分かった値は、後の条項でそのまま使える。`requires p != null; requires p.hp > 0;` と書ける。

次のすべてを満たすメソッドや関数を、純粋とみなす。コンパイラが本体から判定するので、宣言は不要である。

- フィールドや配列の要素に書き込まず、`push` と `remove` を呼ばない。
- C 関数を呼ばず、`&` と `*` によるポインタ操作をしない。
- オブジェクトを生成しない。
- 純粋なものだけを呼ぶ。`any` を通す呼び出しでは、すべての実装が純粋でなければならない。

契約の評価中に呼ばれたメソッドや関数については、その契約を検査しない。無限に続くのを防ぐためである。

そのため、検証器は、条項（`old(...)` の中を含む）の中の呼び出しの結果について、呼ばれた関数の `ensures` を、次のすべてが成り立つときだけ使う。

- その関数と、そこから呼ぶ関数（契約の中で呼ぶものも含む）の契約が、すべて証明できている。桁あふれのために実行時の検査が残る条項は、証明できたとみなさない。
- その関数の `requires` が、呼び出しの引数で成り立つ。
- その関数の契約が、検証中の関数自身に依存していない。互いを根拠にして、どちらも成り立つことになってしまうためである。

成り立たなければ、結果を分からない値とみなす。本体をたどれる純粋な関数なら、`ensures` がなくても結果が分かる。この判定は、関数の名前や、書いた順番によって変わらない。

```dorothy
// ensures result >= 5.0;       警告。実行時に検査する
func s(n: int) -> double { return 3.0; }

// ensures result == s(n);      警告。実行時に検査するが、この中の s(n) の ensures は検査しない
func f(n: int) -> double { return 3.0; }

// ensures result == 1;         警告。f(n) == s(n) は使えるが、s(n) >= 5.0 は使えない
func g(n: int) -> int { if (f(n) >= 5.0) return 1; return 0; }
```

条項の中の呼び出しの `requires` を証明できないときも、`contract.unproved`（桁あふれが原因なら `overflow.*`）を報告する。この `requires` は実行時に検査しないので、警告にもそう表示する。

```text
s.spec.dorothy:2:61: warning[contract.unproved]: 'n > 0' of s is not proved for this call in a contract, because the value of 'a[0]' is not known, and it is not checked when the program runs
```

条項の中の呼び出しの契約も実行時に検査する方法は採らない。契約が互いを呼ぶと検査が終わらず、証明できている条項の検査にも時間がかかるためである。

### 4.2 requires

- 引数と `this` を使える。コンストラクタでは `this` を使えない。
- 違反の責任は**呼び出し側**にある。
- `spec impl` には書けない。`any A` を通して呼ぶ側には `spec trait` の契約しか見えず、追加の条件を守れないためである。

### 4.3 ensures

- 引数、`this`、`result`、`old(式)` を使える。
- 引数は、呼び出し時の値を指す。本体で再代入しても変わらない。
- `result` は戻り値である。戻り値の型を明示したときだけ使える。
- `old(式)` は、本体を実行する前の値である。式の型は数値か `string` に限る。オブジェクトや配列は、参照を残しても中身の変化を比べられないためである。
- コンストラクタでは、`result` と `old` は使えない。途中の `return` で終わったときも、`ensures` と `invariant` を調べる。
- 違反の責任は**実装側**にある。

条件によって結果を変えるには、含意 `==>`（4.9）を使う。2章の例のように、比較の結果を式に使ってもよい。

### 4.4 invariant

- 型の `spec` にだけ書ける。
- 使えるのは、`this` のフィールド、その中の `struct` のフィールド、配列の `length` である。他のオブジェクトのフィールド、メソッドの呼び出し、量化子（4.16）は使えない。
- 使うフィールドは、`T` の `impl` とコンストラクタの中で、`this` を通してだけ書き込める。同じ型の別の実体への `other.balance = 0` もエラーになる。書き込みの後に検査されない経路をなくすためである。
- 違反の責任は**実装側**にある。

### 4.5 trait の契約

- `spec trait A` の契約は、`A` のすべての `impl` に適用する。具体的な型から呼んでも、`any A` から呼んでも同じである。
- `spec trait` の `this` で使えるのは、同じ trait の純粋なメソッドだけである。実際の型が分からないので、フィールドは使えない。
- `spec impl A for T` では `T` のフィールドを使える。ここの `ensures` は、`spec trait` の `ensures` に追加される。

```dorothy
spec trait Shape {
    func area() -> int { ensures result >= 0; }
}
spec impl Shape for Square {
    func area() -> int { ensures result == this.side * this.side; }
}
```

### 4.6 コンパイル時の検証

契約はコンパイル時に検証する。関数やメソッドごとに、すべての経路をたどり、条項を次のどれかに分類する。

| 結果 | 条件 | 扱い |
|---|---|---|
| 成り立つ | 反例がないことを示せた | 実行時の検査を生成しない |
| 違反 | 反例が見つかり、そこへ着く経路を通れると確かめられた | エラー。反例の値を表示し、コンパイルを止める |
| 判定できない | 分からない値に依存するか、経路を通れると確かめられない | `contract.unproved` の警告を出し、実行時に検査する |

**何を前提にするか**

- 関数の中では、その関数の `requires` と、呼ばれた時点の `invariant` が成り立つとみなす。それ以外の引数やフィールドは、型の範囲で何でもありうるとみなす。
- 副作用のない関数の呼び出しは、本体をたどる。浮動小数点数を返す関数は、契約だけを使う。再帰の呼び出しも契約を使い、それで証明できなければ定義を使う（4.17）。
- 副作用のある関数の呼び出しは、契約だけを信用し、本体は見ない。その関数が書き換えうるフィールドは、`ensures` に書かれたこと以外は分からないとみなす。
- `any` を通す呼び出しでは、`spec trait` の契約だけを信用する。
- コンストラクタは本体をたどる。

そのため、`requires amount > 0` のメソッドに引数をそのまま渡す関数は、値を確かめるか、自分も `requires` を持たなければエラーになる。

```dorothy
func pay(a: Account, n: int) { return a.withdraw(n); }               // エラー: n = 0 のとき成り立たない
func pay(a: Account, n: int) { if (n > 0) a.withdraw(n); return 0; } // 成り立つ
```

**判定できないもの**

- C 関数の結果（下の「C 関数の結果」）、ポインタ、値の分からない配列の要素（下の「配列の要素」）、`weak` のフィールド、文字列の連結
- 関数のどこかで `&` を使ってアドレスを取ったローカル変数と引数。ポインタを通した書き込みは追わないので、代入や比較の直後でも値は分からないとみなす。一度ほかの変数に写せば、写した値は変わらないものとして扱う。条項の中の引数は、呼び出し時の値なので影響を受けない
- 浮動小数点数の計算と比較のうち、次の「浮動小数点数」で分かること以外
- 定数でない値どうしの掛け算のうち、次の「掛け算」で分かること以外。正の定数以外での割り算
- ループの結果のうち、次の「ループ」で推論できること以外
- 契約に書かれていない、副作用のある関数の結果
- `as` で型が違った場合の `null`
- 量化子のうち、4.16 に書いたもの
- 経路が多すぎるか、調べる手間が上限を超える関数。ほかの関数の検証には影響しない。ただし、`invariant` が崩れている間に呼ぶかもしれないので、その関数が `this` を通して呼ぶメソッドは、`invariant` を仮定せずに検証する

**C 関数の結果**

値は分からないが、整数かどうかは、import した C ヘッダーの宣言で決める。

- `atof` のように実数を返す関数の結果は、浮動小数点数として扱う（次の「浮動小数点数」）。`s < 1` で `s <= 0` でないことは、`0.5` ならありうる
- `atoi` のように整数を返す関数と、生成するコードが自分で宣言する関数（`strlen` など）の結果は、整数とみなす
- 宣言が見つからない関数（`import 名前;` だけの関数、読めないヘッダーの関数）の結果は、整数とはみなさない。比較や計算をしても、値については何も分からない
- どの場合も、型を `int` などと書いた変数に入れた後は、整数とみなす

**通るとは限らない経路**

反例があっても、そこへ着く経路を通れると確かめられなければ、違反とはせず、警告にして実行時に検査する。次の場合である。

- C 関数の結果や、値の分からない配列の要素で分岐した先。`if (atoi(s) < 0) return 1;` の `1` が条項に反しても、`atoi` が負の数を返すとは限らない
- ループの4回目以降の繰り返しと、途中で抜けうるループを4回以上繰り返した後
- 経路の条件が複雑で、満たす値があるかどうかを判定できない場合
- 呼んだ関数の `ensures` が `result == 0 || result == 1` のように複数の場合を認めるときの、そのうちの1つだけで起こる違反

```dorothy
// ensures result == 0;
func f() -> int {
    var i: int = 0;
    while (i < 10) { if (i == 5) return 0; i = i + 1; }
    return 1; // 警告。実際には、ここには着かない
}
```

`invariant` を仮定せずに検証するメソッドでも同じである。`invariant` が成り立っていても起こる違反だけをエラーにし、それ以外は警告にする。仮定しないのは、`invariant` が成り立たないかもしれない所から、`this` を通して呼ばれるメソッドである。

ループでは、0回から3回の繰り返しを、そのままの値でたどる。そこで見つかった違反は必ず起こるので、エラーになる。

**掛け算**

定数でない値どうしの掛け算では、次のことを使う。

- 同じ値の積は等しい。式は展開して比べるので、`(a + b) * (a - b)` は `a * a - b * b` と等しい
- 符号。`n * n >= 0` や、`a >= 0 && b >= 0` のときの `a * b >= 0`
- 因子の範囲から分かる積の範囲。`n` が -1000 より大きく 1000 より小さければ、`n * n <= 998001` である

```dorothy
// ensures result >= 0;
func sq(n: int) -> long { return n * n; } // 成り立つ。戻り値が int なら、桁あふれしうる（4.13）
```

これより複雑な条件、例えば `0 <= x && x < w && 0 <= y && y < h` のときの `y * w + x < w * h` は、[Z3](z3.md) があれば証明できる。なければ警告を出し、実行時に検査する。`s = s + i` のように、ループの中で足した合計が積になる場合は、Z3 があっても推論できない。

**浮動小数点数**

代入と比較は、値が分からなくても追う。次のものは、Z3 がなくても成り立つと分かる。

```dorothy
// func need: requires x >= 0.0;
func f(x: double) -> int { if (x >= 0.0) return need(x); return 0; }    // 成り立つ
func g(x: double) -> int { if (!(x < 0.0)) return need(x); return 0; }  // 警告: x は NaN かもしれない
```

- どの大小比較も `==` も成り立たない NaN があるとみなす。引数やフィールドは NaN でも無限大でもありうるので、`x == x` も、`x <= 1.0 || x > 1.0` も成り立つとは限らない。NaN でないことは、`requires x == x` と書くか、`x >= 0.0` のような比較が成り立てば分かる。
- 計算を実数とはみなさない。丸めも、桁あふれで無限大になることも、VM と LLVM のバックエンドが実際に行うとおりに調べる。どちらも `double` で計算し、`float` の変数、フィールド、引数、戻り値に入れるときに丸める。結果は同じなので、どちらで動かしても成り立つ条項だけを「成り立つ」とする。
- `float` の値は `0.1` と等しくならない。`0.1` は `double` で、`float` では表せないためである。`0.5` のように表せる値なら等しくなる。
- 計算を含む条件は、[Z3](z3.md) があれば証明できる。なければ警告を出し、実行時に検査する。

| 条件 | 結果 |
|---|---|
| `x >= 0.0` のとき `x * 0.5 <= x` | Z3 があれば成り立つ |
| `x > -1000.0 && x < 1000.0` のとき `x + 1.0 > x` | Z3 があれば成り立つ |
| `x > 0.0` のとき `x + 1.0 > x` | 警告。大きな値では、足しても変わらない |
| `x == 0.1 && y == 0.2` のとき `x + y == 0.3` | 警告。丸めのために等しくない |
| `x * x >= 0.0` | 警告。`x` が NaN なら成り立たない。`requires x == x` があれば、Z3 で成り立つ |

- **エラーにはしない**: 浮動小数点数の比較で決まる違反は、必ず起こる場合でも警告にし、実行時に検査する。
- `%`、浮動小数点数を整数にした値、配列と `struct` の要素、ループで変わる変数、C 関数の結果は、分からない値とみなす。浮動小数点数を返す関数は、契約だけを使う。

**ループ**

ループの条件を調べる時点でいつも成り立つこと（不変条件）は、コンパイラが推論する。手で書く構文はない。推論できるのは、整数のローカル変数と引数、配列の長さについての次の形である。

- 変数が一方向に変わること、負にならないこと、2つの変数の差が一方向に変わること
- `i < n` の間だけ繰り返すループでの `i <= n` のような範囲
- 変数どうしの一次の関係。例えば `s == 2 * i + c` や、1回に1つずつ `push` するループでの `a.length == i`

```dorothy
// requires n >= 0; ensures result == 2 * n;
func dbl(n: int) -> int {
    var s: int = 0;
    var i: int = 0;
    while (i < n) { i = i + 1; s = s + 2; } // いつも s == 2 * i
    return s;                               // i == n なので、成り立つ
}
```

- 推論した不変条件は、ループに入る時点で成り立つことと、成り立つ状態から1回繰り返した後も成り立つことを確かめてから使う。`if` で分かれる場合は、すべての経路で確かめる。
- 途中の `return` では、不変条件と、そこに着くまでの条件を使って `ensures` を調べる。
- 入れ子の内側のループも同じ方法で扱う。内側の繰り返しの回数が定数なら、外側のループの関係も推論できる。回数が変数なら、結果は掛け算になるので推論できない。
- ループの後で変数の値が1つに決まり、条項に反すれば、エラーにする。途中に `return` があるなど、その値で終わるとは限らない場合は警告にする。
- 配列の長さは、ループの前からある配列について推論する。ループの中で作った配列や、ループの中で変数やフィールドに入れ直した配列の長さは推論できない。契約のある関数を呼んで長さを変えるループでは、`ensures` に書かれた長さの変化を使う。
- 関係が繰り返しごとに変わるもの（`s = s + i`）、フィールドの値、`&` でポインタに渡した変数は推論できない。配列の要素については、契約の量化子と同じ形だけを推論する（4.16）。変数が12個を超えるループでは、一次の関係を推論しない。配列の長さは、変数と合わせて12個までを調べる。
- ループが原因で判定できない場合は、そのループの位置を警告に示す。

```text
total.spec.dorothy:3:5: warning[contract.unproved]: 'result == 2 * n' in total will be checked when the program runs, because the loop at total.dorothy:4:5 changes 's'
```

**配列の要素**

`int[]` のような動的な配列で、要素が整数、`string`、`class`、配列のときは、読み書きした値を追う。

```dorothy
// requires a.length > 0; ensures result == 5;
func put(a: int[]) -> int { a[0] = 5; return a[0]; }                  // 成り立つ

// requires a.length > 1 && b.length > 1; ensures result == 5;
func two(a: int[]) -> int { a[0] = 5; a[1] = 6; return a[0]; }        // 成り立つ: 添字が違う
func both(a: int[], b: int[]) -> int { a[0] = 5; b[0] = 6; return a[0]; } // 警告: a と b は同じ配列かもしれない
```

- 同じ要素か違う要素かは、添字と参照について分かっていること（`if (i != j)`、`if (a != b)` など）から判定する。どちらか分からなければ、両方の場合を調べる。`a[i] = x; return a[j];` では、`i != j || result == x` は成り立ち、`result == x` は警告になる。
- 整数の配列から読んだ値は、要素の型（`char`、`int`、`long`）の範囲にあるとみなす。そのため、要素の型が違う整数の配列は、互いに変換できない（`array.type` のエラー）。変換できると、`long[]` の側から書いた `int` に収まらない値が、`int[]` の側から読めてしまう。変数の初期化、代入、引数、戻り値、フィールド、配列の要素、入れ子の配列のどれでも同じである。`pointer<long[]>` に `int[]` の変数のアドレスを入れるような、ポインタを通した読み替えは検査しない。
- 型を書かない配列リテラルは、要素がすべて `int` に収まる整数なら `int[]`、そうでなければ `long[]` とみなす。整数リテラルだけの計算は値で、比較と論理演算は収まるものとして、ほかの式は型で決める（`int` と `char` は収まる。`long`、変数を含む計算、C 関数の結果は収まらない）。空のリテラルは `long[]` である。1つでも実数があれば `double[]` になる。入れ子の配列は、内側のすべての要素から決める。
- 引数の配列の要素は、初めは分からない値である。`requires a[0] > 0` と書くか、`if` で確かめれば、その値について分かったことを使う。書き込みがなければ、`a[i]` を何度読んでも同じ値とみなす。
- 分からない要素の値に依存する条項は、反例があってもエラーにせず、警告にして実行時に検査する。

| 操作 | その後に分かること |
|---|---|
| `a[i] = x` | `a[i]` は `x`。同じ要素かもしれない要素は、どちらの場合もありうる。ほかの要素は変わらない |
| `[x, y]` | 初めの12個の要素の値。今ある配列とは別の配列である |
| `a.push(x)` | 最後の要素は `x`。ほかの要素は変わらない |
| `a.remove(x)` | `a` と、`a` と同じ配列かもしれない配列の要素は、すべて分からない。見つかった位置によって、後ろの要素がずれるためである |
| 要素を変えうる関数やメソッドの呼び出し | `ensures` に書かれたこと以外、すべての配列の要素が分からない。呼ぶ先の関数も含めて、配列の要素への書き込み（長さを決めて宣言した配列も含む）、`push`、`remove`、ポインタ経由の書き込み、C 関数の呼び出しがなければ、変わらない |
| C 関数の呼び出し | すべての配列の要素が分からない。受け取った配列を覚えていて、後で書き換えることもあるためである |
| ポインタ経由の書き込み（`*p = x`、`p[i] = x`） | すべての配列の要素が分からない |
| 要素を変えうるループ | ループの中と後では、ループの前の要素の値は分からない。1回の繰り返しの中では追う。契約に量化子があれば、それを手がかりに推論する（4.16） |

次のものは追わない。

- 長さを決めて宣言した配列（`var a: int[10];`）、浮動小数点数と `struct` の要素
- ポインタを通して、同じ配列を `int[]` と `long[]` のように違う幅で使うときの要素
- 1つの経路で読み書きした要素のうち、最近の24個より前のもの

分からない値でも、`if` で確かめた後は分かったことを使う。`let n: int = atoi(s); if (n > 0) a.withdraw(n);` は、コンパイル時に成り立つと分かる。

**桁あふれ**: まず、整数は桁あふれしないものとして検証する。その前提がないと成り立つと言えない条項は、警告を出し、実行時の検査を残す（4.13）。

### 4.7 実行時の検査の順序

コンパイル時に判定できなかった条項は、メソッドを呼んだときに次の順で検査する。

1. 引数を評価する
2. `invariant` を検査する
3. `requires` を検査する
4. `old` の値を保存する
5. 本体を実行する
6. `ensures` を検査する
7. `invariant` を検査する

- 6と7は、すべての終了経路で、戻り値が決まり、ローカル変数を解放した後に行う。
- コンストラクタでは2と4を行わない。
- 同じ種類の条項は、書いた順に検査する。`spec trait` の条項は `spec impl` より先に検査する。
- 同じ型の `impl` の中で `this` に対して呼ぶ場合、2と7は行わない。途中で一時的に崩れた状態を許すためである。`requires` と `ensures` は常に検査する。
- 違反があれば、内容を標準エラーに出力し、0以外の終了コードでプログラムを終了する。回復はできない。

### 4.8 実行時検査の無効化

`--no-contracts` を付けると、契約の実行時検査を生成しない。条件式は純粋なので、違反のないプログラムの結果は変わらない。コンパイル時の検証は、このオプションに関係なく行う。

`--no-verify` は逆に、コンパイル時の証明を省く。開発中のビルドを速くするためのオプションである。

- 省くのは、契約の証明（4.6）と、配列の添字、ゼロ除算、停止性、桁あふれの検査（4.11 から 4.13）である。Z3 も使わない。
- すべての条項を実行時に検査する。必ず違反する条項も、ビルドではエラーにならず、実行した時に失敗する。
- 構文、型、null 安全性と、`uses only`、`writes`、`spec.required` などの規則は、これまでどおり検査する。条件の表、`spec flow`、`spec relation` の検査も行う。
- `verify.strict`（4.14）を設定したファイルでも、証明できない条項はエラーにならない。
- `--no-contracts` と一緒に付けると、契約をビルドでも実行時にも検査しない。

### 4.9 含意

`A ==> B` は「A のときは B」を表し、`!A || B` と同じ意味である。

```dorothy
spec func discount(total: int, member: int) -> int {
    requires total >= 0;
    ensures member != 0 && total >= 10000 ==> result == 20;
    ensures member != 0 && total <  10000 ==> result == 10;
    ensures member == 0                   ==> result == 0;
}
```

- 値は0か1である。A が0なら B は評価せず、値は1になる。
- **優先順位**は `||` より低く、代入の `=` より高い。上の例にかっこは要らない。
- **右結合**である。`A ==> B ==> C` は `A ==> (B ==> C)` で、`A && B ==> C` と同じ意味になる。
- `||` や `&&` と同じく、式を書ける場所ならどこでも使える。契約と実装で、使える演算子を変えないためである。
- A で null でないと分かった値は、B でそのまま使える。`ensures p != null ==> result == p.hp;` と書ける。ただし `old(p.hp)` は、条件に関係なく呼び出しの前に評価するので、この書き方では使えない。

### 4.10 場合分けの検査

`ensures` が矛盾していないか、場合分けに漏れがないかを、`spec` だけで検査する。実装は要らず、未実装があっても、その一覧と一緒に報告する。

| 結果 | 条件 | 報告 |
|---|---|---|
| 漏れ | どの条件にも当てはまらない入力が見つかった | `contract.incomplete`（警告） |
| 矛盾 | どんな結果を返しても `ensures` を満たせない入力が見つかった | `contract.conflict`（エラー） |
| 証明不能 | 漏れや矛盾がないことも、あることも示せない | `contract.undecided`（警告） |

漏れと矛盾は、入力の値を1組示して報告する。

```text
shop.spec.dorothy:3:5: warning[contract.incomplete]: the cases of discount do not decide 'result' when total = 10000, member = -1
shop.spec.dorothy:9:5: error[contract.conflict]: 'n >= 0 ==> result == 1' and 'n <= 0 ==> result == 2' of sign cannot hold together when n = 0
```

入力は、`requires` と `invariant` を満たすものだけを考える。

**漏れを調べる場合**

次のときだけ、場合分けとみなして調べる。

- 同じ対象（`result` か `this.status` のようなプロパティ）を `==` で決める含意が2つ以上あり、決める値が2通り以上ある。
- その対象を、条件なしの `ensures` が `==` で決めていない。

一部の条件だけを書く契約も正しい。含意が1つだけの契約や、`a == 0 ==> result == 0` と `b == 0 ==> result == 0` のように同じ結果を並べた契約は、場合分けではなく個別の性質を述べていることが多いので、調べない。条件ごとに違う値を決めていれば、全体で1つの対応表を書いているとみなせる。この区別は式から読み取れるので、まとまりを示す構文は設けない。

それでも、残りをわざと決めていないことがある。そのため漏れはエラーにせず、警告にとどめる。決めないことを示すには、残りの条件を書く。右辺が常に成り立つので、何も求めない。

```dorothy
ensures n > 0  ==> result == 1;
ensures n < 0  ==> result == 2;
ensures n == 0 ==> 1;              // 0 のときの結果は決めない
```

漏れを調べるとき、当てはまる条件として数えるのは、その対象に触れる含意と、右辺が結果に触れない含意である。

**矛盾を調べる場合**

- すべての `ensures` と、呼び出しの後に成り立つべき `invariant` を対象にする。含意でない条項も含む。
- 条件が重なるだけでは報告しない。`a <= b ==> result == a` と `a >= b ==> result == b` は、重なる `a == b` で同じ結果になるので正しい。
- その契約を満たす実装は存在しないので、エラーにする。
- 条件なしの条項は、`ensures old(this.status) == Draft && this.status == Sent;` のように、それだけで入力を絞ることがある。このときは、絞った後の入力だけを考える。その範囲を呼び出し側が守るかは、実装の検証（4.6）で確かめる。

**呼び出しで変わる値**

`this.hp` は呼び出しの後の値、`old(this.hp)` は前の値である。`writes` が許さず、契約が変化を述べてもいないプロパティは、前後で同じ値とみなす。変わりうるプロパティを `old` なしで条件に使うと、入力の条件とはいえないため、証明不能になることがある。入力で場合を分けるなら `old` を付けるか、`writes` で変えないことを示す。

**証明不能になるもの**

- 浮動小数点数の比較、メソッドや関数の結果、配列の要素、`weak` のフィールド、定数でない値どうしの掛け算、正の定数以外での割り算に依存する条件
- 条件の組み合わせが多すぎる契約

含意を使わない契約では、確定した矛盾だけを報告する。判定できない条項は、実装の検証（4.6）で `contract.unproved` になる。

同じ式は同じ値とみなすので、`this.isVip()` と `!this.isVip()` に分ければ漏れはないと分かる。実数の定数は、値が同じときだけ同じとみなす。`0.5` と `0.50` は同じで、`0.0000001` と `0.0000002` は違う。浮動小数点数には、どの大小比較も成り立たない NaN がある。そのため `x >= 1.5` と `x < 1.5` では証明できず、`x >= 1.5` と `!(x >= 1.5)` と書く。

`spec flow` の型の値は、そのフローの状態のどれかとみなす。整数の結果は、桁あふれしないものとして調べる。

### 4.11 配列の添字とゼロ除算

契約の条項とは別に、次のことをコンパイル時に検証する。方法と前提は 4.6 と同じである。

| 対象 | 成り立つべきこと |
|---|---|
| 配列の要素の読み書き `a[i]` | `0 <= i && i < a.length` |
| 長さを決めて宣言したローカルの配列（`var a: int[10];`）の要素 | `0 <= i && i < 10` |
| 整数の `/` と `%` | 除数が0でない |

結果は、確定した違反と、判定できない場合とで、コードを分ける。成り立つと分かれば何も出さない。

| コード | 条件 |
|---|---|
| `array.bounds` | 範囲外になる値が見つかった |
| `array.unproved` | 範囲内だと証明できない |
| `division.zero` | 除数が0になる値が見つかった |
| `division.unproved` | 除数が0でないと証明できない |

```dorothy
func get(a: int[], i: int) -> int { return a[i]; }   // array.bounds
func div(a: int, b: int) -> int { return a / b; }    // division.zero
func sum(a: int[]) -> int {
    var s: int = 0;
    var i: int = 0;
    for (i = 0; i < a.length; i = i + 1) { s = s + a[i]; } // 成り立つ
    return s;
}
```

```text
main.dorothy:1:45: warning[array.bounds]: 'a[i]' in get is out of bounds when i = -1, a.length = 0
main.dorothy:2:44: warning[division.zero]: 'a / b' in div divides by zero when b = 0
```

- 位置は、`[`、`/`、`%` の位置である。
- `if` で確かめるか、`requires` に条件を書けば、診断は出ない。
- **重大度**: 既定では、どれも警告である。既存のコードを止めないためである。コードごとに `.dorothy/settings.json` の `verify.rules` でエラーにも無効にもできる（[プロジェクト設定](settings.md)）。適用する設定は、式のあるファイルの場所から決める。
- **対象の関数**: 契約のない関数、メソッド、コンストラクタ、`main`、`example` も対象にする。契約の条項の中の式は、その契約を持つ関数の側で報告する。呼び出し側では報告しない。
- **実行時の検査**: 証明できた場合も、配列の範囲と整数の除数の検査は省かない。この検証は、整数が桁あふれしないことなどを前提にし、契約と違って桁あふれの可能性を報告しないためである。範囲外の添字（長さを決めて宣言した配列では `&a[i]` も含む）は `IndexOutOfBoundsException`、0での除算は `ArithmeticException` を表示し、終了コード1でプログラムを終了する。VM とネイティブ、最適化の有無で結果は変わらない。
- 1つの経路で範囲外になりうると報告した後は、そのアクセスが成功したとみなして続ける。同じ `a[i]` を何度も報告しないためである。除数も同じである。長さを決めて宣言した配列と、契約の条項の中の式では、そうみなさない。
- C 関数の結果で分岐した先やループの中など、その経路を通るとは限らない場所は、反例があっても確定した違反とはせず、`unproved` にする。

次のものは判定できない。

- 値の分からない配列の要素を添字にした場合と、配列の配列の内側の長さ
- 長さが同じはずの別の配列の添字。`this.keys` の範囲で確かめた `i` を `this.values[i]` に使う場合などである。長さが等しいことを `requires` か `invariant` に書く（下の「長さの等しい配列」）
- 比較の結果を `*` でつないだ条件。`&&` を使う
- 4.6 で判定できないものに依存する場合

**長さの等しい配列**

2つの引数やフィールドは、同じ配列を参照しているかもしれない。同じ配列なら、一方への `push` と `remove` で、もう一方の長さも変わる。検証器は、同じ配列の場合と違う配列の場合の両方を調べ、どちらでも成り立つ条項を証明する。

```dorothy
// invariant this.names.length == this.codes.length;
func add(name: int, code: int) { this.names.push(name); this.codes.push(code); } // 成り立つ: 同じ配列でも、長さは等しい

// requires i >= 0 && i < a.length;
func get(a: int[], b: int[], i: int) -> int { b.push(1); return a[i]; }          // 成り立つ: 長さは減らない

// invariant this.a.length == 3;
func grow() { this.b.push(1); }                                                  // 警告: this.a と同じ配列なら、4になる
```

```text
main.spec.dorothy:4:5: warning[contract.unproved]: 'this.a.length == 3' in C.grow will be checked when the program runs, because two references may be to the same object, unless a contract requires 'this.a != this.b'
```

- 長さが違うと分かっている配列は、違う配列である。`requires a.length > b.length;` があれば、`b.push(1);` の後も `a` の長さは変わらない。契約のある関数に渡した後も、違う配列だと分かる。
- いつも違う配列なら、警告が示すとおり、`this.a != this.b` を `invariant` に（引数なら `a != b` を `requires` に）書く。
- 3つ以上の配列の長さが等しいことは、すべてに1つずつ `push` しても、そのうちの2つだけが同じ配列なら成り立たない。どの2つも違うことを、`this.a != this.b && this.a != this.c && this.b != this.c` のように書く。
- ループの中の `push` と `remove` も同じように調べる（4.6 の「ループ」）。`while (i < n) { a.push(0); b.push(0); i = i + 1; }` の後も、2つの長さは等しい。

次のものは検査しない。

- `pointer` と `string` への `[ ]`。大きさが分からないので、実行時にも検査しない
- 浮動小数点数の割り算。0で割っても停止しない
- `-9223372036854775808 / -1` の桁あふれ。実行時には、商は `-9223372036854775808`、剰余は0になる
- 複雑すぎてたどれない関数の残りの部分。関数の位置に `unproved` を1つ出す

### 4.12 停止性

`ensures` が約束するのは、関数が終わったときのことだけである。終わらない関数には、どんな `ensures` を書いても反例がない。そこで、ループと再帰が必ず終わるかを、条項とは別に検証する。

| コード | 条件 |
|---|---|
| `termination.never` | 終わらないと確定した |
| `termination.unproved` | `ensures` のある関数が、必ず終わると証明できない |

```dorothy
// ensures result == 7;
func r(n: int) -> int { return r(n); }                                         // termination.never
// ensures result == 2;
func f(n: int) -> int { while (1 == 1) { n = n + 0; } return 1; }              // termination.never
// ensures result == 1;
func g(n: int) -> int { while (n != 1) { if (n % 2 == 0) n = n / 2; else n = 3 * n + 1; } return n; } // termination.unproved
// ensures result >= 1;
func fact(n: int) -> int { if (n <= 1) return 1; fact(n - 1); return 1; }      // 終わる
```

```text
main.dorothy:2:32: warning[termination.never]: 'r' never returns, because it always calls itself
main.dorothy:4:25: warning[termination.never]: the loop in f never ends
main.dorothy:6:25: warning[termination.unproved]: 'g' may not return, because the loop at main.dorothy:6:25 may never end, and its 'ensures' only holds when it returns
```

**終わることの証明**

繰り返しや再帰のたびに減り、0より小さくなる前に終わる値を、コンパイラが探す。注釈は書かない。候補にするのは次の値である。

- ループでは、条件と、本体の `if` で比べている2つの値の差。`i < n` なら `n - i`
- 再帰では、整数の引数と、本体の `if` で比べている引数どうしの差

1つの値がいつも減らなくてもよい。2つの値のどちらかが減り、もう一方が増えない場合や、`ack(m - 1, k)` と `ack(m, n - 1)` のように、前の値が減るときに後の値が増える場合も証明できる。互いに呼び合う関数は、まとめて調べる。`any` を通す呼び出しでは、その trait を実装するすべての型のメソッドを呼ぶとみなす。

**終わらないことの確定**

- ループでは、条件が成り立つ状態でそのループに着く値があり、条件が成り立つ限り、1回繰り返した後も必ず条件が成り立つ。途中に `return` もない
- 再帰では、どの経路でも自分か、同じように戻らない関数を呼ぶ。または、副作用のない関数が、受け取ったのと同じ値で自分を呼ぶ

桁あふれで終わるかもしれない `while (n > 0) { n = n + 1; }` や、ほかのループの中か後にあるループは、確定とはしない。

**報告する範囲**

- `termination.unproved` は、`ensures` のある関数だけで報告する。`ensures` のない関数は、終わった後のことを約束していないからである。
- `ensures` のある関数が、終わると証明できない関数を呼べば、呼ぶ側も報告する。間に `ensures` のない関数があっても同じである。条項の中で呼ぶ関数も含む。診断がなければ、呼ぶ先も含めて証明できたことになる。
- `termination.never` は、`ensures` のない関数でも報告する。条件の変数を進め忘れたループや、引数を変え忘れた再帰は、契約がなくても誤りだからである。
- **意図して終わらないループ**: `while (1 == 1)` のように、条件に定数だけを書いたループは、意図したものとみなし、`ensures` のない関数では報告しない。`while (this.running == 1)` のようなメインループは、終わると証明できないが、関数に `ensures` がなければ報告しない。印を付ける構文は設けない。
- **位置**: 原因のループか、再帰の呼び出しの位置である。`related` に、対象の関数と最初の `ensures` の位置を示す。
- **重大度**: 既定では、どちらも警告である。コードごとに `verify.rules` で変更できる（[プロジェクト設定](settings.md)）。適用する設定は、原因のあるファイルの場所から決める。ライブラリの中のループを、利用する側のコードで報告しないためである。

この範囲は、`example/` と `frameworks/` で診断の件数を数えて決めた。すべての関数で報告すると `termination.unproved` が203件になる。イベントを待つループ、リストをたどるループ、構文解析のループなど、ほとんどは正しいコードである。`ensures` のある関数に限ると27件で、原因はすべてフレームワークの中にある。`termination.never` は、どちらの場合も0件だった。

**前提**: C 関数は終わるとみなす。整数は桁あふれしないものとみなす（4.6）。「終わらない」は、関数が呼び出し元に戻らないという意味で、`exit` などでプログラムが終わる場合を含む。

次のものは、終わっても証明できない。

- `n = n.next` のように参照をたどるループ。輪になっていないことは分からない
- C 関数の結果、浮動小数点数、ポインタで決まる条件。掛け算で決まる条件のうち、`i * i <= n` のように 4.6 の「掛け算」の規則で足りるもの以外
- 条件で使う配列の長さが、ループの中で変わりうる場合。別の配列への `push` も、同じ配列かもしれないとみなす
- 構文解析の位置のように、呼んだメソッドの中で進む値。メソッドの `ensures` に、値が増えることを書けば使える
- 複雑すぎてたどれない関数

減る値を書く `decreases` のような構文はない。

### 4.13 桁あふれ

整数は固定幅で、範囲を超えると折り返す。次の契約は、`n` が `int` の最大値のとき成り立たない。

```dorothy
// ensures result > n;
func inc(n: int) -> int { return n + 1; }
```

そこで、桁あふれしないという前提がないと証明できない条項を、計算の位置とともに報告する。

| コード | 条件 |
|---|---|
| `overflow.range` | 条項の証明に必要な計算が、型の範囲を超える値が見つかった |
| `overflow.unproved` | 条項の証明に必要な計算が、型の範囲に収まると証明できない |

```text
main.dorothy:2:36: warning[overflow.range]: 'n + 1' in inc does not fit in int when n = 2147483647, so 'result > n' of inc will be checked when the program runs
```

`requires n < 2147483647;` のように範囲を限るか、`if` で確かめれば、診断は消え、実行時の検査もなくなる。

**範囲を確かめる場所**

`+`、`-`、`*` は、変数の型に関係なく `long` で計算し、格納するときに変数の型へ縮める。そのため、確かめる場所は2つある。

| 場所 | 範囲 |
|---|---|
| `int` か `char` への格納。代入、宣言、引数、フィールド、戻り値 | `int` は -2147483648 から 2147483647、`char` は -128 から 127 |
| `+`、`-`、`*` の結果 | `long` の -9223372036854775808 から 9223372036854775807 |

- `int` どうしの計算は、途中で `int` の範囲を超えてもよい。`(a + b) / 2` を `int` に格納しても桁あふれしない。
- `long` を `int` に格納する場合も対象である。収まらない値は、下位の桁だけが残る。
- コンパイル時に分かる整数が収まらなければ、契約に関係なくエラーにする（次の「コンパイル時に分かる整数」）。
- 型を書かない `let m = n + 1;` の `m` は `long` なので、`n` が `int` なら桁あふれしない。
- 条項の中の計算も `long` で行う。`n` が `long` なら、`ensures n + 1 > n` は成り立たないことがある。

**コンパイル時に分かる整数**

整数リテラルと、整数リテラルだけの `+`、`-`、`*`、`/`、`%` の値が、格納する型の範囲に収まらなければ、`integer.range` のエラーにする。契約の有無と設定には関係しない。

```text
main.dorothy:1:22: error[integer.range]: 5000000000 cannot be used as variable 'x', because an int holds numbers from -2147483648 to 2147483647 (in main)
```

- **対象**: 変数の初期化、代入、引数、戻り値、フィールド、配列の要素、`push` と `remove` の引数、ポインタを通した書き込み。
- **範囲**: 上の表と同じである。`long` への格納も調べるので、`9223372036854775807 + 1` はエラーになる。途中の `+` と `-` が `long` の範囲を超えても、結果が収まればよい。
- **対象にしないもの**: C 関数の引数、比較（`requires` と `ensures` の中を含む）、実数型への格納。
- **計算で決まる値**: 変数や関数の結果を使う値は、コンパイル時に分かる場合も対象にしない。`let n = 5000000000; let x: int = n;` は今までどおり許し、`x` には下位の32ビットの 705032704 が入る。すべてをエラーにすると、`i = i + 1` のような正しいコードの大半に変換の記述が必要になるためである。契約の証明に関わるときだけ、`overflow.range` などで報告する。
- **`char` の128から255**: エラーにする。`char` は符号付きなので、`let c: char = 200;` の直後に `c == 200` が成り立たなくなるためである。バイトの200は `200 - 256` と書ける。文字列で初期化する `char[n]` では、ASCII 以外の文字のバイトも使え、-128 から -1 の値になる。

**証明の方法**

1. 桁あふれしないものとして関数をたどる。計算のたびに、結果が範囲に収まるかを、変数の範囲と、そこまでの条件から調べる。
2. 収まると言えない計算に頼る証明があれば、その計算の結果を「型の範囲の、分からない値」として、関数をもう一度だけたどる。それでも成り立つ条項は、桁あふれに関係なく成り立つので、何も報告せず、実行時の検査も生成しない。
3. 2で成り立つと言えない条項には実行時の検査を残し、原因の計算を報告する。

- `contract.unproved` を報告した条項については、桁あふれを報告しない。どちらの場合も、実行時に検査する。
- 1つの計算が複数の条項に関わる場合は、1つにまとめて報告する。
- **位置**: 演算子の位置である。演算子がなければ文の位置とする。`related` に条項の位置を示す。
- **重大度**: 既定では、どちらも警告である。コードごとに `verify.rules` で変更できる（[プロジェクト設定](settings.md)）。適用する設定は、計算のあるファイルの場所から決める。`"off"` にしても、実行時の検査は残る。

**対象**: 契約の証明に関わる計算だけを対象にする。契約のない関数の計算と、条項の成否に関係しない計算は報告しない。桁あふれは実行を止めず、すべての計算を対象にすると、`i = i + 1` のような正しいコードの大半に注釈が必要になるためである。配列の添字（4.11）と停止性（4.12）は、今も桁あふれしないことを前提にし、可能性があっても報告しない。

既定を警告にしたのは、`example/` と `frameworks/` で出るのが4か所だけだったからである。`overflow.range` が2か所（`class_demo.dorothy` と `trait_demo.dorothy` の、上限のない引数を足す計算）、`overflow.unproved` が2か所（`fibonacci.dorothy` と、Glinda の `GlindaBuffer.push`）で、どれも実際に桁あふれしうる。

次のものは、桁あふれしなくても証明できない。

- C 関数の結果、値の分からない配列の要素、契約に範囲を書いていない関数の結果を使う計算。`if` で範囲を確かめれば証明できる
- 4つを超える値の積や、展開すると項が多すぎる積。結果は、型の範囲の分からない値とみなす
- 変数の関係を推論できないループ（4.6）の中の計算
- `long` の限界に近い値どうしの、複雑な条件

配列の長さは、メモリーの上限から、`int` の範囲に収まるとみなす。`-9223372036854775808 / -1` は検査しない（4.11）。

### 4.14 Strict Contracts モード

証明できない契約を、警告ではなくエラーにする。「すべての契約が静的に証明されていること」を CI の条件にするためのモードで、既定では無効である。次のどちらでも有効にできる。

| 指定 | 対象 |
|---|---|
| `.dorothy/settings.json` の `verify.strict` を `true` にする | その設定が適用されるファイル。通常のビルドと `dorothy check` の両方 |
| `dorothy check --strict` | 検査するファイルと同じ設定が適用されるファイル。どちらにも設定がない場合も、同じとみなす |

`--strict` は、検査するファイルの設定に `verify.strict` を加えるのと同じである。そのため、`verify.strict` が `false` でも有効になる。

**エラーになるもの**

| コード | 位置（適用する設定を決めるファイル） |
|---|---|
| `contract.unproved` | 条項。`requires` では呼び出し |
| `flow.unproved` | 操作の契約か、フローの遷移（[spec flow 仕様書](spec-flow.md)） |
| `overflow.range`、`overflow.unproved` | 計算。`verify.rules` の重大度より優先し、`"off"` でもエラーにする |

- 診断コードは変わらない。仕様違反（`contract.requires`、`contract.ensures`、`contract.invariant`）とは、コードで区別できる。
- 通常は警告なしに実行時の検査が残る、次の条項も `contract.unproved` のエラーにする。これにより、対象のファイルには実行時の検査が必要な条項が残らない。
  - `main` の `requires`。プログラムの中に呼び出しがないので、証明できない
  - 配列の `length` を使う `invariant`。配列を共有する他のコードが長さを変えうるので、メソッドの開始時に検査が残る
- `array.unproved`、`division.unproved`、`termination.unproved` は契約の条項ではないので、対象にしない。エラーにするには `verify.rules` に書く。`contract.undecided` と `relation.unproved` も対象にしない。

**例外**: 自分の設定を持つライブラリのように、モードの対象にならないファイルでは、警告のままにする。検査するファイルがモードの対象なら、例外があることを必ず示す。警告に例外の理由を加え、`verify.rules` で `"off"` にした桁あふれも警告として表示する。

```text
lib/l.spec.dorothy:1:55: warning[contract.unproved]: 'result > 0' in f will be checked when the program runs, because the value of 'a[0]' is not known; not an error, because lib/.dorothy/settings.json does not set 'verify.strict'
```

型や関数ごとに例外を認める構文はない。

### 4.15 証明できた割合

`dorothy check` は、契約の検証結果の集計を最後に表示する。警告のない契約が、証明できたのか、そもそも書かれていないのかを区別するためである。

```text
contracts: 8 proved, 1 unproved, 0 may overflow, 0 violated (88% proved); 6 of 13 functions without a contract
```

| 表示 | 意味 |
|---|---|
| `proved` | すべての入力で成り立つ |
| `unproved` | 証明できない。実行時に検査する |
| `may overflow` | 桁あふれのため、実行時の検査が残る（4.13） |
| `violated` | 仕様違反 |
| `functions without a contract` | 実行時に検査しうる条項が1つもない関数、メソッド、コンストラクタ。`main`、C 関数、`example` は数えない |

**数え方**

- ソースに書いた条項1つを1と数える。`invariant` が関わるメソッドや、`requires` を満たすべき呼び出しがいくつあっても、1つである。結果が分かれる場合は、`violated`、`unproved`、`may overflow`、`proved` の順に、先に当てはまるものとする。
- `spec trait` の条項も1つと数え、実装するすべての型で成り立つときだけ `proved` とする。実装する型がなければ、`ensures` は数えない。
- 呼び出しが1つもない `requires` は、違反しようがないので `proved` とする。
- `main` の `requires` と、配列の `length` を使う `invariant` は、警告がなくても実行時の検査が残るので `unproved` とする（4.14）。
- `verify.rules` で `"off"` にした桁あふれも数える。
- import したファイルも含め、読み込んだすべての条項を数える。場合分けの検査（4.10）と `spec flow` の結果は含めない。
- 割合は、全体に対する `proved` の割合で、端数は切り捨てる。100% になるのは、すべて証明できたときだけである。

次の行に、外部の証明器 Z3 を使ったかどうかを示す（[Z3 の利用](z3.md)の 5.5）。

条項が1つもなければ、割合の代わりに `contracts: none` と表示する。検証の前の段階でエラーになれば、`contracts: not verified because of the errors above` と表示する。

`--stats` を付けると、型と関数ごとの内訳を標準出力に示す。メソッドと `invariant` は型にまとめる。

```text
Order: 5 proved, 1 unproved, 0 may overflow, 0 violated (83% proved); 0 of 4 functions without a contract
Payment: none; 1 of 1 function without a contract
```

`--json` では、`code` が `contract.summary`、`severity` が `info` の1行を最後に加える。問題の報告ではないので、終了コードには影響しない。`contracts` に件数を、その中の `units` に型と関数ごとの内訳を示す。条項がなければ `percent` を省く。検証できなかった場合は、この行を書かない。

```json
{
  "code": "contract.summary",
  "severity": "info",
  "message": "contracts: 1 proved, 1 unproved, 0 may overflow, 0 violated (50% proved); 0 of 1 function without a contract",
  "contracts": {
    "proved": 1, "unproved": 1, "overflow": 0, "violated": 0, "percent": 50, "functions": 1, "withoutContract": 0,
    "units": [
      { "name": "f", "proved": 1, "unproved": 1, "overflow": 0, "violated": 0, "percent": 50, "functions": 1, "withoutContract": 0 }
    ]
  }
}
```

### 4.16 量化子

`forall` は範囲のすべての数について、`exists` は少なくとも1つの数について、条件が成り立つことを表す。

```dorothy
spec func largest(a: long[]) -> long {
    requires a.length > 0;
    ensures forall i in 0..a.length : a[i] <= result;
    ensures exists i in 0..a.length : a[i] == result;
}
```

- 範囲は必ず書く。`low..high` は `low` 以上 `high` 未満で、**上端を含まない**。範囲を省くと、実行時に検査できない条項になるためである。
- **空の範囲**（`high <= low`）では、`forall` は成り立ち、`exists` は成り立たない。
- 条件は、できるだけ右まで続く。`forall i in 0..n : a[i] > 0 && b[i] > 0` の条件は `&&` の右側も含む。短くするには、全体をかっこで囲む。
- 変数の型は `long` で、代入はできない。引数、外側の量化子の変数、`result`、`old` と同じ名前は使えない（`contract.name`）。
- 範囲の両端は整数、条件は4.1の条件式である。両端には外側の量化子の変数を使える。整列は `forall i in 0..a.length : forall j in i + 1..a.length : a[i] <= a[j]` と書く。
- `!`、`&&`、`==>` などと組み合わせられる。
- 使えるのは `requires` と `ensures` である。`old(...)` の中、`example` の `expect`、`invariant` では使えない。`invariant` は、メソッドを呼ぶたびに前後で検査し、配列の要素も使えないためである。

**構文について**: `..` は `spec relation` の多重度（`0..*`）と同じ記号だが、あちらは上限を含む。量化子で上端を含めないのは、`0..a.length` がそのまま配列の添字になり、`while (i < n)` と同じ範囲になるためである。

**コンパイル時の検証**

| 使い方 | 証明できること |
|---|---|
| 条項が、範囲のすべてで成り立つことを示す（`ensures` の `forall` など） | 範囲の中の、値の分からない1つの数について成り立てば、すべてで成り立つ |
| 仮定した `forall` を使う | コードや条項が読む要素の添字に当てはめる。`requires forall i in 0..a.length : a[i] > 0` があれば、範囲内の `a[k]` は正である。要素を書き換えた後は、書き換えた要素だけを除いて使う |
| 両端の差が8以下の定数 | 1つずつ調べる |
| 空の範囲 | 条件を調べずに決まる |

成り立たない `exists` は、すべての数で条件が成り立たないことなので、仮定した `forall` と同じように使う。`forall` の違反では、成り立たなかった数も示す。

```text
s.spec.dorothy:3:5: error[contract.ensures]: 'forall i in 0..n : i < 5' in f does not hold when n = 6, i = 5
```

次のものは、`contract.unproved` の警告を出し、実行時に検査する。

- ループの中と後の要素のうち、次の「ループと配列」で推論できること以外。
- 仮定した `forall` の条件の中に `exists` があるもの（逆も同じ）。分かることは使わないが、誤って成り立つとも違反とも言わない。
- 仮定した `forall` の条件が、契約だけを使う関数の結果、量化子の変数で値が変わる浮動小数点数、オブジェクトのフィールドを通した要素（`a[i].x`）、変数での割り算を使うもの。
- 仮定した `forall` と合わない反例かもしれないもの。反例を確定できるのは、仮定した量化子の範囲がすべて空になる場合だけである。
- 当てはめる添字が16個を超えるものや、読み書きが多く、同じ要素かどうかの場合分けが上限を超えるもの。[Z3](z3.md) があれば、添字を選ばずに `forall` のまま渡すので、さらに証明できることがある。

**ループと配列**

ループが配列を埋めた結果や、調べた結果は、契約の量化子を手がかりに推論する。注釈は要らない。次の関数は、どれも証明できる。

```dorothy
// ensures forall i in 0..a.length : a[i] == 0;
func all(a: int[]) -> int { var i: int = 0; while (i < a.length) { a[i] = 0; i = i + 1; } return 0; }

// ensures forall i in 0..result.length : result[i] == 1;
func make(n: int) -> int[] { let a: int[] = []; var i: int = 0; while (i < n) { a.push(1); i = i + 1; } return a; }

// ensures result < 0 ==> forall i in 0..a.length : a[i] != x;
func find(a: int[], x: int) -> int { var i: int = 0; while (i < a.length) { if (a[i] == x) return i; i = i + 1; } return -1; }
```

- 推論するのは、その関数の `ensures` と `requires` にある量化子の範囲の片方の端を、ループの変数に置き換えたものである。`0..a.length` からは `0..i`、`i..a.length`、`i + 1..a.length` を作る。元の範囲のままのものも調べる。`exists` からは、「範囲のどの数でも成り立たない」を作る。
- `result` は、`return m;` のように返す変数で置き換える。式やフィールドを返す場合は推論しない。
- `push` を呼ぶループでは、配列の長さと変数の差が一方向に変わることも推論する。`result.length == a.length` のような条項に使う。これも、契約に量化子がある関数だけで行う。
- ループに入る時点で成り立つことと、成り立つ状態から1回繰り返した後も成り立つことを、両方とも確かめたものだけを使う。途中の `return` では、そこまでに分かったことを使って条項を調べる。

次のものは証明できず、警告を出して実行時に検査する。

- **入れ子のループが、要素を書き換えるもの**（整列など）。外側と内側で別の不変条件が要り、契約の量化子の端を置き換えるだけでは得られない。内側のループが要素を書き換えなければ、外側のループは扱える。
- `forall i in 0..a.length : b[i] == a[i]` のように2つの配列を比べる条項で、`a` と `b` が同じ配列かもしれないもの。`requires a != b;` と書けば証明できる。
- 契約にない中間の事実が要るもの。例えば、初めに埋めた値を、次のループで使う関数で、初めの値が契約に書かれていない場合である。呼ぶ関数の `requires` にだけ量化子がある場合も同じである。
- `exists` が成り立つことを、ループの後で示すもの（最大値が配列の中にあることなど）。
- 1つのループで調べる候補の上限（32個）か、手間の上限を超えるもの。

**実行時の検査**: 範囲を `low` から順に調べ、結果が決まった所で止まる。両端は初めに1度だけ計算する。

- 手間は、範囲の長さに比例する。入れ子では、それぞれの長さの積になる。長さ `n` の配列の整列を上の書き方で調べると、約 `n * n / 2` 回になる。
- 範囲が長くても、**検査を省いたり、途中で打ち切ったりしない**。黙って省くと、警告の出た条項を実行時に確かめるという約束（10章）が崩れるためである。条項が実行時の検査になることは、`contract.unproved` の警告で必ず分かる。
- 手間が問題になるときは、隣どうしだけを比べる（`forall i in 1..a.length : a[i - 1] <= a[i]`）など、入れ子を減らして書く。Strict Contracts モード（4.14）にすれば、実行時の検査が残らないことを確かめられる。`--no-contracts`（4.8）は、実行時の検査をすべて除く。
- 条件の中の添字が範囲外なら、ほかの条項と同じように、そこでプログラムが終わる（4.11）。

場合分けの検査（4.10）では、量化子の中身を調べない。

### 4.17 再帰関数

再帰の呼び出しでは、まず契約だけを使う。それで証明できない条項、添字、除数が残った関数だけを、次の2つの方法でもう一度調べる。注釈は要らない。

| 方法 | 内容 |
|---|---|
| 展開 | 呼び出しを、関数の本体で置き換える。引数が定数なら16段まで、そうでなければ2段まで |
| 帰納法 | 呼び出しの結果についての条件を、引数が何であっても成り立つこととして証明する。再帰の呼び出しの結果では成り立つと仮定して、本体を1回たどる |

```dorothy
func sum(n: long) -> long { if (n <= 0) return 0; return n + sum(n - 1); }

// ensures result == 15;
func five() -> long { return sum(5); }                                    // 成り立つ: 展開

// requires n >= 0 && n <= 1000; ensures result == sum(n);
func up(n: long) -> long { if (n < 1) return 0; return up(n - 1) + n; }   // 成り立つ: 展開と、up 自身の契約

// requires n >= 0 && n <= 1000; ensures 2 * result == n * (n + 1);
func closed(n: long) -> long { return sum(n); }                           // 成り立つ: 帰納法
```

- どちらの方法でも、同じ引数で呼んだ結果は同じ値とみなす。
- 展開して値が1つに決まり、条項に反すれば、エラーにする。帰納法で証明できないだけなら、警告のままにする。
- 自分の `ensures` を証明するときの自分の呼び出しは、契約で置き換える。`ensures` を書けば、それが帰納法の仮定になる。

**対象にする関数**

次のすべてを満たす再帰関数だけを、展開と帰納法に使う。満たさない関数は、契約だけを使う。

- **必ず終わる**: 4.12 の方法で、桁あふれしないという前提を置かずに証明できる。終わらない関数では、`f(n) == f(n) + 1` のような矛盾から、何でも証明できてしまうためである。引数に条件が要るなら、`requires` に書く。`if (n == 0) return 1; return odd(n - 1);` は、`requires n >= 0` がなければ対象にならない。
- **結果が引数だけで決まる**: 型に属さない関数で、引数と戻り値が整数（`char`、`int`、`long`）であり、本体が整数の計算、比較、`if`、ローカル変数、関数の呼び出しだけでできている。フィールド、配列、ポインタ、浮動小数点数、文字列、ループ、C 関数を使う関数は、副作用がなくても対象にしない。
- **呼ぶ先も同じ条件を満たす**: 互いに呼び合う関数は、まとめて終わると証明できれば対象にする。
- **契約が循環しない**: `f` の契約が `g` を呼び、`g` の契約が `f` を呼ぶような関数は対象にしない。互いを根拠にして、どちらも成り立つことになってしまうためである。

条項の中の呼び出しで `ensures` を使う条件は、4.1 と同じである。

**桁あふれ**: 4.13 と同じ方法で扱う。再帰の途中の計算が桁あふれしうれば、`overflow.unproved` を報告して、実行時の検査を残す。範囲はコンパイラが推論しないので、結果の範囲を再帰関数の `ensures` に書く。上の例で桁あふれの警告をなくすには、次の契約が要る。

```dorothy
spec func sum(n: long) -> long {
    requires n >= 0 && n <= 1000;
    ensures result >= 0 && result <= 1000 * n;
}
```

**上限**: 展開は1つの関数について200回、帰納法は12回までで、それぞれ手間にも上限がある。時間では決めないので、結果はいつも同じである。上限を超えた場合は、契約だけを使った結果を報告する。

**証明できないもの**

- 帰納法の仮定だけでは足りない条件。`sum(n) != 50` のように、`sum(n - 1)` が 50 でないことからは導けないもの。`add(n, 0) == sum(n)` のように、再帰で変わる引数に定数を渡しているもの（次の「補題」で証明できる）
- ループの結果と再帰関数の結果が等しいこと
- 定数でない値での割り算や、3つ以上の値の積が必要なもの

**補題**

補題や、仕様専用の関数のための構文は設けない。今の `spec func` と契約で書けるので、1.2 の基準を満たさないためである。

- **補題**は、`ensures` で性質を述べる関数として書く。再帰で自分を呼べば、それが帰納法の仮定になる。証明したい所の前で呼ぶと、その引数での `ensures` を使える。
- **仕様専用の関数**は、契約の中で呼ぶだけの普通の関数として書く。純粋な関数は、どれも契約の中で呼べる（4.1）。

```dorothy
// requires ...; ensures add(n, a) == a + sum(n);
func add_is_sum(n: long, a: long) -> int {
    if (n <= 0) return 0;
    return add_is_sum(n - 1, a + n);
}

// requires n >= 0 && n <= 1000; ensures result == sum(n);
func total(n: long) -> long {
    add_is_sum(n, 0);   // add(n, 0) == 0 + sum(n)
    return add(n, 0);
}
```

自分で変更できる関数なら、補題を別に書くより、その関数の `ensures` に `result == a + sum(n)` と書く方がよい。証明できるものは同じで、呼び出しも増えない。

専用の構文がないことで失うのは、補題の呼び出しが実行ファイルに残り、実行の手間がかかることだけである。

## 5. 静的な制約

### 5.1 uses only

`T` のコンストラクタと `impl`、または関数の本体とシグネチャで、使ってよい名前を定める。書かなければ制限しない。

名前に書けるのは次のものである。

- `class`、`struct`、`trait`
- 型に属さない関数と、C 関数
- `stereotype`。その `stereotype` を付けたすべての型を表す

次のどれかがあれば、その型や関数を**使った**とみなす。

- フィールド、引数、戻り値、変数の型、`any`、`as` に型の名前を書いた
- その型の値のフィールドを参照した、またはメソッドを呼んだ。型を推論に任せた場合も含む
- コンストラクタか関数を呼んだ

自分自身、`exposes only` に書いた trait（`stereotype` のものを含む）、プリミティブ型、`string`、`Array` は、書かなくても使える。`Array` の要素の型は検査する。

**検査するのは直接の使用だけである。** `Invoice` が `Helper` を使い、`Helper` が `fopen` を呼ぶ場合、`Invoice` の違反にはならない。ただし、`Helper` を使うこと自体が `Invoice` の `uses only` で許可されていなければならない。許可した相手が何をするかは、相手の `spec` で縛る。相手の `trait` に `spec` がなければ、`uses.unspecified` の警告を出す。C 関数は、この警告の対象にしない。

この検査は、C ヘッダーの中身を読まない。そのため、C ヘッダーを import したプログラムでは、見つからない名前を C 関数とみなし、どこからも呼ばれていなければ `constraint.unknown` の警告を出す。

```dorothy
stereotype Repository {
    uses only {
        DomainLogic
        fopen
        fprintf
        fclose
    }
}
```

### 5.2 writes

書き込んでよいフィールドを定める。

**型と関数の場合**

- `T` のコンストラクタと `impl` は、`T` 自身のフィールドに書き込める。宣言は不要である。
- 他の型のフィールドに書き込むには、`writes TransformComponent.x` のように宣言する。相手の `spec` に、そのプロパティがなければならない（3.4）。
- 省略した場合は、他の型のフィールドに書き込めない。

すべての型に `spec` が必要なので（3.3）、宣言のない外部からの書き込みはすべてエラーになる。`main` の `spec` は任意だが、他の型のフィールドに書き込むなら、`spec func main()` に `writes` を書く。

**メソッドの場合**

- `spec` のメソッドに書くと、そのメソッドが書き込めるフィールドを、書いたものだけに制限する。自身のフィールドは `this.balance` と書く。
- `this` の別のメソッドを呼ぶ場合は、その中での書き込みも数える。
- 省略した場合は、型の範囲で書き込める。
- 他の型のフィールドを書く場合は、型の側の `writes` にも必要である。

**書き込みとみなすもの**

- フィールドへの代入
- フィールドが持つ `struct` のフィールドへの代入。`this.pos.x = 1` は `this.pos` への書き込みであり、`Point` に `spec` があれば `Point.x` への書き込みでもある
- フィールドが持つ配列への要素の代入、`push`、`remove`

他のオブジェクトのメソッドを呼び、その中で書き込まれた場合は、呼び出し側の書き込みとはみなさない。

次の書き込みは検出できない。

- 配列を変数や引数に渡し、その名前を通して行う変更
- `pointer` や C 関数を通す変更

### 5.3 exposes only

型の外から使えるメソッドと trait を定める。書かなければ制限しない。

- 書いたメソッドと `impl` は、存在しなければならない。なければ未実装とする。
- 書いていない固有のメソッドも定義できるが、呼べるのは同じ型の `impl` の中だけである。
- 書いていない trait は実装できない。`any` を通して、外部から呼べてしまうためである。
- コンストラクタは常に公開される。
- フィールドは対象にしない。型の外から参照できるフィールドは、プロパティとして書く（3.4）。

### 5.4 stereotype

設計上の役割に名前を付け、その役割の型に共通する制約をまとめる。役割の名前と制約はプロジェクトが決める。組み込みの `stereotype` はない。

| 書き方 | 意味 |
|---|---|
| `stereotype S for class`、`stereotype S for struct` | `S` を付けられるのは、`class` だけ、または `struct` だけである。省略すれば、どちらにも付けられる |
| `var 名前: 型;` | `S` の型は、このプロパティを必ず持つ |
| `var none;` | `S` の型は、外から参照できるプロパティを持たない |
| `func 名前(引数) -> 型;` | `S` の型は、このシグネチャのメソッドを必ず持つ |
| `uses only` | `S` の型が使ってよいもの（5.1） |
| `used only by` | `S` の型を使ってよいもの |
| `writes` | `S` の型が書き込んでよい、他の型のフィールドの上限（5.2） |
| `exposes only` | `S` の型が公開するもの（5.3） |

```dorothy
stereotype GameComponent {
    exposes only impl Component;
}

// 速度に応じて位置を更新する
spec class MoveComponent as GameComponent {
    uses only {
        Entity
        TransformComponent
    }
    writes {
        TransformComponent.x
        TransformComponent.y
    }
}
```

```dorothy
// 保存先を知っているのは、この役割の型だけである
stereotype Repository for class {
    var none;
    func count() -> int;
    used only by {
        ApplicationService
        main
    }
}

// 識別子で区別するもの
stereotype Entity for class {
    var id: int;
}
```

- 1つの型に付けられるのは1つだけである。
- `stereotype` と `spec` の制約は、**両方を満たさなければならない**。`spec` の側で制約を緩めることはできない。
- `stereotype` の `writes` は上限を示すだけで、書き込みを許可しない。他の型への書き込みには `spec` 側の宣言も必要である。`stereotype` で省略すれば、上限はない。
- `stereotype` の `writes` に `this` は使えない。
- `stereotype` は別の `stereotype` を引き継げない。
- 契約は書けない。契約は、個々の型のフィールドや引数に依存するためである。メソッドは `;` で終え、シグネチャだけを書く。
- 名前は、型や trait と同じ名前空間に属する。

**プロパティ**

- `stereotype` に書いたプロパティは、型の `spec` に書かなくても、型の外から参照できる（3.4）。役割に共通するものを、型ごとに繰り返さずに済ませるためである。
- 実装にない場合は未実装とし、型などが違えば `spec.signature` のエラーにする。`spec` にも同じプロパティを書いた場合は、両方が実装と一致しなければならない。
- `var none;` は、型の `spec` にプロパティを書くことを禁じる。実装が `spec` に書かないプロパティを持つことは妨げない。`var none;` と、プロパティの宣言は、同じ `stereotype` に書けない。

**メソッド**

- 固有のメソッドでも、trait のメソッドでもよい。
- 定めるのは、存在することとシグネチャだけである。外部に公開するかは `exposes only` で決まる。

**used only by**

`uses only` が使う側を縛るのに対し、使われる側から相手を縛る。`uses only` のない型や関数が新しく増えても、検査できる。

- 名前に書けるのは、`stereotype`、`class`、`struct`、型に属さない関数（`main` を含む）である。
- 「使った」の基準は 5.1 と同じで、直接の使用だけを検査する。違反は、使った側の位置に報告する。
- その型自身は、書かなくても使える。同じ `stereotype` の別の型は、書かなければ使えない。
- `main` も特別に扱わない。`main` で組み立てるなら、`main` を書く。
- `any` を通した使用は trait の使用であり、対象にならない。`example` も対象にならない。
- 使う側に `uses only` があれば、両方が許可していなければならない。

### 5.5 stereotype の必須化

どの種類の型に `as` を必須とするかは、`.dorothy/settings.json` で指定する。設定ファイルの探し方と、import したライブラリでの扱いは、[プロジェクト設定](settings.md)で定める。

```json
{
  "architecture": {
    "requireStereotype": {
      "class": true,
      "struct": false
    }
  }
}
```

- `class` と `struct` は個別に指定する。省略した場合は `false` で、従来どおり任意である。
- 必須の型の `spec` に `as` がなければ、`stereotype.required` のエラーにする。位置は `spec` の宣言で、適用する設定も、その `spec` を書いたファイルの場所から決める。
- `spec` がない場合は `spec.required`、`as` の後が未定義の名前の場合は `stereotype.unknown` のままである。
- 検査するのは、役割を指定したかと、実装が役割の制約を守っているかである。役割の名前や分類が責務に合っているかは、設計レビューで確認する。

```text
game.spec.dorothy:15:1: error[stereotype.required]: class Enemy requires a stereotype
  required by .dorothy/settings.json (architecture.requireStereotype.class)
```

### 5.6 未定義の名前

`spec` の有無に関係なく、宣言のない名前を使ったコードをエラーにする。関数、メソッド、コンストラクタ、`example` の本体を、実行されない部分も含めて検査し、見つかったものをすべて報告する。

| 名前 | C ヘッダーの import なし | C ヘッダーの import あり |
|---|---|---|
| 変数 | `undefined.variable` | `undefined.variable` |
| 関数 | `undefined.function` | どのヘッダーも宣言していなければ `undefined.function` |

- 変数は、宣言した所から、それを囲むブロックの終わりまで使える（#380）。ブロックが終わると、変数の値は解放される。同じ名前の変数が外側にあれば、ブロックが終わるまでそれを隠す。`if`、`else`、`while`、`for` の本体は、波括弧がなくてもブロックとみなす。
- 関数は、プログラムのどこに書いても、宣言の前から使える。VM とネイティブのどちらでも呼び出せるので、2つの関数が互いを呼ぶこともできる。`import put;` のように名前を指定して import したものも、宣言とみなす。
- 生成するコードが自分で宣言する C 関数（`malloc`、`realloc`、`free`、`strlen`、`strcpy`、`strcat`、`strcmp`、`puts`、`printf`、`exit`）は、import しなくても呼べる。ただし、VM では呼べない。
- C ヘッダーの関数は、ヘッダーを clang で読んで調べる。`check` は動かしているコンピューターの、`-t` を付けたビルドはその対象のヘッダーを読む。import したファイルのどれか1つに C ヘッダーがあれば、その関数はプログラム全体で使える。clang で読めないヘッダーが1つでもあれば、そこで宣言しているかもしれないので、見つからない関数を報告しない。
- **C の定数、変数、マクロは使えない。** `EOF` や `stdout` などの名前はコードを生成できないので、ヘッダーを import していても `undefined.variable` にする。引数のあるマクロの呼び出しは `undefined.function` になる。
- `this` は、コンストラクタとメソッドの中だけで使える。関数と `example` の中で使うと、`undefined.this` にする。
- `break` と `continue` は実装していない。文として書くと、同じ名前の変数があっても `unsupported.statement` にする。予約語ではないので、変数の名前には使える。

同じ検査で、`let` の変数（定数）への代入も `constant.assign` にする。定数のフィールドと要素への代入（`k.n = 2`、`xs[0] = 2`）も含む。長さを決めて宣言した配列は値がその配列のアドレスなので、`*xs = 2` や `*(xs + 1) = 2` も要素への代入である。変数に入れたポインタを通した代入（`*p = 2`）は、定数の変更とみなさない。内側のブロックで同じ名前の変数を宣言した場合は、そのブロックの中だけ、内側の宣言に従う。

契約の条件式は、この検査の対象にしない。引数でない名前は `contract.name`、見つからない関数は `contract.impure` になる。

### 5.7 C 関数の引数

C 関数を呼ぶときは、ヘッダーで宣言した仮引数と比べる。C は、渡されたアドレスを数値として、数値をアドレスとして読むので、誤りに気付けないまま違う値になるか、異常終了する。`import 名前;` だけで宣言した関数は、仮引数が分からないので調べない。

| 仮引数 | エラーにする引数 |
|---|---|
| 整数、実数 | `string`、動的配列、`class` のインスタンス。実数では、ポインタも |
| アドレス | 実数 |
| `char *` | 上に加えて、0 以外の整数の定数と、`int` と `char` の値 |

引数の数が違えば `argument.count`、型が違えば `operand.type`（動的配列は `array.type`）にする。

アドレスの仮引数に渡す整数は、次の理由で、確かに誤りだと分かるものだけをエラーにする。

- **`long` の値は、どのアドレスにも渡せる。** C 関数が返したアドレスは `long` の変数に入れられるので、数かアドレスかを型では区別できない。数の入った `long` を渡す誤りは見つからない。
- **`char *` には、`int` と `char` の値を渡せない。** アドレスは `int` に収まらない。`strcmp(s[0], "a")` のように、文字列の代わりに1文字を渡す誤りが多い。
- **`void *`、関数、構造体などのアドレスには、どの整数も渡せる。** C では、ここに数を渡す正しい使い方がある。例えば、OpenGL の `glVertexAttribPointer` のオフセット、SQLite の `SQLITE_TRANSIENT`（-1）、Windows の無効なハンドル（-1）である。
- **型に別の名前を付けた `char *` は、`void *` と同じに扱う。** Windows の `LPCSTR` には、番号を渡す関数がある。

## 6. example

```dorothy
example "Player は位置を持つ" {
    let player: Entity = createPlayer();
    let found: TransformComponent? =
        player.getComponent("Transform") as TransformComponent;
    expect found != null;
    expect found.x == 0;
}
```

- トップレベルか型の `spec` の中に書ける。どちらに書いても動作は同じである。
- 1つ以上の `expect` が必要である。
- `expect` の式は、値が0以外なら成り立つ。契約と違い、純粋でなくてよい。
- 最初に成り立たなかった `expect` で終了する。そのため `expect found != null;` の後では、`found` を null でない値として扱う。
- 契約を有効にして実行する。契約に違反しても失敗となる。
- 例ごとに別のプロセスで実行する。契約違反がプログラムを終了させるためと、例どうしの影響を防ぐためである。
- 時間の上限を設け、超えたら失敗とする。
- 型の外にあるコードとして扱う。`exposes only` に従い、`spec` のある型のフィールドには書き込めない。`uses only` の制限は受けない。
- 通常の実行ファイルには含めない。`main` がなくても実行できる。
- 同じファイルの中で、名前を重複させることはできない。

外部とのやり取りは、trait を実装した代役を使って確かめられる。

## 7. エラー

位置は `ファイル:行:列` で示す。

| コード | 条件 |
|---|---|
| `spec.location` | `.spec.dorothy` 以外に `spec` か `stereotype` がある |
| `spec.implementation` | `.spec.dorothy` に `impl` か通常の関数がある |
| `spec.duplicate` | 同じ対象の `spec` が複数ある |
| `spec.kind` | `spec` の後に `class` か `struct` がない。または、実際の型の種類と違う（3.3） |
| `spec.signature` | シグネチャかプロパティが実装と一致しない。`stereotype` に書いたものを含む |
| `spec.trait_method` | 型の `spec` に trait のメソッドを書いた |
| `spec.required` | `class`、`struct`、関数に `spec` がない（3.3） |
| `unimplemented` | `spec` か `stereotype` にあるものが実装されていない |
| `contract.type` | 条件式が整数型ではない |
| `contract.impure` | 条件式に代入か、純粋でない呼び出しがある |
| `contract.name` | 引数でない名前を使った。`result`、`old`、`this` を使えない場所で使った。または引数の名前にした。量化子の変数に、すでに意味のある名前を付けた（4.16） |
| `contract.requires` | 呼び出しが `requires` を満たさない（呼び出し側の責任） |
| `contract.ensures` | 実装が `ensures` を満たさない（実装側の責任） |
| `contract.invariant` | 実装が `invariant` を満たさない（実装側の責任） |
| `contract.unproved` | コンパイル時に判定できず、実行時に検査する（警告） |
| `contract.conflict` | どんな結果でも `ensures` を満たせない入力がある（4.10） |
| `contract.incomplete` | 場合分けに漏れがある（警告、4.10） |
| `contract.undecided` | 場合分けの漏れか矛盾を判定できない（警告、4.10） |
| `array.bounds` | 配列の添字が範囲外になる値がある（警告。設定で変更できる、4.11） |
| `array.unproved` | 配列の添字が範囲内だと証明できない（同上） |
| `division.zero` | 整数の除数が0になる値がある（同上） |
| `division.unproved` | 整数の除数が0でないと証明できない（同上） |
| `termination.never` | ループか再帰が終わらないと確定した（警告。設定で変更できる、4.12） |
| `termination.unproved` | `ensures` のある関数が必ず終わると証明できない（同上） |
| `overflow.range` | 契約の証明に必要な計算が、型の範囲を超える値がある（警告。設定で変更できる、4.13） |
| `overflow.unproved` | 契約の証明に必要な計算が、型の範囲に収まると証明できない（同上） |
| `integer.range` | コンパイル時に分かる整数が、格納する型の範囲に収まらない（4.13） |
| `contract.summary` | 契約の検証結果の集計。`--json` の最後の行で、問題の報告ではない（4.15） |
| `contract.old` | `old` の式が数値でも `string` でもない |
| `contract.trait_field` | `spec trait` でフィールドを使った |
| `invariant.expression` | `invariant` で許可されない式を使った |
| `invariant.write` | `invariant` で使うフィールドに、許可されない経路で書き込んだ |
| `uses.violation` | `uses only` にないものを使った |
| `uses.unspecified` | `uses only` で許可した `trait` に `spec` がない（警告） |
| `used.violation` | `used only by` にない型や関数が、その `stereotype` の型を使った |
| `writes.violation` | 宣言のないフィールドに書き込んだ |
| `property.access` | `spec` にないプロパティを、型の外から参照した（3.4） |
| `exposes.call` | 公開していないメソッドを外部から呼んだ |
| `exposes.trait` | `exposes only` にない trait を実装した |
| `stereotype.unknown` | `as` の後の名前が `stereotype` ではない |
| `stereotype.required` | 設定で必須とした種類の型の `spec` に `as` がない（5.5） |
| `stereotype.kind` | `for` で指定した種類と違う型に `stereotype` を付けた |
| `stereotype.property` | `var none;` のある `stereotype` を付けた型の `spec` にプロパティがある |
| `constraint.unknown` | `uses only`、`used only by`、`writes` の名前が見つからない。C 関数の可能性があれば警告にする（5.1） |
| `undefined.variable` | 宣言のない変数を使った（5.6） |
| `undefined.function` | 宣言のない関数を呼んだ（5.6） |
| `undefined.this` | コンストラクタとメソッドの外で `this` を使った（5.6） |
| `argument.count` | C 関数の引数の数が、ヘッダーの宣言と違う（5.7） |
| `function.duplicate` | `import 名前;` で C 関数として宣言した名前の関数を、プログラムでも定義した |
| `array.method` | 動的配列にないメソッドを呼んだ。または引数の個数が違う |
| `constant.assign` | `let` の変数か、そのフィールドや要素に代入した（5.6） |
| `unsupported.statement` | 実装していない `break` か `continue` を書いた（5.6） |
| `example.no_expect` | `example` に `expect` がない |
| `example.duplicate` | 同じファイルに同名の `example` がある |

`flow.` で始まるコードは [spec flow 仕様書](spec-flow.md)の7章に、`relation.` で始まるコードは [spec relation 仕様書](spec-relation.md)の8章に示す。

`requires` の `spec impl` への記述のように、3章の文法が許さないものは構文エラーとする。

設定ファイルの誤りは、`settings.read`、`settings.syntax`、`settings.value` で報告する（[プロジェクト設定](settings.md)）。

実行時の結果には、次のコードを使う。

| コード | 条件 | 責任 |
|---|---|---|
| `contract.requires` | `requires` に違反した | 呼び出し側 |
| `contract.ensures` | `ensures` に違反した | 実装側 |
| `contract.invariant` | `invariant` に違反した | 実装側 |
| `example.failed` | `expect` が成り立たなかった | — |
| `example.crashed` | 契約違反以外の理由で異常終了した | — |
| `example.timeout` | 時間の上限を超えた | — |

## 8. 診断の形式

`--json` を付けると、診断を1行に1つの JSON オブジェクトとして標準出力に書く。次の例は、見やすいように改行してある。

```json
{
  "code": "contract.ensures",
  "severity": "error",
  "target": "Account.withdraw",
  "message": "'this.balance == old(this.balance) - amount * result' of Account.withdraw does not hold in example \"引き出すと残高が減る\"",
  "location": "account.spec.dorothy:23:9",
  "clause": "this.balance == old(this.balance) - amount * result",
  "blame": "implementation",
  "values": { "this.balance": "100", "old(this.balance)": "100", "amount": "30", "result": "1" },
  "example": "引き出すと残高が減る",
  "related": ["account.dorothy:11:5"]
}
```

| 項目 | 内容 |
|---|---|
| `code` | 7章のコード。コードのないエラーは `compile` |
| `severity` | `error`、`warning`、`unimplemented` のいずれか。最後の集計の行だけは `info`（4.15） |
| `target` | 対象の型、メソッド、関数、`example` の名前 |
| `message` | 人が読むための説明 |
| `location` | 違反した条項か、違反しているコードの位置。`contract.requires` では呼び出しの位置 |
| `clause` | 違反した条項。契約と `expect` の場合だけ |
| `blame` | `caller` か `implementation`。契約の場合だけ |
| `values` | 条項に現れる数値と `string` の値。コンパイル時のエラーでは反例の値で、文字列は省く。`contract.conflict` と `contract.incomplete` では入力の値で、`null`、`not null`、状態の名前、文字列も示す。精度を保つため、すべて文字列で表す |
| `example` | 実行中だった `example` の名前 |
| `related` | 関連する位置。契約違反では、`caller` なら条項、`implementation` なら実装の位置。`contract.conflict` では、矛盾する相手の条項の位置 |

該当しない項目は省く。項目は後から増えることがあるので、読み取る側は知らない項目を無視する。

## 9. コマンド

```text
dorothy check <file> [--json] [--strict] [--stats]
```

1. ファイルと、そこから import されるすべてのファイルを読み込む。
2. 静的な検査を行い、未実装を一覧にする。
3. エラーも未実装もなければ、`example` を実行する。

終了コードは、エラー、未実装、失敗した `example` が1つもなければ0、あれば1とする。警告だけなら0とする。`--strict` を付けると、証明できない契約もエラーにする（4.14）。

`--no-contracts` と `--no-verify`（4.8）は、プログラムを実行するときと、実行ファイルや LLVM IR を作るときのオプションで、`check` には使えない。

### 9.1 グラフ

```text
dorothy graph <file> [--focus <名前>]...
dorothy graph <file> --flow <名前>
dorothy graph <file> --relation <名前>
```

`spec` が許可している依存と書き込みを、Mermaid のフローチャートとして標準出力に書く。

| 図の要素 | 意味 |
|---|---|
| 四角、六角形、角の丸い形 | 型、trait、関数 |
| 枠で囲んだまとまり | 同じ `stereotype` を付けた型 |
| 実線の矢印 | `uses only` で許可した相手 |
| 点線の矢印 | `writes` で許可した、他の型のフィールド |
| 破線の枠 | `uses only` がなく、使う相手を制限していない |

- 示すのは**許可**であり、実際に使っているかどうかではない。
- `uses only` に書いた `stereotype` は、それを付けた型に展開する。`spec` と `stereotype` の両方に `uses only` があれば、両方が許可したものだけを示す。相手の `stereotype` の `used only by` が許可しないものも示さない。
- C 関数、`exposes only` に書いた trait、自分自身のフィールドへの書き込みは示さない。
- `--focus` を付けると、その型や関数と、直接つながる相手だけを示す。何度でも書ける。
- `--flow` を付けると、フローチャートの代わりに、その `spec flow` の状態遷移図を書く（[spec flow 仕様書](spec-flow.md)の6.2）。`--focus` と同時には使えない。
- `--relation` を付けると、その `spec relation` の ER 図を書く（[spec relation 仕様書](spec-relation.md)の7.2）。`--focus`、`--flow` と同時には使えない。
- 静的な検査は行わないので、未実装や違反があっても出力できる。構文エラーがある場合や、使う型の宣言も `spec` も読み込めない場合は出力できない。

## 10. 保証の範囲

- 契約は、コンパイル時に成り立つと分かれば、**すべての入力**で成り立つ。`contract.unproved`、`overflow.range`、`overflow.unproved` の警告が出た条項は、**実際に実行した経路だけ**を実行時に確かめる。
- 配列の添字とゼロ除算（4.11）に診断が出ないのは、桁あふれを除いて、範囲内であることか、除数が0でないことを証明できた場合である。`unproved` は違反があるという意味ではない。
- `example` が確かめるのは、書いた例だけである。
- `ensures` が成り立つのは、関数が終わったときだけである。必ず終わることは別に検証し（4.12）、証明できなければ `termination.unproved` で知らせる。診断が出なければ、C 関数が終わることと桁あふれがないことを前提に、その関数は必ず終わる。`ensures` のない関数では、終わらないと確定した場合だけを知らせる。
- C 関数やポインタを通してオブジェクトのフィールドを変えた場合と、`invariant` が一時的に崩れたまま `this` を他の関数に渡した場合は、検証の対象外である。
- `spec trait` の契約は、実装する型がなければ、呼び出し側の検証にだけ使われる。
- 契約の実行時検査を含むプログラムでは、`write` と `snprintf` という名前の関数を定義できない。
- `uses only` は名前の使用を検査する。処理の内容が責務に合っているかは判定できない。
- 場合分けの検査（4.10）が調べるのは、`ensures` どうしの関係だけである。条件と結果の対応が業務の規則に合っているかは判定できない。
- `spec` に書かなかった条件は検査されない。`spec` の妥当性は、人が確認する必要がある。
- `class` を使う `example` は、LLVM ターゲットでだけ実行できる。`struct` と関数だけなら VM でも実行できる。

## 11. 実装の状況

検査は通常のコンパイルでも行う。宣言と実装の照合、未定義の名前の検査（5.6）、コードの検査、契約の検証の順に進み、問題のあった段階で、見つかったものをまとめて報告する。

契約の検証（`src/verify.cpp`）と場合分けの検査（`src/cases.cpp`）は、どちらも整数の一次式の範囲で、反例があるかどうかを判定する（`src/linear.cpp`）。契約の検証では、定数でない値どうしの掛け算も扱い（4.6）、それで判定できなかった条件を、Z3 があれば渡す（[Z3 の利用](z3.md)）。場合分けの検査では、外部の証明器を使わない。契約の検証は、証明すべき条件を作る処理と証明器に分かれている（[検証条件の仕様](verification-conditions.md)）。場合分けの検査は、宣言と実装の照合より先に行う。

Glinda と Munchkin では、`array.unproved` と `division.unproved` を `frameworks/.dorothy/settings.json` で無効にしている。長さの等しい配列を並べて使う所など、証明できない添字が約100か所あり、利用者には対応できないためである。動的な配列の添字は、実行時に検査される。確定した違反は、ここでも警告になる。

同じ理由で、`termination.unproved` も無効にしている。メインループの `GlindaApp.run`、ファイルを読むループ、リストをたどるループなどを原因とする27件がある。そのため、利用する側の関数がこれらを呼んでいても、終わると証明できないことは報告されない。

`overflow.unproved` も無効にしている。`GlindaBuffer.push` の1か所で、利用者には対応できないためである。

Glinda と Munchkin には、すべてのクラスと関数に `spec` がある。5.2 の規則があるので、これらを使うコードは、設定を `setStepDt()` などのメソッドで変えるか、自分の `spec` に `writes` を書く。参照できるのは、これらの `spec` に書かれたプロパティだけである（3.4）。

## 12. 採用しなかった構文

| 構文 | 代わりの書き方 | 失うもの |
|---|---|---|
| `responsibility` | コメント | なし（もともと検査できない） |
| `owns` | `writes` の既定の規則 | なし |
| `modifies` | メソッドの `writes` | なし |
| `depends`、`effects`、`forbids` | `uses only` | ファイル操作などの種類をまとめて扱うこと。`stereotype` で補う |
| `needs` | `uses only` と `example` | 「同じ `Entity` に必要」という条件の静的な検査 |
| `assembly` | 構成する関数と `example` | 付け忘れの静的な検出 |
| `case` | 含意 `==>` を使った `ensures`（4.9） | なし。条件の漏れと矛盾も検査する（4.10） |
| `property` | `example` | 入力の自動生成 |

`states` として検討していた遷移表は、クラスに依存しない `spec flow` として採用した。

`stereotype` に書く制約のうち、次のものも採用しなかった。

| 制約 | 理由 | 代わりの書き方 |
|---|---|---|
| 型名の規則（`Cmd` で始める、など） | 名前だけの規則で、設計の制約ではない。LINT（issue #174）で扱う | LINT の設定 |
| 複数の `stereotype` を付ける | 制約を1つの `stereotype` に書き並べれば、既存の構文で同じ検査ができる。また、`as` の1語から役割を読み取れなくなる | 組み合わせた役割に名前を付け、1つの `stereotype` にする |
| 別の `stereotype` を引き継ぐ | 同上。加えて、役割の制約を知るために複数の宣言をたどる必要が生じる | 同上 |
| メソッドの契約 | 条件は個々の型のフィールドや引数に依存する | `spec trait` の契約 |

採用した制約が 1.2 の基準を満たす理由は、次のとおりである。

| 制約 | 既存の構文で検査できない理由 | 必要になる設計の例 |
|---|---|---|
| `for class`、`for struct` | `spec class` か `spec struct` かは型ごとに選べ、役割としては決められない | 値オブジェクト、メッセージ、同一性を持つエンティティ |
| `var 名前: 型;` | trait はフィールドを持てず、型の `spec` への書き忘れは検出できない | エンティティの識別子、イベントの時刻 |
| `var none;` | `exposes only` はプロパティを対象にしない | リポジトリ、サービス、状態機械 |
| `func ...;` | `exposes only impl A` でも実装を強制できるが、ほかの公開メソッドを一切持てなくなる | リポジトリ、コンポーネント、コマンド |
| `used only by` | `uses only` は使う側に書くので、書いていない型や新しく増えた型からの使用を防げない | 階層構造、フレームワークの内部の型 |

`case` は、条件の漏れを検出できないことから追加の候補としていた。含意と場合分けの検査で補えるので、1.2 の基準により採用しない。
