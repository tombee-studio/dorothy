# Munchkin 言語仕様書 (Language Specification)

本書は、**Dorothy** 言語で実装され、**Glinda ECS Game Framework** 上で動作する次世代UI・シナリオ・アクション制御スクリプト言語 **Munchkin（マンチキン）** の完全な言語仕様書です。

---

## 1. 概要と設計思想 (Overview & Philosophy)

**Munchkin**（拡張子: `.mck` / コンパイル済みバイナリ: `.mckb`）は、従来の Tombee Action Script (TAS) の強みであった「イベントドリブン＋シーケンシャル制御」を継承しつつ、**基本的な2Dゲーム開発（UIレイアウト、エンティティ・プレハブ定義、移動・衝突演算、イベント駆動シナリオ）が `.mck` ファイルの記述のみで100%完結**し、かつ **すべての `@` コマンドや組み込み関数を Glinda Framework 側から外的に設定・拡張できる** オープン・アーキテクチャを採用したスクリプト言語です。

1. **テキストベースの宣言的 UI レイアウト (`ui`)**:
   - コンテナ階層（`panel`, `box`, `vstack`, `hstack`, `label`, `button`, `progress_bar`, `spacer` 等）とリアクティブな式バインディングによるUI構築。
2. **イベントトリガーによるシナリオ進行 (`scenario` / `on` / `when`)**:
   - `on <event>`, `when (<cond>)` トリガーと `@` 非同期タイムラインコマンド（`@wait`, `@wait_event`, `@wait_until`, `@tween` 等）によるチュートリアル・カットシーン・ゲームルール制御。
3. **演算によるオブジェクト操作**:
   - Glinda の `Entity` / `Component` / `UI` プロパティに対する直感的なドットパス参照と算術・複合代入演算（`+=`, `-=`, `*=`, `/=`）。
4. **コマンド・関数の完全外部定義化 (Extensible Registry)**:
   - `@` コマンド名や関数名、UI要素名は言語仕様の予約語ではなく、Glinda Framework（ホスト側）から `MunchkinRuntime` に動的に登録・拡張可能。
5. **Munchkin 単体でのゲーム完結性 (`entity` / `prefab`)**:
   - 静的な `entity` と動的に `@spawn` 可能な `prefab`、および Glinda 標準プラグイン（入力・衝突判定・数学関数・標準コマンド）により、Dorothy 側のコードを書き換えることなく `.mck` のみでフルゲームの実装が完結。
6. **バイナリ高速読み込み (`.mckb`)**:
   - リリースビルド時は `.mck` を事前コンパイルした `.mckb` (Munchkin Binary) として出力し、Lexer / Parser / AST 構築を完全にスキップして高速ロード可能。

---

## 2. システムアーキテクチャ (System Architecture)

```mermaid
flowchart TD
    subgraph GameDev ["ゲーム開発者が記述するファイル (.mck / .mckb)"]
        MCK["game.mck / tutorial.mck<br>・ui (HUD / ダイアログ / ボタン)<br>・entity / prefab (移動 / 衝突 / 状態)<br>・scenario (イベント進行 / スポーン)"]
    end

    subgraph MunchkinCore ["Munchkin Language Core (Implemented in Dorothy)"]
        LEX["MunchkinLexer"] --> PARSER["MunchkinParser"]
        PARSER --> COMPILER["MunchkinCompiler"]
        COMPILER -->|compileBinary()| BIN[(".mckb バイナリ")]
        BIN -->|loadBinary()| IMG["MunchkinProgramImage"]
        COMPILER -.->|loadSource()| IMG
        IMG --> VM["MunchkinVM (Bytecode & Coroutine Engine)"]
    end

    subgraph GlindaBridge ["Glinda Extensible Registry (外部設定レイヤー)"]
        CMD_REG["CommandRegistry<br>(@wait, @tween, @spawn, カスタム@コマンド)"]
        FN_REG["FunctionRegistry<br>(key_down, collides, count_tag, rgb, clamp...)"]
        UI_ENGINE["Glinda UI Layout & Render Engine"]
        ECS["Glinda ECS (Scene / Entity / Component)"]
    end

    MCK --> LEX
    VM <--> CMD_REG
    VM <--> FN_REG
    VM <--> UI_ENGINE
    VM <--> ECS
```

