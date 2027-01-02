# class・impl・trait 仕様書

- 状態: 草案。実装済み。継承と `class` 内のメソッドは廃止した
- 対象: Dorothy 言語コア
- 範囲外: `spec` ブロック（[spec 仕様書](spec-block.md)で定める）、ジェネリックな関数と型、アクセス修飾子

この文書で「現行」とは、草案作成時点の `develop-llvm` ブランチの挙動を指す。

## 1. 概要

クラスが兼ねていた役割を、3つの構文に分ける。

| 構文 | 役割 |
|---|---|
| `class` / `struct` | データの定義。フィールドとコンストラクタだけを持つ |
| `impl` | 型に振る舞いを与える |
| `trait` | 型が備えるべき振る舞いを定義する |

**継承は廃止する。** `class A: B`、`abstract`、`override`、`super` は使えない。

`class` と `struct` の違いは、参照か値かだけである。

| | `class` | `struct` |
|---|---|---|
| 代入・引数渡し | 同じ実体を共有する | コピーする（引数としての制限は 4.4） |
| メモリ管理 | ARC | 値として保持し、中の参照を ARC で管理する |
| `null` | `T?` で可 | 不可 |
| `any` への変換 | 可 | 不可（6.2） |
| VM ターゲット | 不可 | 可 |

## 2. 全体の例

```dorothy
import "stdio.h";

trait Shape {
    func area() -> int;
    func isLarge() -> int { return this.area() > 100; }
}

class Square {
    var side: int;
    constructor(side: int) { this.side = side; }
}

impl Square {
    func grow(amount: int) { this.side = this.side + amount; }
}

impl Shape for Square {
    func area() -> int { return this.side * this.side; }
}

func show(shape: any Shape) {
    printf("%d %d\n", shape.area(), shape.isLarge());
}

func main() -> int {
    let square: Square = Square(10);
    square.grow(5);
    show(square);          // 225 1
    return 0;
}
```

## 3. 文法

`{ x }` は0回以上の繰り返し、`[ x ]` は省略可能を表す。`Block`、`Expression`、`ID` は現行の定義に従う。

```ebnf
TopLevel     = ClassDef | StructDef | TraitDef | ImplDef | Function | Import ;

ClassDef     = "class" ID "{" { ClassField | Constructor } "}" ;
StructDef    = "struct" ID "{" { Field | Constructor } "}" ;
ClassField   = [ "weak" ] Field ;
Field        = "var" ID ":" Type ";" ;
Constructor  = "constructor" Params Block ;

TraitDef     = "trait" ID "{" { TraitMethod } "}" ;
TraitMethod  = Signature ( ";" | Block ) ;

ImplDef      = "impl" ID [ "for" ID ] "{" { Method } "}" ;
Method       = Signature Block ;

Signature    = "func" ID Params [ ( "->" | ":" ) Type ] ;
Params       = "(" [ Param { "," Param } ] ")" ;
Param        = [ "let" | "var" ] ID ":" Type ;

Type         = BaseType [ "?" ] { "[" "]" } ;
BaseType     = Primitive | "Array" "<" Type ">" | "any" ID | ID ;

CastExpr     = PostfixExpr [ "as" ID ] ;
```

- `PostfixExpr` は、呼び出し、メンバー参照、添字までを含む式である。`as` は単項演算子や二項演算子より強く結合する。
- `impl A for B` では、`A` が trait、`B` が型である。
- `any Shape?` は「null を許す `any Shape`」を表す。`any Shape[]` は `Array<any Shape>` と同じである。
- 戻り値の型は `->` で書くことを推奨する。`:` は現行との互換のために残す。

### 3.1 予約語

- **追加**: `trait`、`impl`
- **文脈依存**: `any`、`as`。`any` は型の位置で直後に名前が続くとき、`as` は式の直後にあるときだけ特別な意味を持つ。それ以外では識別子として使える。`frameworks/glinda/region.dorothy` に `any` という名前のメソッドがあるため、予約語にはしない。
- **廃止**: `abstract`、`override`、`super`。誤用を案内するため、予約語としては残し、使用をエラーにする。

## 4. class と struct

### 4.1 書けるもの

`class` と `struct` の本体には、`var` フィールドと、最大1つの `constructor` を書ける。`weak var` は `class` だけで使える。`func` はエラーである。

### 4.2 コンストラクタ

コンストラクタの規則は、継承に関するものを除き従来と同じとする。

