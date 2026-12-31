'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const { parse } = require('./parser');
const { buildIndex, buildSequence, handlerAt } = require('./sequence');
const { renderSvg } = require('./svg');

const files = [
    { path: '/a/settings.mck', text: 'scenario settings { var rules: string = "examine, echo"; }' },
    { path: '/a/rules/player.mck', text: 'scenario player { var target: string = ""; var knocks: int = 0; }' },
    { path: '/a/rules/examine.mck', text: `scenario examine_rule {
    on press_e {
        if (player.target != "") { // 調べる
            @record player.target;
            @emit "examine_" + player.target;
        }
    }
}` },
    { path: '/a/rules/echo.mck', text: `scenario echo_rule {
    var delay: float = 0.7;
    on examine_post { var next: int = 1; @wait delay; player.knocks += 1; @play_from next, echo; }
}` },
    { path: '/a/rules/unused.mck', text: 'scenario unused { on examine_post { @play knock; } }' },
    { path: '/a/rules/commands.mck', text: 'scenario captions { on command_say { @caption arg_text(0); @wait 4; } on command_again { @again; } }' },
    { path: '/a/story/one.mck', text: `scenario main { on start { @say "a; } b"; @wait_examine door; } }
scenario tapping { on start { while (true) { @wait_hear echo; @say "x"; } } }` },
];
const index = buildIndex(files);
const sequence = (event, name, depth = 1) =>
    buildSequence(index, index.handlers.find(h => h.event === event && (!name || h.owner.name === name)), depth);
const arrows = s => {
    const label = id => s.actors.find(a => a.id === id).label;
    return s.rows.filter(r => r.type === 'message').map(r => `${label(r.from)}>${label(r.to)}: ${r.label}`);
};

