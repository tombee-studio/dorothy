'use strict';
// 読んだ .mck から、できごと一つ分のシーケンス（登場するものと、矢印の並び）を組み立てる。
const { parse, unquote } = require('./parser');

const HOST = { id: 'host', label: 'Dorothy', sub: '描画・音・入力' };
const PLAYER = { id: 'player-input', label: 'プレイヤー', sub: '操作' };

const dirOf = path => path.slice(0, path.lastIndexOf('/'));
const shortPath = path => path.split('/').slice(-2).join('/');
const stem = path => path.split('/').pop().replace(/\.mck$/, '');

// files: [{ path, text }]。path の区切りは /
function buildIndex(files, current) {
    let parsed = files.map(f => ({ path: f.path, scenarios: parse(f.text) }));
    // settings.mck の rules に並んでいない仕組みは、ゲームでも読まれない。開いているファイルだけは残す
    for (const file of parsed.filter(f => stem(f.path) === 'settings')) {
        const settings = file.scenarios.find(s => s.name === 'settings');
        if (!settings || !settings.vars.rules) continue;
        const used = ['player', 'commands', ...unquote(settings.vars.rules).split(',').map(s => s.trim())];
        const rules = dirOf(file.path) + '/rules';
        parsed = parsed.filter(f => dirOf(f.path) !== rules || f.path === current || used.includes(stem(f.path)));
    }
    const scenarios = parsed.flatMap(f => f.scenarios.map(s => Object.assign(s, { path: f.path, id: f.path + '#' + (s.kind === 'ui' ? 'ui ' : '') + s.name })));
    const handlers = scenarios.flatMap(owner => owner.handlers.map(h => ({ ...h, owner })));
    return { scenarios, handlers };
}

function* walk(body) {
    for (const item of body) {
        yield item;
        if (item.type === 'if') for (const b of item.branches) yield* walk(b.body);
        if (item.type === 'loop') yield* walk(item.body);
    }
}

// 引数が決まった名前なら { exact }、"examine_" + … なら { prefix }、動かすまでわからなければ { prefix: '' }
function nameOf(arg, handler) {
    if (!arg) return { prefix: '' };
    const [first, ...rest] = arg.tokens;
    if (first.kind === 'string') return rest.length ? { prefix: unquote(first.text) } : { exact: unquote(first.text) };
    const isVar = first.text in handler.owner.vars || handler.params.some(p => p.name === first.text) || [...walk(handler.body)].some(i => i.type === 'var' && i.name === first.text);
    if (first.kind === 'ident' && !rest.length && !isVar) return { exact: first.text };
    return { prefix: '' };
}
const matches = (name, text) => name.exact !== undefined ? name.exact === text : text.startsWith(name.prefix);

const uniqueOwners = handlers => [...new Map(handlers.map(h => [h.owner.id, h.owner])).values()];

// test が真になる命令を、直接書いている on …
const handlersUsing = (index, test) =>
    index.handlers.filter(h => [...walk(h.body)].some(i => i.type === 'command' && test(i, h)));

const titleOf = h => h.event === null ? 'when (' + h.when + ')' : h.isCommand ? 'command ' + h.event.slice('command_'.length) : 'on ' + h.event;

const findCommand = (index, name) => index.handlers.find(h => h.event === 'command_' + name);

const actorOf = owner => ({ id: owner.id, label: owner.name, sub: shortPath(owner.path) });
function groupOf(id, label, owners) {
    if (owners.length === 1) return actorOf(owners[0]);
    return { id, label, sub: owners.length + ' 本の流れ' };
}

function originOf(index, handler) {
    const event = handler.event;
    if (event === null) return [HOST, 'when (' + handler.when + ')'];
    if (event.startsWith('command_')) {
        const name = event.slice('command_'.length);
        const callers = uniqueOwners(handlersUsing(index, i => i.name === name));
        return [callers.length ? groupOf('callers', '呼び出し元', callers) : { id: 'callers', label: '呼び出し元', sub: '今はない' }, '@' + name];
    }
    const emitters = uniqueOwners(handlersUsing(index, (i, h) => i.name === 'emit' && matches(nameOf(i.args[0], h), event)));
    if (emitters.length) return [groupOf('callers', '呼び出し元', emitters), '@emit ' + event];
    if (event.startsWith('press_')) return [PLAYER, 'on ' + event + '（' + event.slice(6).toUpperCase() + ' キー）'];
    if (event === 'click') return [PLAYER, 'on click（クリック）'];
    if (event === 'update') return [HOST, 'on update（毎フレーム）'];
    if (event === 'step') return [PLAYER, 'on step（一歩進む）'];
    if (event === 'start') return [HOST, 'on start（開始）'];
    if (event === 'around') return [HOST, 'on around（場所・画面・値の変化）'];
    return [HOST, 'on ' + event];
}

