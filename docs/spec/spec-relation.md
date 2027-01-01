# spec relation 仕様書

- 状態: 草案。実装済み
- 対象: Dorothy 言語コア
- 前提: [spec 仕様書](spec-block.md)

## 1. 概要

`spec relation` は、複数の型にまたがるデータの仕様を定める構文である。関連の両端の件数（多重度）と、重複してはならないプロパティを書く。次の2段階で検査する。

1. 関連単体に、未定義の型や矛盾がないか（3章）
2. 型の `spec` にあるプロパティ、不変条件、操作の契約が、関連に従っているか（4〜6章）

どちらも `spec` だけを使うので、実装コードがなくても検査できる。実装が不変条件と契約を守るかどうかは、従来の契約の検証が受け持つ。

```dorothy
// shop.spec.dorothy
spec relation ShopData {
    Customer 1 -> 0..* Order;
    Order 1 -> 1..* OrderItem;
    Order 1 -> 0..1 Payment;

    invariant unique Customer.email in Shop.customers;
}

spec class Order {
    var customer: Customer;
    var items: OrderItem[];
    var payment: Payment?;
    invariant this.items.length >= 1;
}
```

実行できる例は [example/spec_demo/shop.spec.dorothy](../../example/spec_demo/shop.spec.dorothy) にある。

## 2. 文法

```ebnf
SpecRelation   = "spec" "relation" ID "{" RelationItem { RelationItem } "}" ;
RelationItem   = Relation | Unique ;
Relation       = ID Multiplicity "->" Multiplicity ID [ "by" PropertyRef [ "," PropertyRef ] ] ";" ;
Multiplicity   = INT [ ".." ( INT | "*" ) ] ;
Unique         = "invariant" "unique" PropertyRef [ "in" PropertyRef ] ";" ;
PropertyRef    = ID "." ID ;
```

- 書く場所はトップレベルで、`.spec.dorothy` ファイルに限る。`spec` との順序は問わない。
- `relation`、`unique`、`by`、`in` は予約語ではない。
- 関連の名前は、型や trait と同じ名前空間に属する。同じ名前の `spec relation` は1つだけ書ける。

### 2.1 多重度

`A 1 -> 0..* B;` は、次の2つを表す。

- B の1つにつき、A がちょうど1つある（左の多重度）
- A の1つにつき、B が0個以上ある（右の多重度）

`1` は `1..1` と同じで、`*` は上限がないことを示す。`->` は読む向きを示すだけで、`B 0..* -> 1 A;` と書いても同じ意味になる。

数えるのは参照である。件数は「その型の1つのオブジェクトが、いくつの相手を参照するか」または「いくつの相手から参照されるか」で決まる。

### 2.2 対応するプロパティ

関連は、どちらかの型のプロパティが持つ参照に対応付ける。両方の型にプロパティがあることは要求しない。

`by` を省くと、もう一方の型を指すプロパティ（`T`、`T?`、`T[]`）を探す。

| 見つかったプロパティ | 扱い |
|---|---|
| 各型に1つ以下で、合わせて1つか2つ | それに対応付ける |
| どちらの型にもない | `relation.missing` のエラー |
| 1つの型に2つ以上 | `relation.ambiguous` のエラー。`by` で指定する |

`by` には、両端の型のプロパティを1つずつまで書ける。同じ2つの型の間に別の関連があるときは、すべてに `by` を書いて区別する。

```dorothy
Address 1 -> 0..* Order by Order.billing;
Address 1 -> 0..* Order by Order.shipping;
```

自分自身への関連では、単一の参照は上限が1の端を、配列は上限が2以上の端を指すとみなす。どちらの端とも取れるなら右の端を指す。`Staff 0..1 -> 0..* Staff;` の `var boss: Staff?;` は左の端を指す。

## 3. 関連単体の検査

| コード | 条件 |
|---|---|
| `relation.unknown` | 型が、`spec` のある `class` か `struct` ではない |
| `relation.bounds` | 下限が上限より大きい。または上限が0である |
| `relation.conflict` | 同じ関連に、異なる多重度を書いた |
| `spec.duplicate` | 同じ関連か、同じ `invariant unique` を2回書いた |

同じ2つの型の関連は、別の `spec relation` に書いたものも、逆向きに書いたものも、同じ関連とみなす。両方に `by` があり、同じプロパティを含まない場合だけ、別の関連とする。

ここにエラーのある関連は、クラス設計と照合しない。

## 4. クラス設計との照合

### 4.1 3種類の結果

| 結果 | 意味 | 報告 |
|---|---|---|
| 仕様違反 | 設計が、仕様の許さない件数を明示している。または仕様の許す件数を表せない | `relation.type`、`relation.null`、`relation.count`、`relation.unique`、`relation.key`（エラー） |
| 対応付けの不足 | 関連に対応するプロパティがないか、1つに決まらない | `relation.missing`、`relation.ambiguous`（エラー） |
| 証明不能 | `spec` からは、件数や一意性を確定できない | `relation.unproved`（警告） |

