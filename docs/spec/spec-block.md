# spec 仕様書

- 状態: 草案。静的な制約（`uses only`、`writes`、`exposes only`、`stereotype`）と、宣言と実装の照合（3章）を実装済み。契約（4章）、`example`（6章）、JSON 診断（8章）、`dorothy check`（9章）は未実装で、契約と `example` を書くとエラーになる
- 対象: Dorothy 言語コア
- 前提: [class・impl・trait 仕様書](class-impl-trait.md)

## 1. 概要

`spec` は、詳細設計をコードとして書き、実装が従っているかを機械的に検査するための構文である。

人が `class`、`struct`、`trait`、`spec` を承認し、AI または人が `impl` と関数を書く、という分担を想定する。

### 1.1 8つの構文

| 構文 | 役割 | 検査 |
|---|---|---|
| `requires` | 呼び出し側が守る事前条件 | 実行時 |
| `ensures` | 実装側が守る事後条件 | 実行時 |
| `invariant` | 型が常に守る条件 | 実行時 |
| `uses only` | 使ってよい型と関数 | 静的 |
| `writes` | 書き換えてよいフィールド | 静的 |
| `exposes only` | 外部に公開するメソッドと trait | 静的 |
| `stereotype` | 静的な制約に名前を付けて再利用する | 静的 |
| `example` | 具体例で動作を確かめる | テスト実行 |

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

class Account {
    var balance: int;
    constructor(initial: int) { this.balance = initial; }
}