function buildSequence(index, handler, depth) {
    const actors = new Map();
    const rows = [];
    const use = actor => { if (!actors.has(actor.id)) actors.set(actor.id, actor); return actor.id; };
    const message = (from, to, label, style) => rows.push({ type: 'message', from: use(from), to: use(to), label, style });

    // 値の持ち主。同じファイル、同じフォルダー、画面、その他の順に探す
    function ownerOf(name, from) {
        const rank = s => s.path === from.path ? 0 : dirOf(s.path) === dirOf(from.path) ? 1 : /\/screens$/.test(dirOf(s.path)) ? 2 : 3;
        return index.scenarios.filter(s => s.name === name && s.kind !== 'ui').sort((a, b) => rank(a) - rank(b))[0];
    }
    // できごとを待っているシナリオを起こす
    function wake(self, command, name, label) {
        const waiting = uniqueOwners(handlersUsing(index, (i, h) => {
            if (i.name !== command) return false;
            const target = nameOf(i.args[0], h);
            return target.exact === undefined || matches(name, target.exact);
        }));
        if (waiting.length) message(self, groupOf('waiting', '待っているシナリオ', waiting), label, 'async');
    }
    function command(item, current, level, stack) {
        const self = actorOf(current.owner);
        const args = item.args.map(a => a.text);
        const what = args[0] || '';
        const text = ('@' + item.name + ' ' + args.join(', ')).trim();
        const defined = findCommand(index, item.name);
        if (defined) {
            const target = actorOf(defined.owner);
            message(self, target, text, 'call');
            if (level > 0 && !stack.includes(defined.event)) {
                run(defined.body, defined, level - 1, [...stack, defined.event]);
                if (target.id !== self.id) message(target, self, '', 'return');
            }
            return;
        }
        switch (item.name) {
            case 'wait': return message(self, self, what + ' 秒待つ', 'wait');
            case 'wait_until': return message(self, self, '待つ: ' + what, 'wait');
            case 'wait_key': return message(PLAYER, self, '待つ: ' + what + ' を押す', 'wait');
            case 'wait_examine': return message(PLAYER, self, '待つ: ' + what + ' を調べる', 'wait');
            case 'wait_near': return message(PLAYER, self, '待つ: ' + what + ' に近づく', 'wait');
            case 'wait_enter': return message(PLAYER, self, '待つ: ' + what + ' に入る', 'wait');
            case 'wait_hear': {
                const sound = nameOf(item.args[0], current);
                const makers = uniqueOwners(handlersUsing(index, (i, h) => i.name === 'play_from' && nameOf(i.args[1], h).exact === sound.exact));
                return message(makers.length === 1 ? actorOf(makers[0]) : HOST, self, '待つ: ' + what + ' が聞こえる', 'wait');
            }
            case 'wait_event':
            case 'wait_signal': {
                const name = nameOf(item.args[0], current);
                const makers = uniqueOwners(handlersUsing(index, (i, h) => i.name === 'emit' && name.exact !== undefined && nameOf(i.args[0], h).exact === name.exact));
                return message(makers.length === 1 ? actorOf(makers[0]) : HOST, self, '待つ: ' + (name.exact || what) + ' が起きる', 'wait');
            }
            case 'emit': {
                const name = nameOf(item.args[0], current);
                const targets = index.handlers.filter(h => h.event !== null && dirOf(h.owner.path) === dirOf(current.owner.path) && matches(name, h.event));
                for (const owner of uniqueOwners(targets)) {
                    const events = targets.filter(h => h.owner.id === owner.id).map(h => h.event);
                    message(self, actorOf(owner), 'on ' + events.join(' / '), 'async');
                }
                const before = rows.length;
                wake(self, 'wait_event', name, '@wait_event が進む');
                wake(self, 'wait_signal', name, '@wait_signal が進む');
                if (!targets.length && rows.length === before) message(self, HOST, text, 'async');
                return;
            }
            case 'screen': {
                const screen = ownerOf(what, current.owner);
                return message(self, screen && /\/screens$/.test(dirOf(screen.path)) ? actorOf(screen) : HOST, text, 'call');
            }
        }
        message(self, HOST, text, 'call');
        if (item.name === 'record') wake(self, 'wait_examine', nameOf(item.args[0], current), '@wait_examine が進む');
        if (item.name === 'play_from') {
            const sound = nameOf(item.args[1], current);
            if (sound.exact !== undefined) wake(self, 'wait_hear', sound, '@wait_hear ' + sound.exact + ' が進む');
        }
    }
    function frame(kind, branches, current, level, stack) {
        const start = rows.length;
        let filled = false;
        branches.forEach((branch, i) => {
            rows.push({ type: i ? 'else' : 'open', kind, label: branch.label });
            const before = rows.length;
            run(branch.body, current, level, stack);
            if (rows.length > before) filled = true;
            else if (i) rows.pop();
        });
        // 矢印が一つもない分岐は、枠ごと出さない
        if (filled) rows.push({ type: 'close' }); else rows.length = start;
    }
    function run(body, current, level, stack) {
        const self = actorOf(current.owner);
        const locals = new Set([...current.params, ...[...walk(current.body)].filter(i => i.type === 'var')].map(i => i.name));
        // target: slime の target.hp は、slime の値
        const typeOf = name => (current.params.find(p => p.name === name && p.type) || { type: name }).type;
        for (let i = 0; i < body.length; i++) {
            const item = body[i];
            if (item.type === 'command') command(item, current, level, stack);
            if (item.type === 'call') message(self, HOST, item.name + '(' + item.args.map(a => a.text).join(', ') + ')', 'call');
            if (item.type === 'loop') frame('loop', [{ label: item.cond === 'true' ? 'ずっと' : item.cond, body: item.body }], current, level, stack);
            if (item.type === 'if') {
                const branches = item.branches.map(b => ({ label: b.cond === null ? 'それ以外' : b.cond, body: b.body }));
                frame(branches.length > 1 ? 'alt' : 'opt', branches, current, level, stack);
            }
            if (item.type === 'set') {
                const split = path => path.includes('.') ? [path.slice(0, path.indexOf('.')), path.slice(path.indexOf('.') + 1)] : ['', path];
                const [name] = split(item.path);
                if (!name && locals.has(item.path)) continue;
                // 同じ相手に続けて入れる値は、一本の矢印にまとめる
                const group = [item];
                while (name && body[i + 1] && body[i + 1].type === 'set' && split(body[i + 1].path)[0] === name) group.push(body[++i]);
                const owner = name && name !== 'this' ? ownerOf(typeOf(name), current.owner) : current.owner;
                const label = group.length === 1 ? [split(item.path)[1], item.op, item.value].join(' ') : group.map(s => split(s.path)[1]).join(', ') + ' を設定';
                message(self, owner ? actorOf(owner) : HOST, label, 'set');
            }
        }
    }

    const [origin, label] = originOf(index, handler);
    message(origin, actorOf(handler.owner), label, 'async');
    run(handler.body, handler, depth, [handler.event]);
    // Dorothy は、始まりでなければ右端に置く
    const order = [...actors.values()].filter(a => a.id !== HOST.id || origin === HOST);
    if (actors.has(HOST.id) && origin !== HOST) order.push(HOST);

    const together = handler.event === null || handler.event.startsWith('command_') ? [] : uniqueOwners(index.handlers.filter(h =>
        h.event === handler.event && h.owner.id !== handler.owner.id && dirOf(h.owner.path) === dirOf(handler.owner.path)));
    return {
        title: handler.owner.name + ' ・ ' + titleOf(handler),
        // 同じできごとで動くほかの流れ。start はどのファイルにもあるので、同じファイルの中だけ
        note: together.filter(o => handler.event !== 'start' || o.path === handler.owner.path).map(o => o.name).join(', '),
        actors: order, rows,
    };
}

// line 行目を含む on …。headerOnly なら on … と書いてある行だけ
const handlerAt = (index, path, line, headerOnly) =>
    index.handlers.find(h => h.owner.path === path && (headerOnly ? h.line === line : h.line <= line && line <= h.endLine));

module.exports = { buildIndex, buildSequence, handlerAt, findCommand };
