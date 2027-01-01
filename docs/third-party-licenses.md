# リリースに含まれる第三者のライブラリ

- 対象: リリースで配布する `dorothy-windows.exe`、`dorothy-linux`、`dorothy-macos` に含まれる、第三者のコードとライセンス
- 配布する表示: [THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md)。`.github/workflows/release.yml` が、実行ファイルと一緒にリリースへ加える
- 調べた日: 2027-01-02（v0.0.9 と、v0.0.10 に向けた `develop-llvm` の 5980701）

ライセンス文の記載に基づく整理であり、法律の助言ではない。

## 1. 結果

| 実行ファイル | 含まれるもの | ライセンス | 表示 |
|---|---|---|---|
| Windows | MinGW-w64 13.0.0 の実行用ライブラリ（`crt2.o`、`libmingw32.a`、`libmingwex.a`、`libmsvcrt.a`、`libkernel32.a`） | ZPL 2.1、gdtoa の許諾文（Lucent、David M. Gay）、パブリックドメインなど | **必要** |
| Windows | GCC 13.2.0 の libstdc++、libgcc、libgcc_eh、`crtbegin.o`、`crtend.o` | GPL 3 以降 + GCC Runtime Library Exception 3.1 | 例外により不要 |
| Windows、Linux | libstdc++ のうち、STL に由来する部分（`stl_vector.h`、`stl_tree.h`、`tree.cc` など） | 上に加えて、Hewlett-Packard と Silicon Graphics の許諾文 | **加える** |
| Windows、Linux | libstdc++ のうち、Boost に由来する部分（`shared_ptr.h` など） | Boost Software License 1.0 | 不要 |
| Windows | libiberty の `cp-demangle.c`（libstdc++ に入っている） | GPL 2 以降 + リンクを制限しない許可 | 不要 |
| Linux | GCC 15.2.0 の `crtbeginS.o`、`crtendS.o` | GPL 3 以降 + GCC Runtime Library Exception 3.1 | 例外により不要 |
| Linux | glibc 2.43 の `Scrt1.o`、`crti.o`、`crtn.o` | LGPL 2.1 以降 + リンクを制限しない許可 | 不要（4 章に補足） |
| macOS | libc++ のヘッダーから作られたコード | Apache License 2.0 + LLVM Exceptions | 例外により不要 |

次のものは含まれない。

- **winpthreads**: Windows 版は、スレッドに Win32 を使う方のコンパイラ（`13-win32`）でビルドされるので、リンクされない。
- **ryu、fast_float**: libstdc++ のソースにあるが、使う部品（`floating_to_chars.o`、`floating_from_chars.o`）がリンクされない。
- **動的に使うライブラリ**: Windows は `KERNEL32.dll` と `msvcrt.dll`、Linux は `libstdc++.so.6`、`libm.so.6`、`libgcc_s.so.1`、`libc.so.6`、macOS は `libc++.1.dylib` と `libSystem.B.dylib`。利用者の OS にあるものを使い、配布しない。
- **Z3、SDL2、OpenGL**: 配布しない。Z3 を同梱する場合は、MIT License の表示が要る。

## 2. 表示が必要な理由