// 残高を管理する
spec Account as DomainLogic {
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
               | Stereotype | Example ;

SpecType       = "spec" ID [ "as" ID ] "{" { TypeItem } "}" ;
TypeItem       = Uses | Writes | Exposes | Invariant
               | SpecConstructor | SpecMethod | Example ;
SpecConstructor = "constructor" Params "{" { Requires | Ensures } "}" ;
SpecMethod     = Signature ( ";" | "{" { Requires | Ensures | Writes } "}" ) ;

SpecTrait      = "spec" "trait" ID "{" { TraitItem } "}" ;
TraitItem      = Signature "{" { Requires | Ensures } "}" ;

SpecImpl       = "spec" "impl" ID "for" ID "{" { ImplItem } "}" ;
ImplItem       = Signature "{" { Ensures | Writes } "}" ;

SpecFunc       = "spec" Signature
                 ( ";" | "{" { Requires | Ensures | Uses | Writes } "}" ) ;

Stereotype     = "stereotype" ID "{" { Uses | Writes | Exposes } "}" ;
Example        = "example" STRING "{" { Statement | Expect } "}" ;

Requires       = "requires" Expression ";" ;
Ensures        = "ensures" Expression ";" ;
Invariant      = "invariant" Expression ";" ;
Expect         = "expect" Expression ";" ;

Uses           = "uses" "only" ( "none" | ID { "," ID } ) ";" ;
Writes         = "writes" ( "none" | FieldRef { "," FieldRef } ) ";" ;
FieldRef       = ( "this" | ID ) "." ID ;
Exposes        = "exposes" "only" ( "none" | Exposed { "," Exposed } ) ";" ;
Exposed        = ID | "impl" ID ;
```

`requires`、`ensures`、`invariant`、`expect` は何度でも書け、すべてを満たさなければならない。`uses only`、`writes`、`exposes only` は、1つのブロックに1つだけ書ける。

### 3.1 予約語

**新しい予約語はない。** `spec`、`example`、`old`、`result` などは、上の文法で現れる位置でだけ特別な意味を持ち、それ以外では識別子として使える。既存のコードがこれらを変数名などに使っているためである。

- `result` と `old` は `ensures` の中でだけ特別な意味を持つ。`ensures` を書くメソッドや関数の引数に、この名前は使えない。
- `example` の中では、文の先頭の `expect` は常に `Expect` である。

### 3.2 書く場所

`spec` と `stereotype` は、`.spec.dorothy` で終わるファイルにだけ書ける。このファイルに、`impl` と通常の関数は書けない。`class`、`struct`、`trait`、`import`、`example` は書ける。

承認が必要な変更を、ファイル名だけで見分けられるようにするためである。承認済みの `spec` が変わったことの検出は、バージョン管理とコードレビューの設定で行う。

`example` はどのファイルにも書ける。実装側が追加した例は、承認の対象にならない。

### 3.3 対象との対応

| 書き方 | 対象 |
|---|---|
| `spec T` | `class` か `struct` の `T` と、そのすべての `impl` |
| `spec trait A` | `A` を実装するすべての `impl` |
| `spec impl A for T` | その `impl` だけ |
| `spec func f(...)` | 型に属さない関数 `f` |

- 同じ対象の `spec` は、プログラム全体で1つだけである。
- `spec T` に書けるメソッドは固有のメソッドだけである。trait のメソッドは `spec trait` か `spec impl` に書く。
- シグネチャは、`class-impl-trait.md` の 5.3 と同じ基準で一致しなければならない。引数は順序で対応し、契約の中では `spec` 側の引数名を使う。
- `;` で終えると、シグネチャだけを定める。
- trait のデフォルト実装は、それを使う型の `impl` の一部とみなして検査する。
- `spec` のない型や関数も書ける。`--require-spec`（9章）で必須にできる。

### 3.4 未実装

`spec` にある型、メソッド、関数や、`exposes only` にある項目が存在しない場合は、**未実装**として、ほかのエラーと区別して報告する。未実装を含むプログラムから実行ファイルは作れない。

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

### 4.2 requires

- 引数と `this` を使える。コンストラクタでは `this` を使えない。
- 違反の責任は**呼び出し側**にある。
- `spec impl` には書けない。`any A` を通して呼ぶ側には `spec trait` の契約しか見えず、追加の条件を守れないためである。

### 4.3 ensures

- 引数、`this`、`result`、`old(式)` を使える。
- 引数は、呼び出し時の値を指す。本体で再代入しても変わらない。
- `result` は戻り値である。戻り値の型を明示したときだけ使える。
- `old(式)` は、本体を実行する前の値である。式の型は数値か `string` に限る。オブジェクトや配列は、参照を残しても中身の変化を比べられないためである。
- コンストラクタでは、`result` と `old` は使えない。
- 違反の責任は**実装側**にある。

結果によって条件を変えるには、`||` を使うか、2章の例のように比較の結果を式に使う。

### 4.4 invariant

- `spec T` にだけ書ける。
- 使えるのは、`this` のフィールド、その中の `struct` のフィールド、配列の `length` である。他のオブジェクトのフィールドと、メソッドの呼び出しは使えない。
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

### 4.6 検査の順序

メソッドを呼ぶと、次の順に処理する。

1. 引数を評価する
2. `invariant` を検査する
3. `requires` を検査する
4. `old` の値を保存する
5. 本体を実行する
6. `ensures` を検査する
7. `invariant` を検査する

- 6と7は、すべての終了経路で、戻り値が決まった後、ローカル変数を解放する前に行う。
- コンストラクタでは2と4を行わない。
- 同じ種類の条項は、書いた順に検査する。`spec trait` の条項は `spec impl` より先に検査する。
- 同じ型の `impl` の中で `this` に対して呼ぶ場合、2と7は行わない。途中で一時的に崩れた状態を許すためである。`requires` と `ensures` は常に検査する。
- 違反があれば、内容を標準エラーに出力し、0以外の終了コードでプログラムを終了する。回復はできない。

### 4.7 契約の無効化

`--no-contracts` を付けると、契約の実行時検査を生成しない。条件式は純粋なので、違反のないプログラムの結果は変わらない。静的な検査は、このオプションに関係なく行う。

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

**検査するのは直接の使用だけである。** `Invoice` が `Helper` を使い、`Helper` が `fopen` を呼ぶ場合、`Invoice` の違反にはならない。ただし、`Helper` を使うこと自体が `Invoice` の `uses only` で許可されていなければならない。許可した相手が何をするかは、相手の `spec` で縛る。相手に `spec` がなければ、`uses.unspecified` の警告を出す。C 関数は、この警告の対象にしない。

C ヘッダーの関数は、コードを生成するまで分からない。そのため、C ヘッダーを import したプログラムでは、見つからない名前を C 関数とみなし、どこからも呼ばれていなければ `constraint.unknown` の警告を出す。

```dorothy
stereotype Repository {
    uses only DomainLogic, fopen, fprintf, fclose;
}
```

### 5.2 writes

書き込んでよいフィールドを定める。

**型と関数の場合**

- `T` のコンストラクタと `impl` は、`T` 自身のフィールドに書き込める。宣言は不要である。
- 他の型のフィールドに書き込むには、`writes TransformComponent.x` のように宣言する。
- 省略した場合は、他の型のフィールドに書き込めない。
- この規則は、書き込む側と書き込まれる型の、少なくとも一方に `spec` があるときに適用する。どちらにも `spec` がなければ検査しない。

そのため、型に `spec` を付けると、宣言のない外部からの書き込みはすべてエラーになる。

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
- フィールドの読み取りは制限しない。

### 5.4 stereotype

`uses only`、`writes`、`exposes only` をまとめ、名前を付ける。

```dorothy
stereotype GameComponent {
    exposes only impl Component;
}

// 速度に応じて位置を更新する
spec MoveComponent as GameComponent {
    uses only Entity, TransformComponent;
    writes TransformComponent.x, TransformComponent.y;
}
```

- 1つの型に付けられるのは1つだけである。
- `stereotype` と `spec` の制約は、**両方を満たさなければならない**。`spec` の側で制約を緩めることはできない。
- `stereotype` の `writes` は上限を示すだけで、書き込みを許可しない。他の型への書き込みには `spec` 側の宣言も必要である。`stereotype` で省略すれば、上限はない。
- `stereotype` の `writes` に `this` は使えない。
- `stereotype` は別の `stereotype` を引き継げない。
- 契約は書けない。契約は、個々の型のフィールドや引数に依存するためである。
- 名前は、型や trait と同じ名前空間に属する。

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

- トップレベルか `spec T` の中に書ける。どちらに書いても動作は同じである。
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
| `spec.signature` | シグネチャが実装と一致しない |
| `spec.inheritance` | 継承を使う `class` か `abstract class` に `spec` を書いた（class-impl-trait 9.3 の移行期間だけ） |
| `spec.trait_method` | `spec T` に trait のメソッドを書いた |
| `spec.required` | `--require-spec` の指定時に `spec` がない |
| `unimplemented` | `spec` にあるものが実装されていない |
| `contract.type` | 条件式が整数型ではない |
| `contract.impure` | 条件式に代入か、純粋でない呼び出しがある |
| `contract.name` | `result`、`old`、`this` を使えない場所で使った。または引数の名前にした |
| `contract.old` | `old` の式が数値でも `string` でもない |
| `contract.trait_field` | `spec trait` でフィールドを使った |
| `invariant.expression` | `invariant` で許可されない式を使った |
| `invariant.write` | `invariant` で使うフィールドに、許可されない経路で書き込んだ |
| `uses.violation` | `uses only` にないものを使った |
| `uses.unspecified` | `uses only` で許可した相手に `spec` がない（警告） |
| `writes.violation` | 宣言のないフィールドに書き込んだ |
| `exposes.call` | 公開していないメソッドを外部から呼んだ |
| `exposes.trait` | `exposes only` にない trait を実装した |
| `stereotype.unknown` | `as` の後の名前が `stereotype` ではない |
| `constraint.unknown` | `uses only` や `writes` の名前が見つからない。C 関数の可能性があれば警告にする（5.1） |
| `example.no_expect` | `example` に `expect` がない |
| `example.duplicate` | 同じファイルに同名の `example` がある |

`requires` の `spec impl` への記述のように、3章の文法が許さないものは構文エラーとする。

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
  "message": "事後条件が成り立ちません",
  "location": "account.spec.dorothy:26:9",
  "clause": "this.balance == old(this.balance) - amount * result",
  "blame": "implementation",
  "values": { "this.balance": "100", "old(this.balance)": "100", "amount": "30", "result": "1" },
  "example": "引き出すと残高が減る",
  "related": ["account.dorothy:5:5"]
}
```

| 項目 | 内容 |
|---|---|
| `code` | 7章のコード |
| `severity` | `error`、`warning`、`unimplemented` のいずれか |
| `target` | 対象の型、メソッド、関数、`example` の名前 |
| `message` | 人が読むための説明 |
| `location` | 違反した条項か、違反しているコードの位置 |
| `clause` | 違反した条項。契約と `expect` の場合だけ |
| `blame` | `caller` か `implementation`。契約の場合だけ |
| `values` | 条項に現れる数値と `string` の値。精度を保つため、すべて文字列で表す |
| `example` | 実行中だった `example` の名前 |
| `related` | 関連する位置。契約違反では、`caller` なら呼び出し元、`implementation` なら実装の位置 |

該当しない項目は省く。項目は後から増えることがあるので、読み取る側は知らない項目を無視する。

## 9. コマンド

```text
dorothy check <file> [--json] [--require-spec]
```

1. ファイルと、そこから import されるすべてのファイルを読み込む。
2. 静的な検査を行い、未実装を一覧にする。
3. エラーも未実装もなければ、`example` を実行する。

終了コードは、エラー、未実装、失敗した `example` が1つもなければ0、あれば1とする。警告だけなら0とする。

`--require-spec` は、`spec` のない `class`、`struct`、関数をエラーにする。`main` は除く。

`--no-contracts` は、実行ファイルや LLVM IR を作るときのオプションで、`check` には使えない。

## 10. 保証の範囲

- 契約と `example` が確かめるのは、**実際に実行した経路だけ**である。すべての入力での正しさは証明しない。
- `uses only` は名前の使用を検査する。処理の内容が責務に合っているかは判定できない。
- `spec` に書かなかった条件は検査されない。`spec` の妥当性は、人が確認する必要がある。
- `class` を使う `example` は、LLVM ターゲットでだけ実行できる。`struct` と関数だけなら VM でも実行できる。

## 11. 実装の状況

契約と `example` の前提になる次のものは、実装済みである。

1. トークンの行と列の情報
2. `trait`、`impl`、`any`、`as`
3. 論理演算子の `&&`、`||`、`!`。右辺は必要なときだけ評価する。オペランドは数値で、結果は0か1である

静的な検査は、通常のコンパイルでも行う。宣言と実装の照合で見つかった問題をまとめて報告し、なければコードの検査で見つかった違反をまとめて報告する。

既存のフレームワークには、他のオブジェクトのフィールドへ直接書き込む箇所が多い。5.2 の規則があるので、`spec` は型ごとに少しずつ付ける。

## 12. 採用しなかった構文

| 構文 | 代わりの書き方 | 失うもの |
|---|---|---|
| `responsibility` | コメント | なし（もともと検査できない） |
| `owns` | `writes` の既定の規則 | なし |
| `modifies` | メソッドの `writes` | なし |
| `depends`、`effects`、`forbids` | `uses only` | ファイル操作などの種類をまとめて扱うこと。`stereotype` で補う |
| `needs` | `uses only` と `example` | 「同じ `Entity` に必要」という条件の静的な検査 |
| `assembly` | 構成する関数と `example` | 付け忘れの静的な検出 |
| `case` | `\|\|` を使った `ensures` | 正常系と異常系の見やすさ、条件の漏れの検出 |
| `states` | `ensures` と `example` | 遷移表と、書いた例以外の遷移の検査 |
| `property` | `example` | 入力の自動生成 |

後から追加する場合の候補は、詳細設計で使う場面が多い `case` と `states` である。1.2 の基準で判断する。
