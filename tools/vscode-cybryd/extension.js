// CyBryd Debugger for VS Code: starts the debug adapter for a "cybryd" session.
//   launch: runs `cybrydc debug --stdio` (the adapter speaks DAP on its standard input and output);
//   attach: connects to the DAP server of a running application (cybryd::debug::DapServer on 127.0.0.1:<port>).
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
'use strict';
const vscode = require('vscode');

class CyBrydAdapterFactory {
    createDebugAdapterDescriptor(session) {
        const config = session.configuration;
        if (config.request === 'attach') {
            return new vscode.DebugAdapterServer(Number(config.port || 4711), '127.0.0.1');
        }
        const args = ['debug', '--stdio', '--profile', config.profile || 'default'];
        if (config.sourceRoot) {
            args.push('--source-root', config.sourceRoot);
        }
        return new vscode.DebugAdapterExecutable(config.cybrydc || 'cybrydc', args);
    }
}

function activate(context) {
    context.subscriptions.push(
        vscode.debug.registerDebugAdapterDescriptorFactory('cybryd', new CyBrydAdapterFactory()));
    // Node breakpoints of graphs: the selected node ids of the active .cygraph, sent with the CyBryd request
    // cybryd/setNodeBreakpoints (replaces the graph's node breakpoints).
    context.subscriptions.push(vscode.commands.registerCommand('cybryd.setNodeBreakpoints', async () => {
        const session = vscode.debug.activeDebugSession;
        const editor = vscode.window.activeTextEditor;
        if (!session || session.type !== 'cybryd' || !editor) {
            return;
        }
        const text = await vscode.window.showInputBox({ prompt: 'Node ids to break on (comma separated)' });
        if (text === undefined) {
            return;
        }
        const nodes = text.split(',').map((s) => s.trim()).filter((s) => s.length > 0);
        await session.customRequest('cybryd/setNodeBreakpoints', { source: { path: editor.document.uri.fsPath }, nodes });
    }));
}

function deactivate() {}

module.exports = { activate, deactivate };