---

## 3. 字句・文法仕様 (Lexical & Grammar Specification)

### 3.1 予約語一覧 (Core Keywords Only)

コマンド名（`@...`）、UIウィジェット名、イベント名、コンポーネント名は予約語から分離されており、Munchkin 言語コアの予約語は以下の最小セットで構成されます。

| 分類 | 予約語 | 説明 |
| :--- | :--- | :--- |
| **トップレベル宣言** | `ui`, `entity`, `prefab`, `scenario`, `func` | UI定義、エンティティ定義、動的生成ひな形定義、シナリオ定義、補助関数 |
| **ECS・参照** | `use`, `this` | Glinda Component の装着、自インスタンス参照 |
| **イベント・トリガー** | `on`, `command`, `when`, `emit` | イベントハンドラ定義、命令の定義、条件割り込みトリガー、イベント発行 |
| **変数・型** | `var`, `let`, `int`, `float`, `number`, `string`, `bool` | 変数・定数宣言および基本型 |
| **制御構文** | `if`, `else`, `for`, `while`, `loop`, `return` | 条件分岐およびループ制御 |
| **リテラル** | `true`, `false`, `null` | 真偽値および null |

### 3.2 演算子と優先順位 (Operators & Precedence)

| 優先度 | 演算子 | 結合規則 | 説明 |
| :---: | :--- | :---: | :--- |
| 1 (高) | `()`, `[]`, `.`, `@` | 左結合 | グループ化、ベクタ/配列リテラル、ドットパスアクセス、コマンド呼び出し |
| 2 | `-` (単項), `!`, `&` | 右結合 | 符号反転、論理否定、プロパティ参照取得 |
| 3 | `*`, `/`, `%` | 左結合 | 乗算、除算、剰余 |
| 4 | `+`, `-` | 左結合 | 加算（数値加算・文字列連結）、減算 |
| 5 | `<`, `<=`, `>`, `>=` | 左結合 | 大小比較 |
| 6 | `==`, `!=` | 左結合 | 等価比較 |
| 7 | `&&` | 左結合 | 論理積 |
| 8 | `\|\|` | 左結合 | 論理和 |
| 9 (低) | `=`, `+=`, `-=`, `*=`, `/=` | 右結合 | 代入および複合代入演算 |

`==` / `!=` は、どちらかの辺が文字列なら文字列として比較します（`0 == "abc"` や、未定義名と `"play"` の比較が数値化で一致することはありません）。

### 3.3 文字列リテラル (String Literals)

文字列は `"` で囲みます。改行は文字列の中にそのまま書くと入ります。次のエスケープが使えます。

| 書き方 | 意味 |
| :--- | :--- |
| `\"` | ダブルクォート |
| `\\` | バックスラッシュ |
| `\n` | 改行 |
| `\t` | タブ |
| `\r` | 復帰 |

