# プロジェクト設定

- 対象: Dorothy のプロジェクトごとの設定ファイル `.dorothy/settings.json`

## 1. ファイル

設定は、プロジェクトのルートの `.dorothy/settings.json` に JSON で書く。ファイルがなくてもよく、その場合はすべての設定が既定値になる。

- 文字コードは UTF-8 とする。コメントと末尾の `,` は書けない。
- トップレベルは設定の種類ごとのキーを持つオブジェクトである。コンパイラが知らないトップレベルのキーは無視する。

## 2. 探索

設定は、**ソースファイルごとに**、そのファイルの場所だけから決める。

1. ソースファイルのあるディレクトリから親へ順に `.dorothy/settings.json` を探す。
2. 最初に見つかった1つだけを使う。複数あっても、上の階層のものとは合成しない。
3. `.git` のあるディレクトリ（リポジトリのルート）まで調べたら、そこで終える。`.git` がなければ、ファイルシステムのルートまで探す。

シンボリックリンクは、リンク先の場所から探す。

実行ディレクトリにも、コマンドに渡したファイルにも依存しないので、同じファイルにはいつも同じ設定が適用される。

**import したライブラリ**: 上の規則により、プロジェクトの外にあるライブラリに、利用側の設定は適用しない。ライブラリ自身の設定があれば、それを適用する。プロジェクトの中に取り込んだライブラリを対象から外すには、そのディレクトリに、中身が `{}` の `.dorothy/settings.json` を置く。

## 3. 設定項目

| キー | 型 | 既定値 | 意味 |
|---|---|---|---|
| `architecture.requireStereotype.class` | 真偽値 | `false` | `spec class` に `as` を必須とする |
| `architecture.requireStereotype.struct` | 真偽値 | `false` | `spec struct` に `as` を必須とする |
| `verify.rules.<コード>` | 文字列 | `"warning"` | 配列の添字、ゼロ除算、停止性、桁あふれの診断の重大度。`"off"`、`"warning"`、`"error"` のどれか |
| `verify.strict` | 真偽値 | `false` | 証明できない契約をエラーにする（Strict Contracts モード）。[spec 仕様書](spec-block.md) の 4.14 |
| `lint.rules.<規則>` | 文字列またはオブジェクト | 規則ごと | `dorothy lint` の規則の重大度と上限。[LINT 仕様書](lint.md) の4章 |

- `architecture` と `requireStereotype` には、上のキーだけを書ける。綴りの誤りで規則が無効になるのを防ぐためである。
- `verify.rules` に書けるコードは、`array.bounds`、`array.unproved`、`division.zero`、`division.unproved`、`termination.never`、`termination.unproved`、`overflow.range`、`overflow.unproved` である。意味は [spec 仕様書](spec-block.md) の 4.11 から 4.13 に書く。次の例では、確定した違反だけをエラーにする。

```json
{
  "verify": {
    "rules": {
      "array.bounds": "error",
      "division.zero": "error"
    }
  }
}
```

- `verify` の設定は、診断の対象になる式のあるファイルの場所から決める。停止性では、原因のループか再帰のあるファイル、桁あふれでは、計算のあるファイルである。`verify.strict` も、診断の位置のファイルから決める。
- `architecture` の設定は、`spec` を書いたファイルの場所から決める。規則の内容は [spec 仕様書](spec-block.md) の 5.5 に書く。

## 4. エラー

設定ファイルに誤りがあれば、通常のビルドと `dorothy check` のどちらもエラーにする。読み込んだすべてのソースファイルについて調べるので、設定を使う型がなくても報告する。ただし、`lint` の中身は `dorothy lint` だけが調べる。`dorothy graph` は設定を読まない。位置は `ファイル:行:列` で示す。

| コード | 条件 |
|---|---|
| `settings.read` | ファイルを読めない |
| `settings.syntax` | JSON の構文に誤りがある。または、1つのオブジェクトに同じキーが2つある |
| `settings.value` | 値の型が違う。または、決められたキーしか書けない場所に知らないキーがある |

```text
.dorothy/settings.json:4:16: error[settings.value]: 'architecture.requireStereotype.class' must be true or false, not a string
```