報告の位置は、プロパティについてはその宣言、操作についてはその `func` か `constructor`、対応付けの不足と一意性については関連の側の宣言である。説明には、関連の名前と位置を含める。

### 4.2 プロパティの型

プロパティが取りうる件数を型と `invariant` から求め、相手の端の多重度と比べる。

| 型 | `0..1` | `1` | 上限が2以上 |
|---|---|---|---|
| `T` | 違反（0件を表せない） | 適合 | 違反（1件しか持てない） |
| `T?` | 適合 | 違反。ただし `invariant this.p != null;` があれば適合 | 違反 |
| `T[]` | 違反（2件以上持てる） | 違反 | `length` の範囲を比べる |

- `T[]` の `length` は0以上で何でもありうるとみなす。`1..*` なら `invariant this.items.length >= 1;` が、`1..3` なら加えて `<= 3` の条件が必要で、なければ `relation.unproved` の警告になる。
- 不変条件が仕様より厳しい場合も違反になる。`0..*` に `invariant this.items.length >= 1;` を書くと、仕様の許す0件を表せない。
- `T?[]` と、null を許す配列は違反とする。null は参照に数えない。
- `invariant this.open == 1 || this.items.length >= 1;` のように、ほかの値に依存する条件は「分からない」とする。

### 4.3 参照される側の件数

プロパティが片方の型にだけある場合、参照される側の件数はそのプロパティからは分からない。`Order.payment: Payment?` だけでは、次のどちらも否定できない。

- 複数の `Order` が同じ `Payment` を参照する（上限の証明不能）
- どの `Order` からも参照されない `Payment` がある（下限の証明不能）

多重度が `0..*` 以外なら `relation.unproved` の警告を出す。次の場合は出さない。

- 相手が `struct` である。値はそれを持つオブジェクトの一部なので、ちょうど1つに属する。多重度が1を含まなければ違反とする。
- 多重度が `0..1` で、そのプロパティの `invariant unique` を報告済みである。同じ原因の警告を繰り返さない。

両方の型にプロパティがある場合は、それぞれの件数を調べたうえで、互いを指し合うことは分からないので警告を1つ出す。

### 4.4 操作の契約

メソッド、コンストラクタ、関数の `ensures` が、多重度に反する件数を示していればエラーとする。

| 契約の例 | 多重度 | 結果 |
|---|---|---|
| `ensures this.items.length == 0;` | `1..*` | `relation.count` |
| `ensures this.items.length == old(this.items.length) - 1;` | `1..*` | `relation.count`（1件のときに0件になる） |
| 上に `requires this.items.length > 1;` を加えたもの | `1..*` | 適合 |
| `ensures this.customer == null;` | `1` | `relation.count` |
| `requires a != b; ensures a.order == order; ensures b.order == order;` | 注文の決済が `0..1` | `relation.unique`（同じ注文に決済が重複する） |

- 呼ばれる前は、関連と不変条件が成り立っているとみなす。
- `||` で分けた結果は、1つずつ調べる。どれか1つが必ず違反になればエラーとする。ただし、その件数を不変条件が除いていて、ほかの結果を選べるなら違反としない。
- `requires` がほかのプロパティやメソッドに依存し、違反になる場合を除いている可能性があれば、`relation.unproved` の警告にする。
- 契約が件数に触れていない操作は報告しない。不変条件があれば、実装がそれを守ることを契約の検証が調べる。不変条件がなければ、4.2の警告が出ている。
- 重複の検査では、`a != b` と書かれた引数と `this` だけを、別のオブジェクトとみなす。書かれていなければ、4.3の警告だけになる。

## 5. 一意性

```dorothy
invariant unique Customer.email in Shop.customers;
```

**集合**は、`in` に書いた配列のプロパティの要素である。`Shop` が複数あれば、1つの `Shop` ごとに1つの集合になる。集合に入っていない `Customer` は対象にならない。

`in` を省いた場合は、`spec` の中に `Customer[]` のプロパティがちょうど1つあれば、それを集合とする。1つに決まらなければ、集合を特定できないので `relation.unproved` の警告を出す。

**キー**は、1つのプロパティの値である。

- 整数型、`string`、`spec flow` の状態は値で、`class` への参照は同じオブジェクトかどうかで比べる。
- 浮動小数点数、配列、`struct` はキーにできない（`relation.key`）。
- null は、ほかの null と重複するとはみなさない。
- 複数のプロパティを組み合わせたキーは書けない。

証明できるのは、集合の要素が1つ以下だと不変条件から分かる場合だけである。それ以外は、集合への追加やキーの変更の後も一意であることを `spec` から証明できないので、`relation.unproved` の警告を出す。一意性を保つ責任は実装にあり、`example` で確かめる。