上記以外の `\x` は、そのまま 2 文字（`\` と `x`）として残ります。`.mckb` の文字列プールには展開後の文字列が入ります。

### 3.4 名前の解決と未定義名の警告 (Name Resolution & Warnings)

式の中の名前は、ローカル変数 → 実行中インスタンスの変数 → 先頭 `scenario` の変数 → ドットパス（`inst.var`, `inst.Component.prop`, `ui.<ui>.<node>.<prop>`）の順に解決します。`entity` / `prefab` / `scenario` 名や生存中のインスタンス名を単独で書くと、その名前の文字列になります（例: `collides(this, paddle)`）。

どれにも当たらない名前は空の値になり、警告を出します。警告は `MunchkinRuntime.warnings` に溜まり、標準出力にも出ます。

```
[munchkin] warning: example/game.mck:12: undefined variable 'stat' in 'game.stat'
```

- **コンパイル時**（`.mck` の読み込み）: 宣言済みの変数・ハンドラ引数・代入先・オブジェクト名・コンポーネント名と照合して警告します。
- **実行時**: 未定義名の参照、未登録の関数・`@` コマンドの呼び出しを、命令ごとに 1 回だけ警告します（コンパイル時に警告済みの箇所は繰り返しません）。`.mckb` は行番号を持たないので、行番号なしで出ます。
- `@show_ui game_hud` のようなコマンド引数の名前は、従来どおり名前そのものの文字列として渡り、警告しません。

---

## 4. トップレベル宣言ブロック仕様

### 4.1 `ui` ブロック（テキストベース UI レイアウト）

UIを階層的なツリー構造で定義します。プロパティには定数だけでなく任意の**式（Expression）**を記述でき、参照先の変数が変化するとUI表示も毎フレームリアクティブに更新されます。

```munchkin
ui tutorial_hud {
    panel "top_bar" {
        anchor: "top_stretch"
        height: 48
        padding: 12
        bg_color: rgba(20, 24, 36, 220)

        hstack(gap: 16) {
            label "step_badge" {
                text: "STEP " + tutorial.step + " / 3"
                color: rgb(255, 220, 80)
            }
            label "objective_text" {
                text: tutorial.objective
                color: rgb(255, 255, 255)
            }
            spacer()
            button "skip_btn" {
                size: [88, 28]
                text: "Skip >>"
                on click {
                    emit "tutorial_skipped"
                }
            }
        }
    }
}
```

### 4.2 `entity` / `prefab` ブロック（ECS オブジェクト定義）

`entity` はシーン開始時に生成される単一オブジェクト、`prefab` は `@spawn("name", args...)` によって実行時に複数生成可能なテンプレートです。

```munchkin
entity paddle {
    use Transform(x: 270, y: 440, width: 100, height: 16)
    use RectRenderer(r: 80, g: 180, b: 255)

    var speed: int = 8

    on update(dt) {
        if (key_down("LEFT") || key_down("A")) {
            this.Transform.x -= this.speed
        }
        if (key_down("RIGHT") || key_down("D")) {
            this.Transform.x += this.speed
        }
        this.Transform.x = clamp(this.Transform.x, 0, 640 - this.Transform.width)
    }
}

prefab brick(bx: int, by: int, pts: int) {
    use Transform(x: bx, y: by, width: 68, height: 18)
    use RectRenderer(r: 240, g: 120, b: 80)
    use Tag("brick")

    var points: int = pts

    on update(dt) {
        if (collides(this, ball)) {
            ball.vy = -ball.vy
            game.score += this.points
            @destroy(this)
        }
    }
}
```

### 4.3 `scenario` ブロック（イベントトリガー & シナリオ進行）

```munchkin
scenario tutorial {
    var step: int = 1
    var message: string = ""

    on start {
        @show_ui("tutorial_hud")
        this.message = "移動キーでパドルを動かしてみましょう！"
        @wait_until(paddle.Transform.x != 270)
        this.step += 1
        @tween(target_orb.Transform.y, to: 160, duration: 40)
        emit "tutorial_completed"
    }

    when (this.step > 3) {
        @hide_ui("tutorial_hud")
    }
}
```

---

### 4.4 コルーチンとしてのハンドラ

`on …` の中身は、一回の呼び出しが一本の流れ（コルーチン）です。`@wait` などで止まっている間も、ほかの流れは進みます。

- ハンドラの中で宣言した `var` は、その流れだけの変数です。同じハンドラが重なって動いても混ざりません。流れをまたいで使う値は `scenario` の直下に宣言します。
- 続けて並べた `@wait` と `@tween` は、フレームの端数を次へ引き継ぎます。繰り返しても遅れがたまりません。
- `while` で `@wait_until` などの待つ命令を繰り返しても、条件が成り立ったままなら 1 フレームに 1 周しか進みません。

| 命令 | 進む時 |
| :--- | :--- |
| `@wait_event 名前` | 待っている間にイベントが起きた時 |
| `@wait_signal 名前` | 上に加え、その流れがほかの命令で止まっている間に起きていた時も、すぐ進む。何度起きていても届くのは 1 回 |
| `@wait_until 条件` | 条件が成り立った時 |

### 4.5 `command`（スクリプトで定義する命令）

```munchkin
scenario captions {
    var usual: float = 4.0;

    // @say "文", 秒;
    command say(text: string, seconds: number = usual) {
        hud.caption = text;
        @wait seconds;
    }
}