test('@emit と @record の行き先を、ほかのファイルから見つける', () => {
    const s = sequence('press_e');
    assert.deepEqual(arrows(s), [
        'プレイヤー>examine_rule: on press_e（E キー）',
        'examine_rule>Dorothy: @record player.target',
        'examine_rule>main: @wait_examine が進む',
        'examine_rule>echo_rule: on examine_post',
    ]);
    assert.deepEqual(s.rows.filter(r => r.type !== 'message').map(r => r.type), ['open', 'close']);
});
test('settings.mck の rules にない仕組みは出さない', () => {
    assert.ok(!index.scenarios.some(s => s.name === 'unused'));
    assert.ok(buildIndex(files, '/a/rules/unused.mck').scenarios.some(s => s.name === 'unused'));
});
test('待ち時間、値の変更、起こす相手を順に並べる', () => {
    assert.deepEqual(arrows(sequence('examine_post')), [
        'examine_rule>echo_rule: @emit examine_post',
        'echo_rule>echo_rule: delay 秒待つ',
        'echo_rule>player: knocks += 1',
        'echo_rule>Dorothy: @play_from next, echo',
        'echo_rule>tapping: @wait_hear echo が進む',
    ]);
});
test('on command_… の中身を、指定した段数だけ展開する', () => {
    assert.deepEqual(arrows(sequence('start', 'main', 0)).slice(1), ['main>captions: @say "a; } b"', 'プレイヤー>main: 待つ: door を調べる']);
    assert.deepEqual(arrows(sequence('start', 'main', 1)).slice(1, 5),
        ['main>captions: @say "a; } b"', 'captions>Dorothy: @caption arg_text(0)', 'captions>captions: 4 秒待つ', 'captions>main: ']);
});
test('command …(…) を読み、引数の型から値の持ち主を見つける', () => {
    const ix = buildIndex([{ path: '/c.mck', text: `prefab slime { var hp: int = 3; }
scenario main { command heal(target: slime, amount: number = max(1, 2), by: string = "a,b") { target.hp += amount; amount = 0; @emit by; }
 command reset { } var command: int = 1; on start() { @heal slime_1; } on healed(a, b: int) { } }` }]);
    const heal = ix.handlers[0];
    assert.deepEqual(heal.params, [{ name: 'target', type: 'slime', optional: false }, { name: 'amount', type: 'number', optional: true }, { name: 'by', type: 'string', optional: true }]);
    assert.deepEqual(ix.handlers.map(h => h.event), ['command_heal', 'command_reset', 'start', 'healed']);
    const s = buildSequence(ix, heal, 1);
    assert.equal(s.title, 'main ・ command heal');
    assert.deepEqual(arrows(s).slice(0, 2), ['main>main: @heal', 'main>slime: hp += amount']);
});
test('自分を呼ぶ命令でも止まる', () => assert.equal(arrows(sequence('command_again', null, 5)).length, 2));
test('カーソルの行から on … を選ぶ', () => {
    assert.equal(handlerAt(index, '/a/rules/examine.mck', 1, true).event, 'press_e');
    assert.equal(handlerAt(index, '/a/rules/examine.mck', 3, true), undefined);
    assert.equal(handlerAt(index, '/a/rules/examine.mck', 3, false).event, 'press_e');
});
test('else if、for、when を読む', () => {
    const [s] = parse('scenario s { when (a > 1) { if (a) { @x; } else if (b) { @y; } else { @z; } for (var i: int = 0; i < 3; i += 1) { f(i, g(1, 2)); } } }');
    const [branch, loop] = s.handlers[0].body;
    assert.equal(s.handlers[0].when, 'a > 1');
    assert.deepEqual(branch.branches.map(b => b.cond), ['a', 'b', null]);
    assert.equal(loop.cond, 'i < 3');
    assert.deepEqual(loop.body[1].args.map(a => a.text), ['i', 'g(1, 2)']);
});
const standard = { path: '/s/tutorial.mck', text: `ui hud { panel p { x: 1  button next { text: "次へ"  on click { emit("next"); } } } }
scenario tutorial { on start { @wait_event "next"; emit("pulse"); } on "pulse" { this.Transform.x = 1; } on update(dt) { } }` };
test('emit("…")、@wait_event、部品の on click を結ぶ', () => {
    const ix = buildIndex([standard]);
    const of = event => arrows(buildSequence(ix, ix.handlers.find(h => h.event === event), 1));
    assert.deepEqual(of('click'), ['プレイヤー>hud: on click（クリック）', 'hud>tutorial: @wait_event が進む']);
    assert.deepEqual(of('start'), ['Dorothy>tutorial: on start（開始）', 'hud>tutorial: 待つ: next が起きる', 'tutorial>tutorial: on pulse']);
    assert.deepEqual(of('pulse'), ['tutorial>tutorial: @emit pulse', 'tutorial>tutorial: Transform.x = 1']);
    assert.deepEqual(of('update'), ['Dorothy>tutorial: on update（毎フレーム）']);
});
test('@wait_signal も @wait_event と同じように結ぶ', () => {
    const ix = buildIndex([{ path: '/s/a.mck', text: 'scenario bell { on ring { @emit done; } } scenario guard { on start { @wait_signal done; } }' }]);
    const of = event => arrows(buildSequence(ix, ix.handlers.find(h => h.event === event), 1));
    assert.ok(of('ring').includes('bell>guard: @wait_signal が進む'));
    assert.ok(of('start').includes('bell>guard: 待つ: done が起きる'));
});
test('どこまで書きかけでも、止まらずに図にできる', () => {
    for (const file of [...files, standard]) {
        for (let end = 0; end <= file.text.length; end++) {
            const partial = buildIndex([...files.filter(f => f !== file), { path: file.path, text: file.text.slice(0, end) }], file.path);
            for (const h of partial.handlers) assert.match(renderSvg(buildSequence(partial, h, 2), 'light'), /^<svg[^]*<\/svg>$/);
        }
    }
});
test('SVG の中で文字をエスケープする', () => {
    const ix = buildIndex([{ path: '/b.mck', text: 'scenario s { on start { @say "<b>&"; } }' }]);
    assert.match(renderSvg(buildSequence(ix, ix.handlers[0], 1), 'dark'), /&quot;&lt;b&gt;&amp;&quot;/);
});
