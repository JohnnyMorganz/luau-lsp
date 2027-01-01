import * as assert from "assert";
import * as vscode from "vscode";
import { executeServerCommand } from "../../utils";

suite("End autocompletion", () => {
  for (const insertSpaces of [false, true]) {
    test(`returns the caret to the callback indent (insertSpaces: ${insertSpaces})`, async () => {
      const callback = "Signal:Connect(function()";
      const document = await vscode.workspace.openTextDocument({
        language: "luau",
        content: `local Signal = {}\n${callback})\n`,
      });
      const editor = await vscode.window.showTextDocument(document);
      editor.options = { insertSpaces, tabSize: 2 };
      const position = new vscode.Position(1, callback.length);
      editor.selection = new vscode.Selection(position, position);

      try {
        await vscode.commands.executeCommand("type", { text: "\n" });
        const indent = insertSpaces ? "  " : "\t";
        assert.strictEqual(document.lineAt(2).text, `${indent})`);

        // Apply the server's edit that moves the closing parenthesis to the end line.
        const edit = new vscode.WorkspaceEdit();
        edit.replace(
          document.uri,
          new vscode.Range(2, indent.length, 3, 0),
          "\nend)\n",
        );
        assert.ok(await vscode.workspace.applyEdit(edit));
        assert.strictEqual(document.lineAt(2).text, indent);
        assert.strictEqual(document.lineAt(3).text, "end)");

        await executeServerCommand("cursorMove", { to: "prevBlankLine" });
        assert.strictEqual(editor.selection.active.line, 2);
        assert.strictEqual(editor.selection.active.character, indent.length);
      } finally {
        await vscode.commands.executeCommand(
          "workbench.action.revertAndCloseActiveEditor",
        );
      }
    });
  }
});