scenario main {
    on start() {
        @say "聞こえるか";
        @say "こっちだ", 1.5;
    }
}
```

- `command say(…) { … }` を書くと、どの流れからも `@say` で呼べます。中で待てば、呼んだ側もそこで待ちます。
- 書ける場所は `on` と同じです。中の `this` は、命令を定義した側のインスタンスです。
- 引数には型が必要です（4.6）。戻り値はありません。
- 引数の数が合わない呼び出しは、警告を出して実行しません。
- イベントでは動きません。`emit "say"` と `@say` は別のものです。
- ホストが登録した同じ名前の命令があれば、そちらを使い、警告を出します。定義が 2 つあれば先のものを使います。
- 呼び出しの入れ子は 32 段までです。
- `command` は宣言の位置でだけ特別な意味を持ちます。変数などの名前にも使えます。

以前の書き方 `on command_say { … }` も動きますが、新しいスクリプトでは使いません。引数は `arg(i)`（そのまま）、`arg_text(i)`（文字列）、`arg_number(i)`（数）で 0 番から読みます。2 つ目の値は省略時の値で、`arg_count()` は個数です。

### 4.6 `on` と `command` の引数

```ebnf
handler = ( "on" | "command" ) 名前 [ "(" [ 引数 { "," 引数 } ] ")" ] "{" 文 "}" ;
引数    = 名前 [ ":" 型 ] [ "=" 省略時の値 ] ;
```

```munchkin
scenario battle {
    on hit(target: slime, amount: number, critical: bool = false) {
        if (critical) { amount *= 2; }
        target.hp -= amount;
    }
    on start() { @emit "hit", slime_1, 3; }
}
```

- 引数がない時だけ `()` を省略できます。`on start { … }` と `on start() { … }` は同じです。
- 引数はその流れだけの変数で、同じ名前の変数より優先します。
- 省略時の値には式を書けます。それより前の引数も使えます。省略できる引数は後ろにまとめます。
- `on` では型を省略できます（`on update(dt)`）。型のない引数は、値をそのまま受け取ります。
- `@emit "名前", 値, 値, …` と `emit("名前", 値, 値, …)` で、いくつでも値を渡せます。余った値は無視します。足りない値は、省略時の値か、型の初期値（`0`・`""`・`false`）になり、後者は警告します。

| 型 | 受け取る値 | 合わない値 |
| :--- | :--- | :--- |
| `string` | 文字列 | 警告して変換する |
| `number` | 整数と小数 | 警告して変換する |
| `int` | 整数 | 警告して変換する（小数は切り捨て） |
| `float` | 小数。整数は小数になる | 警告して変換する |
| `bool` | `true` / `false`、数 | 警告して変換する |
| `entity` | 生存中の entity（`prefab` から作ったものを含む） | 下を参照 |
| `entity` / `prefab` / `scenario` の名前 | その生存中のインスタンス | 下を参照 |
| ホストが登録した名前（5.2 の `registerType`） | ホストが認めた値 | 下を参照 |

下の 3 つは変換できないので、合わない値を渡すと、`command` は警告して実行せず、`on` は空の値を受け取って警告します。名前が重なった時は、表の上にあるものを優先します。

オブジェクトの引数に入るのは、インスタンスの名前です。`target.hp` や `target.Transform.x` で、その値を読み書きできます。呼ぶ側では `this` で自分を渡せます。

---

## 5. Glinda Framework からの外部コマンド・関数設定仕様

コマンド（`@<name>`）および関数（`<name>(...)`）は言語仕様に固定されず、`MunchkinRuntime` に対して外的に登録されます。

### 5.1 カスタム `@` コマンドの外部登録インターフェース

```dorothy
trait MunchkinCommand {
    // コマンド開始時に呼ばれる。
    // 戻り値: 0 = 即時完了(Sync), 1 = サスペンドして次フレーム以降 onUpdate を呼ぶ(Async)
    // 書かなければ、すぐに完了する。
    func onStart(ctx: CommandContext) -> int { ctx.complete(); return 0; }

    // サスペンド中に毎フレーム呼ばれる。dt は経過した秒数。
    // 戻り値: 0 = 完了(次命令へ進む), 1 = 待機継続, 2 = 引数を評価し直す
    func onUpdate(ctx: CommandContext, dt: double) -> int { ctx.complete(); return 0; }
}

