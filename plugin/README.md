# Luau Language Server Studio Plugin

A Roblox Studio plugin that provides real-time DataModel information to the [Luau Language Server](https://github.com/JohnnyMorganz/luau-lsp), enabling accurate autocompletion and type analysis for instances in external editors.

## Overview

This plugin acts as a bridge between Roblox Studio and an external Luau Language Server. It tracks changes to instances in your game's DataModel and sends serialized tree updates to the language server via HTTP, allowing external editors like VS Code to provide intelligent autocompletion for Roblox-specific types.

## Installation

1. Install the plugin in Roblox Studio [(Get it from the Creator Store)](https://www.roblox.com/library/10913122509/Luau-Language-Server-Companion)
2. Ensure the Luau Language Server extension is installed in your editor (e.g., VS Code)
3. Enable the plugin feature in your editor settings:
   - VS Code: Set `luau-lsp.studioPlugin.enabled` to `true`

## Usage

### Connecting to the Language Server

1. Click the **Connect** button in the Plugin ribbon to toggle the connection
2. Alternatively, use the keyboard shortcut via the plugin action
3. The button is highlighted while connecting, which can take a couple of seconds in large places
4. The toolbar icon will show a green indicator when connected
5. Once connected, the plugin reconnects by itself after losing the connection (e.g. when VSCode restarts), until
   you disconnect with the **Connect** button

### Configuring Settings

Click the **Settings** button to open the configuration module (`LuauLSP_Settings` in TestService). Available options:

| Setting              | Type         | Default              | Description                                                             |
| -------------------- | ------------ | -------------------- | ----------------------------------------------------------------------- |
| `host`               | `string`     | `"http://localhost"` | Language server hostname                                                |
| `port`               | `number`     | `3667`               | Language server port (configured via `luau-lsp.studioPlugin.port` in VS Code) |
| `startAutomatically` | `boolean`    | `false`              | Auto-connect when Studio starts                                         |
| `include`            | `{Instance}` | Core services        | Instances to track for changes                                          |
| `logLevel`           | `string`     | `"INFO"`             | Logging verbosity (`DEBUG`, `INFO`, `WARN`, `ERROR`)                    |

### Default Tracked Services

By default, the plugin tracks these services:

- Workspace
- Players
- Lighting
- ReplicatedFirst
- ReplicatedStorage
- ServerScriptService
- ServerStorage
- StarterGui
- StarterPack
- StarterPlayer
- SoundService
- Chat
- LocalizationService
- TestService

## Architecture

```
src/
├── init.server.luau      # Main entry point and UI setup
├── LSPManager.luau       # Connection lifecycle and server communication
├── InstanceTracker.luau  # DataModel change tracking and encoding
├── ServerEndpoints.luau  # HTTP request handling
├── types.luau            # Type definitions
├── Assets.luau           # Toolbar icon asset IDs
├── Settings/
│   ├── init.luau         # Settings management with live reload
│   └── DefaultSettings.luau  # Default configuration values
└── Utils/
    ├── Debounce.luau     # Rate-limiting utility
    ├── FrameBudget.luau  # Spreads long-running work over multiple frames
    ├── Log.luau          # Leveled logging system
    └── Signal.luau       # Event/callback management
```

After sending the full DataModel tree when connecting, the plugin only sends what changed. `InstanceTracker` keeps a
mirror of the tracked instances: instance events mark instances as dirty, and the dirty instances are later reconciled
against the DataModel to produce the changes to send.

The file paths of instances synced with Script Sync are looked up with `InstanceFileSyncService:GetSyncedInstance`,
which is slow (around 0.6ms per file). `LSPManager` reuses the instance found for a file path while it keeps the same
full name, and when connecting, sends the DataModel before looking up the file paths it has not looked up yet.

Every 2 seconds, `LSPManager` sends an empty list of changes, which the language server only accepts if it has the
DataModel of the session. The full DataModel is sent again if it does not (e.g. the language server restarted). If the
language server cannot be reached, the plugin disconnects and tries to connect again every 2 seconds.

## Testing

The instance tracking is tested against a mock DataModel with [Lune](https://github.com/lune-org/lune). From the `plugin`
directory, run:

```sh
lune run tests/run.luau
```
