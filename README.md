# UnrealMCP

Unreal Engine 5.7 Editor plugin providing a local Model Context Protocol (MCP) server for semantic introspection and editor manipulation.

## Overview

UnrealMCP embeds a local HTTP JSON-RPC 2.0 MCP server (protocol version `2024-11-05`) directly inside the Unreal Editor. It enables AI assistants and MCP clients to inspect the active level's World Outliner hierarchy, browse and inspect assets (Blueprints, Widget Blueprints, Materials, DataTables, and Structs), spawn or modify actors, edit Blueprint/Material graphs and UMG widget trees with Undo support, and run editor console or Python commands.

## Features

- Local HTTP JSON-RPC 2.0 MCP server (`http://127.0.0.1:8765/mcp`) with CORS support and a `/health` endpoint, dispatching requests safely on the Unreal Editor Game Thread
- Semantic scene hierarchy inspection for the active World Outliner level
- Content Browser asset indexing and deep asset inspection (Blueprints, Widget Blueprints, Materials, DataTables, Structs, package dependencies, and referencers)
- Actor spawning and modification, Blueprint/Material graph editing, and UMG Widget Tree editing wrapped in Undo transactions
- Asset search, Blueprint/Material compilation with compiler error diagnostics, and dirty package saving
- Optional editor console command and Python script execution controlled via per-user security settings
- Zero-dependency Python stdio-to-HTTP bridge (`Scripts/mcp_stdio_bridge.py`) for stdio-based MCP clients (Claude Desktop, Cursor, etc.)
- Companion Unreal Python semantic indexer module (`Content/Python/unreal_mcp_indexer.py`)

## Requirements

- An Unreal Engine 5.7 project (`EngineVersion: 5.7.0`)
- Access to the project’s `Plugins` directory
- Built-in Unreal Engine plugins enabled (declared in `UnrealMCP.uplugin`): `PythonScriptPlugin` and `EditorScriptingUtilities`
- Python 3 (standard library only, no third-party packages) if using `Scripts/mcp_stdio_bridge.py` with stdio MCP clients

## Supported Platforms

- Windows (Win64)
- macOS
- Linux

## Installation

1. Copy the `UnrealMCP` plugin folder into your project’s `Plugins` directory.
	- Example: `YourProject/Plugins/UnrealMCP`
2. Open the project in Unreal Engine 5.7.
3. If prompted, enable the plugin and rebuild the project.
4. Restart the editor if Unreal requests it.

## Setup

1. Open your project in Unreal Engine.
2. Navigate to **Edit > Plugins**.
3. Search for **UnrealMCP**.
4. Enable the plugin (and verify **Python Editor Script Plugin** and **Editor Scripting Utilities** are enabled).
5. Restart Unreal Engine if required.
6. Optionally configure the server port, auto-start behavior, indexing limit, and execution permissions under **Edit > Project Settings > Plugins > UnrealMCP**.

## Usage

### Automatic Startup & Health Check

By default, the MCP server starts automatically when the Unreal Editor loads and listens on `http://127.0.0.1:8765/mcp`. You can verify the server is running by opening or querying:

```text
GET http://127.0.0.1:8765/health
```

### Editor Console Commands

Control or inspect the server at any time from the Unreal Editor console:

- `UnrealMCP.Start` — Starts the UnrealMCP JSON-RPC server.
- `UnrealMCP.Stop` — Stops the UnrealMCP JSON-RPC server.
- `UnrealMCP.Status` — Logs the current server status and port to the Output Log (`LogUnrealMCP`).

### Connecting an MCP Client

- **Direct HTTP clients**: Send MCP JSON-RPC 2.0 `POST` requests to `http://127.0.0.1:8765/mcp`.
- **Stdio clients (Claude Desktop, Cursor, etc.)**: Use the bundled zero-dependency bridge at `Scripts/mcp_stdio_bridge.py`:

```json
{
	"mcpServers": {
		"unreal-mcp": {
			"command": "python",
			"args": [
				"YourProject/Plugins/UnrealMCP/Scripts/mcp_stdio_bridge.py"
			],
			"env": {
				"UNREAL_MCP_URL": "http://127.0.0.1:8765/mcp",
				"UNREAL_MCP_TIMEOUT": "30"
			}
		}
	}
}
```