trait MunchkinFunction {
    func call(args: Array<MunchkinValue>, caller: MunchkinInstance?) -> MunchkinValue { return MunchkinValue(); }
}
```

`impl MunchkinCommand for 自分のクラス` を書き、`registerCommand(name, cmd)` で登録します。関数は `MunchkinFunction` を実装し、`registerFunction(name, fn)` で登録します。

`onStart` から `onUpdate` へ値を引き継ぐ時は `ctx.setStateInt()`・`setStateFloat()`・`setStateStr()` を、時間を計る時は `ctx.startTimer(秒)` と `ctx.stepTimer(dt)` を使います。`ctx` のフィールドへ直接書き込むには、そのコマンドの `spec` に `writes` が必要です。

### 5.2 ホストからの状態の読み書き

| API | 説明 |
| :--- | :--- |
| `getPathValue(path, caller)` / `setPathValue(path, caller, val)` | ドットパスで読み書きします。パスの分解結果はパス文字列ごとにキャッシュされるので、毎フレーム呼んでもメモリは増えません。 |
| `getInstanceVar(inst, key)` / `setInstanceVar(inst, key, val)` | パスを分解せず、インスタンス名と変数名で直接読み書きします。 |
| `warnings` / `warningCount()` | コンパイル時・実行時の警告一覧。 |
| `syncInstance(name, from)` | 別のランタイムのインスタンス `from` から、同じ名前の変数を写します。変わった数を返します。 |
| `importCommands(from)` | 別のランタイムのスクリプトが `command …` で定義した命令を、このランタイムから呼べるようにします。中身は元のランタイムで動きます。 |
| `registerType(name, type)` | 引数の型を足します。`MunchkinType` を実装し、`accepts(value)` で受け取れる値なら 1 を返します。スクリプトを読む前に登録します。 |
| `emitWith(name, value)` / `emitAll(name, values)` / `recordEvent(name)` | イベントを値つきで起こす / 値をいくつでも渡す / ハンドラを動かさず、`@wait_event`・`@wait_signal`・`event_count()` にだけ伝える。 |
| `stepFibers(dt)` | 待っている流れだけを進めます。`on start` や UI を自分で動かすホスト用です。 |
| `setPaused(on)`、`setFocusOwner(owner)` | 1 なら全体を止める / 空でなければ、その `scenario`（または entity）の流れだけを進める。 |
| `pendingScript`、`setHostSwitchesScripts(on)` | `@next_script` で頼まれた名前 / 1 ならランタイムは切り替えず、ホストに任せる。 |

`load` し直すと、前のスクリプトが作った Entity は Scene から外れます。

### 5.3 Glinda 標準コマンド・関数セット (`registerStandardGlindaPlugin`)

| 種別 | 名称 | 動作 |
| :--- | :--- | :--- |
| **Command** | `@window(title, width, height, bg)` | ウィンドウタイトル・サイズ・背景色を設定 |
| **Command** | `@show_ui(ui_name)` / `@hide_ui(ui_name)` | 指定UIの表示・非表示を切り替え |
| **Command** | `@spawn(prefab_name, args...)` | `prefab` から新規 Entity を生成して Scene に追加 |
| **Command** | `@destroy(target)` | 指定 Entity（または `this`）を非アクティブ化・破棄 |
| **Command** | `@wait(frames)` | 指定フレーム数の間タイムラインをサスペンド |
| **Command** | `@wait_event(event_name)` | 指定イベントが `emit` されるまでタイムラインをサスペンド |
| **Command** | `@wait_signal(event_name)` | `@wait_event` と同じ。ほかの命令を待つ間に起きたイベントも届く（4.4） |
| **Command** | `@emit(event_name, values...)` | イベントを起こす。値はいくつでも渡せ、`on 名前(引数)` で受け取る |
| **Command** | `@focus()` / `@unfocus()` | この流れの `scenario` 以外を止める / 再開する |
| **Command** | `@next_script(name)` | フレームの終わりに `<scriptDir><name>.mck` へ切り替える |
| **Command** | `@wait_until(cond_expr)` | 条件式が真（非0）になるまで毎フレーム評価してサスペンド |
| **Command** | `@tween(target_prop, to: val, duration: frames)` | 対象プロパティを指定フレームかけて目標値へ線形補間 |
| **Command** | `@stop_timeline()` | 現在進行中の非同期タイムラインを中断 |
| **Command** | `@quit_app()` | アプリケーションループを終了 |
| **Function** | `key_down(key_name)` | キー入力状態を取得 (`"LEFT"`, `"RIGHT"`, `"A"`, `"D"`, `"SPACE"` 等) |
| **Function** | `event_count(event_name)` | スクリプトを読んでから、イベントが起きた回数 |
| **Function** | `arg(i, 省略時)`, `arg_text`, `arg_number`, `arg_count()` | 以前の書き方で定義した命令の引数（4.5） |
| **Function** | `collides(ent_a, ent_b)` | 2つの Entity の `Transform` 矩形間の衝突判定 (AABB) |
| **Function** | `count_tag(tag_name)` | 指定 `Tag` を持つアクティブな Entity 数を取得 |
| **Function** | `abs(x)`, `min(a, b)`, `max(a, b)`, `clamp(v, lo, hi)` | 数学ユーティリティ関数 |
| **Function** | `rgb(r, g, b)`, `rgba(r, g, b, a)` | パック済みカラー整数値を生成 |

コルーチンに関するものだけを使うなら `registerMunchkinCoroutinePack(rt)` を呼びます（`registerGlindaStandardPack` に含まれています）。

### 5.4 スクリプトの検査 (`check.dorothy`)

コンパイラは理解できない部分を読み飛ばします。`MunchkinScriptChecker` は動かす前に厳密に読み、最初の間違いを `ファイル:行: 説明` で表示します。

- `MunchkinCommandTable` に使える命令を登録します。標準のものは `declareStandard()`、ホストのものは `declare(名前, 最小, 最大, 待つか)`、スクリプトで定義した命令とオブジェクトは `collect(source, path)` と `settle()` です。
- `declareType(名前, 種類)` で、ホストが登録した型を足します。種類は 4 以上の数で、`onArgument` に届きます。
- 引数の数と型、オブジェクトの名前、`target.hp` の `hp` があるかも調べます。変数を渡した時の中身は、実行時に調べます。
- `MunchkinCheckerHooks` を実装して `check.setHooks()` に渡すと、使えるイベント名や引数の決まりを足せます。
- 説明の文章は `MunchkinMessages` を実装して差し替えられます。標準の英語の文章は `MunchkinStandardMessages()` です。

### 5.5 文字つきの画面 (`screen.dorothy`)

SDL2_ttf が必要です。`MunchkinTextBridgeComponent` は `MunchkinBridgeComponent` の代わりに使い、`label` と `button` の文字も描きます。
`MunchkinScreen` は、ファイルと同じ名前の `scenario`（変数）と `ui`（配置）を持つ `.mck` を一画面として扱います。標準の部品に加えて `fade` が使え、`label` には `font:` と `align:` を指定できます。
部品を足す時や、描く前に変数を入れる時は、`MunchkinScreenHooks` を実装して `screen.setHooks()` に渡します。`MunchkinScreens` が作る画面に付けるには、`MunchkinScreenMaker` を実装して `screens.setMaker()` に渡します。

---

## 6. バイナリフォーマット仕様 (`.mckb` - Munchkin Binary)

リリース時の読み込み高速化のため、`MunchkinRuntime.saveBinary(path)` はコンパイル済みのプログラムイメージ（シンボルプール、UIレイアウトツリー、Entity/Prefabブループリント、イベント/トリガーテーブル、VMバイトコード命令列）を `.mckb` ファイルへ出力し、`MunchkinRuntime.loadBinary(path)`（または自動判別 `load(path)`）で Lexer/Parser を介さず直接メモリへ展開します。

### 6.1 セクション構造

1. **Header**: Magic `"MCKB"` (`0x4D434B42`), Format Version (`2`。`1` も読めます), 各テーブルの要素数
2. **Symbol & String Pool**: 識別子・文字列リテラルテーブル
3. **UI Node Table**: フラット化されたUIノード定義とバインディング式エントリーPC
4. **Entity & Prefab Blueprint Table**: コンポーネント装着定義、初期変数定義
5. **Event & When Trigger Table**: イベントハンドラ・`command`・条件トリガーのエントリーPCと、引数の名前・型・省略時の値
6. **Bytecode Section**: 固定長オペコード＆オペランド配列 (`PUSH_INT`, `PUSH_STR`, `LOAD_PROP`, `STORE_PROP`, `ADD`..`MOD`, `EQ`..`GE`, `JMP`, `JMP_IF_FALSE`, `EMIT`, `EXEC_CMD`, `CALL_FN`, `HALT`)

---

## 7. Munchkin × Glinda Framework 全体構成図（アーキテクチャ）

```mermaid
flowchart TB
    subgraph Assets["1. スクリプトアセット層"]
        MCK["開発用テキストスクリプト<br/>(*.mck: ui / scenario / entity / prefab)"]
        MCKB["リリース用高速バイナリ<br/>(*.mckb: Header 'MCKB' + Pools + Bytecode)"]
    end

    subgraph Compiler["2. Munchkin コンパイラ＆シリアライザ層 (munchkin.dorothy)"]
        LEX["MunchkinLexer<br/>(トークナイザ)"]
        CMP["MunchkinCompiler<br/>(UIツリー / Blueprint / Bytecode 生成)"]
        BIO["MunchkinBinaryIO<br/>(saveToFile / loadFromFile)"]
        IMG["MunchkinProgramImage<br/>(StringPool, FloatPool, UIDefs, Blueprints, Bytecode)"]
    end

    subgraph Runtime["3. Munchkin ランタイムエンジン層 (MunchkinRuntime)"]
        VM["Coroutine Fiber VM<br/>(MunchkinFiber / stepFiber)"]
        UIL["Declarative UI Layout Engine<br/>(vstack / hstack 座標計算・リアクティブ式評価)"]
        EVB["Event Bus & Reactive Watcher<br/>(on start / on update / on event / when 条件監視)"]
        REG["Extensible Registry<br/>(registerCommand / registerFunction)"]
    end

    subgraph Plugin["4. Glinda 外部注入コマンド＆関数パック"]
        CMDS["MunchkinCommand 群<br/>(@wait, @wait_event, @wait_until, @tween,<br/>@show_ui, @hide_ui, @spawn, @destroy, カスタムコマンド)"]
        FNS["MunchkinFunction 群<br/>(key_down, collides, count_tag, clamp, abs, emit, カスタム関数)"]
    end

    subgraph Glinda["5. Glinda ECS Framework & SDL2 層 (glinda.dorothy)"]
        APP["GlindaApp<br/>(メインループ・ウィンドウ・イベント処理)"]
        SCN["Scene<br/>(Entity リンクリスト管理)"]
        BRG["MunchkinBridgeComponent<br/>(SDL入力同期・stepFrame駆動・UI矩形描画)"]
        ENT["Entity 群<br/>(paddle, ball, brick_1..N, player 等)"]
        CMP_T["TransformComponent<br/>(x, y)"]
        CMP_R["RectRenderComponent<br/>(width, height, r, g, b, a)"]
        SDL["SDL2 Native API<br/>(SDL_RenderFillRect / SDL_GetKeyboardState)"]
    end

    MCK -->|"開発時ロード (loadSource)"| LEX --> CMP --> IMG
    IMG -->|"事前ビルド (compileToFile)"| BIO --> MCKB
    MCKB -->|"リリース時高速ロード (loadBinary)"| BIO --> IMG

    IMG --> VM
    IMG --> UIL
    IMG --> EVB

    CMDS -->|"registerCommand()"| REG
    FNS -->|"registerFunction()"| REG
    REG <-->|"OP_EXEC_CMD / OP_CALL_FN"| VM

    APP -->|"update() / render()"| SCN
    SCN --> BRG
    BRG -->|"stepFrame(dt) / setKeyDown()"| EVB
    EVB --> VM
    VM <-->|"ドットパス直接参照・算術演算<br/>(ball.Transform.x += vx * dt)"| ENT
    ENT --> CMP_T
    ENT --> CMP_R
    UIL -->|"UI描画"| BRG
    BRG --> SDL
    CMP_R --> SDL
```

