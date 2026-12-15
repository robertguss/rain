# Rain Editor Support

Minimal zero-dependency VS Code / Cursor / Windsurf syntax highlighting and language configuration for `.rain` files.

## Install locally (VS Code / Cursor / Windsurf)

Symlink this directory into your editor's extensions folder and reload the window:

```bash
ln -s "$(pwd)/editors/vscode" "$HOME/.vscode/extensions/rain-lang"
```

## Connect `rain lsp`

Rain ships a built-in stdio Language Server (`rain lsp`) supporting diagnostics, hover, go-to-definition, find-all-references, quick-fix code actions, document/workspace symbols, completions, and formatting.

- **Neovim (`nvim-lspconfig`):** launch `cmd = { "rain", "lsp" }` for filetype `rain` with root markers `rain.toml` or `.git`.
- **Helix (`languages.toml`):** configure `[language-server.rain-lsp]` with `command = "rain"`, `args = ["lsp"]`.
- **VS Code:** point a generic LSP extension (or workspace client) at `rain lsp` over stdio for language ID `rain`.