> On macOS or Linux, use `python3` for `command` if `python` is not available on your `PATH`.

## MCP Resources & Tools

### Resources

- `unreal://scene/hierarchy` — Current level World Outliner actor tree with transforms, bounds, tags, classes, and components.
- `unreal://assets/index` — Semantic index of `/Game` assets with package dependencies and referencers.
- `unreal://asset/{path}` — Resource template for deep semantic inspection of a Blueprint, Material, or UObject asset (e.g., `unreal://asset//Game/BP_Player.BP_Player`).

### Tools

- `get_scene_hierarchy` — Returns the semantic parent-child actor hierarchy of the current level with optional class/folder filters and component data.
- `inspect_asset` — Inspects an asset's metadata, dependencies, referencers, properties, and Blueprint, Widget Blueprint, Material, DataTable, or Struct structure.
- `spawn_or_modify_actor` — Spawns a new actor or modifies an existing actor's transform, parent attachment, label, World Outliner folder, tags, and reflected properties inside an Undo transaction.
- `edit_graph_nodes` — Adds, removes, moves, configures, or wires nodes, variables, functions, and event dispatchers in a Blueprint or Material graph with optional compilation.
- `edit_widget_tree` — Adds, removes, or updates UMG widgets and slot properties inside a Widget Blueprint's WidgetTree.
- `manage_asset` — Searches Content Browser assets (`find`), compiles Blueprints or Materials with compiler diagnostics (`compile`), or saves dirty packages (`save`).
- `execute_editor_command` — Executes an Unreal Editor `console` command or `python` script in the editor environment (subject to `UnrealMCPSettings` permissions).

## Configuration & Security

Settings are located under **Edit > Project Settings > Plugins > UnrealMCP** and stored per user (`EditorPerProjectUserSettings`):

- `ServerPort` (default `8765`, range `1024`–`65535`) — HTTP port on which the local MCP JSON-RPC server listens (`127.0.0.1`).
- `bAutoStartServer` (default `true`) — Automatically start the MCP server when the Unreal Editor finishes loading the module.
- `bAllowPythonExecution` (default `true`) — Allow MCP clients to execute Python scripts via `execute_editor_command`.
- `bAllowConsoleExecution` (default `true`) — Allow MCP clients to execute editor console commands via `execute_editor_command`.
- `DefaultAssetIndexLimit` (default `250`, range `1`–`5000`) — Maximum number of assets returned by default when indexing the Content Browser via `unreal://assets/index`.

## Troubleshooting

### Plugin does not appear in the Plugins window

- Verify the plugin is located in the correct `Plugins` folder.
- Verify the plugin archive has been fully extracted (unzipped).
- Confirm the `.uplugin` file exists.
- Remove the `Binaries` and `Intermediate` folders from the plugin directory.
- Regenerate project files and reopen the project.

### Unreal asks to rebuild

- Make sure the plugin version matches your Unreal Engine version (Unreal Engine 5.7).
- Rebuild the project from your IDE or the Unreal Editor.

### MCP client cannot connect to the server

- Confirm Unreal Editor is running and the **UnrealMCP** plugin is enabled.
- Run `UnrealMCP.Status` in the Unreal Editor console to verify the server is running and check the active port.
- Test `http://127.0.0.1:8765/health` in a browser or HTTP client.
- If port `8765` is already in use, change `ServerPort` in **Edit > Project Settings > Plugins > UnrealMCP** and update `UNREAL_MCP_URL` to match.
- Check the Unreal Output Log for `LogUnrealMCP` errors.

### Python or console commands are rejected

- Check that `bAllowPythonExecution` or `bAllowConsoleExecution` is enabled under **Edit > Project Settings > Plugins > UnrealMCP**.
- Verify the built-in **Python Editor Script Plugin** (`PythonScriptPlugin`) is enabled in **Edit > Plugins**.

## License

This plugin is distributed under the Fab Standard License.

## Support

For issues, feature requests or support, please open an issue on the project repository or contact the author:

- Repository: https://github.com/NoaSecond/UnrealMCP
- Author: Noa Second — https://noasecond.com