## 6. 参照先の削除と更新

Dorothy にオブジェクトを消す操作はない。この仕様で「削除」は、管理している集合（`Shop.products` など）から取り除くことを指す。残る参照は、プロパティの型で決まる。

| プロパティ | 参照先を集合から取り除いた後 | 参照先を変更した後 |
|---|---|---|
| `var p: T;`、`var p: T[];` | 参照は残り、参照先も存在し続ける | 変更が見える |
| `weak var p: T?;` | ほかに参照がなければ null になる | 変更が見える |
| `struct` の値か、値を写したプロパティ | 影響を受けない | 影響を受けない |

このため、多重度は次のように選ぶ。

- 削除後も相手が必要なら、下限を1にする。`weak` のプロパティは、不変条件があっても `relation.null` のエラーになる。
- 削除後に相手がなくなってよいなら、`0..1` にする。`weak` のプロパティを使える。

削除を理由に、多重度の違反になることはない。集合から取り除いても、参照の数は変わらないためである。

**例: 商品を削除しても、過去の注文明細を保持する。**

```dorothy
spec relation ShopData {
    Product 1 -> 0..* OrderItem;
}

spec class OrderItem {
    var product: Product; // 販売をやめた後も参照できる
    var price: int;       // 注文したときの価格。商品の価格が変わっても変わらない
    constructor(product: Product) { ensures this.price == product.price; }
}
```

`Shop.products` から商品を取り除いても、`OrderItem.product` は同じ商品を指し続ける。商品の名前や価格の変更は過去の明細からも見えるので、注文したときの値が必要なら、`price` のように写しておく。

データベースの外部キーのような、削除の禁止や連鎖を指定する構文はない。削除を禁止する条件は、取り除くメソッドの `requires` に書く。

## 7. コマンド

### 7.1 dorothy check

`dorothy check` と通常のコンパイルの両方で検査する。実装との照合より先に行い、未実装があっても、その一覧と一緒に報告する。

`--json` の形式は [spec 仕様書](spec-block.md)の8章と同じである。`target` は `spec relation` の名前、`related` は関連か、関係する宣言の位置である。警告だけなら終了コードは0である。

### 7.2 dorothy graph

```text
dorothy graph <file> --relation <名前>
```

指定した `spec relation` を、Mermaid の ER 図として標準出力に書く。検査は行わないので、3章のエラーがある関連も描ける。

```mermaid
erDiagram
    n_Customer["Customer"] {
        string email UK
    }
    n_Order["Order"]
    n_OrderItem["OrderItem"]
    n_Payment["Payment"]
    n_Customer ||--o{ n_Order : "1 -> 0..*"
    n_Order ||--|{ n_OrderItem : "1 -> 1..*"
    n_Order ||--o| n_Payment : "1 -> 0..1"
```

線の端の記号で表せるのは、0、1、複数の区別だけである。`2..5` のような多重度も正確に分かるように、線のラベルに多重度を書く。`by` があれば、それもラベルに書く。`UK` は `invariant unique` のプロパティを示す。

## 8. エラー

| コード | 条件 |
|---|---|
| `relation.unknown` | 関連か `invariant unique` の型が、`spec` のある `class` か `struct` ではない |
| `relation.bounds` | 多重度の下限が上限より大きいか、上限が0である |
| `relation.conflict` | 同じ関連に、異なる多重度を書いた |
| `relation.missing` | 関連に対応するプロパティがない。または、書いたプロパティが `spec` にない |
| `relation.ambiguous` | 対応するプロパティの候補が複数ある |
| `relation.type` | `by` のプロパティが相手の型を指していない。または `in` のプロパティが、その型の配列ではない |
| `relation.null` | 必須の参照が null になりうる。または、任意の参照が null になれない |
| `relation.count` | 単一と配列の区別、不変条件、操作の契約が多重度に反する |
| `relation.unique` | 操作の契約が、別のオブジェクトに同じ相手を持たせ、多重度に反する |
| `relation.key` | 一意性のキーにできない型である |
| `relation.unproved` | 件数か一意性を、`spec` から証明できない（警告） |

重複した宣言は `spec.duplicate`、書く場所の誤りは `spec.location` とする。

## 9. 保証の範囲

`spec relation` が確かめるのは、クラス設計が関連に従っていることである。次のものは検査の対象外で、適合と報告したことにならない。

- 実装が不変条件と契約を守ること。これは契約の検証が受け持つ。
- データベースやファイルなど、プログラムの外にあるデータと、プログラム以外による更新。
- `relation.unproved` の警告が出た件数と一意性。
- 契約に書かれていない件数の変化。
- `any` の値や、`customerId: int` のような識別子による参照。`relation.missing` か `relation.type` になる。
- `spec trait` の契約。
- すべての関連を満たすデータを、実際に作れること。両端が `1` で互いを `T` で参照する設計は、エラーにならない。
