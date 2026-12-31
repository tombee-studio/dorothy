'use strict';
const vscode = require('vscode');
const { buildIndex, buildSequence, handlerAt, findCommand } = require('./sequence/sequence');
const { renderSvg } = require('./sequence/svg');
const { commandsOf, typedCommand } = require('./snippets/commands');
const { createSources } = require('./sources');
const navigation = require('./navigation/provider');

const HOVER_WIDTH = 715;

function activate(context) {
    navigation.register(context);
    const { filesOf, matches: isMck, clear } = createSources('.mck');
    let panel = null, shown = null, timer = null;

    function draw(index, handler) {
        const kind = vscode.window.activeColorTheme.kind;
        const light = kind === vscode.ColorThemeKind.Light || kind === vscode.ColorThemeKind.HighContrastLight;
        const depth = vscode.workspace.getConfiguration('mckSequence').get('depth', 1);
        return renderSvg(buildSequence(index, handler, depth), light ? 'light' : 'dark');
    }

    async function provideHover(document, position, token) {
        const index = buildIndex(await filesOf(document), document.uri.path);
        if (token.isCancellationRequested) return null;
        // on … の行か、.mck で定義してある @命令 の上
        const word = document.getWordRangeAtPosition(position, /@[A-Za-z0-9_]+/);
        const handler = word ? findCommand(index, document.getText(word).slice(1)) : handlerAt(index, document.uri.path, position.line, true);
        if (!handler) return null;
        const line = document.lineAt(position.line);
        const comment = line.text.indexOf('//');
        if (comment >= 0 && position.character >= comment) return null;
        const svg = draw(index, handler);
        // ホバーの幅は 750 ほどまで。読める範囲で縮め、それでも余る分はスクロールで見る
        const full = Number(svg.match(/width="(\d+)"/)[1]);
        const width = Math.round(Math.max(Math.min(full, HOVER_WIDTH), full * 0.65));
        const image = 'data:image/svg+xml;base64,' + Buffer.from(svg).toString('base64');
        const at = encodeURIComponent(JSON.stringify([handler.owner.path, handler.line]));
        const markdown = new vscode.MarkdownString(`[横に大きく表示する](command:mckSequence.openPanel?${at})\n\n![シーケンス図](${image}|width=${width})`);
        markdown.isTrusted = { enabledCommands: ['mckSequence.openPanel'] };
        return new vscode.Hover(markdown, word || line.range);
    }

    // .mck で定義してある @命令 を補完に出す。標準の命令は snippets/munchkin.json にある
    async function provideCompletionItems(document, position, token) {
        const typed = typedCommand(document.lineAt(position.line).text.slice(0, position.character));
        if (typed === null) return null;
        const files = await filesOf(document);
        if (token.isCancellationRequested) return null;
        const range = new vscode.Range(position.translate(0, -typed.length), position);
        return commandsOf(buildIndex(files, document.uri.path), files).map(command => {
            const item = new vscode.CompletionItem('@' + command.name, vscode.CompletionItemKind.Function);
            item.insertText = new vscode.SnippetString(command.snippet);
            item.range = range;
            item.detail = command.detail;
            item.documentation = [command.comment, vscode.workspace.asRelativePath(document.uri.with({ path: command.path }))].filter(Boolean).join('\n\n');
            return item;
        });
    }

    // 横に出した図を、文字カーソルのある on … に合わせる
    async function refresh(target) {
        const editor = vscode.window.activeTextEditor;
        if (target) shown = target;
        else if (editor && isMck(editor.document)) shown = { document: editor.document, line: editor.selection.active.line };
        if (!panel || !shown) return;
        const { document, line } = shown;
        const index = buildIndex(await filesOf(document), document.uri.path);
        if (!panel || shown.document !== document || shown.line !== line) return;
        const handler = handlerAt(index, document.uri.path, line, false);
        const content = handler ? draw(index, handler) : '<p>on … の中にカーソルを置くと、シーケンス図が出ます。</p>';
        panel.webview.html = `<!DOCTYPE html><html lang="ja"><head><meta charset="utf-8">`
            + `<meta http-equiv="Content-Security-Policy" content="default-src 'none'; style-src 'unsafe-inline'"></head><body style="padding:12px">${content}</body></html>`;
    }
    function schedule() {
        clearTimeout(timer);
        timer = setTimeout(() => refresh(), 120);
    }
    // ホバーのリンクからは、その図の場所（path と line）が渡る
    async function openPanel(path, line) {
        const uri = typeof path === 'string' && vscode.window.activeTextEditor && vscode.window.activeTextEditor.document.uri.with({ path });
        const target = uri ? { document: await vscode.workspace.openTextDocument(uri), line } : null;
        if (panel) panel.reveal(undefined, true);
        else {
            panel = vscode.window.createWebviewPanel('mckSequence', 'シーケンス図', { viewColumn: vscode.ViewColumn.Beside, preserveFocus: true });
            panel.onDidDispose(() => { panel = null; });
        }
        return refresh(target);
    }

    const watcher = vscode.workspace.createFileSystemWatcher('**/*.mck');
    const reload = () => { clear(); schedule(); };
    context.subscriptions.push(
        watcher, watcher.onDidChange(reload), watcher.onDidCreate(reload), watcher.onDidDelete(reload),
        vscode.languages.registerHoverProvider({ pattern: '**/*.mck' }, { provideHover }),
        vscode.languages.registerCompletionItemProvider({ pattern: '**/*.mck' }, { provideCompletionItems }, '@'),
        vscode.commands.registerCommand('mckSequence.openPanel', openPanel),
        vscode.window.onDidChangeTextEditorSelection(schedule),
        vscode.window.onDidChangeActiveTextEditor(schedule),
        vscode.window.onDidChangeActiveColorTheme(schedule),
        vscode.workspace.onDidChangeTextDocument(e => { if (isMck(e.document)) schedule(); }),
        vscode.workspace.onDidChangeConfiguration(e => { if (e.affectsConfiguration('mckSequence')) schedule(); }),
        { dispose: () => { clearTimeout(timer); if (panel) panel.dispose(); } });
}

module.exports = { activate };
