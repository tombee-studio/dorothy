# spec flow 仕様書

- 状態: 草案。実装済み
- 対象: Dorothy 言語コア
- 前提: [spec 仕様書](spec-block.md)

## 1. 概要

`spec flow` は、業務フローの状態と、許可する遷移を、クラス名やメソッド名に依存せずに定める構文である。次の2段階で検査する。

1. フロー単体に、到達できない状態や、終われない状態がないか（4章）
2. クラスの契約が、許可した遷移だけを行い、必要な遷移をすべて担っているか（5章）

どちらも `spec` だけを使うので、実装コードがなくても検査できる。実装が契約を守るかどうかは、従来の契約の検証が受け持つ。

```dorothy
// order.spec.dorothy
spec flow OrderFlow {
    initial Ordered;

    Ordered -> Reserved;
    Reserved -> Paid;
    Ordered -> Cancelled;
    Reserved -> Cancelled;

    terminal Paid;
    terminal Cancelled;
}

spec class Order {
    var status: OrderFlow;

    constructor() { ensures this.status == Ordered; }
    func reserve() { requires this.status == Ordered; ensures this.status == Reserved; }
    func cancel() {
        requires this.status == Ordered || this.status == Reserved;
        ensures  this.status == Cancelled;
    }
}

spec class Payment {
    writes Order.status;
    func pay(order: Order) { requires order.status == Reserved; ensures order.status == Paid; }
}
```

複数の型にまたがる実行可能な例は [example/spec_demo/order.spec.dorothy](../../example/spec_demo/order.spec.dorothy) にある。

## 2. 文法

```ebnf
SpecFlow       = "spec" "flow" ID "{" { FlowItem } "}" ;
FlowItem       = "initial" ID ";" | "terminal" ID ";" | ID "->" ID ";" ;
```

- 書く場所はトップレベルで、`.spec.dorothy` ファイルに限る。
- 項目の順序は自由である。`initial`、`terminal`、遷移のどれかに現れた名前が状態になり、別の宣言は要らない。
- `initial` はちょうど1つ、`terminal` は1つ以上必要である。
- 同じ遷移、同じ `terminal` は2回書けない。
- `flow`、`initial`、`terminal` は予約語ではない。状態や変数の名前にも使える。
- フローの名前は、型や trait と同じ名前空間に属する。

書いた遷移はすべて**必須**である。担う操作がなければ設計漏れとして報告する。任意の遷移を表す構文はない。

## 3. 状態の型

### 3.1 型と値

フローの名前は、プロパティ、引数、戻り値、変数の型として使える。

- 実行時の値は `int` である。初期状態が0で、残りは `spec flow` に現れた順に1から番号が付く。契約違反の診断が示す値は、この番号である。
- シグネチャの照合では、`int` とは別の型とみなす。`spec` に `var status: OrderFlow;` と書いたら、実装も `OrderFlow` と書く。
- null は許さない。`OrderFlow?` とは書けない。
- プリミティブ型と同じ扱いなので、`uses only` に書く必要はない。
- 実装コードで数値や別のフローの状態を代入しても、型のエラーにはならない。値の誤りは、契約の検証で見つける。

### 3.2 状態の名前

| 場所 | 書き方 |
|---|---|
| `requires`、`ensures`、`invariant` | `Paid` か `OrderFlow.Paid` |
| それ以外（実装、`example`） | `OrderFlow.Paid` |

契約の中の `Paid` は、次の順に解決する。

1. 同じ名前の引数（または使える場所での `result`）があれば、それを指す。
2. `==` か `!=` の相手がフローの型なら、そのフローの状態である。なければ `flow.state` のエラーになる。
3. その名前の状態を持つフローが1つだけなら、その状態である。
4. 複数あれば `flow.state` のエラーになる。`OrderFlow.Paid` と書く。

## 4. フロー単体の検査

| コード | 条件 |
|---|---|
| `flow.initial` | 初期状態がないか、2つ以上ある |
| `flow.terminal` | 終端状態がない。または、終端状態から出る遷移がある（自分自身への遷移を含む） |
| `flow.unreachable` | 初期状態から到達できない状態がある |
| `flow.dead_end` | どの終端状態にも到達できない状態がある |

ここにエラーのあるフローは、クラスと照合しない。誤ったフローを基準にした報告を避けるためである。

`flow.dead_end` が調べるのは、終端への**経路があるか**である。実行が必ず終端に達することは保証しない。

## 5. クラス設計との照合

### 5.1 操作

次のものを操作とし、フローの型のプロパティごとに遷移を導く。

- 型の `spec` と `spec impl` のメソッド、`spec func` の関数
- コンストラクタ。`this` の状態は、遷移ではなく開始時の状態として調べる（5.4）

対象は `this.status` のほか、`order.status` のような引数のプロパティと、その先のプロパティである。

操作が状態を**直接変えうる**のは、`writes` が許す場合である。

- 自分の型のプロパティ: メソッドに `writes` がないか、あってそのプロパティを含む
- ほかの型のプロパティ: 型か関数の `writes` が `Order.status` を含み、メソッドに `writes` があればそれも含む

### 5.2 遷移の導出

遷移元と遷移先のすべての組について、`requires`、`ensures`、`invariant` が成り立つかを調べる。`requires` と `old(...)` の中は遷移元、それ以外の `ensures` は遷移先の状態で評価する。状態以外の値は「分からない」とし、状態に触れない条項は無視する。

