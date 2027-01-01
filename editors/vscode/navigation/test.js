'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const { buildIndex, findImplementations } = require('./implementation');
const { parse } = require('./parser');

const SPEC = `import "types.dorothy";
class Account { var balance: int; constructor(initial: int) { this.balance = initial; } }
spec class Account as DomainLogic {
    var balance: int; weak var missing: Account?;
    uses only { withdraw }
    exposes only {
        withdraw
        impl Shape
    }
    constructor(initial: int) { requires initial >= 0; }
    func withdraw(amount: int) -> int { ensures result == 0; } // func covers()
    func missing();
    example "func withdraw() {" { expect 1 == 1; }
}
spec trait Shape { func area() -> int { ensures result > 0; } func large() -> int { } func name() { } }
spec impl Shape for Account { func area() -> int { writes none; } func large() -> int { } }
spec struct Data { var x: int; }
spec func report(account: Account);
`;
const IMPL = `import "a.spec.dorothy";
// func report() {}
impl Account { func covers() { let c: char = '"'; } func withdraw(amount: int) -> int { if (1) { return 0; } return 1; } }
impl Shape for Account { func area() -> int { return 1; } func withdraw() { } }
impl Shape for Data { func area() -> int { return 2; } func large() -> int { return 3; } }
func report(account: Account) { return 0; }
`;
const files = [
    { path: '/p/a.spec.dorothy', text: SPEC },
    { path: '/p/a.dorothy', text: IMPL },
    { path: '/p/types.dorothy', text: 'struct Data { var x: int; }\ntrait Shape { func area() -> int; func large() -> int { return 0; } func name(); }' },
    { path: '/other/b.dorothy', text: 'impl Account { func withdraw() { } func missing() { } }\nfunc report() { }' },
];
// at の、code に出てくる最初の位置から飛んだ先を「ファイル: 宣言の始まり」で返す
function jump(at, name, all = files) {
    const from = SPEC.indexOf(at);
    assert.ok(from >= 0);
    const found = findImplementations(buildIndex(all), '/p/a.spec.dorothy', from + at.indexOf(name));
    return found && found.targets.map(({ path: file, decl }) =>
        `${file}: ${all.find(f => f.path === file).text.slice(decl.start, decl.end).split(' {')[0]}`);
}

test('メソッドと関数から、同じプログラムの実装へ飛ぶ', () => {
    assert.deepEqual(jump('func withdraw(amount', 'withdraw'), ['/p/a.dorothy: func withdraw(amount: int) -> int']);
    assert.deepEqual(jump('spec func report', 'report'), ['/p/a.dorothy: func report(account: Account)']);
    assert.deepEqual(jump('withdraw\n        impl', 'withdraw'), ['/p/a.dorothy: func withdraw(amount: int) -> int']);
});
test('コンストラクタ、型、impl から飛ぶ', () => {
    assert.deepEqual(jump('constructor(initial: int) { requires', 'constructor'), ['/p/a.spec.dorothy: constructor(initial: int)']);
    assert.deepEqual(jump('spec class Account', 'Account'), ['/p/a.dorothy: impl Account']);
    assert.deepEqual(jump('spec struct Data', 'Data'), ['/p/types.dorothy: struct Data']);
    assert.deepEqual(jump('impl Shape\n', 'Shape'), ['/p/a.dorothy: impl Shape for Account']);
    assert.deepEqual(jump('spec impl Shape', 'Shape'), ['/p/a.dorothy: impl Shape for Account']);
});
test('プロパティから、class や struct の宣言へ飛ぶ', () => {
    assert.deepEqual(jump('var balance: int; weak', 'balance'), ['/p/a.spec.dorothy: var balance']);
    assert.deepEqual(jump('var x: int', 'x'), ['/p/types.dorothy: var x']);
    assert.deepEqual(jump('var missing', 'missing'), []);
});
test('trait のメソッドは、すべての実装とデフォルト実装を出す', () => {
    assert.deepEqual(jump('func area() -> int { ensures', 'area'), ['/p/a.dorothy: func area() -> int', '/p/a.dorothy: func area() -> int']);
    assert.deepEqual(jump('func large() -> int { } func name', 'large').sort(),
        ['/p/a.dorothy: func large() -> int', '/p/types.dorothy: func large() -> int']);
    assert.deepEqual(jump('func name', 'name'), ['/p/types.dorothy: func name();']);
});
test('spec impl のメソッドは、その impl か、trait のデフォルト実装へ飛ぶ', () => {
    assert.deepEqual(jump('func area() -> int { writes', 'area'), ['/p/a.dorothy: func area() -> int']);
    assert.deepEqual(jump('func large() -> int { } }\nspec struct Data', 'large'), ['/p/types.dorothy: func large() -> int']);
});
test('未実装なら、関係のないプログラムへは飛ばない', () => {
    assert.deepEqual(jump('func missing', 'missing'), []);
});
test('どこからも import していない spec は、フォルダー全体から探す', () => {
    const all = files.filter(f => f.path !== '/p/a.dorothy');
    assert.deepEqual(jump('spec func report', 'report', all), ['/other/b.dorothy: func report()']);
});
test('コメント、文字列、uses only の名前からは飛ばない', () => {
    assert.equal(jump('// func covers', 'covers'), null);
    assert.equal(jump('"func withdraw', 'withdraw'), null);
    assert.equal(jump('{ withdraw }', 'withdraw'), null);
});
test('stereotype の中の宣言は、実装とも spec ともみなさない', () => {
    for (const kind of ['', ' for class', ' for struct']) {
        const { decls, refs } = parse(`stereotype Role${kind} { var id: int; func size() -> int; used only by { Service } var none; }\nspec class A as Role { }`);
        assert.deepEqual(decls, []);
        assert.deepEqual(refs.map(ref => ref.name), ['A']);
    }
});
test('どこまで書きかけでも止まらない', () => {
    for (const [i, file] of files.entries()) {
        for (let end = 0; end <= file.text.length; end++) {
            const partial = files.map((f, j) => i === j ? { ...f, text: f.text.slice(0, end) } : f);
            for (const { start } of buildIndex(partial).get('/p/a.spec.dorothy').refs) {
                findImplementations(buildIndex(partial), '/p/a.spec.dorothy', start);
            }
        }
    }
});
test('このリポジトリのすべての spec から、実装が見つかる', () => {
    const root = path.join(__dirname, '../../..');
    const all = ['example', 'frameworks'].flatMap(dir => fs.readdirSync(path.join(root, dir), { recursive: true })
        .filter(name => name.endsWith('.dorothy')).map(name => path.join(root, dir, name)))
        .filter(file => fs.statSync(file).isFile()) // frameworks/.dorothy は設定のフォルダー
        .map(file => ({ path: '/' + path.relative(root, file).split(path.sep).join('/'), text: fs.readFileSync(file, 'utf8') }));
    const index = buildIndex(all);
    let count = 0;
    for (const file of index.values()) for (const ref of file.refs) {
        const { targets } = findImplementations(index, file.path, ref.start);
        const at = `${file.path}: ${ref.kind} ${ref.type || ref.trait || ''}.${ref.name}`;
        assert.ok(targets.length, at);
        if (!['trait', 'traitMethod'].includes(ref.kind)) assert.equal(targets.length, 1, at);
        count++;
    }
    assert.ok(count > 100);
});
