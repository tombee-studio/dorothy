'use strict';
// 標準の命令と関数に、過不足なくスニペットがあるかを調べる
const test = require('node:test');
const assert = require('node:assert');
const fs = require('node:fs');
const path = require('node:path');

const snippets = Object.values(require('./munchkin.json'));
const prefixes = snippets.map(s => s.prefix);
const checker = fs.readFileSync(path.join(__dirname, '../../../frameworks/munchkin/check.dorothy'), 'utf8');
const standard = checker.slice(checker.indexOf('func declareCoroutines()'), checker.indexOf('// --- Defined by scripts ---'));
const names = pattern => [...standard.matchAll(pattern)].map(m => m[1]);

test('標準の @命令 がすべて補完に出る', () => {
    const commands = names(/this\.declare\("(\w+)"/g).map(name => '@' + name);
    assert.ok(commands.length > 0);
    assert.deepStrictEqual(prefixes.filter(p => p.startsWith('@')).sort(), commands.sort());
});

test('標準の関数がすべて補完に出る', () => {
    const functions = names(/this\.declareFunction\("(\w+)"/g);
    assert.ok(functions.length > 0);
    assert.deepStrictEqual(functions.filter(name => !prefixes.includes(name)), []);
});

test('prefix が重複しない', () => {
    assert.strictEqual(new Set(prefixes).size, prefixes.length);
});

const { buildIndex } = require('../sequence/sequence');
const { commandsOf, typedCommand } = require('./commands');
const commands = (...texts) => {
    const files = texts.map((text, i) => ({ path: `/a/${i}.mck`, text }));
    return commandsOf(buildIndex(files), files);
};

test('on command_… を、ほかのファイルの分も補完に出す', () => {
    const [say, shake, reset] = commands(`scenario captions {
    var seconds: float = 4.0;
    on start { }

    // 字幕を出す
    // @say "文", 秒;
    on command_say {
        hud.caption = arg_text(0);
        @wait arg_number(1, seconds);
    }
}`, 'scenario camera { on command_shake { if (arg_count() > 1) { @tween cam.x, arg_number(1), arg_number(0); } } on command_reset { } }');
    assert.deepStrictEqual(say, {
        name: 'say', snippet: '@say "${1:text}";', detail: '@say 文字列, [数]',
        comment: '字幕を出す\n@say "文", 秒;', path: '/a/0.mck',
    });
    assert.strictEqual(shake.snippet, '@shake ${1:0}, ${2:0};');
    assert.strictEqual(reset.snippet, '@reset;');
});

test('command …(…) の引数を、名前と型つきで補完に出す', () => {
    const found = commands(`scenario a {
    // 字幕を出す
    command say(text: string, voice: sound, n: number, seconds: float = 4.0) { }
    command reset { }
}`);
    assert.deepStrictEqual(found.map(c => [c.snippet, c.detail, c.comment]), [
        ['@say "${1:text}", ${2:voice}, ${3:0};', '@say text: string, voice: sound, n: number, [seconds: float]', '字幕を出す'],
        ['@reset;', '@reset', ''],
    ]);
});

test('同じ名前の定義が二つあれば先のものを出し、読まない番号は値にする', () => {
    const found = commands('scenario a { on command_go { a.x = arg(2); } }', 'scenario b { on command_go { } }');
    assert.deepStrictEqual(found.map(c => c.snippet), ['@go ${1:value}, ${2:value}, ${3:value};']);
});

test('命令を書ける場所でだけ候補を出す', () => {
    for (const [before, typed] of [['    @', '@'], ['  @sa', '@sa'], ['sa', 'sa'], ['on start { @wait 1; @s', '@s'], ['', '']]) {
        assert.strictEqual(typedCommand(before), typed);
    }
    for (const before of ['// @s', 'game.sa', 'x = sa', '@say "a@b', 'on sa']) assert.strictEqual(typedCommand(before), null);
});

test('Dorothy のスニペットは prefix が重複せず、廃止した書き方を使わない', () => {
    const dorothy = Object.values(require('./dorothy.json'));
    assert.strictEqual(new Set(dorothy.map(s => s.prefix)).size, dorothy.length);
    for (const s of dorothy) assert.doesNotMatch(s.body.join('\n'), /\b(abstract|override|super)\b|\bclass [^{\n]*:/, s.prefix);
});

test('Dorothy の予約語がすべて色分けの定義にある', () => {
    const lexer = fs.readFileSync(path.join(__dirname, '../../../src/lexer.cpp'), 'utf8');
    const grammar = fs.readFileSync(path.join(__dirname, '../syntaxes/dorothy.tmLanguage.json'), 'utf8').replace(/\\\\[bs]/g, ' ');
    const words = [...lexer.matchAll(/tokenize_keyword\(p, ppos, "(\w+)", Token::KW_/g)].map(m => m[1]);
    assert.ok(words.length > 0);
    assert.deepStrictEqual(words.filter(word => !new RegExp(`\\b${word}\\b`).test(grammar)), []);
});
