'use strict';
// .mck の on command_<名前> から、@<名前> の補完に出すものを作る。

const PLACEHOLDER = { arg_text: '"${N:text}"', arg_number: '${N:0}', arg: '${N:value}' };
const LABEL = { arg_text: '文字列', arg_number: '数', arg: '値' };

// 定義のすぐ上に続く // の行を説明として使う
function commentAbove(text, line) {
    const lines = text.split('\n');
    const out = [];
    for (let i = line - 1; i >= 0; i--) {
        const m = lines[i].match(/^\s*\/\/ ?(.*?)\s*$/);
        if (!m) break;
        out.unshift(m[1]);
    }
    return out.join('\n');
}

// files は buildIndex に渡したものと同じ。返り値: [{ name, snippet, detail, comment, path }]
function commandsOf(index, files) {
    const found = new Map();
    for (const h of index.handlers) {
        if (h.event === null || !/^command_\w+$/.test(h.event)) continue;
        const name = h.event.slice('command_'.length);
        if (found.has(name)) continue;   // 二つあれば、先のものが使われる
        const args = Array.from(h.args, a => a || { kind: 'arg', optional: false });
        // 最後の必須の引数までを入れる。省略できるものは detail で見せる
        const required = args.reduce((n, a, i) => a.optional ? n : i + 1, 0);
        const fields = args.slice(0, required).map((a, i) => PLACEHOLDER[a.kind].replace('N', i + 1));
        const shown = args.map((a, i) => i < required ? LABEL[a.kind] : '[' + LABEL[a.kind] + ']');
        found.set(name, {
            name,
            snippet: ('@' + name + ' ' + fields.join(', ')).trim() + ';',
            detail: ('@' + name + ' ' + shown.join(', ')).trim(),
            comment: commentAbove(files.find(f => f.path === h.owner.path).text, h.line),
            path: h.owner.path,
        });
    }
    return [...found.values()];
}

// 文の始まりで命令を書きかけていれば、その文字を返す。命令を書けない場所なら null
function typedCommand(before) {
    const m = before.includes('//') ? null : before.match(/(?:^|[{};])\s*(@?\w*)$/);
    return m && m[1];
}

module.exports = { commandsOf, typedCommand };