- 呼び出しは `Square(10)` と書く。
- コンストラクタのない `struct` は、`Size(w=3, h=4)` のようにフィールド名を付けて初期化する。順序は自由で、書かないフィールドは 0 か null になる。名前のない値、存在しないフィールド、重複はエラーである（`struct.field`）。`spec` に `invariant` がある `struct` は、値を渡すならコンストラクタが必要である。不変条件が使うフィールドは、その型のコードだけが変更できるためである。
- コンストラクタのない `class` には、引数を渡せない。
- コンストラクタの中で、同じ型の値を作れる。`struct` でも、2 つの型が互いに作り合ってもよい（#384）。終わらない再帰は、関数の再帰と同じように実行時に異常終了する。
- 非 null の参照フィールドは、すべての終了経路で初期化しなければならない。
- `class` のコンストラクタでは、`this` を外へ渡したり、`this` のメソッドを呼んだりできない。初期化が終わっていないためである。

コンストラクタを `impl` ではなく型の側に置くのは、データの定義だけを読めば初期化漏れを検査できるようにするためである。

### 4.3 フィールドへのアクセス

アクセス修飾子は設けない。型の外からの参照と書き込みは、`spec` のプロパティと `writes` で制限する（[spec 仕様書](spec-block.md) 3.4、5.2）。

### 4.4 引き継ぐ現行の規則

- 継承がないので、ある `class` の変数、フィールド、引数、戻り値、配列の要素に、別の `class` のインスタンスは入れられない（`class.type`）。`Array<A>` と `Array<B>` も互いに変換できない。いくつかの `class` をまとめて扱うときは、`any Trait` を使う。
- ARC と `weak` の規則。`weak` フィールドの型は、null を許す `class` 型に限る。
- null 安全性の規則。
- `struct` の代入 `p = q;` は、すべてのフィールドの値をコピーする。両辺には、変数、フィールドにある `struct`、配列の要素を書ける。この代入は値を持たないため、`a = b = c;` とは書けない（`struct.type`）。
- `struct` のコンストラクタとメソッドは、`struct` を引数に取れない。`struct` のメソッドは、`struct` を返せない。
- `class` のコンストラクタとメソッドは、関数と同じように `struct` を引数に取れる。`class` のメソッドは `struct` を返せる。どちらも値をコピーする。返した値のフィールドやメソッドを使うには、先に変数へ入れる。変数へ入れずに `k.g().x` のように書くと、エラーになる（`struct.type`）。

## 5. impl

### 5.1 固有の impl

`impl T { ... }` は、`T` に固有のメソッドを与える。

- `T` は、プログラム内で定義された `class` か `struct` でなければならない。プリミティブ型、`string`、`Array`、`any` には書けない。
- 同じ `T` に対して、複数の `impl` を書ける。別のファイルに分けてもよい。
- 中に書けるのは、本体を持つ `func` だけである。フィールドと `constructor` は書けない。
- メソッドの中では、`this` が対象の実体を指す。`struct` の場合もコピーではなく元の実体を指し、変更は呼び出し元に反映される。

### 5.2 trait の impl

`impl Shape for Square { ... }` は、`Square` が `Shape` を備えることを宣言する。

- 同じ trait と型の組み合わせは、プログラム全体で1つだけである。
- 本体のないメソッドは、すべて実装しなければならない。
- デフォルト実装のあるメソッドは、省略すればデフォルトが使われ、書けば置き換わる。
- trait にないメソッドは書けない。固有の `impl` に書く。
- 実装すべきものがなければ、`impl Marker for Square {}` のように空でもよい。
- シグネチャを満たす固有メソッドがあっても、trait を実装したことにはならない。必ず `impl ... for` を書く。

### 5.3 シグネチャの一致

trait と `impl` のメソッドは、次のすべてが一致しなければならない。

- 引数の数と順序
- 各引数の型と、null を許すかどうか
- 戻り値の型と、null を許すかどうか

引数の名前と `let` / `var` は違っていてもよい。戻り値の型を省略した場合は、現行どおり `long` とみなす。数値型どうしの暗黙変換や、null 許容の緩和は認めない。

### 5.4 名前の重複

1つの型が持つメソッドの名前は、固有の `impl` とすべての trait を通じて一意でなければならない。重複はエラーである。trait のデフォルト実装から得たメソッドも数える。

そのため `value.method()` の呼び出し先は常に1つに決まり、trait 名で修飾する構文は設けない。同名のメソッドを持つ2つの trait を、1つの型に実装することはできない。

### 5.5 宣言の順序

`class`、`struct`、`trait`、`impl` は、どの順序で書いてもよい。重複や実装漏れの検査は、すべての import を読み込んだ後に行う。型と trait の名前は同じ名前空間に属し、重複はエラーである。

## 6. trait

### 6.1 定義

