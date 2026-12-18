# Rain Editor Support

Minimal zero-dependency VS Code / Cursor / Windsurf syntax highlighting and language configuration for `.rain` files.

## Install locally (VS Code / Cursor / Windsurf)

Symlink this directory into your editor's extensions folder and reload the window:

```bash
ln -s "$(pwd)/editors/vscode" "$HOME/.vscode/extensions/rain-lang"
```

## Connect `rain lsp`

Rain ships a built-in stdio Language Server (`rain lsp`) supporting diagnostics, hover, go-to-definition, find-all-references, quick-fix code actions, document/workspace symbols, completions, and formatting.

### Neovim (`0.11+` `vim.lsp.config`)

```lua
vim.filetype.add({ extension = { rain = "rain" } })
vim.lsp.config("rain", {
  cmd = { "rain", "lsp" },
  filetypes = { "rain" },
  root_markers = { "rain.toml", ".git" },
})
vim.lsp.enable("rain")
```

### Helix (`~/.config/helix/languages.toml`)

```toml
[language-server.rain-lsp]
command = "rain"
args = ["lsp"]

[[language]]
name = "rain"
scope = "source.rain"
file-types = ["rain"]
roots = ["rain.toml", ".git"]
language-servers = ["rain-lsp"]
```

### Zed (`settings.json`)

```json
{
  "lsp": {
    "rain-lsp": {
      "binary": { "path": "rain", "arguments": ["lsp"] }
    }
  }
}
```

### VS Code / Cursor / Windsurf

Symlink `editors/vscode/` into `~/.vscode/extensions/rain-lang` for syntax highlighting and connect any stdio LSP client to `rain lsp` for language ID `rain`.
