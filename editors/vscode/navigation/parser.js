'use strict';
// .dorothy から、宣言の名前と位置だけを読む。文法は Dorothy 本体（src/lexer.cpp、src/parser.cpp）に合わせる。
// 書きかけのソースも渡されるので、間違いがあっても止まらずに読めた所までを返す。

function tokenize(src) {
    const tokens = [];
    const pattern = /(\s+|\/\/[^\n]*)|([A-Za-z_][A-Za-z0-9_]*)|("(?:\\[^]|[^"\\])*(?:"|$)|'\\?[^]')|[^]/g;
    for (const m of src.matchAll(pattern)) {
        if (!m[1]) tokens.push({ kind: m[2] ? 'ident' : m[3] ? 'string' : 'op', text: m[0], start: m.index, end: m.index + m[0].length });
    }
    tokens.push({ kind: 'end', text: '', start: src.length, end: src.length });
    return tokens;
}

// 返り値の位置は、すべてソースの先頭からの文字数
// imports: import した .dorothy のパス
// decls:   実装側の宣言 { kind, name, type, trait, hasBody, start, end, nameStart, nameEnd }
//          kind は class（struct も）/ constructor / property / trait / traitMethod / impl / method / func
// refs:    spec に書いた名前 { kind, name, type, trait, start, end }
//          kind は type / constructor / property / method / trait / traitMethod / impl / implMethod / func
function parse(src) {
    const tokens = tokenize(src);
    const imports = [], decls = [], refs = [];
    let pos = 0;
    const peek = () => tokens[pos];
    const is = text => peek().text === text && peek().kind !== 'string';
    const next = () => tokens[pos < tokens.length - 1 ? pos++ : pos];
    const accept = text => is(text) && !!next();
    const ended = () => peek().kind === 'end';
    const ident = () => peek().kind === 'ident' ? next() : null;

    // { } の中身を、直下の項目ごとに item へ渡す。item が読まなかった分は読み飛ばす
    function block(item) {
        if (!accept('{')) return;
        while (!ended() && !accept('}')) {
            if (is('{')) block();
            else if (!item || !item()) next();
        }
    }
    // 名前のあとの引数と戻り値の型を読む。本体の { か、; のあとで止まり、本体があるかを返す
    function signature() {
        while (!ended() && !is('{') && !is('}') && !is('func')) {
            if (accept(';')) return false;
            next();
        }
        return is('{');
    }
    function declare(kind, first, name, fields, item) {
        const decl = { kind, name: name.text, type: null, trait: null, ...fields, start: first.start, nameStart: name.start, nameEnd: name.end };
        decls.push(decl);
        decl.hasBody = signature();
        block(item);
        decl.end = tokens[pos - 1].end;
        return true;
    }
    function refer(kind, name, fields) {
        refs.push({ kind, name: name.text, type: null, trait: null, ...fields, start: name.start, end: name.end });
        return true;
    }
    function func(kind, fields) {
        const first = peek();
        if (!accept('func')) return false;
        const name = ident();
        return name ? declare(kind, first, name, fields) : true;
    }
    // class、struct、spec の中の var 名前: 型;。weak は読み飛ばされる
    function property(found) {
        const first = peek();
        if (!accept('var')) return false;
        const name = ident();
        if (name) found(first, name);
        while (!ended() && !is('}') && !accept(';')) next();
        return true;
    }
    // spec の中の func。契約の中身は読み飛ばす
    function specFunc(kind, fields) {
        if (!accept('func')) return false;
        const name = ident();
        if (!name) return true;
        refer(kind, name, fields);
        signature();
        block();
        return true;
    }
    function exposes(type) {
        if (!accept('exposes')) return false;
        accept('only');
        const one = () => {
            const isImpl = accept('impl');
            const name = ident();
            if (!name) return false;
            return isImpl ? refer('impl', name, { type, trait: name.text }) : refer('method', name, { type });
        };
        if (is('{')) block(one);
        else if (!is('none')) one();
        return true;
    }
    function spec() {
        if (specFunc('func')) return;
        if (accept('trait')) {
            const name = ident();
            if (!name) return;
            refer('trait', name);
            block(() => specFunc('traitMethod', { trait: name.text }));
        } else if (accept('impl')) {
            const trait = ident();
            const type = trait && accept('for') && ident();
            if (!type) return;
            const fields = { trait: trait.text, type: type.text };
            refer('impl', trait, fields);
            refer('impl', type, fields);
            block(() => specFunc('implMethod', fields));
        } else if (accept('class') || accept('struct')) {
            const name = ident();
            if (!name) return;
            const type = name.text;
            refer('type', name);
            if (accept('as')) ident();
            block(() => {
                if (is('constructor')) {
                    refer('constructor', next(), { type });
                    signature();
                    block();
                    return true;
                }
                return property((_, name) => refer('property', name, { type })) || specFunc('method', { type }) || exposes(type);
            });
        }
    }

    while (!ended()) {
        const first = peek();
        if (accept('import')) {
            if (peek().kind === 'string' && peek().text.endsWith('.dorothy"')) imports.push(next().text.slice(1, -1));
        } else if (accept('class') || accept('struct')) {
            const name = ident();
            if (!name) continue;
            const fields = { type: name.text };
            declare('class', first, name, {}, () => is('constructor') ? declare('constructor', peek(), next(), fields)
                : property((at, id) => decls.push({ kind: 'property', name: id.text, trait: null, ...fields, hasBody: false,
                    start: at.start, end: id.end, nameStart: id.start, nameEnd: id.end })));
        } else if (accept('trait')) {
            const name = ident();
            if (name) declare('trait', first, name, {}, () => func('traitMethod', { trait: name.text }));
        } else if (accept('impl')) {
            const head = ident();
            const type = head && accept('for') ? ident() : head;
            if (!type) continue;
            const fields = { type: type.text, trait: type === head ? null : head.text };
            declare('impl', first, type, fields, () => func('method', fields));
        } else if (accept('spec')) spec();
        else if (is('{')) block();
        else if (!func('func')) next();
    }
    return { imports, decls, refs };
}

module.exports = { parse };