- **MinGW-w64**: ZPL 2.1 の第 2 項は、バイナリの配布で、著作権の表示、条件、免責を「配布物と一緒に提供する文書など」に載せることを求める。gdtoa の許諾文も、付属の文書に載せることを求める。リンクされた部品のうち `mingw_sformat.o` は ZPL、`gdtoa.o` など 14 個と `mingw_pformat.o` は gdtoa の許諾文である。MinGW-w64 は、この目的で [COPYING.MinGW-w64-runtime.txt](https://github.com/mingw-w64/mingw-w64/blob/v13.0.0/COPYING.MinGW-w64-runtime/COPYING.MinGW-w64-runtime.txt) を用意し、全体をそのまま残すのが簡単で安全だと[説明している](https://github.com/mingw-w64/mingw-w64/blob/v13.0.0/COPYING.MinGW-w64/COPYING.MinGW-w64.txt)ので、全文を載せた。
- **STL に由来する部分**: Hewlett-Packard と Silicon Graphics の許諾文は、すべての複製と付属の文書に表示を載せることを求める。コンパイルした後のコードも「複製」に当たるかは、許諾文に書かれていない。費用がかからないので、載せる方を選んだ。

## 3. 表示が不要な理由

- **GCC Runtime Library Exception**: 第 1 条は、実行用ライブラリと自分のプログラムを合わせた成果物を、GPL 3 の条件によらず、自分が選ぶ条件で配布することを認める。条件は、すべてのコードが「適格なコンパイル」で作られていることである。Dorothy は GCC と binutils だけでビルドし、GCC の中間表現をほかのソフトウェアで処理しないので、条件を満たす。リンクされた libstdc++ と libgcc の部品は、元のソースにこの例外の記載があることを、GCC 13.2.0 のソースで確かめた。`cp-demangle.c` だけは別の文で、同じ趣旨の許可がある。
- **Boost**: 表示の義務から、ソースから生成した機械語のコードだけの複製を除いている。
- **LLVM Exceptions**: コンパイルの結果として埋め込まれた部分は、Apache License 2.0 の第 4 条 (a)、(b)、(d) に従わずに配布できる。
- **glibc**: `start.S`、`crti.S`、`crtn.S`、`abi-note.c` には、リンクしたプログラムを、このファイルの使用による制限なしに配布できるという許可がある。

## 4. 確かめ方と限界

| 実行ファイル | 確かめ方 |
|---|---|
| Windows | リリースと同じ `ubuntu:26.04` と同じ版のパッケージで v0.0.9 をビルドし、`-Wl,-Map` と `-Wl,--trace` の出力を読んだ。公開物との差は 5 バイトで、PE ヘッダーの日時とチェックサムだけだった |
| Linux | 同じ方法。リンカーの出力には、静的ライブラリ（`.a`）から取り込んだ部品がない。公開物とは機械語の大きさが約 400 バイト違うが、シンボルは、コンパイラが付ける番号を除いて一致した |
| macOS | 手元で再現できないので、公開された v0.0.9 の実行ファイルを `llvm-otool -L` と `llvm-nm` で調べた。リンカーの出力は見ていない |

ライセンス文は、Ubuntu のパッケージの `copyright`、`mingw-w64` 13.0.0-2ubuntu1 と glibc 2.43 のソースパッケージ、`ftp.gnu.org` の GCC 13.2.0、[LLVM](https://github.com/llvm/llvm-project/blob/main/libcxx/LICENSE.TXT) と [Boost](https://www.boost.org/LICENSE_1_0.txt) の公式の配布元で確かめた。

- `Scrt1.o` には、glibc の `init.c` にある 4 バイトの定数 `_IO_stdin_used` も入っている。このファイルには、リンクを制限しない許可の記載がない。Linux で普通にリンクしたプログラムに入る目印の値なので、対応はしない。
- macOS で、コンパイラの補助のライブラリ（compiler-rt）が静的に入っているかは、シンボルの名前だけでは言い切れない。入っていても、ライセンスは libc++ と同じである。Apple の版の libc++ が LLVM と同じライセンスであることは、Apple の配布物では確かめていない。

## 5. 調べ直すとき

`release.yml` は `ubuntu-latest` を使うので、コンパイラの版は変わることがある。次の場合は調べ直し、必要なら `THIRD_PARTY_NOTICES.md` を直す。

- MinGW-w64 か GCC の大きな版が変わったとき
- `release.yml` のコンパイラや、リンクの指定を変えたとき
- `src/` で `std::thread`、`std::to_chars` などの新しい機能を使い始めたときや、第三者のコードを加えたとき

Windows 版に入る静的ライブラリは、次のコマンドで分かる。`libwinpthread.a` が現れたら、winpthreads の表示（MIT と BSD 3-Clause）を加える。

```sh
x86_64-w64-mingw32-g++ -w --std=c++17 cli/main.cpp src/*.cpp -static -Wl,-Map=dorothy.map -o dorothy-windows.exe
sed -n '/^Archive member included/,/^Discarded input/p' dorothy.map | grep -oE '[^/ ]+\.a\([^)]*\)' | sort -u
```

## 6. 公開済みのリリース

v0.0.2 から v0.0.9 の `dorothy-windows.exe` には、すべて MinGW-w64 の実行用ライブラリ（gdtoa を含む）が入っている。libstdc++ のライブラリ本体が入っているのは、`-static` を付けた v0.0.6 からである（それより前は DLL を使い、ヘッダーから作られたコードだけが入っている）。どの版にも winpthreads は入っていない。

案: 公開済みの 8 つのリリースに、`THIRD_PARTY_NOTICES.md` を追加の添付ファイルとして加える。

- 実行ファイルとタグは変えないので、利用者への影響がない。
- MinGW-w64 の表示の文は 8.0.0 から 13.0.0 まで同じで、同じファイルをすべてのリリースに使える。
- リリースの削除や作り直しは、リンクとチェックサムを変えるので勧めない。

実施するかどうかは、リリースの管理者が決める。この調査では、公開済みのリリースを変更していない。
