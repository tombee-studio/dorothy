'use strict';
// .mck を、図に必要な分だけ読む。文法は Munchkin 本体（munchkin.dorothy の MunchkinCompiler）に合わせる。
// 書きかけのソースも渡されるので、間違いがあっても止まらずに読めた所までを返す。

function tokenize(src) {
    const tokens = [];
    const pattern = /(\s+|\/\/[^\n]*|#[^\n]*)|(@[A-Za-z0-9_]*)|([A-Za-z_][A-Za-z0-9_]*)|(\d+(?:\.\d+)?)|("(?:\\[^]|[^"\\])*(?:"|$))|([+\-*\/=!<>]=|&&|\|\||[^])/g;
    let line = 0;
    for (const m of src.matchAll(pattern)) {
        if (!m[1]) {
            const kind = m[2] ? 'command' : m[3] ? 'ident' : m[4] ? 'number' : m[5] ? 'string' : 'op';
            tokens.push({ kind, text: m[0], start: m.index, end: m.index + m[0].length, line });
        }
        line += m[0].split('\n').length - 1;
    }
    tokens.push({ kind: 'end', text: '', start: src.length, end: src.length, line });
    return tokens;
}

const unquote = text => text.replace(/^"|"$/g, '');

// 返り値: [{ kind, name, line, vars: { 名前: 初期値 }, handlers: [{ event, when, line, endLine, body, params, args, isCommand }] }]
// command say(…) の event は、on command_say と同じ 'command_say'
// params は、( ) に書いた引数 { name, type, optional }
// args は、on command_… が arg() などで読む引数 { kind: 読む関数の名前, optional: 省略できるか } を番号順に並べたもの
function parse(src) {
    const tokens = tokenize(src);
    let pos = 0;
    const peek = () => tokens[pos];
    const is = text => peek().text === text && peek().kind !== 'string';
    const next = () => tokens[pos < tokens.length - 1 ? pos++ : pos];
    const accept = text => is(text) && !!next();
    const ended = () => peek().kind === 'end';

    // 式を、stops のどれかか、閉じ括弧、次の命令の手前まで読む
    function expression(...stops) {
        const from = pos;
        let nest = 0;
        while (!ended() && peek().kind !== 'command') {
            if (nest === 0 && [...stops, ';', '{', '}', ')', ']'].some(is)) break;
            if (is('(') || is('[')) nest++;
            if (is(')') || is(']')) nest--;
            next();
        }
        const part = tokens.slice(from, pos);
        const text = part.length ? src.slice(part[0].start, part[part.length - 1].end).replace(/\s+/g, ' ') : '';
        return { text, tokens: part };
    }
    function list(close) {
        const out = [];
        while (!ended() && !is(';') && !is('}') && !(close && is(close))) {
            const before = pos;
            const item = expression(',');
            if (item.text) out.push(item);
            if (!accept(',') && (pos === before || !close)) break;
        }
        return out;
    }
    function condition() {
        accept('(');
        const cond = expression().text;
        accept(')');
        return cond;
    }
    function block() {
        const body = [];
        if (!accept('{')) return body;
        while (!ended() && !is('}')) {
            const item = statement();
            if (item) body.push(item);
        }
        accept('}');
        return body;
    }
    function dotPath() {
        let path = next().text;
        while (accept('.')) path += '.' + next().text;
        return path;
    }
    function variable() {
        next();
        const name = next().text;
        if (accept(':')) next();
        const value = accept('=') ? expression().text : '';
        accept(';');
        return { type: 'var', name, value };
    }
    function statement() {
        const line = peek().line;
        if (is('var')) return variable();
        if (accept('if')) {
            const branches = [{ cond: condition(), body: block() }];
            while (accept('else')) {
                if (accept('if')) branches.push({ cond: condition(), body: block() });
                else { branches.push({ cond: null, body: block() }); break; }
            }
            return { type: 'if', branches, line };
        }
        if (accept('while')) return { type: 'loop', cond: condition(), body: block(), line };
        if (accept('for')) {
            accept('(');
            const init = is(';') ? null : statement();
            accept(';');
            const cond = expression().text;
            accept(';');
            if (!is(')')) statement();
            accept(')');
            return { type: 'loop', cond, body: [...(init ? [init] : []), ...block()], line };
        }
        if (peek().kind === 'command') {
            const name = next().text.slice(1);
            const args = list();
            accept(';');
            return { type: 'command', name, args, line };
        }
        if (peek().kind === 'ident') {
            const path = dotPath();
            const op = ['=', '+=', '-=', '*=', '/='].find(is);
            if (op) {
                next();
                const value = expression().text;
                accept(';');
                return { type: 'set', path, op, value, line };
            }
            if (accept('(')) {
                const args = list(')');
                accept(')');
                accept(';');
                // emit("名前") は @emit "名前" と同じ
                return { type: path === 'emit' ? 'command' : 'call', name: path, args, line };
            }
            accept(';');
            return null;
        }
        next();
        return null;
    }
    function skipBlock() {
        let nest = 0;
        do {
            if (is('{')) nest++;
            if (is('}')) nest--;
            next();
        } while (nest > 0 && !ended());
    }
    // arg_text(0) は必須、arg_number(1, 省略時) は省略できる
    function argumentsIn(part) {
        const args = [];
        part.forEach((t, i) => {
            const [open, number, after] = part.slice(i + 1, i + 4);
            if (t.kind !== 'ident' || !['arg', 'arg_text', 'arg_number'].includes(t.text)) return;
            if (!after || open.text !== '(' || !/^[0-8]$/.test(number.text)) return;
            const old = args[number.text];
            args[number.text] = { kind: old ? old.kind : t.text, optional: after.text === ',' && (!old || old.optional) };
        });
        return args;
    }
    function parameters() {
        const params = [];
        if (!accept('(')) return params;
        while (!ended() && !is(')') && !is('{')) {
            const param = { name: next().text, type: '', optional: false };
            if (accept(':') && peek().kind === 'ident') param.type = next().text;
            if (accept('=')) { expression(','); param.optional = true; }
            if (/^\w+$/.test(param.name)) params.push(param);
            accept(',');
        }
        accept(')');
        return params;
    }
    function handler() {
        const line = peek().line;
        const from = pos;
        const isCommand = is('command');
        let event = null, when = null, params = [];
        if (next().text === 'when') when = condition();
        else {
            event = (isCommand ? 'command_' : '') + unquote(next().text);
            params = parameters();
        }
        const body = block();
        return { event, when, line, endLine: tokens[Math.max(0, pos - 1)].line, body, params, isCommand, args: argumentsIn(tokens.slice(from, pos)) };
    }

    // ui の中は、部品の on click などだけを読む
    function uiBlock() {
        const line = next().line;
        const owner = { kind: 'ui', name: next().text, line, vars: {}, handlers: [] };
        while (!ended() && !is('{')) next();
        let nest = 0;
        do {
            if (is('on') && ['{', '('].includes((tokens[pos + 2] || {}).text)) { owner.handlers.push(handler()); continue; }
            if (is('{')) nest++;
            if (is('}')) nest--;
            next();
        } while (nest > 0 && !ended());
        return owner;
    }

    const scenarios = [];
    while (!ended()) {
        if (is('ui')) {
            const owner = uiBlock();
            if (owner.handlers.length) scenarios.push(owner);
            continue;
        }
        if (!['scenario', 'entity', 'prefab'].some(is)) {
            if (is('{')) skipBlock(); else next();
            continue;
        }
        const line = peek().line;
        const owner = { kind: next().text, name: next().text, line, vars: {}, handlers: [] };
        while (!ended() && !is('{')) next();
        accept('{');
        while (!ended() && !is('}')) {
            if (is('var')) { const v = variable(); owner.vars[v.name] = v.value; }
            else if (is('on') || is('when') || (is('command') && tokens[pos + 1].kind === 'ident')) owner.handlers.push(handler());
            else if (is('{')) skipBlock();
            else next();
        }
        accept('}');
        scenarios.push(owner);
    }
    return scenarios;
}

module.exports = { parse, unquote };