| 契約 | 導く遷移 |
|---|---|
| `requires this.status == Reserved; ensures this.status == Paid;` | `Reserved -> Paid` |
| `requires this.status == A \|\| this.status == B; ensures this.status == C;` | `A -> C` と `B -> C` |
| `ensures old(this.status) == A && this.status == B;` | `A -> B` |
| `requires this.status == A; ensures (result == 1 && this.status == B) \|\| (result == 0 && this.status == old(this.status));` | `A -> B`（失敗したら変えない） |
| `requires this.status != C; ensures this.status == C;` | `C` 以外のすべての状態から `C` へ |

状態を変えないことは、いつでも許される。

### 5.3 判定

| 結果 | 条件 | 報告 |
|---|---|---|
| 適合 | 契約が許す遷移が、すべてフローにある | なし |
| 仕様違反 | 契約が遷移元と遷移先の両方を示し、フローにない遷移を許している | `flow.transition`（エラー） |
| 設計漏れ | フローの遷移を担う操作が、どの型にも関数にもない | `flow.missing`（エラー） |
| 証明不能 | 契約からは遷移を確定できず、フローにない遷移を否定できない | `flow.unproved`（警告） |

証明不能になるのは、次の場合である。

- 遷移元を書いていない（`requires` も `old` も状態に触れない）
- 遷移先を書いていない（`ensures` が状態に触れない）
- `requires this.status == Reserved || force == 1` のように、状態以外の値によって、どの状態もありうる
- 状態を直接変えうるのに、契約が状態にまったく触れていない。変えないなら `writes` から外すか、`writes none;` か `ensures this.status == old(this.status);` と書く
- 必須の遷移を担うかもしれない操作が、証明不能なものしかない。この場合は設計漏れとせず、遷移の位置に警告を出す

契約が状態にまったく触れていない操作は、遷移を担う候補に数えない。そのため、ほかに担う操作がなければ設計漏れになる。

### 5.4 開始時の状態

コンストラクタの `ensures` が、初期状態以外での開始を許すなら `flow.start` のエラーとする。初期状態で始まると分からなければ `flow.unproved` の警告を出す。コンストラクタを `spec` に書いていない場合も同じである。

### 5.5 ほかの操作を呼ぶだけの操作

状態を直接変えられない操作は、契約に状態の変化があっても、ほかの操作を呼んで変えているとみなす。

- 複数の遷移をまとめてよい。`Paid` から `Delivered` までを1つの契約にできる。
- フローの遷移をたどって着けない変化なら `flow.transition` のエラーにする。
- 遷移を担う操作には数えない。`flow.missing` の説明には、契約で約束している操作として示す。

直接変えられる操作の契約は、1回の遷移を表すものとする。途中の状態を確かめられないので、まとめた変化はエラーになる。

### 5.6 クラスがまだない場合

どの `spec` にもフローの型のプロパティがなければ、照合せず `flow.unused` の警告を出す。フローだけを先に書く段階では、設計漏れを並べない。

## 6. コマンド

### 6.1 dorothy check

`dorothy check` と通常のコンパイルの両方で検査する。フローの検査は実装との照合より先に行い、未実装があっても、その一覧と一緒に報告する。

`--json` の形式は [spec 仕様書](spec-block.md)の8章と同じである。`target` は操作かフローの名前、操作についての報告の `related` はフローの位置である。仕様違反と設計漏れは `severity` が `error`、証明不能は `warning` になる。警告だけなら終了コードは0である。Strict Contracts モードでは、証明不能もエラーになる（[spec 仕様書](spec-block.md)の 4.14）。

### 6.2 dorothy graph

```text
dorothy graph <file> --flow <名前>
```

指定したフローを Mermaid の状態遷移図として標準出力に書く。検査は行わないので、4章のエラーがあるフローも描ける。

```mermaid
stateDiagram-v2
    state "Ordered" as s_Ordered
    state "Reserved" as s_Reserved
    state "Paid" as s_Paid
    state "Cancelled" as s_Cancelled
    [*] --> s_Ordered
    s_Ordered --> s_Reserved
    s_Reserved --> s_Paid
    s_Ordered --> s_Cancelled
    s_Reserved --> s_Cancelled
    s_Paid --> [*]
    s_Cancelled --> [*]
```

## 7. エラー

| コード | 条件 |
|---|---|
| `flow.initial` | 初期状態がないか、2つ以上ある |
| `flow.terminal` | 終端状態がないか、終端状態から出る遷移がある |
| `flow.unreachable` | 初期状態から到達できない |
| `flow.dead_end` | どの終端状態にも到達できない |
| `flow.state` | フローにない状態を使った。複数のフローにある名前をそのまま書いた。または null を許す型にした |
| `flow.transition` | 契約が、フローにない遷移を許している |
| `flow.start` | コンストラクタの契約が、初期状態以外での開始を許している |
| `flow.missing` | フローの遷移を担う操作がない |
| `flow.unproved` | 契約から遷移を確定できない（警告） |
| `flow.unused` | フローの型のプロパティが、どの `spec` にもない（警告） |

重複した宣言は `spec.duplicate`、書く場所の誤りは `spec.location` とする。

## 8. 保証の範囲

次のものは検査の対象外である。

- 非同期処理と並列実行の順序、すべての実行が必ず完了すること
- 契約が触れていない状態の変化を、実装が行うこと。`flow.unproved` の警告が出ている操作では、実装が禁止された遷移を行ってもエラーにならない
- `spec trait` の契約。trait の契約では型のフィールドを使えないので、`spec impl` に書く。`spec impl` のない trait のメソッドは、警告なしに対象から外れる
- コンストラクタが、契約で触れずに、引数のオブジェクトの状態を変えること
- 配列の要素、`any` の値、ほかのメソッドの戻り値を通した状態
- 2つのオブジェクトの状態の関係。`a.status == b.status` は「分からない」とする