- trait に書けるのは `func` だけである。フィールドと `constructor` は書けない。
- 本体を `;` にすると実装必須、`{ ... }` にするとデフォルト実装になる。
- 他の trait を継承することはできない。
- デフォルト実装の中では、`this` は**同じ trait のメソッドを呼び出す対象としてだけ**使える。フィールドの参照や、`this` を値として渡す・代入する・返すことはできない。実際の型が分からないためである。

### 6.2 any 型

trait の名前は、単独では型として使えない。実行時に実装を選ぶ値の型は `any Shape` と書く。

`any Shape` には、`Shape` を実装した `class` の値を暗黙に変換できる。変換が起こるのは、代入、変数の初期化、引数渡し、`return`、配列リテラルの要素、配列への `push` と要素の代入である。

```dorothy
var shapes: Array<any Shape> = [];
shapes.push(Square(3));
```

- `any Shape` の値に対して呼べるのは、`Shape` のメソッドだけである。
- `any Shape` は元の実体を共有し、強い参照として数える。
- `struct` は `any` に変換できない。値のコピーをどこに置き、誰が所有するかを決める必要があるためである。`struct` に trait を実装し、具体的な型のまま呼ぶことはできる。
- `Array<Square>` を `Array<any Shape>` に変換することはできない。要素の表現が異なり、別の型の値を追加できてしまうためである。
- `any A` を `any B` に変換することはできない。
- `any` の値は C 関数に渡せない。
- `weak var` の型にはできない。

null を許す場合は `any Shape?` と書く。使う前に null でないと証明する規則は、`class` と同じである。

`==` と `!=` は、同じ実体を指すかどうかを比べる。`any Shape` どうし、`any Shape` と `Shape` を実装した `class`、`null` との比較ができる。`Array` の `remove` もこの比較に従う（`string` の要素は、`==` と同じく内容で探す。`null` は `null` だけに一致する）。`class` の参照と同じく、`<` などの大小比較と、数値との比較はエラーにする（`operand.type`）。

### 6.3 as による型の確認

`式 as T` は、`any` の値の実際の型が `T` かどうかを実行時に確かめる。結果の型は `T?` で、一致しなければ `null` になる。

```dorothy
let square: Square? = shape as Square;
if (square != null) {
    square.grow(1);
}
```

- 式の型は `any Trait` か `any Trait?` でなければならない。値が `null` なら結果も `null` である。
- `T` は、その trait を実装した `class` でなければならない。実装していなければ常に失敗するので、コンパイルエラーとする。
- `any` から `class` への暗黙の変換はない。

### 6.4 呼び出し先の決定

- 式の型が `class` か `struct` なら、コンパイル時に決まる。
- 式の型が `any Trait` なら、実行時に決まる。
- デフォルト実装の中の `this.method()` は、実際の型の実装を呼ぶ。

## 7. エラー

位置は `ファイル:行:列` で示す。

| コード | 条件 |
|---|---|
| `class.method` | `class` か `struct` の本体に `func` がある |
| `class.inheritance` | `class A: B` と書いた |
| `removed.keyword` | `abstract`、`override`、`super` を使った |
| `impl.unknown_type` | 対象が `class` でも `struct` でもない |
| `impl.unknown_trait` | `for` の前の名前が trait ではない |
| `impl.member` | `impl` にフィールド、`constructor`、本体のない `func` がある |
| `impl.duplicate_trait` | 同じ trait と型の `impl` が複数ある |
| `impl.duplicate_method` | 1つの型に同名のメソッドが複数ある |
| `impl.missing_method` | 実装必須のメソッドがない |
| `impl.extra_method` | trait にないメソッドがある |
| `impl.signature` | シグネチャが trait と一致しない |
| `trait.member` | trait にフィールドか `constructor` がある |
| `trait.inheritance` | `trait A: B` と書いた |
| `trait.default_this` | デフォルト実装で `this` を許可されない形で使った |
| `any.missing` | trait の名前を `any` なしで型として使った |
| `any.unknown_trait` | `any` の後の名前が trait ではない |
| `any.not_implemented` | trait を実装していない型を `any` に変換した |
| `any.struct` | `struct` を `any` に変換した |
| `any.weak` | `weak var` の型に `any` を使った |
| `any.c_argument` | `any` の値を C 関数に渡した |
| `class.type` | `class` のインスタンスを、別の `class` の値として使った（#379） |
| `struct.type` | `struct` の値を、別の型の値や演算の対象として使った |
| `struct.field` | コンストラクタのない `struct` の初期化で、名前のない値、存在しないフィールド、重複したフィールド、`invariant` のある型への値を書いた |
| `as.source` | `as` の左辺が `any` ではない |
| `as.target` | `as` の右辺が、その trait を実装した `class` ではない |

重複のエラーには、両方の宣言の位置を含める。実装漏れのエラーには、不足しているメソッドのシグネチャをすべて含める。

```text
shapes.dorothy:12:6: error[impl.missing_method]: Square does not implement all of Shape
  missing: func area() -> int (shapes.dorothy:4:5)
```

## 8. 実装の指針（参考）

この章は規則ではない。

- `any Trait` は、`class` の参照と同じ1つのポインタで表す。ARC、配列、null の検査、比較は `class` と同じ処理で済む。
- プログラム全体の trait メソッドに、重複しない vtable の番号を割り当てる。trait を実装する `class` の vtable は、先頭にこの番号の欄を持ち、実装しない trait の欄は空にする。呼び出しは、実体の vtable の決まった番号を読むだけでよい。その代わり、vtable の大きさは「trait を実装する `class` の数 × trait メソッドの総数」に比例する。
- vtable は `class` ごとに1つなので、`as T` は vtable のアドレスの比較で済む。
- デフォルト実装は、それを使う型ごとに複製する。
- `class` と `any` は LLVM ターゲットだけで使える。`struct` への `impl` と、それに対する trait の実装は、VM でも使えるようにする。

## 9. 移行

### 9.1 置き換え方

| 現行 | 移行後 |
|---|---|
| `class` 内の `func` | `impl T { ... }` に移す |
| `abstract class`（フィールドなし） | `trait` |
| `abstract func` | 本体のない trait メソッド |
| 上書きを前提とした通常のメソッド | デフォルト実装を持つ trait メソッド |
| `override func` | `impl Trait for T` のメソッド |
| 基底クラスのフィールド | 各 `class` に書くか、共通データの `class` をフィールドに持つ |
| `super.method()` | フィールドに持った実体への委譲 |
| 基底クラス型の変数・引数 | `any Trait` |
| 派生型への暗黙の代入 | `as` |

### 9.2 既存のフレームワーク

Glinda と Munchkin は、次のとおり移行した。

- **Glinda の `Component`**: `entity` と `next` のフィールドを持っていたので、そのままでは trait にできなかった。`next` は `Entity` が持つ `Array<any Component>` に、`entity` は `update(owner: Entity)` のような引数に置き換えた。`init`、`update`、`render` は、何もしないデフォルト実装を持つ。
- **`Entity.getComponent()`**: 戻り値を派生型の変数へ直接代入していた箇所に、`as` を付けた。

  ```dorothy
  let tc: TransformComponent? = ent.getComponent(tName) as TransformComponent;
  ```

- **`MunchkinCommand` と `MunchkinFunction`**: デフォルト実装を持つ trait にした。
- **`MunchkinTextBridgeComponent`**: `MunchkinBridgeComponent` を継承せず、`bridge` フィールドに持って委譲する。`stepDt` は `setStepDt()` で設定する。
- **継承して使う公開クラス**: 次のクラスは、利用者が継承して拡張することを前提にしていた。継承していた利用者は書き換えが必要になる。

  | クラス | 移行後 |
  |---|---|
  | `MunchkinType` | `accepts` を持つ trait |
  | `MunchkinMessages` | `text` を持つ trait。標準の文章はデフォルト実装にした。そのまま使う時は `MunchkinStandardMessages()` を渡す |
  | `MunchkinScriptChecker` | フックだけを `MunchkinCheckerHooks` に分け、検査器が `hooks` フィールドに持つ |
  | `MunchkinScreen` | フックを `MunchkinScreenHooks` に分け、`hooks` フィールドに持つ |
  | `MunchkinScreens` の `make` | `MunchkinScreenMaker` に分け、`maker` フィールドに持つ |
  | `GlindaAudio` の `ambient()` | `GlindaAmbient` の `fill` に分け、`ambient` フィールドに持つ |

  検査器のフックには、`allowsFunction` のように検査器の表を読むものがある。デフォルト実装はフィールドを参照できないので（6.1）、持ち主を引数で渡す。画面と音声のフックも同じ形である。

  ```dorothy
  trait MunchkinCheckerHooks {
      func allowsFunction(checker: MunchkinScriptChecker, name: string) -> int {
          return checker.table.knowsFunction(name);
      }
      func onEnd(checker: MunchkinScriptChecker) {}
  }
  ```

### 9.3 段階

移行は完了した。`class` と `struct` の本体の `func`、継承、`abstract`、`override`、`super` は、7章のエラーになる。

## 10. 今回は決めないこと

次の機能は、上の規則と矛盾せずに後から追加できる。

- `struct` から `any` への変換
- trait どうしの継承や、`any A` から `any B` への変換
- `weak var` での `any`
- `func show<T: Shape>(shape: T)` のような、trait を条件とするジェネリクス
- `this` を取らないメソッド
- 同名メソッドを trait 名で呼び分ける構文
